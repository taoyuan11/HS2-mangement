#pragma once
#include "Animation/SimulationMath.h"
#include <algorithm>
#include <cmath>
#include <set>
#include <unordered_map>

namespace hs2::independent
{
    // 静止时的自由悬挂链。全部来自当前 MOD 自己的节点、启用标志和蒙皮权重。
    // 只在装配时求平衡，不需要组件脚本、外部骨架或固定帧率。
    class DrapeChains
    {
        struct Link
        {
            int Parent = -1;
            Vector3 Center{}, Displaced{};
            Quaternion Direction{0, 0, 0, 1};
            float Mass = 0;
            bool Valid = false;
            size_t Branches = 0;
            int Next = -1;
        };
    public:
        struct Chain
        {
            size_t Begin, End;
            Vector3 Force;
            float Elasticity, Stiffness;
            float Damping, Inertia, Radius;
        };

    private:
        std::vector<Chain> chains_;
        std::vector<Link> links_;
        std::unordered_map<int64_t, int> ids_;
        bool solved_ = false;
        float pull_ = 0;

        static int64_t Local(const Parameter &reference)
        {
            return reference.Int("m_FileID") ? 0 : reference.Int("m_PathID");
        }

    public:
        using Palette = std::vector<int>;

        explicit DrapeChains(const GpuPrefabData &prefab, const Parameter &groups = {}, bool animate = false)
        {
            using namespace sim;
            if (!groups.Children.empty() &&
                std::all_of(groups.Children.begin(), groups.Children.end(), [](const auto &g) { return g.Int("noShake"); }))
                return;
            std::set<int64_t> fixed;
            if (!groups.Children.empty())
                for (auto &component : prefab.Components)
                {
                    auto info = component.Data.Get("boneInfo").Array();
                    for (size_t j = 0; j < info.size(); ++j)
                        if (groups.Get(std::to_string(j)).Int("noShake"))
                            for (auto &bone : info[j].Get("dynamicBone").Array())
                                if (auto id = Local(bone))
                                    fixed.insert(id);
                }
            // 活动子链有独立的刚度。父链不能跨进另一根子链，也不能重新启用已固定的子链。
            std::set<int64_t> roots, blocked;
            if (animate)
                for (const auto &c : prefab.Components)
                {
                    auto &d = c.Data;
                    auto id = Local(d.Get("m_Root"));
                    if (c.ClassId != 114 || !id || !d.Has("m_Elasticity") || !d.Has("m_Stiffness"))
                        continue;
                    roots.insert(id);
                    if (!d.Int("m_Enabled", 1) || fixed.contains(c.PathId))
                        blocked.insert(id);
                }
            std::unordered_map<int64_t, const GpuNodeData *> nodes;
            for (auto &node : prefab.Nodes)
                nodes.emplace(node.Id, &node);
            for (auto &component : prefab.Components)
            {
                auto &d = component.Data;
                auto root = Local(d.Get("m_Root"));
                if (component.ClassId != 114 || !root || !nodes.contains(root) || ids_.contains(root) || blocked.contains(root) ||
                    !d.Int("m_Enabled", 1) || fixed.contains(component.PathId) || !d.Has("m_Elasticity") ||
                    !d.Has("m_Stiffness"))
                    continue;
                auto &f = d.Get("m_Force");
                Vector3 force{f.Float("x"), f.Float("y"), f.Float("z")};
                const float k = d.Float("m_Elasticity"), s = d.Float("m_Stiffness");
                if (!(k >= 0 && (animate ? k <= 1 : k < 1) && s >= 0 && s < 1 &&
                      (animate || LengthSquared(force) > 1.e-14f) &&
                      LengthSquared(force) <= 1.f))
                    continue;
                std::set<int64_t> excluded;
                for (auto &child : d.Get("m_Exclusions").Array())
                    if (auto id = Local(child))
                        excluded.insert(id);
                if (excluded.contains(root))
                    continue;
                const size_t first = links_.size();
                std::vector<std::pair<int64_t, int>> queue{{root, -1}};
                while (!queue.empty())
                {
                    auto [id, parent] = queue.back();
                    queue.pop_back();
                    if (links_.size() >= 16384 || queue.size() > 65536)
                        throw std::runtime_error("悬挂骨链超出独立预览限制");
                    auto index = int(links_.size());
                    if (!ids_.emplace(id, index).second)
                        continue;
                    links_.push_back(Link{parent});
                    auto node = nodes.at(id);
                    for (auto child : node->Children)
                        if (child && nodes.contains(child) && nodes.at(child)->ParentId == id &&
                            !excluded.contains(child) && !roots.contains(child))
                            queue.emplace_back(child, index);
                }
                auto scalar = [&](const char *name, float fallback)
                {
                    float value = d.Float(name, fallback);
                    return std::isfinite(value) ? std::clamp(value, 0.f, 1.f) : fallback;
                };
                chains_.push_back({first, links_.size(), force, k, s, scalar("m_Damping", .29f),
                                   scalar("m_Inert", 0), scalar("m_Radius", 0)});
                pull_ = std::max(pull_, -force.y);
            }
        }

