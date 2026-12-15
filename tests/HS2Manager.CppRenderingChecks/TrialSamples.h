#pragma once
#include "MakerScore.h"
#include "Character/CharacterDefinition.h"
#include "Character/IndependentEnvelope.h"
#include "Animation/SimulationMath.h"
#include "Pipeline/IndependentFrame.h"
#include <map>

namespace hs2::trial
{
    // Diagnostic correspondences for the independent pose. There is no reference image input.
    // The GPU part pass rejects occluded regions. Within each part, select the closest triangle
    // at a sparse grid of pixel centres and interpolate attributes with perspective correction.
    // A transparent mesh can still have overlapping layers of the same part, so these are proposals.
    struct SurfaceSamples
    {
        struct Row
        {
            float X{}, Y{}, Part{}, Mesh{};
            Vector3 World{}, Rest{};
            Vector2 UV{};
            float Weights[4]{}, Bones[4]{};
        };
        static_assert(sizeof(Row) == 20 * sizeof(float));

        struct Hit
        {
            float InverseDepth{};
            int Part{};
            Row Sample;
        };
        struct Point
        {
            Vector3 World{};
            float X{}, Y{}, Z{};
        };

        PixelRegion Rect;
        int Step, Width, Height;
        Matrix4x4 View;
        float Focal, Near, Far;
        std::vector<Hit> Grid;
        std::map<std::string, int> Joints;

        SurfaceSamples(const NativeRenderCamera &cam, const PixelRegion &rect, int step, std::span<const uint8_t> parts,
                       const NativeCharacterScene &scene)
            : Rect(rect), Step(step), View(cam.View()), Near(cam.Near), Far(cam.Far)
        {
            if (step < 2 || step > 32)
                throw std::invalid_argument("The diagnostic grid step must be between 2 and 32 pixels");
            Width = (rect.Right - rect.Left + step - 1) / step;
            Height = (rect.Bottom - rect.Top + step - 1) / step;
            const auto box = rect.Box();
            if (parts.size() != size_t(box.right - box.left) * (box.bottom - box.top))
                throw std::invalid_argument("Incorrect label image dimensions");
            Focal = cam.Projection(float(rect.Width) / rect.Height)._22 * rect.Height * .5f;
            Grid.resize(size_t(Width) * Height);
            for (int y = 0; y < Height; ++y)
                for (int x = 0; x < Width; ++x)
                    Grid[y * Width + x].Part =
                        parts[(rect.Top + y * Step - box.top) * (box.right - box.left) + (rect.Left + x * Step - box.left)];
            for (const auto &[name, _] : scene.Bones)
                Joints.emplace(name, 0);
            int index = 0;
            for (auto &[_, id] : Joints)
                id = index++;
        }

        static int Label(const NativeSceneRenderer &r)
        {
            if (r.Role == "head")
                return 1;
            if (r.Role == "face")
                return r.Slot == 0 ? 2 : 7;
            if (r.Role == "body")
                return 3;
            if (r.Role == "hair" || (!r.Materials.empty() && r.Materials[0]->Floats.contains("IndependentHair")))
                return 4;
            return r.Role == "clothes" ? 5 : 6;
        }

