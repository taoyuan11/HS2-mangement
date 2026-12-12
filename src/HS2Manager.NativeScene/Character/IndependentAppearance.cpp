#include "Character/IndependentAppearance.h"
#include "Common/Core.h"
#include <algorithm>
#include <cmath>
#include <wincodec.h>
#include <wrl/client.h>

namespace hs2::independent
{
    const Parameter &ItemAt(const Parameter &p, size_t i)
    {
        static const Parameter empty;
        return i < p.Children.size() ? p.Children[i] : empty;
    }

    Vector4 Color(const Parameter &p, Vector4 fallback)
    {
        if (p.Children.size() < 3)
            return fallback;
        auto read = [&](int i)
        {
            auto value = static_cast<float>(p.Children[i].Number);
            return std::isfinite(value) ? std::clamp(value, 0.f, 1.f) : 0.f;
        };
        return {read(0), read(1), read(2), 1};
    }

    float Slider(const Parameter &p, size_t i)
    {
        auto value = i < p.Children.size() ? static_cast<float>(p.Children[i].Number) : .5f;
        return std::isfinite(value) ? std::clamp(value - .5f, -.75f, .75f) : 0.f;
    }

    namespace
    {
        float Value(const Parameter &p, const char *name, float fallback = .5f)
        {
            auto value = p.Float(name, fallback);
            return std::isfinite(value) ? std::clamp(value, 0.f, 1.f) : fallback;
        }

        uint8_t Byte(float value)
        {
            return static_cast<uint8_t>(std::clamp(value, 0.f, 1.f) * 255 + .5f);
        }

        float Square(float value)
        {
            return value * value;
        }

        void Makeup(GpuTextureData &texture, const Parameter &face)
        {
            const auto &makeup = face.Get("makeup");
            const auto &lip = makeup.Get("lipColor");
            const auto &shadow = makeup.Get("eyeshadowColor");
            const auto &blush = makeup.Get("cheekColor");
            const auto &mole = face.Get("moleLayout");
            if (!makeup.Int("lipId") && !makeup.Int("cheekId") && !makeup.Int("eyeshadowId") && !face.Int("moleId"))
                return;
            // 内置面部 UV 顺时针旋转了 90 度。以鼻梁、中线和唇峰在 1024 图集中的位置标定。
            for (int y = 430; y < 630; ++y)
                for (int x = 804; x < 967; ++x)
                {
                    auto pixel = texture.Bytes.data() + (y * 1024 + x) * 4;
                    auto paint = [&](const Parameter &color, float mask)
                    {
                        if (mask <= 0 || color.Children.size() < 3)
                            return;
                        auto tint = Color(color);
                        float a = Value(color, "3", 1.f) * mask;
                        float lighting = .56f + pixel[0] / 390.f;
                        pixel[0] = Byte(std::lerp(pixel[0] / 255.f, lighting * tint.x, a));
                        pixel[1] = Byte(std::lerp(pixel[1] / 255.f, lighting * tint.y, a));
                        pixel[2] = Byte(std::lerp(pixel[2] / 255.f, lighting * tint.z, a));
                    };
                    float side = std::abs(y - 529.f);
                    if (makeup.Int("lipId"))
                    {
                        float redness = (float(pixel[0]) - pixel[1] - 38.f) / 42.f;
                        float edge = 1 - Square(side / 26) - Square((x - 934.f) / 16);
                        paint(lip, std::clamp(redness, 0.f, 1.f) * std::clamp(2 * edge, 0.f, 1.f));
                    }
                    if (makeup.Int("cheekId"))
                        paint(blush, .48f * std::max(0.f, 1 - Square((side - 52) / 31) - Square((x - 889.f) / 27)));
                    if (makeup.Int("eyeshadowId"))
                        paint(shadow, .52f * std::max(0.f, 1 - Square((side - 39) / 24) - Square((x - 851.f) / 12)));
                    if (face.Int("moleId"))
                    {
                        float dx = (x - 894.f + Slider(mole, 3) * 118.f) / (1.6f + Slider(mole, 1));
                        float dy = (y - 529.f + Slider(mole, 2) * 150.f) / (1.6f + Slider(mole, 0));
                        paint(face.Get("moleColor"), std::clamp(1.5f - dx * dx - dy * dy, 0.f, 1.f));
                    }
                }
        }
    }