        bool Empty() const { return chains_.empty(); }
        float Pull() const { return pull_; }
        const std::vector<Chain> &Chains() const { return chains_; }
        int Parent(size_t i) const { return links_.at(i).Parent; }

        Palette Bind(const GpuRendererData &source) const
        {
            if (Empty() || !source.Skinned || source.Bones.size() > 8192)
                return {};
            Palette result;
            for (size_t i = 0; i < source.Bones.size(); ++i)
            {
                auto &b = source.Bones[i];
                auto it = ids_.find(b.PathId);
                if (b.FileId || it == ids_.end())
                    continue;
                if (result.empty())
                    result.resize(source.Bones.size(), -1);
                result[i] = it->second;
            }
            return result;
        }

        struct Binding
        {
            struct Entry
            {
                int Vertex, Link;
                float Weight;
            };
            int Count = 0;
            std::vector<Entry> Weights;
        };

        // 在换成独立骨架前只保留有用的局部索引。装配后即可释放，不保存 MOD 数据块。
        Binding Capture(const GpuRendererData &source, const GpuMeshData &mesh) const
        {
            Binding binding;
            auto palette = Bind(source);
            if (palette.empty() || mesh.VertexCount <= 0 || mesh.VertexCount > 1250000)
                return binding;
            binding.Count = mesh.VertexCount;
            for (int i = 0; i < mesh.VertexCount; ++i)
                for (int j = 0; j < 4; ++j)
                {
                    float w = mesh.Read(12, i, j);
                    if (!(w > 0 && w <= 1))
                        continue;
                    float bone = mesh.Read(13, i, j);
                    if (!(bone >= 0 && bone < float(palette.size()) && bone == std::floor(bone)))
                        continue;
                    int link = palette[size_t(bone)];
                    if (link >= 0)
                        binding.Weights.push_back({i, link, w});
                }
            return binding;
        }

        // 从已贴合的网格重建中心线。跨材质合并后求解，保持分离布片、饰边和透明层对齐。
        void Include(const Binding &binding, const GpuMeshData &fitted)
        {
            using namespace sim;
            if (binding.Count != fitted.VertexCount || solved_)
                return;
            for (auto [i, link, weight] : binding.Weights)
            {
                auto position = Vector3{fitted.Read(0, i, 0), fitted.Read(0, i, 1), fitted.Read(0, i, 2)};
                if (!(LengthSquared(position) < 4096))
                    continue;
                auto &bone = links_.at(link);
                bone.Center += position * (weight * weight);
                bone.Mass += weight * weight;
            }
        }

