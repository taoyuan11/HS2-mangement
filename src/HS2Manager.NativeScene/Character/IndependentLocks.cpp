#include "Character/IndependentDrapeBatch.h"
#include <algorithm>
#include <array>
#include <functional>

namespace hs2::independent
{
    using namespace sim;

    namespace
    {
        struct LockBone
        {
            int Parent;
            Vector3 Pivot;
            float Arc, Total, Shoulder;
            SpringProfile Profile;
            float Inertia, Radius;
            NativeSceneNode *Node = nullptr;
        };

        struct LockMesh
        {
            const DrapeChains::Binding *Skin;
            GpuMeshData *Mesh;
            std::vector<NativeSceneRenderer *> Copies;
        };

        // 四个通道中未受已知骨链控制的权重始终留给发根，包括被排除的节点和外部文件的引用。
        void TransferLockWeights(const DrapeChains::Binding &skin, GpuMeshData &mesh, const std::map<int, int> &palette,
                                 std::stop_token token)
        {
            size_t next = 0;
            while (next < skin.Weights.size())
            {
                int i = skin.Weights[next].Vertex;
                if (!(i & 4095))
                    CheckCancelled(token);
                auto *data = mesh.VertexBytes.data() + size_t(i) * sizeof(Vertex);
                Vertex v;
                std::memcpy(&v, data, sizeof(v));
                std::array<std::pair<float, int>, 5> weights{};
                size_t count = 0;
                float total = 0;
                do
                {
                    auto &w = skin.Weights[next++];
                    if (auto found = palette.find(w.Link); found != palette.end())
                    {
                        auto it = std::find_if(weights.begin(), weights.begin() + count,
                                               [&](const auto &p)
                                               {
                                                   return p.second == found->second;
                                               });
                        if (it == weights.begin() + count)
                            weights[count++] = {w.Weight, found->second};
                        else
                            it->first += w.Weight;
                        total += w.Weight;
                    }
                } while (next < skin.Weights.size() && skin.Weights[next].Vertex == i);
                if (!count || total > 1.001f || v.Weights[0] < .99999f || v.Indices[0] != Rig::HairRoot)
                    continue;
                if (total < .99999f)
                    weights[count++] = {1 - total, Rig::HairRoot};
                std::sort(weights.begin(), weights.end(), std::greater<>{});
                float sum = 0;
                for (size_t j = 0; j < 4; ++j)
                    sum += weights[j].first;
                for (size_t j = 0; j < 4; ++j)
                {
                    v.Weights[j] = weights[j].first / sum;
                    v.Indices[j] = float(weights[j].second);
                }
                std::memcpy(data, &v, sizeof(v));
            }
        }
    }

