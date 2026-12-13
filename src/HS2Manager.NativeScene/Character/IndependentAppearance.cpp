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

        float Opacity(const Parameter &color)
        {
            if (color.Children.size() < 4)
                return 1;
            float a = float(color.Children[3].Number);
            return std::isfinite(a) ? std::clamp(a, 0.f, 1.f) : 0.f;
        }

        // 眉眼和唇线在原图集上只占数个像素。在混合 MOD 之前放大底色，保留原贴图的细节。
        void EnlargeHead(GpuTextureData &texture)
        {
            auto w = texture.Width, h = texture.Height;
            std::vector<uint8_t> output(size_t(w) * h * 16);
            for (int y = 0; y < 2 * h; ++y)
            {
                int y0 = std::max(0, (y - 1) / 2), y1 = std::min(h - 1, (y + 1) / 2);
                int b = (y & 1) ? 1 : 3;
                for (int x = 0; x < 2 * w; ++x)
                {
                    int x0 = std::max(0, (x - 1) / 2), x1 = std::min(w - 1, (x + 1) / 2);
                    int a = (x & 1) ? 1 : 3;
                    auto dst = output.data() + 4 * (y * w * 2 + x);
                    auto top = texture.Bytes.data() + 4 * y0 * w, bottom = texture.Bytes.data() + 4 * y1 * w;
                    for (int ch = 0; ch < 4; ++ch)
                    {
                        int first = (4 - a) * top[x0 * 4 + ch] + a * top[x1 * 4 + ch];
                        int last = (4 - a) * bottom[x0 * 4 + ch] + a * bottom[x1 * 4 + ch];
                        dst[ch] = uint8_t(((4 - b) * first + b * last + 8) / 16);
                    }
                }
            }
            texture.Bytes = std::move(output);
            texture.Width *= 2;
            texture.Height *= 2;
        }

        void Makeup(GpuTextureData &texture, const Parameter &face, const AppearanceMaps &maps)
        {
            const auto &makeup = face.Get("makeup");
            const auto &lip = makeup.Get("lipColor");
            const auto &shadow = makeup.Get("eyeshadowColor");
            const auto &blush = makeup.Get("cheekColor");
            const auto &mole = face.Get("moleLayout");
            bool fallbackMole = face.Int("moleId") && !maps.Get("ChaFileFace.moleId");
            bool fallbackLip = makeup.Int("lipId") && !maps.Get("MakeupInfo.lipId");
            bool fallbackBlush = makeup.Int("cheekId") && !maps.Get("MakeupInfo.cheekId");
            bool fallbackShadow = makeup.Int("eyeshadowId") && !maps.Get("MakeupInfo.eyeshadowId");
            // 内置面部 UV 顺时针旋转了 90 度。以鼻梁、中线和唇峰在 1024 图集中的位置标定。
            int scale = texture.Width / 1024;
            for (int row = 430 * scale; row < 630 * scale; ++row)
                for (int col = 804 * scale; col < 967 * scale; ++col)
                {
                    float x = (col + .5f) / scale, y = (row + .5f) / scale;
                    auto pixel = texture.Bytes.data() + (row * texture.Width + col) * 4;
                    auto paint = [&](const Parameter &color, float mask)
                    {
                        if (mask <= 0 || color.Children.size() < 3)
                            return;
                        auto tint = Color(color);
                        float a = Opacity(color) * mask;
                        float lighting = .56f + pixel[0] / 390.f;
                        pixel[0] = Byte(std::lerp(pixel[0] / 255.f, lighting * tint.x, a));
                        pixel[1] = Byte(std::lerp(pixel[1] / 255.f, lighting * tint.y, a));
                        pixel[2] = Byte(std::lerp(pixel[2] / 255.f, lighting * tint.z, a));
                    };
                    float side = std::abs(y - 529.25f);
                    if (fallbackLip)
                    {
                        float t = side / 25.f, mid = 930.5f - 1.1f * t * t;
                        float curve = std::exp(-Square((side - 6.f) * .23f));
                        float thickness = (x < mid ? 10.1f + 2.1f * curve : 12.f) * std::max(.05f, 1.f - t * t);
                        float edge = std::clamp((thickness - std::abs(x - mid) + 1.5f) * .27f, 0.f, 1.f) *
                                     std::clamp((1.f - t) * 7.f, 0.f, 1.f);
                        float center = std::exp(-Square(side / 13.f));
                        float accent = std::exp(-Square((x - mid - 1) / 12.9f)) * center;
                        paint(lip, (.52f + .48f * center) * edge);
                        float line = std::exp(-Square((x - mid) * .235f)) * edge * (.40f + .60f * center);
                        float shine = std::exp(-Square((x - 939.45f) * .94f) - Square(side * .135f)) * edge;
                        for (int c = 0; c < 3; ++c)
                        {
                            float tint = pixel[c] / 255.f;
                            float upper = std::clamp((mid - x + 2) / 5.f, 0.f, 1.f);
                            tint *= (1.f - .36f * line) * (1.f + accent * (c == 0 ? .36f : -.30f)) *
                                    (1.f - upper * edge * (c == 0 ? .077f : .14f));
                            pixel[c] = Byte(tint + shine * (.09f + .18f * Value(makeup, "lipGloss")));
                        }
                    }
                    if (fallbackBlush)
                        paint(blush, .48f * std::max(0.f, 1 - Square((side - 52) / 31) - Square((x - 889.f) / 27)));
                    if (fallbackShadow)
                        paint(shadow, .44f * std::max(0.f, 1 - Square((side - 39) / 28) - Square((x - 852.f) / 12)));
                    // 眉毛由可调整形状的独立网格绘制，脸部贴图不重复画第二条眉。
                    if (face.Int("eyelashesId") && side > 21 && side < 57 && x > 840 && x < 871)
                    {
                        float along = (side - 35) / 12;
                        float upper =
                            853.4f + 3.35f * Square(std::min(along, .81f)) - 5.1f * std::max(along - .75f, 0.f);
                        float wing =
                            std::clamp((side - 21) * .18f, 0.f, 1.f) * std::clamp((57 - side) * .092f, 0.f, 1.f);
                        float line = std::exp(-Square((x - upper) * (.47f + .062f * std::max(0.f, side - 49)))) * wing;
                        float crease = std::exp(-Square((x - upper + 3.6f) * 1.32f)) * wing;
                        paint(face.Get("eyelashesColor"), .85f * line + .18f * crease);
                        float lower = 863.1f - 3.8f * Square(along);
                        float outline = std::exp(-Square((x - lower) * 1.07f)) * wing;
                        paint(face.Get("eyelashesColor"), (.19f + .50f * std::max(0.f, along)) * outline);
                        float water = std::exp(-Square((x - lower - 1.9f) * 1.15f) - Square((side - 31.f) / 7.6f));
                        for (int c = 0; c < 3; ++c)
                            pixel[c] = Byte(pixel[c] / 255.f + water * (.14f + .029f * c));
                    }
                    if (fallbackMole)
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
            float x = std::max(0.f, u * texture.Width - .5f), y = std::max(0.f, v * texture.Height - .5f);
            int x0 = int(x), y0 = int(y);
            int x1 = std::min(x0 + 1, texture.Width - 1), y1 = std::min(y0 + 1, texture.Height - 1);
            auto channel = [&](int component)
            {
                auto row = [&](int k)
                {
                    auto p = texture.Bytes.data() + 4 * k * texture.Width + component;
                    return std::lerp(float(p[x0 * 4]), float(p[x1 * 4]), x - x0);
                };
                return std::lerp(row(y0), row(y1), y - y0) / 255.f;
            };
            return {channel(0), channel(1), channel(2), channel(3)};
        }

        // 小型彩绘以贴图中央为原点。按实际遮罩范围辨认，避免把整张面部覆盖图当成局部贴纸。
        bool SmallMark(const GpuTextureData *paint)
        {
            if (!paint || paint->Width < 16 || paint->Height < 16)
                return false;
            bool visible = false;
            for (int y = 0; y < 160; ++y)
                for (int x = 0; x < 160; ++x)
                {
                    auto c = Sample(*paint, (x + .5f) / 160, (y + .5f) / 160);
                    if (c.x * c.w < .04f)
                        continue;
                    if (x < 66 || x >= 94 || y < 66 || y >= 94)
                        return false;
                    visible = true;
                }
            return visible;
        }

        // 一些 MOD 用痣槽存储成对眼妆。按非透明区域的分布判定，不能把双眼缩成鼻翼两侧的痣。
        bool PairedEyes(const GpuTextureData *spot, bool lowerLine = false)
        {
            if (!spot)
                return false;
            int left = 0, right = 0, center = 0, other = 0;
            for (int y = 0; y < 192; ++y)
                for (int x = 0; x < 192; ++x)
                {
                    auto c = Sample(*spot, (x + .5f) / 192, (y + .5f) / 192);
                    if (c.x * c.w < .036f)
                        continue;
                    if (lowerLine && (c.x * c.w > .51f || y < 89 || y > 104))
                        ++other;
                    else if (y < 76 || y > 143)
                        ++other;
                    else if (x < 82)
                        ++left;
                    else if (x >= 110)
                        ++right;
                    else
                        ++center;
                }
            return std::min(left, right) >= 24 && std::min(left, right) > center + other;
        }
    }

    bool AppearanceMaps::Supports(int category)
    {
        return category == 211 || category == 212 || category == 231 || category == 232 ||
               (category >= 313 && category <= 320) || category == 322 || category == 323;
    }

    void AppearanceMaps::Store(const std::string &property, GpuTextureData texture)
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

    const GpuTextureData *AppearanceMaps::Get(const std::string &property) const
    {
        auto it = Maps.find(property);
        return it == Maps.end() ? nullptr : &it->second;
    }

    std::shared_ptr<const GpuTextureData> AppearanceMaps::Body(GpuTextureData &texture, const Parameter &body,
                                                               std::span<const uint8_t> coverage,
                                                               std::stop_token token) const
    {
        auto tint = Get("ChaFileBody.skinId"), normal = Get("ChaFileBody.detailId");
        if (!tint && !normal)
            return {};
        if (coverage.size() != texture.Bytes.size() / 2 ||
            texture.Bytes.size() != size_t(texture.Width) * texture.Height * 4)
            throw std::runtime_error("独立皮肤遮罩尺寸无效");
        // 原图集与独立模型的接缝位置不同。通过分位数传递基色和明暗范围，保留独立模型的解剖细节。
        std::array<float, 3> middle{}, contrast{};
        if (tint)
        {
            std::array<std::vector<float>, 3> colors;
            for (int y = 0; y < 64; ++y)
                for (int x = 0; x < 64; ++x)
                {
                    auto c = Sample(*tint, (x + .5f) / 64, (y + .5f) / 64);
                    if (c.w < .05f || std::max({c.x, c.y, c.z}) < .05f)
                        continue;
                    colors[0].push_back(c.x * 255);
                    colors[1].push_back(c.y * 255);
                    colors[2].push_back(c.z * 255);
                }
            if (colors[0].empty())
                tint = nullptr;
            else
                for (int j = 0; j < 3; ++j)
                {
                    auto &values = colors[j];
                    std::sort(values.begin(), values.end());
                    middle[j] = values[values.size() / 2];
                    float width = values[values.size() * 9 / 10] - values[values.size() / 10];
                    contrast[j] = std::clamp(width / 42.f, .32f, 1.24f);
                }
        }
        auto power = body.Float("detailPower", .5f);
        std::shared_ptr<GpuTextureData> detail;
        if (normal && std::isfinite(power) && std::abs(power) > .001f)
        {
            power = std::clamp(power, -1.5f, 1.5f);
            detail = std::make_shared<GpuTextureData>();
            detail->Name = normal->Name + ".detail";
            detail->Width = texture.Width;
            detail->Height = texture.Height;
            detail->Format = 4;
            detail->Srgb = false;
            detail->Bytes.resize(texture.Bytes.size());
        }
        for (int y = 0; y < texture.Height; ++y)
        {
            if (!(y % 64))
                CheckCancelled(token);
            for (int x = 0; x < texture.Width; ++x)
            {
                size_t i = size_t(y) * texture.Width + x;
                float skin = 1 - std::max(coverage[2 * i], coverage[2 * i + 1]) / 255.f;
                if (tint && skin > 0)
                {
                    constexpr float reference[]{214, 171, 146};
                    for (int j = 0; j < 3; ++j)
                    {
                        auto &value = texture.Bytes[4 * i + j];
                        float mapped = middle[j] + (value - reference[j]) * contrast[j];
                        value = Byte(std::lerp(float(value), mapped, .69f * skin) / 255);
                    }
                }
                if (!detail)
                    continue;
                // 仅提取双通道法线的高频分量，避免把不匹配的关节轮廓投射到衣服或四肢。
                auto slope = [&](int dx, int dy)
                {
                    int u = std::clamp(x * normal->Width / texture.Width + dx, 0, normal->Width - 1);
                    int v = std::clamp(y * normal->Height / texture.Height + dy, 0, normal->Height - 1);
                    auto p = normal->Bytes.data() + (v * normal->Width + u) * 4;
                    return Vector2{p[0] * p[3] / 255.f, float(p[1])};
                };
                auto center = slope(0, 0), l = slope(-2, 0), r = slope(2, 0), a = slope(0, -2), b = slope(0, 2);
                auto channel = [&](float v, float sum)
                {
                    return Byte(.5f + skin * power * std::clamp((v - sum * .25f) / 128.f, -.21f, .21f));
                };
                auto p = detail->Bytes.data() + i * 4;
                p[0] = channel(center.x, l.x + r.x + a.x + b.x);
                p[1] = channel(center.y, l.y + r.y + a.y + b.y);
                p[2] = p[3] = 255;
            }
        }
        return detail;
    }

    void AppearanceMaps::Skin(GpuTextureData &texture, const Parameter &face) const
    {
        if (texture.Width != 1024 || texture.Height != 1024)
            return;
        if (Maps.empty())
            return Makeup(texture, face, *this);
        EnlargeHead(texture);
        auto diffuse = Get("ChaFileFace.skinId"), detail = Get("ChaFileFace.detailId");
        auto &makeup = face.Get("makeup").Get("paintInfo");
        auto &mole = face.Get("moleLayout");
        auto spot = Get("ChaFileFace.moleId");
        bool eyeMask = PairedEyes(spot);
        std::array<const GpuTextureData *, 2> paints{Get("MakeupInfo.PaintID1"), Get("MakeupInfo.PaintID2")};
        std::array<bool, 2> lids{PairedEyes(paints[0], true), PairedEyes(paints[1], true)};
        std::array<bool, 2> marks{SmallMark(paints[0]), SmallMark(paints[1])};
        auto &spotColor = face.Get("moleColor");
        auto &cosmetics = face.Get("makeup");
        auto blush = Get("MakeupInfo.cheekId"), lip = Get("MakeupInfo.lipId"), shadow = Get("MakeupInfo.eyeshadowId");
        for (int row = 415 * 2; row < 644 * 2; ++row)
            for (int col = 735 * 2; col < 983 * 2; ++col)
            {
                float x = (col + .5f) * .5f, y = (row + .5f) * .5f;
                float side = 529.25f - y;
                float nose = std::max(0.f, 1 - Square((x - 897.f) / 22.f) - Square(side / 25));
                float u = .5f + side * (.00335f - .00088f * nose), v = .543f - (x - 858.f) * .00292f;
                float edge = std::clamp((1.f - Square((x - 856.f) / 124.f) - Square(side / 113.f)) * 3.f, 0.f, 1.f);
                if (edge == 0)
                    continue;
                auto pixel = texture.Bytes.data() + 4 * (row * texture.Width + col);
                if (diffuse)
                {
                    // 将贴图下眼睑的暗线收至本地眼眶，避免在颧骨处出现第二条平行的眼袋。
                    float eyeArea = std::clamp(
                        (1.f - Square((x - 866.f) / 20) - Square((std::abs(side) - 37.f) / 32)) * 2.35f, 0.f, 1.f);
                    float shift = std::clamp((x - 855.f) * .173f, 0.f, 1.f) * eyeArea;
                    auto c = Sample(*diffuse, u, v - .024f * shift);
                    if (shift > 0)
                    {
                        auto sampled = Sample(*diffuse, u, v - .047f * eyeArea);
                        c.x = std::lerp(c.x, std::max(sampled.x, c.x), .77f * shift);
                        c.y = std::lerp(c.y, std::max(sampled.y, c.y), .77f * shift);
                        c.z = std::lerp(c.z, std::max(sampled.z, c.z), .77f * shift);
                    }
                    float t = .967f * c.w * edge;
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
                auto cosmetic = [&](const GpuTextureData *map, const char *key)
                {
                    if (!map)
                        return;
                    auto c = Sample(*map, u, v);
                    auto &tint = cosmetics.Get(key);
                    apply(Color(tint), Opacity(tint) * c.x * c.w);
                };
                cosmetic(blush, "cheekColor");
                cosmetic(shadow, "eyeshadowColor");
                cosmetic(lip, "lipColor");
                if (lip && std::abs(side) < 28 && x > 916 && x < 944)
                {
                    float center = 930.6f + .48f * Square(side / 21.f);
                    float lipEdge = std::exp(-Square(side / 18.f) - Square((x - center) / 12.5f));
                    float crease = std::exp(-Square((x - center) / 2.45f));
                    float accent = std::exp(-Square((x - 939.5f) / 1.02f) - Square(side / 7.f));
                    for (int c = 0; c < 3; ++c)
                    {
                        float value = pixel[c] * (1.f + (c == 0 ? .08f : -.20f) * lipEdge) / 255.f;
                        pixel[c] = Byte(value * (1 - .47f * lipEdge * crease) +
                                        (.11f + Value(cosmetics, "lipGloss") * .18f) * accent);
                    }
                }
                for (int j = 0; j < 2; ++j)
                {
                    auto paint = paints[j];
                    if (!paint)
                        continue;
                    auto &p = ItemAt(makeup, j);
                    auto &layout = p.Get("layout");
                    auto &color = p.Get("color");
                    if (marks[j])
                    {
                        float xScale = std::max(.08f, .42f + .52f * Slider(layout, 0));
                        float yScale = std::max(.08f, .42f + .52f * Slider(layout, 1));
                        float horizontal = .00335f * side + .69f * Slider(layout, 2);
                        float vertical = (v - .543f) - .79f * Slider(layout, 3);
                        auto mark = Sample(*paint, .5f + horizontal / xScale, .5f + vertical / yScale);
                        apply(Color(color), .50f * Opacity(color) * mark.w * mark.x);
                        continue;
                    }
                    float scaleX = 1 + .56f * Slider(layout, 0), scaleY = 1 + .56f * Slider(layout, 1);
                    // 当彩绘也是一对眼线时，将它与下眼睑对齐，避免通用面部布局把它拉宽到太阳穴。
                    auto mask = lids[j] ? Sample(*paint, .5f + ((u - .5f) * 1.32f - Slider(layout, 2) * .17f) / scaleX,
                                                 .51f + ((v - .525f) * 1.36f - Slider(layout, 3) * .16f) / scaleY)
                                        : Sample(*paint, .5f + (u - .5f - Slider(layout, 2) * .3f) / scaleX,
                                                 .5f + (v - .5f - Slider(layout, 3) * .3f) / scaleY);
                    apply(Color(color), (lids[j] ? .66f : .29f) * Opacity(color) * mask.w * mask.x);
                }
                if (spot)
                {
                    float sx = 1 + Slider(mole, 0), sy = 1 + Slider(mole, 1);
                    float tx = u - .5f - Slider(mole, 2);
                    float ty = v - .42f - Slider(mole, 3);
                    auto mask = eyeMask ? Sample(*spot, .5f + tx * 2.33f / sx, .58f + (ty - .10f) * 4.7f / sy)
                                        : Sample(*spot, .5f + tx * 4 / sx, .5f + ty * 4 / sy);
                    apply(Color(spotColor), mask.x * mask.w * Opacity(spotColor) * (eyeMask ? .34f : 1.f));
                }
            }
        Makeup(texture, face, *this);
    }

    void AppearanceMaps::BrowsAndLashes(GpuTextureData &texture, const Parameter &face, bool brow) const
    {
        auto map = Get(brow ? "ChaFileFace.eyebrowId" : "ChaFileFace.eyelashesId");
        const float opacity = Opacity(face.Get(brow ? "eyebrowColor" : "eyelashesColor"));
        if (brow && texture.Width > 8 && texture.Height > 8)
        {
            // 为稀疏的独立眉毛添加一层柔和的底色，保留毛束的方向与边缘。
            auto pixels = texture.Bytes;
            for (int y = 4; y < texture.Height - 4; ++y)
                for (int x = 4; x < texture.Width - 4; ++x)
                {
                    size_t at = 4 * (size_t(y) * texture.Width + x) + 3;
                    float density = 0;
                    for (int j = -4; j <= 4; j += 2)
                        for (int i = -4; i <= 4; i += 2)
                            density += pixels[4 * ((y + j) * texture.Width + x + i) + 3];
                    texture.Bytes[at] = Byte(.14f * pixels[at] / 255.f + .94f * density / (25.f * 255.f));
                }
        }
        for (int y = 0; y < texture.Height; ++y)
            for (int x = 0; x < texture.Width; ++x)
            {
                auto p = texture.Bytes.data() + 4 * (y * texture.Width + x);
                float u = (x + .5f) / texture.Width, v = (y + .5f) / texture.Height;
                if (!map)
                    p[3] = Byte(p[3] / 255.f * opacity);
                else if (brow)
                {
                    float t = v > .55f ? 1 - u : u;
                    float h = (v - (v > .55f ? .675f : .408f)) / .17f;
                    auto mask = Sample(*map, .685f - t * .565f, .437f - .102f * h);
                    float strand = p[3] / 255.f;
                    p[3] = Byte(opacity * std::min(1.f, .68f * strand + .61f * std::sqrt(strand) * mask.x * mask.w));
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
                    float density = std::max(.78f * strand, std::sqrt(strand) * mask.x * mask.w);
                    p[3] = Byte(opacity * std::min(1.f, density * (upper ? 1.78f : 1.08f)));
                }
            }
    }

    void AppearanceMaps::Eyes(GpuTextureData &texture, const Parameter &face) const
    {
        // 保留高模角膜的透明区域，两个虹膜分别着色，避免把深色瞳孔乘到整个眼白上。
        const auto &eyes = face.Get("pupil");
        auto glint = Color(face.Get("hlColor"));
        auto &layout = face.Get("hlLayout");
        float sx = 1 + .8f * Slider(layout, 0), sy = 1 + .8f * Slider(layout, 1);
        float dx = .83f * Slider(layout, 2), dy = .72f * Slider(layout, 3);
        float angle = (Value(face, "hlTilt") - .5f) * 3.14159265f;
        float cosine = std::cos(angle), sine = std::sin(angle);
        float occlusion = Value(face, "whiteShadowScale");
        for (int side = 0; side < 2; ++side)
        {
            auto &pupil = ItemAt(eyes, face.Int("pupilSameSetting", 1) ? 0 : side);
            auto irisMap = Get(side && !face.Int("pupilSameSetting", 1) ? "ChaFileFace.Eye2" : "ChaFileFace.Eye1");
            auto glintMap = Get("ChaFileFace.hlId");
            auto white = Color(pupil.Get("whiteColor"));
            auto iris = Color(pupil.Get("pupilColor"), {.32f, .24f, .19f, 1});
            auto black = Color(pupil.Get("blackColor"), {.03f, .02f, .02f, 1});
            float opacity = Opacity(pupil.Get("blackColor"));
            float cx = side ? .292f : .706f, cy = side ? .708f : .296f;
            float width = .100f * (.65f + Value(pupil, "pupilW") * .65f);
            float height = .128f * (.65f + Value(pupil, "pupilH") * .65f);
            float px = .245f + .31f * Value(pupil, "blackW"), py = .245f + .31f * Value(pupil, "blackH");
            float shift = (Value(face, "pupilY") - .5f) * .09f + .012f;
            float emission = Value(pupil, "pupilEmission", 0);
            float highlightOpacity = Opacity(face.Get("hlColor"));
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
                    float gx = (cosine * (a - dx) + sine * (b + dy)) / sx;
                    float gy = (cosine * (b + dy) - sine * (a - dx)) / sy;
                    float key = std::clamp((.038f - Square(gx - .28f) - Square(gy + .13f)) * 42.f, 0.f, 1.f);
                    float fill = std::clamp((.023f - Square(gx + .42f) - Square(gy - .37f)) * 68.f, 0.f, 1.f);
                    float highlight = .91f * key + .36f * fill;
                    if (irisMap && r < 1.15f)
                    {
                        auto mask = Sample(*irisMap, .5f + a * .255f, .5f - b * .255f);
                        light = light * .48f + .23f + mask.x * .6f + mask.y * .32f + mask.z * .28f;
                    }
                    if (glintMap)
                    {
                        auto mark = Sample(*glintMap, .5f + gx * .27f, .5f - gy * .27f);
                        highlight = std::max(.81f * highlight, mark.x * mark.w * .93f);
                    }
                    float rim = std::clamp((1 - r) * 5.1f, 0.f, 1.f);
                    light *= (.48f + .52f * rim) * (.66f + emission * .41f);
                    // 上眼睑在巩膜和虹膜上方形成同一条软阴影。眼球往上看时，阴影留在睑缘。
                    float sclera = .834f - std::clamp(u * u + v * v, 0.f, .075f) * 2.82f;
                    float shade = 1 - (.53f + .25f * occlusion) * std::clamp(.65f - v * 6.4f, 0.f, 1.f);
                    auto channel = [&](float w, float i, float k, float h)
                    {
                        float scatter = std::max(b, 0.f) * rim * (.073f + .088f * emission);
                        float tone = 1.04f * i + .59f * (i - std::max({iris.x, iris.y, iris.z}));
                        // 黑瞳与虹膜分层。透明的浅色黑瞳仍能透出下层纹理，高光落在最上层。
                        float pigment = tone * light + scatter;
                        float color = std::lerp((.085f + .92f * shade) * w * sclera,
                                                shade * std::lerp(pigment, k * .24f, center * opacity), edge);
                        color += edge * .039f * (.5f + .5f * highlightOpacity);
                        return Byte(std::lerp(color, .21f + h, highlight * std::sqrt(highlightOpacity)));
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
        // 内置图集在膝盖、手肘处烘有较深的阴影。减去一部分再做动态光照，避免同一阴影叠两次。
        // 此时人物卡的覆盖图尚未合成，内搭、衣物和用户绘制的纹理均保留原色。
        for (size_t i = 0; i < texture.Bytes.size(); i += 4)
        {
            if (coverage[i / 2] || coverage[i / 2 + 1])
                continue;
            auto p = texture.Bytes.data() + i;
            float weight = std::clamp((p[0] - p[2] - 15.f) / 45, 0.f, 1.f) * std::clamp((p[0] - 95.f) / 57, 0.f, 1.f);
            constexpr float tone[]{214.f, 171.f, 146.f};
            for (int j = 0; j < 3; ++j)
                p[j] = uint8_t(p[j] + weight * .48f * std::max(0.f, tone[j] - p[j]) + .5f);
        }
        auto it = std::find_if(scene.Renderers.begin(), scene.Renderers.end(),
                               [](const auto &r)
                               {
                                   return r->Role == "clothes" && r->Slot == 0 && r->Diffuse &&
                                          (r->Part->Prefab.Bundle != "builtin" || r->Part->Prefab.Asset == "mandarin");
                               });
        std::array<std::array<uint64_t, 3>, 2> sum{};
        unsigned count[2]{};
        if (it != scene.Renderers.end())
        {
            auto &fabric = *(*it)->Diffuse;
            auto &m = *(*it)->Mesh;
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
                if ((!zone && std::abs(y - chest) > .74f) || std::abs(m.Read(0, i, 0)) > 1.25f ||
                    m.Read(0, i, 2) < .82f)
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
        }
        constexpr float base[2][3]{{46, 51, 62}, {40, 44, 53}};
        constexpr float shadow[2][3]{{.9f, .82f, .78f}, {.69f, .64f, .60f}};
        for (int zone = 0; zone < 2; ++zone)
        {
            // 有些外装只有披肩或背饰，正面没有可供取色的布料。此时读取卡片的内搭色。
            auto &part = ItemAt(scene.Definition->Clothes.Get("parts"), 2 + zone);
            auto &dye = ItemAt(part.Get("colorInfo"), 0).Get("baseColor");
            if (!count[zone] && (!part.Int("id") || dye.Children.size() < 3))
                continue;
            auto color = Color(dye);
            float inner[]{color.x, color.y, color.z};
            float change[3]{};
            for (int j = 0; j < 3; ++j)
            {
                float tone =
                    count[zone] ? float(sum[zone][j]) / count[zone] * shadow[zone][j] : 25.f + 199.f * inner[j];
                change[j] = (tone - base[zone][j]) / 255;
            }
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
                auto layer = ImageLayer(*overlay.Texture, texture.Width, texture.Height);
                auto &pixels = layer.Bytes;
                if (role == "head" && (texture.Width == 1024 || texture.Width == 2048) &&
                    texture.Height == texture.Width)
                {
                    // 面部覆盖图单独展开。额头离眉弓更远，在眉毛上方补偿纵向弧长。
                    // 缩小时使用预乘透明度的四点采样，避免印花轮廓出现缺口或黑边。
                    int width = texture.Width, scale = width / 1024;
                    // 仅额头有图案时平移整个印花，避免从眉心穿过的纹样在过渡处被拉长。
                    bool emblem = true;
                    for (size_t a = size_t(436 * scale) * width * 4 + 3; a < pixels.size(); a += 4)
                        if (pixels[a] > 9)
                        {
                            emblem = false;
                            break;
                        }
                    for (int y = 360 * scale; y < 700 * scale; ++y)
                        for (int x = 710 * scale; x < width; ++x)
                        {
                            float forehead = std::clamp((850.f - (x + .5f) / scale) / 26.f, 0.f, 1.f);
                            float rise = emblem ? 20.f : 8.f * forehead * forehead * (3 - 2 * forehead);
                            float u = 512 * scale + (529.25f * scale - y - .5f) * 3;
                            float v = (455 + rise) * scale + (x + .5f - 860 * scale) * 3;
                            if (u < 1 || u >= width - 1 || v < 1 || v >= width - 1)
                                continue;
                            float alpha = 0;
                            Vector3 ink{};
                            for (float dy : {-.75f, .75f})
                                for (float dx : {-.75f, .75f})
                                {
                                    auto s = Sample(layer, (u + dx) / width, (v + dy) / width);
                                    alpha += .25f * s.w;
                                    ink.x += s.x * (.25f * s.w);
                                    ink.y += s.y * (.25f * s.w);
                                    ink.z += s.z * (.25f * s.w);
                                }
                            auto dst = texture.Bytes.data() + (y * width + x) * 4;
                            dst[0] = Byte((1 - alpha) * dst[0] / 255.f + ink.x);
                            dst[1] = Byte((1 - alpha) * dst[1] / 255.f + ink.y);
                            dst[2] = Byte((1 - alpha) * dst[2] / 255.f + ink.z);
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
