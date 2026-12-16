#include "Character/IndependentCostume.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace hs2::independent
{
    using namespace sim;

    namespace
    {
        constexpr int Width = 96;

        float Level(Vector3 c)
        {
            return (c.x + 2 * c.y + c.z) * .25f;
        }

        bool Skin(Vector3 c)
        {
            // 也排除较暗的暖色皮肤，避免把前臂误当棕色衣片。
            return c.x > 52 && c.x > c.y + 3 && c.y > .54f * c.x && c.z < c.x && c.z > .60f * c.y;
        }

        struct Mask
        {
            std::span<const uint8_t> Pixels;
            Vector3 Background;

            Vector3 At(int x, int y) const
            {
                auto p = Pixels.data() + 4 * (y * Width + x);
                return {float(p[0]), float(p[1]), float(p[2])};
            }

            bool Has(int x, int y) const
            {
                return Pixels[4 * (y * Width + x) + 3] >= 210 && LengthSquared(At(x, y) - Background) > 18 * 18;
            }

            int Pairs(int y, int inner, int outer) const
            {
                int n = 0;
                for (int x = inner; x < outer; ++x)
                    n += Has(47 - x, y) && Has(48 + x, y);
                return n;
            }
        };

        // 归一化色相只用于投票。保留原始明度，拒绝单侧反光、花边、发丝和小块配饰。
        void SampleDye(const Mask &mask, int from, int to, int width, Vector3 &fabric, float &weight)
        {
            struct Bin
            {
                Vector3 Sum{};
                int Count{}, Rows{}, Last = -1;
            };

            std::array<Bin, 12> bins{};
            int total = 0;
            auto hue = [](Vector3 c)
            {
                float angle = std::atan2(1.73205f * (c.y - c.z), 2 * c.x - c.y - c.z);
                return (12 + int(std::round(6 * angle / std::numbers::pi_v<float>))) % 12;
            };
            auto usable = [&](Vector3 c)
            {
                float high = std::max({c.x, c.y, c.z});
                return high > 58 && high < 246 && !Skin(c) && high - std::min({c.x, c.y, c.z}) > .42f * high;
            };
            for (int y = from; y < to; ++y)
                for (int x = 2; x < width; ++x)
                {
                    if (!mask.Has(47 - x, y) || !mask.Has(48 + x, y))
                        continue;
                    ++total;
                    auto l = mask.At(47 - x, y), r = mask.At(48 + x, y);
                    if (!usable(l) || !usable(r) || hue(l) != hue(r) || std::abs(Level(l) - Level(r)) > 52)
                        continue;
                    auto &bin = bins[hue(l)];
                    bin.Sum += (l + r) * .5f;
                    ++bin.Count;
                    bin.Rows += bin.Last != y;
                    bin.Last = y;
                }
            const auto &best = *std::max_element(bins.begin(), bins.end(),
                                                 [](const Bin &a, const Bin &b)
                                                 {
                                                     return a.Count < b.Count;
                                                 });
            if (total < 52 || best.Count < 29 || best.Count * 4 < total || best.Rows * 2 < to - from)
                return;
            auto c = best.Sum / float(best.Count);
            // 同色的头部或背景提示偏色光照，不能用局部颜色替换卡片主色。
            int spill = 0;
            for (int y = 7; y <= 16; ++y)
                for (int x = 34; x <= 61; ++x)
                    spill += usable(mask.At(x, y)) && hue(mask.At(x, y)) == hue(c);
            if (spill > 72 || (usable(mask.Background) && hue(mask.Background) == hue(c)))
                return;
            fabric = c / std::max(155.f, std::max({c.x, c.y, c.z}));
            weight = std::min(.84f, .46f + .63f * best.Count / total);
        }

        void ReadLower(const Mask &mask, int shoulder, CostumeHints &hints)
        {
            SampleDye(mask, shoulder + 6, shoulder + 22, 11, hints.Fabric, hints.DyeWeight);
            SampleDye(mask, shoulder + 32, shoulder + 55, 15, hints.LowerFabric, hints.LowerDyeWeight);
            if (hints.CompactSkirt || hints.Shoulders > 0)
                return;
            // 长裙必须在腰下持续覆盖中线，且裙摆的双侧外廓相对腰线变宽。
            // 近景、抬臂及有大片背景纹样时不由单行宽度决定裙长。
            int wide = 0, connected = 0, split = 0, dark = 0, waist = 0, flared = 0;
            for (int y = shoulder + 17; y < shoulder + 27; ++y)
                waist += mask.Pairs(y, 0, 27);
            for (int y = shoulder + 43; y <= 114; ++y)
            {
                int covered = mask.Pairs(y, 0, 24);
                wide += covered >= 21;
                connected += mask.Pairs(y, 0, 4) >= 3;
                flared += mask.Pairs(y, 0, 27) * 10 > waist + 32 && mask.Pairs(y, 19, 27) >= 5;
                const auto l = mask.At(40, y), r = mask.At(55, y);
                if (mask.Pairs(y, 4, 13) < 5 || Skin(l) || Skin(r))
                    continue;
                split += !mask.Has(47, y) && !mask.Has(48, y) && std::abs(Level(l) - Level(r)) < 29;
                dark += y > 94 && Level(l) < 62 && Level(r) < 62;
            }
            int rows = 72 - shoulder;
            hints.LongHem = wide * 4 >= 3 * rows && connected * 10 >= 9 * rows && flared * 2 > rows;
            // 裁至大腿的构图无法量出膝下长度。另查腰部明暗分界、双腿面料及内缝，作为低置信度推断。
            int belt = 0, seam = 0;
            for (int y = shoulder + 29; y <= std::min(92, shoulder + 59); ++y)
            {
                int edge = 0;
                for (int x = 38; x < 58; ++x)
                    edge += mask.Has(x, y - 4) && mask.Has(x, y + 5) &&
                            Level(mask.At(x, y - 4)) > Level(mask.At(x, y + 5)) + 56;
                belt = std::max(belt, edge);
            }
            for (int y = 96; y < 115; ++y)
            {
                float center = 255;
                for (int x = 45; x <= 50; ++x)
                    center = std::min(center, Level(mask.At(x, y)));
                seam += center + 8 < std::min(Level(mask.At(40, y)), Level(mask.At(55, y)));
            }
            hints.DividedLegs = split >= 15 && !hints.LongHem;
            hints.BeltSeam = dark >= 13 && belt >= 14 && seam >= 5 && !hints.LongHem;
            if (hints.BeltSeam && !hints.DyeWeight)
            {
                // 腰际亮带上方另有成片低明度衣料时，按该区自身亮度调暗中性色，不混入亮色饰条。
                int cloth = 0;
                Vector3 sum{};
                for (int y = shoulder + 6; y <= shoulder + 26; ++y)
                    for (int x = 37; x < 47; ++x)
                    {
                        auto a = mask.At(x, y), b = mask.At(95 - x, y);
                        if (!mask.Has(x, y) || !mask.Has(95 - x, y) || Skin(a) || Skin(b) || Level(a) > 82 ||
                            Level(b) > 82 || LengthSquared(a - b) > 44 * 44)
                            continue;
                        sum += (a + b) * .5f;
                        ++cloth;
                    }
                if (cloth >= 53)
                {
                    hints.Fabric = sum / (float(cloth) * 205);
                    hints.DyeWeight = .91f;
                }
            }
        }

        // 从两条小腿分别向上追踪，允许偏心、脚尖错位和小幅斜立。边框下方不参与计数。
        struct Track
        {
            int X{}, Top{}, Bottom{}, Length{}, Trim{};
        };

        Track Follow(const Mask &mask, int start, int end)
        {
            Track best{};
            for (int x = start; x < end; ++x)
                for (int y = 115; y >= 94; --y)
                {
                    if (!mask.Has(x, y))
                        continue;
                    Track leg{x, y, y};
                    int center = x;
                    float low = 0;
                    for (int j = y; j >= std::max(60, y - 45); --j)
                    {
                        int a = center, b = center;
                        if (!mask.Has(center, j))
                            break;
                        while (a > 9 && mask.Has(a - 1, j))
                            --a;
                        while (b < 86 && mask.Has(b + 1, j))
                            ++b;
                        if (b - a < 1 || b - a > 9 || std::abs((a + b) / 2 - center) > 3)
                            break;
                        center = (a + b) / 2;
                        float level = Level(mask.At(center, j));
                        if (leg.Length >= 11 && level > low / leg.Length + 38 &&
                            Level(mask.At(center, j - 2)) > low / leg.Length + 32)
                        {
                            leg.Top = j;
                            break;
                        }
                        leg.Trim += leg.Length > 4 && std::abs(level - low / leg.Length) > 38;
                        ++leg.Length;
                        low += level;
                    }
                    if (leg.Bottom > leg.Top && leg.Length > best.Length && low / leg.Length < 94)
                        best = leg;
                }
            return best;
        }
    }

    void ReadSilhouette(CostumeHints &hints, std::span<const uint8_t> rgba, int shoulder)
    {
        if (rgba.size() != Width * 128 * 4)
            return;
        Mask mask{rgba, {}};
        mask.Background = mask.At(8, 7);
        int border = 0;
        for (int y = 10; y < 115; ++y)
            border += mask.Has(6, y) && mask.Has(89, y);
        if (border > 16)
            return;
        if (hints.Torso && shoulder >= 14 && shoulder < 44)
            ReadLower(mask, shoulder, hints);
        if (hints.ContinuousShaft || hints.PortraitFill > .47f || shoulder >= 35)
            return;
        auto left = Follow(mask, 24, 48), right = Follow(mask, 48, 72);
        int space = right.X - left.X;
        if (space < 7 || space > 29 || std::min(left.Length, right.Length) < 12 || std::abs(left.Top - right.Top) > 6 ||
            std::abs(left.Bottom - right.Bottom) > 6)
            return;
        hints.LowerLegs = hints.BootCuff = hints.ContinuousShaft = true;
        hints.AnkleTrim = left.Trim + right.Trim > 4;
    }
}
