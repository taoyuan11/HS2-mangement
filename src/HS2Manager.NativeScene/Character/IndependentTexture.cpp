#include "Character/IndependentTexture.h"
#include "Character/IndependentAppearance.h"
#include <array>
#include <cmath>
#include <cstring>

namespace hs2::independent
{
    namespace
    {
        using Pixel = std::array<uint8_t, 4>;

        Pixel Rgb565(uint16_t v)
        {
            auto r = v >> 11, g = (v >> 5) & 63, b = v & 31;
            return {uint8_t((r << 3) | (r >> 2)), uint8_t((g << 2) | (g >> 4)), uint8_t((b << 3) | (b >> 2)), 255};
        }

        // BC3 的透明度和 BC4/5 的单色通道采用相同的 3 位索引。
        struct ChannelBlock
        {
            std::array<uint8_t, 8> Values{};
            uint64_t Bits = 0;

            void Decode(const uint8_t *data)
            {
                Values[0] = data[0];
                Values[1] = data[1];
                Values[7] = 255;
                int n = Values[0] > Values[1] ? 7 : 5;
                for (int i = 1; i < n; ++i)
                    Values[i + 1] = uint8_t(((n - i) * Values[0] + i * Values[1] + n / 2) / n);
                std::memcpy(&Bits, data + 2, 6);
            }

            uint8_t Get(int x, int y) const
            {
                return Values[(Bits >> (3 * (y * 4 + x))) & 7];
            }
        };

        void DecodeBlock(const uint8_t *src, int format, uint8_t *dst, int stride, int w, int h)
        {
            ChannelBlock channel;
            if (format == 26 || format == 27)
            {
                channel.Decode(src);
                ChannelBlock green;
                if (format == 27)
                    green.Decode(src + 8);
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                    {
                        Pixel p{channel.Get(x, y), green.Get(x, y), 0, 255};
                        std::memcpy(dst + y * stride + x * 4, p.data(), 4);
                    }
                return;
            }
            bool dxt5 = format == 12;
            if (dxt5)
            {
                channel.Decode(src);
                src += 8;
            }
            uint16_t a = src[0] | (src[1] << 8), b = src[2] | (src[3] << 8);
            std::array<Pixel, 4> table{Rgb565(a), Rgb565(b)};
            for (int i = 0; i < 3; ++i)
            {
                int x = table[0][i], y = table[1][i];
                if (dxt5 || a > b)
                {
                    table[2][i] = uint8_t((x * 2 + y + 1) / 3);
                    table[3][i] = uint8_t((x + y * 2 + 1) / 3);
                    table[3][3] = 255;
                }
                else
                    table[2][i] = uint8_t((x + y) / 2);
                table[2][3] = 255;
            }
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                {
                    auto p = table[(src[4 + y] >> (2 * x)) & 3];
                    if (dxt5)
                        p[3] = channel.Get(x, y);
                    std::memcpy(dst + y * stride + x * 4, p.data(), 4);
                }
        }