    namespace
    {
        Vector4 Sample(const GpuTextureData &texture, float u, float v)
        {
            if (u < 0 || u >= 1 || v < 0 || v >= 1)
                return {};
            int x = int(u * texture.Width), y = int(v * texture.Height);
            auto p = texture.Bytes.data() + (y * texture.Width + x) * 4;
            return {p[0] / 255.f, p[1] / 255.f, p[2] / 255.f, p[3] / 255.f};
        }
    }

    bool FaceMaps::Supports(int category)
    {
        return category == 211 || category == 212 || category == 313 || category == 314 || category == 315 ||
               category == 317 || category == 319 || category == 323;
    }

    void FaceMaps::Store(const std::string &property, GpuTextureData texture)
    {
        // 独立图集的整个头部不到 1024 像素，避免同时保留多张高分辨率妆容原图。
        while (texture.Width >= 2048 && texture.Height >= 2048)
        {
            int w = texture.Width / 2, h = texture.Height / 2;
            Bytes pixels(size_t(w) * h * 4);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                {
                    auto a = texture.Bytes.data() + 8 * (y * texture.Width + x);
                    auto b = a + texture.Width * 4;
                    for (int c = 0; c < 4; ++c)
                        pixels[(y * w + x) * 4 + c] = uint8_t((a[c] + a[c + 4] + b[c] + b[c + 4] + 2) / 4);
                }
            texture.Width = w;
            texture.Height = h;
            texture.Bytes = std::move(pixels);
        }
        Maps.emplace(property, std::move(texture));
    }

    const GpuTextureData *FaceMaps::Get(const std::string &property) const
    {
        auto it = Maps.find(property);
        return it == Maps.end() ? nullptr : &it->second;
    }

    void FaceMaps::Skin(GpuTextureData &texture, const Parameter &face) const
    {
        if (texture.Width != 1024 || texture.Height != 1024 || Maps.empty())
            return;
        auto diffuse = Get("ChaFileFace.skinId"), detail = Get("ChaFileFace.detailId");
        auto &makeup = face.Get("makeup").Get("paintInfo");
        auto &mole = face.Get("moleLayout");
        for (int y = 415; y <= 643; ++y)
            for (int x = 735; x <= 982; ++x)
            {
                float side = 529.f - y;
                float u = .5f + side * .00335f, v = .543f - (x - 858.f) * .00292f;
                float edge = std::clamp((1.f - Square((x - 856.f) / 124.f) - Square(side / 113.f)) * 3.f, 0.f, 1.f);
                if (edge == 0)
                    continue;
                auto pixel = texture.Bytes.data() + 4 * (y * texture.Width + x);
                if (diffuse)
                {
                    auto c = Sample(*diffuse, u, v);
                    float eyeArea =
                        std::max(0.f, 1.f - Square((x - 861.f) / 19) - Square((std::abs(side) - 37.f) / 38));
                    float t = .77f * c.w * edge * (1 - .60f * eyeArea);
                    pixel[0] = Byte(std::lerp(pixel[0] / 255.f, c.x * 1.06f, t));
                    pixel[1] = Byte(std::lerp(pixel[1] / 255.f, c.y * 1.01f, t));
                    pixel[2] = Byte(std::lerp(pixel[2] / 255.f, c.z, t));
                }
                if (detail)
                {
                    auto n = Sample(*detail, u, v);
                    float light = 1 + edge * Value(face, "detailPower") * ((n.y - .5f) * .40f + (n.w - .5f) * .22f);
                    for (int c = 0; c < 3; ++c)
                        pixel[c] = Byte(light * pixel[c] / 255.f);
                }
                auto apply = [&](Vector4 color, float alpha)
                {
                    float a = std::clamp(alpha, 0.f, 1.f) * edge;
                    pixel[0] = Byte(std::lerp(pixel[0] / 255.f, color.x, a));
                    pixel[1] = Byte(std::lerp(pixel[1] / 255.f, color.y, a));
                    pixel[2] = Byte(std::lerp(pixel[2] / 255.f, color.z, a));
                };
                for (int j = 0; j < 2; ++j)
                {
                    auto paint = Get(j ? "MakeupInfo.PaintID2" : "MakeupInfo.PaintID1");
                    if (!paint)
                        continue;
                    auto &p = ItemAt(makeup, j);
                    auto &layout = p.Get("layout");
                    auto mask = Sample(*paint, .5f + (u - .5f - Slider(layout, 2)) / (1 + Slider(layout, 0)),
                                       .5f + (v - .5f - Slider(layout, 3)) / (1 + Slider(layout, 1)));
                    apply(Color(p.Get("color")), .34f * mask.w * mask.x);
                }
                if (auto spot = Get("ChaFileFace.moleId"))
                {
                    auto mask =
                        Sample(*spot, .5f + (u - .5f - Slider(mole, 2)) * 4, .5f + (v - .42f - Slider(mole, 3)) * 4);
                    apply(Color(face.Get("moleColor")), mask.x * mask.w);
                }
            }
    }