    void DrapeBatch::BindHair(NativeCharacterScene &scene, const Rig &rig, NativeScenePart &skeleton,
                              std::stop_token token)
    {
        if (!hair_ || pivots_.empty() || rig.Bones.size() <= Rig::HairRoot || rig.Rest.size() <= Rig::HairRoot)
            return;
        // 默认着色器的每个绘制调用有独立的 128 项蒙皮矩阵表，跨材质共享关节。
        constexpr size_t limit = 128;
        std::vector<LockMesh> layers;
        std::map<GpuMeshData *, size_t> ordinals;
        std::set<int> weighted;
        size_t capacity = limit;
        for (auto &weak : renderers_)
        {
            auto r = weak.lock();
            if (!r || !r->Mesh || !r->Part || r->Part->Spring.Fixed || r->Role != "hair" ||
                r->Part->Parameters.Int("noShake") || r->Bones.size() <= Rig::HairRoot || r->Bones.size() >= limit ||
                r->Bones[Rig::HairRoot] != rig.Bones[Rig::HairRoot] || r->Bones.size() != r->Mesh->BindPoses.size())
                continue;
            auto &skin = bindings_.at(Id(r->Source));
            auto &mesh = *r->Mesh;
            if (skin.Count != mesh.VertexCount || mesh.VertexBytes.size() != sizeof(Vertex) * size_t(skin.Count))
                continue;
            auto [it, inserted] = ordinals.emplace(&mesh, layers.size());
            if (inserted)
            {
                layers.push_back({&skin, &mesh, {}});
                for (auto &w : skin.Weights)
                    if (pivots_.contains(w.Link))
                        weighted.insert(w.Link);
                capacity = std::min(capacity, limit - r->Bones.size());
            }
            layers[it->second].Copies.push_back(r.get());
        }
        // 极端模型保留原有的分区摆动。不能只绑定左半边或丢掉一个材质层。
        if (weighted.empty() || weighted.size() > capacity)
            return;
        auto head = rig.Rest[Rig::Head];
        std::vector<LockBone> bones;
        std::map<int, int> ids;
        for (auto &chain : chains_.Chains())
        {
            CheckCancelled(token);
            for (size_t i = chain.Begin; i < chain.End; ++i)
            {
                if (!weighted.contains(int(i)))
                    continue;
                int parent = chains_.Parent(i);
                while (parent >= 0 && !ids.contains(parent))
                    parent = chains_.Parent(parent);
                parent = parent < 0 ? -1 : ids.at(parent);
                auto p = pivots_.at(int(i));
                float segment = parent < 0 ? 0 : Length(p - bones[parent].Pivot);
                if (!(LengthSquared(p - head) < 400.f && segment < 6.f))
                    continue;
                if (parent >= 0 && segment < .002f)
                {
                    ids.emplace(int(i), parent);
                    continue;
                }
                float arc = parent < 0 ? 0.f : bones[parent].Arc + segment;
                if (arc > 24.f)
                    continue;
                ids.emplace(int(i), int(bones.size()));
                SpringProfile profile{chain.Damping, chain.Elasticity, chain.Stiffness, 1, false};
                float depth = std::max(0.f, head.y - p.y);
                bones.push_back({parent, p, arc, arc, depth, profile, chain.Inertia, chain.Radius});
            }
        }
        if (bones.empty())
            return;
        // 未蒙皮的末端不一定在绑定表中，使用已贴合发片上真正带权重的最远点估计摆长。
        for (const auto &layer : layers)
            for (auto &w : layer.Skin->Weights)
            {
                if (w.Weight < .18f || !ids.contains(w.Link))
                    continue;
                auto &bone = bones[ids.at(w.Link)];
                Vector3 p;
                std::memcpy(&p, layer.Mesh->VertexBytes.data() + sizeof(Vertex) * size_t(w.Vertex), sizeof(p));
                float reach = Length(p - bone.Pivot);
                if (reach < 3.5f)
                {
                    bone.Total = std::max(bone.Total, bone.Arc + reach);
                    bone.Shoulder = std::max(bone.Shoulder, head.y - p.y);
                }
            }
        for (size_t i = bones.size(); i-- > 0;)
            if (auto parent = bones[i].Parent; parent >= 0)
            {
                bones[parent].Total = std::max(bones[parent].Total, bones[i].Total);
                bones[parent].Shoulder = std::max(bones[parent].Shoulder, bones[i].Shoulder);
            }

        const auto &rest = layers.front().Mesh->BindPoses[Rig::HairRoot];
        std::vector<Matrix4x4> bind;
        const size_t first = scene.Definition->Springs.size();
        for (auto &bone : bones)
        {
            const auto *parent = bone.Parent >= 0 ? &bones[bone.Parent] : nullptr;
            auto &springs = scene.Definition->Springs;
            auto ordinal = int(springs.size());
            auto name = "Secondary_Hair_Link_" + std::to_string(ordinal);
            auto n = std::make_unique<NativeSceneNode>(name, name);
            bone.Node = n.get();
            n->SetParent(parent ? parent->Node : rig.Bones[Rig::HairRoot]);
            n->LocalPosition(TransformPoint(bone.Pivot, parent ? bind[bone.Parent] : rest));
            // 仅使用装配时记录的绑定矩阵。ABMX、姿势和动作保留在场景层级中。
            bind.push_back(MultiplyMatrix(parent ? bind[bone.Parent] : rest, InverseMatrix(n->LocalMatrix())));
            skeleton.Nodes.push_back(n.get());
            skeleton.ByName[name] = n.get();
            scene.Bones[name] = n.get();
            scene.Nodes.push_back(std::move(n));
            auto chain = parent ? springs[first + bone.Parent].Chain : ordinal;
            float length = parent ? parent->Total : std::max(.04f, bone.Total);
            bone.Total = length;
            if (parent)
                bone.Shoulder = parent->Shoulder;
            float start = parent ? springs[first + bone.Parent].Arc : 0;
            float arc = .3f + .7f * std::clamp(bone.Arc / length, 0.f, 1.f);
            springs.push_back({IndependentSpring::Type::Hair, name, bone.Profile, length,
                               bone.Pivot.x >= head.x ? 1.f : -1.f, arc, start, bone.Inertia, bone.Radius,
                               bone.Shoulder, chain});
        }
        for (auto &layer : layers)
        {
            auto &mesh = *layer.Mesh;
            auto offset = int(mesh.BindPoses.size());
            std::map<int, int> palette;
            for (auto [link, index] : ids)
                palette.emplace(link, offset + index);
            mesh.BindPoses.insert(mesh.BindPoses.end(), bind.begin(), bind.end());
            for (auto r : layer.Copies)
            {
                for (auto &bone : bones)
                    r->Bones.push_back(bone.Node);
                r->CachedBounds.reset();
            }
            TransferLockWeights(*layer.Skin, mesh, palette, token);
        }
    }
}
