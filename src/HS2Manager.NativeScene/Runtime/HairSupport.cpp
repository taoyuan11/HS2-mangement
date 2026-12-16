#include "Runtime/HairSupport.h"
#include "Animation/SimulationMath.h"
#include "Character/IndependentRig.h"
#include <algorithm>
#include <map>
#include <set>
#include <tuple>

namespace hs2::independent
{
    using namespace sim;

    namespace
    {
        float Ease(float x)
        {
            x = std::clamp(x, 0.f, 1.f);
            return x * x * (3.f - 2.f * x);
        }

        // 后方高度场只涵盖后颈到肩胛骨的范围。手、前胸和脸不提供后发支撑。
        struct Shoulder
        {
            static constexpr int Width = 39, Height = 37;
            static constexpr float Cell = .12f;
            float Surface[Height][Width];

            Shoulder()
            {
                for (auto &row : Surface)
                    std::fill_n(row, Width, 2.f);
            }

            void Include(Vector3 p)
            {
                if (!(std::abs(p.x) < 2.1f && p.y < .75f && p.y > -3.2f && p.z > -1.6f && p.z < .26f))
                    return;
                float u = p.x / Cell + Width / 2, v = 8 - p.y / Cell;
                int x = int(u + .5f), y = int(v + .5f);
                for (int j = std::max(y - 1, 0); j <= std::min(y + 1, Height - 1); ++j)
                    for (int i = std::max(x - 1, 0); i <= std::min(x + 1, Width - 1); ++i)
                    {
                        float adjacent = (i - u) * (i - u) + (j - v) * (j - v);
                        auto &h = Surface[j][i];
                        h = std::min(h, p.z + .027f * adjacent);
                    }
            }

            float Clearance(Vector3 p, float radius, float turn) const
            {
                float u = p.x / Cell + Width / 2, v = 8 - p.y / Cell;
                if (!(u > 0 && u < Width - 1 && v > 0 && v < Height - 1))
                    return 0;
                int x = int(u), y = int(v);
                float weights = 0, depth = 0;
                for (int j = 0; j <= 1; ++j)
                    for (int i = 0; i <= 1; ++i)
                    {
                        float z = Surface[y + j][x + i];
                        if (z > 1)
                            continue;
                        float w = (1 - std::abs(u - x - i)) * (1 - std::abs(v - y - j));
                        depth += w * z;
                        weights += w;
                    }
                if (weights < .002f)
                    return 0;
                float edge = Ease((.43f - p.y) / .43f) * Ease((p.y + 3.2f) / .95f);
                float pad = .044f + std::min(.092f, .42f * radius);
                float gap = p.z - depth / weights + std::lerp(.019f, pad + .065f, turn);
                return std::max(0.f, gap) * Ease(weights) * edge;
            }
        };
    }