        // 自由端受恒力和弹性约束。沿父节点到子节点投影到定长球面，
        // 刚度限制最大弯角。分支点只平移，各支单独求方向，空骨不改变长度。
        void Solve(float gain = 1)
        {
            using namespace sim;
            if (solved_ || !(gain > 0 && gain <= 4))
                return;
            solved_ = true;
            for (const auto &chain : chains_)
            {
                const auto force = chain.Force * (gain * (1 - chain.Elasticity) / std::max(.03f, chain.Elasticity));
                for (size_t j = chain.Begin; j < chain.End; ++j)
                {
                    auto &bone = links_[j];
                    if (bone.Mass < .001f)
                    {
                        if (bone.Parent >= 0 && !links_[bone.Parent].Valid)
                            bone.Parent = links_[bone.Parent].Parent;
                        continue;
                    }
                    bone.Valid = true;
                    bone.Center = bone.Center / bone.Mass;
                    bone.Displaced = bone.Center;
                    auto previous = bone.Parent;
                    while (previous >= 0 && links_[previous].Mass < .001f)
                        previous = links_[previous].Parent;
                    bone.Parent = previous;
                    if (previous < 0)
                        continue;
                    auto &parent = links_[previous];
                    parent.Next = int(j);
                    ++parent.Branches;
                    auto edge = bone.Center - parent.Center;
                    float length = Length(edge);
                    if (length < .002f || length > 5.f)
                    {
                        bone.Displaced += parent.Displaced - parent.Center;
                        continue;
                    }
                    float limit = length * std::min(.42f, (1 - chain.Stiffness) * .7f);
                    auto pull = force * std::min(1.f, limit / std::max(1.e-8f, Length(force)));
                    auto projected = Unit(edge + pull, edge / length) * length;
                    bone.Displaced = parent.Displaced + projected;
                    if (LengthSquared(bone.Displaced - bone.Center) > 4.f)
                    {
                        // 极端或重叠的长链保留参考姿态。
                        for (size_t i = chain.Begin; i <= j; ++i)
                            links_[i].Displaced = links_[i].Center;
                        break;
                    }
                }
                for (size_t j = chain.Begin; j < chain.End; ++j)
                {
                    auto &bone = links_[j];
                    if (!bone.Valid || bone.Branches > 1)
                        continue;
                    int along = bone.Next >= 0 ? bone.Next : bone.Parent;
                    if (along < 0 || !links_[along].Valid)
                        continue;
                    auto &next = links_[along];
                    auto edge = next.Center - bone.Center;
                    if (LengthSquared(edge) > .000004f && LengthSquared(edge) <= 25.f)
                        bone.Direction = FromTo(edge, next.Displaced - bone.Displaced);
                }
            }
        }

        // 使用卡内原始蒙皮权重混合位姿差量。独立骨架保留在成品网格中，继续驱动动画。
        GpuBlendFrame Offsets(const Binding &binding, const GpuMeshData &fitted) const
        {
            using namespace sim;
            GpuBlendFrame frame;
            frame.Weight = 100;
            if (binding.Count != fitted.VertexCount || !solved_)
                return frame;
            size_t k = 0;
            while (k < binding.Weights.size())
            {
                const int i = binding.Weights[k].Vertex;
                auto read = [&](int channel)
                {
                    return Vector3{fitted.Read(channel, i, 0), fitted.Read(channel, i, 1), fitted.Read(channel, i, 2)};
                };
                Vector3 delta{}, normal{}, tangent{};
                float sum = 0;
                auto p = read(0), n = read(1), t = read(2);
                do
                {
                    const auto &entry = binding.Weights[k++];
                    auto &bone = links_.at(entry.Link);
                    if (!bone.Valid)
                        continue;
                    auto local = p - bone.Center;
                    delta += (bone.Displaced - bone.Center + (Rotate(bone.Direction, local) - local)) * entry.Weight;
                    normal += (Rotate(bone.Direction, n) - n) * entry.Weight;
                    tangent += (Rotate(bone.Direction, t) - t) * entry.Weight;
                    sum += entry.Weight;
                } while (k < binding.Weights.size() && binding.Weights[k].Vertex == i);
                if (!(sum > 0 && sum < 1.01f && LengthSquared(delta) <= 4.f && LengthSquared(normal) < 1.f &&
                      LengthSquared(tangent) < 1.f && (LengthSquared(delta) + LengthSquared(normal) > 1.e-11f)))
                    continue;
                frame.Indices.push_back(i);
                frame.Positions.push_back(delta);
                frame.Normals.push_back(Unit(n + normal, n) - n);
                frame.Tangents.push_back(Unit(t + tangent, t) - t);
            }
            return frame;
        }
    };
}
