#pragma once
#include "Animation/SimulationMath.h"
#include "Animation/IndependentSprings.h"
#include "Runtime/CharacterRuntime.h"
#include "Character/CharacterFraming.h"
#include <algorithm>
#include <set>
#include <map>

namespace hs2::checks
{
    using namespace sim;

    // 对实际可见的蒙皮三角形作线段相交检测。端点接触不是穿透。
    // 这是几何筛查，扣子、缝边等有意接触和透明度仍需查看彩色图。
    class BodySurface
    {
        struct Facet
        {
            Vector3 Point, First, Second, Center;
            size_t Bone = 0;
        };
        struct Box
        {
            Vector3 Lo{FLT_MAX, FLT_MAX, FLT_MAX}, Hi{-FLT_MAX, -FLT_MAX, -FLT_MAX};
            void Add(Vector3 p)
            {
                Lo = {std::min(Lo.x, p.x), std::min(Lo.y, p.y), std::min(Lo.z, p.z)};
                Hi = {std::max(Hi.x, p.x), std::max(Hi.y, p.y), std::max(Hi.z, p.z)};
            }

            bool Overlaps(const Box &b) const
            {
                return Lo.x < b.Hi.x && Hi.x > b.Lo.x && Lo.y < b.Hi.y && Hi.y > b.Lo.y && Lo.z < b.Hi.z &&
                       Hi.z > b.Lo.z;
            }
        };
        struct Branch
        {
            Box Bounds;
            size_t Start, End, A = 0, B = 0;
        };
        std::vector<std::string> bones_{"unknown"};
        std::vector<Facet> facets_;
        std::vector<Branch> tree_;

        size_t Split(size_t lo, size_t hi)
        {
            size_t root = tree_.size();
            Branch node{{}, lo, hi};
            for (size_t i = lo; i < hi; ++i)
            {
                auto &p = facets_[i];
                node.Bounds.Add(p.Point);
                node.Bounds.Add(p.Point + p.First);
                node.Bounds.Add(p.Point + p.Second);
            }
            tree_.push_back(node);
            if (hi - lo > 8)
            {
                auto size = node.Bounds.Hi - node.Bounds.Lo;
                auto axis = size.x > size.y && size.x > size.z ? &Vector3::x : size.y > size.z ? &Vector3::y : &Vector3::z;
                size_t mid = (lo + hi) / 2;
                std::nth_element(facets_.begin() + lo, facets_.begin() + mid, facets_.begin() + hi,
                                 [&](const Facet &a, const Facet &b) { return a.Center.*axis < b.Center.*axis; });
                size_t a = Split(lo, mid), b = Split(mid, hi);
                tree_[root].A = a;
                tree_[root].B = b;
            }
            return root;
        }

        bool Crosses(Vector3 p, Vector3 path, const Box &bounds, size_t root, size_t &contact) const
        {
            const auto &node = tree_.at(root);
            if (!bounds.Overlaps(node.Bounds))
                return false;
            if (node.A)
                return Crosses(p, path, bounds, node.A, contact) || Crosses(p, path, bounds, node.B, contact);
            for (size_t i = node.Start; i < node.End; ++i)
            {
                auto &triangle = facets_[i];
                auto h = Cross(path, triangle.Second);
                float denominator = Dot(triangle.First, h);
                if (std::abs(denominator) < 1.e-9f)
                    continue;
                auto s = p - triangle.Point;
                float u = Dot(s, h) / denominator;
                if (u < 0 || u > 1)
                    continue;
                auto q = Cross(s, triangle.First);
                float v = Dot(path, q) / denominator;
                if (v < 0 || u + v > 1)
                    continue;
                float t = Dot(triangle.Second, q) / denominator;
                if (t > .001f && t < .999f)
                {
                    contact = triangle.Bone;
                    return true;
                }
            }
            return false;
        }

        template <class Use> static void Triangles(const NativeSceneRenderer &renderer, Use use)
        {
            auto vertices = renderer.BakeReferenceMesh().Positions;
            for (auto &p : vertices)
            {
                p = renderer.Node->TransformPoint(p);
                if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                    throw std::runtime_error("非有限蒙皮位置");
            }
            auto &mesh = *renderer.Mesh;
            for (const auto &part : mesh.Submeshes)
            {
                if (part.Topology != 0)
                    continue;
                auto index = [&](int j) { return mesh.Index(size_t(part.FirstIndex) + j) + part.BaseVertex; };
                for (int i = 0; i + 2 < part.IndexCount; i += 3)
                {
                    auto a = index(i), b = index(i + 1), c = index(i + 2);
                    use(vertices.at(a), vertices.at(b), vertices.at(c), std::array<size_t, 3>{size_t(a), size_t(b), size_t(c)});
                }
            }
        }