    void HairSupport::Bind(const NativeCharacterScene &scene)
    {
        *this = {};
        if (!scene.Definition || !scene.Bones.contains("cf_J_Head") || !scene.Bones.contains("cf_J_Neck"))
            return;
        head_ = scene.Bones.at("cf_J_Head");
        neck_ = scene.Bones.at("cf_J_Neck");
        std::map<NativeSceneNode *, int> drivers;
        for (auto &s : scene.Definition->Springs)
        {
            if (s.Kind != IndependentSpring::Type::Hair || s.Profile.Fixed || !scene.Bones.contains(s.Bone) ||
                (s.Chain < 0 ? s.Length : s.Shoulder) < .84f)
                continue;
            auto *node = scene.Bones.at(s.Bone);
            int parent = drivers.contains(node->Parent()) ? drivers.at(node->Parent()) : -1;
            drivers.emplace(node, int(drivers_.size()));
            drivers_.push_back({node, parent, s.Radius, 0});
        }
        if (drivers.empty())
            return;
        // 同一体表区域取最靠背后的点，每段头发取最贴近身体的点。装配阶段取样一次。
        std::map<NativeSceneNode *, unsigned> joint;
        std::map<std::tuple<int, int, int>, std::pair<float, Point>> cells;
        std::set<const GpuMeshData *> visited;
        for (const auto &r : scene.Renderers)
        {
            bool body = r->Role == "body";
            if ((!body && r->Role != "hair" && r->Role != "accessory") || !r->Mesh || !r->Source.Skinned ||
                r->Bones.size() != r->Mesh->BindPoses.size() || r->Bones.size() <= Rig::Head ||
                r->Bones[Rig::Head] != head_ || !visited.insert(r->Mesh.get()).second)
                continue;
            auto &m = *r->Mesh;
            if (m.VertexCount <= 0 || m.VertexBytes.size() != sizeof(Vertex) * size_t(m.VertexCount) ||
                (!body && std::none_of(r->Bones.begin(), r->Bones.end(),
                                       [&](auto *b)
                                       {
                                           return drivers.contains(b);
                                       })))
                continue;
            auto head = TransformPoint({}, InverseMatrix(m.BindPoses[Rig::Head]));
            for (int i = 0; i < m.VertexCount; ++i)
            {
                Vertex vertex;
                std::memcpy(&vertex, m.VertexBytes.data() + sizeof(Vertex) * i, sizeof(vertex));
                auto q = vertex.Position - head;
                if (!(q.y < -.52f && q.y > -4.69f && std::abs(q.x) < 2.8f && q.z > -2.8f &&
                      q.z < (body ? .38f : -.28f)))
                    continue;
                Point point;
                float sum = 0, dominant = 0;
                for (int k = 0; k < 4; ++k)
                {
                    float index = vertex.Indices[k], w = vertex.Weights[k];
                    if (!(w > 0 && w <= 1 && index >= 0 && index < r->Bones.size() && index == std::floor(index)))
                        continue;
                    auto *b = r->Bones[size_t(index)];
                    if (!b)
                        continue;
                    auto [id, added] = joint.try_emplace(b, unsigned(joints_.size()));
                    if (added)
                        joints_.push_back(b);
                    point.Weight[k] = w;
                    sum += w;
                    point.Joint[k] = id->second;
                    point.Local[k] = TransformPoint(vertex.Position, m.BindPoses[size_t(index)]);
                    if (auto it = drivers.find(b); it != drivers.end())
                    {
                        point.Influence[k] = it->second;
                        if (w > dominant)
                        {
                            dominant = w;
                            point.Driver = it->second;
                        }
                    }
                }
                if (std::abs(sum - 1.f) > .001f || (!body && dominant < .28f))
                    continue;
                float cell = body ? .078f : .14f;
                auto key = std::tuple{point.Driver, int(std::floor(q.x / cell)), int(std::floor(q.y / cell))};
                float z = body ? -q.z : q.z;
                point.Mobility = Ease((-q.y - .48f) / .7f) * Ease((-q.z - .28f) / .29f);
                auto [entry, inserted] = cells.try_emplace(key, z, point);
                if (!inserted && entry->second.first < z)
                    entry->second = {z, point};
                if (!body)
                    drivers_[point.Driver].Drop = std::max(drivers_[point.Driver].Drop, -q.y);
            }
        }
        for (auto &[_, item] : cells)
            (item.second.Driver < 0 ? skin_ : locks_).push_back(item.second);
        clearance_.resize(drivers_.size());
        correction_.resize(drivers_.size());
        targets_.resize(locks_.size());
        transforms_.resize(joints_.size());
    }

