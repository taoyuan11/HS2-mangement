#include "Character/IndependentCostume.h"
#include "Character/IndependentGarment.h"
#include "Character/IndependentAppearance.h"
#include "Character/IndependentWearable.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <wincodec.h>
#include <wrl/client.h>

namespace hs2::independent
{
    using namespace sim;

    namespace
    {
        constexpr float Tau = 2 * std::numbers::pi_v<float>;

        float Smooth(float x)
        {
            x = std::clamp(x, 0.f, 1.f);
            return x * x * (3 - 2 * x);
        }

        Vector3 Dye(const Parameter &garment, int index)
        {
            auto c = Color(ItemAt(garment.Get("colorInfo"), index).Get("baseColor"));
            return {c.x, c.y, c.z};
        }

    }

    // 只提取色块和轮廓统计。平举双臂的正面封面还可估算裙摆和袖口尺寸。
    CostumeHints ReadCostumeHints(std::span<const uint8_t> portrait)
    {
        CostumeHints hints;
        using Microsoft::WRL::ComPtr;
        if (portrait.empty() || portrait.size() > 16 * 1024 * 1024)
            return hints;
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICBitmapScaler> scaler;
        ComPtr<IWICFormatConverter> rgba;
        UINT width{}, height{};
        constexpr int W = 96, H = 128;
        std::array<uint8_t, W * H * 4> pixels;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
            FAILED(factory->CreateStream(&stream)) ||
            FAILED(stream->InitializeFromMemory(const_cast<BYTE *>(portrait.data()), DWORD(portrait.size()))) ||
            FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
            FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) || width < 96 ||
            height < 128 || width > 4096 || height > 4096 || width > height ||
            FAILED(factory->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(frame.Get(), W, H, WICBitmapInterpolationModeFant)) ||
            FAILED(factory->CreateFormatConverter(&rgba)) ||
            FAILED(rgba->Initialize(scaler.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                                    WICBitmapPaletteTypeCustom)) ||
            FAILED(rgba->CopyPixels(nullptr, W * 4, UINT(pixels.size()), pixels.data())))
            return hints;
        auto pixel = [&](int x, int y)
        {
            auto p = pixels.data() + 4 * (y * W + x);
            return Vector3{float(p[0]), float(p[1]), float(p[2])};
        };
        auto bg = pixel(8, 7);
        auto foreground = [&](int x, int y)
        {
            auto d = pixel(x, y) - bg;
            return pixels[4 * (y * W + x) + 3] > 200 && LengthSquared(d) > 18.f * 18.f;
        };
        auto paired = [&](int y, int begin, int end)
        {
            int count = 0;
            for (int x = begin; x < end; ++x)
                count += foreground(x, y) && foreground(W - 1 - x, y);
            return count;
        };
        // 发型缺件时只提取取景范围和发束间隙。排除卡框及孤立的像素，不保留封面的颜色和图像。
        int area = 0, gaps[2]{};
        for (int y = 8; y < 48; ++y)
        {
            int row[W + 1]{};
            for (int x = 0; x < W; ++x)
                row[x + 1] = row[x] + foreground(x, y);
            area += row[W - 6] - row[6];
            if (y < 22)
                continue;
            for (int side = 0; side < 2; ++side)
                for (int x = 12; x < 37; ++x)
                {
                    auto sum = [&](int a, int b)
                    {
                        return side ? row[W - x - a] - row[W - x - b] : row[x + b] - row[x + a];
                    };
                    if (sum(-7, 0) >= 6 && sum(0, 4) == 0 && sum(4, 16) >= 9)
                    {
                        ++gaps[side];
                        break;
                    }
                }
        }
        float fill = float(area) / (40 * (W - 12));
        if (fill > .045f && fill < .94f)
        {
            hints.PortraitFill = fill;
            hints.SeparateLocks = std::max(gaps[0], gaps[1]) >= 5;
        }
        // 先估计画面中肩线的位置。中轴两侧均有前景、上方仍有较窄的头颈时才采样。
        // 避开 PNG 四周的装饰框。背景复杂、只有脸或人物偏离中心时不硬猜衣长。
        int shoulder = 0;
        for (int y = 14; y < 78 && !shoulder; ++y)
        {
            int occupied = paired(y, 12, 48);
            if (occupied >= 12 && paired(y + 2, 12, 48) >= 12 &&
                paired(y - 6, 12, 48) + 5 < occupied && paired(y - 8, 40, 48) >= 3)
                shoulder = y;
        }
        if (shoulder && fill < .83f)
        {
            int exposed = 0;
            for (int y = shoulder; y < shoulder + 9; ++y)
                for (int x = 42; x < 54; ++x)
                {
                    auto col = pixel(x, y);
                    exposed += foreground(x, y) && col.x > 86 && col.y > col.x * .64f &&
                               col.x > col.y + 4 && col.z < col.x && col.z > col.y * .75f;
                }
            hints.NeckOpening = Smooth((exposed - 13.f) / 56.f);
            if (shoulder < 44)
            {
                int broad = 0, cuff = 0;
                for (int dy = 0; dy < 12; ++dy)
                {
                    broad += paired(shoulder + 32 + dy, 14, 35);
                    cuff += paired(shoulder + 3 + dy, 19, 33);
                }
                auto skirt = Smooth((broad - 12.f) / 110.f);
                hints.Width = .68f + .36f * skirt;
                hints.SkirtScale = .79f + .37f * skirt;
                hints.SleeveLength = .73f + .31f * Smooth(cuff / 80.f);
                hints.ShortSleeves = cuff >= 26 && cuff < 118;
                // 肩线前有收窄的颈部、下方能看到腰线才使用衣片证据。避免把近景的脸当作上衣。
                int neck = paired(shoulder - 6, 16, 48);
                int chest = paired(shoulder + 7, 16, 48);
                int waist = paired(shoulder + 23, 16, 48);
                hints.Torso = neck <= 13 && chest >= 7 && chest <= 27 && waist >= 6 && waist <= 26 &&
                              paired(shoulder, 12, 48) < 31 && fill < .55f;
                if (hints.Torso)
                {
                    // 只保留两侧一致的非肤色色块，低置信度或原卡已有明确染色时不覆盖主色。
                    Vector3 sum{};
                    int samples = 0;
                    for (int y = shoulder + 5; y <= shoulder + 21; ++y)
                        for (int x = 39; x < 47; ++x)
                        {
                            auto l = pixel(x, y), r = pixel(W - 1 - x, y);
                            if (!foreground(x, y) || !foreground(W - 1 - x, y) || LengthSquared(l - r) > 85 * 85)
                                continue;
                            auto c = (l + r) * .5f;
                            if (c.x > 90 && c.x > c.y + 5 && c.z < c.x && c.y > .65f * c.x)
                                continue;
                            sum += c;
                            ++samples;
                        }
                    if (samples > 36)
                    {
                        hints.Fabric = sum / (176.f * samples);
                        hints.DyeWeight = .75f * Smooth((samples - 32.f) / 46.f);
                    }
                    int separated = 0;
                    for (int y = shoulder + 29; y < shoulder + 47; ++y)
                        separated += paired(y, 37, 46) >= 4 && paired(y, 11, 32) < 3;
                    hints.CompactSkirt = separated >= 11 && broad < 67;
                    hints.TaperedCuff = cuff >= 48 && paired(shoulder + 19, 16, 34) <= 3;
                    hints.SideLocks = Smooth((std::min(gaps[0], gaps[1]) - 1.f) / 6.f);
                }
            }
        }
        // 正面全身图中分别跟踪两条腿，排除下缘卡框、宽裙、裁到大腿的半身图。
        // 只有膝下有成对的横向色阶、靴筒延伸至踝部且不露出脚背，才支持长靴。
        if (shoulder && shoulder < 27 && fill < .38f)
        {
            struct Slice
            {
                float value{}, detail{};
                int width{};
            };
            Slice legs[2][128]{};
            for (int side : {0, 1})
                for (int y = 76; y <= 119; ++y)
                {
                    auto &s = legs[side][y];
                    float low = 255, high = 0;
                    for (int x = 34; x < 47; ++x)
                    {
                        int u = side ? W - 1 - x : x;
                        if (!foreground(u, y))
                            continue;
                        auto p = pixel(u, y);
                        float level = (p.x + 2 * p.y + p.z) * .25f;
                        s.value += level;
                        ++s.width;
                        low = std::min(low, level);
                        high = std::max(high, level);
                    }
                    s.value /= float(std::max(1, s.width));
                    s.detail = std::max(0.f, high - low);
                }
            int visible = 0, cuff = 0, shaft = 0, trim = 0;
            for (int y = 81; y <= 101; ++y)
            {
                bool edge = true;
                for (auto &leg : legs)
                {
                    auto &a = leg[y - 3], &b = leg[y + 3];
                    edge &= a.width >= 3 && a.width <= 9 && b.width >= 3 && b.width <= 8 &&
                            a.value > b.value + 32 && leg[y - 4].value > leg[y + 4].value + 28;
                }
                if (edge)
                    cuff = y;
            }
            for (auto &leg : legs)
                for (int y = 99; y <= 119; ++y)
                {
                    auto &s = leg[y];
                    if (s.width < 2 || s.width > 8)
                        continue;
                    ++visible;
                    if (cuff && s.value < leg[cuff - 4].value - 22 && s.detail >= 13)
                        ++shaft;
                    if (y > 108 && std::abs(s.value - leg[105].value) > 37)
                        ++trim;
                }
            hints.LowerLegs = visible >= 33;
            hints.BootCuff = cuff != 0;
            hints.ContinuousShaft = shaft >= 29;
            hints.AnkleTrim = trim >= 6;
        }
        // 头饰与服装的主色常常不同。只有两侧在相近高度出现相同的鲜明点色，
        // 且中间没有同色的大块头发，才为缺失的成套头饰生成成对的缎带。
        struct Accent
        {
            Vector3 Color{};
            int Count[2]{}, SumY[2]{}, Middle = 0;
        };
        std::array<Accent, 24> trim{};
        for (int y = 5; y < 33; ++y)
            for (int x = 12; x < 84; ++x)
            {
                if (!foreground(x, y))
                    continue;
                auto c = pixel(x, y);
                float high = std::max({c.x, c.y, c.z});
                if (high < 29 || high > 233 || std::min({c.x, c.y, c.z}) > .48f * high)
                    continue;
                float hue = std::atan2(1.73205f * (c.y - c.z), 2 * c.x - c.y - c.z);
                auto &sample = trim[(24 + int(std::round(24 * hue / Tau))) % 24];
                if (x >= 41 && x < 55)
                {
                    ++sample.Middle;
                    continue;
                }
                int side = x < 41 ? 0 : 1;
                ++sample.Count[side];
                sample.SumY[side] += y;
                sample.Color += c;
            }
        int pairs = 4;
        for (auto &sample : trim)
        {
            auto [a, b] = sample.Count;
            int n = std::min(a, b);
            if (n <= pairs || std::max(a, b) > 3 * n || a + b > 174 || sample.Middle >= n * .72f ||
                std::abs(float(sample.SumY[0]) / a - float(sample.SumY[1]) / b) > 6)
                continue;
            pairs = n;
            auto c = sample.Color / float(a + b);
            hints.Ribbon = c * (.85f / std::max({c.x, c.y, c.z}));
        }
        int arm = 0, span = 0, noise = 0;
        for (int y = 5; y < 42; ++y)
        {
            int widthAtRow = paired(y, 6, 23);
            if (y < 12 || y >= 33)
                noise += widthAtRow;
            else if (widthAtRow > span)
            {
                arm = y;
                span = widthAtRow;
            }
        }
        if (span >= 12 && noise < 15 && arm >= 14 && arm <= 32 && paired(arm, 32, 46) > 8 &&
            paired(arm + 14, 12, 29) <= 2)
        {
            int hem = 0, shoulders = 0;
            for (int y = arm + 24; y < arm + 58; ++y)
                hem = std::max(hem, paired(y, 6, 26));
            Vector3 sum{};
            int count = 0;
            for (int y = arm - 12; y < arm - (arm >= 29 ? 1 : 3); ++y)
            {
                shoulders += paired(y, 21, 38);
                for (int x = 21; x < 38; ++x)
                    if (foreground(x, y) && foreground(W - 1 - x, y))
                    {
                        sum += pixel(x, y) + pixel(W - 1 - x, y);
                        count += 2;
                    }
            }
            // 正面平举构图可以直接测量裙摆，优先于通用肩线估计值。
            hints.Width = hints.SkirtScale = hints.SleeveLength = 1;
            hints.CompactSkirt = hints.TaperedCuff = false;
            hints.Hem = Smooth((hem - 6.f) / 10.f);
            if (hints.Hem > 0)
            {
                float sides[2]{};
                for (int y = arm + 24; y < arm + 58; ++y)
                    for (int x = 5; x < W - 5; ++x)
                    {
                        if (!foreground(x, y))
                            continue;
                        auto shade = pixel(x, y);
                        float sat = std::max({shade.x, shade.y, shade.z}) - std::min({shade.x, shade.y, shade.z});
                        sides[x >= W / 2] += Smooth((sat - 54) / 90.f);
                    }
                hints.HemBias = std::clamp((sides[0] - sides[1]) * 2.4f / (sides[0] + sides[1] + 6.f), -1.f, 1.f);
            }
            if (shoulders >= 15)
            {
                hints.Shoulders = Smooth((shoulders - 7.f) / 17.f);
                hints.SleeveColor = sum / (255.f * count);
                // 去掉卡片本身的边框。只标记头顶已超出取景范围，且能同时看到左右轮廓的情况。
                int edge = 0;
                while (edge < 8 && paired(edge, 7, 30) > 15)
                    ++edge;
                hints.CroppedCrown = edge < 8 && paired(edge, 41, 48) >= 3 && paired(edge + 1, 41, 48) >= 4;
            }
        }
        std::array<Vector3, 16> colors{};
        std::array<float, 16> weight{};
        for (int y = 51; y < 112; ++y)
            for (int x = 9; x < 87; ++x)
            {
                auto p = pixels.data() + 4 * (y * W + x);
                if (p[3] < 224)
                    continue;
                Vector3 c{p[0] / 255.f, p[1] / 255.f, p[2] / 255.f};
                float high = std::max({c.x, c.y, c.z}), saturation = high - std::min({c.x, c.y, c.z});
                if (high < .36f || saturation < .18f)
                    continue;
                float hue = std::atan2(1.73205f * (c.y - c.z), 2 * c.x - c.y - c.z);
                int bin = (16 + int(std::round(16 * hue / Tau))) % 16;
                float w = saturation * saturation * high;
                colors[bin] += c * w;
                weight[bin] += w;
            }
        size_t best = size_t(std::max_element(weight.begin(), weight.end()) - weight.begin());
        if (weight[best] >= 4.f)
        {
            auto color = colors[best] / weight[best];
            hints.Accent = color * (.94f / std::max({color.x, color.y, color.z}));
        }
        return hints;
    }

    // 套装上衣分成衣身、独立领圈和肩带。衣身使用腰、肩的实际高度，领圈只随颈部转动。
    void BuildBodice(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &upper, const CostumeHints &hints)
    {
        Garment panels;
        auto &rest = rig.Rest;
        float belt = rest[1].y + .26f, shoulder = rest[Rig::LeftArm].y;
        float chest = shoulder - 1.05f, neck = rest[3].y;
        auto bind = [&](Vertex &v)
        {
            auto y = v.Position.y;
            int bone = y < chest + .33f ? 1 : 2;
            float blend = bone == 1 ? Smooth((y - belt) / 1.13f) : Smooth((y - shoulder + .09f) / .73f);
            v.Attach(bone);
            v.Indices[1] = float(bone + 1);
            v.Weights[0] = 1 - blend;
            v.Weights[1] = blend;
        };
        auto neckline = [&](float x, float z)
        {
            float center = std::exp(-17 * x * x);
            return chest + .68f - .24f * center * std::max(z, 0.f) - .24f * x * x - 1.13f * std::max(-z, 0.f);
        };
        auto bodice = [&](float a, float t)
        {
            float x = std::sin(a), z = std::cos(a);
            float hem = belt - .46f - .17f * z;
            float y = std::lerp(hem, neckline(x, z), t);
            float waist = Smooth((y - belt + .38f) * 1.58f);
            float bust = Smooth((y - chest + .76f) * 1.59f);
            float dip = Smooth((y - chest + .02f) * 1.57f);
            float radius = 1.295f - .222f * waist + .262f * bust - .062f * dip;
            float back = -.563f + .211f * waist - .165f * bust - .05f * dip;
            float front = 1.14f - .194f * waist + .88f * bust - .472f * dip;
            float facing = std::max(.0f, z);
            float fullness = (.97f * x * x - .265f * std::exp(-24 * x * x)) * facing * bust;
            float trim = .024f * Smooth((t - .946f) / .036f);
            float fold = .019f * std::cos(9 * a + 2.7f * t) * (1 - .64f * bust) +
                         .013f * std::cos(y * 25 - 4 * x) * (1 - bust);
            return Vector3{x * (radius + fold + trim), y,
                           std::lerp(back, front, .5f + .5f * z) + fullness + z * (fold + trim)};
        };
        panels.Tube(144, 60,
                    [&](Vertex &v, float a, float u, int i)
                    {
                        float t = i / 60.f;
                        v.Position = bodice(a, t);
                        v.UV = {u, .5f * t};
                        bind(v);
                    });
        panels.Tube(96, 28,
                    [&](Vertex &v, float a, float u, int i)
                    {
                        float t = i / 28.f;
                        float x = std::sin(a), z = std::cos(a);
                        float flare = Smooth((.49f - t) * 2.08f);
                        float radius = .523f + .009f * std::cos(6 * a) + .31f * flare;
                        v.Position = {x * radius, neck + .315f - (.546f + .164f * z + .154f * x * x) * (1 - t),
                                      .081f + (.549f + .332f * flare + .012f * std::cos(12 * a)) * z};
                        v.UV = {u, .52f + .191f * t};
                        bind(v);
                    });
        for (float sign : {-1.f, 1.f})
        {
            // 从上衣的真实领缘起针，肩带越过锁骨搭在肩峰，后片连回背部。
            for (int panel = 0; panel < 2; ++panel)
                panels.Tube(12, 24,
                            [&](Vertex &v, float a, float u, int i)
                            {
                                float t = i / 24.f;
                                float arc = std::sin(t * Tau * .5f);
                                float side = panel ? -1.f : 1.f;
                                auto foot = bodice(sign * (panel ? 2.48f : .653f), .951f);
                                auto top = Vector3{sign * .79f, shoulder + .39f, -.134f};
                                v.Position = Lerp(foot, top, t) +
                                             Vector3{sign * (.11f * arc + .057f * std::sin(a)), .164f * arc,
                                                     side * ((panel ? .173f : .059f) * arc + .027f * std::cos(a))};
                                v.UV = {u, .732f + .069f * t};
                                bind(v);
                            });
            if (sign < 0)
                panels.Tube(12, 28,
                        [&](Vertex &v, float a, float u, int i)
                        {
                            float t = i / 28.f;
                            float arc = std::sin(t * Tau * .5f);
                            auto start = Vector3{sign * .464f, neck - .253f, .669f};
                            auto end = bodice(-sign * .667f, .973f);
                            v.Position = Lerp(start, end, t) + Vector3{.023f * std::sin(a), .043f * std::cos(a),
                                                                      .214f * arc + .032f * std::sin(a)};
                            v.UV = {u, .732f + .069f * t};
                            bind(v);
                        });
            // 斜向腰带错开半层以避免相交处重叠闪烁。
            panels.Tube(16, 44,
                        [&](Vertex &v, float a, float u, int i)
                        {
                            float t = i / 44.f, theta = sign * (t - .47f) * 2.77f;
                            float h = .114f + .52f * t + .133f * std::sin(a);
                            auto p = bodice(theta, h);
                            float d = .127f + .057f * sign + .041f * std::cos(a);
                            v.Position = p + Vector3{d * std::sin(theta), 0, d * std::cos(theta)};
                            v.UV = {u, .82f + .085f * t};
                            bind(v);
                        });
        }
        panels.Tube(12, 16,
                    [&](Vertex &v, float a, float u, int i)
                    {
                        float t = i / 16.f;
                        float r = .016f + .153f * std::sin(t * Tau * .5f);
                        v.Position = {r * std::sin(a), neck - .82f + .53f * t, 1.029f + .78f * r * std::cos(a) - .23f * t};
                        v.UV = {u, .922f + .068f * t};
                        bind(v);
                    });
        auto fabric = Dye(upper, 0);
        if (LengthSquared(fabric) < .019f)
            fabric = {.271f, .271f, .316f};
        auto silver = Lerp(hints.SleeveColor * 2.9f, {.69f, .73f, .806f}, .63f);
        panels.Publish(renderer, rig, "high_collar", 1024, 512,
                       [&](float u, float v)
                       {
                           float weave = 1 + .029f * std::cos(2717 * u + 3315 * v);
                           if (v < .51f)
                           {
                               float x = std::abs(u - .5f), t = 2 * v;
                               float seam = Smooth((.004f - std::abs(x - .123f - .043f * (1 - t))) * 610);
                               float band = Smooth((t - .875f) * 47);
                               float edge = Smooth((t - .964f) * 69);
                               auto dye = fabric * (weave * (1 - .53f * seam) * (.64f + .73f * Smooth(t * 1.62f)));
                               return Lerp(Lerp(dye, silver * .79f, band), fabric * .31f, edge);
                           }
                           if (v < .72f)
                           {
                               float x = std::abs(u - .5f);
                               float dark = Smooth((.047f - x) * 215) * Smooth((v - .54f) * 71);
                               float edge = Smooth((v - .689f) * 61);
                               float pattern = .842f + .052f * std::cos(28 * Tau * u) + .038f * std::sin(37 * v);
                               return Lerp(silver * (pattern * weave), fabric * .49f, std::max(dark, edge));
                           }
                           if (v < .81f)
                               return fabric * (.51f + .17f * std::cos(Tau * u));
                           if (v < .91f)
                               return Lerp(fabric * .49f, silver, .24f + .17f * std::sin(6 * Tau * u + v * 6));
                           return silver * (.89f + .37f * std::cos(6 * Tau * u));
                       });
        renderer.Materials.front()->Floats["IndependentGloss"] = .47f;
        renderer.Materials.front()->Floats["IndependentMetal"] = .31f;
    }

    void BuildSkirt(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &upper, const Parameter &lower,
                    const CostumeHints &hints)
    {
        Garment skirt;
        auto fabric = Product(Lerp(Dye(lower, 0), Dye(upper, 0), .48f), {.70f, .74f, .86f});
        if (std::min({fabric.x, fabric.y, fabric.z}) > .56f)
            fabric = Lerp(fabric, hints.Fabric, .72f * hints.DyeWeight);
        auto trim = Dye(lower, 1);
        auto lining = LengthSquared(hints.Accent) > .01f ? hints.Accent : Lerp(trim, fabric, .42f);
        float hip = rig.Rest[0].y, belt = rig.Rest[1].y + .26f;
        float volume = Smooth(hints.Hem * 1.55f);
        // 明色褶边露出较多的一侧略微上提。只取卡面左右两侧的色块比例。
        float bias = hints.HemBias * volume;
        fabric = Lerp(fabric, Product(fabric, {.61f, .67f, .82f}), volume);
        auto bind = [&](Vertex &v)
        {
            v.Attach(0);
            v.Indices[1] = 1;
            v.Weights[1] = Smooth((v.Position.y - hip - .4f) / 1.6f);
            v.Weights[0] = 1 - v.Weights[1];
        };
        // 内衬和外裙分别建模。上缘固定在腰围，逐层加大褶皱振幅，后片长于前片。
        constexpr int rings = 58;
        for (int layer = 0; layer < (hints.CompactSkirt ? 2 : 3); ++layer)
        {
            skirt.Tube(216, rings,
                       [&](Vertex &v, float a, float u, int i)
                       {
                           float t = 1 - float(i) / rings;
                           float s = std::sin(a), c = std::cos(a);
                           float rear = Smooth((.56f - c) / 1.56f);
                           float sweep = .33f * std::sin(a * 3) + .13f * std::cos(a * 4);
                           float length = 2.69f + .38f * layer + 1.43f * rear + sweep;
                           if (hints.CompactSkirt)
                               length = 3.56f + .19f * layer + .35f * rear + .15f * sweep;
                           float apron = Smooth((c - .26f) * 1.61f);
                           float dip = Smooth((-s - .08f) * 2.8f);
                           length += volume * (.61f - .41f * rear - .083f * layer) +
                                     apron * (volume * .44f + bias * (.69f * dip - .24f));
                           float pleat =
                               std::sin(13 * a + .32f * layer + t * .55f) + .43f * std::cos(21 * a - 1.75f * t);
                           float edge = Smooth((t - .62f) / .38f);
                           float ruffle = edge * (.115f + .03f * layer) * std::sin(26 * a + 4 * t);
                           // 在同一高度比较各层的横截面，防止内衬穿过后腰和裙身。下摆单独展开。
                           float radius = 1.29f - .071f * layer + (2.44f - .125f * layer) * std::pow(t, 1.42f) +
                                          (.067f + .17f * t) * pleat * t + ruffle;
                           float y = belt - length * hints.SkirtScale * t + edge * (.14f * pleat - .28f * s + ruffle);
                           float depth =
                               1.014f - .066f * layer + (1.49f - .095f * layer) * t + .13f * pleat * t + ruffle;
                           float flare = hints.Hem * Smooth((t - .17f) / .83f);
                           // 翻折的衬层向外卷，内层褶数递增。布料分层错开，侧面也有厚度。
                           float roll = volume * Smooth((t - .43f) * 1.82f);
                           float turn = (t - .9f) * 8.8f + .47f * std::sin((12 + 3 * layer) * a + 1.65f * layer);
                           float lip = layer ? std::sin(turn) : .31f * std::sin(4 * a + turn);
                           radius += roll * (.245f + .027f * layer + .225f * lip - .38f * apron - .17f * c);
                           depth += roll * (1.01f + .19f * rear + .31f * lip);
                           y += roll * (.17f * std::cos(turn) + .15f * std::sin(18 * a + 3 * t + layer));
                           y += bias * s * roll * (.49f + .24f * c);
                           float lift = Smooth((.73f - t) / .47f);
                           y += roll * (-.23f * s * s + .063f * c - .11f * sweep);
                           radius += flare * (.57f + .25f * pleat - .25f * lift);
                           depth += flare * (.20f + .24f * rear);
                           y += flare * (.29f * std::sin(5 * a + 1.03f * layer) - .15f * std::cos(3 * a) - .24f * rear);
                           // 自然下垂的手臂落在裙身前侧。收起手腕旁边的两道褶皱，裙边仍然展开。
                           float fold = Smooth(1 - std::abs(c - .60f) * 2.45f) * Smooth((t - .29f) / .45f);
                           radius -= fold * (.26f + .36f * hints.Hem);
                           depth -= fold * (.19f + .34f * hints.Hem);
                           float taper = 1 + (hints.Width - 1) * Smooth(t);
                           radius *= taper;
                           depth *= taper;
                           v.Position = {s * radius + .114f * bias * roll, y, (.45f - .43f * t) + c * depth - rear * .64f * t};
                           v.UV = {u, .28f * layer + .269f * t};
                           bind(v);
                       });
        }
        // 两片外层垂褶从后腰落向裙摆两边。使用独立断面，缓解大幅度移动时内外裙片互穿。
        for (float sign : {-1.f, 1.f})
        {
            if (hints.CompactSkirt)
                break;
            skirt.Tube(
                36, 48,
                [&](Vertex &v, float a, float u, int i)
                {
                    float t = 1 - i / 48.f;
                    float across = std::sin(a);
                    float width = (.39f + (1.2f + .25f * hints.Hem) * Smooth(t * 2)) * std::pow(1 - t, .57f);
                    // 用后片中央开口露出内层，从腰部到膝部逐渐收窄，保留末端的不对称褶角。
                    width *= 1.f - (.032f + .497f * volume) * Smooth((t - .51f) * 4.f);
                    float d = Smooth(t * 1.95f);
                    float wave = .087f * std::sin(6.9f * across + t * 5.3f) + .034f * std::cos(17.6f * across);
                    float bow = .25f * std::sin(t * 8.3f) - hints.Hem * .39f * std::sin(t * 11 + .42f * sign);
                    float point = Smooth((t - .49f) / .51f) * hints.Hem;
                    float fork = std::cos(4.9f * across + .74f * sign);
                    v.Position = {
                        sign * (.53f + (2.72f + hints.Hem * .23f) * d + width * across + bow + .47f * across * point),
                        belt - t * (8.12f + .69f * across + .30f * std::cos(3 * across)) + point * (.31f + .69f * fork),
                        -.59f - 2.45f * d - (1.97f + .64f * hints.Hem) * t + width * .5f * across + wave +
                            .12f * std::cos(a)};
                    // 侧片先从腰后落下，再向外展开。尾端随布宽逐渐收束，避免形成两个圆筒。
                    float train = .5f - .5f * std::cos(t * Tau * .5f);
                    float ripple = std::cos(across * 5.6f + .7f * sign);
                    float spread = .28f * std::sin(5.62f * t) + train * (1.19f + .91f * across);
                    v.Position.x += sign * volume * (spread - d * 1.27f - bow * .23f + .57f * across * t);
                    v.Position.y -= volume * (train * (.84f + .71f * ripple) - t * (.55f + .13f * across));
                    v.Position.z -= volume * (.96f * Smooth(2.f * t) - .18f * train + .42f * ripple * width);
                    // 敞开的外裙从腰后分开，让中间的衬裙显露，褶边沿径向分层。
                    float open = volume * Smooth((t - .08f) * 2.9f);
                    v.Position.x += sign * open * (.47f + .54f * across + .17f * ripple);
                    v.Position.z += open * (.69f + .47f * across);
                    // 后腰外片在中段向内收折，给两侧下摆留出宽度。
                    v.Position.x += sign * open * (1 - t) * (1.1f * across - .36f);
                    v.Position.z += open * std::sin(Tau * t) * (.46f + .18f * across);
                    v.Position.y -= open * t * (.65f + .53f * across);
                    v.Position.x *= 1 + (hints.Width - 1) * d;
                    v.Position.y = belt + (v.Position.y - belt) * hints.SkirtScale;
                    v.Position.z *= 1 + (hints.Width - 1) * d;
                    v.UV = {u, .854f + .054f * t};
                    bind(v);
                });
        }
        skirt.Tube(112, 12,
                   [&](Vertex &v, float a, float u, int i)
                   {
                       float t = i / 12.f;
                       float bevel = .026f * std::cos(2 * Tau * t);
                       v.Position = {std::sin(a) * (1.37f - .16f * t + bevel), belt - .25f + .41f * t,
                                     std::cos(a) * (.984f - .086f * t + bevel) + .45f};
                       v.UV = {u, .92f + .076f * t};
                       bind(v);
                   });
        skirt.Publish(
            renderer, rig, hints.CompactSkirt ? "a_line_skirt" : "layered_skirt", 1024, 768,
            [&](float u, float v)
            {
                if (v >= .848f && v < .913f)
                {
                    float t = std::clamp((v - .854f) / .054f, 0.f, 1.f);
                    auto tone = Lerp(fabric * .84f, hints.SleeveColor * 1.69f, hints.Hem * Smooth(t * 2.3f));
                    float crease = std::abs(std::cos(Tau * u));
                    tone = tone * (1 - volume * (.31f * Smooth((crease - .75f) * 4) + .08f * t));
                    auto end = Lerp(fabric, lining, .16f - .046f * volume);
                    float ridge = .81f + .17f * std::cos(6 * Tau * u + 3 * t);
                    return Lerp(tone, end, Smooth((t - .46f) * 1.9f)) * ridge;
                }
                if (v >= .913f)
                {
                    float f = std::abs(v - .958f) * 2.f;
                    float band = Smooth((f - .05f) * 124) * Smooth((.069f - f) * 164);
                    float stud = Smooth((.009f - f) * 280) * Smooth((std::cos(u * Tau * 26) - .78f) * 6);
                    return Lerp(fabric * .56f, trim, std::max(.82f * stud, .65f * band));
                }
                float t = std::fmod(v, .28f) / .269f;
                float bright = .91f + .061f * std::sin(13 * Tau * u + t) + .026f * std::cos(844 * u + 574 * v);
                float wave = .13f * hints.Hem * (std::sin(8 * Tau * u + .28f) + .61f * std::cos(13 * Tau * u));
                float shadow = .39f + .61f * Smooth((t - .71f + wave) / .25f);
                auto side = v < .28f ? Lerp(fabric, lining, .38f * Smooth((t - .94f) / .06f)) : lining;
                if (hints.Hem > 0)
                {
                    float edge = Smooth((t - .89f + wave) / .07f);
                    side = Lerp(side, Lerp(fabric * .78f, lining * .86f, edge), hints.Hem * (v < .28f ? .83f : .70f));
                    float roll = .43f + .46f * std::sin(t * 22 + wave * 3 + u * Tau * 4);
                    auto folds = Lerp(lining * .13f, lining * 1.27f, Smooth(roll));
                    float scallop = Smooth((t - .86f + .08f * std::cos(u * Tau * 13)) * 7.6f);
                    float facing = Smooth((std::cos(Tau * (u - .5f)) - .12f) * 2);
                    float fold = Smooth((t - .69f) * 5);
                    side = Lerp(side, v < .28f ? Lerp(fabric, folds, scallop * (.38f + .51f * facing)) : folds,
                                volume * fold);
                }
                auto color = side * (bright * (v < .28f ? .94f : shadow)) + Vector3{.02f, .022f, .036f};
                float stitch = Smooth(1 - std::abs(t - .956f) * 112);
                return Lerp(color, trim, stitch * (.43f - .31f * volume));
            });
        renderer.Materials.front()->Floats["IndependentMetal"] = .12f;
        renderer.Materials.front()->Floats["IndependentGloss"] = .39f;
    }

    // 袖口以独立上臂为轴，分内外两层扫掠。衣领和袖口各自绑定，抬臂时不会拉扯躯干。
    void BuildSleeves(NativeSceneRenderer &renderer, const Rig &rig, const CostumeHints &hints)
    {
        Garment sleeves;
        for (int arm : {Rig::LeftArm, Rig::RightArm})
        {
            auto origin = rig.Rest.at(arm);
            auto along = Unit(rig.Rest.at(arm + 1) - origin);
            auto up = Unit(Vector3{0, 1, 0} - along * along.y);
            auto forward = Unit(Cross(along, up));
            float length = std::clamp(std::sqrt(LengthSquared(rig.Rest.at(arm + 1) - origin)), 1.74f, 2.95f);
            // 袖筒收至肘上，褶边从肩下沿手臂向外翻。内侧只允许贴臂的小幅褶皱。
            for (int layer = 0; layer < (hints.Shoulders > 0 ? 3 : 1); ++layer)
                sleeves.Tube(96, 24,
                             [&](Vertex &v, float angle, float u, int i)
                             {
                                 // 腋下仅保留袖筒。两片敞开的褶边沿内侧斜切，避免夹在肩窝和身体之间。
                                 if (layer)
                                     angle *= .698f;
                                 float t = i / 24.f, c = std::cos(angle), s = std::sin(angle);
                                 float wing = hints.Shoulders * Smooth((c + .15f) / 1.12f);
                                 float crease = std::cos(6.f * angle + .81f * t);
                                 float ridge = std::cos(3.f * angle - .57f * t);
                                 float flare = std::sin(Tau * .5f * t);
                                 float inset = Smooth(-c);
                                 float run, rise, depth;
                                 if (!layer)
                                 {
                                     run = length * (.861f - .501f * t) + .048f * crease * flare;
                                     if (hints.Shoulders == 0)
                                         run = length * (.76f - .86f * t) + .055f * crease * flare;
                                     run += inset * (.061f * t - .117f * (1 - t));
                                     float radius = .524f + .128f * t + flare * (.31f + .035f * crease);
                                     if (hints.Shoulders == 0)
                                         radius = .492f + .09f * t + .035f * crease * flare;
                                     rise = radius * (1.f + .211f * wing - (.203f + flare * .195f) * inset);
                                     depth = radius * .991f;
                                 }
                                 else
                                 {
                                     // 外层保持开口。先向上托起，在自由边缘自然回落。
                                     bool upper = layer == 2;
                                     float turn = Smooth(t);
                                     float radius = .555f + .214f * t + .091f * flare;
                                     float extension = (upper ? .573f : .743f) * turn;
                                     run = length * ((upper ? .311f : .447f) + (upper ? .126f : .223f) * t);
                                     run += wing * ((upper ? .46f : .69f) * turn - .13f * flare + .073f * crease);
                                     run -= .095f * wing * std::sin(Tau * t);
                                     run += (.108f * ridge + .036f * crease) * turn;
                                     rise = radius * (1.f - .31f * inset) + wing * (extension + .084f * ridge);
                                     depth = radius + (.234f * wing + .223f + .081f * crease) * turn;
                                     float facing = s * std::copysign(1.f, forward.z);
                                     run += (upper ? .194f : .151f) * facing * turn + .24f * inset;
                                     // 手肘弯起时前臂经过外褶的前缘，按臂长把这段褶边提回肘关节上方。
                                     float elbow = Smooth((run / length - .72f) * 5.2f);
                                     run -= length * .093f * elbow * Smooth((facing + .24f) * 1.37f);
                                 }
                                 run *= hints.SleeveLength * (hints.TaperedCuff ? .79f : 1.f);
                                 v.Position = origin + along * run + up * (rise * c) + forward * (depth * s);
                                 v.UV = {u, (layer + .02f + t * .96f) / 3};
                                 v.Attach(arm);
                             }, !layer);
        }
        sleeves.Publish(renderer, rig, "flared_sleeves", 512, 384,
                        [&](float u, float v)
                        {
                            int layer = int(v * 3);
                            float t = std::clamp((3 * v - layer - .02f) / .96f, 0.f, 1.f);
                            float fold = std::cos(u * Tau * 6 + .81f * t);
                            float edge = Smooth((t - .945f) * 36);
                            float band = Smooth(1 - std::abs(.916f - t) * 89);
                            float seam = Smooth((.12f - t) / .081f);
                            if (!layer)
                                return hints.SleeveColor * (.55f + .071f * fold - .23f * seam);
                            auto silk = hints.SleeveColor * ((layer == 1 ? 1.68f : 1.26f) + .119f * fold);
                            auto piping = hints.SleeveColor * (.394f + .329f * t);
                            return Lerp(silk, piping, std::max(edge, seam)) + hints.SleeveColor * (.43f * band);
                        });
        renderer.Materials.front()->Floats["IndependentGloss"] = .47f;
        renderer.Materials.front()->Floats["IndependentMetal"] = .32f;
    }

    // 缺失的顶饰用两支独立弧形簪和金属扣近似表示。颜色取自同套肩饰，几何体随头部旋转。
    void BuildCrest(NativeSceneRenderer &renderer, const Rig &rig, const CostumeHints &hints, float scale)
    {
        Garment pins;
        const auto origin = rig.Rest.at(Rig::Head);
        for (float side : {-1.f, 1.f})
        {
            auto point = [&](float x, float y, float z)
            {
                return origin + Vector3{side * x, y, z} * scale;
            };
            pins.Tube(24, 32,
                      [&](Vertex &v, float a, float u, int i)
                      {
                          float t = i / 32.f;
                          float edge = .128f * std::pow(1 - t, .86f) + .006f;
                          float x = .598f + .385f * std::sin(3.26f * t) - .009f * t;
                          auto center = point(x, .85f + 1.49f * t, .04f + .14f * t);
                          auto axis = Unit(Vector3{side * (1.255f * std::cos(3.26f * t) - .009f), 1.49f, .14f});
                          auto tangent = Unit(Cross(axis, {0, 0, 1}));
                          v.Position =
                              center + (tangent * std::sin(a) + Cross(tangent, axis) * std::cos(a)) * (edge * scale);
                          v.UV = {u, .70f * t};
                          v.Attach(Rig::Head);
                      });
            for (int band = 0; band < 2; ++band)
                pins.Tube(10, 10,
                          [&](Vertex &v, float a, float u, int i)
                          {
                              float t = i / 10.f;
                              float radius = .132f - .122f * t;
                              float y = 1.f + .223f * band + .228f * t;
                              v.Position =
                                  point(.731f + .398f * t + radius * std::sin(a), y - .40f * radius * std::sin(a),
                                        .144f + .111f * band + radius * std::cos(a));
                              v.UV = {u, .73f + .25f * t};
                              v.Attach(Rig::Head);
                          });
        }
        pins.Publish(renderer, rig, "paired_crest", 256, 256,
                     [&](float u, float v)
                     {
                         auto alloy = hints.SleeveColor * (1.73f + .18f * std::cos(8 * Tau * u));
                         float fluting = .75f + .16f * std::cos(Tau * (6 * u + .8f * v)) + .12f * std::sin(51 * v);
                         return v > .72f ? alloy * (.79f + .29f * std::cos(v * 52))
                                         : Lerp(alloy * .48f, alloy * 1.22f, Smooth(v * 1.34f)) * fluting;
                     });
        renderer.Materials.front()->Floats["IndependentGloss"] = .58f;
        renderer.Materials.front()->Floats["IndependentMetal"] = .37f;
    }

    // 估算成对缎带的主色，在独立头模耳后的弧面上布置花形发簪。
    // 整套预制件的挂点可能远低于头部。将中心限制在发帽内，仍保留卡内的局部旋转和缩放。
    void BuildHairPins(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &accessory,
                       const CostumeHints &hints, float scale)
    {
        Garment pins;
        auto root = rig.Rest.at(Rig::Head);
        auto offset = AccessoryPosition({}, accessory);
        auto mount = root + Vector3{std::clamp(offset.x, -.14f, .14f), std::clamp(offset.y, -.05f, .05f),
                                    std::clamp(offset.z, -.16f, .16f)} * scale;
        for (float side : {-1.f, 1.f})
        {
            auto emit = [&](Vertex &v, Vector3 p, float u, float t)
            {
                p.x *= side;
                v.Position = mount + (AccessoryPosition(p, accessory) - offset) * scale;
                v.Attach(Rig::Head);
                v.UV = {u, t};
            };
            // 环形发扣包住后部发束。环面与两侧花结使用相同的头部骨骼和挂点变换。
            pins.Tube(18, 32,
                      [&](Vertex &v, float a, float u, int i)
                      {
                          float t = i / 32.f;
                          float b = .5f * Tau * t, band = .155f + .009f * std::cos(4 * a);
                          float x = (.404f + band * std::cos(a)) * std::sin(b);
                          float y = 1.766f + (.345f + band * std::cos(a)) * std::cos(b);
                          float z = -.79f + band * std::sin(a) + .13f * std::cos(b);
                          emit(v, {x, y, z}, u, .906f + .064f * t);
                      });
            // 缎带截面随曲线一起转动。带尾的两端保持宽度，沿斜切边收口。
            for (int fold = 0; fold < 3; ++fold)
                pins.Tube(24, 36,
                          [&](Vertex &v, float a, float u, int i)
                          {
                              float t = i / 36.f, bow = std::sin(.5f * Tau * t);
                              float edge = std::sin(a), depth = std::cos(a);
                              float width = fold == 0 ? .123f : (fold == 1 ? .073f : .010f);
                              float roll = edge * width * (.4f + .6f * Smooth(t * 1.87f));
                              float pleat = (fold ? .015f : .037f) * std::sin(3 * a) * bow;
                              float x = .541f + (.433f + .081f * fold) * t + .093f * bow;
                              float y = 1.524f - (.43f + .32f * fold) * t - .122f * t * t;
                              float z = -.427f - (.643f + .18f * fold) * t + .036f * bow;
                              x += (.016f + (fold ? .01f : .097f) * bow) * depth + .695f * roll;
                              y += .81f * roll + pleat;
                              z -= (.62f + .21f * fold) * roll - .032f * depth;
                              float stripe = fold == 1 ? .301f : 0.f;
                              emit(v, {x, y, z}, u, stripe + .27f * t);
                          });
            // 花托和流苏。花瓣从深色的内褶过渡到浅色边缘，金色细圈扣住穗头。
            for (float size : {1.f, .65f})
            {
                auto center = size == 1 ? Vector3{.789f, 1.241f, -.403f} : Vector3{.804f, .947f, -.405f};
                for (int petal = 0; petal < 6; ++petal)
                    pins.Tube(18, 17,
                              [&](Vertex &v, float a, float u, int i)
                              {
                                  float b = Tau * (petal + .24f) / 6.f;
                                  float t = i / 17.f, r = .256f * t;
                                  float arch = std::sqrt(std::max(0.f, 4.f * t * (1 - t)));
                                  float width = arch * (.035f + .092f * t) * std::sin(a);
                                  float curl = arch * .033f * std::cos(a) + .025f * std::sin(Tau * t);
                                  Vector3 p{curl, r * std::cos(b) - width * std::sin(b),
                                            r * std::sin(b) + width * std::cos(b)};
                                  emit(v, center + p * size, u, .6f + .21f * t);
                              });
                pins.Tube(16, 12,
                          [&](Vertex &v, float a, float u, int i)
                          {
                              float t = i / 12.f;
                              float r = .046f * std::sin(t * .5f * Tau);
                              Vector3 p{.049f + .036f * std::cos(t * .5f * Tau), r * std::cos(a), r * std::sin(a)};
                              emit(v, center + p * size, u, .847f + t * .038f);
                          });
                auto cord = size == 1 ? Vector3{.473f, .865f, -.832f} : Vector3{.731f, .8f, -.398f};
                auto knot = size == 1 ? Vector3{.57f, 1.357f, -.466f} : center;
                pins.Tube(12, 12,
                          [&](Vertex &v, float a, float u, int i)
                          {
                              float t = i / 12.f;
                              Vector3 p{.028f * std::cos(a), 0, .028f * std::sin(a) - .066f * std::sin(.5f * Tau * t)};
                              emit(v, Lerp(knot, cord, t) + p * size, u, .922f + .04f * t);
                          });
                pins.Tube(20, 16,
                          [&](Vertex &v, float a, float u, int i)
                          {
                              float t = i / 16.f;
                              float r = .034f * size * (.78f + 1.79f * t + .16f * std::sin(9 * a));
                              Vector3 p{r * std::cos(a), -.257f * size * t, r * std::sin(a) - .025f * t};
                              emit(v, cord + p, u, t < .15f ? .87f : .91f + t * .059f);
                          });
            }
        }
        pins.Publish(renderer, rig, "ribbon_pins", 256, 512,
                     [&](float u, float v)
                     {
                         float pleat = .84f + .27f * std::cos(3 * Tau * u) + .078f * std::cos(43 * Tau * u);
                         auto silk = Vector3{.83f, .82f, .904f};
                         if (v > .897f)
                             return silk * (pleat * (.29f + .33f * std::abs(std::cos(5 * Tau * u))));
                         if (v > .83f)
                             return Vector3{.81f, .707f, .283f} * pleat;
                         if (v > .584f)
                             return silk * (pleat * (.183f + .94f * Smooth(23 * (v - .661f))));
                         float piping = .88f + .117f * std::cos(2 * Tau * u);
                         if (v > .287f)
                             return silk * (piping * (.45f + .428f * Smooth(4 * (v - .32f))));
                         return hints.Ribbon * (pleat * (.37f + .578f * Smooth(v * 4.2f)));
                     });
        renderer.Materials.front()->Floats["IndependentGloss"] = .21f;
        renderer.Materials.front()->Floats["IndependentMetal"] = .29f;
    }

    void BuildHeadpiece(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &accessory, float scale)
    {
        Garment item;
        auto id = accessory.Int("id");
        auto key = accessory.String("parentKey");
        auto center = rig.Rest.at(Rig::Head);
        auto origin = key == "N_Hitai"       ? Vector3{0, .584f, id == 17 ? .806f : 1.03f}
                      : key == "N_Nose"      ? Vector3{0, -.21f, 1.16f}
                      : key == "N_Head_top"  ? Vector3{0, id == 17 ? 1.54f : 1.46f, .13f}
                      : key == "N_Hair_pony" ? Vector3{0, 1.248f, -.121f}
                                             : Vector3{0, .10f, .14f};
        auto emit = [&](Vertex &v, Vector3 p, float u, float t)
        {
            auto local = AccessoryPosition(p, accessory);
            if (key == "N_Head_top" && id == 17)
                local.x *= .88f;
            if (key == "N_Nose")
                local.x *= .62f;
            v.Position = center + (origin + local) * scale;
            v.UV = {u, t};
            v.Attach(Rig::Head);
        };
        const char *name = "pearl";
        if (id == 4)
        {
            name = "headband";
            // 椭圆发箍的内侧藏在耳后，顶端压住头发。两条卷边与中间布带共用一个截面。
            item.Tube(24, 72,
                      [&](Vertex &v, float a, float, int i)
                      {
                          float angle = (i / 72.f - .5f) * 3.28f;
                          float r = .021f * std::cos(a);
                          float w = .099f * std::sin(a);
                          emit(v, {(.854f + r) * std::sin(angle), (1.47f + r) * std::cos(angle) + .145f, .079f + w},
                               i / 72.f, .5f + .49f * std::sin(a));
                      });
        }
        else if (id == 39)
        {
            name = "pointed_ears";
            for (float side : {-1.f, 1.f})
                item.Tube(56, 40,
                          [&](Vertex &v, float a, float u, int i)
                          {
                              // 耳根向内收进发帽，耳尖向外倾斜。耳廓前缘微卷，耳窝内凹。
                              float t = i / 40.f;
                              float s = side * std::sin(a), c = std::cos(a);
                              float tip = 1 - t;
                              float width = .475f * std::pow(tip, .69f);
                              float outer = .965f - .285f * tip * tip - .047f * (1.f - std::sqrt(std::min(1.f, 13.f * tip)));
                              float x = outer + width * (s - 1);
                              float cup = Smooth((c - .38f) * 2.6f) * Smooth((s + .51f) * 3.6f);
                              float z = -.096f + .29f * tip + width * (.65f * c - .82f * s - .31f * cup);
                              float y = -.582f + 1.069f * t + .092f * width * c - .063f * t * t;
                              emit(v, {side * x, y, z}, side > 0 ? u : 1.f - u, t);
                          });
        }
        else if (id == 7)
        {
            name = "hair_ribbon";
            // 发绳固定在一侧的环底。先在带结的局部平面折叠布带，再使用卡内两层移动和缩放。
            auto fold = [&](Vertex &v, float x, float y, float z, float u, float t)
            {
                emit(v, {x - .29f, .5f * y + .8660254f * z, -.8660254f * y + .5f * z}, u, t);
            };
            for (float side : {-1.f, 1.f})
            {
                item.Tube(28, 32,
                          [&](Vertex &v, float a, float u, int i)
                          {
                              float t = i / 32.f;
                              float end = std::sqrt(Smooth((1 - t) * 8.f));
                              float pleat = std::sin(Tau * .5f * t) * std::cos(2 * a);
                              float x = .045f + .666f * t + .067f * t * std::sin(a) * end;
                              float y = .056f * t + (.063f + .195f * t) * std::sin(a) * end;
                              float z = (.062f + .066f * t) * std::cos(a) * end + .066f * pleat + .061f * t * t;
                              fold(v, side * x, y, z, u, t);
                          });
                item.Tube(16, 24,
                          [&](Vertex &v, float a, float u, int i)
                          {
                              float t = i / 24.f;
                              float edge = std::sin(a);
                              float x = .07f + .74f * t + .036f * t * edge;
                              float y = -.254f * t * t + (.042f + .015f * t) * edge;
                              float z = -.063f - .128f * t + .021f * std::cos(a);
                              fold(v, side * x, y, z, u, t);
                          });
            }
            item.Tube(24, 16,
                      [&](Vertex &v, float a, float u, int i)
                      {
                          float t = i / 16.f;
                          float r = .081f * std::sqrt(Smooth(std::min(t, 1 - t) * 7));
                          fold(v, .29f * (t - .5f), r * std::sin(a), .059f + r * std::cos(a), u, t);
                      });
        }
        else if (id == 106)
        {
            name = "snowflake";
            // 六片冰晶均由主枝和两对侧枝构成，两个配饰槽可用各自的角度叠加。
            for (int branch = 0; branch < 6; ++branch)
            {
                float a = Tau * branch / 6;
                Vector3 axis{std::sin(a), std::cos(a), 0}, cross{std::cos(a), -std::sin(a), 0};
                for (int j = -2; j <= 2; ++j)
                    item.Tube(8, 8,
                              [&](Vertex &v, float b, float u, int i)
                              {
                                  float t = i / 8.f;
                                  float along = j == 0 ? t : .14f + .19f * std::abs(j) + .24f * t;
                                  float side = j == 0 ? 0.f : std::copysign(.20f * t, float(j));
                                  float r = (j == 0 ? .061f : .04f) * (1.03f - t * t);
                                  emit(v,
                                       axis * along + cross * (side + r * std::sin(b)) + Vector3{0, 0, r * std::cos(b)},
                                       u, t);
                              });
            }
        }
        else
        {
            bool cone = id == 20;
            if (cone)
                name = "cone";
            item.Tube(32, 20,
                      [&](Vertex &v, float a, float u, int i)
                      {
                          float t = i / 20.f;
                          float b = Tau * .5f * (t - .5f);
                          float size = key == "N_Head_top" ? .39f : key == "N_Hitai" ? .43f : .5f;
                          float r = cone ? .5f * (1 - t) : size * std::cos(b);
                          emit(v, {r * std::sin(a), cone ? t - .5f : size * std::sin(b), r * std::cos(a)}, u, t);
                      });
        }
        auto primary = Color(ItemAt(accessory.Get("colorInfo"), 0).Get("color"));
        auto secondary = Color(ItemAt(accessory.Get("colorInfo"), 1).Get("color"), primary);
        int pixels = id == 39 ? 384 : 96;
        item.Publish(renderer, rig, name, pixels, pixels,
                     [&](float u, float v)
                     {
                         if (id == 7)
                         {
                             float satin = .973f + .071f * std::cos(Tau * 3 * u) + .066f * std::sin(Tau * v);
                             return Vector3{primary.x, primary.y * 1.05f, primary.z} * satin;
                         }
                         if (id == 39)
                         {
                             float x = (u - .5f) * 5.8f;
                             float edging = .685f - .198f * Smooth(v);
                             float cavity = Smooth((x + .31f + .027f * std::sin(231.f * v)) * 16) * Smooth((edging + .49f - x) * 17) *
                                            Smooth((.952f - v) * 22);
                             float strand = v + .37f * x + .06f * std::sin(5.f * v + 2.f * x);
                             float noise = .66f * std::sin(277 * strand + 5 * std::sin(42 * x + 94 * v)) +
                                           .34f * std::sin(631 * strand + 9 * x);
                             float depth = Smooth((.63f - x + .25f * noise) * 1.09f);
                             auto velvet = Vector3{primary.x, primary.y, primary.z} * (1.01f + .022f * noise);
                             auto lining = Vector3{secondary.x, secondary.y, secondary.z};
                             lining = Product(lining, Lerp({1.f, .97f, 1.f}, {.55f, .53f, .64f}, depth));
                             return Lerp(velvet, lining * (.96f + .094f * noise), cavity);
                         }
                         float seam = .71f * Smooth((std::abs(v - .5f) - .41f) * 24);
                         return Lerp(Vector3{primary.x, primary.y, primary.z},
                                     Vector3{secondary.x, secondary.y, secondary.z}, seam) *
                                (.91f + .048f * std::cos(Tau * 23 * u) + .021f * std::sin(Tau * 32 * v));
                     });
        auto &mat = renderer.Materials.front()->Floats;
        auto &finish = ItemAt(accessory.Get("colorInfo"), 0);
        mat["IndependentGloss"] = std::clamp(finish.Float("glossPower", .5f), 0.f, 1.f);
        mat["IndependentMetal"] = std::clamp(finish.Float("metallicPower", .05f), 0.f, 1.f);
    }

    bool PleatedSkirtHidden(std::span<const MaterialEdit> edits)
    {
        // 部分卡关闭两种裙片状态，用内层服装做外观。只关闭其中一个不能推断整条裙子都不可见。
        bool a = true, b = true;
        for (const auto &edit : edits)
            if (edit.Kind == "renderer" && edit.ObjectType == 1 && edit.Slot == 1 && edit.Property.empty())
            {
                if (edit.Name == "o_bot_skirt_sailormini_a")
                    a = edit.Number != 0;
                if (edit.Name == "o_bot_skirt_sailormini_b")
                    b = edit.Number != 0;
            }
        return !a && !b;
    }

    void BuildPleatedSkirt(NativeSceneRenderer &renderer, const Rig &rig,
                           std::shared_ptr<const GpuTextureData> pattern, const Parameter &garment)
    {
        Garment skirt;
        const float waist = rig.Rest[0].y + .73f;
        const float length = 1.70f + .17f * (rig.Rest[0].y - 9.f);
        // 腰头连接十六道连续的折裥。每一道左边都有一条接缝，对应人物卡内裙片图集的分栏。
        skirt.Tube(16 * 16, 36,
                   [&](Vertex &v, float a, float u, int i)
                   {
                       float t = 1 - i / 36.f;
                       float fold = .5f + .5f * std::cos(Tau * 16 * u);
                       float depth = Smooth((t - .15f) * 1.65f) * (.078f - .19f * std::pow(fold, 3.f));
                       float x = std::sin(a), z = std::cos(a);
                       float width = 1.26f + .39f * Smooth(t * 1.31f) + .095f * t;
                       float radius = 1.038f + .25f * Smooth(t * 1.56f) + depth;
                       v.Position = {x * (width + depth), waist - length * t + .066f * x * x + .019f * fold * t,
                                     -.112f + .21f * (1 - t) + z * radius};
                       v.UV = {.059f + .808f * u, .017f + t * .358f};
                       v.Attach(0);
                       v.Weights[1] = .43f * Smooth((.36f - t) * 2.78f);
                       v.Weights[0] -= v.Weights[1];
                       v.Indices[1] = 1;
                   });
        auto fabric = Dye(garment, 0), trim = Dye(garment, 1);
        skirt.Publish(renderer, rig, "pleated_skirt", 1, pattern ? 1 : 512,
                      [&](float, float y)
                      {
                          float band = Smooth((.017f - std::abs(y - .35f)) * 350);
                          return fabric + (trim - fabric) * band;
                      });
        if (pattern)
        {
            renderer.Diffuse = std::move(pattern);
            renderer.Materials.front()->Floats["IndependentMetal"] = .03f;
            renderer.Materials.front()->Floats["IndependentGloss"] = .29f;
        }
    }

    // 贴花图集有大片全透明的留白。只截取当前图案及两像素的过滤边界，
    // 不能把整张高分辨率替换图长期留在渲染器里。
    std::shared_ptr<const GpuTextureData> CutPatch(const GpuTextureData &atlas)
    {
        int w = atlas.Width, h = atlas.Height;
        if (atlas.Format != 4 || w < 1 || h < 1 || w > 8192 || h > 8192 || atlas.Bytes.size() < size_t(w) * h * 4)
            return {};
        int x0 = w, y0 = h, x1 = 0, y1 = 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (atlas.Bytes[(y * w + x) * 4 + 3] > 8)
                {
                    x0 = std::min(x0, x);
                    y0 = std::min(y0, y);
                    x1 = std::max(x1, x + 1);
                    y1 = std::max(y1, y + 1);
                }
        if (x1 <= x0 || y1 <= y0 || x1 - x0 > w * .65f || y1 - y0 > h * .65f ||
            x1 - x0 > 8 * (y1 - y0) || y1 - y0 > 3 * (x1 - x0))
            return {};
        x0 = std::max(0, x0 - 2);
        y0 = std::max(0, y0 - 2);
        auto patch = std::make_shared<GpuTextureData>();
        patch->Width = std::min(w, x1 + 2) - x0;
        patch->Height = std::min(h, y1 + 2) - y0;
        patch->Format = 4;
        patch->Name = "patch";
        patch->Srgb = true;
        patch->WrapU = patch->WrapV = 1;
        size_t stride = patch->Width * 4;
        patch->Bytes.resize(stride * patch->Height);
        for (int y = 0; y < patch->Height; ++y)
            std::memcpy(patch->Bytes.data() + stride * y, atlas.Bytes.data() + 4 * ((y0 + y) * w + x0), stride);
        return patch;
    }

    bool BuildPatch(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &accessory, float headScale,
                    std::shared_ptr<const GpuTextureData> patch)
    {
        if (!patch || patch->Width < 1 || patch->Height < 1)
            return false;
        auto key = accessory.String("parentKey");
        bool knee = key == "N_Knee_L" || key == "N_Knee_R";
        bool head = key == "N_Head_top";
        int bone = knee ? (key.ends_with("_L") ? Rig::RightArm : Rig::LeftArm) + 4 : head ? Rig::Head : 0;
        auto move = AccessoryPosition({}, accessory);
        auto axis = [&](Vector3 v) { return AccessoryPosition(v, accessory) - move; };
        auto x = axis({1, 0, 0}), y = axis({0, 1, 0});
        float scale = head ? headScale : 1.f;
        // 贴片的局部 Z 轴是固定面法线。使用人物卡的两个变换层，翻转图案时仍贴着表面。
        auto n = Unit(axis({0, 0, 1}), {0, 0, 1});
        Vector3 center;
        float width;
        if (head)
        {
            center = Vector3{0, 1.40f, .26f} + move + n * .444f;
            width = .541f;
        }
        else if (knee)
        {
            center = {move.x, move.y + .087f, .047f - move.z};
            width = .59f;
        }
        else
        {
            center = Vector3{0, 1.32f, .48f} + move + n * .384f;
            width = .34f;
        }
        float height = width * float(patch->Height) / patch->Width;
        if (!std::isfinite(height) || height > 2 || height < .04f)
            return false;
        Garment badge;
        badge.Tube(24, 12,
                   [&](Vertex &v, float, float u, int i)
                   {
                       float t = i / 12.f;
                       float dx = (.5f - u) * width;
                       float bend = dx * dx * (knee ? 1.07f : .32f);
                       auto local = center + x * dx + y * ((.5f - t) * height) - n * bend;
                       v.Position = rig.Rest.at(bone) + local * scale;
                       v.UV = {u, t};
                       v.Attach(bone);
                   }, false);
        badge.Publish(renderer, rig, "card_patch", 1, 1, [](float, float) { return Vector3{1, 1, 1}; });
        renderer.Diffuse = std::move(patch);
        auto &material = *renderer.Materials.front();
        material.Colors["_Color"] = Color(ItemAt(accessory.Get("colorInfo"), 0).Get("color"));
        material.Floats["IndependentMetal"] = 0;
        material.Floats["IndependentGloss"] = knee ? .12f : .32f;
        material.Floats["IndependentCutoff"] = .43f;
        return true;
    }

    void BuildArmband(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &accessory)
    {
        int arm = accessory.String("parentKey").ends_with("_R") ? Rig::LeftArm : Rig::RightArm;
        auto upper = rig.Rest.at(arm + 1) - rig.Rest.at(arm);
        auto center = rig.Rest[arm] + upper * .48f;
        auto down = Unit(upper, {0, -1, 0});
        auto outside = Unit(Cross({0, 0, 1}, down), {1, 0, 0});
        auto front = Cross(down, outside);
        Garment band;
        band.Tube(64, 16,
                  [&](Vertex &v, float a, float u, int i)
                  {
                      float t = i / 16.f;
                      float edge = std::abs(t - .5f);
                      float r = .014f * Smooth((edge - .32f) * 9) - .041f * Smooth((edge - .43f) * 15);
                      auto local = AccessoryPosition({(.475f + r) * std::sin(a), .71f * (.5f - t),
                                                      (.568f + r) * std::cos(a)}, accessory);
                      v.Position = center + outside * local.x - down * local.y + front * local.z;
                      v.UV = {u, t};
                      v.Attach(arm);
                  });
        auto tint = Color(ItemAt(accessory.Get("colorInfo"), 0).Get("color"));
        band.Publish(renderer, rig, "armband", 256, 96,
                     [&](float u, float v)
                     {
                         float thread = .068f * std::cos(Tau * (53 * u + 47 * v));
                         float edge = Smooth((std::abs(v - .5f) - .36f) * 27);
                         return Vector3{tint.x, tint.y * .72f, tint.z * .74f} * (.96f + thread - .31f * edge);
                     });
        renderer.Materials.front()->Floats["IndependentMetal"] = .17f;
        renderer.Materials.front()->Floats["IndependentGloss"] = .54f;
    }

    void BuildShoulderBag(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &accessory)
    {
        // 软包以肩线和腰线共同定高，背带固定在肩头，包身随躯干弯曲。
        float side = accessory.String("parentKey").ends_with("_L") ? -1.f : 1.f;
        auto shoulder = rig.Rest.at(side < 0 ? Rig::RightArm : Rig::LeftArm);
        float height = std::clamp(shoulder.y - rig.Rest[0].y, 3.5f, 5.6f);
        Garment bag;
        bag.Tube(56, 72,
                 [&](Vertex &v, float a, float u, int i)
                 {
                     float t = i / 72.f;
                     float edge = std::max(0.f, std::abs(t - .5f) - .424f) / .076f;
                     float radius = std::sqrt(std::max(.0001f, 1 - edge * edge));
                     if (i == 0 || i == 72)
                         radius = .001f;
                     float sx = std::sin(a), sz = std::cos(a);
                     auto corner = [](float x) { return std::copysign(std::pow(std::abs(x), .45f), x); };
                     float x = .61f * corner(sx) * radius, y = (.5f - t) * height * .67f;
                     float z = .46f * corner(sz) * radius;
                     auto local = AccessoryPosition({x, y * .85f + z * .53f, z * .85f - y * .53f}, accessory);
                     v.Position = {side * (.35f + .91f * t) + local.x, shoulder.y - height * .446f + local.y,
                                   shoulder.z - 1.52f + local.z};
                     v.UV = {u, t};
                     v.Attach(2);
                     v.Weights[1] = Smooth((t - .33f) * 1.48f);
                     v.Indices[1] = 1;
                     v.Weights[0] -= v.Weights[1];
                 });
        bag.Tube(16, 48,
                 [&](Vertex &v, float a, float u, int i)
                 {
                     float t = i / 48.f;
                     auto local = AccessoryPosition({.117f * std::cos(a), .033f * std::sin(a), 0}, accessory);
                     v.Position = shoulder + local + Vector3{side * (-.13f - .45f * t),
                                                           .43f - 4.2f * (t - .41f) * (t - .41f),
                                                           .85f - 2.97f * t};
                     v.UV = {u, .97f};
                     v.Attach(2);
                 });
        auto color = [&](int i)
        {
            auto c = Color(ItemAt(accessory.Get("colorInfo"), i).Get("color"));
            return Product({c.x, c.y, c.z}, {.64f, .63f, .72f});
        };
        auto canvas = color(0), tape = color(1);
        bag.Publish(renderer, rig, "shoulder_bag", 512, 512,
                    [&](float u, float t)
                    {
                        float grain = .036f * std::cos((u * 192 + t * 183) * Tau);
                        float rib = std::min(std::abs(t - .265f), std::abs(t - .67f));
                        float trim = std::abs(std::sin(Tau * (2 * u + .125f)));
                        return Lerp(canvas * (.82f + grain - .17f * Smooth((.12f - trim) * 11)), tape,
                                    Smooth((.039f - rib) * 135.f));
                    });
        renderer.Materials.front()->Floats["IndependentMetal"] = .074f;
        renderer.Materials.front()->Floats["IndependentGloss"] = .16f;
    }

    void BuildVisor(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &accessory, float scale)
    {
        Garment cap;
        auto attach = [&](Vertex &v, Vector3 local, Vector2 uv)
        {
            v.Position = rig.Rest.at(Rig::Head) + AccessoryPosition(local, accessory) * scale;
            v.UV = uv;
            v.Attach(Rig::Head);
        };
        // 空顶帽带沿太阳穴逐渐收窄。帽檐用有厚度的弧形截面，从左右额角展开。
        cap.Tube(120, 31,
                 [&](Vertex &v, float a, float u, int i)
                 {
                     float t = std::min(i / 29.f, 1.f);
                     float r = 1.075f - .112f * (1 - t) * (1 - t);
                     if (i == 0)
                         r -= .079f;
                     if (i >= 30)
                         r -= i == 30 ? .008f : .069f;
                     float x = .865f * std::sin(a) * r;
                     float z = 1.054f * std::cos(a) * r;
                     float y = .34f + (.29f + .20f * std::cos(a)) * (1 - t) + .214f * z - .080f * x * x;
                     attach(v, {x, y, z}, {u, .69f * i / 31.f});
                 });
        cap.Tube(48, 64,
                 [&](Vertex &v, float a, float u, int i)
                 {
                     float s = (i - 32) / 32.f;
                     float edge = std::sqrt(std::max(.0001f, 1 - s * s));
                     float z = 1.139f - .574f * s * s - .472f * edge * std::sin(a);
                     float y = .613f - .38f * s * s - .012f * (z - 1) + .035f * edge * std::cos(a);
                     attach(v, {.858f * s, y, z}, {u, .73f + .25f * i / 64.f});
                 });
        auto fabric = Color(ItemAt(accessory.Get("colorInfo"), 0).Get("color"), {.30f, .22f, .21f, 1});
        auto trim = Color(ItemAt(accessory.Get("colorInfo"), 1).Get("color"), {.82f, .82f, .82f, 1});
        cap.Publish(renderer, rig, "sports_visor", 512, 384,
                    [&](float u, float v)
                    {
                        auto c = Vector3{fabric.x, fabric.y, fabric.z};
                        if (v > .70f)
                        {
                            float band = std::abs(std::cos(Tau * u));
                            if (band < .31f)
                                c = Vector3{trim.x, trim.y, trim.z} * .89f;
                            else if (band < .48f)
                                c = c * .58f;
                        }
                        else
                        {
                            float panel = std::abs(std::abs(u - .5f) - .119f);
                            c = c * (.83f + .17f * Smooth(panel * 39.f));
                            if (v < .018f || panel < .004f)
                                c = Vector3{trim.x, trim.y, trim.z} * .86f;
                            if (std::abs(v - .61f) < .006f)
                                c = c * (1.13f + .11f * std::cos(Tau * 124 * u));
                        }
                        return c * (1 + .029f * std::sin(Tau * (u * 153 + v * 218)));
                    });
        renderer.Materials.front()->Floats["IndependentGloss"] = .16f;
    }

    // 高跟靴的筒口落在小腿上，穿鞋时身体抬高，筒长相应减小。遮挡使用相同的偏移量。
    int ChooseFootwear(const CostumeHints &hints, bool longPants, bool hosiery, bool coordinated, float contrast)
    {
        // 同包只能说明可能配套。已有袜层时还要有独立鞋面分色，避免把袜筒当靴筒。
        if (!longPants && hints.LowerLegs && hints.BootCuff && hints.ContinuousShaft && !hints.AnkleTrim &&
            (!hosiery || (coordinated && contrast > 1.1f)))
            return 4;
        if (hosiery && (coordinated || hints.AnkleTrim))
            return 1;
        return contrast > 1.1f && !longPants ? 3 : contrast > .42f ? 2 : 1;
    }

    // 足弓的倾角有限。前掌随鞋面下压，多出的高度由底台承担，踝口始终和腿部相接。
    Vector3 FitPlatform(Vector3 p, float rise, bool leather)
    {
        if (rise == 0)
            return p;
        float sole = Smooth((.38f - p.y) / .23f);
        float arch = Smooth((p.z - .18f) / 1.05f) * Smooth((1.08f - p.y) / .62f);
        float pitch = std::clamp(rise, -.15f, leather ? .63f : .36f);
        p.y -= std::lerp(pitch * arch, rise, sole);
        p.z -= arch * pitch * .16f;
        return p;
    }

    float BootHeightOffset(float rise)
    {
        return std::clamp((rise - .42f) * .92f, 0.f, .55f);
    }

    // 清单中的鞋跟参数与鞋模分开保存。缺少鞋模时，让自制鞋底与卡片给出的抬升量一致。
    void BuildBoots(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &shoe, float rise,
                    std::span<const Vector3> points, std::span<const Corner> body, bool sneakers)
    {
        Garment boots;
        float height = sneakers ? 0.f : BootHeightOffset(rise);

        struct Ring
        {
            float Y, Width, Back, Front, UV;
        };

        constexpr Ring contour[]{{.025f, .006f, .91f, .92f, 0},        {.025f, .431f, -.23f, 1.66f, .027f},
                                 {.081f, .448f, -.24f, 1.71f, .068f},  {.155f, .452f, -.23f, 1.73f, .095f},
                                 {.18f, .439f, -.21f, 1.72f, .102f},   {.192f, .433f, -.20f, 1.68f, .107f},
                                 {.31f, .425f, -.19f, 1.59f, .138f},   {.407f, .389f, -.19f, 1.47f, .161f},
                                 {.48f, .36f, -.18f, 1.16f, .183f},    {.62f, .333f, -.17f, .86f, .206f},
                                 {.8f, .31f, -.164f, .671f, .243f},    {1.02f, .299f, -.17f, .572f, .295f},
                                 {1.19f, .288f, -.17f, .54f, .333f},   {1.26f, .319f, -.192f, .56f, .356f},
                                 {1.32f, .322f, -.197f, .558f, .385f}, {1.39f, .30f, -.198f, .529f, .399f},
                                 {1.68f, .314f, -.223f, .49f, .462f},  {2.18f, .436f, -.366f, .506f, .567f},
                                 {2.68f, .499f, -.476f, .561f, .68f},  {3.06f, .553f, -.532f, .576f, .769f},
                                 {3.31f, .568f, -.553f, .596f, .826f}, {3.36f, .60f, -.59f, .624f, .853f},
                                 {3.46f, .616f, -.601f, .634f, .90f},  {3.48f, .616f, -.605f, .637f, .915f},
                                 {3.49f, .482f, -.465f, .495f, .948f}, {3.32f, .464f, -.44f, .47f, .972f}};
        for (int foot : {10, 16})
        {
            auto ankle = rig.Rest.at(foot), knee = rig.Rest.at(foot - 1);
            int leg = foot - 1;
            // 靴筒跟随小腿实际截面，保留鞋口翻边。只采样身体网格，不读取骨架的辅助点。
            std::array<Ring, std::size(contour)> fitted;
            std::array<float, std::size(contour)> axis;
            for (int i = 0; i < int(std::size(contour)); ++i)
            {
                auto &r = fitted[i] = contour[i];
                r.Y -= height * Smooth((r.Y - .87f) / 2.16f);
                float y = r.Y + Smooth((r.Y - .83f) / 2.41f) * (knee.y - 4.76f) * .65f;
                axis[i] =
                    std::lerp(ankle.x, knee.x, std::clamp((y - ankle.y) / std::max(.5f, knee.y - ankle.y), 0.f, 1.f));
                if (y < 1.3f)
                    continue;
                float lo = 10, hi = -10, front = -10, back = 10;
                for (auto &c : body)
                {
                    auto p = points[c.Index];
                    if (p.x * ankle.x <= 0 || std::abs(p.y - y) > .235f)
                        continue;
                    lo = std::min(lo, p.x);
                    hi = std::max(hi, p.x);
                    back = std::min(back, p.z);
                    front = std::max(front, p.z);
                }
                if (hi < lo)
                    continue;
                float trim = i >= 24 ? -.038f : i >= 21 ? .135f : .083f;
                float w = Smooth((y - 1.3f) / .76f);
                axis[i] = std::lerp(axis[i], .5f * (hi + lo), w);
                r.Width = std::lerp(r.Width, .5f * (hi - lo) + trim, w);
                r.Front = std::lerp(r.Front, front + trim, w);
                r.Back = std::lerp(r.Back, back - trim, w);
            }
            if (sneakers)
            {
                // 运动鞋采用同一只脚的足弓和楦头。鞋口在踝部收进，跟腱处留一段缺口。
                fitted[12] = {1.065f, .325f, -.20f, .60f, .32f};
                fitted[13] = {1.14f, .354f, -.219f, .612f, .353f};
                fitted[14] = {1.21f, .345f, -.22f, .60f, .37f};
                fitted[15] = {1.22f, .257f, -.138f, .46f, .389f};
                fitted[16] = {1.08f, .228f, -.131f, .46f, .399f};
            }
            boots.Tube(56, sneakers ? 16 : int(std::size(contour)) - 1,
                       [&](Vertex &v, float a, float u, int i)
                       {
                           auto &r = fitted[i];
                           float sx = std::sin(a), cz = std::cos(a);
                           float calf = Smooth((r.Y - .83f) / 2.41f);
                           float z = std::lerp(r.Back, r.Front, .5f + .5f * cz);
                           float toe = Smooth((z - .3f) / .84f) * Smooth((1.23f - r.Y) / .77f);
                           float trim = Smooth((r.Y + height - 3.18f) / .23f);
                           float y =
                               r.Y + calf * (knee.y - 4.76f) * .65f + trim * .18f * std::pow(std::max(cz, .0f), 6.f);
                           if (sneakers)
                           {
                               y += .086f * Smooth((r.Y - .85f) * 3.f) * cz;
                               z += toe * .13f;
                           }
                           float pitch = std::clamp(rise, 0.f, 1.05f);
                           v.Position = {axis[i] + sx * r.Width - std::copysign(toe * .059f, ankle.x), y, z};
                           if (sneakers)
                               v.Position = FitPlatform(v.Position, rise, false);
                           else
                           {
                               v.Position.y -= pitch * toe + (rise - pitch) * Smooth((.31f - y) / .15f);
                               v.Position.z -= pitch * .31f * toe;
                           }
                           v.UV = {u, r.UV};
                           v.Attach(foot);
                           v.Indices[1] = float(leg);
                           v.Weights[1] = Smooth((r.Y - .47f) / .73f);
                           v.Weights[0] = 1 - v.Weights[1];
                       });
            if (sneakers)
                continue;
            boots.Tube(32, 6,
                       [&](Vertex &v, float a, float u, int i)
                       {
                           constexpr float width[]{.01f, .168f, .172f, .133f, .199f, .306f, .316f};
                           constexpr float y[]{0, .0f, .09f, .22f, .76f, .94f, 1.03f};
                           auto h = std::lerp(-rise + .023f, .13f, y[i]);
                           v.Position = {ankle.x + width[i] * std::sin(a), h, .157f + width[i] * std::cos(a)};
                           v.UV = {u, .021f + .068f * y[i]};
                           v.Attach(foot);
                       });
        }
        auto dye = Dye(shoe, 0), trim = Dye(shoe, 1);
        if (sneakers)
        {
            boots.Publish(renderer, rig, "high_tops", 512, 1024,
                          [&](float u, float v)
                          {
                              float x = std::abs(u - .5f);
                              float grain = .045f * std::cos(Tau * (87 * u + 322 * v));
                              auto canvas = Product(trim, trim) * (.88f + grain);
                              if (v < .104f || v > .345f)
                                  return canvas * (.88f - .29f * Smooth((.059f - v) * 155));
                              auto upper = x < .398f ? dye * (.81f + grain) : canvas;
                              float line = std::min(std::abs(v - .133f), std::abs(v - .165f - x * .35f));
                              if (line < .011f || x > .446f)
                                  upper = canvas;
                              if (x < .113f && v > .149f && v < .326f)
                              {
                                  float crossing = std::min(std::abs(std::sin(Tau * (v * 15.5f + x * 2.1f))),
                                                            std::abs(std::sin(Tau * (v * 15.5f - x * 2.1f))));
                                  float laces = Smooth((.29f - crossing) * 13.f);
                                  upper = Lerp(upper * .89f, canvas * .84f, laces);
                              }
                              return upper;
                          });
            renderer.Materials.front()->Floats["IndependentMetal"] = .035f;
            renderer.Materials.front()->Floats["IndependentGloss"] = .36f;
            return;
        }
        boots.Publish(renderer, rig, "heeled_boots", 512, 512,
                      [&](float u, float v)
                      {
                          float grain = .016f * std::cos(872 * u + 14 * std::sin(567 * v));
                          float seams = std::max(0.f, 1 - 195 * std::abs(std::abs(u - .5f) - .203f));
                          float stitch = std::max(0.f, std::cos(415 * v)) * seams;
                          auto leather = Product(dye, {.61f, .74f, .98f}) * (.61f + grain - .29f * seams) +
                                      Vector3{.008f, .019f, .033f};
                          if (v < .1f || v > .928f)
                              leather = leather * .48f;
                          float band = std::min({std::abs(v - .1f), std::abs(v - .36f), std::abs(v - .911f)});
                          return Lerp(leather, trim, .15f * stitch + .33f * Smooth(1 - 204.f * band));
                      });
    }
}
