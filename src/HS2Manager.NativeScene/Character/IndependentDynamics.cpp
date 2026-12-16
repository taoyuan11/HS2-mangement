#include "Character/IndependentDynamics.h"
#include "Character/IndependentDrapeBatch.h"
#include "Common/Core.h"
#include <algorithm>
#include <map>
#include <set>
#include <tuple>

namespace hs2::independent
{
    using namespace sim;

    namespace
    {
        using Kind = IndependentSpring::Type;
        struct Section
        {
            Kind Type;
            NativeSceneNode *Parent = nullptr;
            Vector3 Pivot{}, Min{}, Max{};
            SpringProfile Profile;
            std::vector<NativeSceneRenderer *> Layers;
            size_t Count = 0, Center = 0;
            bool Flared = false;
        };

        float Ramp(float t)
        {
            t = std::clamp(t, 0.f, 1.f);
            return t * t * (3.f - 2.f * t);
        }

        Vertex ReadVertex(const GpuMeshData &mesh, int index)
        {
            Vertex v;
            std::memcpy(&v, mesh.VertexBytes.data() + sizeof(Vertex) * index, sizeof(v));
            return v;
        }

        std::optional<Kind> Hanging(const NativeSceneRenderer &r)
        {
            if (!r.Part || r.Part->Spring.Fixed || r.Part->Parameters.Int("noShake"))
                return {};
            auto &part = *r.Part;
            if (r.Role == "hair" ||
                (r.Role == "accessory" && !r.Materials.empty() &&
                 r.Materials.front()->Floats.contains("IndependentHair")))
            {
                const auto &groups = part.Parameters.Get("dictBundle").Children;
                if (part.Prefab.Asset == "hairline" || part.Prefab.Asset == "hair_roots" ||
                    (part.SpringWeights.empty() &&
                     std::any_of(groups.begin(), groups.end(), [](const auto &g) { return g.Int("noShake") != 0; })))
                    return {};
                return Kind::Hair;
            }
            if (r.Role == "clothes" && (r.Slot == 0 || r.Slot == 1 || r.FrontDrape))
                return Kind::Skirt;
            if (r.Role == "accessory" &&
                (part.Parameters.String("parentKey").starts_with("N_Earring") || part.Prefab.Asset == "earring"))
                return Kind::Pendant;
            return {};
        }

        // 仅拆分主骨骼的部分权重，不能覆盖袖口、手脚等已单独蒙皮的区域。
        int Driver(const Vertex &v, const NativeSceneRenderer &r, Kind kind)
        {
            int best = -1;
            for (int j = 0; j < 4; ++j)
            {
                if (v.Weights[j] <= .01f || !(v.Indices[j] >= 0 && v.Indices[j] < r.Bones.size()))
                    continue;
                auto &name = r.Bones[size_t(v.Indices[j])]->Name;
                bool allowed = kind == Kind::Skirt ? name == "cf_J_Hips" || name == "N_Waist_b" :
                    name == "N_hair_Root" || name == "ct_hairB" || name == "N_Head" || name == "cf_J_Head";
                if (allowed && (best == -1 || v.Weights[j] > v.Weights[best]))
                    best = j;
            }
            return best;
        }

        float Weight(const Section &section, Vector3 p)
        {
            float drop = section.Pivot.y - p.y, length = section.Pivot.y - section.Min.y;
            if (section.Type == Kind::Pendant)
                return Ramp(drop / std::max(.075f, .27f * length));
            if (section.Type == Kind::Skirt)
            {
                float radius = std::hypot(p.x - section.Pivot.x, p.z - section.Pivot.z);
                // 靠近大腿和膝盖的面保留原骨权，外层及离体下摆才随动作摆动。
                return Ramp((drop - .61f) / std::max(.60f, .73f * length)) * Ramp((radius - .86f) / .59f);
            }
            // 发根跟随颅骨。垂过肩膀的长发在颈肩交界就要受到躯干的支撑，
            // 不能按整条发长分摊，否则齐腰和及地发束会随头部转动扫入身体。
            return Ramp((drop - .13f) / std::clamp(.65f * length, .38f, 1.24f));
        }
    }

