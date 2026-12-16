#pragma once
#include "Character/IndependentDrape.h"
#include "Character/IndependentRig.h"
#include "Common/Core.h"
#include <map>
#include <set>
#include <stop_token>

namespace hs2::independent
{
    // 一个预制件可以拆成多个材质、阴影和发光层。以本地节点和网格的组合去重，
    // 由一份原始蒙皮生成中心线，贴合结束后统一垂挂，避免把同一层重复计入。
    class DrapeBatch
    {
        using Key = std::pair<int64_t, int64_t>;
        DrapeChains chains_;
        std::map<Key, DrapeChains::Binding> bindings_;
        // 场景装配结束后随批次释放。只保留各局部骨的未施加 ABMX 的绑定点。
        std::map<int, Vector3> pivots_;
        bool hair_;
        float amount_;
        float limit_;
        std::vector<std::weak_ptr<NativeSceneRenderer>> renderers_;

        static Key Id(const GpuRendererData &source) { return {source.NodeId, source.Mesh.PathId}; }

        static void Bake(GpuMeshData &mesh, const GpuBlendFrame &frame, float amount)
        {
            using namespace sim;
            if (mesh.VertexBytes.size() != sizeof(Vertex) * size_t(mesh.VertexCount))
                return;
            for (size_t j = 0; j < frame.Indices.size(); ++j)
            {
                auto i = frame.Indices[j];
                if (i >= unsigned(mesh.VertexCount))
                    throw std::runtime_error("垂挂形变索引无效");
                auto dst = mesh.VertexBytes.data() + size_t(i) * sizeof(Vertex);
                Vertex v;
                std::memcpy(&v, dst, sizeof(v));
                v.Position += frame.Positions[j] * amount;
                v.Normal = Unit(v.Normal + frame.Normals[j] * amount, v.Normal);
                Vector3 t{v.Tangent.x, v.Tangent.y, v.Tangent.z};
                auto tangent = t + frame.Tangents[j] * amount;
                t = Unit(tangent - v.Normal * Dot(tangent, v.Normal), t);
                v.Tangent = {t.x, t.y, t.z, v.Tangent.w};
                std::memcpy(dst, &v, sizeof(v));
            }
        }

    public:
        static constexpr std::string_view Target = "IndependentDrape";

        static float Strength(std::string_view role, int slot, std::string_view mount)
        {
            // 裙摆的中线、胸前衣片、披风和贴脸刘海由各自的体表适配负责。
            if (role == "clothes" && slot == 0)
                return 1.38f;
            if (role == "hair" && slot == 0)
                return 1.22f;
            if (role == "accessory" && (mount.starts_with("N_Arm_") || mount.starts_with("N_Shoulder_")))
                return .325f;
            return 0;
        }

        DrapeBatch(const GpuPrefabData &prefab, const Parameter &groups, float strength, bool hair)
            : chains_(prefab, groups, hair), hair_(hair), amount_(strength), limit_(hair ? .20f : .57f)
        {
            // 已按整束下垂量内收的后发，避免在局部骨骼上再施加一遍同样的拉力。
            if (hair)
            {
                float t = std::clamp((chains_.Pull() - .0045f) / .0055f, 0.f, 1.f);
                amount_ *= 1 - t * t * (3 - 2 * t);
            }
        }

        bool Empty() const { return bindings_.empty(); }

        void Capture(const GpuRendererData &source, const GpuMeshData &mesh)
        {
            if (source.Mesh.FileId || !source.Mesh.PathId || chains_.Empty() || bindings_.contains(Id(source)))
                return;
            auto binding = chains_.Capture(source, mesh);
            if (!binding.Weights.empty())
                bindings_.try_emplace(Id(source), std::move(binding));
        }

        void CapturePivots(const GpuRendererData &source, std::span<const Vector3> pivots)
        {
            if (!hair_ || pivots.empty() || !bindings_.contains(Id(source)))
                return;
            auto palette = chains_.Bind(source);
            for (size_t i = 0; i < std::min(palette.size(), pivots.size()); ++i)
                if (palette[i] >= 0 && sim::LengthSquared(pivots[i]) < 1600.f)
                    pivots_.try_emplace(palette[i], pivots[i]);
        }

        void BindHair(NativeCharacterScene &scene, const Rig &rig, NativeScenePart &skeleton, std::stop_token token);

        void Track(const std::shared_ptr<NativeSceneRenderer> &r)
        {
            if (bindings_.contains(Id(r->Source)))
                renderers_.push_back(r);
        }

        void Apply(bool retain, std::stop_token token)
        {
            using namespace sim;
            if (Empty() || (!retain && amount_ == 0))
                return;
            std::set<Key> measured;
            for (auto &weak : renderers_)
                if (auto r = weak.lock(); r && r->Mesh && r->Enabled && !r->GlowLayer)
                {
                    CheckCancelled(token);
                    if (measured.insert(Id(r->Source)).second)
                        chains_.Include(bindings_.at(Id(r->Source)), *r->Mesh);
                }
            chains_.Solve();
            std::map<GpuMeshData *, GpuBlendFrame> offsets;
            float maximum = 0;
            for (auto &weak : renderers_)
                if (auto r = weak.lock(); r && r->Mesh && !offsets.contains(r->Mesh.get()))
                {
                    CheckCancelled(token);
                    auto frame = chains_.Offsets(bindings_.at(Id(r->Source)), *r->Mesh);
                    for (auto &p : frame.Positions)
                        maximum = std::max(maximum, Length(p));
                    if (!frame.Indices.empty())
                        offsets.emplace(r->Mesh.get(), std::move(frame));
                }
            // 同槽使用同一限制，不能逐顶点裁切导致网格折线。
            float amount = std::min(amount_, limit_ / std::max(1.e-6f, maximum));
            for (auto &[mesh, frame] : offsets)
            {
                if (retain)
                {
                    auto &shape = mesh->BlendShapes.emplace_back();
                    shape.Name = Target;
                    shape.Frames.push_back(std::move(frame));
                }
                else
                    Bake(*mesh, frame, amount);
            }
            for (auto &weak : renderers_)
                if (auto r = weak.lock(); r && r->Mesh && offsets.contains(r->Mesh.get()))
                {
                    if (retain)
                        r->BlendWeights.push_back(100 * amount);
                    r->CachedBounds.reset();
                }
        }
    };
}