      public:
        explicit BodySurface(const NativeCharacterScene &scene)
        {
            for (auto &r : scene.Renderers)
                if (r->Visible() && r->Mesh && r->Role == "body")
                {
                    // 服装槽位并不描述身体区域。按实际相交的皮肤三角形记录主骨骼，不能以衣片的骨名代替。
                    auto start = bones_.size();
                    for (auto node : r->Bones)
                        bones_.push_back(node ? node->Name : "unknown");
                    const auto &mesh = *r->Mesh;
                    auto present = [&](int channel)
                    {
                        return std::any_of(mesh.Channels.begin(), mesh.Channels.end(), [&](const auto &ch)
                        { return ch.Semantic == channel && ch.Dimension >= 4; });
                    };
                    bool weighted = !r->Bones.empty() && present(12) && present(13);
                    std::vector<float> sums(r->Bones.size());
                    Triangles(*r, [&](Vector3 a, Vector3 b, Vector3 c, const auto &indices)
                    {
                        float best = 0;
                        size_t joint = 0;
                        if (weighted)
                        {
                            std::fill(sums.begin(), sums.end(), 0.f);
                            for (auto index : indices)
                                for (int i = 0; i < 4; ++i)
                                {
                                    auto w = mesh.Read(12, int(index), i);
                                    if (!(w > 0))
                                        continue;
                                    float bidx = mesh.Read(13, int(index), i);
                                    if (!(bidx >= 0 && bidx < float(sums.size())))
                                        continue;
                                    float value = sums[size_t(bidx)] += w;
                                    if (value > best)
                                    {
                                        joint = start + size_t(bidx);
                                        best = value;
                                    }
                                }
                        }
                        facets_.push_back({a, b - a, c - a, (a + b + c) / 3.f, joint});
                    });
                }
            if (!facets_.empty())
                Split(0, facets_.size());
        }

        Json Measure(const NativeCharacterScene &scene) const
        {
            Json rows = Json::array(), hair = Json::array(), ornaments = Json::array();
            for (auto &r : scene.Renderers)
            {
                if (!r->Visible() || !r->Mesh ||
                    (r->Role != "clothes" && r->Role != "hair" && r->Role != "accessory"))
                    continue;
                bool strand = r->Role == "hair" || (r->Role == "accessory" && !r->Materials.empty() &&
                              r->Materials.front() && r->Materials.front()->Floats.contains("IndependentHair"));
                auto &items = strand ? hair : r->Role == "clothes" ? rows : ornaments;
                size_t checked = 0, crossing = 0;
                double area = 0, crossArea = 0;
                // 相交面积按原始 UV 分箱。动作改变位置但不改变纹理坐标，能逐部件追查接缝。
                std::array<double, 12 * 12> patches{};
                Box contact;
                size_t hit = 0;
                std::map<std::string, double> boneArea;
                const bool hasUV = std::any_of(r->Mesh->Channels.begin(), r->Mesh->Channels.end(),
                                              [](auto &ch) { return ch.Semantic == 4 && ch.Dimension >= 2; });
                auto edge = [&](Vector3 a, Vector3 b)
                {
                    Box bounds;
                    bounds.Add(a);
                    bounds.Add(b);
                    return !tree_.empty() && Crosses(a, b - a, bounds, 0, hit);
                };
                Triangles(*r, [&](Vector3 a, Vector3 b, Vector3 c, const auto &indices)
                {
                    float size = .5f * Length(Cross(b - a, c - a));
                    if (size < 1.e-9f)
                        return;
                    ++checked;
                    area += size;
                    if (edge(a, b) || edge(b, c) || edge(c, a))
                    {
                        ++crossing;
                        crossArea += size;
                        boneArea[bones_.at(hit)] += size;
                        contact.Add((a + b + c) / 3.f);
                        if (hasUV)
                        {
                            auto bin = [&](int axis)
                            {
                                float uv = 0;
                                for (auto i : indices)
                                    uv += r->Mesh->Read(4, int(i), axis) / 3.f;
                                return std::isfinite(uv) ? int(std::clamp(uv * 12, 0.f, 11.f)) : 0;
                            };
                            patches[bin(1) * 12 + bin(0)] += size;
                        }
                    }
                });
                Json regions = Json::array();
                for (int cell = 0; cell < int(patches.size()); ++cell)
                    if (patches[cell] > 0)
                        regions.push_back({cell % 12, cell / 12, patches[cell]});
                items.push_back({{"name", r->Mesh->Name}, {"slot", r->Slot}, {"role", r->Role}, {"triangles", checked},
                                {"crossingTriangles", crossing}, {"area", area}, {"crossingArea", crossArea}});
                if (crossing)
                {
                    auto &row = items.back();
                    row["crossingSkinBones"] = std::move(boneArea);
                    row["contactBounds"] = {{contact.Lo.x, contact.Lo.y, contact.Lo.z},
                                            {contact.Hi.x, contact.Hi.y, contact.Hi.z}};
                    if (hasUV)
                        row["crossingUv12"] = std::move(regions);
                }
            }
            return {{"bodyTriangles", facets_.size()}, {"clothes", std::move(rows)},
                    {"hair", std::move(hair)}, {"accessories", std::move(ornaments)}};
        }
    };