    void PrepareIndependentDynamics(NativeCharacterScene &scene, const Rig &rig, NativeScenePart &skeleton,
                                    std::stop_token token, std::span<DrapeBatch> batches)
    {
        if (!scene.Definition || !scene.Definition->Springs.empty())
            return;
        for (auto &batch : batches)
            batch.BindHair(scene, rig, skeleton, token);
        // 同槽位不同子网格或染色区必须绕同一枢轴转动，以免在材质边界出现裂缝。
        std::map<std::tuple<Kind, std::string, int, std::string>, Section> groups;
        std::map<GpuMeshData *, std::vector<NativeSceneRenderer *>> instances;
        for (const auto &renderer : scene.Renderers)
        {
            auto &r = *renderer;
            if (!r.Mesh || !r.Source.Skinned || r.Bones.empty() || r.Bones.size() >= 128 ||
                r.Bones.size() != r.Mesh->BindPoses.size() || r.Mesh->VertexCount <= 0 ||
                r.Mesh->StreamStrides.empty() || r.Mesh->StreamStrides[0] != sizeof(Vertex) ||
                r.Mesh->VertexBytes.size() < sizeof(Vertex) * size_t(r.Mesh->VertexCount))
                continue;
            auto &copies = instances[r.Mesh.get()];
            copies.push_back(&r);
            if (r.Role == "hair" && std::any_of(r.Bones.begin(), r.Bones.end(), [](const auto *bone)
                                                { return bone && bone->Name.starts_with("Secondary_Hair_Link_"); }))
                continue;
            auto type = Hanging(r);
            if (!type || copies.size() > 1)
                continue;
            auto &m = *r.Mesh;
            const auto &mask = r.Part->SpringWeights;
            if (!mask.empty() && mask.size() != size_t(m.VertexCount))
                continue;
            auto pivot = *type == Kind::Skirt ? rig.Rest.at(0) : rig.Rest.at(Rig::Head);
            std::map<size_t, size_t> histogram;
            for (int i = 0; i < m.VertexCount; ++i)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                if (!mask.empty() && mask[i] <= 0)
                    continue;
                auto v = ReadVertex(m, i);
                if (v.Position.y >= pivot.y - .26f && *type != Kind::Pendant)
                    continue;
                if (int parent = Driver(v, r, *type); parent >= 0)
                    ++histogram[size_t(v.Indices[parent])];
            }
            if (histogram.empty())
                continue;
            auto main = std::max_element(histogram.begin(), histogram.end(),
                                         [](auto &a, auto &b) { return a.second < b.second; })->first;
            auto parent = r.Bones.at(main);
            auto &group = groups[{*type, r.Role, r.Slot, parent->Name}];
            group.Type = *type;
            group.Parent = parent;
            group.Pivot = pivot;
            group.Profile = r.Part->Spring;
            group.Layers.push_back(&r);
            group.Flared |= r.FrontDrape || r.Part->Prefab.Asset == "layered_skirt";
            for (int i = 0; i < m.VertexCount; ++i)
            {
                if (!mask.empty() && mask[i] <= 0)
                    continue;
                auto v = ReadVertex(m, i);
                int slot = Driver(v, r, *type);
                if (slot < 0 || size_t(v.Indices[slot]) != main)
                    continue;
                auto p = v.Position;
                if (!group.Count++)
                    group.Min = group.Max = p;
                group.Min = {std::min(group.Min.x, p.x), std::min(group.Min.y, p.y), std::min(group.Min.z, p.z)};
                group.Max = {std::max(group.Max.x, p.x), std::max(group.Max.y, p.y), std::max(group.Max.z, p.z)};
                if (p.y < pivot.y - 1.05f && std::abs(p.x - pivot.x) < .28f && std::abs(p.z - pivot.z) > .60f)
                    ++group.Center;
            }
        }
        for (auto &[key, section] : groups)
        {
            CheckCancelled(token);
            if (!section.Count)
                continue;
            auto extent = section.Max - section.Min;
            if (section.Type == Kind::Pendant)
            {
                if (extent.y < .22f || extent.x > 1.3f)
                    continue;
                section.Pivot = (section.Min + section.Max) * .5f;
                section.Pivot.y = section.Max.y;
            }
            else if (section.Type == Kind::Skirt)
            {
                if (section.Pivot.y - section.Min.y < 1.25f || (!section.Flared &&
                    (section.Center < 8 || extent.x < 2.55f || extent.z < 1.34f)))
                    continue;
            }
            else if (section.Pivot.y - section.Min.y < .38f)
                continue;

            NativeSceneNode *node = nullptr;
            Matrix4x4 inverse{};
            for (auto r : section.Layers)
            {
                auto parent = std::find(r->Bones.begin(), r->Bones.end(), section.Parent);
                if (parent == r->Bones.end() || r->Bones.size() >= 128)
                    continue;
                auto &copies = instances.at(r->Mesh.get());
                if (std::any_of(copies.begin(), copies.end(), [&](auto *copy) { return copy->Bones != r->Bones; }))
                    continue;
                auto &m = *r->Mesh;
                size_t parentIndex = size_t(parent - r->Bones.begin());
                auto count = r->Bones.size();
                bool changed = false;
                for (int i = 0; i < m.VertexCount; ++i)
                {
                    if ((i & 4095) == 0)
                        CheckCancelled(token);
                    auto v = ReadVertex(m, i);
                    float amount = Weight(section, v.Position);
                    if (!r->Part->SpringWeights.empty())
                        amount *= r->Part->SpringWeights[i];
                    if (amount < .002f)
                        continue;
                    int free = -1, source = -1;
                    for (int k = 0; k < 4; ++k)
                        if (v.Weights[k] == 0)
                            free = k;
                        else if (v.Indices[k] == float(parentIndex))
                            source = k;
                    if (source < 0 || free < 0)
                        continue;
                    auto split = v.Weights[source] * amount;
                    v.Weights[source] -= split;
                    v.Weights[free] = split;
                    v.Indices[free] = float(count);
                    std::memcpy(m.VertexBytes.data() + i * sizeof(Vertex), &v, sizeof(v));
                    changed = true;
                }
                if (!changed)
                    continue;
                if (!node)
                {
                    std::string name = section.Type == Kind::Hair ? "Hair" :
                                       section.Type == Kind::Pendant ? "Pendant" : "Skirt";
                    name = "Secondary_" + name + "_" + std::to_string(scene.Definition->Springs.size());
                    auto owned = std::make_unique<NativeSceneNode>(name, name);
                    node = owned.get();
                    node->SetParent(section.Parent);
                    // 绑定矩阵来自未叠加 ABMX 的原始网格，不能把当前骨骼姿势烘焙第二次。
                    node->LocalPosition(TransformPoint(section.Pivot, m.BindPoses[parentIndex]));
                    inverse = InverseMatrix(node->LocalMatrix());
                    skeleton.Nodes.push_back(node);
                    skeleton.ByName[name] = node;
                    scene.Bones[name] = node;
                    scene.Nodes.push_back(std::move(owned));
                    scene.Definition->Springs.push_back({section.Type, name, section.Profile,
                        section.Pivot.y - section.Min.y, section.Pivot.x >= rig.Rest.at(Rig::Head).x ? 1.f : -1.f});
                }
                m.BindPoses.push_back(MultiplyMatrix(m.BindPoses[parentIndex], inverse));
                for (auto *copy : copies)
                {
                    copy->Bones.push_back(node);
                    copy->CachedBounds.reset();
                }
            }
        }
    }
}
