#include "Character/IndependentHands.h"
#include "Common/Core.h"
#include <algorithm>
#include <cmath>
#include <map>

namespace hs2::independent
{
    using namespace sim;

    namespace
    {
        constexpr size_t Joints = 30;
        constexpr int First(int side, int finger)
        {
            return side * 15 + finger * 3;
        }

        float Ramp(float value)
        {
            float t = std::clamp(value, 0.f, 1.f);
            return t * t * (3 - 2 * t);
        }

        // 将一小段掌指交界和两处指间关节做连续混合。指缝两侧只选最近的那根手指，
        // 不跨手指平均。衣料和身体以同一条指骨折线为中心。
        bool Weigh(Vertex &v, const HandJoints &hands, int side, int base, int wrist)
        {
            float weight = 0;
            for (int i = 0; i < 4; ++i)
                if (v.Indices[i] == wrist)
                    weight += v.Weights[i];
            if (weight < .65f)
                return false;
            float limit = .172f * .172f, progress = 0;
            int nearest = -1;
            for (int f = 0; f < 5; ++f)
            {
                const auto &chain = hands.Points[side][f];
                for (int k = 0; k < 3; ++k)
                {
                    auto segment = chain[k + 1] - chain[k], delta = v.Position - chain[k];
                    float t = Dot(delta, segment) / LengthSquared(segment);
                    float distance = LengthSquared(delta - segment * std::clamp(t, 0.f, 1.f));
                    if (distance < limit)
                    {
                        limit = distance;
                        nearest = f;
                        progress = k + std::clamp(t, -.5f, 1.5f);
                    }
                }
            }
            if (nearest < 0)
                return false;
            float influence = weight * Ramp((progress + .33f) / .81f) * Ramp((.172f - std::sqrt(limit)) / .061f);
            if (influence < .001f)
                return false;
            int joint = std::clamp(int(std::floor(progress + .5f)), 1, 2);
            int index = base + First(side, nearest) + joint;
            float high = Ramp((progress - joint + .46f) / .92f);
            v.Attach(index - 1);
            v.Weights[0] = influence * (1 - high);
            v.Indices[1] = float(index);
            v.Weights[1] = influence * high;
            v.Indices[2] = float(wrist);
            v.Weights[2] = 1 - influence;
            // 保持第一通道为最大权重，导出、诊断和低精度蒙皮共用这个约定。
            for (int k = 1; k < 3; ++k)
                for (int j = k; j > 0 && v.Weights[j] > v.Weights[j - 1]; --j)
                {
                    std::swap(v.Weights[j], v.Weights[j - 1]);
                    std::swap(v.Indices[j], v.Indices[j - 1]);
                }
            return true;
        }

