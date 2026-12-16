#include "Character/IndependentFitting.h"
#include "Character/IndependentCostume.h"
#include "Character/IndependentHands.h"
#include "Common/Core.h"
#include "Character/IndependentAppearance.h"
#include "Character/IndependentAttachmentFit.h"
#include "Character/IndependentStrandFit.h"
#include "Character/IndependentJointCorrections.h"
#include "Character/IndependentWearable.h"
#include "Character/IndependentEnvelope.h"
#include <algorithm>
#include <bitset>
#include <cmath>
#include <map>
#include <numbers>
#include <unordered_map>
#include <unordered_set>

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
                    r.Part->Prefab.Asset == "high_collar" || r.Part->Prefab.Asset == "layered_skirt" ||
                    r.Part->Prefab.Asset == "scoop_neck" || r.Part->Prefab.Asset == "a_line_skirt" ||
                    r.Part->Prefab.Asset == "long_skirt" || r.Part->Prefab.Asset == "tailored_trousers") &&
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
            Vector3 Spine{};
            float Wrist = 0;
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
            SkinSurface(const Rig &rig, const std::vector<Vector3> &body, SkinPatch trunk, SkinPatch head)
            {
                // 独立头模从颈根处分开。高领与下颌之间仍有一段脖颈，使用两侧共用的点号
                // 合并接缝法线，并限制采样的高度和前缘，避免把衣领推到下巴或耳垂上。
                auto each = [&](auto callback)
                {
                    auto visit = [&](SkinPatch patch, bool neck)
                    {
                        auto vertex = [&](size_t i)
                        {
                            auto idx = patch.Indices[i];
                            if (idx >= patch.Corners.size() || patch.Corners[idx].Index >= body.size())
                                throw std::runtime_error("内置体表索引无效");
                            return patch.Corners[idx].Index;
                        };
                        for (size_t t = 0; t + 2 < patch.Indices.size(); t += 3)
                        {
                            auto a = vertex(t), b = vertex(t + 1), c = vertex(t + 2);
                            if (neck)
                            {
                                auto p = (body[a] + body[b] + body[c]) / 3.f - rig.Rest.at(3);
                                if (p.y > .78f || p.z > .66f || std::abs(p.x) > .55f)
                                    continue;
                            }
                            callback(a, b, c);
                        }
                    };
                    visit(trunk, false);
                    visit(head, true);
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
                std::vector<float> arm(body.size(), -1), wrist(body.size());
                std::vector<Vector3> spine(body.size());
                for (size_t i = 0; i < std::min(body.size(), rig.Weights.size()); ++i)
                {
                    auto &skin = rig.Weights[i];
                    arm[i] = 0;
                    for (int j = 0; j < 4; ++j)
                        if (skin.Bone[j] == Rig::LeftArm || skin.Bone[j] == Rig::RightArm)
                            arm[i] += skin.Weight[j];
                        else if (skin.Bone[j] == Rig::LeftArm + 2 || skin.Bone[j] == Rig::RightArm + 2)
                            wrist[i] += skin.Weight[j];
                        else if (skin.Bone[j] == 0)
                            spine[i].x += skin.Weight[j];
                        else if (skin.Bone[j] == 1)
                            spine[i].y += skin.Weight[j];
                        else if (skin.Bone[j] == 2)
                            spine[i].z += skin.Weight[j];
                }
                each(
                    [&](unsigned a, unsigned b, unsigned c)
                    {
                        auto ab = body[b] - body[a], ac = body[c] - body[a];
                        int steps = std::clamp(int(std::ceil(std::max(Length(ab), Length(ac)) / .058f)), 1, 20);
                        for (int i = 0; i <= steps; ++i)
                            for (int j = 0; j <= steps - i; ++j)
                            {
                                // 从整数步数求剩余系数，避免恰在三角形边上时出现负的浮点尾差。
                                float x = float(i) / steps, y = float(j) / steps, z = float(steps - i - j) / steps;
                                auto p = body[a] + ab * x + ac * y;
                                auto n = Unit(normals[a] * z + normals[b] * x + normals[c] * y);
                                float weight = arm[a] * z + arm[b] * x + arm[c] * y;
                                auto torso = spine[a] * z + spine[b] * x + spine[c] * y;
                                float grip = wrist[a] * z + wrist[b] * x + wrist[c] * y;
                                Cells[Key(p)].push_back({p, n, weight, torso, grip});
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

            // 贴身腰片的原骨架往往在髋部与脊柱间只用一根骨骼。按体表重分配这段权重，
            // 否则即使静止时留有间隙，腰部旋转也会把一侧衣片带进皮肤。保留垂饰的独立骨骼。
            void FitWaist(Vertex &v, const Rig &rig) const
            {
                auto p = v.Position;
                float blend = Smooth((p.y - rig.Rest[0].y - .29f) / .75f) *
                              Smooth((rig.Rest[2].y + .27f - p.y) / .65f);
                if (!blend)
                    return;
                Vector3 source{};
                for (int j = 0; j < 4; ++j)
                {
                    if (v.Weights[j] <= 0)
                        continue;
                    if (v.Indices[j] == 0)
                        source.x += v.Weights[j];
                    else if (v.Indices[j] == 1)
                        source.y += v.Weights[j];
                    else if (v.Indices[j] == 2)
                        source.z += v.Weights[j];
                    else
                        return;
                }
                auto sample = Nearest(p);
                if (!sample)
                    return;
                auto spine = sample->Spine;
                float total = spine.x + spine.y + spine.z;
                if (total < .86f)
                    return;
                blend *= Smooth((total - .86f) / .12f) * Smooth((Cell - Length(p - sample->Point)) / .193f);
                if (!blend)
                    return;
                auto w = source * (1 - blend) + spine * (blend / total);
                v.Indices[0] = 0;
                v.Indices[1] = 1;
                v.Indices[2] = 2;
                v.Weights[0] = w.x;
                v.Weights[1] = w.y;
                v.Weights[2] = w.z;
                v.Weights[3] = 0;
            }

            // 腕带使用贴近皮肤的权重，防止屈腕时被手掌拉入小臂。远离皮肤的宽袖沿用袖片绑定。
            void FitWrist(Vertex &v, const Rig &rig) const
            {
                int wrist = (v.Position.x > 0 ? Rig::LeftArm : Rig::RightArm) + 2;
                auto d = v.Position - rig.Rest.at(wrist);
                if (LengthSquared(d) > .84f)
                    return;
                float old = 0;
                for (int i = 0; i < 4; ++i)
                    if (v.Indices[i] == wrist)
                        old += v.Weights[i];
                    else if (v.Weights[i] > 0 && v.Indices[i] != wrist - 1)
                        return;
                auto nearest = Nearest(v.Position);
                if (!nearest)
                    return;
                float fade = Smooth((.225f - Length(v.Position - nearest->Point)) / .115f);
                if (fade <= 0)
                    return;
                float t = std::clamp(std::lerp(old, nearest->Wrist, fade), 0.f, 1.f);
                v.Attach(wrist - (t < .5f));
                v.Indices[1] = float(wrist - (t >= .5f));
                v.Weights[0] = std::max(t, 1 - t);
                v.Weights[1] = 1 - v.Weights[0];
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

        // 从上、下两面采样鞋床。脚链可能绕脚踝一圈，但在前掌处只有一层薄片。
        // 凉鞋的鞋底延伸到脚趾前方，鞋尖没有鞋面，必须保留鞋带间的脚背和脚趾。
        struct Footprint
        {
            static constexpr int Rows = 35, Columns = 13;
            static constexpr float Start = .32f, Step = .06f, Across = .045f;

            struct Depth
            {
                float Low = 100, High = -100;
            };
            struct Fit
            {
                bool Bare = false, Open = false;
                float Tip = 0, Bed = 0, Center = 0;
                bool Closed = false;
                bool Pitched = false;
                float Throat = 0;
            };
            std::array<std::array<Depth, Columns>, Rows> Samples{};
            float Center;
            float Bottom = 100, Heel = 0;

            explicit Footprint(float ankle) : Center(std::abs(ankle) - .105f) {}

            // 部分细跟鞋的绑定姿态保留了向前的足弓角度。鞋跟着地点应在踝下。
            // 只修正显著偏前的细跟，鞋床、坡跟和厚底鞋沿用原形。
            void LocateHeel(const GpuMeshData &mesh, int side, float bottom)
            {
                Heel = 0;
                if (bottom > -.28f)
                    return;
                float left = 100, back = 100, right = -100, front = -100;
                for (int i = 0; i < mesh.VertexCount; ++i)
                {
                    auto p = Read(mesh, i).Position;
                    if ((p.x < 0) != side || p.y > bottom + .135f || p.z >= .50f)
                        continue;
                    left = std::min(left, std::abs(p.x));
                    right = std::max(right, std::abs(p.x));
                    back = std::min(back, p.z);
                    front = std::max(front, p.z);
                }
                if (right >= left && back > .19f && front - back < .135f && right - left < .17f &&
                    std::abs((left + right) * .5f - Center) < .21f)
                {
                    Bottom = bottom;
                    Heel = (front + back) * .5f;
                }
            }

            void Triangle(Vector3 a, Vector3 b, Vector3 c)
            {
                if (std::min({a.y, b.y, c.y}) > 1.28f || std::max({a.z, b.z, c.z}) < Start)
                    return;
                a.x = std::abs(a.x);
                b.x = std::abs(b.x);
                c.x = std::abs(c.x);
                auto u = b - a, v = c - a;
                float det = u.x * v.z - u.z * v.x;
                if (std::abs(det) < 1.e-6f)
                    return;
                float left = Center - Across * (Columns / 2);
                auto [x0, x1] = std::minmax({a.x, b.x, c.x});
                auto [z0, z1] = std::minmax({a.z, b.z, c.z});
                int row = std::max(0, int(std::ceil((z0 - Start) / Step)));
                int col = std::max(0, int(std::ceil((x0 - left) / Across)));
                for (int r = row; r < Rows && Start + r * Step <= z1; ++r)
                    for (int k = col; k < Columns && left + k * Across <= x1; ++k)
                    {
                        float x = left + k * Across - a.x, z = Start + r * Step - a.z;
                        float s = (x * v.z - z * v.x) / det, t = (z * u.x - x * u.z) / det;
                        if (s < 0 || t < 0 || s + t > 1)
                            continue;
                        float y = a.y + s * u.y + t * v.y;
                        if (y > 1.36f)
                            continue;
                        auto &sample = Samples[r][k];
                        sample.Low = std::min(sample.Low, y);
                        sample.High = std::max(sample.High, y);
                    }
            }

            Fit Measure(float rise, bool pitched) const
            {
                int tip = -1, volume = 0, total = 0;
                for (int i = 0; i < Rows; ++i)
                {
                    int width = 0;
                    for (auto p : Samples[i])
                    {
                        width += p.Low <= p.High;
                        volume += p.High - p.Low > .115f;
                    }
                    if (width >= 6)
                        tip = i;
                    total += width;
                }
                if (tip < 7 || total < 55)
                    return {true};
                if (volume * 7 < total && rise <= .05f && !pitched)
                    return {true};
                // 从鞋尖向后寻找连续的鞋面。前掌有鞋底、上方只有细带时，
                // 最后一排闭合片的位置决定脚背要露出多少。
                int start = tip + 1, run = 0;
                for (int i = tip; i >= 0; --i)
                {
                    int covered = 0;
                    for (auto p : Samples[i])
                        covered += p.High - p.Low > .166f;
                    if (covered >= 7)
                    {
                        start = i;
                        ++run;
                    }
                    else if (run || tip - i > 3)
                        break;
                }
                float throat = run >= 3 ? Start + start * Step : 0.f;
                int upper = 0, thick = 0;
                std::array<float, Columns * 3> floor{};
                int n = 0;
                float center = 0;
                for (int i = tip - 2; i <= tip; ++i)
                    for (int k = 0; k < Columns; ++k)
                    {
                        auto p = Samples[i][k];
                        if (p.High < p.Low)
                            continue;
                        upper += p.High - p.Low > .145f;
                        thick += p.High - p.Low > .181f;
                        floor[n++] = p.High;
                        center += Center + (k - Columns / 2) * Across;
                    }
                if (n < 15)
                    return {};
                std::sort(floor.begin(), floor.begin() + n);
                // 厚底凉鞋在鞋尖下方也有一定厚度。鞋床的上表面为连续平面，
                // 包住脚趾的鞋头则在此处明显弯曲、变厚。
                float variation = floor[n * 9 / 10] - floor[n / 10];
                if (upper > 3 && ((thick > 3 && (!pitched || variation > .017f)) || variation > .047f))
                    return {false, false, Start + tip * Step, floor[n / 2], center / n, true, pitched, throat};
                if (rise <= .05f && !pitched)
                    return {};
                return {false, true, Start + tip * Step, floor[n / 2], center / n, false, pitched};
            }
        };

        // 在小腿和大腿上沿骨轴取截面。只有连续闭合且不透明的筒形衣片才遮住内层，
        // 分腿记录，避免一只靴子或单侧开衩遮掉另一侧。切换服装时按槽恢复原有皮肤。
        struct LegLayers
        {
            static constexpr int Levels = 73, Rays = 16;
            static constexpr float Step = .15f, Bottom = .8f;

            struct Slice
            {
                Vector3 Center{};
                std::bitset<Rays> Mask{};
            };

            std::array<std::array<Slice, Levels>, 2> Legs{};
            std::array<Vector3, Rays> Direction{};
            std::array<Slice, Levels> Waist{};
            float Hip;

            explicit LegLayers(const Rig &rig) : Hip(rig.Rest[8].y)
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
                        Waist[i].Center.y = y;
                    }
                }
            }

            void Include(const NativeSceneRenderer &r, std::stop_token token, bool skirt = false)
            {
                // 透光袜口和破洞下面仍需完整腿部，不能按实心靴筒裁掉内层。
                if ((r.Slot == 5 || r.Slot == 6) && !r.Materials.empty() && r.Materials.front() &&
                    r.Materials.front()->Floats.contains("IndependentSheerKnit"))
                    return;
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
                            auto intersect = [&](Slice &slice, float inner, float outer)
                            {
                                if (slice.Mask.all())
                                    return;
                                auto a = p[0] - slice.Center, b = p[1] - slice.Center;
                                for (int j = 0; j < Rays; ++j)
                                {
                                    auto d = Direction[j];
                                    float u = d.x * a.z - d.z * a.x, w = d.x * b.z - d.z * b.x;
                                    if ((u > 0) == (w > 0) || slice.Mask[j])
                                        continue;
                                    float k = u / (u - w);
                                    float distance = Dot(a + (b - a) * k, d);
                                    if (distance >= inner && distance < outer &&
                                        IsOpaque(r.Diffuse.get(), {std::lerp(uv[0].x, uv[1].x, k),
                                                                   std::lerp(uv[0].y, uv[1].y, k)}))
                                        slice.Mask.set(j);
                                }
                            };
                            if (skirt)
                            {
                                if (y > Hip - 1.25f && y < Hip + .88f)
                                    intersect(Waist[i], .84f, 3.45f);
                                continue;
                            }
                            intersect(Legs[p[0].x + p[1].x < 0][i], .04f, std::clamp(.63f + y * .116f, .85f, 1.31f));
                            if (r.Slot == 1 && y > Hip - .72f && y < Hip + 2.12f)
                                intersect(Waist[i], .28f, 2.34f);
                        }
                    }
                }
            }

            LegCover ClosedLegs(int slot) const
            {
                // 套装可以把靴筒和鞋底分到不同槽。只隐藏两腿都被连续、不透明的筒形面包围的部分。
                int start = -1, end = -1;
                for (int i = 0; i < Levels && Legs[0][i].Center.y < Hip; ++i)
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
                // 两条裤腿在髋部合并。只有裤管连续贴合到髋下、腰围也闭合时才延长遮挡范围。
                // 袜槽可能装有独立的裙摆或鞋饰，普通短靴和开衩裙不能遮住这些 MOD。
                if (slot == 1 && Legs[0][end].Center.y > Hip - .78f)
                {
                    int belt = end;
                    while (belt + 1 < Levels && Waist[belt + 1].Mask.count() >= 14)
                        ++belt;
                    if (Waist[belt].Center.y > Hip + .46f && belt > end + 3)
                        return {slot, Bottom + start * Step, Bottom + (belt + .5f) * Step, true};
                }
                return {slot, Bottom + start * Step, Bottom + (end + .5f) * Step};
            }

            void Hide(const std::vector<Vector3> &body, std::vector<int> &hidden, int slot, float top,
                      bool preserveWindows) const
            {
                // 连体长靴可能与裤子在同一张网格内，找不到独立的靴口。逐侧检查踝部的
                // 连续封闭截面，补上截面以下的后跟。保留露趾鞋的前掌和细带间的皮肤。
                bool heel[2]{};
                if (slot == 7)
                    for (int side = 0; side < 2; ++side)
                    {
                        const auto &leg = Legs[side];
                        heel[side] = std::all_of(leg.begin(), leg.begin() + 5,
                                                 [](const Slice &s) { return s.Mask.count() >= 13; });
                    }
                for (size_t i = 0; i < body.size(); ++i)
                {
                    auto p = body[i];
                    if (p.y >= top || hidden[i] != -1)
                        continue;
                    auto &leg = Legs[p.x < 0];
                    if (heel[p.x < 0] && p.y < Bottom + 2 * Step && p.z < leg.front().Center.z + .31f)
                        hidden[i] = slot;
                    if (p.y < Bottom)
                        continue;
                    int k = int(std::round((p.y - Bottom) / Step));
                    if (k >= Levels || LengthSquared(p - leg[k].Center) > 1.62f)
                        continue;
                    if (preserveWindows)
                    {
                        // 裤缝会使用透明拼接。沿相邻截面为透光的扇区保留衬底，其他方向仍由裤片覆盖。
                        auto d = p - leg[k].Center;
                        auto radial = Unit({d.x, 0, d.z});
                        bool exposed = false;
                        for (int j = std::max(0, k - 1); j <= std::min(Levels - 1, k + 1); ++j)
                            for (int ray = 0; ray < Rays; ++ray)
                                if (!leg[j].Mask[ray] && Dot(Direction[ray], radial) > .84f)
                                    exposed = true;
                        if (exposed)
                            continue;
                    }
                    int enclosed = 0;
                    for (int j = std::max(0, k - 3); j <= std::min(Levels - 1, k + 3); ++j)
                        enclosed += leg[j].Mask.count() >= 13;
                    if ((enclosed >= 4 && leg[k].Mask.count() >= 12) || enclosed == 6)
                        hidden[i] = slot;
                }
            }
        };

        // 连裤装的两条内缝在髋下合并。接缝在身体深处时，最近面可能是另一条腿，
        // 单靠法线投影无法让它退出体表。用中面处的实际下缘校正裤裆和相邻的后片。
        void FitTrouserSeam(const Rig &rig, const NativeCharacterScene &scene, std::span<const Vector3> body,
                            std::span<const Corner> corners, std::stop_token token)
        {
            float hip = rig.Rest[8].y;
            auto sample = [hip](float &height, Vector3 p)
            {
                if (std::abs(p.x) < .027f && std::abs(p.z) < .52f && p.y > hip - 1.61f)
                    height = std::min(height, p.y);
            };
            float seat = hip, seam = hip;
            for (auto &corner : corners)
                sample(seat, body[corner.Index]);
            if (seat >= hip - .25f)
                return;
            for (auto &r : scene.Renderers)
                if (r->Slot == 1 && IsClothing(*r))
                    for (int i = 0; i < r->Mesh->VertexCount; ++i)
                        sample(seam, Read(*r->Mesh, i).Position);
            if (seam >= hip || seam <= seat - .03f)
                return;
            float drop = std::clamp(seam - seat + .085f, 0.f, .54f);
            for (auto &r : scene.Renderers)
                if (r->Slot == 1 && IsClothing(*r))
                    for (int i = 0; i < r->Mesh->VertexCount; ++i)
                    {
                        if ((i & 4095) == 0)
                            CheckCancelled(token);
                        auto v = Read(*r->Mesh, i);
                        auto &p = v.Position;
                        float x = std::abs(p.x);
                        float center = Smooth((.80f - x) / .72f);
                        float fold = Smooth((1.12f - std::abs(p.y - seam)) / .88f);
                        float turn = Smooth((1.06f - std::abs(p.z)) / .52f);
                        float panel = Smooth((1.26f - x) / .54f) * Smooth((.94f - std::abs(p.y - seat)) / .74f);
                        p.y -= drop * center * fold * turn;
                        p.z -= .133f * panel * Smooth((-.16f - p.z) / .36f);
                        Write(*r->Mesh, i, v);
                    }
        }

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
                const auto &palm = rig.Palms[side < 0 ? 1 : 0];
                auto axis = palm.Length > 0 ? palm.Along : Unit({side * .38f, -.71f, .61f});
                auto across = palm.Length > 0 ? palm.Across : Unit(Cross(axis, {0, 0, 1}));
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
                if (palm.Length > 0)
                    for (auto &band : bands)
                        band.Width *= std::clamp(palm.Width / .68f, .71f, 1.12f);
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
            float rib = Smooth((upper - .99f) / .73f) * Smooth((lower - .25f) / .93f);
            p.y -= center * front * height * .019f;
            p.z += center * front * (.074f * height - .008f - .144f * rib) * Smooth((lower + .48f) / .79f);
            float taper = Smooth((lower - .10f) / 1.13f) * Smooth((upper - .14f) / 1.64f);
            p.x *= 1 - center * taper * .092f;
        }

        // 领带或飘带可能和衬衣同槽，单独贴体会让领结下面一段埋进前襟。
        // 仅处理从领口向下的狭长前片，沿中线寻找外衣表面，保留摆端原有的倾斜和开叉。
        void FitNeckwear(GpuMeshData &mesh, const Rig &rig, const NativeCharacterScene &scene, std::stop_token token)
        {
            const float shoulder = rig.Rest[Rig::LeftArm].y;
            float bottom = shoulder, top = 0.f, left = 0.f, right = 0.f;
            for (int i = 0; i < mesh.VertexCount; ++i)
            {
                auto p = Read(mesh, i).Position;
                if (!(std::abs(p.x) <= .72f && p.z >= .08f && std::abs(p.y) < 32))
                    return;
                bottom = std::min(bottom, p.y);
                top = std::max(top, p.y);
                left = std::min(left, p.x);
                right = std::max(right, p.x);
            }
            if (top < shoulder - .51f || top > rig.Rest[3].y + .67f || bottom > shoulder - 2.5f ||
                bottom < rig.Rest[0].y - .41f || left > -.12f || right < .12f)
                return;

            constexpr int bins = 32;
            float step = (top - bottom) / bins;
            std::array<float, bins> front{};
            auto index = [&](float y) { return int(std::clamp((y - bottom) / step, 0.f, float(bins - 1))); };
            for (const auto &outer : scene.Renderers)
            {
                if (!IsClothing(*outer) || outer->Slot || outer->Mesh.get() == &mesh)
                    continue;
                const auto &other = *outer->Mesh;
                for (int i = 0; i < other.VertexCount; ++i)
                {
                    if ((i & 4095) == 0)
                        CheckCancelled(token);
                    auto p = Read(other, i).Position;
                    if (!(p.y <= top && p.y >= bottom && std::abs(p.x) <= .37f))
                        continue;
                    auto &z = front[index(p.y)];
                    z = std::max(z, p.z);
                }
            }
            if (*std::max_element(front.begin(), front.end()) < .66f)
                return;
            std::array<float, bins> shift{};
            for (int i = 0; i < mesh.VertexCount; ++i)
            {
                auto p = Read(mesh, i).Position;
                if (std::abs(p.x) > .26f)
                    continue;
                int k = index(p.y);
                shift[k] = std::max(shift[k], std::clamp(front[k] + .063f - p.z, 0.f, .298f));
            }
            for (int i = 0; i < mesh.VertexCount; ++i)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                auto v = Read(mesh, i);
                auto &p = v.Position;
                float layer = 0.f;
                for (int j = 0; j < bins; ++j)
                {
                    float d = (p.y - bottom - (j + .5f) * step) * 2.37f;
                    layer = std::max(layer, shift[j] * std::exp2(-d * d));
                }
                float frontWeight = Smooth((p.z - .43f) / .53f);
                p.z += frontWeight * layer;
                Write(mesh, i, v);
            }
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

        // 袜尖的网格有时沿用平足姿势，鞋跟的根节点抬高量却会作用于整个人物。
        // 按左右鞋床分别估计尚未补足的落差，已经随鞋弯曲的袜子和脚链保持原状。
        struct SockFit
        {
            float Tip = 0, Floor = 100, Gap = 0;
            int Count = 0;

            void Include(Vector3 p)
            {
                if (p.y >= .81f || p.z < .71f || p.z > 2.33f)
                    return;
                Tip = std::max(Tip, p.z);
                Floor = std::min(Floor, p.y);
                ++Count;
            }

            void Measure(const Footprint::Fit &shoe)
            {
                if (Count < 4 || Tip < .95f || (!shoe.Open && !shoe.Closed) || shoe.Tip < .78f ||
                    (shoe.Closed && shoe.Pitched))
                    return;
                float bed = shoe.Bed - (shoe.Closed ? .139f : .021f);
                float distance = Floor - bed;
                if (distance > .095f)
                    Gap = std::min(distance, 1.42f);
            }

            Vector3 Fit(Vector3 p, const Footprint::Fit &shoe) const
            {
                float front = Smooth((p.z - .13f) / std::max(.58f, .64f * Tip));
                float arc = Smooth((1.4f - p.y) / 1.01f);
                float center = std::copysign(shoe.Center, p.x);
                float length = std::clamp((shoe.Tip - (shoe.Closed ? .097f : .04f)) / Tip, .56f, 1.0f);
                float height = p.y - Floor;
                float profile = shoe.Closed ? .37f : .65f;
                float inner = Smooth((Gap - .09f) / .25f);
                p.x = std::lerp(p.x, center, arc * inner * (.06f + front * (shoe.Closed ? .36f : .14f)));
                p.z *= 1 - arc * (1 - length);
                p.y -= arc * std::lerp(std::max(0.f, Gap - .49f),
                                       Gap + std::max(0.f, height) * (1 - profile), front);
                return p;
            }
        };

        void Project(const SkinSurface &surface, NativeSceneRenderer &renderer, int slot, const Rig &rig, bool heels,
                     const std::array<Footprint::Fit, 2> &foot, std::stop_token token)
        {
            auto &m = *renderer.Mesh;
            std::array<SockFit, 2> socks;
            GpuBlendFrame flat;
            flat.Weight = 100;
            std::vector<Vector3> delta(m.VertexCount), sum(m.VertexCount);
            std::vector<unsigned> count(m.VertexCount);
            bool close = slot == 5 || slot == 6;
            if (close && !heels)
            {
                for (int i = 0; i < m.VertexCount; ++i)
                {
                    if ((i & 4095) == 0)
                        CheckCancelled(token);
                    auto p = Read(m, i).Position;
                    socks[p.x < 0].Include(p);
                }
                for (int j = 0; j < 2; ++j)
                    socks[j].Measure(foot[j]);
            }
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
                // 肩胛上方的衣片可能紧贴背部凹面。该处保留朝外投影，避免把整片后背
                // 当作袖窿的内折边。接近腋下和前胸时继续使用原有的折边限制。
                if (slot == 0 || slot == 2)
                {
                    float upper = p.y - rig.Rest[Rig::LeftArm].y;
                    float shoulderBlade = Smooth((1.33f - std::abs(p.x)) / .4f) * Smooth((.81f - std::abs(upper - .19f)) / .44f);
                    amount *= 1 - shoulderBlade * Smooth((-.095f - p.z) / .21f);
                }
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
                    auto &fit = foot[v.Position.x < 0];
                    float weight = Smooth((v.Position.y - 1.06f) / .68f);
                    if (fit.Bare)
                    {
                        // 脚背上的单层纹样随脚掌弯曲。鞋面缺失的脚链无需避让鞋底。
                        auto &p = v.Position;
                        p.x += std::copysign(.105f * Smooth((1.81f - p.y) / .98f), p.x);
                        p.y += .07f * Smooth((1.1f - p.y) / .65f);
                        Write(m, i, v);
                        delta[i] = surface.Offset(p, .042f, false);
                        continue;
                    }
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
                if (slot == 7)
                {
                    if (foot[rest.x < 0].Bare)
                        v.Position += surface.Offset(v.Position, .036f, false);
                    else if (rest.y > 1.06f)
                        v.Position += surface.Offset(v.Position, .052f, false) * Smooth((rest.y - 1.06f) / .68f);
                }
                if (slot <= 3)
                    surface.FitWaist(v, rig);
                if (slot == 4)
                {
                    auto wrist = rig.Rest.at((v.Position.x > 0 ? Rig::LeftArm : Rig::RightArm) + 2);
                    if (LengthSquared(v.Position - wrist) < 4.f)
                    {
                        // 手背与腕口的大三角形会跨过峰值。平滑衣片后再保留指套厚度，
                        // 接近另一根手指时不把指缝向反方向挤开。
                        auto amount = Smooth((.76f - Length(v.Position - wrist)) / .37f);
                        auto offset = surface.Offset(v.Position, .017f + amount * .022f, false);
                        v.Position += offset * Smooth((.087f - Length(offset)) / .048f);
                        surface.FitWrist(v, rig);
                    }
                }
                if (shoulder(v.Position) > 0)
                {
                    v.Position += surface.Offset(v.Position, .037f, false) * (shoulder(v.Position) * contact[i]);
                    surface.FitShoulder(v, rig);
                }
                if (close)
                {
                    v.Position += surface.Offset(v.Position, slot == 6 ? .069f : .049f, false);
                    const auto &shoe = foot[rest.x < 0];
                    auto &sock = socks[rest.x < 0];
                    if (sock.Gap > 0 && rest.y < 1.4f)
                    {
                        // 体表投影在袜尖处可能命中另一根脚趾，沿原袜底的连续曲面弯折。
                        auto old = v;
                        float w = Smooth((1.4f - rest.y) / .72f);
                        auto bend = [&](Vector3 q)
                        {
                            return q * (1 - w) + sock.Fit(q, shoe) * w;
                        };
                        auto source = rest * w + v.Position * (1 - w);
                        v.Position = bend(source);
                        Vector3 t{v.Tangent.x, v.Tangent.y, v.Tangent.z};
                        auto b = Cross(v.Normal, t);
                        auto along = (bend(source + t * .001f) - v.Position) * 1000;
                        auto across = (bend(source + b * .001f) - v.Position) * 1000;
                        v.Normal = Unit(Cross(along, across), v.Normal);
                        t = Unit(along, t);
                        v.Tangent = {t.x, t.y, t.z, v.Tangent.w};
                        flat.Indices.push_back(unsigned(i));
                        flat.Positions.push_back(old.Position - v.Position);
                        flat.Normals.push_back(old.Normal - v.Normal);
                        flat.Tangents.push_back(Vector3{old.Tangent.x, old.Tangent.y, old.Tangent.z} - t);
                    }
                    else if (shoe.Pitched && shoe.Closed && rest.y < 1.52f)
                    {
                        // 袜尖随足弓沿斜面收进鞋头，鞋面开口处沿脚背投影，防止脚跟和足弓穿出袜面。
                        auto &p = v.Position;
                        auto old = p;
                        float amount = Smooth((1.52f - rest.y) / .91f);
                        float toe = Smooth((rest.z - .35f) / 1.11f);
                        float center = std::copysign(shoe.Center, rest.x);
                        auto q = rest;
                        q.x = center + (q.x - center) * std::lerp(.96f, .66f, toe);
                        q.z *= std::lerp(.87f, .81f, toe) * std::clamp(shoe.Tip / 1.65f, .73f, 1.f);
                        q.y = std::lerp(q.y - .068f, shoe.Bed - .108f + .47f * q.y, toe);
                        p = p * (1 - amount) + q * amount;
                        float opening = Smooth((shoe.Throat + .04f - p.z) / .33f);
                        p += surface.Offset(p, .055f, false) * opening;
                        flat.Indices.push_back(unsigned(i));
                        flat.Positions.push_back(old - p);
                        flat.Normals.push_back({});
                        flat.Tangents.push_back({});
                    }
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
            if (!flat.Indices.empty())
            {
                GpuBlendShape blend;
                blend.Name = "Barefoot";
                blend.Frames.push_back(std::move(flat));
                m.BlendShapes.push_back(std::move(blend));
                renderer.BlendWeights.push_back(0);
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
                float h = p.y - .34f - .214f * p.z + .080f * p.x * p.x;
                if (h < -.42f || h > 1.72f || std::abs(p.x) > 1.65f || std::abs(p.z) > 1.74f)
                    continue;
                float radius = Length({p.x / .865f, std::max(.0f, h) / .92f, p.z / 1.054f});
                if (radius < .874f)
                    continue;
                float limit = .27f + .21f * std::clamp(p.z, -1.f, 1.f);
                float fall = Smooth((h + .34f) / .31f);
                // 额前发束仅压入帽沿内侧，帽檐下方沿额头前侧垂落。
                if (r->Role == "accessory")
                    fall *= 1 - .75f * Smooth((p.z - .43f) / .42f) * Smooth((.15f - h) / .22f);
                float s = std::lerp(1.f, .874f / radius, fall * Smooth((limit + .31f - h) * 4));
                vertex.Position = anchor + (x * (p.x * s) + y * (.34f + (p.y - .34f) * s) + z * (p.z * s)) * scale;
                Write(m, i, vertex);
            }
        }
    }

    // 头圈、额坠和镶边可能分为数个渲染器。只对围住枕骨的硬质头圈求接触，
    // 在同一槽位共用刚性变换。独立耳饰、竖直发簪、发束和帽檐不参与。
    void SeatHeadbands(const NativeCharacterScene &scene, Vector3 head, float scale, std::stop_token token)
    {
        if (!std::isfinite(scale) || scale < .25f)
            return;
        constexpr int sectors = 24;
        constexpr int levels = 18;
        constexpr float floor = .48f, step = .06f;
        auto locate = [](Vector3 q)
        {
            float angle = std::atan2(q.x, .1f - q.z);
            return std::clamp(int((angle / std::numbers::pi_v<float> + 1.f) * (sectors * .5f)), 0, sectors - 1);
        };
        auto radius = [](Vector3 q) { return std::hypot(q.x, (q.z - .1f) * .84f); };
        auto valid = [](GpuMeshData *m)
        {
            return m && m->VertexCount > 0 && m->VertexBytes.size() == sizeof(Vertex) * size_t(m->VertexCount);
        };
        std::map<int, std::vector<GpuMeshData *>> groups;
        std::unordered_set<GpuMeshData *> seen;
        for (auto &r : scene.Renderers)
        {
            if (!r->Part || r->Role != "accessory" || !valid(r->Mesh.get()) || r->Brim ||
                r->Part->Parameters.String("parentKey") != "N_Head_top" || r->Materials.empty() ||
                !r->Materials.front() || r->Materials.front()->Floats.contains("IndependentHair") ||
                !seen.insert(r->Mesh.get()).second)
                continue;
            groups[r->Slot].push_back(r->Mesh.get());
        }
        if (groups.empty())
            return;
        // 记录各方向和高度的发束外边界。每个方向的外伸量设上限，防止单根飞发将整件头饰顶起。
        float envelope[sectors][levels]{};
        for (auto &r : scene.Renderers)
        {
            if (r->Role != "hair" || !valid(r->Mesh.get()) || r->Materials.empty() || !r->Materials.front() ||
                r->Materials.front()->Floats.contains("IndependentOrnament") || !seen.insert(r->Mesh.get()).second)
                continue;
            for (int i = 0; i < r->Mesh->VertexCount; ++i)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                auto q = (Read(*r->Mesh, i).Position - head) / scale;
                if (!(q.y >= floor && q.y < floor + levels * step && q.z < .32f))
                    continue;
                float d = radius(q);
                if (!(d > .36f && d < 1.18f))
                    continue;
                auto &cell = envelope[locate(q)][std::min(int((q.y - floor) / step), levels - 1)];
                cell = std::max(cell, d);
            }
        }
        for (auto &[_, group] : groups)
        {
            std::array<float, sectors> rim;
            rim.fill(FLT_MAX);
            std::array<float, sectors> span{};
            float top = 0, low = FLT_MAX;
            for (auto *mesh : group)
                for (int i = 0; i < mesh->VertexCount; ++i)
                {
                    if ((i & 4095) == 0)
                        CheckCancelled(token);
                    auto q = (Read(*mesh, i).Position - head) / scale;
                    top = std::max(top, q.y);
                    low = std::min(low, q.y);
                    if (!(q.y >= floor && q.y < 1.41f && q.z < .38f))
                        continue;
                    float d = radius(q);
                    if (!(d > .6f && d < 1.08f))
                        continue;
                    auto k = locate(q);
                    if (q.y < rim[k])
                    {
                        rim[k] = q.y;
                        span[k] = d;
                    }
                }
            if (low < .28f || top > 2.7f)
                continue;
            int count = 0, contact = 0;
            float pressure = 0;
            for (int k = 5; k < 19; ++k)
            {
                if (rim[k] == FLT_MAX)
                    continue;
                ++count;
                int y = int((rim[k] - floor) / step);
                float outer = std::max(envelope[k][y], envelope[k][y + 1]);
                float gap = outer + .025f - span[k];
                if (gap > 0)
                {
                    ++contact;
                    pressure += std::min(.09f, gap);
                }
            }
            if (count < 9 || contact < 4)
                continue;
            // 绕耳上方转动，前端保留额饰与额头的间距，后沿沿头骨切线向上。
            float t = Smooth(pressure / (.041f * count));
            auto tilt = AngleAxisDegrees(3.55f * t, {1, 0, 0});
            auto pivot = head + Vector3{0, .96f, .24f} * scale;
            auto lift = Vector3{-.012f, .019f, -.022f} * (scale * t);
            for (auto *mesh : group)
                for (int i = 0; i < mesh->VertexCount; ++i)
                {
                    if ((i & 4095) == 0)
                        CheckCancelled(token);
                    auto v = Read(*mesh, i);
                    v.Position = pivot + Rotate(tilt, v.Position - pivot) + lift;
                    v.Normal = Rotate(tilt, v.Normal);
                    auto a = Rotate(tilt, {v.Tangent.x, v.Tangent.y, v.Tangent.z});
                    v.Tangent = {a.x, a.y, a.z, v.Tangent.w};
                    Write(*mesh, i, v);
                }
        }
    }

    void FitCollar(const Rig &rig, GpuMeshData &mesh, std::stop_token token)
    {
        if (mesh.VertexCount <= 0 || mesh.VertexBytes.size() != sizeof(Vertex) * size_t(mesh.VertexCount))
            return;
        auto head = rig.Rest.at(Rig::Head);
        auto shoulders = (rig.Rest.at(Rig::LeftArm) + rig.Rest.at(Rig::RightArm)) * .5f;
        auto pivot = head * .54f + shoulders * .46f;
        float low = head.y, high = shoulders.y, left = pivot.x, right = pivot.x;
        for (int i = 0; i < mesh.VertexCount; ++i)
        {
            if ((i & 4095) == 0)
                CheckCancelled(token);
            auto p = Read(mesh, i).Position;
            low = std::min(low, p.y);
            high = std::max(high, p.y);
            left = std::min(left, p.x);
            right = std::max(right, p.x);
        }
        // 只调整横跨两肩、向上遮住下颌的短领。长披风及独立垂坠装饰仍用自身的挂点。
        if (left > pivot.x - .9f || right < pivot.x + .9f || right - left > 5.6f ||
            low < shoulders.y - 1.f || high < head.y || high > head.y + 1.34f)
            return;
        // 领圈前沿避开下颌。后端贴住颈背，前方的翻边保持在锁骨两侧。
        float gap = std::clamp(head.y - shoulders.y, .9f, 2.1f);
        float lower = std::clamp(high - head.y - .28f * gap, -.19f, .27f);
        auto angle = AngleAxisDegrees(8.5f, {1, 0, 0});
        for (int i = 0; i < mesh.VertexCount; ++i)
        {
            if ((i & 4095) == 0)
                CheckCancelled(token);
            auto v = Read(mesh, i);
            auto d = v.Position - pivot;
            v.Position = pivot + Rotate(angle, Product(d, {1.045f, 1, 1})) + Vector3{0, -lower, -.055f};
            v.Normal = Unit(Rotate(angle, Product(v.Normal, {1 / 1.045f, 1, 1})));
            auto a = Unit(Rotate(angle, {v.Tangent.x * 1.045f, v.Tangent.y, v.Tangent.z}));
            v.Tangent = {a.x, a.y, a.z, v.Tangent.w};
            Write(mesh, i, v);
        }
    }

    void FitExposedScalp(NativeSceneRenderer &head, Vector3 pivot, float size, std::stop_token token)
    {
        if (!head.Mesh || head.Role != "head" || head.Materials.empty() ||
            head.Mesh->VertexBytes.size() != size_t(head.Mesh->VertexCount) * sizeof(Vertex))
            return;
        auto &mesh = *head.Mesh;
        float scale = std::clamp(size, .74f, 1.29f);
        // 基础头模预留了发帽的厚度。发顶裸露时补回颅顶和额头的弧度，耳轮从两侧展开。
        // 眼眶、鼻、口和颈根不变。位移和肤色区域都基于同一个绑定姿态，跟随头部动画。
        auto displacement = [](Vector3 p)
        {
            float upper = Smooth((p.y - .36f) / .79f);
            float rear = Smooth((p.y + .33f) / .54f) * (1 - Smooth(p.z / .41f));
            float brow = Smooth((p.z - .34f) / .42f) * Smooth((p.y - .29f) / .54f);
            float dy = (p.y - .216f) / .211f;
            float dz = (p.z + .044f - .26f * (p.y - .216f)) / .187f;
            float ear = Smooth((std::abs(p.x) - .507f) / .127f) *
                        (1 - Smooth((std::sqrt(dy * dy + dz * dz) - .4f) / .85f));
            float rim = .069f + .091f * (p.y - .22f);
            return Vector3{std::copysign(rim * ear, p.x) + .035f * p.x * Smooth((p.y - .61f) / .62f),
                           .226f * std::max(0.f, p.y - .456f) + ear * (.78f * (p.y - .203f) - .038f),
                           .85f * std::lerp(.128f * rear + .116f * brow, .116f, upper) +
                               ear * (.22f * (p.z + .018f) - .135f * (p.y - .19f) - .083f)};
        };
        for (int i = 0; i < mesh.VertexCount; ++i)
        {
            if ((i & 4095) == 0)
                CheckCancelled(token);
            Vertex v = Read(mesh, i);
            Vector3 p = (v.Position - pivot) * (1 / scale);
            auto delta = displacement(p);
            if (LengthSquared(delta) < 1.e-14f)
                continue;
            v.Position += delta * scale;
            auto gradient = [&](Vector3 axis)
            {
                constexpr float h = .001f;
                auto d = axis * h;
                return axis + (displacement(p + d) - displacement(p - d)) * (.5f / h);
            };
            auto x = gradient({1, 0, 0}), y = gradient({0, 1, 0}), z = gradient({0, 0, 1});
            if (Dot(x, Cross(y, z)) > .03f)
            {
                v.Normal = Unit(Cross(y, z) * v.Normal.x + Cross(z, x) * v.Normal.y + Cross(x, y) * v.Normal.z, v.Normal);
                Vector3 t = Unit(x * v.Tangent.x + y * v.Tangent.y + z * v.Tangent.z);
                v.Tangent = {t.x, t.y, t.z, v.Tangent.w};
            }
            Write(mesh, i, v);
        }
        head.Materials.front()->Colors["IndependentScalp"] = {pivot.x, pivot.y, pivot.z, scale};
    }

    void FitForeheadOrnament(GpuMeshData &mesh, const GpuMeshData &skull, Vector3 head, float scale)
    {
        // 小型额饰沿用整片的局部坐标，避免把宝石和细枝逐点压平成一层。按实际额头表面留出厚度。
        if (mesh.VertexCount < 3 || mesh.VertexBytes.size() != mesh.VertexCount * sizeof(Vertex) ||
            skull.VertexBytes.size() != skull.VertexCount * sizeof(Vertex) || scale < .1f)
            return;
        Vector3 lo = Read(mesh, 0).Position, hi = lo;
        for (int i = 1; i < mesh.VertexCount; ++i)
        {
            auto p = Read(mesh, i).Position;
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
        auto center = (lo + hi) * .5f;
        auto q = (center - head) / scale;
        if (std::abs(q.x) > .31f || q.y < .29f || q.y > 1.14f || q.z < .34f || q.z > 1.39f ||
            LengthSquared(hi - lo) > .48f * scale * scale)
            return;
        float surface = -FLT_MAX;
        for (int i = 0; i < skull.VertexCount; ++i)
        {
            auto p = Read(skull, i).Position;
            if (std::abs(p.y - center.y) < .105f * scale && std::abs(p.x - center.x) < .12f * scale)
                surface = std::max(surface, p.z);
        }
        if (surface == -FLT_MAX)
            return;
        float delta = std::clamp(surface + .045f * scale - lo.z, 0.f, .38f * scale);
        for (int i = 0; i < mesh.VertexCount; ++i)
        {
            auto v = Read(mesh, i);
            v.Position.z += delta;
            Write(mesh, i, v);
        }
    }

    HairCoverage CheckHairCoverage(const NativeCharacterScene &scene, std::stop_token token, const GpuMeshData *scalp)
    {
        auto head = std::find_if(scene.Renderers.begin(), scene.Renderers.end(),
                                 [](const auto &r)
                                 {
                                     return r->Role == "head" && r->Mesh;
                                 });
        if (head == scene.Renderers.end() || !(*head)->Mesh->VertexCount)
            return HairCoverage::None;
        auto &skull = scalp ? *scalp : *(*head)->Mesh;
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
    void SmoothFace(std::vector<Vector3> &points, Vector3 eye, Vector3 head, std::span<const Corner> corners,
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
        // 轮廓以静止头骨为基准。唇峰、内唇与下颌跨过图集接缝，同一点只移动一次。
        for (auto &p : points)
        {
            float h = head.y + .49f - p.y;
            if (h < -.1f || h > 1.64f || p.z <= head.z)
                continue;
            float a = std::abs(p.x), z = p.z - head.z;
            float x = a - .273f;
            float lid = Smooth((a - .034f) / .117f) * Smooth((.638f - a) / .198f) *
                        Smooth((.193f - std::abs(h - .226f)) / .097f) * Smooth((z - .34f) / .25f);
            float center = Smooth((.146f - std::abs(x)) / .077f);
            float low = Smooth((h - .218f) / .05f);
            p.x += std::copysign(1.f, p.x) * (.0006f - .009f * x) * lid;
            p.y += (.042f * x - .0022f + .036f * (h - .218f) + .003f * (1 - low) * center + .005f * low * center -
                    .006f * low * (1 - center)) * lid;
            float nose = Smooth((.167f - std::abs(h - .497f)) / .102f) * Smooth((.18f - a) / .121f) *
                         Smooth((z - .51f) / .21f);
            float lip = Smooth((.155f - std::abs(h - .712f)) / .091f) * Smooth((.365f - a) / .192f) *
                        Smooth((z - .33f) / .29f);
            float bow = std::exp2(-410.f * (a - .066f) * (a - .066f));
            float ala = Smooth((a - .021f) / .072f) * nose;
            p.x *= 1 + .040f * lip - .077f * nose - .009f * ala;
            p.y += lip * (.001f + .002f * Smooth((a - .03f) / .145f) - .002f * bow + .032f * (h - .708f));
            p.y += (.0011f + .012f * (.50f - h)) * nose - .0046f * ala;
            p.z += .012f * lip * std::exp2(-740.f * (h - .711f) * (h - .711f)) - .014f * ala;
            float jaw = Smooth((h - .58f) / .30f) * Smooth((1.17f - h) / .245f) * Smooth((.66f - a) / .308f) *
                        Smooth((z - .11f) / .38f);
            float chin = Smooth((h - .78f) / .212f) * Smooth((1.28f - h) / .26f) * Smooth((.504f - a) / .274f) *
                         Smooth((z - .21f) / .35f);
            float throat = Smooth((h - .85f) / .21f) * Smooth((1.64f - h) / .35f) * Smooth(z / .29f);
            float angle = Smooth((h - .39f) / .31f) * Smooth((1.032f - h) / .178f) *
                          Smooth((a - .12f) / .19f) * Smooth((.74f - a) / .25f) * Smooth(z / .29f);
            p.x *= 1 + .004f * jaw - .052f * throat + .022f * angle;
            // 鼻梁到鼻尖沿正中线前移，鼻翼附近减小变化，保留正面鼻孔和内眼角的间隔。
            float front = Smooth((z - .22f) / .4f);
            float ridge = std::exp2(-152.f * a * a - 31.f * (h - .26f) * (h - .26f));
            float bridge = Smooth((h - .267f) / .17f) * Smooth((.658f - h) / .128f) *
                           Smooth((.18f - a) / .139f) * front;
            float tip = bridge * Smooth((.099f - std::abs(h - .484f)) / .054f);
            float root = std::exp2(-182.f * a * a - 75.f * (h - .365f) * (h - .365f));
            float septum = std::exp2(-295.f * a * a - 895.f * (h - .556f) * (h - .556f));
            p.z += .033f * bridge + .005f * tip + .006f * ala +
                   (.053f * ridge + .018f * root + .019f * septum) * front;
            p.y -= .003f * tip;
            // 唇珠、下唇和颏部在侧面形成三个连续的弧面。口腔内壁仍收在唇线之后。
            float upper = std::exp2(-2661.f * (h - .666f) * (h - .666f));
            float lower = std::exp2(-2414.f * (h - .735f) * (h - .735f));
            // 嘴角仅在外唇收束处轻轻上扬。内壁与唇缘共享位移，避免在两块 UV 间出现亮缝。
            float fold = std::exp2(-1863.f * (h - .718f) * (h - .718f));
            float outerLip = Smooth((a - .081f) / .072f);
            float corner = Smooth((a - .143f) / .054f);
            p.x *= 1 - lip * (.010f + .031f * fold);
            p.y += lip * (.0004f + .002f * (bow - outerLip + lower) - .0011f * upper +
                          .012f * (h - .71f) + corner * (.0102f + .0021f * fold));
            p.z += lip * (.019f - .004f * upper + .005f * lower + .002f * fold + .002f * bow * upper);
            float point = std::exp2(-120.f * (h - .926f) * (h - .926f));
            float side = Smooth((.65f - z) / .39f);
            p.z += (.035f + .010f * point) * chin + .013f * jaw + .012f * angle + (.026f + .049f * side) * throat;
            p.y += chin * (.013f * Smooth((h - .858f) / .138f) - .004f);
        }

        // 依靠内置图集上稳定的解剖位置刻画鼻根、颏唇沟和下颌缘。把局部曲线加在
        // 滑杆形变之后，极端的脸长、鼻长或唇高也不会把形变留在原来的高度。
        std::vector<bool> moved(points.size());
        for (const auto &corner : corners)
        {
            const float u = corner.UV.x * 1024, x = std::abs(corner.UV.y * 1024 - 529.24f);
            if (u < 832 || x >= 126 || moved[corner.Index] || oral[corner.Index])
                continue;
            moved[corner.Index] = true;
            auto &p = points[corner.Index];
            auto bell = [](float at, float width)
            {
                float t = at / width;
                return std::exp2(-t * t);
            };
            // 鼻梁在眶间收拢，鼻尖略低于鼻翼。鼻孔内侧沿鼻中隔过渡，避免产生锐折。
            float bridge = bell(x, 9.f) * bell(u - 873.f, 13.f);
            float tip = bell(x, 11.f) * bell(u - 886.f, 10.f);
            float septum = bell(x, 5.6f) * bell(u - 901.f, 6.2f);
            p.z -= .011f * tip + .012f * bell(u - 896.f, 6.f) * bell(x, 10.f) - .002f * bridge;
            p.y -= .006f * tip + .004f * septum;
            float mouth = bell(x, 18.f) * Smooth((u - 903.f) / 16.f) * Smooth((955.f - u) / 13.f);
            float cupid = bell(u - 920.f, 3.8f) * bell(x - 4.f, 5.6f);
            float center = bell(u - 939.f, 4.1f) * bell(x, 12.f);
            p.z += mouth * (.005f + .007f * cupid + .006f * center);
            p.y += mouth * (.005f * center - .005f * cupid - .009f * bell(u - 928.f, 10.f));
            p.y += .006f * bell(u - 926.f, 6.f) * bell(x - 9.f, 4.5f);
            // 颏尖至下颌角连续展开，避免沿耳下的 UV 斜线把下巴两侧同时收紧。
            float jaw = Smooth((u - 916.f) / 54.f) * Smooth((1017.f - u) / 28.f);
            float middle = bell(x, 25.f);
            // 舌骨上方的弧面从颏尖向耳根逐渐抬高，跨 UV 时保持颈前边界连续。
            float rise = Smooth((u - 942.f) / 46.f) * Smooth((135.f - x) / 52.f);
            float curve = Smooth((u - 970.f) / 34.f) * Smooth((125.f - x) / 51.f);
            float width = std::abs(p.x);
            float cheek = Smooth((width - .083f) / .29f);
            p.y += (.050f + .008f * bell(width, .056f) + .072f * cheek) * rise + .078f * curve;
            p.x -= p.x * .108f * jaw * bell(x - 53.f, 61.f);
            p.y += .031f * jaw * Smooth((x - 26.f) / 55.f) * Smooth((137.f - x) / 38.f);
            p.z -= .005f * middle * bell(u - 970.f, 11.f);
            p.z += .019f * bell(u - 982.f, 12.f) * bell(x, 54.f);
        }
    }

    void FitEyelids(std::span<Vector3> points, std::span<const Corner> corners, std::span<Vector3> blink, bool female)
    {
        if (blink.size() != points.size())
            throw std::runtime_error("内置眨眼形变点数有误");
        // 只在独立头模的眼周 UV 岛上取样。每个原始点仅移动一次，避免拆分的 UV 缝重复形变。
        struct Sample
        {
            unsigned Index;
            float Along;
            float Across;
        };
        std::array<std::vector<Sample>, 2> eyes;
        std::vector<bool> seen(points.size());
        for (const auto &corner : corners)
        {
            if (corner.Index >= points.size())
                throw std::runtime_error("内置眼睑拓扑无效");
            float u = 1024.f * corner.UV.y - 529.24f;
            float x = std::abs(u), y = 1024.f * corner.UV.x;
            if (!(x > 13 && x < 55 && y > 848 && y < 875) || seen[corner.Index])
                continue;
            seen[corner.Index] = true;
            auto &p = points[corner.Index];
            float lower = Smooth((y - 857.6f) / 3.9f);
            float inner = Smooth((x - 13) / 8) * Smooth((33.3f - x) / 10.1f);
            float outer = Smooth((x - 35) / 9) * Smooth((55 - x) / 10);
            float arch = Smooth((x - 24) / 9) * Smooth((44.f - x) / 9);
            float lid = Smooth((y - 848) / 8) * Smooth((875 - y) / 11);
            // 内眦沿鼻侧上扬。下睑中央弯曲，外眦与上睑、睫毛的根部一起抬高。
            float offset = (.006f + .013f * lower) * inner + (.001f + .010f * lower) * outer -
                           .004f * lower * arch;
            p.y += offset * lid * (female ? 1.f : .54f);
            eyes[u > 0].push_back({corner.Index, x, y});
        }
        // 男女中性眼裂、头部缩放和上下睑滑杆会改变实际闭合距离。分别测量两眼，
        // 在眼裂中部对置的上下睑间取样，不能直接沿用基础头模的固定眨眼幅度。
        for (const auto &eye : eyes)
        {
            float observed = 0, rest = 0;
            for (auto upper : eye)
            {
                float travel = -blink[upper.Index].y;
                if (travel < .068f || upper.Across < 854 || upper.Across > 855.65f)
                    continue;
                auto &p = points[upper.Index];
                float error = 1.f, gap = 0;
                for (auto lower : eye)
                {
                    if (lower.Across < 862.1f || lower.Across > 864.2f ||
                        std::abs(upper.Along - lower.Along) > 4)
                        continue;
                    auto &q = points[lower.Index];
                    float d = std::abs(q.x - p.x) + .005f * std::abs(lower.Across - 863.f);
                    if (d < error)
                    {
                        gap = p.y - q.y;
                        error = d;
                    }
                }
                if (error < .045f && gap > .003f)
                {
                    observed += gap + .008f;
                    rest += travel;
                }
            }
            if (rest == 0)
                continue;
            float scale = std::clamp(observed / rest, .62f, 1.72f);
            for (auto sample : eye)
            {
                auto &v = blink[sample.Index];
                v.y *= std::lerp(1.f, scale, Smooth((sample.Along - 21.f) / 8.f) *
                                               Smooth((46.f - sample.Along) / 6.f));
            }
        }
    }

    bool FitLashStrips(std::span<Corner> corners, std::span<const unsigned> indices, std::span<Vector3> points,
                       std::span<Vector3> blink)
    {
        if (!blink.empty() && blink.size() != points.size())
            return false;
        // 独立睫毛由四片规则网格组成。每两个三角形是一格，只沿四边找邻居，排除对角线。
        // 以整片的内眼角为起点，把原来四块弧形 UV 展成随卡睫毛图的上下两行。
        if (corners.size() != 250 || indices.size() != 368 * 3 || points.size() != corners.size())
            return false;
        std::vector<std::vector<unsigned>> edges(corners.size());
        for (size_t k = 0; k < indices.size(); k += 6)
        {
            auto quad = indices.subspan(k, 6);
            if (quad[0] != quad[3] || quad[2] != quad[4])
                return false;
            unsigned prev = quad[5];
            for (unsigned next : {quad[0], quad[1], quad[2], quad[5]})
            {
                if (prev >= corners.size() || next >= corners.size())
                    return false;
                for (auto [a, b] : {std::pair{prev, next}, std::pair{next, prev}})
                    if (std::find(edges[a].begin(), edges[a].end(), b) == edges[a].end())
                        edges[a].push_back(b);
                prev = next;
            }
        }
        auto distances = [&](unsigned start)
        {
            std::vector<int> steps(corners.size(), -1);
            std::vector<unsigned> order{start};
            steps[start] = 0;
            for (size_t i = 0; i < order.size(); ++i)
                for (auto next : edges[order[i]])
                    if (steps[next] < 0)
                    {
                        steps[next] = steps[order[i]] + 1;
                        order.push_back(next);
                    }
            return steps;
        };
        std::vector<unsigned> roots(corners.size(), unsigned(corners.size()));
        std::vector<Vector2> layout(corners.size());
        std::vector<bool> unique(points.size());
        int uppers = 0, lowers = 0;
        for (unsigned i = 0; i < corners.size(); ++i)
        {
            auto index = corners[i].Index;
            if (index >= points.size() || unique[index] || !std::isfinite(corners[i].UV.x) ||
                !std::isfinite(corners[i].UV.y))
                return false;
            unique[index] = true;
        }
        for (unsigned i = 0; i < corners.size(); ++i)
        {
            if (roots[i] < corners.size())
                continue;
            auto group = distances(i);
            std::vector<unsigned> ends;
            int count = 0;
            for (unsigned j = 0; j < corners.size(); ++j)
                if (group[j] >= 0)
                {
                    ++count;
                    if (edges[j].size() == 2)
                        ends.push_back(j);
                }
            if (ends.size() != 4 || (count != 65 && count != 60))
                return false;
            const bool upper = count == 65;
            upper ? ++uppers : ++lowers;
            std::sort(ends.begin(), ends.end(),
                      [&](unsigned a, unsigned b)
                      {
                          return corners[a].UV.x < corners[b].UV.x;
                      });
            if ((corners[ends[0]].UV.y < corners[ends[1]].UV.y) == upper)
                std::swap(ends[0], ends[1]);
            auto base = distances(ends[0]), tip = distances(ends[1]);
            if (base[ends[1]] != 4)
                return false;
            std::vector<unsigned> grid(count, unsigned(corners.size()));
            int width = count / 5;
            for (unsigned j = 0; j < corners.size(); ++j)
                if (base[j] >= 0)
                {
                    int row = (base[j] - tip[j] + 4) / 2;
                    int col = base[j] - row;
                    if (row < 0 || row > 4 || col < 0 || col >= width || grid[row * width + col] < corners.size())
                        return false;
                    grid[row * width + col] = j;
                }
            for (int j = 0; j < count; ++j)
            {
                auto k = grid[j];
                if (k >= corners.size())
                    return false;
                float t = float(j % width) / (width - 1), s = .25f * (j / width);
                roots[k] = grid[j % width];
                layout[k] = {.004f + .992f * t, upper ? .335f + .66f * s : .261f - .257f * s};
            }
        }
        if (uppers != 2 || lowers != 2)
            return false;
        // 毛尖与根部可能以任意次序保存，始终从同一份变形前的眼周坐标取值。
        const std::vector<Vector3> original(points.begin(), points.end());
        std::vector<Vector3> closure(blink.begin(), blink.end());
        if (!closure.empty())
        {
            // 代理上睑的外侧点在眨眼时会绕到眼眶后面。取同侧下睑毛根折线上的对应点作为终点。
            // 按实际横坐标插值，两行网格列数不同，不能直接用列号配对。
            using Rim = std::vector<Vector3>;
            std::array<Rim, 2> rims;
            for (size_t i = 0; i < corners.size(); ++i)
                if (roots[i] == i && layout[i].y < .3f)
                {
                    auto index = corners[i].Index;
                    auto p = original[index] + closure[index];
                    rims[p.x > 0].push_back(p);
                }
            auto less = [](Vector3 a, Vector3 b) { return a.x < b.x; };
            for (auto &rim : rims)
                std::sort(rim.begin(), rim.end(), less);
            for (size_t i = 0; i < corners.size(); ++i)
            {
                if (roots[i] != i || layout[i].y < .3f)
                    continue;
                auto index = corners[i].Index;
                auto root = original[index];
                const auto &rim = rims[root.x > 0];
                if (rim.size() < 2)
                    continue;
                auto right = std::lower_bound(rim.begin(), rim.end(), root, less);
                if (right == rim.begin())
                    ++right;
                if (right == rim.end())
                    --right;
                auto a = *(right - 1), b = *right;
                float t = std::clamp((root.x - a.x) / std::max(.0001f, b.x - a.x), 0.f, 1.f);
                float gap = root.y - std::lerp(a.y, b.y, t);
                if (gap > .003f && gap < .23f)
                {
                    closure[index].y = -gap - .003f;
                    closure[index].z = std::clamp(std::lerp(a.z, b.z, t) - root.z + .005f, -.009f, .035f);
                }
            }
        }
        for (unsigned i = 0; i < corners.size(); ++i)
        {
            auto uv = corners[i].UV = layout[i];
            auto root = original[corners[roots[i]].Index];
            auto &p = points[corners[i].Index];
            bool upper = uv.y > .3f;
            float length = upper ? (uv.y - .335f) / .66f : (.261f - uv.y) / .257f;
            float ramp = Smooth(uv.x * 3.62f);
            float wing = Smooth((uv.x - .45f) / .54f);
            float spread = ((upper ? .006f : -.006f) + .058f * uv.x * uv.x) * length * ramp - .006f * wing +
                           .006f * ramp;
            // 在外眼角，毛束沿眼睑继续向外延伸，尖端逐渐转平。
            float lift = (.021f + .038f * uv.x) * (upper ? .93f : -.48f);
            lift += upper ? -.012f - .035f * wing : .004f + .021f * wing;
            p.x = root.x + (p.x - root.x) * .48f + std::copysign(1.f, p.x) * spread;
            float arch = Smooth(uv.x * 3) * Smooth((1 - uv.x) * 2);
            p.y = root.y + (p.y - root.y) * .388f - .008f * wing + (upper ? .002f : -.0055f) +
                  (lift * length + (upper ? .005f : -.008f) * arch) * ramp;
            p.z += ramp * (.025f + length * .004f);
            if (!closure.empty())
            {
                // 一束睫毛共用根部的闭合行程。上睑转下时毛尖随之翻转，禁止各排独立下坠并互相折叠。
                auto shift = closure[corners[roots[i]].Index];
                if (upper)
                {
                    float tilt = Smooth(-shift.y * 64.f) * ramp;
                    shift.y -= ((p.y - root.y) * 1.14f + .025f * length) * tilt;
                    shift.z += .018f * length * tilt;
                }
                blink[corners[i].Index] = shift;
            }
        }
        return true;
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
                if (shape.Name == "Blink")
                {
                    // 眼睑闭合时，原先朝向眼窝的皮肤展开到眼球前方。按闭合后的拓扑更新
                    // 稀疏法线，保持原始开眼帧不变，导出时也能使用同一套形变。
                    std::vector<Vector3> shut, normals(vertices.size());
                    shut.reserve(vertices.size());
                    for (const auto &v : vertices)
                        shut.push_back(v.Position);
                    for (size_t i = 0; i < frame.Indices.size(); ++i)
                        shut[frame.Indices[i]] += frame.Positions[i];
                    for (size_t i = 0; i < triangles.size(); i += 3)
                    {
                        auto a = triangles[i], b = triangles[i + 1], c = triangles[i + 2];
                        auto n = Cross(shut[b] - shut[a], shut[c] - shut[a]);
                        normals[a] += n;
                        normals[b] += n;
                        normals[c] += n;
                    }
                    for (size_t i = 0; i < frame.Indices.size(); ++i)
                    {
                        auto vi = frame.Indices[i];
                        auto old = vertices[vi].Normal;
                        auto normal = Unit(normals[vi], old);
                        if (Dot(normal, old) < -.4f)
                            normal = normal * -1.f;
                        float weight = std::clamp(Length(frame.Positions[i]) * 38.f, 0.f, 1.f);
                        frame.Normals[i] = (normal - old) * weight;
                    }
                }
            }
        mesh.VertexCount = int(vertices.size());
        mesh.VertexBytes.resize(vertices.size() * sizeof(Vertex));
        std::memcpy(mesh.VertexBytes.data(), vertices.data(), mesh.VertexBytes.size());
        mesh.IndexBytes.resize(triangles.size() * sizeof(unsigned));
        std::memcpy(mesh.IndexBytes.data(), triangles.data(), mesh.IndexBytes.size());
        mesh.Submeshes = {{0, int(triangles.size())}};
        mesh.Validate();
    }

    namespace
    {
        // 立领内搭沿独立颈骨围合，前襟向下接到胸前裁片。两者同属原卡的内搭槽。
        void AddStandCollar(const Rig &rig, std::vector<Vertex> &vertices, std::vector<unsigned> &indices)
        {
            const auto neck = rig.Rest.at(3);
            const float scale = std::clamp((rig.Rest.at(Rig::Head).y - neck.y) / .97f, .85f, 1.15f);
            auto panel = [&](int rows, int cols, auto place)
            {
                for (int i = 0; i <= rows; ++i)
                    for (int j = 0; j <= cols; ++j)
                    {
                        Vertex v{};
                        float u = float(j) / cols, t = float(i) / rows;
                        place(v, u, t);
                        v.Position = neck + v.Position * scale;
                        auto tangent = Unit(Cross({0, 1, 0}, v.Normal), {1, 0, 0});
                        v.Tangent = {tangent.x, tangent.y, tangent.z, 1};
                        v.Attach(3);
                        float neckWeight = Smooth((v.Position.y - neck.y + .62f) * 1.94f);
                        v.Weights[0] = neckWeight;
                        v.Weights[1] = 1 - neckWeight;
                        v.Indices[1] = 2;
                        auto d = unsigned(vertices.size());
                        vertices.push_back(v);
                        if (i && j)
                        {
                            unsigned a = d - cols - 2;
                            indices.insert(indices.end(), {a, d - 1, d, a, d, a + 1});
                        }
                    }
            };
            panel(12, 96, [](Vertex &v, float u, float t)
            {
                float angle = (2*u-1)*std::numbers::pi_v<float>;
                float x = std::sin(angle), z = std::cos(angle);
                float notch = Smooth((.019f - std::abs(u - .5f)) * 56.f);
                float height = .078f + .224f*t - .175f*z - .161f*notch*t - .117f*Smooth(-z*2);
                v.Position = {(.355f + .054f*(1-t))*x, height, .125f + (.57f + .028f*(1-t))*z};
                v.Normal = Unit({x, .25f + .17f*z, z});
                v.UV = {u, .78f + .074f*t};
            });
            panel(22, 32, [](Vertex &v, float u, float t)
            {
                float x = 2*u-1;
                float width = .212f + .62f*t;
                float height = -.028f - .875f*t;
                float depth = .614f + .77f*t - (.071f+.104f*t*(1-t))*x*x;
                v.Position = {width*x, height, depth};
                v.Normal = Unit({.28f*x,.86f,1.f});
                v.UV = {u, .872f+.12f*t};
            });
        }

        // 两侧共用半幅裁片。横向坐标是绕躯干的角度，前、后片在侧缝处连续，转身时不会拉长图案。
        void KnitPanel(GpuTextureData &texture, bool upper, int64_t id, const Parameter &info)
        {
            auto &colors = info.Get("colorInfo");
            auto dye = Color(ItemAt(colors, 0).Get("baseColor"));
            auto trim = Color(ItemAt(colors, 1).Get("baseColor"), dye);
            auto thread = Color(ItemAt(colors, 2).Get("baseColor"), trim);
            texture.Width = texture.Height = 512;
            texture.Format = 4;
            texture.WrapU = texture.WrapV = 1;
            texture.Bytes.resize(512 * 512 * 4);
            const bool scallops = upper ? id == 4 || id == 19 : id == 5 || id == 8;
            for (int y = 0; y < 512; ++y)
                for (int x = 0; x < 512; ++x)
                {
                    float u = (x + .5f) / 512.f;
                    float h = (y + .5f) * (4.f / 512) + (upper ? 2.f : -2.f);
                    if (upper && id == 211 && y >= 395)
                    {
                        // 在内搭图集的上边缘预留一条连续绣边，领口包边与前襟使用同一配色。
                        bool collar = y < 442;
                        float t = collar ? (y - 399.f) / 38.f : (y - 446.f) / 61.f;
                        float edge = std::min(std::abs(t), std::abs(1-t));
                        float x0 = std::abs(u - .5f);
                        float stitch = 0;
                        if (collar)
                        {
                            float hem = std::min(.209f * edge, 2.58f * x0);
                            stitch = .64f * Smooth((.007f - hem) * 177) +
                                     .39f * Smooth((.004f - std::abs(hem-.013f))*290);
                        }
                        else
                        {
                            float horizontal = x0*(.424f+1.24f*t), vertical = t*.875f+.077f;
                            float bud = std::abs(std::hypot(horizontal-.058f, .83f*(vertical-.215f)) - .041f);
                            float leaf = std::abs(std::hypot(horizontal-.131f, .78f*(vertical-.179f)) - .043f);
                            float vine = std::abs(horizontal-.177f-.039f*std::sin(27*(vertical-.107f)));
                            float stem = std::abs(horizontal-.069f*std::sin(14*(vertical-.112f)));
                            float curve = std::min({bud, leaf, vertical > .117f && vertical < .205f ? vine : 1.f,
                                                    vertical > .112f && vertical < .336f ? stem : 1.f});
                            stitch = Smooth((.012f-curve)*146) + .52f*Smooth((.018f-u)*93) +
                                     .52f*Smooth((u-.982f)*93);
                        }
                        auto pixel = texture.Bytes.data() + 4 * (512 * y + x);
                        auto yarn = [&](float c, float value)
                        {
                            return uint8_t(std::clamp(12 + c * (value - 109*stitch), 0.f, 255.f));
                        };
                        pixel[0] = yarn(dye.x, 186);
                        pixel[1] = yarn(dye.y, 200);
                        pixel[2] = yarn(dye.z, 209);
                        pixel[3] = 255;
                        continue;
                    }
                    float top, bottom, seam;
                    if (upper)
                    {
                        float peak = id == 10 ? .27f : id == 211 ? .24f : .215f;
                        float arc = std::abs(u - peak);
                        float edge = 4.64f - 4.94f * arc;
                        top = std::max(edge, 3.62f + .26f * Smooth((u - .42f) * 4));
                        if (id == 1 || id == 211)
                            top = std::max(top, 4.19f - .61f * Smooth((u - .21f) * 5));
                        if (id == 19 || id == 211)
                            top += .30f * Smooth((.084f - arc) * 15);
                        bottom = (id == 10 ? 2.35f : id == 4 ? 2.97f : 2.54f) + .13f * Smooth((u - .32f) * 4);
                        float panel = 3.1f + std::min(.61f, arc * arc * 9);
                        seam = std::abs(h - panel);
                    }
                    else
                    {
                        float side = std::sin(std::numbers::pi_v<float> * u);
                        top = (id == 2 ? 1.04f : .86f) + .18f * side;
                        bottom = (id == 8 ? -.56f : -.76f) + (id == 5 ? .69f : id == 8 ? 1.08f : .83f) * side;
                        seam = std::abs(h - top + .135f);
                    }
                    float edge = std::min(top - h, h - bottom);
                    float wave = std::cos(u * 194.f);
                    float border = edge + (scallops ? .038f * wave : 0.f);
                    float trimWeight = std::max(Smooth((.112f - border) * 29), Smooth((.042f - seam) * 47));
                    float loop = std::cos(edge * 45.f + 1.22f * wave) * std::cos(u * 170.f + edge * 10);
                    float embroidery = scallops ? Smooth((loop - .22f) * 2.1f) * Smooth((.55f - edge) * 4) : 0.f;
                    float weave = .88f + .04f * std::cos(x * 2.1f - y * .71f) + .05f * wave;
                    auto channel = [&](float cloth, float band, float stitch)
                    {
                        float value = std::lerp(cloth, band, trimWeight) * weave;
                        value = std::lerp(value, stitch, embroidery * .49f);
                        return uint8_t(std::clamp(20.f + 214 * value + 14 * trimWeight + 29 * embroidery, 0.f, 255.f));
                    };
                    auto pixel = texture.Bytes.data() + 4 * (512 * y + x);
                    pixel[0] = channel(dye.x, trim.x, thread.x);
                    pixel[1] = channel(dye.y, trim.y, thread.y);
                    pixel[2] = channel(dye.z, trim.z, thread.z);
                    pixel[3] = uint8_t(255 * Smooth(.5f + border * 71));
                }
        }
    }

    void BuildBodyLayer(NativeSceneRenderer &renderer, const Rig &rig, const NativeSceneRenderer &model,
                        const Parameter &info, Vector4 skin, std::span<const unsigned> bodyIndices,
                        std::span<const Vector3> pattern)
    {
        // 沿用已完成手部与鞋跟调整的体表、蒙皮及完整索引，避免隐藏外装时贴身衣物破面。
        const auto &source = *model.Mesh;
        auto mesh = std::make_shared<GpuMeshData>();
        renderer.Mesh = mesh;
        const bool shorts = renderer.Slot == 3 && info.Int("id") == StrapShorts;
        const bool fitted = renderer.Slot == 2 || (renderer.Slot == 3 && !shorts);
        const bool upper = renderer.Slot == 2;
        const bool gloves = renderer.Slot == 4;
        const bool socks = renderer.Slot == 6;
        const bool stockings = socks && info.Int("id") == LongSocks;
        const bool patterned = renderer.Slot == 5 && info.Int("id") == MeshTights;
        mesh->Name = renderer.Part->Prefab.Asset;
        if (fitted && pattern.size() != source.VertexCount)
            throw std::runtime_error("独立内搭版型和体表顶点数量不一致");
        mesh->IndexSize = 4;
        std::vector<Vertex> vertices;
        std::vector<unsigned> indices;
        std::vector<int> remap(source.VertexCount, -1);
        for (int i = 0; i < source.VertexCount; ++i)
        {
            auto v = Read(source, i);
            float relative = v.Position.y - rig.Rest[0].y;
            if (fitted)
            {
                auto p = pattern[i];
                float x = std::abs(p.x);
                if (x > 2.37f || (upper ? p.y < 2.f || p.y > (info.Int("id") == 211 ? 5.04f : 5.58f)
                                         : std::abs(p.y) > 1.79f))
                    continue;
                float u = std::atan2(x, p.z - .16f) / std::numbers::pi_v<float>;
                v.UV = {u, .25f * (p.y + (upper ? -2.f : 2.f))};
                v.Position += v.Normal * (.021f + .014f * Smooth((.45f - u) * 4));
                remap[i] = int(vertices.size());
                vertices.push_back(v);
                continue;
            }
            if (socks)
            {
                int foot = v.Position.x > 0 ? 10 : 16;
                float top = std::lerp(rig.Rest[foot].y, rig.Rest[foot - 1].y, .494f);
                if (stockings)
                    top = std::lerp(rig.Rest[foot - 1].y, rig.Rest[foot - 2].y, .81f);
                if (v.Position.y > top + .71f)
                    continue;
                float t = (top - v.Position.y) / std::max(1.f, top);
                if (stockings)
                {
                    v.Position += v.Normal * (.014f + .008f * Smooth((.038f - t) * 31));
                    v.UV = {.5f + .44f * v.Normal.z, .09375f + .88f * t};
                    remap[i] = int(vertices.size());
                    vertices.push_back(v);
                    continue;
                }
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
        if (upper && info.Int("id") == 211)
            AddStandCollar(rig, vertices, indices);
        mesh->IndexBytes.resize(indices.size() * 4);
        std::memcpy(mesh->IndexBytes.data(), indices.data(), mesh->IndexBytes.size());
        mesh->Submeshes = {{0, int(indices.size())}};
        rig.SetMesh(renderer, vertices);
        if (socks || renderer.Slot == 5)
        {
            // 贴体袜和脚面采用同一组点。将脱鞋形态一同传给袜子，防止脚趾从袜尖穿出。
            for (const auto &shape : source.BlendShapes)
                if (shape.Name == "Barefoot")
                {
                    auto &copy = mesh->BlendShapes.emplace_back();
                    copy.Name = shape.Name;
                    for (const auto &frame : shape.Frames)
                    {
                        auto &target = copy.Frames.emplace_back();
                        target.Weight = frame.Weight;
                        for (size_t i = 0; i < frame.Indices.size(); ++i)
                        {
                            int index = remap.at(frame.Indices[i]);
                            if (index < 0)
                                continue;
                            target.Indices.push_back(unsigned(index));
                            target.Positions.push_back(frame.Positions.at(i));
                        }
                        target.Normals.resize(target.Indices.size());
                        target.Tangents.resize(target.Indices.size());
                    }
                    renderer.BlendWeights.push_back(0);
                }
        }
        mesh->Validate();
        auto texture = std::make_shared<GpuTextureData>();
        auto color = Color(ItemAt(info.Get("colorInfo"), 0).Get("baseColor"));
        if (fitted)
            KnitPanel(*texture, upper, info.Int("id"), info);
        else if (stockings)
        {
            auto &dye = ItemAt(info.Get("colorInfo"), 0).Get("baseColor");
            float density = dye.Children.size() < 4 ? 1.f : float(dye.Children[3].Number);
            density = std::isfinite(density) ? std::clamp(density, 0.f, 1.f) : 1.f;
            auto rim = Color(ItemAt(info.Get("colorInfo"), 1).Get("baseColor"), color);
            texture->Width = 64;
            texture->Height = 512;
            texture->WrapU = texture->WrapV = 1;
            texture->Format = 4;
            texture->Bytes.resize(64 * 512 * 4);
            for (int y = 0; y < 512; ++y)
                for (int x = 0; x < 64; ++x)
                {
                    float band = Smooth((68.f - y) * .5f);
                    float weave = .94f + .011f * std::cos(2.3f * y + .74f * x);
                    float coverage = std::lerp(.69f, 1.f, band) * density;
                    auto pixel = texture->Bytes.data() + 4 * (64 * y + x);
                    auto channel = [&](float base, float yarn, float trim)
                    {
                        float fabric = weave * std::lerp(yarn, trim, band);
                        return uint8_t(std::clamp(std::lerp(base, 20.f + 208 * fabric, coverage), 0.f, 255.f));
                    };
                    pixel[0] = channel(208 * skin.x, color.x, rim.x);
                    pixel[1] = channel(187 * skin.y, color.y, rim.y);
                    pixel[2] = channel(179 * skin.z, color.z, rim.z);
                    pixel[3] = y >= 48 ? 255 : 0;
                }
        }
        else if (socks)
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
        if (stockings)
            material->Floats["IndependentHosiery"] = 1;
        if (renderer.Slot == 5 && info.Int("id") == Tights)
            material->Floats["IndependentTights"] = 1;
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

    std::array<float, 2> BootCuffs(const NativeCharacterScene &scene, const Rig &rig, std::stop_token token)
    {
        // 鞋底、靴筒和绑带可能分属不同材质。逐侧检查真实的射线交点和纹理透明度，
        // 不能把左右脚的细带合并成一个没有缝隙的圆筒。
        LegLayers layers(rig);
        for (auto &r : scene.Renderers)
            if (r->Role == "clothes" && r->Slot == 7 && r->Part && r->Mesh &&
                (r->Part->Prefab.Bundle != "builtin" || r->Part->Prefab.Asset == "heeled_boots") &&
                r->Mesh->VertexBytes.size() == sizeof(Vertex) * r->Mesh->VertexCount)
                layers.Include(*r, token);
        std::array<float, 2> cuff{};
        for (int side = 0; side < 2; ++side)
        {
            int run = 0;
            for (auto &slice : layers.Legs[side])
            {
                if (slice.Center.y >= layers.Hip)
                    break;
                if (slice.Mask.count() < 13)
                {
                    // 踝关节处的缺口可能只是鞋口。不能把高处独立的腿饰算成靴筒的一部分。
                    if (slice.Center.y >= 1.25f || cuff[side] != 0)
                        break;
                    run = 0;
                }
                else if (++run >= 4)
                    cuff[side] = slice.Center.y + LegLayers::Step * .5f;
                else if (run >= 2 && slice.Center.y < 1.15f && layers.Legs[side][0].Mask.count() >= 15)
                    cuff[side] = slice.Center.y + LegLayers::Step * .5f;
            }
        }
        return cuff;
    }

    std::shared_ptr<GpuMeshData> SeparateBootLining(GpuMeshData &mesh, float cuff, bool &fullyCovered)
    {
        fullyCovered = false;
        if (mesh.VertexBytes.size() != sizeof(Vertex) * mesh.VertexCount || cuff < .99f)
            return {};
        // 直接按三角形中心取舍会在靴口留下尖角。按水平面裁分，左右网格使用同一组交点，
        // 因此脱鞋后重新显示的内层仍能无缝拼回去。
        const float plane = cuff - .055f;
        std::vector<unsigned> inside, outside;
        std::vector<Vertex> added;
        struct Cut
        {
            unsigned A, B;
            float T;
        };
        std::vector<Cut> splits;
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
            splits.push_back({a, b, t});
            return it->second;
        };
        auto append = [](std::vector<unsigned> &indices, unsigned a, unsigned b, unsigned c)
        {
            if (a != b && b != c && a != c)
                indices.insert(indices.end(), {a, b, c});
        };
        for (const auto &sub : mesh.Submeshes)
        {
            if (sub.Topology || sub.IndexCount % 3)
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
            // 裁开的两侧都保留交点，连同原边上两个端点的稀疏形变一起插值。
            for (auto &shape : mesh.BlendShapes)
                for (auto &frame : shape.Frames)
                {
                    std::vector<int> index(mesh.VertexCount, -1);
                    for (size_t i = 0; i < frame.Indices.size(); ++i)
                        index.at(frame.Indices[i]) = int(i);
                    for (size_t i = 0; i < splits.size(); ++i)
                    {
                        auto [a, b, t] = splits[i];
                        if (index[a] < 0 && index[b] < 0)
                            continue;
                        auto add = [&](auto &values)
                        {
                            auto start = index[a] < 0 ? Vector3{} : values.at(index[a]);
                            auto end = index[b] < 0 ? Vector3{} : values.at(index[b]);
                            values.push_back(start + (end - start) * t);
                        };
                        frame.Indices.push_back(unsigned(mesh.VertexCount + i));
                        add(frame.Positions);
                        add(frame.Normals);
                        add(frame.Tangents);
                    }
                }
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

    // 独立模型用肢段的绑定中心作为缩放原点。将校正合并进顶点，避免非均匀缩放沿
    // 关节链传播到头、手和鞋。布料、身体与紧贴身体的配饰沿用相同的蒙皮权重。
    void FitBodyProportions(const Rig &rig, const NativeCharacterScene &scene, std::stop_token token, HandJoints *hands)
    {
        const Vector3 change[Rig::Joints]{
            {-.009f, .004f, -.021f}, {-.018f, -.14f, .017f}, {-.03f, .005f, .018f}, {.019f, -.009f, -.179f}, {},
            // 左上臂、前臂和手，左大腿、小腿和脚
            {.02f, .015f, -.13f}, {-.081f, -.079f, .014f}, {.008f, -.018f, -.012f},
            {.018f, -.027f, .03f}, {-.019f, -.019f, -.001f}, {-.018f, .01f, .007f},
            // 右臂与支撑腿
            {.027f, -.04f, -.038f}, {-.053f, -.078f, -.007f}, {.008f, -.018f, -.012f},
            {-.014f, -.022f, .004f}, {.023f, -.044f, .068f}, {-.013f, -.018f, .003f},
        };
        // 头部挂点和脸部共用转轴，饰品占据的空间则以颅心为中心。头围增大与
        // 身高变化独立处理，避免把发带、耳机等刚性部件沿头发的发根曲线拉伸。
        BindAdjustment mount;
        std::array<BindAdjustment, Rig::Joints> adjust{};
        IndependentContours contours;
        JointCorrections joints;
        AttachmentFit attachments;
        StrandFit fineHair, hairPieces;
        bool hasMount = false;
        if (scene.Definition)
        {
            const auto &body = scene.Definition->Body.Get("shapeValueBody");
            adjust = ProportionAdjustments(rig, body);
            contours.Configure(rig, body, &scene.Definition->Face.Get("shapeValueFace"));
            if (scene.Definition->Sex)
            {
                joints.Configure(body);
                attachments.Configure(body);
                fineHair.Configure(body, scene.Definition->Face.Get("shapeValueFace"));
                hairPieces.Configure(body, scene.Definition->Face.Get("shapeValueFace"), true);
            }
            if (body.Children.size() > 9)
            {
                float size = std::clamp((Slider(body, 9) + .34f) * 6, 0.f, 1.5f);
                float height = std::clamp((Slider(body, 0) - .14f) * 2, -1.5f, 1.5f);
                if (height < 0)
                    height *= .67f;
                hasMount = true;
                auto center = rig.Rest.at(Rig::Head) + Vector3{0, .49f, 0};
                mount.Offset = Vector3{-.0013f, -.0025f, -.0029f} +
                               Vector3{.0062f, .0193f, -.002f} * size + Vector3{.0023f, -.0168f, -.0038f} * height;
                mount.Stretch = Vector3{-.0153f, .0008f, -.0136f} +
                                Vector3{.0375f, .0142f, .0452f} * size + Vector3{-.0289f, -.0051f, -.0334f} * height;
                mount.Tilt = Vector3{.0012f, .0066f, .001f} +
                             Vector3{-.0058f, -.0038f, -.0005f} * size + Vector3{.0044f, .0036f, .0002f} * height;
                mount.Offset = mount.Offset - mount.Delta(center);
            }
        }
        struct Mapping
        {
            Vector3 Scale{1, 1, 1}, Offset{};
            BindAdjustment Fit;
            bool Adjusted = false;
            LocalDeformation Shape;

            Vector3 Point(Vector3 p) const
            {
                auto base = Product(p, Scale) + Offset;
                return (Adjusted ? Fit.Point(base) : base) + Shape.Move;
            }
            Vector3 Normal(Vector3 n) const
            {
                Vector3 scaled{n.x / Scale.x, n.y / Scale.y, n.z / Scale.z};
                return Shape.Normal(Adjusted ? Fit.Normal(scaled) : scaled);
            }
            Vector3 Direction(Vector3 t) const
            {
                auto s = Product(t, Scale);
                return Shape.Direction(Adjusted ? Fit.Direction(s) : s);
            }
        };
        auto mapAt = [&](const Vertex &v, int anchor, bool torso, bool face)
        {
            Mapping map;
            if (anchor >= 0 && v.Indices[0] == anchor && v.Weights[0] == 1)
            {
                map.Fit = mount;
                map.Adjusted = true;
                return map;
            }
            for (int j = 0; j < 4; ++j)
            {
                if (!(v.Weights[j] > 0 && v.Indices[j] >= 0 && v.Indices[j] < Rig::Joints))
                    continue;
                auto bone = size_t(v.Indices[j]);
                auto delta = change[bone] * v.Weights[j];
                map.Scale += delta;
                map.Offset = map.Offset - Product(rig.Rest[bone], delta);
            }
            // 一个关节也可能挂载整件长外套、缎带或下垂的袖子。让额外的局部形变
            // 在远端逐渐消失，避免关节附近很小的转角在另一端产生大幅偏移。
            auto point = map.Point(v.Position);
            float support = 0;
            for (int j = 0; j < 4; ++j)
            {
                if (!(v.Weights[j] > 0 && v.Indices[j] >= 0 && v.Indices[j] < Rig::Joints))
                    continue;
                auto bone = size_t(v.Indices[j]);
                if (bone == Rig::Head)
                    continue;
                auto d2 = LengthSquared(point - rig.Rest[bone]);
                if (d2 >= 5.5f * 5.5f)
                    continue;
                float falloff = d2 <= 3.4f * 3.4f ? 1.f : Smooth((5.5f - std::sqrt(d2)) / 2.1f);
                support += v.Weights[j] * falloff;
                map.Fit.Add(adjust[bone], v.Weights[j] * falloff);
                map.Adjusted = true;
            }
            if (contours.Active)
            {
                auto position = map.Adjusted ? map.Fit.Point(point) : point;
                if (torso)
                    contours.Body(position, map.Shape, std::min(1.f, support));
                if (face)
                {
                    float weight = 0;
                    for (int j = 0; j < 4; ++j)
                        if (v.Indices[j] == Rig::Head)
                            weight += v.Weights[j];
                    contours.Face(position, weight, map.Shape);
                }
            }
            return map;
        };
        // 辅助点不在表面三角形内。按掌骨的同一变换调整关节，随后才把手腕权重分给各指节。
        if (hands)
            for (int side : {0, 1})
            {
                Vertex v;
                v.Attach((side ? Rig::RightArm : Rig::LeftArm) + 2);
                for (auto &finger : hands->Points[side])
                    for (auto &point : finger)
                    {
                        v.Position = point;
                        auto map = mapAt(v, -1, true, true);
                        if (joints.Active)
                            joints.Apply(rig, v, map.Point(point), map.Shape);
                        point = map.Point(point);
                    }
            }
        // 一套头发可能在同一配饰槽中用不同网格保存发片与金属框。
        // 二者共用头围校正，框架仍保留配饰的着色、遮挡和运动方式。
        std::unordered_set<int> fittedHairSlots;
        for (const auto &r : scene.Renderers)
            if (r->Role == "accessory" && !r->Materials.empty() && r->Materials.front() &&
                r->Materials.front()->Floats.contains("IndependentStrandIds"))
                fittedHairSlots.insert(r->Slot);
        std::unordered_set<GpuMeshData *> fitted;
        for (const auto &r : scene.Renderers)
        {
            // 细分后的头模和身体各保存一份颈部边界，必须共同变换位置和法线。
            const bool body = r->Role == "body" || r->Role == "head";
            const bool torso = body || r->Role == "clothes" || r->Role == "accessory";
            const bool face = body || r->Role == "face";
            const bool strands = contours.Active && !r->Materials.empty() && r->Materials.front() &&
                                 (r->Role == "hair" || r->Materials.front()->Floats.contains("IndependentHair") ||
                                  (r->Role == "accessory" && fittedHairSlots.contains(r->Slot) &&
                                   r->Materials.front()->Floats.contains("IndependentOpenwork"))) &&
                                 !r->Materials.front()->Floats.contains("IndependentOrnament");
            if ((!torso && !face && !strands) || !r->Mesh || !fitted.insert(r->Mesh.get()).second)
                continue;
            auto &m = *r->Mesh;
            if (m.VertexBytes.size() != sizeof(Vertex) * size_t(m.VertexCount))
                continue;
            int anchor = -1;
            if (r->Role == "accessory" && hasMount && !r->Materials.empty())
            {
                const auto &values = r->Materials.front()->Floats;
                if (!strands && (!values.contains("IndependentHair") || values.contains("IndependentOrnament")))
                    for (size_t i = 0; i < r->Bones.size(); ++i)
                        if (r->Bones[i] && r->Bones[i]->Name == "N_Head")
                        {
                            anchor = int(i);
                            break;
                        }
            }
            const bool fine = strands && r->Role == "hair" && fineHair.Active && StrandFit::Applies(*r->Materials.front());
            auto mapping = [&](const Vertex &v)
            {
                auto map = torso || face ? mapAt(v, anchor, torso, face) : Mapping{};
                float mounted = 0;
                if (strands)
                {
                    float main = 0;
                    for (int j = 0; j < 4; ++j)
                    {
                        auto index = v.Indices[j];
                        if (!(v.Weights[j] > 0 && index >= 0 && index < float(r->Bones.size())))
                            continue;
                        auto *bone = r->Bones[size_t(index)];
                        if (!bone)
                            continue;
                        auto &name = bone->Name;
                        if (name == "N_hair_Root")
                            main += v.Weights[j];
                        else if (name == "N_Head")
                            mounted += v.Weights[j];
                    }
                    auto p = map.Point(v.Position);
                    contours.Strands(p, main, mounted, map.Shape);
                    if (fine && main > 0)
                        map.Shape.Then(fineHair.Evaluate(map.Point(v.Position) - contours.Head, main));
                }
                if (joints.Active)
                {
                    auto position = map.Point(v.Position);
                    joints.Apply(rig, v, position, map.Shape);
                }
                if (attachments.Active && r->Role == "accessory")
                    attachments.Apply(rig, v, map.Point(v.Position), strands, map.Shape);
                if (mounted > 0 && hairPieces.Active && r->Role == "accessory")
                    map.Shape.Then(hairPieces.Evaluate(map.Point(v.Position) - contours.Head, mounted));
                return map;
            };
            for (auto &shape : m.BlendShapes)
                for (auto &frame : shape.Frames)
                    for (size_t i = 0; i < frame.Indices.size(); ++i)
                    {
                        if (frame.Indices[i] >= unsigned(m.VertexCount))
                            throw std::runtime_error("独立肢段形变索引无效");
                        const auto v = Read(m, frame.Indices[i]);
                        const auto map = mapping(v);
                        // 形变两端可能位于不同的衰减区，分别映射后再计算增量。
                        auto end = v;
                        end.Position += frame.Positions.at(i);
                        const auto target = mapping(end);
                        frame.Positions[i] = target.Point(end.Position) - map.Point(v.Position);
                        if (i < frame.Normals.size())
                            frame.Normals[i] = target.Normal(v.Normal + frame.Normals[i]) - map.Normal(v.Normal);
                        if (i < frame.Tangents.size())
                        {
                            Vector3 t{v.Tangent.x, v.Tangent.y, v.Tangent.z};
                            frame.Tangents[i] = Unit(target.Direction(t + frame.Tangents[i]), t) - Unit(map.Direction(t), t);
                        }
                    }
            for (int i = 0; i < m.VertexCount; ++i)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                auto v = Read(m, i);
                auto map = mapping(v);
                if (!map.Adjusted && map.Scale.x == 1 && map.Scale.y == 1 && map.Scale.z == 1 &&
                    LengthSquared(map.Offset) == 0 && LengthSquared(map.Shape.Move) == 0 &&
                    LengthSquared(map.Shape.Dx) == 0 && LengthSquared(map.Shape.Dy) == 0 && LengthSquared(map.Shape.Dz) == 0)
                    continue;
                v.Position = map.Point(v.Position);
                v.Normal = map.Normal(v.Normal);
                Vector3 t{v.Tangent.x, v.Tangent.y, v.Tangent.z};
                t = Unit(map.Direction(t), t);
                v.Tangent = {t.x, t.y, t.z, v.Tangent.w};
                Write(m, i, v);
            }
        }
    }

    // 在肢段拟合之后按同槽的实际轮廓修正长裙。里衬、饰边和发光层共用同一个位移场。
    // 保留腰线与贴腿权重，只在悬挂区域分开前襟和侧后裙幅。
    namespace
    {
        // 布料、发光副本、形态键和切线共享一个连续变换。共用网格只移动一次。
        template<class Select, class Move>
        void DrapeSkirt(const NativeCharacterScene &scene, float top, Select layer, Move move, std::stop_token token)
        {
            std::unordered_set<GpuMeshData *> fitted;
            auto shape = [&](Vector3 p, float hip)
            {
                LocalDeformation field;
                if (hip <= 0 || p.y >= top)
                    return field;
                // 法线和切线与裙面同步转动，避免侧光在前襟折线处断开。
                constexpr float step = .002f;
                field.Move = move(p, hip);
                field.Dx = (move(p + Vector3{step, 0, 0}, hip) - field.Move) / step;
                field.Dy = (move(p + Vector3{0, step, 0}, hip) - field.Move) / step;
                field.Dz = (move(p + Vector3{0, 0, step}, hip) - field.Move) / step;
                return field;
            };
            for (auto &r : scene.Renderers)
            {
                if (!layer(r) || !fitted.insert(r->Mesh.get()).second)
                    continue;
                auto &m = *r->Mesh;
                auto mapping = [&](const Vertex &v)
                {
                    float hip = 0;
                    for (int j = 0; j < 4; ++j)
                        if (v.Indices[j] == 0)
                            hip += v.Weights[j];
                    return shape(v.Position, std::clamp(hip, 0.f, 1.f));
                };
                for (auto &blend : m.BlendShapes)
                    for (auto &frame : blend.Frames)
                        for (size_t j = 0; j < frame.Indices.size(); ++j)
                        {
                            if (frame.Indices[j] >= unsigned(m.VertexCount))
                                throw std::runtime_error("裙片形变索引无效");
                            auto v = Read(m, frame.Indices[j]);
                            auto start = mapping(v);
                            v.Position += frame.Positions.at(j);
                            auto end = mapping(v);
                            frame.Positions[j] += end.Move - start.Move;
                            if (j < frame.Normals.size())
                                frame.Normals[j] = end.Normal(v.Normal + frame.Normals[j]) - start.Normal(v.Normal);
                            if (j < frame.Tangents.size())
                            {
                                Vector3 t{v.Tangent.x, v.Tangent.y, v.Tangent.z};
                                frame.Tangents[j] = Unit(end.Direction(t + frame.Tangents[j]), t) - Unit(start.Direction(t), t);
                            }
                        }
                for (int i = 0; i < m.VertexCount; ++i)
                {
                    if ((i & 4095) == 0)
                        CheckCancelled(token);
                    auto v = Read(m, i);
                    auto map = mapping(v);
                    if (LengthSquared(map.Move) == 0)
                        continue;
                    v.Position += map.Move;
                    v.Normal = map.Normal(v.Normal);
                    Vector3 t{v.Tangent.x, v.Tangent.y, v.Tangent.z};
                    t = Unit(map.Direction(t), t);
                    v.Tangent = {t.x, t.y, t.z, v.Tangent.w};
                    Write(m, i, v);
                }
            }
        }
    }

    void FitShortDress(const Rig &rig, const NativeCharacterScene &scene, std::stop_token token)
    {
        // 上衣槽中的短连衣裙常把腰带与裙片拆开。只延展环绕腰部的裙幅，
        // 不能用整套衣物的最低点判断。袖口、腿饰、单侧长衫和透明片均不参与。
        const auto origin = rig.Rest.at(0);
        std::unordered_set<const GpuMeshData *> panels;
        for (const auto &r : scene.Renderers)
        {
            if (!r || r->Slot != 0 || !r->Source.Skinned || !r->Enabled || !r->Source.Enabled ||
                r->ShadowCasting == 3 || r->GlowLayer || !IsClothing(*r) ||
                r->Part->Prefab.Bundle == "builtin" || r->Mesh->IndexBytes.empty())
                continue;
            if (!r->Materials.empty() && r->Materials.front())
            {
                const auto &colors = r->Materials.front()->Colors;
                if (auto c = colors.find("_Color"); c != colors.end() && c->second.w < .90f)
                    continue;
            }
            BindEnvelope bounds;
            for (int i = 0; i < r->Mesh->VertexCount; ++i)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                auto p = Read(*r->Mesh, i).Position - origin;
                bounds.Include(p.y < .84f ? p : Vector3{0, .84f, 0});
            }
            if (!bounds.Valid || bounds.Low.y > -.31f || bounds.Low.y < -1.58f ||
                bounds.High.y < .41f || bounds.Low.x > -1.73f || bounds.High.x < 1.73f ||
                bounds.Low.z > -.97f || bounds.High.z < .98f)
                continue;
            LegLayers rings(rig);
            rings.Include(*r, token, true);
            int closed = 0, widest = 0;
            bool hip = false;
            for (auto &ring : rings.Waist)
            {
                closed = ring.Mask.all() ? closed + 1 : 0;
                if (closed >= 2 && ring.Center.y < origin.y + .07f)
                    hip = true;
                widest = std::max(widest, closed);
            }
            if (hip && widest >= 4)
                panels.insert(r->Mesh.get());
        }
        if (panels.empty())
            return;
        // 保留完整内搭和卡片引用。只让闭合外层遮挡独立替代版型，切换外层后自动恢复。
        for (auto &r : scene.Renderers)
            if (r && r->Role == "clothes" && r->Slot == 3 && r->Part && r->Part->CoveredBySlot < 0 &&
                r->Part->Prefab.Bundle == "builtin" && r->Part->Prefab.Asset == "under_shorts")
                r->Part->CoveredBySlot = 0;
        auto layer = [&](const auto &r) { return r && r->Slot == 0 && panels.contains(r->Mesh.get()); };
        DrapeSkirt(scene, origin.y + .87f, layer, [&](Vector3 p, float hip)
        {
            auto q = p - origin;
            float radial = std::hypot(q.x, q.z);
            float side = std::abs(q.x) / std::max(.1f, radial);
            float edge = Smooth((.87f - q.y) / 1.39f);
            float flare = Smooth((radial - 1.01f) / .37f);
            float support = Smooth(hip * 2.2f) * (1 - Smooth((-q.y - 1.01f) / .89f));
            float drop = .047f + .032f * side + .061f * Smooth(-q.z);
            return Vector3{-.009f * q.x * flare, -drop * (.65f + .35f * flare),
                           .046f * q.z * (.5f + .5f * flare)} * (edge * support);
        }, token);
    }

    void FitLongSkirt(const Rig &rig, const NativeCharacterScene &scene, std::stop_token token)
    {
        std::unordered_set<GpuMeshData *> fitted;
        auto layer = [](const auto &r)
        {
            return r && r->Role == "clothes" && r->Slot == 1 && r->Source.Skinned && r->Mesh &&
                   r->Mesh->VertexCount > 0 && !r->Mesh->IndexBytes.empty() &&
                   r->Mesh->VertexBytes.size() == sizeof(Vertex) * size_t(r->Mesh->VertexCount);
        };
        auto measure = [&]
        {
            BindEnvelope bounds;
            fitted.clear();
            for (auto &r : scene.Renderers)
                if (layer(r) && r->Enabled && !r->GlowLayer && r->ShadowCasting != 3 && fitted.insert(r->Mesh.get()).second)
                    for (int i = 0; i < r->Mesh->VertexCount; ++i)
                    {
                        if ((i & 4095) == 0)
                            CheckCancelled(token);
                        bounds.Include(Read(*r->Mesh, i).Position);
                    }
            return bounds;
        };
        auto bounds = measure();
        if (!bounds.Valid)
            return;
        const Vector3 origin = rig.Rest.at(0);
        auto deform = [&](auto move)
        {
            DrapeSkirt(scene, origin.y - .25f, layer, move, token);
        };
        float length = origin.y - bounds.Low.y, height = bounds.High.y - origin.y;
        float weight = Smooth((length - 3.2f) / 3.1f) * Smooth(((bounds.High.x - bounds.Low.x) * .5f - 1.7f) / .75f);
        if (weight == 0)
            return;
        float apron = Smooth((bounds.High.z - origin.z - 1.39f) / .63f);
        float flare = std::min(1.f, apron + Smooth((height - 2.3f) / 2.3f)) * Smooth((height - 1.f) / 1.8f);
        deform([&](Vector3 q, float hip)
        {
            q -= origin;
            float t = hip * weight * Smooth((-q.y - .25f) / 1.5f);
            float drop = std::clamp(-q.y / length, 0.f, 1.f);
            float rear = Smooth((-q.z - .25f) / 1.1f), front = Smooth((q.z - .25f) / .9f);
            float side = Smooth((std::abs(q.x) - .6f) / 2.f);
            return Vector3{q.x * flare * (.02f + .05f * rear) - .13f * apron * drop * front,
                           .125f * flare * drop,
                           .118f * apron * front * (1 - .36f * side) + .16f * drop * (1 - apron)} * t;
        });

        // 腰线偏低时，长裙会比普通的分段身高映射更窄、更长。围度大的裙片
        // 在后腰向外展开，同时略微提起下缘，保持到腰带的斜向距离。
        // 这里测量第一遍贴合之后的裙幅，避免内衬与外层分开判断。
        if (!scene.Definition)
            return;
        const auto &body = scene.Definition->Body.Get("shapeValueBody");
        if (body.Children.size() <= 23)
            return;
        auto value = [&](size_t i)
        {
            auto v = static_cast<float>(body.Children[i].Number);
            return std::isfinite(v) ? v : .5f;
        };
        // 扩展范围的卡片也只在有界区间内响应。两端留一小段过渡。
        float drop = std::clamp(value(18) - .14f, -1.1f, 0.f);
        float extra = std::clamp(value(23) - .747f, 0.f, .823f);
        drop *= Smooth(-drop / .058f);
        extra *= Smooth(extra / .051f);
        auto hem = measure();
        float depth = origin.y - hem.Low.y;
        float width = (hem.High.x - hem.Low.x) * .5f;
        float support = Smooth((width - 2.5f) / 1.22f) * Smooth((depth - 4.64f) / 1.57f);
        if (support == 0)
            return;
        float sweep = (1 - Smooth((hem.High.z - origin.z - 1.25f) / 1.24f)) *
                      Smooth((hem.High.y - origin.y - 1.2f) / 1.63f);
        if (drop == 0 && extra == 0 && sweep == 0)
            return;
        deform([&](Vector3 p, float hip)
        {
            auto q = p - origin;
            float t = std::clamp(-q.y / depth, 0.f, 1.f);
            float x = q.x * (.077f * drop + .207f * extra) * t;
            float z = .196f * extra * t;
            float lift = std::clamp((q.x * x + q.z * z) / std::max(.82f, -q.y), -.38f, .48f);
            float y = (.176f * drop + .094f * extra - .10f * sweep) * t + .57f * lift;
            return Vector3{x, y, z} * (support * hip * Smooth((-q.y - .46f) / 1.07f));
        });
    }

    void FitLowerLegs(const Rig &rig, const NativeCharacterScene &scene, float heelHeight, std::stop_token token)
    {
        // 在静止姿势中沿膝踝轴收拢小腿。帆布鞋与高跟鞋的踝围和脚尖落差不同。
        // 用同一个连续变换处理内衬、外靴及腿饰，保留独立悬挂的裙摆与披风。
        const float rise = Smooth((heelHeight - .32f) / .68f);
        const float narrow = Smooth((14.45f - rig.Rest.at(Rig::Head).y) / .49f);
        auto weight = [](const Vertex &v)
        {
            float total = 0;
            for (int j = 0; j < 4; ++j)
            {
                float bone = v.Indices[j];
                if ((bone >= 8 && bone <= 10) || (bone >= 14 && bone <= 16))
                    total += v.Weights[j];
            }
            return total;
        };
        auto fit = [&](Vector3 p, float w, float heel)
        {
            float y = p.y, side = std::copysign(1.f, p.x);
            float axis = std::lerp(1.47f, 1.16f, Smooth((y - 1.02f) / 4.43f));
            float x = std::abs(p.x) - axis, z = p.z - .18f;
            float sole = Smooth((1.54f - y) / .86f);
            float nearLeg = w * Smooth((1.11f - std::abs(x)) / .40f) *
                            Smooth((1.54f + 1.55f * sole - std::abs(z)) / .73f);
            float knee = Smooth((8.90f - y) / 4.04f);
            float ankle = Smooth((4.86f - y) / 4.02f);
            float shin = Smooth((5.92f - y) / 3.68f);
            float toe = Smooth((1.43f - y) / .83f);
            heel *= Smooth((HeelBlendTop - y) / .94f);
            float width = .12f + .039f * heel;
            float shift = .027f + .026f * heel - .097f * narrow;
            p.x += nearLeg * side * (shin * (shift - width * x) - .061f * toe * z);
            p.y += w * (.046f * (knee - ankle) - (.082f - .067f * heel) * ankle);
            p.z -= nearLeg * z * .053f * Smooth((7.24f - y) / 2.67f) * (1 - toe);
            // 脚尖略微内收，支撑点向脚掌移动。下端刚性的鞋跟保留高度。
            float length = std::clamp((z + .43f) / 1.8f, 0.f, 1.f);
            float foot = nearLeg * Smooth((2.72f - y) / 1.62f);
            p.x += side * foot * std::lerp(.032f, -.074f, length);
            p.y -= foot * length * .008f;
            p.z += foot * (std::lerp(.070f, -.071f, length) + .04f * (y - .18f));
            return p;
        };
        std::unordered_set<GpuMeshData *> fitted;
        for (const auto &r : scene.Renderers)
        {
            if ((r->Role != "body" && r->Role != "clothes" && r->Role != "accessory") || !r->Mesh ||
                !fitted.insert(r->Mesh.get()).second)
                continue;
            auto &m = *r->Mesh;
            if (m.VertexBytes.size() != sizeof(Vertex) * size_t(m.VertexCount))
                continue;
            // 形态帧保存相对位移。分别变换起点与终点，去鞋时按平足重算终点。
            for (auto &shape : m.BlendShapes)
                for (auto &frame : shape.Frames)
                    for (size_t i = 0; i < frame.Indices.size(); ++i)
                    {
                        if (frame.Indices[i] >= unsigned(m.VertexCount))
                            throw std::runtime_error("独立下肢形变索引无效");
                        auto v = Read(m, frame.Indices[i]);
                        float w = weight(v);
                        if (w <= 0)
                            continue;
                        auto &delta = frame.Positions.at(i);
                        delta = fit(v.Position + delta, w, shape.Name == "Barefoot" ? 0.f : rise) -
                                fit(v.Position, w, rise);
                    }
            for (int i = 0; i < m.VertexCount; ++i)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                auto v = Read(m, i);
                if (v.Position.y >= 8.90f)
                    continue;
                float w = weight(v);
                if (w <= 0)
                    continue;
                auto p = fit(v.Position, w, rise);
                // 由切平面上两条短边恢复法线，避免收窄后鞋面反光方向保持不变。
                Vector3 t{v.Tangent.x, v.Tangent.y, v.Tangent.z};
                auto b = Cross(v.Normal, t);
                auto along = fit(v.Position + t * .002f, w, rise) - p;
                auto across = fit(v.Position + b * .002f, w, rise) - p;
                v.Normal = Unit(Cross(along * 500.f, across * 500.f), v.Normal);
                t = Unit(along * 500.f, t);
                v.Tangent = {t.x, t.y, t.z, v.Tangent.w};
                v.Position = p;
                Write(m, i, v);
            }
            // 分别拟合两只鞋的接地点。独立底台和鞋面各有一个接触平面。
            if (r->Role == "clothes" && r->Slot == 7 && r->Part && r->Part->Prefab.Bundle == "builtin")
            {
                float riseToFit = m.Name == "platform_sole" ? heelHeight : std::min(heelHeight, PlatformStart);
                float sole[2]{FLT_MAX, FLT_MAX};
                for (int i = 0; i < m.VertexCount; ++i)
                {
                    auto p = Read(m, i).Position;
                    sole[p.x < 0] = std::min(sole[p.x < 0], p.y);
                }
                for (int i = 0; i < m.VertexCount; ++i)
                {
                    auto v = Read(m, i);
                    auto &p = v.Position;
                    float floor = sole[p.x < 0];
                    float contact = Smooth((.84f - p.y) / std::max(.25f, .67f - floor));
                    p.y -= std::clamp(floor + riseToFit + .03f, -.19f, .19f) * contact;
                    Write(m, i, v);
                }
            }
        }

        // 原鞋可能由鞋面、鞋底和装饰多个子网格组成。只按整只鞋的最低支撑点消除小幅悬空，
        // 不单独下拉饰边，也不改变脚踝、清单根高和相机目标。
        if (heelHeight < .05f)
            return;
        float low[2]{FLT_MAX, FLT_MAX};
        auto visit = [&](auto change)
        {
            fitted.clear();
            for (auto &r : scene.Renderers)
            {
                if (r->Slot != 7 || !r->Enabled || !r->Part || r->Part->Prefab.Bundle == "builtin" ||
                    !IsClothing(*r) || !fitted.insert(r->Mesh.get()).second)
                    continue;
                auto &mesh = *r->Mesh;
                for (int i = 0; i < mesh.VertexCount; ++i)
                {
                    if ((i & 4095) == 0)
                        CheckCancelled(token);
                    auto v = Read(mesh, i);
                    if (change(v.Position, low[v.Position.x < 0]))
                        Write(mesh, i, v);
                }
            }
        };
        visit([](Vector3 p, float &y)
        {
            y = std::min(y, p.y);
            return false;
        });
        visit([&](Vector3 &p, float y)
        {
            float gap = y + heelHeight;
            if (gap < .074f || gap > .34f)
                return false;
            p.y -= (gap + .006f) * Smooth((.89f - p.y) / (.65f - y));
            return true;
        });
    }

    void RelaxHands(const Rig &rig, const NativeCharacterScene &scene, std::span<Vector3> body)
    {
        // 手套与手指共享掌心空间。按距掌指关节的距离逐渐弯曲指节，不拉动小臂或腕饰。
        for (int hand : {Rig::LeftArm + 2, Rig::RightArm + 2})
        {
            const bool left = hand == Rig::LeftArm + 2;
            const auto &source = rig.Palms[left ? 0 : 1];
            if (source.Length <= 0)
                continue;
            float side = left ? 1.f : -1.f;
            auto frame = FromTo({side * .55f, -.60f, 1.21f}, {side * .94f, -1.27f, .60f});
            Vector3 along{side * .415f, -.70f, .348f}, across{-side * .099f, .068f, .255f};
            auto target = PalmFrame::FromKnuckles(along + across, along - across, side);
            auto wrist = rig.Rest[hand];
            auto relax = [&](Vector3 &point, Vector3 *normal)
            {
                auto q = source.Local(point - wrist);
                if (q.x < -.16f || q.x > 2.02f || std::abs(q.y) > .96f || std::abs(q.z) > .96f)
                    return;
                float t = Smooth((q.x + .16f) / .55f);
                float distal = Smooth((q.x - source.Length) / .59f);
                // 独立手模的拇指张角较大。让拇指向食指靠拢，食指至小指保留各自的指缝。
                float thumb = Smooth((q.z - .5f * source.Width) / .26f) * Smooth((-q.y - .06f) / .22f) *
                              Smooth((source.Length + .25f - q.x) / .29f);
                q.x += .093f * thumb;
                q.y += .117f * thumb;
                q.z -= .122f * thumb;
                q.x *= .878f;
                q.z *= .83f - .072f * distal;
                q.y *= .86f;
                float hinge = source.Length * .84f;
                float curl = Smooth((q.x - hinge + .038f) / .45f) * (1 - .56f * thumb);
                auto bend = AngleAxisDegrees(-21.f * curl, {0, 0, 1});
                Vector3 knuckles{hinge, 0, 0};
                auto curved = knuckles + Rotate(bend, q - knuckles);
                // 指根沿掌弓分布，末节向掌心收拢，小指一侧略低。拇指单独内收，
                // 不让它跟随食指指尖弯折。让手套和手采用同一条曲线。
                auto arch = [&](Vector3 local)
                {
                    auto v = target.Model(local);
                    float reach = Smooth((-v.y - .035f) / .56f);
                    float end = Smooth((-v.y - .59f) / .53f);
                    float outside = .28f - v.z;
                    float edge = Smooth((std::abs(outside) - .045f) / .235f);
                    float pad = Smooth((local.z - .20f) / .27f) * Smooth((.94f - local.x) / .24f) *
                                Smooth((-local.y - .036f) / .093f);
                    float arc = .24f * outside + .1f * std::max(.149f - v.z, 0.f);
                    float hook = end * (.137f - .164f * end);
                    v.x += side * (reach * (.012f + .032f * side + arc + .17f * pad) + hook);
                    v.y += reach * (.023f - .055f * outside - .060f * edge - .055f * pad) + .016f * end;
                    v.z += reach * (.226f * outside + .041f * pad) + .066f * end;
                    return v;
                };
                auto placed = arch(curved);
                auto next = wrist + Rotate(Inverse(frame), placed);
                point += (next - point) * t;
                if (normal)
                {
                    // 用弯曲后局部切平面的两条切线恢复手套法线。
                    auto dir = Unit(Rotate(bend, source.Local(*normal)), {0, 1, 0});
                    auto tangent = Unit(Cross(dir, std::abs(dir.z) < .9f ? Vector3{0, 0, 1} : Vector3{0, 1, 0}));
                    auto bitangent = Cross(dir, tangent);
                    auto a = (arch(curved + tangent * .002f) - placed) * 500.f;
                    auto b = (arch(curved + bitangent * .002f) - placed) * 500.f;
                    auto n = Rotate(Inverse(frame), Unit(Cross(a, b) * side, target.Model(dir)));
                    *normal = Unit(*normal + (n - *normal) * t, *normal);
                }
            };
            for (auto &p : body)
                if (LengthSquared(p - wrist) < 4.6f)
                    relax(p, nullptr);
            std::unordered_set<GpuMeshData *> relaxed;
            for (auto &r : scene.Renderers)
                if (IsClothing(*r) && (r->Slot == 4 || r->Slot == 0 || r->Slot == 2) &&
                    relaxed.insert(r->Mesh.get()).second)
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

    void CoverSuitTorso(const Rig &rig, const NativeCharacterScene &scene, std::span<const Vector3> body,
                        std::span<int> hidden, std::stop_token token)
    {
        if (body.size() != hidden.size() || rig.Weights.size() != body.size() || rig.Rest.size() < Rig::Joints)
            return;
        // 全身盔甲的内侧机械结构可能位于独立体表以内。检查包围躯干的上衣，保留未被包裹的四肢与颈部。
        const float hip = rig.Rest[0].y, neck = rig.Rest[3].y, height = neck - hip;
        if (height < 1.f)
            return;
        std::array<std::bitset<4>, 6> bands{};
        for (auto &r : scene.Renderers)
        {
            if (r->Slot != 0 || !IsClothing(*r) || r->Part->Prefab.Bundle == "builtin" ||
                r->Part->CoveredBySlot >= 0)
                continue;
            auto &mesh = *r->Mesh;
            for (int i = 0; i < mesh.VertexCount; ++i)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                auto v = Read(mesh, i);
                auto p = v.Position;
                float h = (p.y - hip) / height;
                if (!(h >= 0 && h < 1) || std::abs(p.x) > 1.42f || std::abs(p.x) < .025f)
                    continue;
                float depth = p.z - std::lerp(rig.Rest[0].z, rig.Rest[3].z, h);
                if (std::abs(depth) > .065f && IsOpaque(r->Diffuse.get(), v.UV))
                    bands[std::min(size_t(h * bands.size()), bands.size() - 1)].set((p.x > 0 ? 2 : 0) + (depth > 0 ? 1 : 0));
            }
        }
        if (std::count_if(bands.begin(), bands.end(), [](auto &band) { return band.all(); }) < 4)
            return;
        for (size_t i = 0; i < body.size(); ++i)
        {
            if (hidden[i] >= 0 || body[i].y < hip - .28f || body[i].y > neck)
                continue;
            auto &skin = rig.Weights[i];
            float torso = 0;
            for (int j = 0; j < 4; ++j)
                if (skin.Bone[j] < 3)
                    torso += skin.Weight[j];
            if (torso > .47f)
                hidden[i] = 0;
        }
    }

    LegCover FitClothes(const Rig &rig, const NativeCharacterScene &scene, std::vector<Vector3> &body,
                        std::span<const Corner> corners, std::span<const unsigned> indices, std::vector<int> &hidden,
                        std::stop_token token, SkinPatch head)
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
        auto inset = [&](const NativeSceneRenderer &inner)
        {
            auto &bundle = inner.Part->Prefab.Bundle;
            if (bundle.empty() || bundle == "builtin")
                return false;
            // 环绕躯干的衬衣继续参与遮挡判断。仅向前方或单侧延伸的分片可能是开口处的镶饰。
            float x0 = 100, x1 = -100, z0 = 100, y0 = 100, y1 = -100;
            size_t forward = 0;
            for (int i = 0; i < inner.Mesh->VertexCount; ++i)
            {
                float x = inner.Mesh->Read(0, i, 0);
                float y = inner.Mesh->Read(0, i, 1);
                float z = inner.Mesh->Read(0, i, 2);
                x0 = std::min(x0, x);
                x1 = std::max(x1, x);
                z0 = std::min(z0, z);
                y0 = std::min(y0, y);
                y1 = std::max(y1, y);
                forward += z > .62f;
            }
            // 领章、胸花和肩饰有时合成一片，绕颈的小部分也会伸到背后。
            // 高于胸廓且落在同套外衣肩线附近的衣片保留真实的深度遮挡。
            bool collar = inner.Slot == 2 && rig.Rest.size() > 5 &&
                          y0 > rig.Rest[5].y - 1.82f && y1 > rig.Rest[5].y - .54f &&
                          (y1 > rig.Rest[5].y - .06f || 2 * forward > size_t(inner.Mesh->VertexCount));
            if (!collar && x0 < -.10f && x1 > .10f && z0 < .22f)
                return false;
            return std::any_of(scene.Renderers.begin(), scene.Renderers.end(), [&](auto &outer)
                               {
                                   return IsClothing(*outer) && outer->Slot == inner.Slot - 2 &&
                                          outer->Part->Prefab.Bundle == bundle;
                               });
        };
        for (auto &r : scene.Renderers)
            if (IsClothing(*r) && (r->Slot == 2 || r->Slot == 3) &&
                !inset(*r) &&
                // 有的下装槽里实际放了整件连体内衬，外面的腰带和腿饰不一定能遮住躯干。
                !(r->Slot == 3 && covered[3].High > rig.Rest[2].y + .35f) &&
                covered[r->Slot - 2].Contains(covered[r->Slot]))
                r->Part->CoveredBySlot = r->Slot - 2;

        AlignAnkles(scene, rig);
        std::array<Footprint::Fit, 2> foot{};
        bool heels = false, boots = false, fit = false, closedToes = false;
        float rise = scene.Definition ? scene.Definition->Heels.Height : 0;
        float sole = 100, forefoot = 100, pivot = 0, frontEdge = -100;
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
                if (v.Position.y < 1.25f)
                    frontEdge = std::max(frontEdge, v.Position.z);
                if (v.Position.y < sole)
                {
                    sole = v.Position.y;
                    pivot = std::clamp(v.Position.z, -.12f, .42f);
                }
                if (v.Position.z > .77f)
                    forefoot = std::min(forefoot, v.Position.y);
            }
            if (low < -.20f && high < 1.45f && rise <= .01f && !r->FittedSole)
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
            else if ((high > 1.23f || rise > .05f || r->FittedSole) && low < .35f)
                boots = true;
        }
        if (boots)
        {
            // 已经倾斜的前掌沿用鞋底形状，只有未落下的前掌才根据随卡的踝部角度补齐。
            float roll = 0;
            if (scene.Definition && forefoot < 2)
                for (auto &b : scene.Definition->Heels.Bones)
                    if ((b.Name == "cf_J_Foot01_L" || b.Name == "cf_J_Foot02_L") && std::isfinite(b.Roll.x))
                        roll += b.Roll.x;
            float tilt = rise > .05f ? std::sin(std::clamp(roll, 0.f, 55.f) * std::numbers::pi_v<float> / 180.f) : 0.f;
            tilt = std::min(tilt, std::max(0.f, (forefoot - sole - .035f) * 1.26f));
            float level = std::sqrt(1 - tilt * tilt);
            // 平底靴也可能带整个人物的高度偏移。仅在足弓明显抬起时才把抬跟量换算到鞋底，
            // 避免一个很小的脚踝角度就拉长整双靴子。普通鞋保留独立脚掌以下的鞋底厚度。
            float archWeight = std::max(Smooth((roll - 14.f) / 24.f), Smooth((-.18f - sole) / .37f));
            // 整体抬高量来自鞋包，鞋底净空只在足部和靴筒下段消化。
            // 改写人物根节点高度会同时移动头部、上衣和手部挂件。
            float clearance = std::max(0.f, rise + sole - .08f) * (1 - archWeight);
            float change = rise > .05f ? std::clamp(.041f - rise - sole, -1.35f, .34f) * archWeight
                                       : std::clamp(-.17f - sole, -.095f, .22f);
            if (rise > .05f)
                change -= std::min(.14f, clearance * .21f) +
                          std::min({.075f, clearance * .105f, (rise - .05f) * .5f});
            float transition = 1.45f + std::max(0.f, -change) * 1.65f;
            std::array<Footprint, 2> footprints{Footprint(rig.Rest[10].x), Footprint(rig.Rest[16].x)};
            for (auto &r : scene.Renderers)
                if (IsClothing(*r) && (r->Slot == 7 || IsBootTrim(*r, scene)))
                {
                    float bottoms[2]{100, 100};
                    for (int i = 0; i < r->Mesh->VertexCount; ++i)
                    {
                        auto v = Read(*r->Mesh, i);
                        auto &p = v.Position;
                        float t = Smooth((.45f + transition - p.y) / transition);
                        float length = std::clamp(p.z - pivot, 0.f, 1.06f);
                        float curve = Smooth((1.34f - p.y) / .96f) * Smooth(length / .32f);
                        if (r->FittedSole)
                            p.y += std::min(0.f, change) * t;
                        else
                        {
                            p.z += ((level - 1) * length + tilt * (p.y - .32f)) * curve;
                            p.y += change * t - tilt * length * curve;
                        }
                        if (p.z < .50f)
                            bottoms[p.x < 0] = std::min(bottoms[p.x < 0], p.y);
                        Write(*r->Mesh, i, v);
                    }
                    if (r->Slot == 7 && rise > .05f && !r->FittedSole)
                    {
                        for (int s = 0; s < 2; ++s)
                            footprints[s].LocateHeel(*r->Mesh, s, bottoms[s]);
                        if (footprints[0].Heel || footprints[1].Heel)
                            for (int i = 0; i < r->Mesh->VertexCount; ++i)
                            {
                                auto v = Read(*r->Mesh, i);
                                auto &p = v.Position;
                                auto &f = footprints[p.x < 0];
                                if (!f.Heel || p.y > .18f || p.z > .60f)
                                    continue;
                                float w = Smooth((.18f - p.y) / (.18f - f.Bottom)) *
                                          Smooth((.60f - p.z) / .16f);
                                p.z -= w * (f.Heel - .050f);
                                p.y -= w * std::max(0.f, f.Bottom + rise - .041f);
                                Write(*r->Mesh, i, v);
                            }
                    }
                    if (r->Slot == 7)
                        for (auto &sub : r->Mesh->Submeshes)
                        {
                            if (sub.Topology != 0)
                                continue;
                            for (int i = 0; i + 2 < sub.IndexCount; i += 3)
                            {
                                if ((i & 4095) == 0)
                                    CheckCancelled(token);
                                Vector3 p[3];
                                for (int k = 0; k < 3; ++k)
                                {
                                    auto idx = r->Mesh->Index(size_t(sub.FirstIndex) + i + k) + sub.BaseVertex;
                                    if (idx >= unsigned(r->Mesh->VertexCount))
                                        throw std::runtime_error("鞋床索引无效");
                                    p[k] = Read(*r->Mesh, idx).Position;
                                }
                                if ((p[0].x < 0) == (p[1].x < 0) && (p[1].x < 0) == (p[2].x < 0))
                                    footprints[p[0].x < 0].Triangle(p[0], p[1], p[2]);
                            }
                        }
                }
            // 有些鞋已在 MOD 的绑定姿势中压低前掌，只指定足弓角度，整体抬高量仍为零。
            // 仅有后跟与踝链的网格没有前掌鞋床，不能据此删去整只脚。
            auto cuffs = BootCuffs(scene, rig, token);
            bool pitched = rise <= .05f && roll > 12.f;
            for (int side = 0; side < 2; ++side)
            {
                auto &f = foot[side];
                f = footprints[side].Measure(rise, pitched && sole < -.26f);
                if (pitched && !f.Open && !f.Closed && frontEdge > .34f && frontEdge < 1.02f && cuffs[side] == 0)
                    f = {false, true, 1.49f, -.37f, footprints[side].Center, false, true};
            }
            for (size_t i = 0; i < body.size(); ++i)
            {
                auto &p = body[i];
                auto &shoe = foot[p.x < 0];
                if (shoe.Bare)
                    continue;
                if (shoe.Open)
                {
                    auto ankle = rig.Rest[p.x > 0 ? 10 : 16];
                    float amount = Smooth((1.69f - p.y) / 1.24f);
                    float across = std::abs(p.x) - std::abs(ankle.x);
                    float toe = Smooth((p.z - .15f) / 1.10f);
                    float length = std::clamp((shoe.Tip - .036f) / 1.78f, .55f, 1.f);
                    float target = shoe.Center + .75f * across + .018f * (1 - toe);
                    p.x = std::lerp(p.x, std::copysign(target, p.x), amount);
                    p.z = std::lerp(p.z, p.z * length, amount);
                    float heel = std::clamp(shoe.Bed + .54f, -.20f, .19f);
                    float bed = std::lerp(heel, shoe.Bed - .025f, toe);
                    p.y = std::lerp(p.y, bed + p.y * std::lerp(.78f, .61f, toe), amount);
                    if (shoe.Pitched)
                    {
                        float back = amount * (1 - toe);
                        p.z -= back * .158f;
                        p.y -= .067f * back;
                        p.x += .14f * across * amount;
                    }
                    continue;
                }
                float cuff = cuffs[p.x < 0];
                // 按鞋床的倾角放置脚背。足跟与鞋尖的落差沿足弓平滑过渡，
                // 只将有鞋面遮挡的前掌收进鞋内，保留绑带间的皮肤和衬袜。
                if (shoe.Closed && cuff == 0 && shoe.Throat > .50f && shoe.Bed < .13f)
                {
                    if (p.y >= 1.73f)
                        continue;
                    auto ankle = rig.Rest[p.x > 0 ? 10 : 16];
                    float amount = Smooth((1.73f - p.y) / 1.16f);
                    float depth = std::clamp(shoe.Bed - .21f, -1.22f, .02f);
                    float arch = Smooth((p.z + .07f) / 1.21f);
                    float d = std::abs(p.x) - std::abs(ankle.x);
                    float width = std::lerp(.68f, .54f, arch);
                    float axis = std::lerp(std::abs(ankle.x) - .125f, shoe.Center, arch);
                    p.x = std::lerp(p.x, std::copysign(axis + width * d, p.x), amount);
                    float heel = std::clamp(depth + .70f, .02f, .18f);
                    float z = std::clamp((shoe.Tip - .076f) / 1.80f, .53f, .98f) * p.z;
                    p.z = std::lerp(p.z, z + (.125f * p.y - .095f) * (1 - arch), amount);
                    float bed = std::lerp(heel, depth, arch);
                    float cap = Smooth((p.z - shoe.Throat + .10f) / .23f);
                    p.y += amount * (bed - p.y * (.075f + .16f * arch + .53f * cap));
                    if ((p.z > shoe.Throat - .06f && p.y < shoe.Bed + .20f) ||
                        (p.z < .30f && p.y < heel + .105f - .51f * p.z))
                        hidden[i] = 7;
                    continue;
                }
                if (cuff > 0 || rise < .05f || tilt > .15f)
                {
                    if (p.y < std::max(1.18f, cuff + .018f))
                        hidden.at(i) = 7;
                    continue;
                }
                if (p.y > 2.55f)
                    continue;
                if (shoe.Closed && p.z > .63f && p.y < .98f)
                    hidden[i] = 7;
                // 低帮开口鞋保留脚背。将足弓与鞋床对齐，前掌落在斜面上，脚趾收进鞋尖。
                auto ankle = rig.Rest[p.x > 0 ? 10 : 16];
                float amount = Smooth((1.69f - p.y) / 1.05f);
                float arch = Smooth((.02f - sole) / .34f);
                float toe = Smooth((p.z - .21f) / .90f);
                p.x = std::lerp(p.x, ankle.x - std::copysign(.12f, p.x) + (p.x - ankle.x) * .71f, amount);
                p.z -= amount * (.118f * p.z + .097f + arch * .171f * toe);
                p.y += change * Smooth((.45f + transition - p.y) / transition) +
                       amount * (.14f + arch * (.23f - .75f * toe) - .28f * p.y * toe);
                if (shoe.Closed)
                    p.y = std::lerp(p.y, shoe.Bed - .075f, amount * toe);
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
            SkinSurface surface(rig, body, {corners, indices}, head);
            for (auto &r : scene.Renderers)
                if (IsClothing(*r) && (r->Slot != 7 || boots))
                    Project(surface, *r, IsBootTrim(*r, scene) ? 7 : r->FrontDrape ? 1 : r->Slot, rig, heels,
                            foot, token);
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
                }
            for (auto &r : scene.Renderers)
                if (IsClothing(*r) && (r->Slot == 0 || r->Slot == 2))
                {
                    if (r->Slot == 0)
                        FitNeckwear(*r->Mesh, rig, scene, token);
                    FitNormals(*r->Mesh, rig, token);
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
            auto candidate = slot <= 3 ? layers.ClosedLegs(slot) : LegCover{};
            if (candidate.Trousers)
                FitTrouserSeam(rig, scene, body, corners, token);
            if (!cover.Trousers || slot < 5)
                layers.Hide(body, hidden, slot, rig.Rest[8].y - .32f, candidate.Trousers);
            if (candidate.Top > cover.Top)
                cover = candidate;
        }
        return cover;
    }
}