    void FaceMaps::BrowsAndLashes(GpuTextureData &texture, bool brow) const
    {
        auto map = Get(brow ? "ChaFileFace.eyebrowId" : "ChaFileFace.eyelashesId");
        if (!map)
        {
            if (brow)
                for (size_t i = 3; i < texture.Bytes.size(); i += 4)
                    texture.Bytes[i] = Byte(texture.Bytes[i] * (1.55f / 255.f));
            return;
        }
        for (int y = 0; y < texture.Height; ++y)
            for (int x = 0; x < texture.Width; ++x)
            {
                auto p = texture.Bytes.data() + 4 * (y * texture.Width + x);
                float u = (x + .5f) / texture.Width, v = (y + .5f) / texture.Height;
                if (brow)
                {
                    float t = v > .55f ? 1 - u : u;
                    float h = (v - (v > .55f ? .675f : .408f)) / .17f;
                    auto mask = Sample(*map, .685f - t * .565f, .437f - .102f * h);
                    float strand = p[3] / 255.f;
                    p[3] = Byte(.52f * strand + .74f * std::sqrt(strand) * mask.x * mask.w);
                }
                else
                {
                    // 内置图集是四片弧形的睫毛，外部图集是上下两条。沿用本地毛束轮廓，避免画出整块眼睑。
                    bool flipped = texture.Name == "eyelashes04";
                    bool upper = flipped ? v > .45f : v < .55f;
                    float split = flipped ? (upper ? .68f : .22f) : (upper ? .29f : .77f);
                    float origin = flipped ? (upper ? .38f : .025f) : (upper ? .036f : .52f);
                    float height = std::clamp((v - (v < split ? origin : split)) / (split - origin), 0.f, 1.f);
                    float along = std::clamp((u - (upper ? .06f : .35f)) / .65f, .0f, .999f);
                    auto mask = Sample(*map, along, upper ? .94f - height * .61f : .255f * (1 - height));
                    float strand = p[3] / 255.f;
                    float opacity = std::max(.74f * strand, std::sqrt(strand) * mask.x * mask.w);
                    p[3] = Byte(opacity * (upper ? 1.27f : .58f));
                }
            }
    }

    void FaceMaps::Eyes(GpuTextureData &texture, const Parameter &face) const
    {
        // 保留高模角膜的透明区域，两个虹膜分别着色，避免把深色瞳孔乘到整个眼白上。
        const auto &eyes = face.Get("pupil");
        auto glint = Color(face.Get("hlColor"));
        for (int side = 0; side < 2; ++side)
        {
            auto &pupil = ItemAt(eyes, face.Int("pupilSameSetting", 1) ? 0 : side);
            auto irisMap = Get(side && !face.Int("pupilSameSetting", 1) ? "ChaFileFace.Eye2" : "ChaFileFace.Eye1");
            auto glintMap = Get("ChaFileFace.hlId");
            auto white = Color(pupil.Get("whiteColor"));
            auto iris = Color(pupil.Get("pupilColor"), {.32f, .24f, .19f, 1});
            auto black = Color(pupil.Get("blackColor"), {.03f, .02f, .02f, 1});
            float cx = side ? .292f : .706f, cy = side ? .708f : .296f;
            float width = .121f * (.65f + Value(pupil, "pupilW") * .65f);
            float height = .127f * (.65f + Value(pupil, "pupilH") * .65f);
            float px = .255f + .29f * Value(pupil, "blackW"), py = .255f + .29f * Value(pupil, "blackH");
            float shift = (Value(face, "pupilY") - .5f) * .09f - .008f;
            for (int y = 0; y < texture.Height; ++y)
                for (int x = 0; x < texture.Width; ++x)
                {
                    float u = (x + .5f) / texture.Width - cx, v = (y + .5f) / texture.Height - cy;
                    if (u * u + v * v > .08f)
                        continue;
                    auto pixel = texture.Bytes.data() + (y * texture.Width + x) * 4;
                    float a = u / width, b = (v + shift) / height;
                    float r = std::sqrt(a * a + b * b);
                    float center = std::clamp(8.f * (1 - Square(a / px) - Square(b / py)), 0.f, 1.f);
                    float edge = std::clamp((1 - r) * 24.f, 0.f, 1.f);
                    float light = std::clamp(.96f + b * .39f - .55f * std::clamp((r - .78f) * 6, 0.f, 1.f) +
                                                 .16f * std::sin(67 * std::atan2(b, a) + r * 3),
                                             .26f, 1.6f);
                    float highlight = std::clamp((.016f - Square(a + .34f) - Square(b + .39f)) * 145.f, 0.f, 1.f);
                    if (irisMap && r < 1.15f)
                    {
                        auto mask = Sample(*irisMap, .5f + a * .255f, .5f - b * .255f);
                        light = .33f + mask.x * .68f + mask.y * .34f + mask.z * .22f;
                        edge = std::clamp((mask.z + mask.x + mask.y) * 1.7f, 0.f, 1.f);
                    }
                    if (glintMap)
                    {
                        auto mark = Sample(*glintMap, .5f + a * .27f, .5f - b * .27f);
                        highlight = std::max(highlight * .55f, mark.x * .61f);
                    }
                    float sclera = .97f - std::clamp(u * u + v * v, 0.f, .075f) * 2.f;
                    auto channel = [&](float w, float i, float k, float h)
                    {
                        float color = std::lerp(w * sclera, std::lerp(i * light, k * .42f, center), edge);
                        return Byte(std::lerp(color, h, highlight));
                    };
                    pixel[0] = channel(white.x, iris.x, black.x, glint.x);
                    pixel[1] = channel(white.y, iris.y, black.y, glint.y);
                    pixel[2] = channel(white.z, iris.z, black.z, glint.z);
                }
        }
    }

