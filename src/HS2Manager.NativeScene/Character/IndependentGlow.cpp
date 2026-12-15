#include "Character/IndependentTexture.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace hs2::independent
{
    namespace
    {
        Vector4 LayerUV(const GpuMaterialData &material, const std::string &key)
        {
            Vector4 uv{1, 1, 0, 0};
            if (auto it = material.Textures.find(key); it != material.Textures.end())
            {
                auto &binding = it->second;
                if (std::abs(binding.Scale.x) <= 4096 && std::abs(binding.Scale.y) <= 4096 &&
                    std::abs(binding.Offset.x) <= 65536 && std::abs(binding.Offset.y) <= 65536)
                    uv = {binding.Scale.x, binding.Scale.y, binding.Offset.x, binding.Offset.y};
            }
            return uv;
        }
    }

    bool ApplyGlowMask(GpuTextureData &texture, const GpuTextureData &mask, GpuMaterialData &material,
                       std::stop_token token)
    {
        // 特效常把一张细小的亮纹遮罩和低分辨率的色带叠在同一块布上。以遮罩分辨率为准，
        // 即使色带完全不透明，黑色遮罩也不能遮住下层的衣料或在角色上投影。
        auto &values = material.Floats;
        if (!HasRgbaPixels(texture) || !HasRgbaPixels(mask) || !values.contains("_Blend2") || values.at("_Blend2") != 1 ||
            !values.contains("_Emission") || !std::isfinite(values.at("_Emission")))
            return false;
        // 单独的发光贴图自带颜色，普通噪声图只有红通道是亮度。彩色发光纹理取最亮通道
        // 为覆盖度，余下的通道只贡献色相，避免预乘两次或把蓝色和绿色纹路变成黑色。
        const bool colored = values.contains("_SeparateEmission") && values.at("_SeparateEmission") == 2;
        int width = std::max(texture.Width, mask.Width), height = std::max(texture.Height, mask.Height);
        if (int64_t(width) * height > 16777216)
            return false;
        Bytes output(size_t(width) * height * 4);
        for (int y = 0; y < height; ++y)
        {
            if (y % 64 == 0)
                CheckCancelled(token);
            for (int x = 0; x < width; ++x)
            {
                auto sample = [&](const GpuTextureData &input)
                {
                    int row = (2 * y + 1) * input.Height / (2 * height);
                    int col = (2 * x + 1) * input.Width / (2 * width);
                    return input.Bytes.data() + (row * input.Width + col) * 4;
                };
                auto src = sample(texture), coverage = sample(mask);
                auto pixel = output.data() + 4 * (y * width + x);
                int level = colored ? std::max({coverage[0], coverage[1], coverage[2]}) : coverage[0];
                if (colored && level > 0)
                    for (int k = 0; k < 3; ++k)
                        pixel[k] = uint8_t((src[k] * coverage[k] + level / 2) / level);
                else
                    std::copy_n(src, 3, pixel);
                pixel[3] = uint8_t((src[3] * level * coverage[3] + 32512) / 65025);
            }
        }
        texture.Width = width;
        texture.Height = height;
        texture.Bytes = std::move(output);
        texture.MipCount = 1;
        values["IndependentGlow"] = std::clamp(values.at("_Emission"), 0.f, 6.f);
        return true;
    }

    bool PrepareGlow(Surface &surface, GpuTextureData mask, std::string_view maskProperty, std::stop_token token)
    {
        if (!surface.Texture || !surface.Material)
            return false;
        auto &material = *surface.Material;
        auto speed = material.Colors.find("_SpeedMainTexUVNoiseZW");
        auto rate = [](float v) { return std::isfinite(v) ? std::clamp(v, -32.f, 32.f) : 0.f; };
        Vector4 scroll{};
        if (speed != material.Colors.end())
        {
            auto v = speed->second;
            scroll = {rate(v.x), rate(v.y), rate(v.z), rate(v.w)};
        }
        auto colorUV = LayerUV(material, "_MainTex");
        auto maskUV = LayerUV(material, std::string(maskProperty));
        auto identity = [](Vector4 v) { return v.x == 1 && v.y == 1 && v.z == 0 && v.w == 0; };
        if (!scroll.x && !scroll.y && !scroll.z && !scroll.w && identity(colorUV) && identity(maskUV))
            return ApplyGlowMask(*surface.Texture, mask, material, token);

        // 为 FBX 和不支持分层采样的路径保留静态合成图。实时渲染分开采样，
        // 不在每一帧重新缩放主贴图，也不会让固定的花纹随色带移动。
        auto baked = std::make_shared<GpuTextureData>(*surface.Texture);
        if (!ApplyGlowMask(*baked, mask, material, token))
            return false;
        auto layer = std::make_shared<NativeGlowLayer>();
        layer->Color = std::move(surface.Texture);
        mask.Srgb = false;
        layer->Mask = std::make_shared<GpuTextureData>(std::move(mask));
        layer->Speed = scroll;
        layer->ColorUV = colorUV;
        layer->MaskUV = maskUV;
        auto &values = material.Floats;
        layer->ColoredMask = values.contains("_SeparateEmission") && values.at("_SeparateEmission") == 2;
        surface.Texture = std::move(baked);
        surface.GlowLayer = std::move(layer);
        return true;
    }

    bool IsGradientGlow(const GpuMaterialData &material)
    {
        for (auto key : {"SHAPE2_ON", "COLORRAMPGRAD_ON", "COLORRAMP_ON", "ADDITIVECONFIG_ON"})
            if (std::find(material.Keywords.begin(), material.Keywords.end(), key) == material.Keywords.end())
                return false;
        return true;
    }

    namespace
    {
        // 导出使用与着色器一致的线性亮度。两张形状图分别平铺，色带只在两端之间取样。
        float ShapeLight(uint8_t sample, Vector4 shape)
        {
            static const auto linear = []
            {
                std::array<float, 256> table{};
                for (size_t i = 0; i < table.size(); ++i)
                {
                    float s = float(i) / 255;
                    table[i] = s <= .04045f ? s / 12.92f : std::pow((s + .055f) / 1.055f, 2.4f);
                }
                return table;
            }();
            return std::clamp((linear[sample] - .5f) * shape.y + .5f + shape.x, 0.f, 1.f);
        }

        const uint8_t *RepeatSample(const GpuTextureData &image, Vector4 uv, float u, float v)
        {
            auto wrap = [](float t, int size) { return std::min(size - 1, int((t - std::floor(t)) * size)); };
            int x = wrap(u * uv.x + uv.z, image.Width), y = wrap(v * uv.y + uv.w, image.Height);
            return image.Bytes.data() + 4 * (y * image.Width + x);
        }

        std::shared_ptr<GpuTextureData> BakeRamp(const NativeGlowLayer &layer, std::stop_token token)
        {
            const auto &source = *layer.Color, &mask = *layer.Mask, &ramp = *layer.Ramp;
            auto result = std::make_shared<GpuTextureData>();
            result->Name = source.Name;
            result->Format = 4;
            auto extent = [](int size, float scale)
            {
                return int(std::min(2048.f, std::max(1.f, std::abs(scale)) * size));
            };
            int width = std::max(extent(source.Width, layer.ColorUV.x), extent(mask.Width, layer.MaskUV.x));
            int height = std::max(extent(source.Height, layer.ColorUV.y), extent(mask.Height, layer.MaskUV.y));
            result->Width = width;
            result->Height = height;
            float weight = std::sqrt(layer.Shape.w * layer.Shape2.w);
            result->Bytes.resize(size_t(width) * height * 4);
            for (int y = 0; y < height; ++y)
            {
                if (y % 64 == 0)
                    CheckCancelled(token);
                for (int x = 0; x < width; ++x)
                {
                    float u = (x + .5f) / width, v = (y + .5f) / height;
                    auto a = RepeatSample(source, layer.ColorUV, u, v);
                    auto b = RepeatSample(mask, layer.MaskUV, u, v);
                    float intensity = ShapeLight(a[0], layer.Shape) * ShapeLight(b[0], layer.Shape2);
                    float index = std::min(1.f, intensity * weight);
                    float alpha = std::min(1.f, intensity * layer.Shape.z * layer.Shape2.z * layer.Alpha);
                    auto tint = ramp.Bytes.data() + 4 * int(index * (ramp.Width - 1) + .5f);
                    auto out = result->Bytes.data() + 4 * (y * width + x);
                    std::copy_n(tint, 3, out);
                    out[3] = uint8_t(alpha * a[3] * b[3] * tint[3] / 65025.f + .5f);
                }
            }
            return result;
        }
    }

    bool PrepareGradientGlow(Surface &surface, GpuTextureData mask, GpuTextureData ramp, std::stop_token token)
    {
        if (!surface.Material || !IsGradientGlow(*surface.Material) || !surface.Texture ||
            !HasRgbaPixels(*surface.Texture) || !HasRgbaPixels(mask) || !HasRgbaPixels(ramp) ||
            ramp.Height != 1 || ramp.Width <= 1 || size_t(mask.Width) * mask.Height > 16 * 1024 * 1024 ||
            size_t(surface.Texture->Width) * surface.Texture->Height > 16 * 1024 * 1024)
            return false;
        CheckCancelled(token);
        auto &material = *surface.Material;
        auto value = [&](const std::string &key, float fallback, float min, float max)
        {
            auto it = material.Floats.find(key);
            return it != material.Floats.end() && std::isfinite(it->second) ? std::clamp(it->second, min, max)
                                                                          : fallback;
        };
        auto shape = [&](const std::string &name)
        {
            return Vector4{value(name + "Brightness", 0, -1, 1), value(name + "Contrast", 1, 0, 6),
                           value(name + "AlphaWeight", 1, 0, 6), value(name + "ColorWeight", 1, 0, 6)};
        };
        auto layer = std::make_shared<NativeGlowLayer>();
        layer->ColorUV = LayerUV(material, "_MainTex");
        layer->MaskUV = LayerUV(material, "_Shape2Tex");
        layer->Shape = shape("_Shape");
        layer->Shape2 = shape("_Shape2");
        layer->Alpha = value("_Alpha", 1, 0, 1);
        layer->Speed = {value("_ShapeXSpeed", 0, -32, 32), value("_ShapeYSpeed", 0, -32, 32),
                        value("_Shape2XSpeed", 0, -32, 32), value("_Shape2YSpeed", 0, -32, 32)};
        mask.Srgb = ramp.Srgb = true;
        layer->Color = surface.Texture;
        layer->Mask = std::make_shared<GpuTextureData>(std::move(mask));
        layer->Ramp = std::make_shared<GpuTextureData>(std::move(ramp));
        auto image = BakeRamp(*layer, token);
        material.Floats["IndependentGlow"] = value("_GlowGlobal", 1, 0, 6);
        surface.Texture = std::move(image);
        surface.GlowLayer = std::move(layer);
        return true;
    }
}
