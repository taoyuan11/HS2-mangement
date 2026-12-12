#include "Character/IndependentFitting.h"
#include "Common/Core.h"
#include "Character/IndependentAppearance.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace hs2::independent
{
    using namespace sim;

    namespace
    {
        float Smooth(float t)
        {
            t = std::clamp(t, 0.f, 1.f);
            return t * t * (3 - 2 * t);
        }

        bool IsClothing(const NativeSceneRenderer &r)
        {
            return r.Role == "clothes" && r.Part &&
                   (r.Part->Prefab.Bundle != "builtin" || r.Part->Prefab.Asset == "mandarin") && r.Mesh &&
                   r.Mesh->VertexBytes.size() == sizeof(Vertex) * r.Mesh->VertexCount;
        }

        Vertex Read(const GpuMeshData &mesh, int idx)
        {
            Vertex v;
            std::memcpy(&v, mesh.VertexBytes.data() + sizeof(Vertex) * idx, sizeof(Vertex));
            return v;
        }

        void Write(GpuMeshData &mesh, int idx, const Vertex &v)
        {
            std::memcpy(mesh.VertexBytes.data() + sizeof(Vertex) * idx, &v, sizeof(Vertex));
        }

        struct Sample
        {
            Vector3 Point, Normal;
        };

        // 把衣物的修正限制在附近的体表，保留裙摆、扣件、绑带等原有形状。
        struct SkinSurface
        {
            static constexpr float Cell = .30f;
            std::unordered_map<int, std::vector<Sample>> Cells;

            static int Key(Vector3 p)
            {
                return int(std::floor(p.x / Cell)) + int(std::floor(p.z / Cell)) * 512 +
                       int(std::floor(p.y / Cell)) * 512 * 512;
            }

            SkinSurface(const std::vector<Vector3> &body, std::span<const Corner> corners,
                        std::span<const unsigned> indices)
            {
                auto each = [&](auto callback)
                {
                    for (size_t t = 0; t + 2 < indices.size(); t += 3)
                    {
                        auto vertex = [&](size_t i)
                        {
                            auto idx = indices[i];
                            if (idx >= corners.size() || corners[idx].Index >= body.size())
                                throw std::runtime_error("内置体表索引无效");
                            return corners[idx].Index;
                        };
                        callback(vertex(t), vertex(t + 1), vertex(t + 2));
                    }
                };
                std::vector<Vector3> normals(body.size());
                each(
                    [&](unsigned a, unsigned b, unsigned c)
                    {
                        auto n = Cross(body[b] - body[a], body[c] - body[a]);
                        normals[a] += n;
                        normals[b] += n;
                        normals[c] += n;
                    });
                for (auto &n : normals)
                    n = Unit(n);
                each(
                    [&](unsigned a, unsigned b, unsigned c)
                    {
                        auto ab = body[b] - body[a], ac = body[c] - body[a];
                        int steps = std::clamp(int(std::ceil(std::max(Length(ab), Length(ac)) / .058f)), 1, 20);
                        for (int i = 0; i <= steps; ++i)
                            for (int j = 0; j <= steps - i; ++j)
                            {
                                float x = float(i) / steps, y = float(j) / steps;
                                auto p = body[a] + ab * x + ac * y;
                                auto n = Unit(normals[a] * (1 - x - y) + normals[b] * x + normals[c] * y);
                                Cells[Key(p)].push_back({p, n});
                            }
                    });
            }

            Vector3 Offset(Vector3 p, float gap, bool close, bool layered = false) const
            {
                float best = Cell * Cell;
                const Sample *nearest = nullptr;
                if (!std::isfinite(LengthSquared(p)) || LengthSquared(p) > 50 * 50)
                    return {};
                auto center = Key(p);
                for (int y = -1; y <= 1; ++y)
                    for (int z = -1; z <= 1; ++z)
                        for (int x = -1; x <= 1; ++x)
                        {
                            auto it = Cells.find(center + x + z * 512 + y * 512 * 512);
                            if (it == Cells.end())
                                continue;
                            for (auto &sample : it->second)
                            {
                                float dist = LengthSquared(p - sample.Point);
                                if (dist < best)
                                {
                                    best = dist;
                                    nearest = &sample;
                                }
                            }
                        }
                if (!nearest)
                    return {};
                float delta = gap - Dot(p - nearest->Point, nearest->Normal);
                if (layered)
                {
                    // 软化外装的碰撞边界，保留同一网格中腰带、锁扣和面料之间的厚度。
                    // 直接投影会把靠近皮肤的多层顶点挤到同一深度，产生交错的斑块。
                    float depth = delta - .037f;
                    float push = .5f * (depth + std::sqrt(depth * depth + .011f));
                    delta = std::lerp(delta, push, Smooth((Cell - std::sqrt(best)) / .068f));
                }
                return nearest->Normal * std::clamp(delta, close ? -.165f : 0.f, .29f);
            }
        };

        void Elevate(Vector3 &v, const Rig &rig)
        {
            float amount = Smooth((3.25f - v.y) / 2.66f);
            if (amount == 0)
                return;
            float side = v.x > 0 ? 1.f : -1.f;
            float ankle = std::abs(rig.Rest[side > 0 ? 10 : 16].x);
            // 前掌沿着鞋床下落，脚趾向鞋尖收拢。袜子使用完全相同的曲线。
            float front = Smooth((v.z - .10f) / 1.10f);
            float toe = Smooth((v.z - 1.f) / .56f);
            float taper = std::lerp(.77f, .56f, toe);
            float height = v.y * std::lerp(.96f, .38f, toe) + std::lerp(.565f, .116f, front);
            v.z = std::lerp(v.z, v.z * .756f - .152f, amount);
            v.x = std::lerp(v.x, side * ankle + (v.x - side * ankle) * taper - side * (.109f + .021f * toe), amount);
            v.y = std::lerp(v.y, height, amount);
        }

        void Project(const SkinSurface &surface, GpuMeshData &m, int slot, const Rig &rig, bool heels,
                     std::stop_token token)
        {
            std::vector<Vector3> delta(m.VertexCount), sum(m.VertexCount);
            std::vector<unsigned> count(m.VertexCount);
            bool close = slot == 5 || slot == 6;
            for (int i = 0; i < m.VertexCount; ++i)
            {
                if (i % 4096 == 0)
                    CheckCancelled(token);
                auto v = Read(m, i);
                if (heels && close)
                {
                    Elevate(v.Position, rig);
                    Write(m, i, v);
                }
                float gap = close ? (slot == 6 ? .071f : .051f) : slot == 2 ? .034f : .065f;
                // 细肩带的线段可能跨过颈肩凸面，较长的边需要额外的插值余量。
                float strap = slot == 2 ? Smooth((v.Position.y - rig.Rest[5].y + .23f) / .30f) : 0.f;
                auto shift = surface.Offset(v.Position, gap + strap * .049f, close, slot == 0 || slot == 1);
                if (strap > 0 && LengthSquared(shift) > .00001f)
                    shift += surface.Offset(v.Position + shift, gap + strap * .049f, false);
                delta[i] = shift;
            }
            // 邻点之间平滑过渡。保留必要的法向外移，避免薄面在大三角形中间重新陷入。
            for (int pass = 0; pass < 2; ++pass)
            {
                std::fill(count.begin(), count.end(), 0u);
                std::fill(sum.begin(), sum.end(), Vector3{});
                for (auto &sub : m.Submeshes)
                {
                    if (sub.Topology != 0)
                        continue;
                    for (int i = 0; i + 2 < sub.IndexCount; i += 3)
                    {
                        unsigned id[3]{};
                        for (int j = 0; j < 3; ++j)
                        {
                            id[j] = m.Index(size_t(sub.FirstIndex) + i + j) + sub.BaseVertex;
                            if (id[j] >= delta.size())
                                throw std::runtime_error("服饰三角形索引无效");
                        }
                        for (int j = 0; j < 3; ++j)
                        {
                            sum[id[j]] += delta[id[(j + 1) % 3]] + delta[id[(j + 2) % 3]];
                            count[id[j]] += 2;
                        }
                    }
                }
                for (int i = 0; i < m.VertexCount; ++i)
                    if (count[i])
                    {
                        auto avg = sum[i] / float(count[i]);
                        auto t = LengthSquared(avg) > LengthSquared(delta[i]) ? .66f : .12f;
                        delta[i] = delta[i] * (1 - t) + avg * t;
                    }
            }
            for (int i = 0; i < m.VertexCount; ++i)
            {
                auto v = Read(m, i);
                auto rest = v.Position;
                v.Position += delta[i];
                if (close)
                {
                    v.Position += surface.Offset(v.Position, slot == 6 ? .069f : .049f, false);
                    // 袜子的前掌顶点稀疏，局部投影可能把脚尖收进袜口。在抬跟坐标内补偿横向余量和鞋尖长度。
                    if (heels && rest.y < 1.55f)
                    {
                        auto &p = v.Position;
                        float side = p.x < 0.f ? -1.f : 1.f;
                        float ankle = std::abs(rig.Rest[side > 0 ? 10 : 16].x);
                        float amount = Smooth((1.48f - rest.y) / .70f);
                        p.x += side * amount * (.072f + .052f * (std::abs(p.x) - ankle));
                        p += surface.Offset(p, .034f, false) * amount;
                        // 脚趾之间的狭小间隙会导致最近点落在不同脚趾上。袜尖保留原有弧面，连续包住前掌。
                        float front = amount * Smooth((rest.z - .67f) / .35f);
                        float center = side * (ankle - .11f);
                        auto cap = rest;
                        cap.x = center + (rest.x - center) * 1.3f + side * .072f;
                        cap.z += .127f;
                        cap.y = std::clamp(.155f + (rest.y - .179f) * 2.38f, .074f, .283f);
                        p = p * (1 - front) + cap * front;
                    }
                }
                Write(m, i, v);
            }
        }
    }

    // 在参考姿势中沿边拟合三次曲线。相邻面共享中点，拆分的 UV 接缝仍使用相同的空间位置。
    void RefineSkin(GpuMeshData &mesh, std::stop_token token)
    {
        if (mesh.IndexBytes.empty())
            return;
        if (mesh.IndexSize != 4 || mesh.IndexBytes.size() % 12 || mesh.Submeshes.size() != 1 ||
            mesh.VertexBytes.size() != size_t(mesh.VertexCount) * sizeof(Vertex))
            throw std::runtime_error("内置体表拓扑无效");
        std::vector<Vertex> vertices(mesh.VertexCount);
        std::memcpy(vertices.data(), mesh.VertexBytes.data(), mesh.VertexBytes.size());
        std::vector<unsigned> triangles;
        triangles.reserve(mesh.IndexBytes.size());
        std::unordered_map<uint64_t, unsigned> edges;
        std::vector<std::pair<unsigned, unsigned>> pairs;
        auto point = [&](unsigned a, unsigned b)
        {
            if (b < a)
                std::swap(a, b);
            auto [it, added] = edges.try_emplace((uint64_t(a) << 32) | b, unsigned(vertices.size()));
            if (!added)
                return it->second;
            auto &p = vertices.at(a), &q = vertices.at(b);
            Vector3 d = q.Position - p.Position;
            float length = Length(d);
            Vector3 n = Unit(p.Normal + q.Normal, p.Normal);
            Vector3 offset = (q.Normal * Dot(q.Normal, d) - p.Normal * Dot(p.Normal, d)) * .134f;
            float radius = std::min(.022f, .085f * length);
            float smooth = Smooth((Dot(p.Normal, q.Normal) - .15f) * 2);
            Vertex v;
            v.Position = (p.Position + q.Position) * .5f +
                         offset * (smooth * std::min(1.f, radius / std::max(.000001f, Length(offset))));
            v.Normal = Unit(n - d * (.35f * smooth * Dot(n, d) / std::max(.000001f, LengthSquared(d))), n);
            auto tangent = Unit(Cross({0, 1, 0}, v.Normal), {1, 0, 0});
            v.Tangent = {tangent.x, tangent.y, tangent.z, 1};
            v.UV = {(p.UV.x + q.UV.x) * .5f, (p.UV.y + q.UV.y) * .5f};
            std::array<float, Rig::Joints> weights{};
            for (int j = 0; j < 4; ++j)
            {
                weights.at(size_t(p.Indices[j])) += p.Weights[j];
                weights.at(size_t(q.Indices[j])) += q.Weights[j];
            }
            if (!Rig::SetWeights(v, weights))
                throw std::runtime_error("内置体表蒙皮权重无效");
            vertices.push_back(v);
            pairs.emplace_back(a, b);
            return it->second;
        };
        for (size_t i = 0; i < mesh.IndexBytes.size() / 4; i += 3)
        {
            if (i % 3072 == 0)
                CheckCancelled(token);
            unsigned a = mesh.Index(i), b = mesh.Index(i + 1), c = mesh.Index(i + 2);
            unsigned ab = point(a, b), bc = point(b, c), ca = point(c, a);
            triangles.insert(triangles.end(), {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca});
        }
        // 内置形变只含位移。把稀疏的眼睑和脸部变化插值到中点，使眨眼及导出后的表情保持连续。
        for (auto &shape : mesh.BlendShapes)
            for (auto &frame : shape.Frames)
            {
                CheckCancelled(token);
                std::vector<Vector3> offsets(mesh.VertexCount);
                for (size_t i = 0; i < frame.Indices.size(); ++i)
                    offsets.at(frame.Indices[i]) = frame.Positions.at(i);
                unsigned index = unsigned(mesh.VertexCount);
                for (auto [a, b] : pairs)
                {
                    auto delta = (offsets.at(a) + offsets.at(b)) * .5f;
                    if (LengthSquared(delta) > 1.e-14f)
                    {
                        frame.Indices.push_back(index);
                        frame.Positions.push_back(delta);
                    }
                    ++index;
                }
                frame.Normals.resize(frame.Indices.size());
                frame.Tangents.resize(frame.Indices.size());
            }
        mesh.VertexCount = int(vertices.size());
        mesh.VertexBytes.resize(vertices.size() * sizeof(Vertex));
        std::memcpy(mesh.VertexBytes.data(), vertices.data(), mesh.VertexBytes.size());
        mesh.IndexBytes.resize(triangles.size() * sizeof(unsigned));
        std::memcpy(mesh.IndexBytes.data(), triangles.data(), mesh.IndexBytes.size());
        mesh.Submeshes = {{0, int(triangles.size())}};
        mesh.Validate();
    }

    void BuildLegwear(NativeSceneRenderer &renderer, const Rig &rig, const NativeSceneRenderer &model,
                      const Parameter &info, Vector4 skin, std::span<const unsigned> bodyIndices)
    {
        // 使用已校正鞋跟的下肢网格。沿用原蒙皮及完整下肢索引，使隐藏长裤时的网面仍然连续。
        const auto &source = *model.Mesh;
        auto mesh = std::make_shared<GpuMeshData>();
        renderer.Mesh = mesh;
        const bool shorts = renderer.Slot == 3;
        mesh->Name = shorts ? "strap_shorts" : "tights";
        mesh->IndexSize = 4;
        std::vector<Vertex> vertices;
        std::vector<unsigned> indices;
        std::vector<int> remap(source.VertexCount, -1);
        for (int i = 0; i < source.VertexCount; ++i)
        {
            auto v = Read(source, i);
            float relative = v.Position.y - rig.Rest[0].y;
            if (std::abs(v.Position.x) > 2.8f || relative > (shorts ? 1.78f : .27f) || (shorts && relative < -1.74f))
                continue;
            if (shorts)
            {
                // 斜带在人物体表的局部坐标中裁切，随腰围和体型变化，不依赖游戏的 UV。
                float height = -1.16f + 2.32f * Smooth((std::abs(v.Position.x) - .39f) / .89f);
                v.UV = {std::clamp(.5f + relative * .30f, .01f, .99f),
                        std::clamp(.5f + (relative - height) * .18f, .01f, .99f)};
            }
            v.Position += v.Normal * (shorts ? .029f : .012f);
            remap[i] = int(vertices.size());
            vertices.push_back(v);
        }
        for (size_t i = 0; i + 2 < bodyIndices.size(); i += 3)
        {
            int a = remap.at(bodyIndices[i]), b = remap.at(bodyIndices[i + 1]), c = remap.at(bodyIndices[i + 2]);
            if (a >= 0 && b >= 0 && c >= 0)
                indices.insert(indices.end(), {unsigned(a), unsigned(b), unsigned(c)});
        }
        if (indices.empty())
            return;
        mesh->IndexBytes.resize(indices.size() * 4);
        std::memcpy(mesh->IndexBytes.data(), indices.data(), mesh->IndexBytes.size());
        mesh->Submeshes = {{0, int(indices.size())}};
        rig.SetMesh(renderer, vertices);
        mesh->Validate();
        auto texture = std::make_shared<GpuTextureData>();
        auto color = Color(ItemAt(info.Get("colorInfo"), 0).Get("baseColor"));
        if (shorts)
        {
            texture->Width = texture->Height = 256;
            texture->Format = 4;
            texture->Bytes.resize(256 * 256 * 4);
            for (int y = 0; y < 256; ++y)
                for (int x = 0; x < 256; ++x)
                {
                    auto pixel = texture->Bytes.data() + 4 * (256 * y + x);
                    float fiber = 212.f + 15.f * std::cos(float(x + y) * 2.2f);
                    pixel[0] = uint8_t(15.f + fiber * color.x);
                    pixel[1] = uint8_t(15.f + fiber * color.y);
                    pixel[2] = uint8_t(15.f + fiber * color.z);
                    // 下缘在三角形内按贴图裁切，避免大腿处出现沿顶点分布的尖角。
                    bool strap = std::abs(y - 128) < 5;
                    pixel[3] = x >= 70 && (strap || x < 111) ? 255 : 0;
                }
            texture->WrapU = texture->WrapV = 1;
        }
        else
        {
            // 在底图上合成织物，半透明外观不依赖三角形绘制顺序。
            *texture = *model.Diffuse;
            std::array<float, 3> base{skin.x * .96f, skin.y * 1.25f, skin.z * 1.45f}, dye{color.x, color.y, color.z};
            for (size_t i = 0; i < texture->Bytes.size(); i += 4)
                for (int j = 0; j < 3; ++j)
                {
                    auto &p = texture->Bytes[i + j];
                    float average =
                        float(model.Diffuse->Bytes[i] + model.Diffuse->Bytes[i + 1] + model.Diffuse->Bytes[i + 2]) /
                        3.f;
                    float skinTone = std::lerp(float(p) * base[j], average, .52f);
                    p = uint8_t(std::clamp(std::lerp(skinTone, 20.f + dye[j] * 210.f, .28f), 0.f, 255.f));
                }
        }
        texture->Name = mesh->Name;
        renderer.Diffuse = texture;
        auto material = std::make_shared<GpuMaterialData>();
        material->Name = mesh->Name;
        material->Colors["_Color"] = {1, 1, 1, 1};
        renderer.Materials.push_back(std::move(material));
    }

    void FitClothes(const Rig &rig, const NativeCharacterScene &scene, std::vector<Vector3> &body,
                    std::span<const Corner> corners, std::span<const unsigned> indices, std::vector<int> &hidden,
                    std::stop_token token)
    {
        // 比较整套衣片的覆盖范围。内层槽也可能存放外套、长袖、背架，不能仅按槽号隐藏。
        struct Coverage
        {
            float Low = 100, High = -100, Width = 0;

            bool Contains(const Coverage &other) const
            {
                return Low < other.Low - .10f && High > other.High - .06f && Width > other.Width * 1.13f;
            }
        };

        std::array<Coverage, 4> covered{};
        for (auto &r : scene.Renderers)
            if (r->Role == "clothes" && r->Slot >= 0 && r->Slot < 4)
            {
                auto &bounds = covered[r->Slot];
                const auto &mesh = *r->Mesh;
                for (int i = 0; i < mesh.VertexCount; ++i)
                {
                    bounds.Low = std::min(bounds.Low, mesh.Read(0, i, 1));
                    bounds.High = std::max(bounds.High, mesh.Read(0, i, 1));
                    bounds.Width = std::max(bounds.Width, std::abs(mesh.Read(0, i, 0)));
                }
            }
        for (auto &r : scene.Renderers)
            if (IsClothing(*r) && (r->Slot == 2 || r->Slot == 3) && covered[r->Slot - 2].Contains(covered[r->Slot]))
                r->Part->CoveredBySlot = r->Slot - 2;

        bool heels = false, boots = false, fit = false, closedToes = false;
        for (auto &r : scene.Renderers)
        {
            if (!IsClothing(*r))
                continue;
            if (r->Slot != 7)
            {
                fit = true;
                if (r->Slot == 5 || r->Slot == 6)
                    for (int i = 0; i < r->Mesh->VertexCount; ++i)
                    {
                        auto p = Read(*r->Mesh, i).Position;
                        if (p.y < .37f && p.z > 1.35f)
                        {
                            closedToes = true;
                            break;
                        }
                    }
                continue;
            }
            auto &m = *r->Mesh;
            float low = 100.f, high = -100.f;
            for (int i = 0; i < m.VertexCount; ++i)
            {
                auto v = Read(m, i);
                low = std::min(low, v.Position.y);
                high = std::max(high, v.Position.y);
            }
            if (low < -.20f && high < 1.45f)
            {
                heels = true;
                for (int i = 0; i < m.VertexCount; ++i)
                {
                    auto v = Read(m, i);
                    v.Position.y += .025f - low;
                    v.Position.z += .10f;
                    float toe = Smooth((v.Position.z - .68f) / .37f);
                    v.Position.y += .065f * toe * Smooth((v.Position.y - .105f) / .105f);
                    Write(m, i, v);
                }
            }
            else if (high > 1.23f && low < .25f)
                boots = true;
        }
        if (boots)
            for (size_t i = 0; i < body.size(); ++i)
                if (body[i].y < 1.f)
                    hidden.at(i) = 7;
        if (heels)
            for (auto &p : body)
            {
                Elevate(p, rig);
                if (!closedToes || p.y >= .65f)
                    continue;
                // 只有袜子覆盖前掌时才为鞋内脚趾留出空间，避免袜口穿透。露趾款保持原轮廓。
                float toe = Smooth((p.z - .89f) / .31f) * Smooth((.65f - p.y) / .35f);
                float axis = p.x >= 0 ? rig.Rest[10].x - .115f : rig.Rest[16].x + .115f;
                p.x = std::lerp(p.x, axis, .35f * toe);
                p.y = std::lerp(p.y, .168f, .28f * toe);
                p.z -= .092f * toe;
            }
        if (!fit)
            return;
        CheckCancelled(token);
        SkinSurface surface(body, corners, indices);
        for (auto &r : scene.Renderers)
            if (IsClothing(*r) && r->Slot != 7)
                Project(surface, *r->Mesh, r->Slot, rig, heels, token);
    }
}