        void PaintMaterial(GpuTextureData &texture, const GpuTextureData &mask, const Parameter &colors,
                           const std::string &field, std::stop_token token)
        {
            std::array<Vector4, 4> tints{};
            for (int i = 0; i < 4; ++i)
            {
                auto color = Color(ItemAt(colors, i).Get(field));
                // 染色区在漫反射底图上相乘。对饱和的中间色作补偿，保留黑白区域和原有明暗细节。
                float high = std::max({color.x, color.y, color.z}), low = std::min({color.x, color.y, color.z});
                float chroma = std::min(1.f, 2 * (high - low));
                float midtone = .11f + .89f * std::min(1.f, low * 6.f);
                float vibrance = chroma * std::clamp(low * 5.f, 0.f, 1.f);
                auto dye = [&](float v)
                {
                    // 高光较亮的彩色布料在灰底图上容易丢失饱和度，按通道保留主色与辅色的对比。
                    float value =
                        v + chroma * (.47f * v * (1 - high) + 1.12f * midtone * v * std::max(0.f, v - low) * (1 - v));
                    float ratio = std::max(0.f, v - low) / std::max(.001f, high - low);
                    value += vibrance * (.45f * std::sqrt(ratio) * (1 - v) - .05f * (1 - ratio));
                    return std::clamp(value, 0.f, 1.f);
                };
                tints[i] = {dye(color.x), dye(color.y), dye(color.z), 1};
            }
            // HS2 的黑底是主色，RGB 分别标记第二、第三和第四分区。
            for (int y = 0; y < texture.Height; ++y)
            {
                if ((y & 63) == 0)
                    CheckCancelled(token);
                const auto row = (y * mask.Height / texture.Height) * mask.Width;
                for (int x = 0; x < texture.Width; ++x)
                {
                    auto m = mask.Bytes.data() + 4 * (row + x * mask.Width / texture.Width);
                    int sum = m[0] + m[1] + m[2];
                    auto p = texture.Bytes.data() + 4 * (y * texture.Width + x);
                    auto tint = [&](float Vector4::*channel)
                    {
                        float v = (tints[0].*channel * std::max(0, 255 - sum) + tints[1].*channel * m[0] +
                                   tints[2].*channel * m[1] + tints[3].*channel * m[2]) /
                                  std::max(255, sum);
                        return std::max(.055f, v);
                    };
                    p[0] = uint8_t(p[0] * tint(&Vector4::x) + .5f);
                    p[1] = uint8_t(p[1] * tint(&Vector4::y) + .5f);
                    p[2] = uint8_t(p[2] * tint(&Vector4::z) + .5f);
                }
            }
        }
    }

    GpuTextureData Rgba(GpuTextureData texture)
    {
        const int w = texture.Width, h = texture.Height, format = texture.Format;
        if (w < 1 || h < 1 || w > 8192 || h > 8192 || texture.Dimension != 2 || texture.ImageCount != 1)
            throw std::runtime_error("不支持的贴图尺寸");
        auto &bytes = texture.Bytes;
        auto size = size_t(w) * h;
        auto require = [&](size_t length)
        {
            if (bytes.size() < length)
                throw std::runtime_error("材质贴图数据不完整");
        };
        if (format == 10 || format == 12 || format == 26 || format == 27)
        {
            int step = format == 10 || format == 26 ? 8 : 16;
            require(size_t((w + 3) / 4) * ((h + 3) / 4) * step);
            Bytes result(size * 4);
            auto src = bytes.data();
            for (int y = 0; y < h; y += 4)
                for (int x = 0; x < w; x += 4, src += step)
                    DecodeBlock(src, format, result.data() + (y * w + x) * 4, w * 4, std::min(4, w - x),
                                std::min(4, h - y));
            bytes = std::move(result);
        }
        else if (format == 1 || format == 3 || format == 4 || format == 5 || format == 14)
        {
            int step = format == 1 ? 1 : format == 3 ? 3 : 4;
            require(size * step);
            bytes.resize(size * 4);
            if (format != 4)
                for (size_t i = size; i-- > 0;)
                {
                    auto src = bytes.data() + i * step;
                    auto dst = bytes.data() + i * 4;
                    Pixel color{};
                    if (format == 1)
                        color = {255, 255, 255, src[0]};
                    if (format == 3)
                        color = {src[0], src[1], src[2], 255};
                    if (format == 5)
                        color = {src[1], src[2], src[3], src[0]};
                    if (format == 14)
                        color = {src[2], src[1], src[0], src[3]};
                    std::memcpy(dst, color.data(), 4);
                }
        }
        else
            throw std::runtime_error("不支持的材质格式 " + std::to_string(format));
        texture.Format = 4;
        texture.MipCount = 1;
        return texture;
    }

    std::optional<GpuTextureData> NamedTexture(NativeGpuAssetReader &reader, const std::string &name)
    {
        if (!name.empty() && name != "0" && name != "-")
            if (auto id = reader.TryFind(name, 28); id && id->PathId && !id->FileId)
                return Rgba(reader.Texture(id->PathId));
        return {};
    }

