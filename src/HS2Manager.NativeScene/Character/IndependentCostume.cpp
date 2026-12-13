#include "Character/IndependentCostume.h"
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

        struct Garment
        {
            std::vector<Vertex> Vertices;
            std::vector<unsigned> Triangles;

            template <class Sample> void Tube(int sides, int rings, Sample sample)
            {
                for (int i = 0; i <= rings; ++i)
                {
                    unsigned start = unsigned(Vertices.size());
                    for (int j = 0; j <= sides; ++j)
                    {
                        auto &v = Vertices.emplace_back();
                        float u = float(j) / sides;
                        sample(v, Tau * (u - .5f), u, i);
                        if (!i || !j)
                            continue;
                        auto d = start + j, c = d - 1, b = d - sides - 1, a = b - 1;
                        Triangles.insert(Triangles.end(), {a, b, c, b, d, c});
                        auto n = Cross(Vertices[b].Position - Vertices[a].Position,
                                       Vertices[c].Position - Vertices[a].Position);
                        auto m = Cross(Vertices[d].Position - Vertices[b].Position,
                                       Vertices[c].Position - Vertices[b].Position);
                        Vertices[a].Normal += n;
                        Vertices[b].Normal += n + m;
                        Vertices[c].Normal += n + m;
                        Vertices[d].Normal += m;
                    }
                }
                auto first = Vertices.size() - size_t(sides + 1) * (rings + 1);
                for (int i = 0; i <= rings; ++i)
                {
                    auto row = first + i * (sides + 1);
                    auto &a = Vertices[row], &b = Vertices[row + sides];
                    a.Normal += b.Normal;
                    b.Normal = a.Normal;
                }
            }

            template <class Pattern>
            void Publish(NativeSceneRenderer &renderer, const Rig &rig, const std::string &name, int width, int height,
                         Pattern pattern)
            {
                for (auto &v : Vertices)
                {
                    v.Normal = Unit(v.Normal, {0, 0, 1});
                    auto t = Unit(Cross({0, 1, 0}, v.Normal), {1, 0, 0});
                    v.Tangent = {t.x, t.y, t.z, 1};
                }
                auto mesh = renderer.Mesh = std::make_shared<GpuMeshData>();
                mesh->Name = name;
                mesh->IndexSize = 4;
                mesh->IndexBytes.resize(Triangles.size() * sizeof(unsigned));
                std::memcpy(mesh->IndexBytes.data(), Triangles.data(), mesh->IndexBytes.size());
                mesh->Submeshes = {{0, int(Triangles.size())}};
                rig.SetMesh(renderer, Vertices);
                mesh->Validate();
                auto image = std::make_shared<GpuTextureData>();
                image->Width = width;
                image->Height = height;
                image->Format = 4;
                image->Name = name;
                image->WrapV = 1;
                image->Bytes.resize(width * height * 4);
                for (int y = 0; y < height; ++y)
                    for (int x = 0; x < width; ++x)
                    {
                        auto color = pattern((x + .5f) / width, (y + .5f) / height);
                        auto p = image->Bytes.data() + 4 * (y * width + x);
                        auto channel = [](float v)
                        {
                            return uint8_t(std::clamp(v, 0.f, 1.f) * 255 + .5f);
                        };
                        p[0] = channel(color.x);
                        p[1] = channel(color.y);
                        p[2] = channel(color.z);
                        p[3] = 255;
                    }
                renderer.Diffuse = image;
                auto mat = std::make_shared<GpuMaterialData>();
                mat->Name = name;
                mat->Colors["_Color"] = {1, 1, 1, 1};
                renderer.Materials.push_back(mat);
            }
        };

        Vector3 Dye(const Parameter &garment, int index)
        {
            auto c = Color(ItemAt(garment.Get("colorInfo"), index).Get("baseColor"));
            return {c.x, c.y, c.z};
        }

    }

    // 只提取统计量。平举双臂、纯色背景的正面卡还可估算裙摆和袖口尺寸，其余卡只取点缀色。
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
        if (span >= 12 && noise < 15 && arm >= 14 && arm <= 29 && paired(arm, 32, 46) > 8 &&
            paired(arm + 14, 12, 29) <= 2)
        {
            int hem = 0, shoulders = 0;
            for (int y = arm + 24; y < arm + 58; ++y)
                hem = std::max(hem, paired(y, 6, 26));
            Vector3 sum{};
            int count = 0;
            for (int y = arm - 12; y < arm - 3; ++y)
            {
                shoulders += paired(y, 21, 38);
                for (int x = 21; x < 38; ++x)
                    if (foreground(x, y) && foreground(W - 1 - x, y))
                    {
                        sum += pixel(x, y) + pixel(W - 1 - x, y);
                        count += 2;
                    }
            }
            hints.Hem = Smooth((hem - 6.f) / 10.f);
            if (shoulders >= 16)
            {
                hints.Shoulders = Smooth((shoulders - 10.f) / 21.f);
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

    void BuildSkirt(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &upper, const Parameter &lower,
                    const CostumeHints &hints)
    {
        Garment skirt;
        auto fabric = Product(Lerp(Dye(lower, 0), Dye(upper, 0), .48f), {.70f, .74f, .86f});
        auto trim = Dye(lower, 1);
        auto lining = LengthSquared(hints.Accent) > .01f ? hints.Accent : Lerp(trim, fabric, .42f);
        float hip = rig.Rest[0].y, belt = rig.Rest[1].y + .26f;
        auto bind = [&](Vertex &v)
        {
            v.Attach(0);
            v.Indices[1] = 1;
            v.Weights[1] = Smooth((v.Position.y - hip - .4f) / 1.6f);
            v.Weights[0] = 1 - v.Weights[1];
        };
        // 内衬和外裙分别建模。上缘固定在腰围，逐层加大褶皱振幅，后片长于前片。
        constexpr int rings = 58;
        for (int layer = 0; layer < 3; ++layer)
        {
            skirt.Tube(216, rings,
                       [&](Vertex &v, float a, float u, int i)
                       {
                           float t = 1 - float(i) / rings;
                           float s = std::sin(a), c = std::cos(a);
                           float rear = Smooth((.56f - c) / 1.56f);
                           float sweep = .33f * std::sin(a * 3) + .13f * std::cos(a * 4);
                           float length = 2.69f + .38f * layer + 1.43f * rear + sweep;
                           float pleat =
                               std::sin(13 * a + .32f * layer + t * .55f) + .43f * std::cos(21 * a - 1.75f * t);
                           float edge = Smooth((t - .62f) / .38f);
                           float ruffle = edge * (.115f + .03f * layer) * std::sin(26 * a + 4 * t);
                           // 在同一高度比较各层的横截面，防止内衬穿过后腰和裙身。下摆单独展开。
                           float radius = 1.29f - .071f * layer + (2.44f - .125f * layer) * std::pow(t, 1.42f) +
                                          (.067f + .17f * t) * pleat * t + ruffle;
                           float y = belt - length * t + edge * (.14f * pleat - .28f * s + ruffle);
                           float depth =
                               1.014f - .066f * layer + (1.49f - .095f * layer) * t + .13f * pleat * t + ruffle;
                           float flare = hints.Hem * Smooth((t - .17f) / .83f);
                           float lift = Smooth((.73f - t) / .47f);
                           radius += flare * (.57f + .25f * pleat - .25f * lift);
                           depth += flare * (.20f + .24f * rear);
                           y += flare * (.54f * std::sin(5 * a + 1.03f * layer) - .15f * std::cos(3 * a) - .24f * rear);
                           // 自然下垂的手臂落在裙身前侧。收起手腕旁边的两道褶皱，裙边仍然展开。
                           float fold = Smooth(1 - std::abs(c - .60f) * 2.45f) * Smooth((t - .29f) / .45f);
                           radius -= fold * (.26f + .36f * hints.Hem);
                           depth -= fold * (.19f + .34f * hints.Hem);
                           v.Position = {s * radius, y, (.45f - .43f * t) + c * depth - rear * .64f * t};
                           v.UV = {u, .28f * layer + .269f * t};
                           bind(v);
                       });
        }
        // 两片外层垂褶从后腰落向裙摆两边。使用独立断面，缓解大幅度移动时内外裙片互穿。
        for (float sign : {-1.f, 1.f})
            skirt.Tube(
                36, 48,
                [&](Vertex &v, float a, float u, int i)
                {
                    float t = 1 - i / 48.f;
                    float across = std::sin(a);
                    float width = (.39f + (1.2f + .25f * hints.Hem) * Smooth(t * 2)) * std::pow(1 - t, .57f);
                    float d = Smooth(t * 1.95f);
                    float wave = .087f * std::sin(6.9f * across + t * 5.3f) + .034f * std::cos(17.6f * across);
                    float bow = .25f * std::sin(t * 8.3f) - hints.Hem * .39f * std::sin(t * 11 + .42f * sign);
                    float point = Smooth((t - .49f) / .51f) * hints.Hem;
                    float fork = std::cos(4.9f * across + .74f * sign);
                    v.Position = {
                        sign * (.53f + (2.71f + hints.Hem * .23f) * d + width * across + bow + .48f * across * point),
                        belt - t * (8.12f + .69f * across + .30f * std::cos(3 * across)) + point * (.31f + .69f * fork),
                        -.59f - 2.45f * d - (1.97f + .64f * hints.Hem) * t + width * .5f * across + wave +
                            .12f * std::cos(a)};
                    v.UV = {u, .854f + .054f * t};
                    bind(v);
                });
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
            renderer, rig, "layered_skirt", 1024, 768,
            [&](float u, float v)
            {
                if (v >= .848f && v < .913f)
                {
                    float t = std::clamp((v - .854f) / .054f, 0.f, 1.f);
                    auto tone = Lerp(fabric * .84f, hints.SleeveColor * 1.87f, hints.Hem * Smooth(t * 2.3f));
                    auto end = Lerp(fabric, lining, .16f);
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
                }
                auto color = side * (bright * (v < .28f ? .94f : shadow)) + Vector3{.02f, .022f, .036f};
                float stitch = Smooth(1 - std::abs(t - .956f) * 112);
                return Lerp(color, trim, stitch * .43f);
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
            for (int layer = 0; layer < 2; ++layer)
                sleeves.Tube(96, 23,
                             [&](Vertex &v, float angle, float u, int i)
                             {
                                 float t = i / 23.f;
                                 float c = std::cos(angle), s = std::sin(angle);
                                 float wing = hints.Shoulders * Smooth((c + .13f) / 1.13f);
                                 float edge = Smooth((t - .19f) / .81f);
                                 float ridge = std::pow(std::abs(std::cos(4 * angle)), 6.f);
                                 float bend = std::sin(Tau * .5f * t);
                                 float run = 1.58f + .24f * layer - 1.13f * t + edge * (.77f - .51f * layer) * wing -
                                             .39f * wing * bend;
                                 float radius =
                                     .45f + .23f * edge + (1.03f - layer * .32f) * wing * edge + .053f * ridge;
                                 radius += bend * (.16f + .26f * wing * layer);
                                 v.Position = origin + along * run + up * (radius * c) + forward * (radius * s);
                                 v.UV = {u, (layer + t * .975f) * .5f};
                                 v.Attach(arm);
                             });
        }
        sleeves.Publish(renderer, rig, "flared_sleeves", 512, 256,
                        [&](float u, float v)
                        {
                            float t = std::fmod(v, .5f) / .4875f;
                            float seam = Smooth((t - .83f) / .12f) + Smooth((.2f - t) / .1f);
                            float fold = std::cos(u * Tau * 4 + t);
                            auto shade = hints.SleeveColor * ((v < .5f ? 2.89f : 1.37f) + .24f * fold);
                            return Lerp(shade, hints.SleeveColor * .32f, seam);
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
                          float edge = .177f * std::pow(1 - t, .80f) + .005f;
                          float x = .56f + .26f * std::sin(2.95f * t) + .08f * t;
                          auto center = point(x, .94f + 1.13f * t, -.04f + .24f * t);
                          auto axis = Unit(Vector3{side * (.767f * std::cos(2.95f * t) + .08f), 1.13f, .24f});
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
                              float radius = .20f - .19f * t;
                              float y = .98f + .28f * band + .28f * t;
                              v.Position =
                                  point(.67f + .34f * t + radius * std::sin(a), y - .40f * radius * std::sin(a),
                                        .011f + .025f * band + radius * std::cos(a));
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

    void BuildPleatedSkirt(NativeSceneRenderer &renderer, const Rig &rig, std::shared_ptr<const GpuTextureData> pattern)
    {
        Garment skirt;
        const float waist = rig.Rest[0].y + .71f;
        const float length = 1.76f + .17f * (rig.Rest[0].y - 9.f);
        // 腰头连接十六道连续的折裥。每一道左边都有一条接缝，对应人物卡内裙片图集的分栏。
        skirt.Tube(16 * 16, 36,
                   [&](Vertex &v, float a, float u, int i)
                   {
                       float t = 1 - i / 36.f;
                       float fold = .5f + .5f * std::cos(Tau * 16 * u);
                       float depth = Smooth((t - .15f) * 1.65f) * (.078f - .19f * std::pow(fold, 3.f));
                       float x = std::sin(a), z = std::cos(a);
                       float width = 1.34f + .31f * Smooth(t * 1.31f) + .095f * t;
                       float radius = 1.038f + .25f * Smooth(t * 1.56f) + depth;
                       v.Position = {x * (width + depth), waist - length * t + .066f * x * x + .019f * fold * t,
                                     -.112f + .21f * (1 - t) + z * radius};
                       v.UV = {.059f + .808f * u, .017f + t * .358f};
                       v.Attach(0);
                       v.Weights[1] = .43f * Smooth((.36f - t) * 2.78f);
                       v.Weights[0] -= v.Weights[1];
                       v.Indices[1] = 1;
                   });
        skirt.Publish(renderer, rig, "pleated_skirt", 1, 1,
                      [](float, float)
                      {
                          return Vector3{1, 1, 1};
                      });
        renderer.Diffuse = std::move(pattern);
        renderer.Materials.front()->Floats["IndependentMetal"] = .03f;
        renderer.Materials.front()->Floats["IndependentGloss"] = .29f;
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
                     float y = .32f + (.29f + .20f * std::cos(a)) * (1 - t) + .155f * z - .044f * x * x;
                     attach(v, {x, y, z}, {u, .69f * i / 31.f});
                 });
        cap.Tube(48, 64,
                 [&](Vertex &v, float a, float u, int i)
                 {
                     float s = (i - 32) / 32.f;
                     float edge = std::sqrt(std::max(.0001f, 1 - s * s));
                     float z = 1.139f - .574f * s * s - .472f * edge * std::sin(a);
                     float y = .462f - .224f * s * s - .044f * (z - 1) + .035f * edge * std::cos(a);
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

    // 清单中的鞋跟参数与鞋模分开保存。缺少鞋模时，让自制鞋底与卡片给出的抬升量一致。
    void BuildBoots(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &shoe, float rise,
                    std::span<const Vector3> points, std::span<const Corner> body, bool sneakers)
    {
        Garment boots;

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
                           float trim = Smooth((r.Y - 3.18f) / .23f);
                           float y =
                               r.Y + calf * (knee.y - 4.76f) * .65f + trim * .23f * std::pow(std::max(cz, .0f), 6.f);
                           if (sneakers)
                           {
                               y += .086f * Smooth((r.Y - .85f) * 3.f) * cz;
                               z += toe * .13f;
                           }
                           v.Position = {axis[i] + sx * r.Width - std::copysign(toe * .059f, ankle.x), y - rise * toe,
                                         z - rise * .31f * toe};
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
                              auto upper = x < .19f ? canvas : dye * (.94f + grain);
                              float line = std::min(std::abs(v - .133f), std::abs(v - .165f - x * .35f));
                              if (line < .011f || x > .446f)
                                  upper = canvas;
                              if (x < .113f && v > .149f && v < .326f)
                              {
                                  float crossing = std::abs(std::sin(Tau * (v * 15.5f + x * 1.88f)));
                                  float laces = Smooth((.62f - crossing) * 9.f);
                                  upper = Lerp(upper * .72f, dye, laces);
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
                          auto leather = dye * (.77f + grain - .34f * seams) + Vector3{.025f, .031f, .05f};
                          if (v < .1f || v > .928f)
                              leather = leather * .48f;
                          float band = std::min({std::abs(v - .1f), std::abs(v - .36f), std::abs(v - .911f)});
                          return Lerp(leather, trim, .23f * stitch + .62f * Smooth(1 - 204.f * band));
                      });
    }
}