    void HairSupport::Resolve(bool liftingArm)
    {
        if (locks_.empty() || skin_.empty())
            return;
        auto origin = neck_->Position();
        // 转头时侧发会扫过上臂。余量随头相对颈的偏航连续变化，
        // 不让待机时的一处接触把整条骨链长期推离背部。
        auto forward = Rotate(head_->LocalRotation(), {0, 0, 1});
        float turn = Ease(std::abs(forward.x) / .5f);
        const float sweepWeight = Ease((turn - .15f) / .6f);
        // 抬臂会改变背部的有效接触面。只在手臂上举时保留额外间隙，避免改变静态轮廓。
        float reach = 0;
        for (auto *joint : joints_)
            if (liftingArm && (joint->Name == "cf_J_ArmLow01_L" || joint->Name == "cf_J_ArmLow01_R"))
                reach = std::max(reach, Ease((joint->Position().y - origin.y + 1.5f) / 1.3f));
        for (size_t i = 0; i < joints_.size(); ++i)
            transforms_[i] = joints_[i]->WorldMatrix();
        auto pose = [&](const Point &p)
        {
            Vector3 a{};
            for (int k = 0; k < 4; ++k)
                if (p.Weight[k])
                    a += TransformPoint(p.Local[k], transforms_[p.Joint[k]]) * p.Weight[k];
            return a - origin;
        };
        Shoulder back;
        for (const auto &p : skin_)
            back.Include(pose(p));
        for (size_t i = 0; i < locks_.size(); ++i)
        {
            const auto &p = locks_[i];
            auto q = pose(p);
            float shoulder = Ease((std::abs(q.x) - .34f) / 1.1f);
            float sweep = turn * (1.f + .67f * shoulder * sweepWeight) + .21f * reach;
            targets_[i] = back.Clearance(q, drivers_[p.Driver].Radius, sweep) * p.Mobility;
        }

        // 位移约束作用在蒙皮后的点上。分三轮把剩余的距离按权重分给相邻骨骼。
        // 同一段只取最大的反力，避免高密度或重复的发片推动整根发束。
        std::fill(clearance_.begin(), clearance_.end(), 0.f);
        for (int pass = 0; pass < 3; ++pass)
        {
            std::fill(correction_.begin(), correction_.end(), 0.f);
            for (size_t i = 0; i < locks_.size(); ++i)
            {
                if (targets_[i] < .001f)
                    continue;
                const auto &p = locks_[i];
                float delta = targets_[i], norm = 0.f;
                for (int k = 0; k < 4; ++k)
                    if (auto id = p.Influence[k]; id >= 0)
                    {
                        delta -= p.Weight[k] * clearance_[id];
                        norm += p.Weight[k] * p.Weight[k];
                    }
                if (delta > .001f)
                    for (int k = 0; k < 4; ++k)
                        if (auto id = p.Influence[k]; id >= 0)
                            correction_[id] = std::max(correction_[id], delta * p.Weight[k] / std::max(.45f, norm));
            }
            for (size_t j = 0; j < drivers_.size(); ++j)
                clearance_[j] = std::min(1.05f, clearance_[j] + correction_[j]);
            for (size_t j = drivers_.size(); j-- > 0;)
                if (auto parent = drivers_[j].Parent; parent >= 0)
                    clearance_[parent] = std::max(clearance_[parent], std::lerp(.22f, .52f + .15f * sweepWeight, turn) * clearance_[j]);
            for (size_t j = 0; j < drivers_.size(); ++j)
            {
                const auto &d = drivers_[j];
                float previous = d.Parent >= 0 ? clearance_[d.Parent] : 0;
                float influence = Ease((d.Drop - .54f) / .86f);
                clearance_[j] = std::clamp(clearance_[j], previous * std::lerp(.54f, .8f, turn),
                                           previous + std::lerp(.4f, .61f + .17f * sweepWeight, turn) * influence);
            }
        }
        for (size_t j = 0; j < drivers_.size(); ++j)
        {
            const auto &d = drivers_[j];
            float previous = d.Parent >= 0 ? clearance_[d.Parent] : 0;
            float move = clearance_[j] - previous;
            if (std::abs(move) > .0001f)
                d.Node->Position(d.Node->Position() - Vector3{0, 0, move});
        }
    }
}