    void ApplyMaterialEdits(Surface &surface, CharacterDefinition &definition, const std::string &role, int slot,
                            std::stop_token token)
    {
        if (definition.MaterialEdits.empty())
            return;
        auto &material = *surface.Material;
        int type = role == "hair" ? 3 : role == "clothes" ? 1 : 2;
        auto name = material.Name;
        for (size_t pos; (pos = name.find("(Instance)")) != std::string::npos;)
            name.erase(pos, 10);
        auto start = name.find_first_not_of(" \t\r\n");
        if (start == std::string::npos)
            return;
        name = name.substr(start, name.find_last_not_of(" \t\r\n") - start + 1);
        for (auto &edit : definition.MaterialEdits)
        {
            if (edit.ObjectType != type || edit.Slot != slot || edit.Name != name)
                continue;
            CheckCancelled(token);
            if (edit.Kind == "color" && edit.Property == "_Color" && edit.Values.size() >= 3)
            {
                auto channel = [&](int i)
                {
                    return std::isfinite(edit.Values.at(i)) ? std::clamp(edit.Values.at(i), 0.f, 1.f) : 1.f;
                };
                material.Colors["_Color"] = {channel(0), channel(1), channel(2), 1};
            }
            else if (edit.Kind == "float" && std::isfinite(edit.Number))
            {
                if (edit.Property == "_Glossiness" || edit.Property == "_Smoothness")
                    material.Floats["IndependentGloss"] = std::clamp(edit.Number, 0.f, 1.f);
                if (edit.Property == "_Metallic")
                    material.Floats["IndependentMetal"] = std::clamp(edit.Number, 0.f, 1.f);
            }
            else if (edit.Kind == "texture" && edit.Texture &&
                     (edit.Property == "_MainTex" || edit.Property == "_BumpMap" ||
                      edit.Property == "_MetallicGlossMap"))
            {
                try
                {
                    auto image = std::make_shared<GpuTextureData>(ImageLayer(*edit.Texture));
                    image->Name = name + edit.Property;
                    image->Srgb = edit.Property == "_MainTex";
                    if (image->Srgb)
                        surface.Texture = image;
                    else if (edit.Property == "_BumpMap")
                        surface.Normal = image;
                    else
                        surface.Properties = image;
                }
                catch (const std::exception &e)
                {
                    definition.Diagnostics.push_back("材质贴图未应用 " + name + " " + edit.Property + " " + e.what());
                }
            }
        }
    }

