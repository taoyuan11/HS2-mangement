#include "Character/IndependentAppearance.h"
#include "Common/Core.h"
#include "Mods/ModAssets.h"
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

        float EyeRamp(float t)
        {
            t = std::clamp(t, 0.f, 1.f);
            return t * t * (3 - 2 * t);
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
        void DoubleResolution(GpuTextureData &texture)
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
            // 解析失败的引用可能只剩下占位编号。此时不要在鼻尖画出默认黑点。
            auto moleId = face.Int("moleId");
            bool fallbackMole = moleId > 0 && moleId != 99999999 && !maps.Get("ChaFileFace.moleId");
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
                        float t = side / 23.f, mid = 930.5f - 1.1f * t * t;
                        float curve = std::exp(-Square((side - 6.f) * .23f));
                        float thickness = (x < mid ? 10.1f + 2.1f * curve : 12.f) * std::max(.05f, 1.f - t * t);
                        float edge = std::clamp((thickness - std::abs(x - mid) + 3.5f) * .132f, 0.f, 1.f) *
                                     std::clamp((1.f - t) * 4.5f, 0.f, 1.f);
                        edge *= edge * (3.f - 2.f * edge);
                        float center = std::exp(-Square(side / 13.f));
                        float accent = std::exp(-Square((x - mid - 1) / 12.9f)) * center;
                        paint(lip, (.52f + .48f * center) * edge);
                        float line = std::exp(-Square((x - mid) * .235f)) * edge * (.40f + .60f * center);
                        float shine = std::exp(-Square((x - 939.3f) * 1.12f) - Square(side * .138f)) * edge;
                        for (int c = 0; c < 3; ++c)
                        {
                            float tint = pixel[c] / 255.f;
                            float upper = std::clamp((mid - x + 2) / 5.f, 0.f, 1.f);
                            tint *= (1.f - .30f * line) * (1.f + accent * (c == 0 ? .29f : -.23f)) *
                                    (1.f - upper * edge * (c == 0 ? .061f : .11f));
                            pixel[c] = Byte(tint + shine * (.13f + .14f * Value(makeup, "lipGloss")));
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
                        // 外眼角的上睑褶皱在睫毛根部收尾。沿用下睑的衰减会把第二道弧线拉到眉尾。
                        float upper = 854.45f + 3.25f * Square(std::min(along, .84f)) -
                                      1.8f * std::max(along - .83f, 0.f);
                        float wing = std::clamp((side - 21) * .18f, 0.f, 1.f) *
                                     std::clamp((52 - side) * .118f, 0.f, 1.f);
                        float line = std::exp(-Square((x - upper) * (.42f + .055f * std::max(0.f, side - 44)))) * wing;
                        float crease = std::exp(-Square((x - upper + 4.35f) * 1.28f)) * wing *
                                       std::clamp((45 - side) * .18f, 0.f, 1.f);
                        paint(face.Get("eyelashesColor"), .98f * line + .31f * crease);
                        float lower = 862.58f - 3.5f * Square(std::min(.96f, along));
                        float outline = std::exp(-Square((x - lower) * 1.07f)) * wing;
                        paint(face.Get("eyelashesColor"), (.19f + .50f * std::max(0.f, along)) * outline);
                        float water = std::exp(-Square((x - lower - 1.3f) * 1.4f) - Square((side - 32.f) / 7.f));
                        for (int c = 0; c < 3; ++c)
                            pixel[c] = Byte(pixel[c] / 255.f + water * (.14f + .029f * c));
                    }
                    if (fallbackMole)
                    {
                        float dx = (x - 871.f + Slider(mole, 3) * 176.f) / (1.02f + Slider(mole, 1));
                        float dy = (y - 529.25f - Slider(mole, 2) * 184.f) / (.97f + Slider(mole, 0));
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

        // 扩展滑块允许贴花宽高低于零。此时图案只占脸部很小一块区域，
        // 用眼眶上方的局部切平面定位，避免沿整张头部图集展开。
        struct FaceDecal
        {
            float X = 0, Y = 0, Width = 0, Height = 0, Cosine = 1, Sine = 0;
            float Metal = 0, Gloss = 0;
            bool Point = false;

            void Configure(const Parameter &paint, bool point)
            {
                auto &layout = paint.Get("layout");
                if (layout.Children.size() != 4 || paint.Int("layoutId") != 0)
                    return;
                float width = Slider(layout, 0), height = Slider(layout, 1);
                Point = point;
                if (!Point && (width >= -.5f || height >= -.5f))
                    return;
                // 独立圆点按脸部图集的纵横密度控制尺寸，保留卡内指定的偏移和旋转。
                Width = Point ? 1.48f * (1.f + width) : 126.f * std::exp2(2.67f * width);
                Height = Point ? 1.42f * (1.f + height) : 95.f * std::exp2(2.76f * height);
                X = 529.25f + (Slider(layout, 2) + (Point ? .0175f : 0.f)) * 255;
                Y = (Point ? 856.5f : 856.f) - Slider(layout, 3) * 132;
                float angle = (Value(paint, "rotation") - .5f) * 6.2831853f;
                Cosine = std::cos(angle);
                Sine = std::sin(angle);
                Metal = Value(paint, "metallicPower", 0);
                Gloss = Value(paint, "glossPower", 0);
            }

            Vector4 Read(const GpuTextureData *mask, float x, float y, Vector4 tint) const
            {
                float u = .5f + ((y - X) * Cosine - (Y - x) * Sine) / Width;
                float v = .5f + ((y - X) * Sine + (Y - x) * Cosine) / Height;
                if (u < 0 || u >= 1 || v < 0 || v >= 1)
                    return {};
                auto opacity = [&](float s, float t)
                {
                    if (Point)
                    {
                        float r = std::hypot(s - .5f, t - .5f);
                        return std::clamp((.485f - r) / .092f, 0.f, 1.f);
                    }
                    if (!mask)
                        return 0.f;
                    auto p = Sample(*mask, s, t);
                    return p.x * p.w;
                };
                float amount = opacity(u, v);
                if (amount <= 0)
                    return {};
                if (Point)
                    return {tint.x * .93f, tint.y * .93f, tint.z * .93f, amount};
                // 金属贴花保留较暗的底色，按图案内部到边缘的距离放亮细边。
                float du = .27f / Width, dv = .18f / Height;
                float inside = std::min({opacity(u + du, v), opacity(u - du, v),
                                         opacity(u, v + dv), opacity(u, v - dv)});
                float edge = std::clamp(amount - inside, 0.f, 1.f);
                float shine = Metal * (.355f + .26f * Gloss);
                float base = 1 - shine * (1 - edge);
                return {tint.x * base, tint.y * (base + .053f * shine), tint.z * (base + .068f * shine),
                        (.71f + .29f * Gloss) * amount};
            }

            // 导出在底图上烘焙。近景使用局部高分辨率图，按卡内顺序合成预乘的线性颜色和覆盖度。
            void Composite(FaceDecalLayer &layer, const GpuTextureData *paint, const Parameter &color,
                           std::stop_token token) const
            {
                float opacity = Opacity(color);
                if (Width <= 0 || opacity <= 0)
                    return;
                layer.Specular = std::max(layer.Specular, Metal * (.5f + .85f * Gloss));
                const float radius = .5f * std::hypot(Width, Height);
                constexpr int scale = 6, size = 256 * scale;
                int left = std::max(0, int((Y - radius - 728) * scale));
                int right = std::min(size, 1 + int((Y + radius - 728) * scale));
                int top = std::max(0, int((X - radius - 400) * scale));
                int bottom = std::min(size, 1 + int((X + radius - 400) * scale));
                if (left >= right || top >= bottom)
                    return;
                if (!layer.Image)
                {
                    auto map = std::make_shared<GpuTextureData>();
                    map->Name = "face_decal";
                    map->Width = map->Height = size;
                    map->Format = 4;
                    map->Srgb = false;
                    map->Bytes.resize(size_t(map->Width) * map->Height * 4);
                    layer.Image = std::move(map);
                }
                auto &map = *layer.Image;
                auto tint = Color(color);
                for (int y = top; y < bottom; ++y)
                {
                    if (y % 32 == 0)
                        CheckCancelled(token);
                    for (int x = left; x < right; ++x)
                    {
                        auto mark = Read(paint, 728 + (x + .5f) / scale, 400 + (y + .5f) / scale, tint);
                        float a = opacity * mark.w;
                        if (a <= 0)
                            continue;
                        auto dst = map.Bytes.data() + 4 * (y * map.Width + x);
                        auto blend = [&](int k, float v)
                        { dst[k] = Byte(dst[k] / 255.f * (1 - a) + v * a); };
                        blend(0, Square(mark.x));
                        blend(1, Square(mark.y));
                        blend(2, Square(mark.z));
                        blend(3, 1);
                    }
                }
            }
        };

        // 一些 MOD 用痣槽存储成对眼妆。按非透明区域的分布判定，不能把双眼缩成鼻翼两侧的痣。
        enum class EyePaint
        {
            None,
            Shadow,
            Lower,
            Upper
        };

        EyePaint PairedEyes(const GpuTextureData *spot, bool line = false)
        {
            if (!spot)
                return EyePaint::None;
            int left = 0, right = 0, center = 0, other = 0, thin = 0, thick = 0;
            for (int y = 0; y < 192; ++y)
                for (int x = 0; x < 192; ++x)
                {
                    auto c = Sample(*spot, (x + .5f) / 192, (y + .5f) / 192);
                    if (c.x * c.w < .036f)
                        continue;
                    if (y >= 89 && y <= 104 && c.x * c.w <= .51f)
                        ++thin;
                    if (y >= 96 && y <= 112 && c.x * c.w > .51f && x >= 51 && x <= 140)
                        ++thick;
                    if (y < 76 || y > 143 || (line && (y < 89 || y > 112)))
                        ++other;
                    else if (x < 82)
                        ++left;
                    else if (x >= 110)
                        ++right;
                    else
                        ++center;
                }
            const int count = left + right;
            if (std::min(left, right) < 24 || std::min(left, right) <= center + other)
                return EyePaint::None;
            if (!line)
                return EyePaint::Shadow;
            // 下眼线多为细且半透明的弧线。浓眼线的双翼略高，根部接近不透明。
            if (thick > count / 3)
                return EyePaint::Upper;
            return thin >= count * .86f ? EyePaint::Lower : EyePaint::None;
        }
    }

    bool AppearanceMaps::Supports(int category)
    {
        return category == 211 || category == 212 || category == 231 || category == 232 ||
               (category >= 313 && category <= 320) || category == 322 || category == 323 || category == 348;
    }

    bool AppearanceMaps::UsePointPaint(const std::string &property, const std::string &mask)
    {
        // 仅处理随卡清单明确标为圆点的彩绘。未知图案保留缺失信息，已有贴图优先。
        if (mask != "t_mole_000" || (property != "MakeupInfo.PaintID1" && property != "MakeupInfo.PaintID2") ||
            Get(property))
            return false;
        PointPaint[property == "MakeupInfo.PaintID2" ? 1 : 0] = true;
        return true;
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

    void SetHairFinish(GpuMaterialData &material, const Parameter &parameters)
    {
        // 发饰使用第一色槽调节反射强度，第四色槽存放高光色。普通发束有自己的对应字段。
        auto &slots = parameters.Get("colorInfo");
        auto &slot = ItemAt(slots, 0);
        bool accessory = !slots.Children.empty();
        auto &spec = accessory ? ItemAt(slots, 3).Get("color") : parameters.Get("specular");
        auto color = Color(spec, {.5f, .5f, .5f, 1});
        color.w = accessory ? Value(slot, "smoothnessPower") : Value(parameters, "smoothness");
        material.Colors["IndependentHairSpecular"] = color;
        material.Floats["IndependentHairMetal"] =
            accessory ? Value(slot, "metallicPower") : Value(parameters, "metallic");
        material.Floats["IndependentHair"] = 1;
    }

    void AppearanceMaps::SetLipFinish(GpuMaterialData &material, const Parameter &face) const
    {
        const auto &makeup = face.Get("makeup");
        const auto &color = makeup.Get("lipColor");
        auto id = makeup.Int("lipId");
        bool builtin = !Get("MakeupInfo.lipId") && id > 0 && color.Children.size() >= 3;
        auto &f = material.Floats;
        f["IndependentLipGloss"] = Value(makeup, "lipGloss");
        f["IndependentLipStyle"] = builtin && (id == 2 || id == 4 || id == 14) ? float(id) : 0.f;
        f["IndependentLipValue"] = builtin ? Color(color).x : 0.f;
        f["IndependentLipAlpha"] = builtin ? Opacity(color) : 0.f;
    }

    void SetNailPolish(GpuMaterialData &material, const Parameter &body)
    {
        const auto &paint = body.Get("nailColor");
        if (paint.Children.size() < 3)
            return;
        auto color = Color(paint);
        color.w = Opacity(paint);
        material.Colors["IndependentNail"] = color;
        material.Floats["IndependentNailGloss"] = Value(body, "nailGlossPower", .5f);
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

    std::shared_ptr<const GpuTextureData> AppearanceMaps::Skin(GpuTextureData &texture, const Parameter &face,
                                                               std::stop_token token,
                                                               FaceDecalLayer *decals) const
    {
        if (decals)
            *decals = {};
        if (texture.Width != 1024 || texture.Height != 1024)
            return {};
        if (Maps.empty() && !PointPaint[0] && !PointPaint[1])
        {
            Makeup(texture, face, *this);
            return {};
        }
        DoubleResolution(texture);
        auto diffuse = Get("ChaFileFace.skinId"), detail = Get("ChaFileFace.detailId");
        auto normal = Get("ChaFileFace.skinId.NormalMapTex");
        auto occlusion = Get("ChaFileFace.skinId.OcclusionMapTex");
        std::shared_ptr<GpuTextureData> surface;
        if (normal || occlusion)
        {
            // 在同一幅线性图内保存切线空间的两个分量和环境遮蔽。空白区为平面法线、无遮挡。
            surface = std::make_shared<GpuTextureData>();
            surface->Name = "head_surface";
            surface->Format = 4;
            surface->Srgb = false;
            surface->Width = texture.Width;
            surface->Height = texture.Height;
            surface->Bytes.resize(texture.Bytes.size());
            for (size_t i = 0; i < surface->Bytes.size(); i += 4)
            {
                surface->Bytes[i] = surface->Bytes[i + 1] = 128;
                surface->Bytes[i + 3] = 255;
            }
        }
        auto &makeup = face.Get("makeup").Get("paintInfo");
        auto &mole = face.Get("moleLayout");
        auto spot = Get("ChaFileFace.moleId");
        bool eyeMask = PairedEyes(spot) == EyePaint::Shadow;
        std::array<const GpuTextureData *, 2> paints{Get("MakeupInfo.PaintID1"), Get("MakeupInfo.PaintID2")};
        std::array<EyePaint, 2> lids{PairedEyes(paints[0], true), PairedEyes(paints[1], true)};
        std::array<bool, 2> marks{SmallMark(paints[0]), SmallMark(paints[1])};
        std::array<FaceDecal, 2> placement{};
        for (size_t j = 0; j < paints.size(); ++j)
            if ((paints[j] || PointPaint[j]) && !marks[j] && lids[j] == EyePaint::None)
                placement[j].Configure(ItemAt(makeup, j), !paints[j] && PointPaint[j]);
        if (decals)
            for (size_t j = 0; j < placement.size(); ++j)
                if (placement[j].Width > 0)
                    placement[j].Composite(*decals, paints[j], ItemAt(makeup, j).Get("color"), token);
        auto &spotColor = face.Get("moleColor");
        auto &cosmetics = face.Get("makeup");
        auto blush = Get("MakeupInfo.cheekId"), lip = Get("MakeupInfo.lipId"), shadow = Get("MakeupInfo.eyeshadowId");
        for (int row = 415 * 2; row < 644 * 2; ++row)
        {
            if (row % 32 == 0)
                CheckCancelled(token);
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
                if (surface)
                {
                    // 眼眶、鼻翼、唇缝共用皮肤的映射。鼻梁至鼻底略长，唇角缩短，法线随 UV 一起转向。
                    float mouth = std::clamp(1.7f - Square((x - 930.f) / 17.f) - Square(side / 30), 0.f, 1.f);
                    float s = std::lerp(u, .5f + .00288f * side, mouth);
                    float t = v - .007f * nose + .001f * mouth;
                    auto p = surface->Bytes.data() + (size_t(row) * texture.Width + col) * 4;
                    if (normal)
                    {
                        auto n = Sample(*normal, s, t);
                        p[0] = Byte(.5f - .52f * edge * (n.y - .5f));
                        p[1] = Byte(.5f - .52f * edge * (n.x * n.w - .5f));
                    }
                    if (occlusion)
                    {
                        auto ao = Sample(*occlusion, s, t);
                        float cavity = std::max(0.f, 1 - ao.y);
                        float crease = std::clamp((cavity - .039f) / .261f, 0.f, 1.f);
                        float factor =
                            (.078f + .19f * crease * crease * (3 - 2 * crease)) * (1.f - .59f * nose + .52f * mouth);
                        p[2] = Byte(edge * cavity * factor);
                    }
                }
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
                if (lip && std::abs(side) < 26 && x > 911 && x < 949)
                {
                    float center = 930.6f + .48f * Square(side / 21.f);
                    float lipEdge = std::exp(-Square(side / 18.f) - Square((x - center) / 12.5f)) *
                                    std::clamp((26.f - std::abs(side)) * .16f, 0.f, 1.f) *
                                    std::clamp((18.f - std::abs(x - center)) * .17f, 0.f, 1.f);
                    float crease = std::exp(-Square((x - center) / 2.45f));
                    float accent = std::exp(-Square((x - 939.3f) / 1.15f) - Square(side / 7.f));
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
                    if (!paint && !placement[j].Point)
                        continue;
                    auto &p = ItemAt(makeup, j);
                    auto &layout = p.Get("layout");
                    auto &color = p.Get("color");
                    if (placement[j].Width > 0)
                    {
                        auto mark = placement[j].Read(paint, x, y, Color(color));
                        apply(mark, Opacity(color) * mark.w);
                        continue;
                    }
                    if (marks[j])
                    {
                        float xScale = std::max(.08f, .33f + .46f * Slider(layout, 0));
                        float yScale = std::max(.08f, .34f + .46f * Slider(layout, 1));
                        float horizontal = .00335f * side + .612f * Slider(layout, 2);
                        float vertical = (v - .534f) - .659f * Slider(layout, 3);
                        auto mark = Sample(*paint, .5f + horizontal / xScale, .5f + vertical / yScale);
                        apply(Color(color), .62f * Opacity(color) * mark.w * mark.x);
                        continue;
                    }
                    float scaleX = 1 + .56f * Slider(layout, 0), scaleY = 1 + .56f * Slider(layout, 1);
                    if (lids[j] == EyePaint::Upper)
                    {
                        // 弧形眼睑的外缘 UV 越靠近太阳穴越宽，按眼角内外分别控制取样密度。
                        float distance = std::abs(side);
                        float along = .114f + .00425f * (distance - 34) - .00195f * std::max(distance - 45, 0.f);
                        float height = .044f - .0067f * (x - 858);
                        auto stroke = Sample(*paint, .5f + (std::copysign(along, side) - Slider(layout, 2) * .13f) *
                                                               1.27f / scaleX,
                                             .5f + (height - Slider(layout, 3) * .16f) * 1.27f / scaleY);
                        apply(Color(color), Opacity(color) * stroke.w * stroke.x);
                        continue;
                    }
                    bool lower = lids[j] == EyePaint::Lower;
                    auto mask = lower ? Sample(*paint, .5f + ((u - .5f) * 1.32f - Slider(layout, 2) * .17f) / scaleX,
                                               .51f + ((v - .525f) * 1.36f - Slider(layout, 3) * .16f) / scaleY)
                                      : Sample(*paint, .5f + (u - .5f - Slider(layout, 2) * .3f) / scaleX,
                                               .5f + (v - .5f - Slider(layout, 3) * .3f) / scaleY);
                    apply(Color(color), (lower ? .66f : .29f) * Opacity(color) * mask.w * mask.x);
                }
                if (spot)
                {
                    float sx = 1 + Slider(mole, 0), sy = 1 + Slider(mole, 1);
                    float dx = Slider(mole, 2), dy = Slider(mole, 3);
                    if (eyeMask)
                    {
                        // 成对的眼妆以左右眼眶为中心。眼角的 UV 比眼睑中部密，应在眼缘附近压缩纵向范围。
                        float distance = std::abs(side);
                        float horizontal = std::copysign(std::max(0.f, .206f + (distance - 34.5f) * .015f), side);
                        float vertical = (858.7f - x) * .019f + .009f * Square((distance - 34.f) / 10.f);
                        auto mask = Sample(*spot, .5f + (horizontal - dx) * 1.25f / sx,
                                           .588f + (vertical - dy) * 1.25f / sy);
                        apply(Color(spotColor), .41f * mask.x * mask.w * Opacity(spotColor));
                    }
                    else
                    {
                        auto mask = Sample(*spot, .5f + (u - .5f - dx) * 4 / sx, .5f + (v - .42f - dy) * 4 / sy);
                        apply(Color(spotColor), mask.x * mask.w * Opacity(spotColor));
                    }
                }
            }
        }
        Makeup(texture, face, *this);
        return surface;
    }

    // eyelashes02 中的左右眼没有镜像，每一排沿眼睑弯曲。用相同的毛根和毛尖坐标
    // 放置随卡遮罩和弯曲独立网格，保持根部与眼睑接触。
    LashCoordinates LashLayout(float u, float v)
    {
        bool upper = v < (u < .63f ? .589f : .51f);
        if (upper)
        {
            float tip = .038f + 1.13f * Square(u - .389f);
            if (v > tip + .227f)
                v -= .268f;
            float root = .163f + 1.24f * Square(u - .299f);
            return {std::clamp((u - .067f) / .673f, 0.f, .999f),
                    std::clamp((root - v) / std::max(.061f, root - tip), 0.f, 1.f), true};
        }
        float tip = .763f - 1.12f * Square(u - .635f);
        if (v > tip + .040f)
        {
            u -= .043f;
            v -= .207f;
        }
        float root = .648f - 1.15f * Square(u - .621f);
        return {std::clamp((u - .348f) / .59f, 0.f, .999f),
                std::clamp((v - root) / .119f, 0.f, 1.f), false};
    }

    const GpuTextureData *AppearanceMaps::LashMask() const
    {
        auto map = Get("ChaFileFace.eyelashesId");
        if (!map || map->Format != 4 || map->Height < 8 || map->Width != int64_t(map->Height) * 2 ||
            map->Bytes.size() != size_t(map->Width) * map->Height * 4)
            return nullptr;
        return map;
    }

    void AppearanceMaps::PaintLashStrips(GpuTextureData &texture, const Parameter &face, const GpuTextureData &map)
    {
        auto opacity = Opacity(face.Get("eyelashesColor"));
        texture.Width = map.Width;
        texture.Height = map.Height;
        texture.Format = map.Format;
        texture.WrapU = texture.WrapV = 1;
        texture.Bytes.resize(map.Bytes.size());
        for (size_t i = 0; i + 3 < map.Bytes.size(); i += 4)
        {
            auto pixel = texture.Bytes.data() + i;
            auto src = map.Bytes.data() + i;
            float layer = (src[0] / 255.f) * (src[3] / 255.f);
            float v = float(i / 4 / map.Width) / map.Height;
            pixel[0] = pixel[1] = pixel[2] = 183;
            float u = float((i / 4) % map.Width) / map.Width;
            float root = v > .3f ? 1 - EyeRamp((v - .38f) / .27f) : EyeRamp((v - .14f) / .093f);
            // 睫毛图有大块高密度毛根。保留稀疏毛尖，横向展开较密的部分，避免外角成团。
            float feather = EyeRamp((u - .63f) / .32f);
            float gain = (v > .3f ? .906f : .79f) + .13f * root - .098f * feather * (1 - root);
            float coverage = EyeRamp(layer) * .71f + .29f * layer;
            pixel[3] = Byte(opacity * gain * coverage);
        }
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
                    texture.Bytes[at] = Byte(std::pow(.37f * pixels[at] / 255.f + .76f * density / (25.f * 255.f), .74f));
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
                    p[3] = Byte(opacity * std::min(1.f, .81f * strand + .66f * std::sqrt(strand) * mask.x * mask.w));
                }
                else if (texture.Name == "eyelashes02")
                {
                    auto lash = LashLayout(u, v);
                    auto mask = Sample(*map, lash.Along, lash.Upper ? .33f + .65f * lash.Height
                                                                    : .257f * (1 - lash.Height));
                    float strand = p[3] / 255.f;
                    float layer = mask.x * mask.w;
                    float base = lash.Upper ? 1.43f : .69f + .43f * lash.Along;
                    float density = base * (.56f * strand + .91f * std::sqrt(strand) * layer);
                    p[3] = Byte(opacity * std::min(1.f, density));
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
                    p[3] = Byte(opacity * std::min(1.f, density * (upper ? 1.38f : 1.45f)));
                }
                if (brow)
                {
                    // 两侧眉毛在图集内方向相反，眉头和眉梢的短绒逐渐变淡。
                    float along = v > .55f ? 1 - u : u;
                    float inner = std::clamp((.33f - along) / .24f, 0.f, 1.f);
                    float tip = std::clamp((along - .58f) / .28f, 0.f, 1.f);
                    float density = p[3] / 255.f;
                    if (texture.Width > 8 && texture.Height > 8)
                    {
                        float fibers = .074f * std::sin(264.f * along + 153.f * v + 2 * std::sin(40 * along)) +
                                       .061f * std::sin(443.f * along + 176.f * v);
                        density = std::min(opacity, density * (1 + fibers));
                    }
                    p[3] = Byte(density * (1 - .59f * inner - .29f * tip));
                }
            }
    }

    namespace
    {
        // 角膜在虹膜下侧汇聚入射光。用三个通道的亮度差限制增强范围，
        // 无色的眼白与饱和的高光不参与二次着色，左右眼按各自的虹膜坐标计算。
        // 卡片只保存原版瞳孔编号。用局部解析轮廓提供独立图案，MOD 另按自己的透明通道采样。
        float PupilShape(int64_t style, float x, float y)
        {
            const float r = std::sqrt(x * x + y * y);
            auto inside = [](float d) { return EyeRamp(.5f - 6.5f * d); };
            switch (style)
            {
            case 1:
                return inside(std::max(std::abs(x), std::abs(y)) - 1.f);
            case 2:
                return inside(std::max(-y - .813f, .866f * std::abs(x) + .5f * y - .732f));
            case 3:
                return std::max(inside(std::abs(r - 1.12f) - .096f),
                                inside(std::abs(std::abs(x) + std::abs(y) - .576f) - .104f));
            case 4:
            {
                float petal = .81f + .36f * std::cos(3.f * std::atan2(x, y));
                return std::max(inside(r - petal), inside(std::abs(r - 1.43f) - .054f));
            }
            case 5:
                return inside(std::min(std::abs(x), std::abs(y)) - .129f) * inside(r - 1.42f);
            case 6:
                return .57f * std::exp2(-1.16f * r * r * r * r) + .43f * std::exp2(-.63f * r * r);
            case 7:
            {
                float crease = .32f * std::exp(-7 * x * x);
                float lobes = .51f * std::abs(x) + .14f;
                return inside(std::sqrt(x * x + Square(y + lobes - crease)) - 1.14f);
            }
            default:
                return 0;
            }
        }

        void IrisReflection(Vector3 &energy, float u, float v, float radius)
        {
            float spread = std::max({energy.x, energy.y, energy.z}) - std::min({energy.x, energy.y, energy.z});
            float tint = EyeRamp((spread - .001f) / .037f) * EyeRamp((.34f - spread) / .24f);
            float luminance = .22f * energy.x + .63f * energy.y + .15f * energy.z;
            float amber = EyeRamp((energy.x - energy.z - .02f) / .11f) * EyeRamp((energy.y - energy.z - .01f) / .09f);
            float caustic = std::exp2(-8.1f * Square(v - .45f) - 1.7f * u * u);
            float rim = std::exp2(-15 * Square(v + .39f) - 2.8f * u * u);
            float light = 1.11f + .041f * EyeRamp((.27f - v) / .51f) + .10f * rim;
            light *= (1 + .54f * amber * caustic) * (1 + .11f * tint * caustic);
            float ring = .017f * std::exp2(-19.5f * radius * radius) * tint;
            float aperture = EyeRamp((1.03f - radius) / .16f);
            // 虹膜边缘的散射逐渐加强，亮斑保留原始形状，不在瞳孔中心叠加虹膜纹理。
            float lower = EyeRamp((v - .08f) / .54f);
            float pupil = EyeRamp((radius - .31f) / .22f);
            float edge = std::exp2(-61 * Square(radius - .786f));
            float spokes = 0;
            if (aperture * pupil > 0)
            {
                float uv = std::atan2(v, u);
                // 两层放射状纤维随半径弯曲，在瞳孔和虹膜边缘之间形成不等宽的纹理。
                float grain = std::sin(21 * uv + 8 * radius) + .63f * std::sin(49 * uv - 5 * radius);
                float wave = 71 * uv + 3 * radius + .7f * grain;
                spokes = .24f * std::sin(wave) + .17f * std::cos(103 * uv + 4.1f * radius + grain);
                spokes += .105f * grain * std::cos(52 * radius + .41f * grain);
                spokes *= pupil * (.36f + .64f * lower) * (1 - EyeRamp((luminance - .29f) / .37f));
            }
            light *= 1.f + spokes - .103f * caustic * pupil + .121f * edge * lower;
            float pupilEdge = std::exp2(-680.f * Square(radius - .42f)) * lower;
            light *= 1.f + .29f * pupilEdge - .24f * std::exp2(-232.f * Square(radius - .87f));
            ring += .021f * edge * lower + .022f * pupilEdge;
            float sclera = .91f - .093f * EyeRamp((-v - .06f) / .63f);
            auto illuminate = [&](float value, float scatter)
            {
                float pigment = value + .56f * (value - luminance) * tint;
                float white = value * sclera + .014f * (1 - scatter) + .005f * lower;
                return std::lerp(white, std::max(0.f, pigment * light + ring * scatter), aperture);
            };
            energy = {illuminate(energy.x, .26f), illuminate(energy.y, .66f), illuminate(energy.z, 1)};
        }
    }

    void AppearanceMaps::DescribeEyes(const Parameter &face, std::map<std::string, ResourceResolution> &records)
    {
        // 同步时仍保留另一只眼的原始引用和缺件原因，切换为异色瞳时可直接重建。
        const auto &settings = face.Get("pupil");
        MissingPupil.fill(false);
        for (size_t eye = 0; eye < 2; ++eye)
        {
            bool synced = eye == 1 && face.Int("pupilSameSetting", 1);
            const auto &pupil = ItemAt(settings, eye);
            for (bool ink : {false, true})
            {
                std::string key = (ink ? "ChaFileFace.EyeBlack" : "ChaFileFace.Eye") + std::to_string(eye + 1);
                auto field = ink ? "blackId" : "pupilId";
                auto found = records.find(key);
                const bool external = found != records.end() && !found->second.Original.Guid.empty();
                if (!external && (!pupil.Has(field) || synced))
                    continue;
                auto &record = records[key];
                if (!external)
                {
                    auto id = pupil.Int(field);
                    if (id < 0 || id > INT_MAX)
                    {
                        records.erase(key);
                        continue;
                    }
                    record = ResourceResolution::For({"", int(id), ink ? 318 : 317, key});
                    record.State = ResourceState::Builtin;
                }
                record.Slot = int(eye);
                if (synced)
                {
                    if (record.State == ResourceState::Loaded)
                        record.State = ResourceState::Available;
                    record.Display = ResourceDisplay::Inactive;
                    if (!record.Reason.empty())
                        record.Reason += "\n";
                    record.Reason += "左右眼同步，使用左眼的设置。";
                    continue;
                }
                if (Get(key))
                    continue;
                // 没有读到自定义遮罩时不能按相同编号误用内置花纹。
                if (ink)
                    MissingPupil[eye] = external || record.Original.Slot > 7;
                record.Substitute = ink ? (MissingPupil[eye] ? "独立椭圆瞳孔" :
                                                 "独立瞳孔 " + std::to_string(record.Original.Slot))
                                        : "独立放射状虹膜";
                record.Source = "builtin";
                record.Display = ResourceDisplay::Substitute;
                record.FallbackTexture(record.Substitute);
            }
        }
    }

    void AppearanceMaps::Eyes(GpuTextureData &texture, const Parameter &face,
                              std::shared_ptr<GpuTextureData> *cornea, std::stop_token token,
                              std::string_view omit, Json *trace) const
    {
        // 保留高模角膜的透明区域，两个虹膜分别着色，避免把深色瞳孔乘到整个眼白上。
        // 高模眼球共用一张 512 方图，虹膜直径约为 90 像素。先插值角膜的覆盖通道，再采样随卡的高清纹理。
        if (texture.Width == 512 && texture.Height == 512 && texture.Bytes.size() == 512u * 512 * 4 &&
            (Get("ChaFileFace.Eye1") || Get("ChaFileFace.Eye2") || Get("ChaFileFace.hlId")))
            DoubleResolution(texture);
        // 导出继续使用带高光的原图。额外图层 RGB 保存下方的虹膜，A 保存随卡高光的覆盖率。
        // 两图共用原图 UV，几何覆盖始终取原图的透明通道。
        if (cornea)
        {
            auto layer = std::make_shared<GpuTextureData>(texture);
            layer->Name = "cornea";
            for (size_t i = 3; i < layer->Bytes.size(); i += 4)
                layer->Bytes[i] = 0;
            *cornea = std::move(layer);
        }
        const auto &eyes = face.Get("pupil");
        auto glint = Color(face.Get("hlColor"));
        auto &layout = face.Get("hlLayout");
        auto glintMap = Get("ChaFileFace.hlId");
        // 高光图以整只眼睛为范围，布局偏移则以虹膜半径计量。图集的 V 轴向下。
        // 卡内宽高控制的是采样平铺次数。布局过半时缩小采样区域，画面里的光斑变大。
        auto mapping = [](float value, float low, float high)
        {
            return std::lerp(low, high, std::clamp(.5f + value, 0.f, 1.f));
        };
        float sx = 1.f / mapping(Slider(layout, 0), 1.8f, .2f);
        float sy = 1.f / mapping(Slider(layout, 1), 1.8f, .2f);
        float dx = glintMap ? 2.28f * Slider(layout, 2) + .014f + .08f * Slider(layout, 0)
                            : .83f * Slider(layout, 2);
        float dy = glintMap ? 2.22f * Slider(layout, 3) - .257f - .29f * Slider(layout, 1)
                            : -.72f * Slider(layout, 3);
        float angle = (Value(face, "hlTilt") - .5f) * 3.14159265f;
        float cosine = std::cos(angle), sine = std::sin(angle);
        float occlusion = Value(face, "whiteShadowScale");
        for (int side = 0; side < 2; ++side)
        {
            bool second = side && !face.Int("pupilSameSetting", 1);
            auto &pupil = ItemAt(eyes, second ? 1 : 0);
            auto irisMap = Get(second ? "ChaFileFace.Eye2" : "ChaFileFace.Eye1");
            auto pupilMap = Get(second ? "ChaFileFace.EyeBlack2" : "ChaFileFace.EyeBlack1");
            const float direction = side ? -1.f : 1.f;
            auto white = Color(pupil.Get("whiteColor"));
            auto iris = Color(pupil.Get("pupilColor"), {.32f, .24f, .19f, 1});
            auto black = Color(pupil.Get("blackColor"), {.03f, .02f, .02f, 1});
            float opacity = Opacity(pupil.Get("blackColor"));
            float irisOpacity = Opacity(pupil.Get("pupilColor"));
            float high = std::max({black.x, black.y, black.z});
            float saturation = (high - std::min({black.x, black.y, black.z})) / std::max(.05f, high);
            // 两只角膜在独立眼球图集中的中心与 UV 岛中心略有偏差。
            // 分别校准纵向弧度和左右眼的基线，高光、虹膜和竖瞳始终共用该局部坐标。
            float cx = side ? .2845f : .7185f, cy = side ? .708f : .296f;
            auto irisSize = [&](const char *field)
            {
                return 1.f / std::lerp(2.f, .5f, Value(pupil, field));
            };
            // 独立眼球靠近外缘的 UV 伸展较大。以中性半径为基准补偿球面弧长，
            // 使大瞳孔的可见直径也保持连续，不把瞳孔或角膜高光一起放大。
            auto sphere = [](float radius)
            {
                return 1.f + (radius - 1.f) * (radius > 1.f ? .54f : .84f);
            };
            float width = .102f * sphere(irisSize("pupilW"));
            float height = .110f * sphere(irisSize("pupilH"));
            // 瞳孔和虹膜在眼球上是独立的两层，不随对方的宽高一起缩放。
            auto aperture = [&](const char *field)
            {
                return 1.f / std::lerp(4.f, .4f, Value(pupil, field));
            };
            const auto style = MissingPupil[second ? 1 : 0] ? 0 : pupil.Int("blackId");
            const bool oval = !pupilMap && style == 0;
            const bool gradient = !pupilMap && style == 6;
            const bool motif = !pupilMap && style >= 1 && style <= 7;
            float px = (oval ? .0395f : .080f) * aperture("blackW") / width;
            float py = (oval ? .042f : .063f) * aperture("blackH") / height;
            if (motif)
            {
                // 渐变瞳孔在中心最浓，外圈由虹膜透过。超范围滑杆在上限以外仍有响应，
                // 使用渐近半径，防止 UV 缩放穿过零点后翻转。
                auto radius = [&](const char *field)
                {
                    float rate = pupil.Float(field, .5f);
                    rate = std::isfinite(rate) ? std::clamp(rate, -.75f, 3.f) : .5f;
                    float gain = rate < 0 ? .083f / (1 - rate) :
                                 rate <= 1 ? .083f + rate * (.16f + .221f * rate) :
                                 .464f + .254f * (1 - std::exp(-2.36f * (rate - 1.f)));
                    return gain;
                };
                px = .102f * radius("blackW") / width;
                py = .110f * radius("blackH") / height;
            }
            float shift = (Value(face, "pupilY") - .5f) * .09f + .023f;
            float emission = Value(pupil, "pupilEmission", 0);
            float highlightOpacity = Opacity(face.Get("hlColor"));
            if (omit == "texture")
                irisMap = nullptr;
            if (omit == "pigment")
            {
                float grey = .26f * iris.x + .65f * iris.y + .09f * iris.z;
                iris.x = iris.y = iris.z = grey;
            }
            if (omit == "emission")
                emission = 0;
            if (omit == "highlight")
                highlightOpacity = 0;
            if (omit == "opacity")
                irisOpacity = opacity = 1;
            bool packed = omit != "mask" && irisMap && Sample(*irisMap, .5f, .5f).z > .48f;
            float peak = std::max({iris.x, iris.y, iris.z});
            float chroma = peak - std::min({iris.x, iris.y, iris.z});
            // 自发光和普通染色是独立通道。只在有虹膜贴图且染料有饱和度时，按卡片的
            // 高发光量恢复透射色。普通亮色瞳的绝对色差阈值不变。
            float fluorescence = irisMap && omit != "scatter" ? EyeRamp((emission - .65f) / .35f) *
                EyeRamp((chroma / std::max(.05f, peak) - .32f) * 3.f) : 0.f;
            if (trace)
            {
                auto name = [](const GpuTextureData *t) { return t ? t->Name : std::string{}; };
                trace->push_back({{"side", side}, {"sourceEye", second ? 1 : 0}, {"iris", name(irisMap)},
                                  {"pupil", name(pupilMap)}, {"highlight", name(glintMap)}, {"packed", packed},
                                  {"rgb", {iris.x, iris.y, iris.z}}, {"pupilRGB", {black.x, black.y, black.z}},
                                  {"chroma", chroma}, {"emission", emission}, {"irisOpacity", irisOpacity},
                                  {"pupilOpacity", opacity}, {"highlightOpacity", highlightOpacity},
                                  {"scatter", fluorescence}, {"cornea", cornea != nullptr}});
            }
            const auto extent = std::sqrt(.08f);
            const int first = std::max(0, int((cx - extent) * texture.Width));
            const int last = std::min(texture.Width, int((cx + extent) * texture.Width) + 1);
            for (int y = 0; y < texture.Height; ++y)
            {
                if ((y & 31) == 0)
                    CheckCancelled(token);
                for (int x = first; x < last; ++x)
                {
                    float u = (x + .5f) / texture.Width - cx, v = (y + .5f) / texture.Height - cy;
                    if (u * u + v * v > .08f)
                        continue;
                    auto pixel = texture.Bytes.data() + (y * texture.Width + x) * 4;
                    v = .931f * v - .00064f - direction * .00533f;
                    float axis = u / width, level = (v + shift - .001f - direction * .049f * u) / height;
                    float a = axis, b = level;
                    if (irisMap)
                    {
                        a = (axis + .021f * direction) / 1.019f;
                        b = (level + .018f - .016f * direction * axis) / 1.023f;
                    }
                    float r = std::sqrt(a * a + b * b);
                    float center = std::clamp(4.7f * (1.12f - Square(a / px) - Square(b / py)), 0.f, 1.f);
                    if (motif)
                        center = PupilShape(style, a / px, b / py);
                    else if (pupilMap)
                    {
                        // 瞳孔 MOD 可以只在 alpha 中存储纹样，透过空白处能看到虹膜。
                        auto shape = Sample(*pupilMap, .5f - a * .114f / px, .5f - b * .114f / py);
                        center = shape.w;
                    }
                    float edge = std::clamp((1.07f - r) * 8.f, 0.f, 1.f);
                    float light = std::clamp(.96f + b * .39f - .55f * std::clamp((r - .78f) * 6, 0.f, 1.f) +
                                                 .16f * std::sin(67 * std::atan2(b, a) + r * 3),
                                             .26f, 1.6f);
                    float rx = axis - dx, ry = level - dy;
                    if (glintMap)
                        ry -= .055f * direction + .049f * axis;
                    float gx = (cosine * rx + sine * ry) / sx;
                    float gy = (cosine * ry - sine * rx) / sy;
                    float key = std::clamp((.038f - Square(gx - .28f) - Square(gy + .13f)) * 42.f, 0.f, 1.f);
                    float fill = std::clamp((.023f - Square(gx + .42f) - Square(gy - .37f)) * 68.f, 0.f, 1.f);
                    float highlight = .91f * key + .36f * fill;
                    float shine = 0, grain = 0;
                    if (irisMap && r < 1.4f)
                    {
                        // 独立模型眼球的 U 轴向画面左侧增加。R/G 是虹膜细节，B 是虹膜到巩膜的过渡。
                        auto mask = Sample(*irisMap, .5f - a * .243f, .5f - b * .243f);
                        if (packed)
                            edge = mask.z * mask.w;
                        float feather = EyeRamp((r - .29f) / .14f) * EyeRamp((.95f - r) / .16f);
                        grain = (mask.x - mask.y) * feather;
                        shine = mask.y * feather;
                        light = light * .13f + .285f + mask.x * 1.35f + mask.y * .12f;
                    }
                    if (glintMap)
                    {
                        auto mark = Sample(*glintMap, .5f - gx * .293f, .5f - gy * .281f);
                        highlight = std::min(1.f, 1.16f * Square(mark.x * mark.w));
                    }
                    float rim = std::clamp((1 - r) * 5.1f, 0.f, 1.f);
                    light *= (.67f + .33f * rim) * (.87f + emission * .31f);
                    // 上眼睑在巩膜和虹膜上方形成同一条软阴影。眼球往上看时，阴影留在睑缘。
                    float sclera = .92f - std::clamp(1.6f * u * u + v * v, 0.f, .095f) * 3.38f;
                    float shade = 1 - (.52f + .23f * occlusion) * std::clamp(.68f - v * 6.4f, 0.f, 1.f);
                    float limbus = std::exp(-Square((r - .89f) * 5.2f));
                    float top = std::clamp((.28f - b) * 1.25f, 0.f, 1.f);
                    // 外眼角有较多环境反射，内眼角接近泪阜。两侧沿眼球自己的 U 轴镜像。
                    float lateral = side ? a : -a;
                    float corner = std::clamp((-lateral - 1.34f) * 1.43f, 0.f, 1.f);
                    float ambient = .208f * std::clamp((.61f - b) * 1.96f, 0.f, 1.f) +
                                    .154f * std::clamp((lateral - 1.02f) * 1.25f, 0.f, 1.f);
                    // 角膜覆盖整只眼睛，阴影在角膜深处更浓。沿虹膜边缘平滑过渡到巩膜，
                    // 不改变异色瞳的尺寸、瞳孔中心或作者绘制的反光形状。
                    float lens = EyeRamp((1.12f - r) / .21f);
                    float lower = EyeRamp((b - .17f) / .48f);
                    float lid = .937f + .063f * lower;
                    float duskLight = EyeRamp((.15f - b) / .64f);
                    float reflection = highlight * highlightOpacity;
                    reflection *= glintMap ? EyeRamp((1.11f - r) / .34f) * (1.f - .11f * duskLight)
                                           : .945f - .19f * duskLight;
                    // 眼白的侧光靠近虹膜最强，外眦、泪阜和上睑根部仍保留遮挡。
                    float orbit = EyeRamp((std::abs(lateral) - 1.42f) / .70f);
                    float dusk = EyeRamp((.25f - b) / .81f);
                    float sideLight = std::exp2(-3.7f * Square(std::abs(lateral) - 1.36f) - 4 * Square(b - .27f));
                    float whiteLight = (1 - .25f * dusk - .22f * orbit) *
                                       (1 - .21f * lower + .12f * sideLight - .27f * corner);
                    float limbalShadow = std::exp2(-41 * Square(r - .91f));
                    float irisLight = (1 - .40f * limbalShadow - .54f * dusk + .08f * lower) *
                                      (1 - .16f * EyeRamp((r - .37f) / .52f));
                    float fillLight = .013f + .013f * EyeRamp((lateral - 1.17f) / .75f);
                    // 虹膜下半部透光，靠上眼睑的反射随遮挡减弱，窄亮边随瞳孔直径缩放。
                    float diffusion = .005f + .006f * std::exp2(-5 * r * r);
                    float edgeLight = .023f * limbalShadow * (.43f + .71f * lower);
                    float sideFill = EyeRamp((std::abs(lateral) - 1.27f) / .79f);
                    // 角膜外侧接受侧灯，内侧由鼻梁遮挡。用各自眼球的局部坐标，异色瞳的染色和透明度独立。
                    float flank = std::exp2(-3.61f * Square(lateral - 1.4f) - 1.38f * Square(b - .04f));
                    float inner = std::exp2(-6.12f * Square(lateral + 1.17f) - 1.41f * b * b);
                    float upper = EyeRamp((-b - .05f) / .52f);
                    float bottom = std::exp2(-18 * Square(b - .39f) - 6.8f * a * a);
                    float halo = std::exp2(-56 * Square(r - .89f));
                    float sidePower = flank * (.84f - .07f * direction) * (1 - lower);
                    float baseLight = .004f + .013f * std::exp2(-15 * r * r) + .005f * halo;
                    float rimPower = 1 - .10f * std::exp2(-21 * Square(b - .61f) - 7 * a * a);
                    Vector3 fromIris{};
                    auto channel = [&](float w, float i, float k, float h, float tear, float absorption,
                                       float scatterTint, float &transmitted)
                    {
                        float scatter = std::max(b, 0.f) * rim * (.047f + .052f * emission);
                        float tone = i + .41f * (i - std::max({iris.x, iris.y, iris.z}));
                        tone /= 1 + .54f * std::max(0.f, tone - .46f);
                        float pigment = std::max(.012f, tone * light) + scatter;
                        float pupilTint = k * (.41f + saturation * (.60f + .52f * emission));
                        float whiteLevel = (.16f + .80f * shade) * (1 + ambient) * w * sclera;
                        whiteLevel = std::lerp(whiteLevel, tear, .49f * corner);
                        float color = std::lerp(whiteLevel, pigment * shade + .057f, edge * irisOpacity);
                        float tint = pupilTint * (.45f + .74f * shade);
                        if (oval)
                        {
                            // 瞳孔色与虹膜色是两个图层，明色瞳孔在上睑投影中也应保留颜色。
                            float ring = std::clamp((1.52f - Square(a / px) - Square(b / py)) * 3.3f, 0.f, 1.f);
                            color *= 1 - .75f * ring * opacity;
                            tint = k * (1.01f + .39f * shade + .17f * emission);
                        }
                        if (motif)
                        {
                            // 保留反差色瞳孔的色相。低透明度下仍能透出虹膜的放射状纹理。
                            float ink = std::max(.0f, k + .65f * (k - high));
                            tint = ink * (.64f + .28f * shade + .49f * saturation);
                        }
                        color = std::lerp(color, tint, center * opacity * edge);
                        color *= 1 - (.127f * limbus + .103f * top) * edge;
                        float transmission = lid * (1 - .047f * lens * limbus) * std::lerp(.897f, absorption, lens);
                        color *= transmission;
                        color += .014f * emission * lower * lens;
                        // 以线性光近似角膜散射，再还原到眼球贴图的颜色空间。异色瞳分别求值。
                        auto power = Square(std::max(0.f, color));
                        float whitePower = (1.165f * power + fillLight) * whiteLight - .011f * corner * tear;
                        whitePower += sideFill * (.005f + .047f * tear);
                        float irisPower = (power + diffusion) * irisLight + .041f * EyeRamp((power - .062f) / .228f);
                        irisPower = irisPower * (1 - .21f * duskLight) + edgeLight;
                        if (irisMap)
                        {
                            whitePower *= (1 + .29f * flank - .20f * inner - .043f * lower) * (1 - .28f * upper);
                            whitePower += .067f * sidePower + .007f * sideFill;
                            irisPower *= (1 - .21f * upper - .29f * halo) * rimPower;
                            // 绿色通道对应聚光细节，独立于虹膜染料。高光不应在饱和度较高时一起被染色。
                            float focus = .077f * shine * (1 - .43f * upper) + .014f * grain;
                            float arc = std::exp2(-35.f * Square(r - .60f) - 5.2f * a * a) * lower;
                            float caustic = arc * (.008f + std::max(0.f, grain + shine) *
                                                   (.083f + .38f * std::max(0.f, iris.z - iris.x)));
                            irisPower *= 1.23f - .11f * upper - .25f * halo;
                            irisPower += .45f * baseLight + scatterTint * (.016f * bottom + .003f * halo * lower);
                            irisPower += focus * (.28f + scatterTint * .80f + .24f * i);
                            irisPower += caustic * (scatterTint * .43f + Square(i) * 1.26f);
                            irisPower *= 1 - .51f * (1 - EyeRamp((r - .30f) / .22f)) * (1 - center * opacity);
                            whitePower *= 1 + .09f * lower;
                        }
                        if (gradient)
                        {
                            float core = center * opacity;
                            float dye = std::max(.0f, i + .91f * (i - std::max({iris.x, iris.y, iris.z})));
                            float ink = std::max(.0f, k + .71f * (k - high));
                            irisPower *= 1 - .31f * (1 - lower) - .257f * core;
                            irisPower += (.071f + .116f * emission) * Square(dye) * edge * (1 - core) *
                                         (.34f + .66f * lower) * rim * irisOpacity;
                            irisPower += .274f * saturation * Square(ink) * core;
                        }
                        // 亮色虹膜的下缘聚光仍按各通道染料求值，不给瞳孔和巩膜着色。
                        float vivid = EyeRamp((chroma - .32f) * 2.3f) * EyeRamp((i - .39f) * 2.f);
                        irisPower += .59f * vivid * Square(i) * (.34f + .66f * lower) * rim * edge * irisOpacity *
                                     (1 - center * opacity) * (.68f + .32f * emission);
                        if (fluorescence > 0)
                        {
                            float dye = std::max(0.f, i + .82f * (i - peak));
                            float filament = .16f + .84f * std::clamp(shine + grain, 0.f, 1.f);
                            irisPower += fluorescence * Square(dye) * filament * (.46f + 1.32f * lower) *
                                         edge * rim * irisOpacity * (1 - center * opacity);
                        }
                        float surface = std::lerp(whitePower, irisPower, lens);
                        transmitted = surface;
                        if (glintMap)
                        {
                            // 透明角膜上的贴图高光按光能混合，深色瞳孔中也能保留小亮点。
                            return std::lerp(surface, Square(h) * (1.28f - .19f * duskLight),
                                             std::clamp(1.14f * reflection, 0.f, 1.f));
                        }
                        float reflected = (.12f + h) * (.50f + .50f * transmission);
                        return Square(std::lerp(std::sqrt(std::max(0.f, surface)), reflected, reflection));
                    };
                    Vector3 energy{channel(white.x * .92f, iris.x, black.x, glint.x, .51f, .837f, .25f, fromIris.x),
                                   channel(white.y * .94f, iris.y, black.y, glint.y, .219f, .799f, .65f, fromIris.y),
                                   channel(white.z * 1.04f, iris.z, black.z, glint.z, .264f, .852f, .97f, fromIris.z)};
                    if (irisMap)
                        IrisReflection(energy, a, b, r);
                    pixel[0] = Byte(std::sqrt(std::max(0.f, energy.x)));
                    pixel[1] = Byte(std::sqrt(std::max(0.f, energy.y)));
                    pixel[2] = Byte(std::sqrt(std::max(0.f, energy.z)));
                    if (cornea)
                    {
                        auto out = (*cornea)->Bytes.data() + (y * texture.Width + x) * 4;
                        if (reflection > 0)
                        {
                            if (irisMap)
                                IrisReflection(fromIris, a, b, r);
                            out[0] = Byte(std::sqrt(std::max(0.f, fromIris.x)));
                            out[1] = Byte(std::sqrt(std::max(0.f, fromIris.y)));
                            out[2] = Byte(std::sqrt(std::max(0.f, fromIris.z)));
                        }
                        else
                            std::copy_n(pixel, 3, out);
                        out[3] = Byte(reflection);
                    }
                }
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
        std::array<std::array<uint64_t, 3>, 2> sum{};
        unsigned count[2]{};
        unsigned trim[2]{};
        float chest = scene.Bones.at("cf_J_ArmUp00_L")->Position().y - 1.12f;
        float hip = scene.Bones.at("cf_J_Hips")->Position().y - .48f;
        // 一个槽可能拆成多个网格，第一片往往只有扣件。按实际绘制的索引取样，
        // 避免把同一网格另一子材质的 UV 用在当前图集上。
        for (const auto &part : scene.Renderers)
        {
            if (part->Role != "clothes" || (part->Slot != 0 && part->Slot != 1) || !part->Diffuse || !part->Mesh ||
                !part->Part || part->Part->CoveredBySlot >= 0 ||
                (part->Part->Prefab.Bundle == "builtin" && part->Part->Prefab.Asset != "mandarin"))
                continue;
            auto &fabric = *part->Diffuse;
            auto &m = *part->Mesh;
            auto tint = Vector4{1, 1, 1, 1};
            if (!part->Materials.empty() && part->Materials.front()->Colors.contains("_Color"))
                tint = part->Materials.front()->Colors.at("_Color");
            std::vector<bool> drawn(m.VertexCount);
            for (auto &sub : m.Submeshes)
                for (int k = 0; k < sub.IndexCount; ++k)
                    drawn.at(m.Index(size_t(sub.FirstIndex) + k) + sub.BaseVertex) = true;
            for (int i = 0; i < m.VertexCount; ++i)
            {
                if (!drawn[i])
                    continue;
                float y = m.Read(0, i, 1);
                int zone = std::abs(y - hip) < .56f ? 1 : 0;
                if ((!zone && (part->Slot != 0 || std::abs(y - chest) > .74f)) ||
                    std::abs(m.Read(0, i, 0)) > 1.25f || m.Read(0, i, 2) < (zone ? .50f : .82f))
                    continue;
                float u = m.Read(4, i, 0), v = m.Read(4, i, 1);
                auto c = Sample(fabric, u - std::floor(u), v - std::floor(v));
                if (c.w < .68f)
                    continue;
                ++count[zone];
                if (!part->Materials.empty() && part->Materials.front()->Floats.contains("IndependentGilt") &&
                    std::min(c.x, c.y) - c.z > .18f)
                    ++trim[zone];
                sum[zone][0] += Byte(c.x * tint.x);
                sum[zone][1] += Byte(c.y * tint.y);
                sum[zone][2] += Byte(c.z * tint.z);
            }
        }
        constexpr float base[2][3]{{46, 51, 62}, {40, 44, 53}};
        constexpr float shadow[2][3]{{.9f, .85f, .83f}, {.85f, .81f, .80f}};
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
                // 金色绣边和扣件会在窄条织物中占据大部分顶点。内衬选用织物底色，保留遮盖范围。
                if (trim[zone] * 2 > count[zone])
                {
                    auto &fabric = ItemAt(scene.Definition->Clothes.Get("parts"), zone).Get("colorInfo");
                    auto dark = Color(ItemAt(fabric, 0).Get("baseColor"), {.16f, .16f, .16f, 1.f});
                    float channel = j == 0 ? dark.x : j == 1 ? dark.y : dark.z;
                    tone = 26 + 113 * channel;
                }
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

    static GpuTextureData DecodeLayer(const EmbeddedTextureReference &source, TextureLayout layout, int width,
                                      int height, bool premultiply)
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
        // 彩绘先用 WIC 缩放器原生的预乘 BGRA 格式过滤，再显式转换为预乘 RGBA。
        // 缩放器可以更改通道顺序，不能把其输出直接当作输入像素格式读取。
        ComPtr<IWICFormatConverter> premultiplied;
        IWICBitmapSource *image = frame.Get();
        if (premultiply)
        {
            check(factory->CreateFormatConverter(&premultiplied));
            check(premultiplied->Initialize(image, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                             WICBitmapPaletteTypeCustom));
            image = premultiplied.Get();
        }
        ComPtr<IWICBitmapScaler> scaler;
        if (UINT(texture.Width) != w || UINT(texture.Height) != h)
        {
            check(factory->CreateBitmapScaler(&scaler));
            check(scaler->Initialize(image, texture.Width, texture.Height, WICBitmapInterpolationModeFant));
            image = scaler.Get();
        }
        ComPtr<IWICFormatConverter> converted;
        check(factory->CreateFormatConverter(&converted));
        const auto &format = premultiply ? GUID_WICPixelFormat32bppPRGBA : GUID_WICPixelFormat32bppRGBA;
        check(converted->Initialize(image, format, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom));
        texture.Bytes.resize(size_t(texture.Width) * texture.Height * 4);
        check(converted->CopyPixels(nullptr, texture.Width * 4, static_cast<UINT>(texture.Bytes.size()),
                                    texture.Bytes.data()));
        // WIC 从顶行开始解码。随卡网格和包内纹理均从底行开始，材质替换、法线和覆盖图
        // 必须共享这个方向。内置模型的布局和五官重映射仍按原图坐标取样。
        if (layout == TextureLayout::Mod)
        {
            const auto stride = texture.Width * 4;
            for (int y = 0; y < texture.Height / 2; ++y)
            {
                auto first = texture.Bytes.begin() + y * stride;
                auto last = texture.Bytes.begin() + (texture.Height - 1 - y) * stride;
                std::swap_ranges(first, first + stride, last);
            }
        }
        return texture;
    }

    GpuTextureData ImageLayer(const EmbeddedTextureReference &source, TextureLayout layout, int width, int height)
    {
        return DecodeLayer(source, layout, width, height, false);
    }

    namespace
    {
        // 独立头部图集的面部区域旋转了 90 度。按画面中的左右方向采样卡内的非对称图案。
        Vector2 FaceLayerUV(float x, float y, bool emblem)
        {
            auto smooth = [](float t)
            {
                t = std::clamp(t, 0.f, 1.f);
                return t * t * (3 - 2 * t);
            };
            float side = y - 529.25f;
            float row = x - 860;
            float distance = std::abs(side);
            float u = 512 + side * 3;
            float v = 455 + 3 * row;
            if (emblem)
                return {u, v + 20};
            v += 8 * smooth((850 - x) / 26);
            if (std::abs(row) < 39 && distance < 90)
            {
                // 同一张图中眼角、睑缘与颧骨的展开密度不同，分别过渡到两侧的太阳穴。
                float eye = smooth((39 - std::abs(row)) / 28) * smooth((distance - 8) / 14) *
                            smooth((90 - distance) / 41);
                float lid = smooth((39 - std::abs(row)) / 17) * smooth((distance - 4) / 17) *
                            smooth((90 - distance) / 30);
                float along = std::clamp(distance - 34.5f, -13.f, 13.f);
                // 下眼睑的三角形延伸到眼眶内侧。把水线到颧骨之间的图案展开，避免细线落入睫毛背面。
                float rim = smooth((row + 2) / 7) * smooth((20 - row) / 10);
                float cheek = smooth((row - 1.2f) / 8.5f);
                float across = eye * (16.5f + along * 2.12f - 9 * cheek) - lid * (5.4f + .23f * along + 6 * cheek);
                u += std::copysign(1.f, side) * across;
                v += eye * (19 + 2.55f * std::clamp(row, -9.f, 5.f) + .029f * along * along);
                v += lid * (4 - .34f * row + 1.05f * std::clamp(row - 1, 0.f, 13.f) + .07f * along +
                            9 * smooth((1 - row) / 14));
                v -= lid * rim * (11.75f + .056f * along);
            }
            // 与眼妆合并的额纹也要沿眉心向上展开，避免压入上眼睑。
            float center = smooth((28 - distance) / 17) * smooth((-10 - row) / 13);
            u += center * side * .34f;
            v += center * (13 + .54f * (row + 32));
            return {u, v};
        }
    }

    void ApplyLayers(GpuTextureData &texture, CharacterDefinition &definition, const std::string &role, int slot,
                     TextureLayout layout, std::stop_token token, std::shared_ptr<GpuTextureData> *makeup,
                     std::span<uint8_t> patternZones)
    {
        if (role == "head" && makeup)
            makeup->reset();
        constexpr const char *names[]{"ct_clothesTop", "ct_clothesBot", "ct_bra",   "ct_shorts",
                                      "ct_gloves",     "ct_panst",      "ct_socks", "ct_shoes"};
        for (size_t index = 0; index < definition.Overlays.size(); ++index)
        {
            const auto &overlay = definition.Overlays[index];
            if (!overlay.Texture)
                continue;
            if (!(role == "head" && (overlay.Type == 2 || overlay.Type == 4)) &&
                !(role == "body" && (overlay.Type == 1 || overlay.Type == 3)) &&
                !(role == "clothes" && slot >= 0 && slot < 8 && overlay.Name == names[slot]))
                continue;
            CheckCancelled(token);
            try
            {
                bool face = role == "head" && (texture.Width == 1024 || texture.Width == 2048) &&
                            texture.Height == texture.Width;
                auto layer = DecodeLayer(*overlay.Texture, layout, texture.Width, texture.Height, face);
                auto &pixels = layer.Bytes;
                if (face)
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
                    // 保留烘入底图的完整颜色供导出。预览单独保存彩绘及覆盖率，防止肤色散射冲淡眼线。
                    // 只存储实际展开的区域。原点和尺寸与独立渲染器共用同一组 1024 图集坐标。
                    if (makeup && (!*makeup || (*makeup)->Width != 320 * scale || (*makeup)->Height != 352 * scale ||
                                   (*makeup)->Bytes.size() != size_t(320 * scale) * (352 * scale) * 4))
                    {
                        auto map = std::make_shared<GpuTextureData>();
                        map->Name = "face_paint";
                        map->Width = 320 * scale;
                        map->Height = 352 * scale;
                        map->Format = 4;
                        map->Srgb = false;
                        map->Bytes.resize(size_t(map->Width) * map->Height * 4);
                        *makeup = std::move(map);
                    }
                    if (makeup && !emblem)
                        (*makeup)->Name = "face_makeup";
                    for (int y = 360 * scale; y < 700 * scale; ++y)
                    {
                        if (y % 32 == 0)
                            CheckCancelled(token);
                        for (int x = 710 * scale; x < width; ++x)
                        {
                            auto uv = FaceLayerUV((x + .5f) / scale, (y + .5f) / scale, emblem);
                            float u = uv.x * scale, v = uv.y * scale;
                            if (u < 1 || u >= width - 1 || v < 1 || v >= width - 1)
                                continue;
                            float alpha = 0;
                            Vector3 ink{};
                            for (float dy : {-.75f, .75f})
                                for (float dx : {-.75f, .75f})
                                {
                                    auto s = Sample(layer, (u + dx) / width, (v + dy) / width);
                                    alpha += .25f * s.w;
                                    ink.x += .25f * s.x;
                                    ink.y += .25f * s.y;
                                    ink.z += .25f * s.z;
                                }
                            auto dst = texture.Bytes.data() + (y * width + x) * 4;
                            dst[0] = Byte((1 - alpha) * dst[0] / 255.f + ink.x);
                            dst[1] = Byte((1 - alpha) * dst[1] / 255.f + ink.y);
                            dst[2] = Byte((1 - alpha) * dst[2] / 255.f + ink.z);
                            if (makeup && alpha > 0)
                            {
                                auto &map = **makeup;
                                auto at = (y - 352 * scale) * map.Width + (x - 704 * scale);
                                auto paint = map.Bytes.data() + at * 4;
                                paint[0] = Byte((1 - alpha) * paint[0] / 255.f + ink.x);
                                paint[1] = Byte((1 - alpha) * paint[1] / 255.f + ink.y);
                                paint[2] = Byte((1 - alpha) * paint[2] / 255.f + ink.z);
                                paint[3] = Byte((1 - alpha) * paint[3] / 255.f + alpha);
                            }
                        }
                    }
                }
                else if (overlay.Replace && role == "clothes")
                {
                    texture.Bytes = std::move(pixels);
                    std::fill(patternZones.begin(), patternZones.end(), uint8_t{0});
                }
                else
                    for (size_t i = 0; i < pixels.size(); i += 4)
                    {
                        int a = pixels[i + 3];
                        if (a == 255 && i / 4 < patternZones.size())
                            patternZones[i / 4] = 0;
                        for (size_t c = i; c < i + 3; ++c)
                            texture.Bytes[c] =
                                static_cast<uint8_t>((texture.Bytes[c] * (255 - a) + pixels[c] * a + 127) / 255);
                    }
                definition.UsedOverlays.insert(index);
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &e)
            {
                definition.Diagnostics.push_back("覆盖图未应用 " + overlay.Name + " " + e.what());
            }
        }
    }
}
