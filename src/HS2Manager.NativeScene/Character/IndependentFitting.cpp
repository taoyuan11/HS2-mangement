#include "Character/IndependentFitting.h"
#include "Common/Core.h"
#include "Character/IndependentAppearance.h"
#include "Character/IndependentWearable.h"
#include <algorithm>
#include <bitset>
#include <cmath>
#include <numbers>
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
                   (r.Part->Prefab.Bundle != "builtin" || r.Part->Prefab.Asset == "mandarin" ||
                    r.Part->Prefab.Asset == "sports_jersey" || r.Part->Prefab.Asset == "pleated_skirt" ||
                    r.Part->Prefab.Asset == "high_collar" || r.Part->Prefab.Asset == "layered_skirt") &&
                   r.Mesh && r.Mesh->VertexBytes.size() == sizeof(Vertex) * r.Mesh->VertexCount;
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
            float Arm;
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

            SkinSurface() = default;
            SkinSurface(const Rig &rig, const std::vector<Vector3> &body, std::span<const Corner> corners,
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
                std::vector<float> arm(body.size(), -1);
                for (size_t i = 0; i < std::min(body.size(), rig.Weights.size()); ++i)
                {
                    auto &skin = rig.Weights[i];
                    arm[i] = 0;
                    for (int j = 0; j < 4; ++j)
                        if (skin.Bone[j] == Rig::LeftArm || skin.Bone[j] == Rig::RightArm)
                            arm[i] += skin.Weight[j];
                }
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
                                float weight = arm[a] * (1 - x - y) + arm[b] * x + arm[c] * y;
                                Cells[Key(p)].push_back({p, n, weight});
                            }
                    });
            }

            const Sample *Nearest(Vector3 p) const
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
                return nearest;
            }

            Vector3 Offset(Vector3 p, float gap, bool close, bool layered = false) const
            {
                auto nearest = Nearest(p);
                if (!nearest)
                    return {};
                float delta = gap - Dot(p - nearest->Point, nearest->Normal);
                if (layered)
                {
                    // 软化外装的碰撞边界，保留同一网格中腰带、锁扣和面料之间的厚度。
                    // 直接投影会把靠近皮肤的多层顶点挤到同一深度，产生交错的斑块。
                    float depth = delta - .037f;
                    float push = .5f * (depth + std::sqrt(depth * depth + .011f));
                    delta = std::lerp(delta, push, Smooth((Cell - Length(p - nearest->Point)) / .068f));
                }
                // 深陷的折边靠近查询范围边界时逐渐减小修正，避免相邻顶点突然相差整个搜索半径。
                float fade = Smooth((Cell - Length(p - nearest->Point)) / .085f);
                return nearest->Normal * (fade * std::clamp(delta, close ? -.165f : 0.f, .29f));
            }

            // 肩峰衣片在参考姿态下可以完全贴合，放下手臂时却可能陷进肩胛。
            // 只在肩部混合躯干与上臂的关节权重，保留袖口、垂链和独立袖骨的绑定。
            void FitShoulder(Vertex &v, const Rig &rig) const
            {
                int arm = v.Position.x > 0 ? Rig::LeftArm : Rig::RightArm;
                auto offset = v.Position - rig.Rest.at(arm);
                float blend = Smooth((1.04f - std::abs(offset.x)) / .42f) * Smooth((1.18f - std::abs(offset.y)) / .48f);
                if (!blend)
                    return;
                float weight = 0;
                for (int j = 0; j < 4; ++j)
                {
                    if (v.Weights[j] <= 0)
                        continue;
                    if (v.Indices[j] == arm)
                        weight += v.Weights[j];
                    else if (v.Indices[j] != 2)
                        return;
                }
                auto sample = Nearest(v.Position);
                if (!sample || sample->Arm < 0)
                    return;
                float influence = Smooth((Cell - Length(v.Position - sample->Point)) / .184f);
                weight = std::clamp(std::lerp(weight, sample->Arm, blend * influence), 0.f, 1.f);
                v.Indices[0] = 2;
                v.Weights[0] = 1 - weight;
                v.Indices[1] = float(arm);
                v.Weights[1] = weight;
                v.Weights[2] = v.Weights[3] = 0;
            }
        };

        bool IsOpaque(const GpuTextureData *texture, Vector2 uv)
        {
            if (!texture || texture->Width < 1 || texture->Height < 1)
                return true;
            if (!std::isfinite(uv.x) || !std::isfinite(uv.y))
                return false;
            auto coord = [](float x, int size, int wrap)
            {
                float t = wrap == 1 ? std::clamp(x, 0.f, 1.f) : x - std::floor(x);
                return std::min(int(t * size), size - 1);
            };
            size_t at = size_t(coord(uv.y, texture->Height, texture->WrapV)) * texture->Width +
                        coord(uv.x, texture->Width, texture->WrapU);
            return at < texture->Bytes.size() / 4 && texture->Bytes[at * 4 + 3] >= 227;
        }

        // 在小腿和大腿上沿骨轴取截面。只有连续闭合且不透明的筒形衣片才遮住内层，
        // 分腿记录，避免一只靴子或单侧开衩遮掉另一侧。切换服装时按槽恢复原有皮肤。
        struct LegLayers
        {
            static constexpr int Levels = 57, Rays = 16;
            static constexpr float Step = .15f, Bottom = .8f;

            struct Slice
            {
                Vector3 Center{};
                std::bitset<Rays> Mask{};
            };

            std::array<std::array<Slice, Levels>, 2> Legs{};
            std::array<Vector3, Rays> Direction{};

            explicit LegLayers(const Rig &rig)
            {
                for (int k = 0; k < Rays; ++k)
                {
                    float angle = 2 * std::numbers::pi_v<float> * k / Rays;
                    Direction[k] = {std::cos(angle), 0, std::sin(angle)};
                }
                for (int side = 0; side < 2; ++side)
                {
                    int start = side ? 14 : 8;
                    auto hip = rig.Rest[start], knee = rig.Rest[start + 1], ankle = rig.Rest[start + 2];
                    for (int i = 0; i < Levels; ++i)
                    {
                        float y = Bottom + Step * i;
                        auto a = y < knee.y ? ankle : knee;
                        auto b = y < knee.y ? knee : hip;
                        auto &p = Legs[side][i].Center;
                        p = a + (b - a) * std::clamp((y - a.y) / std::max(.01f, b.y - a.y), 0.f, 1.f);
                        p.y = y;
                    }
                }
            }

            void Include(const NativeSceneRenderer &r, std::stop_token token)
            {
                auto &m = *r.Mesh;
                for (auto &sub : m.Submeshes)
                {
                    if (sub.Topology != 0)
                        continue;
                    for (int t = 0; t + 2 < sub.IndexCount; t += 3)
                    {
                        if ((t & 4095) == 0)
                            CheckCancelled(token);
                        Vertex v[3];
                        for (int j = 0; j < 3; ++j)
                        {
                            auto index = m.Index(size_t(sub.FirstIndex) + t + j) + sub.BaseVertex;
                            if (index >= unsigned(m.VertexCount))
                                throw std::runtime_error("腿部衣片索引无效");
                            v[j] = Read(m, index);
                        }
                        auto [lo, hi] = std::minmax({v[0].Position.y, v[1].Position.y, v[2].Position.y});
                        int first = std::max(0, int(std::ceil((lo - Bottom) / Step)));
                        for (int i = first; i < Levels && Legs[0][i].Center.y < hi; ++i)
                        {
                            float y = Legs[0][i].Center.y;
                            Vector3 p[2];
                            Vector2 uv[2];
                            int n = 0;
                            for (int j = 0; j < 3 && n < 2; ++j)
                            {
                                auto &a = v[j], &b = v[(j + 1) % 3];
                                if ((a.Position.y > y) == (b.Position.y > y))
                                    continue;
                                float k = (y - a.Position.y) / (b.Position.y - a.Position.y);
                                p[n] = a.Position + (b.Position - a.Position) * k;
                                uv[n] = {std::lerp(a.UV.x, b.UV.x, k), std::lerp(a.UV.y, b.UV.y, k)};
                                ++n;
                            }
                            if (n != 2)
                                continue;
                            auto &slice = Legs[p[0].x + p[1].x < 0][i];
                            if (slice.Mask.all())
                                continue;
                            auto a = p[0] - slice.Center, b = p[1] - slice.Center;
                            for (int j = 0; j < Rays; ++j)
                            {
                                auto d = Direction[j];
                                float u = d.x * a.z - d.z * a.x, w = d.x * b.z - d.z * b.x;
                                if ((u > 0) == (w > 0) || slice.Mask[j])
                                    continue;
                                float k = u / (u - w);
                                float distance = Dot(a + (b - a) * k, d);
                                if (distance >= .04f && distance < std::clamp(.63f + y * .116f, .85f, 1.31f) &&
                                    IsOpaque(r.Diffuse.get(),
                                           {std::lerp(uv[0].x, uv[1].x, k), std::lerp(uv[0].y, uv[1].y, k)}))
                                    slice.Mask.set(j);
                            }
                        }
                    }
                }
            }

            LegCover ClosedLegs(int slot) const
            {
                // 套装可以把靴筒和鞋底分到不同槽。只隐藏两腿都被连续、不透明的筒形面包围的部分。
                int start = -1, end = -1;
                for (int i = 0; i < Levels; ++i)
                {
                    if (Legs[0][i].Mask.count() >= 13 && Legs[1][i].Mask.count() >= 13)
                    {
                        if (start < 0)
                            start = i;
                        end = i;
                    }
                    else if (i - end > 1)
                    {
                        if (start >= 0 && end - start >= 7)
                            break;
                        start = end = -1;
                    }
                }
                if (start < 0 || end - start < 7 || Bottom + start * Step > 2.6f)
                    return {};
                return {slot, Bottom + start * Step, Bottom + (end + .5f) * Step};
            }

            void Hide(const std::vector<Vector3> &body, std::vector<int> &hidden, int slot, float top) const
            {
                for (size_t i = 0; i < body.size(); ++i)
                {
                    auto p = body[i];
                    if (p.y < Bottom || p.y >= top || hidden[i] != -1)
                        continue;
                    auto &leg = Legs[p.x < 0];
                    int k = int(std::round((p.y - Bottom) / Step));
                    if (k >= Levels || LengthSquared(p - leg[k].Center) > 1.62f)
                        continue;
                    int enclosed = 0;
                    for (int j = std::max(0, k - 3); j <= std::min(Levels - 1, k + 3); ++j)
                        enclosed += leg[j].Mask.count() >= 13;
                    if ((enclosed >= 4 && leg[k].Mask.count() >= 12) || enclosed == 6)
                        hidden[i] = slot;
                }
            }
        };

        // 以独立手模的腕部和指尖为参照，分别检查两只手。只在指尖、指根和掌心都有
        // 足够宽的不透明面时隐藏下层手指。半指手套、单指饰品和透明袖口仍能看到皮肤。
        void CoverGlovedHands(const Rig &rig, const NativeCharacterScene &scene, std::span<const Vector3> body,
                              std::span<int> hidden, std::stop_token token)
        {
            if (body.size() != rig.Weights.size() || body.size() != hidden.size() || body.empty())
                return;
            for (int hand : {Rig::LeftArm + 2, Rig::RightArm + 2})
            {
                float side = hand == Rig::LeftArm + 2 ? 1.f : -1.f;
                auto axis = Unit({side * .38f, -.71f, .61f});
                auto across = Unit(Cross(axis, {0, 0, 1}));
                auto weight = [&](size_t i)
                {
                    const auto &skin = rig.Weights[i];
                    for (int j = 0; j < 4; ++j)
                        if (skin.Bone[j] == hand)
                            return skin.Weight[j];
                    return 0.f;
                };
                auto origin = rig.Rest.at(hand);
                float tip = 0;
                for (size_t i = 0; i < body.size(); ++i)
                    if (weight(i) > .60f)
                        tip = std::max(tip, Dot(body[i] - origin, axis));
                if (tip < .75f)
                    continue;
                struct Band
                {
                    float Start, End, Width;
                    float Low = FLT_MAX, High = -FLT_MAX;
                    int Samples = 0;
                };
                Band bands[] = {{-.10f, .18f, .39f}, {.18f, .43f, .50f}, {.43f, .75f, .51f}, {.75f, 1.02f, .43f}};
                SkinSurface fingertips;
                for (auto &r : scene.Renderers)
                    if (r->Slot == 4 && IsClothing(*r))
                    {
                        const auto &mesh = *r->Mesh;
                        std::vector<bool> used(mesh.VertexCount);
                        for (const auto &sub : mesh.Submeshes)
                            if (sub.Topology == 0)
                                for (int i = 0; i < sub.IndexCount; ++i)
                                    used.at(mesh.Index(size_t(sub.FirstIndex) + i) + sub.BaseVertex) = true;
                        for (int i = 0; i < mesh.VertexCount; ++i)
                        {
                            if ((i & 4095) == 0)
                                CheckCancelled(token);
                            if (!used[i])
                                continue;
                            auto v = Read(mesh, i);
                            float attached = 0;
                            for (int k = 0; k < 4; ++k)
                                if (v.Indices[k] == hand)
                                    attached += v.Weights[k];
                            if (attached < .60f || !IsOpaque(r->Diffuse.get(), v.UV))
                                continue;
                            auto p = v.Position - origin;
                            float depth = tip - Dot(p, axis);
                            if (depth >= -.20f && depth < .55f && LengthSquared(p) < 4.6f)
                                fingertips.Cells[SkinSurface::Key(p)].push_back({p, {}, 0});
                            float x = Dot(p, across);
                            for (auto &b : bands)
                                if (depth >= b.Start && depth < b.End)
                                {
                                    b.Low = std::min(b.Low, x);
                                    b.High = std::max(b.High, x);
                                    ++b.Samples;
                                }
                        }
                    }
                if (std::any_of(std::begin(bands), std::end(bands),
                                [](const Band &b) { return b.Samples < 8 || b.High - b.Low < b.Width; }))
                    continue;
                // 只有两侧手指包裹时也能跨过所有宽度阈值。检查指端与不透明面的距离，
                // 按采样密度放宽低面数网格的容差，并允许零星接缝。
                float gap = .082f + .36f / std::sqrt(float(bands[0].Samples + bands[1].Samples));
                int total = 0, exposed = 0;
                for (size_t i = 0; i < body.size(); ++i)
                {
                    auto p = body[i] - origin;
                    if (weight(i) <= .65f || Dot(p, axis) < tip - .33f)
                        continue;
                    ++total;
                    auto closest = fingertips.Nearest(p);
                    if (!closest || LengthSquared(closest->Point - p) > gap * gap)
                        ++exposed;
                }
                if (!total || exposed * 20 > total)
                    continue;
                for (size_t i = 0; i < body.size(); ++i)
                    if (hidden[i] == -1 && weight(i) > .65f && Dot(body[i] - origin, axis) > tip - 1.20f)
                        hidden[i] = 4;
            }
        }

        // 部分衣装在导出时已经带有分腿角。用两侧脚踝处的实际宽度校准，不校正裙摆、单侧垂带等开放衣片。
        void AlignAnkles(const NativeCharacterScene &scene, const Rig &rig)
        {
            for (int slot : {7, 1, 3, 5, 6})
            {
                float lo[2]{5, 5}, hi[2]{}, bottom = 100;
                int count[2]{};
                for (auto &r : scene.Renderers)
                    if (r->Slot == slot && IsClothing(*r) && !IsBootTrim(*r, scene))
                        for (int i = 0; i < r->Mesh->VertexCount; ++i)
                        {
                            auto p = Read(*r->Mesh, i).Position;
                            bottom = std::min(bottom, p.y);
                            if (p.y < (slot == 7 ? .37f : 1.f) || p.y > (slot == 7 ? 1.32f : 2.18f) || p.z > .8f ||
                                p.z < -.72f)
                                continue;
                            int side = p.x < 0;
                            lo[side] = std::min(lo[side], std::abs(p.x));
                            hi[side] = std::max(hi[side], std::abs(p.x));
                            ++count[side];
                        }
                auto tube = [&](int side)
                {
                    float span = hi[side] - lo[side];
                    return count[side] >= 8 && span > .38f && span < 1.42f && lo[side] > .44f;
                };
                if (!tube(0) || !tube(1) || std::abs(hi[0] + lo[0] - hi[1] - lo[1]) > .52f)
                    continue;
                float change = rig.Rest[10].x - .069f - (lo[0] + hi[0] + lo[1] + hi[1]) * .25f;
                if (std::abs(change) > .85f)
                    continue;
                float hem = slot == 3 && bottom > 1.4f && bottom < 1.96f ? bottom - 1.29f : 0.f;
                for (auto &r : scene.Renderers)
                    if (IsClothing(*r) && (IsBootTrim(*r, scene) ? 7 : r->Slot) == slot)
                        for (int i = 0; i < r->Mesh->VertexCount; ++i)
                        {
                            auto v = Read(*r->Mesh, i);
                            auto &p = v.Position;
                            if (p.y > 6.4f)
                                continue;
                            float t = Smooth((6.4f - p.y) / 4.85f);
                            p.x += (p.x < 0 ? -1.f : 1.f) * change * t;
                            p.y -= hem * Smooth((3.38f - p.y) / 1.73f);
                            Write(*r->Mesh, i, v);
                        }
            }
        }

        void Elevate(Vector3 &v, const Rig &rig)
        {
            float amount = Smooth((HeelBlendTop - v.y) / 2.66f);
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

        // 按独立骨架的肩、髋位置约束腰部前后厚度。衣物、内衬和体表使用同一连续映射，
        // 不会把腰带或叠在上衣外的饰片单独吸附到体表。
        void ShapeWaist(Vector3 &p, const Rig &rig)
        {
            float upper = rig.Rest[Rig::LeftArm].y - p.y;
            float lower = p.y - rig.Rest[0].y;
            float center = Smooth((1.99f - std::abs(p.x)) / .67f);
            if (upper < -.55f || lower < -.68f || !center)
                return;
            float back = Smooth((.10f - p.z) / .82f) * Smooth((upper + .55f) / .85f);
            float waist = Smooth((upper - 1.30f) / 1.14f) * Smooth((lower + .42f) / 1.16f);
            float front = Smooth((p.z - .04f) / .76f);
            p.z += center * (.145f * back * Smooth((lower + .68f) / 1.47f) - .245f * front * waist);
            float height = 1 - Smooth(std::abs(upper - 1.f) / 1.36f);
            p.y -= center * front * height * .075f;
            p.z += center * front * (.080f * height - .029f) * Smooth((lower + .48f) / .79f);
        }

        // 投影会改变肩带、衣领和前襟的局部切面。保留源模型的硬边和法线朝向，按顶点相邻
        // 三角形更新连续部分，减少贴体后仍沿参考姿势出现的错误亮带。
        void FitNormals(GpuMeshData &m, const Rig &rig, std::stop_token token)
        {
            std::vector<Vector3> normals(m.VertexCount);
            for (const auto &sub : m.Submeshes)
            {
                if (sub.Topology != 0)
                    continue;
                for (int i = 0; i + 2 < sub.IndexCount; i += 3)
                {
                    if ((i & 4095) == 0)
                        CheckCancelled(token);
                    unsigned idx[3]{};
                    Vertex p[3];
                    for (int j = 0; j < 3; ++j)
                    {
                        idx[j] = m.Index(size_t(sub.FirstIndex) + i + j) + sub.BaseVertex;
                        if (idx[j] >= normals.size())
                            throw std::runtime_error("衣片法线索引无效");
                        p[j] = Read(m, idx[j]);
                    }
                    auto n = Cross(p[1].Position - p[0].Position, p[2].Position - p[0].Position);
                    n = n / std::max(.001f, std::sqrt(Length(n)));
                    for (int j = 0; j < 3; ++j)
                        normals[idx[j]] += Dot(n, p[j].Normal) < 0 ? -n : n;
                }
            }
            for (int i = 0; i < m.VertexCount; ++i)
            {
                auto v = Read(m, i);
                float upper = rig.Rest[Rig::LeftArm].y - v.Position.y;
                float amount = .48f * Smooth((upper + .82f) / .62f) * Smooth((3.04f - upper) / .89f) *
                               Smooth((2.05f - std::abs(v.Position.x)) / .63f);
                if (!amount)
                    continue;
                auto n = Unit(normals[i], v.Normal);
                v.Normal = Unit(v.Normal * (1 - amount) + n * amount, v.Normal);
                auto t = Unit(Cross({0, 1, 0}, v.Normal), {1, 0, 0});
                v.Tangent = {t.x, t.y, t.z, v.Tangent.w};
                Write(m, i, v);
            }
        }

        void Project(const SkinSurface &surface, GpuMeshData &m, int slot, const Rig &rig, bool heels,
                     std::stop_token token)
        {
            std::vector<Vector3> delta(m.VertexCount), sum(m.VertexCount);
            std::vector<unsigned> count(m.VertexCount);
            bool close = slot == 5 || slot == 6;
            auto shoulder = [&](Vector3 p)
            {
                if (slot != 0 && slot != 2 && slot != 4)
                    return 0.f;
                float y = p.y - rig.Rest[Rig::LeftArm].y;
                return Smooth((1.10f - std::abs(y)) / .62f) * Smooth((2.05f - std::abs(p.x)) / .64f);
            };
            // 袖窿和领口的内折边会伸入肩膀。若把这种边也推出整个肩宽，内壁就会翻到衣服外面。
            // 三次碰撞都按原始位置限制，不能让第二次投影或长边中点抵消前一次的限制。
            auto shoulderContact = [&](Vector3 p)
            {
                float amount = shoulder(p) * Smooth((p.z + .61f) / .17f);
                if (!amount)
                    return 1.f;
                auto sample = surface.Nearest(p);
                if (!sample)
                    return 1.f;
                float depth = -Dot(p - sample->Point, sample->Normal);
                float front = Smooth((p.z + .20f) / .31f);
                return 1.f - amount * Smooth((depth - std::lerp(.066f, .042f, front)) / .086f);
            };
            auto back = [&](Vector3 p)
            {
                if (slot > 3)
                    return 0.f;
                return Smooth((rig.Rest[5].y + .68f - p.y) / .45f) * Smooth((p.y - rig.Rest[0].y - .19f) / .87f) *
                       Smooth((1.16f - std::abs(p.x)) / .41f) * Smooth((-p.z - .11f) / .24f);
            };
            std::vector<float> contact(m.VertexCount, 1.f);
            for (int i = 0; i < m.VertexCount; ++i)
            {
                if (i % 4096 == 0)
                    CheckCancelled(token);
                auto v = Read(m, i);
                // 只让小腿处的靴筒、鞋带避开皮肤。踝下鞋床和鞋底已经按鞋跟数据定位。
                if (slot == 7)
                {
                    float weight = Smooth((v.Position.y - 1.06f) / .68f);
                    if (weight > 0)
                        delta[i] = surface.Offset(v.Position, .064f, false) * weight;
                    continue;
                }
                if (heels && close)
                {
                    Elevate(v.Position, rig);
                    Write(m, i, v);
                }
                float gap = close ? (slot == 6 ? .071f : .051f) : slot == 2 ? .034f : .065f;
                // 指缝比袖口的间距窄，沿用手臂的余量会把相邻指套推到一起。
                if (slot == 4)
                    for (int j = 0; j < 4; ++j)
                        if (v.Indices[j] == Rig::LeftArm + 2 || v.Indices[j] == Rig::RightArm + 2)
                            gap = std::lerp(gap, .017f, Smooth(v.Weights[j]));
                contact[i] = shoulderContact(v.Position);
                gap += .027f * back(v.Position) - shoulder(v.Position) * .021f;
                // 细肩带的线段可能跨过颈肩凸面，较长的边需要额外的插值余量。
                float strap = slot == 2 ? Smooth((v.Position.y - rig.Rest[5].y + .23f) / .30f) : 0.f;
                auto shift = surface.Offset(v.Position, gap + strap * .049f, close, slot == 0 || slot == 1);
                if (strap > 0 && LengthSquared(shift) > .00001f)
                    shift += surface.Offset(v.Position + shift, gap + strap * .049f, false);
                delta[i] = shift * contact[i];
            }
            // 同一衣片在 UV 或硬边处会有重合的顶点。只共享位移，不焊接法线、UV 或索引，
            // 否则平滑时两侧各自取平均，衣领和袖口就会沿材质边界裂开。
            std::vector<unsigned> group(m.VertexCount);
            std::unordered_map<uint64_t, unsigned> seams;
            auto quantize = [](float value)
            {
                return uint64_t(std::llround(value * 20000.0)) & 0x1fffff;
            };
            for (int i = 0; i < m.VertexCount; ++i)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                auto p = Read(m, i).Position;
                auto key = (quantize(p.x) << 42) | (quantize(p.y) << 21) | quantize(p.z);
                group[i] = seams.try_emplace(key, i).first->second;
            }
            // 先平滑局部突变，再保留法向上的必要余量，避免把装饰层压扁。
            for (int pass = 0; pass < (slot <= 4 ? 4 : 2); ++pass)
            {
                std::fill(count.begin(), count.end(), 0u);
                std::fill(sum.begin(), sum.end(), Vector3{});
                for (auto &sub : m.Submeshes)
                {
                    if (sub.Topology != 0)
                        continue;
                    for (int i = 0; i + 2 < sub.IndexCount; i += 3)
                    {
                        if ((i & 4095) == 0)
                            CheckCancelled(token);
                        unsigned id[3]{};
                        for (int j = 0; j < 3; ++j)
                        {
                            id[j] = m.Index(size_t(sub.FirstIndex) + i + j) + sub.BaseVertex;
                            if (id[j] >= delta.size())
                                throw std::runtime_error("服饰三角形索引无效");
                        }
                        for (int j = 0; j < 3; ++j)
                        {
                            auto shared = group[id[j]];
                            sum[shared] += delta[id[(j + 1) % 3]] + delta[id[(j + 2) % 3]];
                            count[shared] += 2;
                        }
                    }
                }
                for (int i = 0; i < m.VertexCount; ++i)
                    if (auto g = group[i]; count[g])
                    {
                        auto avg = sum[g] / float(count[g]);
                        float t = LengthSquared(avg) > LengthSquared(delta[i]) ? .66f : .12f;
                        if (slot <= 4)
                            t = std::max(t, .26f + .32f * Smooth(Length(avg - delta[i]) * 7.f));
                        delta[i] += (avg - delta[i]) * t;
                    }
            }
            for (int i = 0; i < m.VertexCount; ++i)
            {
                auto v = Read(m, i);
                auto rest = v.Position;
                v.Position += delta[i] * contact[i];
                if (slot == 7 && rest.y > 1.06f)
                    v.Position += surface.Offset(v.Position, .052f, false) * Smooth((rest.y - 1.06f) / .68f);
                if (shoulder(v.Position) > 0)
                {
                    v.Position += surface.Offset(v.Position, .037f, false) * (shoulder(v.Position) * contact[i]);
                    surface.FitShoulder(v, rig);
                }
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
            // 腰封和肩带常用稀疏的长三角形跨过整个背部。即使三个顶点都在体表外，
            // 边和三角形的内部仍可能穿进皮肤。将修正分配到共享端点，保持 UV 接缝闭合。
            if (slot > 4)
                return;
            std::fill(delta.begin(), delta.end(), Vector3{});
            for (auto &sub : m.Submeshes)
            {
                if (sub.Topology != 0)
                    continue;
                for (int i = 0; i + 2 < sub.IndexCount; i += 3)
                {
                    if ((i & 4095) == 0)
                        CheckCancelled(token);
                    unsigned idx[3]{};
                    Vector3 p[3];
                    for (int j = 0; j < 3; ++j)
                    {
                        idx[j] = m.Index(size_t(sub.FirstIndex) + i + j) + sub.BaseVertex;
                        p[j] = Read(m, idx[j]).Position;
                    }
                    auto constrain = [&](Vector3 sample, std::initializer_list<unsigned> endpoints)
                    {
                        float rear = back(sample);
                        float weight = std::max(shoulder(sample), rear);
                        if (!weight)
                            return;
                        auto push = surface.Offset(sample, .034f + .023f * rear, false) *
                                    (weight * shoulderContact(sample));
                        for (auto id : endpoints)
                            if (LengthSquared(push) > LengthSquared(delta[group[id]]))
                                delta[group[id]] = push;
                    };
                    bool wide = false;
                    for (int j = 0; j < 3; ++j)
                    {
                        auto k = (j + 1) % 3;
                        if (LengthSquared(p[j] - p[k]) < .0225f)
                            continue;
                        wide = true;
                        constrain((p[j] + p[k]) * .5f, {idx[j], idx[k]});
                    }
                    if (wide)
                        constrain((p[0] + p[1] + p[2]) / 3.f, {idx[0], idx[1], idx[2]});
                }
            }
            for (int i = 0; i < m.VertexCount; ++i)
            {
                if (LengthSquared(delta[group[i]]) < .00001f)
                    continue;
                auto v = Read(m, i);
                v.Position += delta[group[i]] * contact[i];
                Write(m, i, v);
            }
        }
    }

    // 有的卡把整套发型放入前发槽，或用头部配饰装配。检查头顶、枕部和后颈三个区域，
    // 不把额前刘海或只有头顶的一圈发箍误认为完整发型，也不再给整套发型加一层长发。
    void TuckHairUnderCap(const Rig &rig, const NativeCharacterScene &scene, const Parameter &cap, float scale,
                          std::stop_token token)
    {
        // 由卡里两级挂点构造帽子坐标轴。用逆基求出帽内坐标，避免帽子倾斜时把刘海压入额头。
        auto origin = AccessoryPosition({}, cap);
        auto x = AccessoryPosition({1, 0, 0}, cap) - origin;
        auto y = AccessoryPosition({0, 1, 0}, cap) - origin;
        auto z = AccessoryPosition({0, 0, 1}, cap) - origin;
        auto det = Dot(x, Cross(y, z));
        if (std::abs(det) < .001f || scale < .1f)
            return;
        auto u = Cross(y, z) * (1 / det), v = Cross(z, x) * (1 / det), w = Cross(x, y) * (1 / det);
        auto anchor = rig.Rest.at(Rig::Head) + origin * scale;
        for (auto &r : scene.Renderers)
        {
            if (!r->Mesh || (r->Role != "hair" &&
                             (r->Role != "accessory" || r->Mesh->Name.find("hairfront") == std::string::npos)))
                continue;
            auto &m = *r->Mesh;
            if (m.VertexBytes.size() != sizeof(Vertex) * m.VertexCount)
                continue;
            for (int i = 0; i < m.VertexCount; ++i)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                auto vertex = Read(m, i);
                auto d = (vertex.Position - anchor) * (1 / scale);
                Vector3 p{Dot(d, u), Dot(d, v), Dot(d, w)};
                float h = p.y - .32f - .155f * p.z + .044f * p.x * p.x;
                if (h < -.42f || h > 1.72f || std::abs(p.x) > 1.65f || std::abs(p.z) > 1.74f)
                    continue;
                float radius = Length({p.x / .865f, std::max(.0f, h) / .92f, p.z / 1.054f});
                if (radius < .874f)
                    continue;
                float limit = .27f + .21f * std::clamp(p.z, -1.f, 1.f);
                float s = std::lerp(1.f, .874f / radius, Smooth((h + .42f) / .33f) * Smooth((limit + .31f - h) * 4));
                vertex.Position = anchor + (x * (p.x * s) + y * (.32f + (p.y - .32f) * s) + z * (p.z * s)) * scale;
                Write(m, i, vertex);
            }
        }
    }

    HairCoverage CheckHairCoverage(const NativeCharacterScene &scene, std::stop_token token)
    {
        auto head = std::find_if(scene.Renderers.begin(), scene.Renderers.end(),
                                 [](const auto &r)
                                 {
                                     return r->Role == "head" && r->Mesh;
                                 });
        if (head == scene.Renderers.end() || !(*head)->Mesh->VertexCount)
            return HairCoverage::None;
        auto &skull = *(*head)->Mesh;
        auto lo = Read(skull, 0).Position, hi = lo;
        for (int i = 1; i < skull.VertexCount; ++i)
        {
            auto p = Read(skull, i).Position;
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
        auto center = (hi + lo) * .5f;
        float height = std::max(.1f, hi.y - center.y);
        float width = std::max(.1f, hi.x - center.x);
        float depth = std::max(.1f, hi.z - center.z);
        HairCoverage coverage = HairCoverage::None;
        float area = 0;
        for (auto &r : scene.Renderers)
        {
            if ((r->Role != "hair" && r->Role != "accessory") || !r->Part || r->Part->Prefab.Bundle == "builtin" ||
                !r->Mesh || r->Mesh->VertexBytes.size() != sizeof(Vertex) * r->Mesh->VertexCount)
                continue;
            std::bitset<12> top, middle, bottom;
            for (int i = 0; i < r->Mesh->VertexCount; ++i)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                auto p = Read(*r->Mesh, i).Position - center;
                float x = p.x / width, y = p.y / height, z = p.z / depth;
                if (!(std::abs(x) < 1.5f && y > -.76f && y < 1.50f))
                    continue;
                auto bin = size_t(std::clamp(int((x + 1.5f) * 4), 0, 11));
                if (y > .78f && std::abs(z) < .92f)
                    top.set(bin);
                if (y > .25f && y < 1.33f && z < -.53f && z > -1.72f)
                    middle.set(bin);
                if (y < .25f && z < -.60f && z > -1.9f)
                    bottom.set(bin);
                if (top.count() >= 5 && middle.count() >= 6 && bottom.count() >= 6)
                    break;
            }
            if (top.count() < 5 || middle.count() < 6 || bottom.count() < 6)
                continue;
            // 零散发丝也能跨越所有分区。统计枕部外侧三角形的投影面积，按发片中点的透明度折算。
            // 后发不足时只补贴合头部的发根层，保留卡片已经提供的轮廓。
            coverage = HairCoverage::Sparse;
            auto &m = *r->Mesh;
            for (auto &sub : m.Submeshes)
            {
                if (sub.Topology != 0)
                    continue;
                for (int i = 0; i + 2 < sub.IndexCount; i += 3)
                {
                    if ((i & 4095) == 0)
                        CheckCancelled(token);
                    Vector3 p[3];
                    float u = 0, v = 0;
                    for (int j = 0; j < 3; ++j)
                    {
                        auto idx = m.Index(size_t(sub.FirstIndex) + i + j) + sub.BaseVertex;
                        if (idx >= unsigned(m.VertexCount))
                            throw std::runtime_error("发片索引无效");
                        auto vertex = Read(m, idx);
                        p[j] = Product(vertex.Position - center, {1 / width, 1 / height, 1 / depth});
                        u += vertex.UV.x / 3;
                        v += vertex.UV.y / 3;
                    }
                    auto mid = (p[0] + p[1] + p[2]) / 3.f;
                    if (std::abs(mid.x) > .66f || mid.y < -.4f || mid.y > .55f || mid.z > -.6f || mid.z < -1.60f ||
                        LengthSquared(mid) < .94f)
                        continue;
                    float alpha = 1;
                    if (auto image = r->Diffuse; image && image->Format == 4 && image->Width > 0 && image->Height > 0 &&
                                                 std::isfinite(u) && std::isfinite(v))
                    {
                        int x = std::min(image->Width - 1, int((u - std::floor(u)) * image->Width));
                        int y = std::min(image->Height - 1, int((v - std::floor(v)) * image->Height));
                        alpha = image->Bytes.at((size_t(y) * image->Width + x) * 4 + 3) / 255.f;
                    }
                    area += .5f * std::abs(Cross(p[1] - p[0], p[2] - p[0]).z) * alpha;
                    if (area >= .70f)
                        return HairCoverage::Full;
                }
            }
        }
        return coverage;
    }

    // 多层局部形变叠加时，颊骨和下颌间可能产生折痕。按顶点邻接关系松弛轮廓，
    // 保留眼睑、口缝、鼻翼与颈部边界。此时眼球、睫毛和发型尚未绑定。
    void SmoothFace(std::vector<Vector3> &points, Vector3 eye, std::span<const Corner> corners,
                    std::span<const unsigned> indices)
    {
        struct Neighborhood
        {
            Vector3 Sum;
            float Blend;
            unsigned Count;
        };

        if (indices.size() % 3 || std::any_of(indices.begin(), indices.end(),
                                              [&](unsigned i)
                                              {
                                                  return i >= corners.size() || corners[i].Index >= points.size();
                                              }))
            throw std::runtime_error("内置面部拓扑无效");
        std::vector<Neighborhood> neighbors(points.size());
        std::vector<bool> oral(points.size());
        for (auto &c : corners)
            if (c.UV.x > .75f && c.UV.y > .86f)
                oral[c.Index] = true;
        for (size_t i = 0; i < points.size(); ++i)
        {
            const auto &p = points[i];
            float x = std::abs(p.x), y = eye.y - p.y;
            if (oral[i])
            {
                // 独立图集右下角是口腔内壁。下巴缩窄时将其收在面部之内，保留唇缘接缝。
                float lower = Smooth((y - .51f) * 9.f);
                points[i].z -= .10f * lower;
                points[i].y += .055f * lower;
                continue;
            }
            float jaw = Smooth((y - .072f) * 6.9f) * Smooth((.97f - y) * 8);
            float front = Smooth((p.z - eye.z + .69f) * 2.9f);
            float middle = Smooth((x - .145f) * 7.f);
            float chin = Smooth((y - .635f) * 11.f);
            float strength = front * jaw * std::max(middle, chin);
            neighbors[i].Blend = .65f * strength;
            if (strength > 0)
                points[i].x *= 1.f + (.075f - .020f * chin) * strength;
        }
        for (int iteration = 0; iteration < 5; ++iteration)
        {
            for (size_t i = 0; i < indices.size(); i += 3)
                for (int j = 0; j < 3; ++j)
                {
                    auto a = corners[indices[i + j]].Index;
                    auto b = corners[indices[i + (j + 1) % 3]].Index;
                    auto &n = neighbors.at(a);
                    if (n.Blend > 0)
                    {
                        n.Sum += points.at(b);
                        ++n.Count;
                    }
                }
            for (size_t i = 0; i < points.size(); ++i)
            {
                auto &n = neighbors[i];
                if (!n.Count)
                    continue;
                points[i] += (n.Sum * (1.f / n.Count) - points[i]) * n.Blend;
                n.Sum = {};
                n.Count = 0;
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

    void BuildBodyLayer(NativeSceneRenderer &renderer, const Rig &rig, const NativeSceneRenderer &model,
                        const Parameter &info, Vector4 skin, std::span<const unsigned> bodyIndices)
    {
        // 沿用已完成手部与鞋跟调整的体表、蒙皮及完整索引，避免隐藏外装时贴身衣物破面。
        const auto &source = *model.Mesh;
        auto mesh = std::make_shared<GpuMeshData>();
        renderer.Mesh = mesh;
        const bool shorts = renderer.Slot == 3;
        const bool gloves = renderer.Slot == 4;
        const bool socks = renderer.Slot == 6;
        const bool patterned = renderer.Slot == 5 && info.Int("id") == MeshTights;
        mesh->Name = gloves ? "gloves" : shorts ? "strap_shorts" : socks ? "socks" : "tights";
        mesh->IndexSize = 4;
        std::vector<Vertex> vertices;
        std::vector<unsigned> indices;
        std::vector<int> remap(source.VertexCount, -1);
        for (int i = 0; i < source.VertexCount; ++i)
        {
            auto v = Read(source, i);
            float relative = v.Position.y - rig.Rest[0].y;
            if (socks)
            {
                int foot = v.Position.x > 0 ? 10 : 16;
                float top = std::lerp(rig.Rest[foot].y, rig.Rest[foot - 1].y, .63f);
                if (v.Position.y > top + .71f)
                    continue;
                float t = (top - v.Position.y) / std::max(1.f, top);
                v.Position += v.Normal * (.024f + .026f * Smooth((.11f - t) * 7));
                v.Position.y = std::min(v.Position.y, top);
                v.UV = {.5f + .38f * v.Normal.z, .103f + .81f * std::clamp(t, 0.f, 1.f)};
                remap[i] = int(vertices.size());
                vertices.push_back(v);
                continue;
            }
            if (gloves)
            {
                int arm = v.Position.x > 0 ? Rig::LeftArm : Rig::RightArm;
                int bone = int(v.Indices[0]);
                if (bone < arm || bone > arm + 2)
                    continue;
                auto axis = rig.Rest[arm + 1] - rig.Rest[arm];
                float level = Dot(v.Position - rig.Rest[arm], axis) / std::max(.01f, LengthSquared(axis));
                if (level < .26f)
                    continue;
                v.Position += v.Normal * (.021f + .032f * Smooth((.46f - level) / .12f));
                v.UV = {.5f + .41f * v.Normal.z, std::clamp((level - .26f) * .47f, 0.f, 1.f)};
                remap[i] = int(vertices.size());
                vertices.push_back(v);
                continue;
            }
            if (std::abs(v.Position.x) > 2.8f || relative > (shorts ? 1.78f : .27f) || (shorts && relative < -1.74f))
                continue;
            if (shorts)
            {
                // 斜带在人物体表的局部坐标中裁切，随腰围和体型变化，不依赖游戏的 UV。
                float height = -1.16f + 2.32f * Smooth((std::abs(v.Position.x) - .39f) / .89f);
                v.UV = {std::clamp(.5f + relative * .30f, .01f, .99f),
                        std::clamp(.5f + (relative - height) * .18f, .01f, .99f)};
            }
            // 用预览体的静止坐标生成连续织纹，原皮肤的 UV 接缝不应割断菱格。
            if (patterned)
                v.UV = {.5f + .098f * v.Position.x + .055f * v.Position.z, .92f + .082f * relative};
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
        if (socks)
        {
            texture->Width = texture->Height = 1;
            texture->Format = 4;
            texture->Bytes = {255, 255, 255, 255};
        }
        else if (gloves)
        {
            texture->Width = 32;
            texture->Height = 256;
            texture->WrapV = 1;
            texture->Format = 4;
            texture->Bytes.resize(texture->Width * texture->Height * 4);
            auto trim = Color(ItemAt(info.Get("colorInfo"), 1).Get("baseColor"));
            for (int y = 0; y < texture->Height; ++y)
                for (int x = 0; x < texture->Width; ++x)
                {
                    auto p = texture->Bytes.data() + 4 * (y * texture->Width + x);
                    float border = std::clamp((3.5f - std::abs(11.f - y)) * .36f, 0.f, 1.f);
                    float shade = (.88f + .034f * std::cos(y + x * .42f)) * (1.f - .15f * std::sin(x * .17f));
                    auto channel = [&](float base, float edge, float tint)
                    {
                        return uint8_t(
                            std::clamp(std::lerp(.06f + base * tint * shade, edge, .68f * border), 0.f, 1.f) * 255);
                    };
                    p[0] = channel(color.x, trim.x, .15f);
                    p[1] = channel(color.y, trim.y, .16f);
                    p[2] = channel(color.z, trim.z, .20f);
                    p[3] = 255;
                }
        }
        else if (shorts)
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
        else if (patterned)
        {
            // 双斜纹与衬里一次合成。远景由各向异性过滤和缩小级别消除摩尔纹。
            texture->Width = texture->Height = 1024;
            texture->Format = 4;
            texture->Bytes.resize(texture->Width * texture->Height * 4);
            std::array<float, 3> base{.98f * skin.x, .86f * skin.y, .83f * skin.z}, dye{color.x, color.y, color.z};
            auto &tint = ItemAt(info.Get("colorInfo"), 0).Get("baseColor");
            float coverage = tint.Children.size() < 4 ? 1.f : float(tint.Children[3].Number);
            coverage = std::isfinite(coverage) ? std::clamp(coverage, 0.f, 1.f) : 1.f;
            for (int y = 0; y < texture->Height; ++y)
                for (int x = 0; x < texture->Width; ++x)
                {
                    auto p = texture->Bytes.data() + 4 * (texture->Width * y + x);
                    int a = (x + y) % 10, b = (x - y + 1030) % 10;
                    int d = std::min({a, b, 10 - a, 10 - b});
                    float thread = coverage * (.09f + .50f * Smooth((1.6f - d) * .7f));
                    for (int j = 0; j < 3; ++j)
                    {
                        float lining = 62.f + base[j] * 143.f;
                        p[j] = uint8_t(std::clamp(std::lerp(lining, 21.f + 215.f * dye[j], thread), 0.f, 255.f));
                    }
                    p[3] = 255;
                }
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

    // 一个鞋模可按材质拆成鞋槽的主体和袜槽的外饰。仅合并同包、同网格名的不同片段，
    // 装配时用相同的脚踝修正，切换可见性仍由人物卡各自的槽位控制。
    bool IsBootTrim(const NativeSceneRenderer &part, const NativeCharacterScene &scene)
    {
        if ((part.Slot != 5 && part.Slot != 6) || !IsClothing(part) || part.Mesh->Name.empty() ||
            part.Part->Prefab.Bundle.empty() || part.Part->Prefab.Bundle == "builtin")
            return false;
        return std::any_of(scene.Renderers.begin(), scene.Renderers.end(),
                           [&](const auto &other)
                           {
                               return other->Slot == 7 && IsClothing(*other) &&
                                      other->Part->Prefab.Bundle == part.Part->Prefab.Bundle &&
                                      other->Mesh->Name == part.Mesh->Name &&
                                      other->Source.Mesh.PathId != part.Source.Mesh.PathId;
                           });
    }

    float BootCuff(const GpuMeshData &mesh, const Rig &rig)
    {
        if (mesh.VertexBytes.size() != sizeof(Vertex) * mesh.VertexCount)
            return 0;
        float low = 100, high = -100;
        for (int i = 0; i < mesh.VertexCount; ++i)
        {
            float y = Read(mesh, i).Position.y;
            low = std::min(low, y);
            high = std::max(high, y);
        }
        if (low > .3f || high < 1.35f || high >= rig.Rest[8].y)
            return 0;
        // 绕脚踝的细绑带、飘带也会拉高包围盒。沿腿轴取截面，只有连续环绕的面料才遮住内层。
        constexpr int levels = 16, sectors = 16;
        std::array<std::bitset<sectors>, levels> rings{};
        float step = (high - 1.f) / levels;
        for (auto &sub : mesh.Submeshes)
        {
            if (sub.Topology != 0)
                continue;
            for (int i = 0; i + 2 < sub.IndexCount; i += 3)
            {
                Vector3 p[3];
                for (int j = 0; j < 3; ++j)
                {
                    auto id = mesh.Index(size_t(sub.FirstIndex) + i + j) + sub.BaseVertex;
                    if (id >= unsigned(mesh.VertexCount))
                        throw std::runtime_error("鞋履索引无效");
                    p[j] = Read(mesh, id).Position;
                    p[j].x = std::abs(p[j].x);
                }
                for (int j = 0; j < 3; ++j)
                {
                    auto a = p[j], b = p[(j + 1) % 3];
                    if (b.y < a.y)
                        std::swap(a, b);
                    if (b.y < 1 || b.y - a.y < 1e-6f)
                        continue;
                    int first = std::max(0, int(std::ceil((a.y - 1) / step - .5f)));
                    for (int k = first; k < levels; ++k)
                    {
                        float y = 1 + (k + .5f) * step;
                        if (y > b.y)
                            break;
                        auto q = a + (b - a) * ((y - a.y) / (b.y - a.y));
                        auto axis = rig.Rest[10] + (rig.Rest[9] - rig.Rest[10]) *
                                                       std::clamp((y - rig.Rest[10].y) /
                                                                      std::max(.01f, rig.Rest[9].y - rig.Rest[10].y),
                                                                  0.f, 1.f);
                        float angle = std::atan2(q.z - axis.z, q.x - axis.x);
                        rings[k].set(int((angle / (2 * std::numbers::pi_v<float>)+1) * sectors) % sectors);
                    }
                }
            }
        }
        int run = 0, end = 0;
        for (int i = 0; i < levels; ++i)
        {
            run = rings[i].count() >= 11 ? run + 1 : 0;
            if (run >= 3)
                end = i + 1;
            if (i >= 3 && !run && i > end + 1)
                break;
        }
        return end ? 1.f + step * end : 0.f;
    }

    std::shared_ptr<GpuMeshData> SeparateBootLining(GpuMeshData &mesh, float cuff, bool &fullyCovered)
    {
        fullyCovered = false;
        if (mesh.VertexBytes.size() != sizeof(Vertex) * mesh.VertexCount || cuff < 1.15f)
            return {};
        // 直接按三角形中心取舍会在靴口留下尖角。按水平面裁分，左右网格使用同一组交点，
        // 因此脱鞋后重新显示的内层仍能无缝拼回去。
        const float plane = cuff - .055f;
        std::vector<unsigned> inside, outside;
        std::vector<Vertex> added;
        std::unordered_map<uint64_t, unsigned> cuts;
        auto intersect = [&](unsigned a, unsigned b)
        {
            if (a > b)
                std::swap(a, b);
            auto [it, inserted] = cuts.try_emplace((uint64_t(a) << 32) | b, 0u);
            if (!inserted)
                return it->second;
            auto p = Read(mesh, a), q = Read(mesh, b);
            float t = (plane - p.Position.y) / (q.Position.y - p.Position.y);
            if (t <= .00001f || t >= .99999f)
                return it->second = t < .5f ? a : b;
            Vertex point;
            point.Position = p.Position + (q.Position - p.Position) * t;
            point.Normal = Unit(p.Normal * (1 - t) + q.Normal * t, p.Normal);
            auto tangent = Unit(Cross({0, 1, 0}, point.Normal), {1, 0, 0});
            point.Tangent = {tangent.x, tangent.y, tangent.z, 1};
            point.UV = {std::lerp(p.UV.x, q.UV.x, t), std::lerp(p.UV.y, q.UV.y, t)};
            std::array<float, Rig::Joints> weights{};
            for (int k = 0; k < 4; ++k)
            {
                if (p.Weights[k] > 0 && p.Indices[k] < Rig::Joints)
                    weights.at(size_t(p.Indices[k])) += p.Weights[k] * (1 - t);
                if (q.Weights[k] > 0 && q.Indices[k] < Rig::Joints)
                    weights.at(size_t(q.Indices[k])) += q.Weights[k] * t;
            }
            if (!Rig::SetWeights(point, weights))
                point.Attach(int(t < .5f ? p.Indices[0] : q.Indices[0]));
            it->second = unsigned(mesh.VertexCount + added.size());
            added.push_back(point);
            return it->second;
        };
        auto append = [](std::vector<unsigned> &indices, unsigned a, unsigned b, unsigned c)
        {
            if (a != b && b != c && a != c)
                indices.insert(indices.end(), {a, b, c});
        };
        for (const auto &sub : mesh.Submeshes)
        {
            if (sub.Topology || sub.IndexCount % 3 || !mesh.BlendShapes.empty())
                return {};
            for (int i = 0; i < sub.IndexCount; i += 3)
            {
                unsigned id[3];
                bool below[3];
                for (int j = 0; j < 3; ++j)
                {
                    id[j] = mesh.Index(size_t(sub.FirstIndex) + i + j) + sub.BaseVertex;
                    if (id[j] >= unsigned(mesh.VertexCount))
                        throw std::runtime_error("内层服装索引无效");
                    below[j] = Read(mesh, id[j]).Position.y < plane;
                }
                if (below[0] == below[1] && below[1] == below[2])
                {
                    append(below[0] ? inside : outside, id[0], id[1], id[2]);
                    continue;
                }
                int tip = below[0] == below[1] ? 2 : below[1] == below[2] ? 0 : 1;
                auto a = id[tip], b = id[(tip + 1) % 3], c = id[(tip + 2) % 3];
                auto ab = intersect(a, b), ac = intersect(a, c);
                auto &quad = below[tip] ? outside : inside;
                append(below[tip] ? inside : outside, a, ab, ac);
                append(quad, ab, b, c);
                append(quad, ab, c, ac);
            }
        }
        if (inside.empty())
            return {};
        if (outside.empty())
        {
            fullyCovered = true;
            return {};
        }
        if (!added.empty())
        {
            auto offset = mesh.VertexBytes.size();
            mesh.VertexBytes.resize(offset + added.size() * sizeof(Vertex));
            std::memcpy(mesh.VertexBytes.data() + offset, added.data(), added.size() * sizeof(Vertex));
            mesh.VertexCount += int(added.size());
        }
        auto inner = std::make_shared<GpuMeshData>(mesh);
        auto assign = [](GpuMeshData &m, const std::vector<unsigned> &indices)
        {
            m.IndexSize = 4;
            m.IndexBytes.resize(indices.size() * 4);
            std::memcpy(m.IndexBytes.data(), indices.data(), m.IndexBytes.size());
            m.Submeshes = {{0, int(indices.size())}};
            m.Validate();
        };
        assign(mesh, outside);
        assign(*inner, inside);
        return inner;
    }

    void RelaxHands(const Rig &rig, const NativeCharacterScene &scene, std::span<Vector3> body)
    {
        // 手套与手指共享掌心空间。按距掌指关节的距离逐渐弯曲指节，不拉动小臂或腕饰。
        for (int hand : {7, 13})
        {
            float side = hand == 7 ? 1.f : -1.f;
            auto frame = FromTo({side * .55f, -.60f, 1.21f}, {side * .77f, -1.27f, .65f});
            auto wrist = rig.Rest[hand];
            auto relax = [&](Vector3 &point, Vector3 *normal)
            {
                auto q = Rotate(frame, point - wrist);
                if (q.y > .27f || q.y < -1.95f || std::abs(q.x) > .98f || std::abs(q.z) > .95f)
                    return;
                float t = Smooth((.27f - q.y) / .74f);
                float flex = Smooth((-.59f - q.y) / .52f) * Smooth((side * q.x + .15f) / .44f);
                float axis = -.282f * q.y * side;
                float width = normal ? .91f : .63f;
                float depth = normal ? .88f : .62f;
                // 两种网格的掌骨长度不同。先把掌心与指根收到同一条弧线上，再共用屈指旋转。
                float fingers = Smooth((-.52f - q.y) / .36f);
                float palm = Smooth((.21f - q.y) / .42f) * (1 - fingers);
                if (normal)
                    q.x -= side * .070f * palm;
                else
                    q.x += side * (.034f * palm - .061f * fingers);
                q.x = std::lerp(q.x, axis + (q.x - axis) * width, t);
                q.z = std::lerp(q.z, q.z * depth + (normal ? 0.f : .030f * fingers - .048f * palm), t);
                q.y *= 1 - (normal ? .092f : .186f) * t;
                auto bend = AngleAxisDegrees(-39 * side * flex, {0, 0, 1});
                auto turn = AngleAxisDegrees(-28 * side * t, {0, 1, 0});
                Vector3 knuckles{side * .33f, -.72f, .06f};
                auto curved = knuckles + Rotate(bend, q - knuckles);
                auto fingertips = AngleAxisDegrees(-19 * side * flex * Smooth((-q.y - .94f) / .28f), {0, 0, 1});
                Vector3 joint = knuckles + Rotate(bend, Vector3{side * .14f, -.30f, 0});
                curved = joint + Rotate(fingertips, curved - joint);
                point = wrist + Rotate(Inverse(frame), Rotate(turn, curved));
                if (normal)
                    *normal =
                        Rotate(Inverse(frame), Rotate(turn, Rotate(fingertips, Rotate(bend, Rotate(frame, *normal)))));
            };
            for (auto &p : body)
                if (LengthSquared(p - wrist) < 4.6f)
                    relax(p, nullptr);
            for (auto &r : scene.Renderers)
                if (IsClothing(*r) && (r->Slot == 4 || r->Slot == 0 || r->Slot == 2))
                    for (int i = 0; i < r->Mesh->VertexCount; ++i)
                    {
                        auto v = Read(*r->Mesh, i);
                        if (LengthSquared(v.Position - wrist) >= 4.6f)
                            continue;
                        relax(v.Position, &v.Normal);
                        Write(*r->Mesh, i, v);
                    }
        }
    }

    LegCover FitClothes(const Rig &rig, const NativeCharacterScene &scene, std::vector<Vector3> &body,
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
            if (IsClothing(*r) && (r->Slot == 2 || r->Slot == 3) &&
                // 有的下装槽里实际放了整件连体内衬，外面的腰带和腿饰不一定能遮住躯干。
                !(r->Slot == 3 && covered[3].High > rig.Rest[2].y + .35f) &&
                covered[r->Slot - 2].Contains(covered[r->Slot]))
                r->Part->CoveredBySlot = r->Slot - 2;

        AlignAnkles(scene, rig);
        bool heels = false, boots = false, fit = false, closedToes = false;
        float rise = scene.Definition ? scene.Definition->Heels.Height : 0;
        float sole = 100, forefoot = 100, pivot = 0;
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
                if (v.Position.y < sole)
                {
                    sole = v.Position.y;
                    pivot = std::clamp(v.Position.z, -.12f, .42f);
                }
                if (v.Position.z > .77f)
                    forefoot = std::min(forefoot, v.Position.y);
            }
            if (low < -.20f && high < 1.45f && rise <= .01f)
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
            else if ((high > 1.23f || rise > .05f) && low < .35f)
                boots = true;
        }
        if (boots)
        {
            // 已经倾斜的前掌沿用鞋底形状，只有未落下的前掌才根据随卡的踝部角度补齐。
            float roll = 0;
            if (rise > .05f && scene.Definition && forefoot < 2)
                for (auto &b : scene.Definition->Heels.Bones)
                    if ((b.Name == "cf_J_Foot01_L" || b.Name == "cf_J_Foot02_L") && std::isfinite(b.Roll.x))
                        roll += b.Roll.x;
            float tilt = std::sin(std::clamp(roll, 0.f, 55.f) * std::numbers::pi_v<float> / 180.f);
            tilt = std::min(tilt, std::max(0.f, (forefoot - sole - .035f) * 1.26f));
            float level = std::sqrt(1 - tilt * tilt);
            // 平底靴也可能带整个人物的高度偏移。仅在足弓明显抬起时才把抬跟量换算到鞋底，
            // 避免一个很小的脚踝角度就拉长整双靴子。普通鞋保留独立脚掌以下的鞋底厚度。
            float archWeight = std::max(Smooth((roll - 14.f) / 24.f), Smooth((-.18f - sole) / .37f));
            float change = rise > .05f ? std::clamp(.041f - rise - sole, -1.35f, .34f) * archWeight
                                       : std::clamp(-.17f - sole, -.095f, .22f);
            float transition = 1.45f + std::max(0.f, -change) * 1.65f;
            float cuff = 0;
            for (auto &r : scene.Renderers)
                if (IsClothing(*r) && (r->Slot == 7 || IsBootTrim(*r, scene)))
                {
                    if (r->Slot == 7)
                        cuff = std::max(cuff, BootCuff(*r->Mesh, rig));
                    for (int i = 0; i < r->Mesh->VertexCount; ++i)
                    {
                        auto v = Read(*r->Mesh, i);
                        auto &p = v.Position;
                        float t = Smooth((.45f + transition - p.y) / transition);
                        float length = std::clamp(p.z - pivot, 0.f, 1.06f);
                        float curve = Smooth((1.34f - p.y) / .96f) * Smooth(length / .32f);
                        p.z += ((level - 1) * length + tilt * (p.y - .32f)) * curve;
                        p.y += change * t - tilt * length * curve;
                        Write(*r->Mesh, i, v);
                    }
                }
            for (size_t i = 0; i < body.size(); ++i)
            {
                auto &p = body[i];
                if (cuff > 0 || rise < .05f || tilt > .15f)
                {
                    if (p.y < std::max(1.18f, cuff + .018f))
                        hidden.at(i) = 7;
                    continue;
                }
                if (p.y > 2.55f)
                    continue;
                // 低帮开口鞋保留脚背。将足弓与鞋床对齐，前掌落在斜面上，脚趾收进鞋尖。
                auto ankle = rig.Rest[p.x > 0 ? 10 : 16];
                float amount = Smooth((1.69f - p.y) / 1.05f);
                float arch = Smooth((.02f - sole) / .34f);
                float toe = Smooth((p.z - .21f) / .90f);
                p.x = std::lerp(p.x, ankle.x - std::copysign(.12f, p.x) + (p.x - ankle.x) * .71f, amount);
                p.z -= amount * (.118f * p.z + .097f + arch * .171f * toe);
                p.y += change * Smooth((.45f + transition - p.y) / transition) +
                       amount * (.14f + arch * (.23f - .75f * toe) - .28f * p.y * toe);
                if (toe > .84f && arch > .8f && p.y < sole + .51f)
                    hidden[i] = 7;
            }
        }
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
        if (fit || boots)
        {
            CheckCancelled(token);
            SkinSurface surface(rig, body, corners, indices);
            for (auto &r : scene.Renderers)
                if (IsClothing(*r) && (r->Slot != 7 || boots))
                    Project(surface, *r->Mesh, IsBootTrim(*r, scene) ? 7 : r->FrontDrape ? 1 : r->Slot, rig, heels,
                            token);
        }
        if (scene.Definition && scene.Definition->Sex && fit)
        {
            for (auto &p : body)
                ShapeWaist(p, rig);
            for (auto &r : scene.Renderers)
                if (IsClothing(*r) && r->Slot <= 4)
                {
                    auto &m = *r->Mesh;
                    for (int i = 0; i < m.VertexCount; ++i)
                    {
                        auto v = Read(m, i);
                        ShapeWaist(v.Position, rig);
                        Write(m, i, v);
                    }
                    if (r->Slot == 0 || r->Slot == 2)
                        FitNormals(m, rig, token);
                }
        }
        CoverGlovedHands(rig, scene, body, hidden, token);
        LegCover cover;
        // 上装与内层槽中的连体长裤也要检查。仍按每一高度的实际不透明遮挡计算，不能遮掉开衩裙露出的腿。
        for (int slot : {7, 1, 0, 2, 3, 5, 6})
        {
            LegLayers layers(rig);
            bool any = false;
            for (auto &r : scene.Renderers)
                if (IsClothing(*r) && r->Slot == slot && !r->FrontDrape)
                {
                    layers.Include(*r, token);
                    any = true;
                }
            if (!any)
                continue;
            layers.Hide(body, hidden, slot, rig.Rest[8].y - .32f);
            if (slot >= 0 && slot <= 3)
            {
                auto candidate = layers.ClosedLegs(slot);
                if (candidate.Top > cover.Top)
                    cover = candidate;
            }
        }
        return cover;
    }
}