    Surface LoadSurface(NativeGpuAssetReader &reader, const GpuAssetPointer &pointer, const NativeAssetEntry &entry,
                        CharacterDefinition &definition, const Parameter &parameters, const std::string &role, int slot,
                        std::stop_token token)
    {
        auto mat = std::make_shared<GpuMaterialData>();
        if (pointer.PathId && !pointer.FileId)
            *mat = reader.Material(pointer.PathId);
        auto texture = [&](const std::string &name) -> std::optional<GpuTextureData>
        {
            if (auto it = mat->Textures.find(name); it != mat->Textures.end())
            {
                auto ptr = it->second.Texture;
                if (ptr.PathId && !ptr.FileId && reader.AssetClass(ptr.PathId) == 28)
                    return Rgba(reader.Texture(ptr.PathId));
            }
            return {};
        };
        auto main = texture("_MainTex");
        if (!main)
            main = NamedTexture(reader, entry.Get("MainTex"));
        bool hair = role == "hair" || (role == "accessory" && !entry.Get("TexD").empty() && entry.Get("TexD") != "0");
        if (!main && hair)
            main = NamedTexture(reader, entry.Get(definition.Hair.Int("shaderType") == 0 ? "TexD" : "TexC"));
        auto tex = std::make_shared<GpuTextureData>();
        if (main)
            *tex = std::move(*main);
        else
        {
            tex->Width = tex->Height = 1;
            tex->Format = 4;
            tex->Name = mat->Name;
            tex->Bytes = {255, 255, 255, 255};
        }
        tex->Srgb = true;
        auto &colors = parameters.Get("colorInfo");
        if (hair)
        {
            mat->Floats["IndependentHair"] = 1;
            if (!main)
            {
                // 发饰可能只引用原始程序中的公共发丝纹理。依照发束 UV 生成有尖梢的发丝透明度。
                tex->Width = tex->Height = 512;
                tex->Bytes.resize(size_t(tex->Width) * tex->Height * 4);
                for (int y = 0; y < tex->Height; ++y)
                    for (int x = 0; x < tex->Width; ++x)
                    {
                        float t = y / 512.f, u = x / 512.f;
                        float strand = std::sin((u + .013f * t) * 551.f) + .5f * std::sin((u - .017f * t) * 259.f);
                        auto pixel = tex->Bytes.data() + 4 * (y * 512 + x);
                        pixel[0] = pixel[1] = pixel[2] = uint8_t(127.f + 49.f * strand);
                        pixel[3] =
                            uint8_t(std::clamp(.36f + strand * .42f - std::max(t - .39f, 0.f) * 1.17f, .0f, 1.f) * 255);
                    }
            }
            // 彩色发束图中的通道用作发根、发干和发梢遮罩。将染色烘入贴图，导出模型也使用同一发色。
            auto base = role == "hair" ? Color(parameters.Get("baseColor")) : Color(ItemAt(colors, 0).Get("color"));
            auto dark = Color(parameters.Get("topColor"), base), light = Color(parameters.Get("underColor"), base);
            for (size_t i = 0; i < tex->Bytes.size(); i += 4)
            {
                if (i % 262144 == 0)
                    CheckCancelled(token);
                auto p = tex->Bytes.data() + i;
                float root = std::max(0.f, (float(p[0]) - p[2]) / 255.f);
                float tip = std::max(0.f, (float(p[2]) - p[0]) / 255.f);
                float value = .61f + (.26f * p[0] + .46f * p[1] + .28f * p[2]) * (.57f / 255.f);
                auto dye = [&](float Vector4::*channel)
                {
                    auto c = std::lerp(base.*channel, dark.*channel, .68f * root);
                    c = std::lerp(c, light.*channel, .56f * tip);
                    return uint8_t(std::clamp(c * value, 0.f, 1.f) * 255.f + .5f);
                };
                p[0] = dye(&Vector4::x);
                p[1] = dye(&Vector4::y);
                p[2] = dye(&Vector4::z);
            }
            mat->Colors["_Color"] = {1, 1, 1, 1};
        }
        else
        {
            auto field = role == "clothes" ? "baseColor" : "color";
            auto maskName = entry.Get("ColorMaskTex");
            if (tex->Name == entry.Get("MainTex02"))
                maskName = entry.Get("ColorMask02Tex");
            else if (tex->Name == entry.Get("MainTex03"))
                maskName = entry.Get("ColorMask03Tex");
            auto mask = NamedTexture(reader, maskName);
            if (!mask)
                mask = texture("_ColorMask");
            if (mask)
            {
                PaintMaterial(*tex, *mask, colors, field, token);
                mat->Colors["_Color"] = {1, 1, 1, 1};
            }
            else if (!entry.Get("MainTex").empty())
                mat->Colors["_Color"] = Color(ItemAt(colors, 0).Get(field));
        }
        mat->Colors.try_emplace("_Color", Vector4{1, 1, 1, 1});
        auto map = [&](const std::string &key) -> std::shared_ptr<const GpuTextureData>
        {
            auto it = mat->Textures.find(key);
            if (it == mat->Textures.end())
                return {};
            auto ptr = it->second.Texture;
            if (!ptr.PathId || ptr.FileId)
                return {};
            try
            {
                if (reader.AssetClass(ptr.PathId) != 28)
                    return {};
                auto data = reader.Texture(ptr.PathId);
                if (data.Dimension != 2 || data.ImageCount != 1 || data.Width <= 0 || data.Height <= 0 ||
                    data.Width > 8192 || data.Height > 8192 || data.Bytes.size() > 64 * 1024 * 1024)
                    return {};
                if (data.Format != 10 && data.Format != 12 && data.Format != 4 && data.Format != 25 &&
                    data.Format != 26 && data.Format != 27)
                    data = Rgba(std::move(data));
                data.Srgb = false;
                return std::make_shared<GpuTextureData>(std::move(data));
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &)
            {
                CheckCancelled(token);
                return {};
            }
        };
        auto normal = map("_BumpMap"), properties = map("_MetallicGlossMap");
        Surface result{std::move(tex), std::move(mat), std::move(normal), std::move(properties)};
        ApplyMaterialEdits(result, definition, role, slot, token);
        ApplyLayers(*result.Texture, definition, role, slot, token);
        return result;
    }
}