        void Raster(const NativeSceneRenderer &r, size_t meshIndex, Json &info)
        {
            if (!r.Mesh || !r.Visible() || r.ShadowCasting == 3 || r.Mesh->IndexBytes.empty() ||
                !r.Source.Skinned || r.Bones.empty() || r.GlowLayer)
                return;
            const int label = Label(r);
            const auto &m = *r.Mesh;
            std::vector<int> joints;
            for (auto *bone : r.Bones)
                joints.push_back(Joints.at(bone->Name));
            const auto posed = r.Deform();
            const auto world = r.Node->WorldMatrix();
            std::vector<Point> points(posed.Positions.size());
            Vector3 low{}, high{};
            for (size_t i = 0; i < points.size(); ++i)
            {
                auto &p = points[i];
                p.World = TransformPoint(posed.Positions[i], world);
                const auto &v = p.World;
                if (!i)
                    low = high = v;
                low = {std::min(low.x, v.x), std::min(low.y, v.y), std::min(low.z, v.z)};
                high = {std::max(high.x, v.x), std::max(high.y, v.y), std::max(high.z, v.z)};
                const auto view = TransformPoint(p.World, View);
                if (-view.z < Near || -view.z > Far)
                    continue;
                p.Z = -view.z;
                p.X = (Rect.Width * .5f + Focal * view.x / p.Z - Rect.Left - .5f) / Step;
                p.Y = (Rect.Height * .5f - Focal * view.y / p.Z - Rect.Top - .5f) / Step;
                if (!std::isfinite(p.X) || !std::isfinite(p.Y))
                    p.Z = 0;
            }
            if (!points.empty())
                info["bounds"] = {low.x, low.y, low.z, high.x, high.y, high.z};
            for (const auto &sub : m.Submeshes)
            {
                if (sub.Topology != 0)
                    continue;
                for (int t = 0; t + 2 < sub.IndexCount; t += 3)
                {
                    std::array<int, 3> index;
                    for (int j = 0; j < 3; ++j)
                        index[j] = int(m.Index(size_t(sub.FirstIndex) + t + j)) + sub.BaseVertex;
                    const auto &a = points.at(index[0]), &b = points.at(index[1]), &c = points.at(index[2]);
                    if (a.Z <= 0 || b.Z <= 0 || c.Z <= 0)
                        continue;
                    auto left = std::max(0.f, std::ceil(std::min({a.X, b.X, c.X})));
                    auto right = std::min(float(Width - 1), std::floor(std::max({a.X, b.X, c.X})));
                    auto top = std::max(0.f, std::ceil(std::min({a.Y, b.Y, c.Y})));
                    auto bottom = std::min(float(Height - 1), std::floor(std::max({a.Y, b.Y, c.Y})));
                    if (left > right || top > bottom)
                        continue;
                    float bx = b.X - a.X, by = b.Y - a.Y, cx = c.X - a.X, cy = c.Y - a.Y;
                    float det = bx * cy - by * cx;
                    if (std::abs(det) < 1.e-8f)
                        continue;
                    for (int y = int(top); y <= int(bottom); ++y)
                        for (int x = int(left); x <= int(right); ++x)
                        {
                            auto &hit = Grid[y * Width + x];
                            if (hit.Part != label)
                                continue;
                            float dx = x - a.X, dy = y - a.Y;
                            float v = (dx * cy - dy * cx) / det, w = (bx * dy - by * dx) / det, u = 1 - v - w;
                            if (std::min({u, v, w}) < -.0001f)
                                continue;
                            float z = u / a.Z + v / b.Z + w / c.Z;
                            if (!(z > hit.InverseDepth))
                                continue;
                            hit.InverseDepth = z;
                            hit.Sample = Interpolate(m, index, points, joints, {u / a.Z / z, v / b.Z / z, w / c.Z / z});
                            hit.Sample.X = float(Rect.Left + x * Step);
                            hit.Sample.Y = float(Rect.Top + y * Step);
                            hit.Sample.Part = float(label);
                            hit.Sample.Mesh = float(meshIndex);
                        }
                }
            }
        }

        static Row Interpolate(const GpuMeshData &m, const std::array<int, 3> &index, std::span<const Point> points,
                               const std::vector<int> &joints, std::array<float, 3> ratios)
        {
            using namespace sim;
            Row row;
            std::array<std::pair<float, int>, 12> weights{};
            size_t size = 0;
            for (int j = 0; j < 3; ++j)
            {
                auto i = index[j];
                row.World += points[i].World * ratios[j];
                row.Rest += Vector3{m.Read(0, i, 0), m.Read(0, i, 1), m.Read(0, i, 2)} * ratios[j];
                row.UV.x += m.Read(4, i, 0) * ratios[j];
                row.UV.y += m.Read(4, i, 1) * ratios[j];
                for (int k = 0; k < 4; ++k)
                {
                    auto value = m.Read(12, i, k) * ratios[j];
                    if (value <= 0)
                        continue;
                    int bone = joints.at(size_t(m.Read(13, i, k)));
                    size_t entry = 0;
                    while (entry < size && weights[entry].second != bone)
                        ++entry;
                    if (entry == size)
                        weights[size++].second = bone;
                    weights[entry].first += value;
                }
            }
            std::partial_sort(weights.begin(), weights.begin() + 4, weights.end(), std::greater<>{});
            float sum = 0;
            for (size_t k = 0; k < 4; ++k)
                sum += weights[k].first;
            for (size_t k = 0; k < 4; ++k)
            {
                row.Weights[k] = weights[k].first / std::max(sum, .00001f);
                row.Bones[k] = float(weights[k].second);
            }
            return row;
        }