    void PaintLining(GpuTextureData &texture, const NativeCharacterScene &scene, std::span<const uint8_t> coverage)
    {
        // 在外装染色后分别采样上衣和裙摆。两者可能共用图集，不能只算整张贴图的平均颜色。
        if (coverage.size() != texture.Bytes.size() / 2)
            throw std::runtime_error("内置内搭遮罩尺寸无效");
        auto it = std::find_if(scene.Renderers.begin(), scene.Renderers.end(),
                               [](const auto &r)
                               {
                                   return r->Role == "clothes" && r->Slot == 0 && r->Diffuse &&
                                          (r->Part->Prefab.Bundle != "builtin" || r->Part->Prefab.Asset == "mandarin");
                               });
        if (it == scene.Renderers.end())
            return;
        auto &fabric = *(*it)->Diffuse;
        auto &m = *(*it)->Mesh;
        std::array<std::array<uint64_t, 3>, 2> sum{};
        unsigned count[2]{};
        float chest = scene.Bones.at("cf_J_ArmUp00_L")->Position().y - 1.12f;
        float hip = scene.Bones.at("cf_J_Hips")->Position().y - .48f;
        bool onePiece =
            (*it)->Part->Prefab.Bundle != "builtin" && std::none_of(scene.Renderers.begin(), scene.Renderers.end(),
                                                                    [](const auto &r)
                                                                    {
                                                                        return r->Role == "clothes" && r->Slot == 1;
                                                                    });
        for (int i = 0; i < m.VertexCount; ++i)
        {
            float y = m.Read(0, i, 1);
            int zone = onePiece && std::abs(y - hip) < .56f ? 1 : 0;
            if ((!zone && std::abs(y - chest) > .74f) || std::abs(m.Read(0, i, 0)) > 1.25f || m.Read(0, i, 2) < .82f)
                continue;
            float u = m.Read(4, i, 0), v = m.Read(4, i, 1);
            auto c = Sample(fabric, u - std::floor(u), v - std::floor(v));
            if (c.w < .68f)
                continue;
            ++count[zone];
            sum[zone][0] += Byte(c.x);
            sum[zone][1] += Byte(c.y);
            sum[zone][2] += Byte(c.z);
        }
        constexpr float base[2][3]{{46, 51, 62}, {40, 44, 53}};
        constexpr float shadow[2][3]{{.9f, .82f, .78f}, {.69f, .64f, .60f}};
        for (int zone = 0; zone < 2; ++zone)
        {
            if (!count[zone])
                continue;
            float change[3]{};
            for (int j = 0; j < 3; ++j)
                change[j] = (float(sum[zone][j]) / count[zone] * shadow[zone][j] - base[zone][j]) / 255;
            for (size_t i = 0; i < texture.Bytes.size(); i += 4)
            {
                if (auto weight = coverage[i / 2 + zone])
                    for (int j = 0; j < 3; ++j)
                    {
                        auto &c = texture.Bytes[i + j];
                        c = uint8_t(std::clamp(c + weight * change[j] + .5f, 0.f, 255.f));
                    }
            }
        }
    }