    inline Json MotionReport(NativeCharacterScene &scene, NativeCharacterRuntime &player)
    {
        Json states = Json::array();
        auto visible = [&]()
        {
            std::set<int> clothes, accessories;
            for (const auto &r : scene.Renderers)
            {
                if (!r->Visible())
                    continue;
                if (r->Role == "clothes")
                    clothes.insert(r->Slot);
                if (r->Role == "accessory")
                    accessories.insert(r->Slot);
            }
            return Json{{"clothes", clothes}, {"accessories", accessories}};
        };
        auto baseline = visible();
        auto snapshot = [&]()
        {
            std::vector<Vector3> points;
            for (auto &r : scene.Renderers)
                if (r->Visible() && r->Mesh)
                    for (auto p : r->BakeReferenceMesh().Positions)
                        points.push_back(r->Node->TransformPoint(p));
            return points;
        };
        player.Motion({"builtin", "idle"});
        player.Update(0);
        auto start = snapshot();
        player.Motion({"builtin", "mannequin"});
        player.Update(0);
        std::map<std::string, Vector3> anchors;
        for (auto &spring : scene.Definition->Springs)
            anchors[spring.Bone] = scene.Bones.at(spring.Bone)->LocalPosition();
        player.Motion({"builtin", "idle"});
        for (int mode : {0, 1, 2, 1, 0})
        {
            player.Visibility({mode, true});
            player.Update(.74f);
            states.push_back({{"mode", mode}, {"visible", visible()}});
            player.Visibility({mode, false});
            if (!visible().at("accessories").empty())
                throw std::runtime_error("关闭配饰后仍有可见挂件");
        }
        player.Visibility({0, true});
        if (baseline != visible())
            throw std::runtime_error("换装未还原原始槽位可见性");
        Json poses = Json::object();
        struct Sample
        {
            std::string Key, Clip;
            float Time;
        };
        const Sample samples[] = {{"idle", "idle", 0}, {"look", "look", 1.07f}, {"wave", "wave", 1.07f},
                                  {"mannequin", "mannequin", 1.07f}, {"breath", "idle", .72f},
                                  {"lookOtherSide", "look", 3.25f}, {"waveRaised", "wave", 1.57f}};
        for (const auto &sample : samples)
        {
            player.Motion({"builtin", sample.Clip});
            player.Update(sample.Time);
            auto data = BodySurface(scene).Measure(scene);
            data["time"] = sample.Time;
            data["clip"] = sample.Clip;
            // 同一姿势旁路次级骨骼，比较原始顶点与动力学顶点。骨骼旋转但权重为零也会被发现。
            Json springs = Json::array();
            for (auto &spring : scene.Definition->Springs)
            {
                auto *bone = scene.Bones.at(spring.Bone);
                auto current = bone->LocalRotation();
                auto offset = bone->LocalPosition();
                auto rest = anchors.at(spring.Bone);
                float peak = 0;
                size_t count = 0;
                for (const auto &r : scene.Renderers)
                {
                    if (!r->Visible() || std::find(r->Bones.begin(), r->Bones.end(), bone) == r->Bones.end())
                        continue;
                    auto moved = r->BakeReferenceMesh();
                    bone->RestoreLocalTransform(rest, {0, 0, 0, 1}, bone->LocalScale());
                    auto fixed = r->BakeReferenceMesh();
                    bone->RestoreLocalTransform(offset, current, bone->LocalScale());
                    for (size_t j = 0; j < fixed.Positions.size(); ++j)
                    {
                        float delta = Length(moved.Positions.at(j) - fixed.Positions[j]);
                        if (!std::isfinite(delta))
                            throw std::runtime_error("次级骨骼产生非有限顶点");
                        if (delta > 1.e-5f)
                            ++count;
                        peak = std::max(peak, delta);
                    }
                }
                springs.push_back({{"name", spring.Bone}, {"sourceCount", spring.Profile.Samples},
                                   {"shift", Length(offset - rest)}, {"joint", {rest.x, rest.y, rest.z}},
                                   {"length", spring.Length}, {"moved", count}, {"maximum", peak},
                                   {"chain", spring.Chain}, {"arc", spring.Arc}, {"inertia", spring.Inertia},
                                   {"radius", spring.Radius}, {"elasticity", spring.Profile.Elasticity},
                                   {"damping", spring.Profile.Damping}, {"stiffness", spring.Profile.Stiffness}});
            }
            data["springs"] = std::move(springs);
            auto bounds = MeasureDrawnBounds(scene);
            data["bounds"] = {bounds.Extents.x, bounds.Extents.y, bounds.Extents.z};
            poses[sample.Key] = std::move(data);
        }
        player.Motion({"builtin", "idle"});
        player.Update(0);
        auto end = snapshot();
        if (start.size() != end.size())
            throw std::runtime_error("循环动作后可见顶点数不一致");
        float drift = 0;
        for (size_t i = 0; i < end.size(); ++i)
            drift = std::max(drift, Length(start[i] - end[i]));
        return {{"visibility", std::move(states)}, {"poses", std::move(poses)},
                {"vertices", start.size()}, {"maxResetDrift", drift}};
    }
}