        Json Save(const fs::path &path, const NativeCharacterScene &scene, const independent::SlotEnvelopes &bounds)
        {
            auto joints = Json::array(), meshes = Json::array();
            for (const auto &[name, id] : Joints)
            {
                const auto node = scene.Bones.at(name);
                auto p = node->Position();
                joints.push_back({{"name", name}, {"index", id}, {"position", {p.x, p.y, p.z}}});
            }
            for (const auto &r : scene.Renderers)
            {
                // Use rendering properties to compare the same kinds of materials across packages.
                // Asset names or source paths are never model inputs.
                Json info = {{"role", r->Role}, {"slot", r->Slot}, {"part", bool(r->Part)},
                             {"normal", bool(r->NormalMap)}, {"surface", bool(r->SurfaceMap)},
                             {"finish", bool(r->FinishMap)}, {"glow", bool(r->GlowLayer)},
                             {"reflection", bool(r->ReflectionCube)}, {"refraction", bool(r->RefractionCube)},
                             {"mantle", r->Mantle}, {"brim", r->Brim}, {"frontDrape", r->FrontDrape},
                             {"sole", r->FittedSole}, {"vertices", r->Mesh ? r->Mesh->VertexCount : 0}};
                if (r->StrandDetail)
                {
                    const auto &t = r->StrandDetailUV;
                    info["strandDetail"] = {t.x, t.y, t.z, t.w, r->StrandRelief.x, r->StrandRelief.y};
                }
                if (r->Role == "accessory" && r->Part)
                    info["mount"] = r->Part->Parameters.String("parentKey");
                if (auto box = bounds.Get(*r); box.Valid)
                    info["slotBounds"] = {box.Low.x, box.Low.y, box.Low.z, box.High.x, box.High.y, box.High.z};
                Raster(*r, meshes.size(), info);
                // Distinguish binary alpha masks, gradients and opaque pigment maps. Sampling
                // the texture independently of raster coverage also counts discarded fragments.
                if (auto &t = r->Diffuse; t && t->Format == 4 && t->Width > 0 && t->Height > 0 &&
                    t->Bytes.size() / 4 >= size_t(t->Width) * t->Height)
                {
                    std::array<int, 18> histogram{};
                    for (size_t y = 0; y < 64; ++y)
                        for (size_t x = 0; x < 64; ++x)
                        {
                            size_t u = (2 * x + 1) * t->Width / 128;
                            size_t v = (2 * y + 1) * t->Height / 128;
                            int a = t->Bytes[4 * (v * t->Width + u) + 3];
                            ++histogram[a == 0 ? 0 : a == 255 ? 17 : 1 + a / 16];
                        }
                    info["alpha"] = histogram;
                }
                if (!r->Materials.empty() && r->Materials.front())
                {
                    const auto &material = *r->Materials.front();
                    info["queue"] = material.Queue;
                    auto &values = info["parameters"] = Json::object();
                    for (const char *key : {"_Mode", "_CullMode", "_Cull", "_Cutoff", "_Glossiness", "_Metallic", "_BumpScale",
                                            "_Translucency", "_DetailNormalMapScale", "_EmissionStrength",
                                            "_ReflectStrength", "_GlossMapScale", "_HairGloss",
                                            "IndependentHair", "IndependentOrnament", "IndependentUndyed",
                                            "IndependentCutoff", "IndependentSheerKnit", "IndependentScalp",
                                            "_HairThickness", "_HighLight", "IndependentHairMetal", "IndependentLocks",
                                            "IndependentStrandMask", "IndependentStrandFallback", "IndependentStrandGradient",
                                            "IndependentStrandRidges", "IndependentStrandIds", "IndependentStrandInset",
                                            "_SrcBlend", "_DstBlend", "_ZWrite", "_AlphaEx", "_DitherSwitch",
                                            "IndependentFringeLock", "IndependentFringeRoot", "IndependentStrandVariation",
                                            "IndependentDyeOpacity", "IndependentVeil", "IndependentPile"})
                        if (auto it = material.Floats.find(key); it != material.Floats.end() && std::isfinite(it->second))
                            values[key] = it->second;
                }
                meshes.push_back(std::move(info));
            }
            std::vector<Row> samples;
            size_t visible = 0;
            for (const auto &hit : Grid)
                if (hit.Part >= 1 && hit.Part <= 7)
                {
                    ++visible;
                    if (hit.InverseDepth > 0)
                        samples.push_back(hit.Sample);
                }
            WriteAtomic(path, {reinterpret_cast<const uint8_t *>(samples.data()), samples.size() * sizeof(Row)});
            return {{"count", samples.size()}, {"visible", visible}, {"step", Step}, {"joints", joints}, {"meshes", meshes}};
        }
    };
}