    GpuTextureData ImageLayer(const EmbeddedTextureReference &source, int width, int height)
    {
        using Microsoft::WRL::ComPtr;
        auto check = [](HRESULT hr)
        {
            if (FAILED(hr))
                throw std::runtime_error("无法解码覆盖图");
        };
        ComPtr<IWICImagingFactory> factory;
        check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
        ComPtr<IWICBitmapDecoder> decoder;
        check(factory->CreateDecoderFromFilename(source.Path.c_str(), nullptr, GENERIC_READ,
                                                 WICDecodeMetadataCacheOnDemand, &decoder));
        ComPtr<IWICBitmapFrameDecode> frame;
        check(decoder->GetFrame(0, &frame));
        UINT w = 0, h = 0;
        check(frame->GetSize(&w, &h));
        if (!w || !h || w > 8192 || h > 8192)
            throw std::runtime_error("覆盖图尺寸无效");
        GpuTextureData texture;
        texture.Width = width > 0 ? width : int(w);
        texture.Height = height > 0 ? height : int(h);
        if (texture.Width > 8192 || texture.Height > 8192)
            throw std::runtime_error("贴图尺寸无效");
        texture.Format = 4;
        ComPtr<IWICBitmapScaler> scaler;
        check(factory->CreateBitmapScaler(&scaler));
        check(scaler->Initialize(frame.Get(), texture.Width, texture.Height, WICBitmapInterpolationModeFant));
        ComPtr<IWICFormatConverter> converted;
        check(factory->CreateFormatConverter(&converted));
        check(converted->Initialize(scaler.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                                    WICBitmapPaletteTypeCustom));
        texture.Bytes.resize(size_t(texture.Width) * texture.Height * 4);
        check(converted->CopyPixels(nullptr, texture.Width * 4, static_cast<UINT>(texture.Bytes.size()),
                                    texture.Bytes.data()));
        return texture;
    }

    void ApplyLayers(GpuTextureData &texture, CharacterDefinition &definition, const std::string &role, int slot,
                     std::stop_token token)
    {
        constexpr const char *names[]{"ct_clothesTop", "ct_clothesBot", "ct_bra",   "ct_shorts",
                                      "ct_gloves",     "ct_panst",      "ct_socks", "ct_shoes"};
        if (role == "head" && texture.Width == 1024 && texture.Height == 1024)
            Makeup(texture, definition.Face);
        for (auto &overlay : definition.Overlays)
        {
            if (!overlay.Texture)
                continue;
            if (!(role == "head" && (overlay.Type == 2 || overlay.Type == 4)) &&
                !(role == "body" && (overlay.Type == 1 || overlay.Type == 3)) &&
                !(role == "clothes" && slot >= 0 && slot < 8 && overlay.Name == names[slot]))
                continue;
            CheckCancelled(token);
            try
            {
                auto pixels = ImageLayer(*overlay.Texture, texture.Width, texture.Height).Bytes;
                if (role == "head" && texture.Width == 1024 && texture.Height == 1024)
                {
                    // 人物卡的面部覆盖图单独展开，按眼距和嘴部位置重新采样到独立图集。
                    for (int y = 360; y < 700; ++y)
                        for (int x = 710; x < 1024; ++x)
                        {
                            int u = 512 + (529 - y) * 3, v = 455 + (x - 860) * 3;
                            if (u < 0 || u >= 1024 || v < 0 || v >= 1024)
                                continue;
                            auto src = pixels.data() + (v * 1024 + u) * 4;
                            auto dst = texture.Bytes.data() + (y * 1024 + x) * 4;
                            for (int i = 0; i < 3; ++i)
                                dst[i] = static_cast<uint8_t>((dst[i] * (255 - src[3]) + src[i] * src[3] + 127) / 255);
                        }
                }
                else if (overlay.Replace && role == "clothes")
                    texture.Bytes = std::move(pixels);
                else
                    for (size_t i = 0; i < pixels.size(); i += 4)
                    {
                        int a = pixels[i + 3];
                        for (size_t c = i; c < i + 3; ++c)
                            texture.Bytes[c] =
                                static_cast<uint8_t>((texture.Bytes[c] * (255 - a) + pixels[c] * a + 127) / 255);
                    }
            }
            catch (const std::exception &e)
            {
                definition.Diagnostics.push_back("覆盖图未应用 " + overlay.Name + " " + e.what());
            }
        }
    }
}