        // 戒指在早期只知道腕部坐标。保留卡片的相对移动、旋转和缩放，
        // 将原挂点的整个局部坐标系移至指定近节指骨，不按每个顶点分别进行弯曲。
        void MountRing(GpuMeshData &mesh, const Rig &rig, const HandJoints::Chain &finger, int side, int bone,
                       bool builtIn, std::stop_token token)
        {
            int wrist = (side ? Rig::RightArm : Rig::LeftArm) + 2;
            auto start = rig.Rest[wrist], arm = start - rig.Rest[wrist - 1];
            auto delta = finger[1] - finger[0];
            auto center = finger[0] + delta * .46f;
            auto origin = start + (builtIn ? Unit(arm) * .81f : arm * .37f);
            auto turn = FromTo(builtIn ? arm : Vector3{side ? -1.f : 1.f, 0, 0}, delta);
            for (int i = 0; i < mesh.VertexCount; ++i)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                Vertex v;
                auto ptr = mesh.VertexBytes.data() + i * sizeof(Vertex);
                std::memcpy(&v, ptr, sizeof(v));
                v.Position = center + Rotate(turn, v.Position - origin);
                v.Normal = Rotate(turn, v.Normal);
                auto tangent = Rotate(turn, {v.Tangent.x, v.Tangent.y, v.Tangent.z});
                v.Tangent = {tangent.x, tangent.y, tangent.z, v.Tangent.w};
                v.Attach(bone);
                std::memcpy(ptr, &v, sizeof(v));
            }
        }
    }

    void BindHands(const Rig &rig, const HandJoints &hands, NativeCharacterScene &scene, NativeScenePart &skeleton,
                   std::stop_token token)
    {
        if (rig.Bones.size() < Rig::Joints || rig.Rest.size() != rig.Bones.size() ||
            rig.Bones.size() + Joints > 128)
            return;
        // 旧模型缺少完整的辅助点时保留手腕蒙皮。先检查两侧再写入，避免残缺的骨链。
        for (int side : {0, 1})
        {
            int wrist = (side ? Rig::RightArm : Rig::LeftArm) + 2;
            for (int f = 0; f < 5; ++f)
            {
                const auto &chain = hands.Points[side][f];
                if (!(LengthSquared(chain[0] - rig.Rest[wrist]) < 4.f))
                    return;
                for (int k = 0; k < 3; ++k)
                {
                    float length = Length(chain[k + 1] - chain[k]);
                    if (!(length > .018f && length < 1.f) || scene.Bones.contains(HandJoints::Name(side, f, k)))
                        return;
                }
            }
        }

        std::array<NativeSceneNode *, Joints> nodes{};
        std::array<Matrix4x4, Joints> inverse{};
        for (int side : {0, 1})
        {
            int wrist = (side ? Rig::RightArm : Rig::LeftArm) + 2;
            for (int f = 0; f < 5; ++f)
            {
                auto parent = rig.Bones[wrist];
                auto origin = rig.Rest[wrist];
                for (int k = 0; k < 3; ++k)
                {
                    auto joint = hands.Points[side][f][k];
                    int index = First(side, f) + k;
                    auto name = HandJoints::Name(side, f, k);
                    auto node = std::make_unique<NativeSceneNode>(name, name);
                    node->SetParent(parent);
                    node->LocalPosition(joint - origin);
                    origin = joint;
                    parent = nodes[index] = node.get();
                    // 未叠加 ABMX 的绑定姿势。不能用经过手腕缩放的当前世界矩阵。
                    inverse[index] = NativeSceneNode::InverseRigidMatrix(joint, {0, 0, 0, 1});
                    skeleton.Nodes.push_back(node.get());
                    skeleton.ByName[name] = node.get();
                    scene.Bones[name] = node.get();
                    scene.Nodes.push_back(std::move(node));
                }
            }
        }

        std::map<GpuMeshData *, std::vector<NativeSceneRenderer *>> groups;
        for (auto &r : scene.Renderers)
            if (r->Mesh)
                groups[r->Mesh.get()].push_back(r.get());
        for (auto &[mesh, copies] : groups)
        {
            auto &r = *copies.front();
            if (!r.Source.Skinned || r.Bones.size() < Rig::Joints || r.Bones.size() > rig.Bones.size() ||
                r.Bones.size() != mesh->BindPoses.size() || mesh->VertexCount <= 0 ||
                mesh->VertexBytes.size() != sizeof(Vertex) * size_t(mesh->VertexCount) ||
                !std::equal(r.Bones.begin(), r.Bones.end(), rig.Bones.begin()) ||
                std::any_of(copies.begin(), copies.end(), [&](const auto *p) { return p->Bones != r.Bones; }))
                continue;
            int base = int(rig.Bones.size());
            bool changed = false;
            if (r.Role == "accessory" && r.Part)
            {
                auto key = r.Part->Parameters.String("parentKey");
                int f = HandJoints::Mount(key);
                if (f < 0)
                    continue;
                int side = key.ends_with("_L") ? 1 : 0;
                MountRing(*mesh, rig, hands.Points[side][f], side, base + First(side, f),
                          r.Part->Prefab.Bundle == "builtin", token);
                changed = true;
            }
            else if (r.Role == "body" || (r.Role == "clothes" && (r.Slot == 0 || r.Slot == 2 || r.Slot == 4)))
            {
                for (int i = 0; i < mesh->VertexCount; ++i)
                {
                    if ((i & 4095) == 0)
                        CheckCancelled(token);
                    Vertex v;
                    auto ptr = mesh->VertexBytes.data() + i * sizeof(Vertex);
                    std::memcpy(&v, ptr, sizeof(v));
                    int side = v.Position.x < 0;
                    int wrist = (side ? Rig::RightArm : Rig::LeftArm) + 2;
                    if (LengthSquared(v.Position - rig.Rest[wrist]) > 5.f || !Weigh(v, hands, side, base, wrist))
                        continue;
                    std::memcpy(ptr, &v, sizeof(v));
                    changed = true;
                }
            }
            if (!changed)
                continue;
            // 后发骨可能晚于身体网格创建。保持各层相同的索引前缀，多材质共享网格只写一次。
            for (auto i = r.Bones.size(); i < rig.Bones.size(); ++i)
                mesh->BindPoses.push_back(NativeSceneNode::InverseRigidMatrix(rig.Rest[i], {0, 0, 0, 1}));
            mesh->BindPoses.insert(mesh->BindPoses.end(), inverse.begin(), inverse.end());
            for (auto copy : copies)
            {
                copy->Bones = rig.Bones;
                copy->Bones.insert(copy->Bones.end(), nodes.begin(), nodes.end());
                copy->CachedBounds.reset();
            }
        }
    }
}
