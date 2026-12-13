#include "Character/IndependentTexture.h"
#include "Character/IndependentAppearance.h"
#include <array>
#include <cmath>
#include <cstring>

#pragma warning(push, 0)
#define BCDECDEF static inline
#define BCDEC_IMPLEMENTATION
#include "ThirdParty/Bcdec/bcdec.h"
#undef BCDEC_IMPLEMENTATION
#undef BCDECDEF
#pragma warning(pop)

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
            if (format == 25)
            {
                // 染色、发梢渐变和导出需要在 CPU 上访问像素。最后一行或列可能不足 4 个像素。
                uint64_t block[2];
                std::memcpy(block, src, sizeof(block));
                uint8_t rgba[64];
                bcdec_bc7(block, rgba, 16);
                for (int y = 0; y < h; ++y)
                    std::memcpy(dst + y * stride, rgba + y * 16, w * 4);
                return;
            }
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

        // 导出成配饰的发片可能直接带有染好颜色的底图。只按透明度处理发丝，保留原图和同组的帽子。
        enum class OpacityRange
        {
            Solid,
            Veil,
            Cutout
        };

        OpacityRange TextureOpacity(const GpuTextureData &image)
        {
            if (image.Width < 16 || image.Height < 16)
                return OpacityRange::Solid;
            int solid = 0, clear = 0, partial = 0;
            for (int i = 0; i < 48; ++i)
                for (int j = 0; j < 48; ++j)
                {
                    int x = image.Width * (i * 2 + 1) / 96;
                    int y = image.Height * (j * 2 + 1) / 96;
                    auto alpha = image.Bytes[4 * (size_t(y) * image.Width + x) + 3];
                    solid += alpha > 96;
                    clear += alpha < 24;
                    partial += alpha > 48 && alpha < 215;
                }
            if (clear > 200 && solid > 50)
                return OpacityRange::Cutout;
            return partial > 1100 ? OpacityRange::Veil : OpacityRange::Solid;
        }

        // 有些 MOD 直接携带有颜色的发片。在不透明的发丝上检查三个通道，
        // 排除纯色遮罩和仅含透明度、底色为黑的图集。
        bool PaintedStrands(const GpuTextureData &image)
        {
            int visible = 0, shaded = 0;
            for (int i = 0; i < 64; ++i)
                for (int j = 0; j < 64; ++j)
                {
                    int x = image.Width * (2 * i + 1) / 128, y = image.Height * (2 * j + 1) / 128;
                    auto p = image.Bytes.data() + (size_t(y) * image.Width + x) * 4;
                    if (p[3] < 128)
                        continue;
                    ++visible;
                    int hi = std::max({p[0], p[1], p[2]}), lo = std::min({p[0], p[1], p[2]});
                    shaded += lo > 20 && hi < 246 && hi - lo < 133;
                }
            return shaded >= 24 && shaded * 2 > visible;
        }

        std::string MaterialName(std::string name)
        {
            for (size_t pos; (pos = name.find("(Instance)")) != std::string::npos;)
                name.erase(pos, 10);
            auto start = name.find_first_not_of(" \t\r\n");
            return start == std::string::npos ? "" : name.substr(start, name.find_last_not_of(" \t\r\n") - start + 1);
        }

        // 先解析区域设置，再统一生成染色与表面属性贴图。Material Editor 保存的第四区不一定在 colorInfo 中。
        struct DyeRegions
        {
            std::array<Vector4, 4> Tint{};
            std::array<Vector3, 4> Finish{};
            bool Override = false;
        };

        DyeRegions RegionsFor(const Parameter &colors, const std::string &field, const GpuMaterialData &material,
                              const CharacterDefinition &definition, const std::string &role, int slot)
        {
            DyeRegions regions;
            auto read = [&](int index, const char *key, const std::string &fallback, float neutral, float maximum)
            {
                float value = ItemAt(colors, index).Float(key, -1);
                if (!std::isfinite(value) || value < 0)
                    value = material.Floats.contains(fallback) ? material.Floats.at(fallback) : neutral;
                return std::isfinite(value) ? std::clamp(value, 0.f, maximum) : neutral;
            };
            auto name = MaterialName(material.Name);
            for (int i = 0; i < 4; ++i)
            {
                auto suffix = i ? std::to_string(i + 1) : "";
                auto tint = "_Color" + suffix, metal = "_Metallic" + suffix, gloss = "_Glossiness" + suffix;
                auto base = material.Colors.contains(tint) ? material.Colors.at(tint) : Vector4{1, 1, 1, 1};
                auto &color = regions.Tint[i] = Color(ItemAt(colors, i).Get(field), base);
                auto &finish = regions.Finish[i];
                finish = {read(i, "metallicPower", metal, 0, 5), read(i, "glossPower", gloss, .24f, 1), 0};
                for (auto &edit : definition.MaterialEdits)
                {
                    if (edit.ObjectType != (role == "clothes" ? 1 : 2) || edit.Slot != slot ||
                        edit.Name != name || name.empty())
                        continue;
                    if (edit.Kind == "color" && edit.Property == tint && edit.Values.size() >= 3)
                    {
                        auto channel = [&](int j)
                        {
                            float c = edit.Values[j];
                            return std::isfinite(c) ? std::clamp(c, 0.f, 1.f) : 1.f;
                        };
                        color = {channel(0), channel(1), channel(2), 1};
                        regions.Override = true;
                    }
                    if (edit.Kind == "float" && std::isfinite(edit.Number) &&
                        (edit.Property == metal || edit.Property == gloss))
                    {
                        if (edit.Property == metal)
                            finish.x = std::clamp(edit.Number, 0.f, 5.f);
                        else
                            finish.y = std::clamp(edit.Number, 0.f, 1.f);
                        regions.Override = true;
                    }
                }
                // 分区先拆开基础金属度和扩展滑块，再插值。否则极亮的镶边会把附近面料也变成金属。
                finish.z = 1.f - .25f * std::max(0.f, finish.x - 1.f);
                finish.x = std::min(finish.x, 1.f);
            }
            return regions;
        }

        // 各染色区还有独立的光泽和金属度。保留它们的混合边界，不能把主色区的光泽套到所有布料和镶边上。
        std::shared_ptr<const GpuTextureData> FinishMap(const GpuTextureData &mask, const DyeRegions &regions,
                                                        std::stop_token token)
        {
            auto &values = regions.Finish;
            auto map = std::make_shared<GpuTextureData>();
            map->Name = mask.Name + ".finish";
            map->Width = std::min(512, mask.Width);
            map->Height = std::min(512, mask.Height);
            map->Format = 4;
            map->Srgb = false;
            map->WrapU = mask.WrapU;
            map->WrapV = mask.WrapV;
            map->Bytes.resize(size_t(map->Width) * map->Height * 4);
            for (int y = 0; y < map->Height; ++y)
            {
                if ((y & 63) == 0)
                    CheckCancelled(token);
                int row = (2 * y + 1) * mask.Height / (2 * map->Height) * mask.Width;
                for (int x = 0; x < map->Width; ++x)
                {
                    auto m = mask.Bytes.data() + 4 * (row + (2 * x + 1) * mask.Width / (2 * map->Width));
                    int sum = m[0] + m[1] + m[2];
                    auto encode = [&](float Vector3::*channel)
                    {
                        float value = values[0].*channel * std::max(0, 255 - sum) + values[1].*channel * m[0] +
                                      values[2].*channel * m[1] + values[3].*channel * m[2];
                        return uint8_t(value * 255 / std::max(255, sum) + .5f);
                    };
                    auto p = map->Bytes.data() + 4 * (y * map->Width + x);
                    p[0] = encode(&Vector3::x);
                    p[1] = encode(&Vector3::y);
                    p[3] = encode(&Vector3::z);
                }
            }
            return map;
        }

        // 遮蔽仅影响环境光。打包到已有的材质贴图 B 通道中，保留原始漫反射供导出和重新打光。
        void Occlusion(Surface &surface, const GpuTextureData &source, int channel, std::stop_token token)
        {
            auto &base = surface.Finish;
            auto map = std::make_shared<GpuTextureData>();
            map->Name = base ? base->Name : source.Name + ".occlusion";
            map->Width = std::max(base ? base->Width : 1, std::min(source.Width, 512));
            map->Height = std::max(base ? base->Height : 1, std::min(source.Height, 512));
            map->Format = 4;
            map->Srgb = false;
            map->WrapU = base ? base->WrapU : source.WrapU;
            map->WrapV = base ? base->WrapV : source.WrapV;
            map->Bytes.resize(size_t(map->Width) * map->Height * 4);
            for (int y = 0; y < map->Height; ++y)
            {
                if ((y & 63) == 0)
                    CheckCancelled(token);
                for (int x = 0; x < map->Width; ++x)
                {
                    auto pixel = [&](const GpuTextureData &image)
                    {
                        auto row = (2 * y + 1) * image.Height / (2 * map->Height);
                        auto col = (2 * x + 1) * image.Width / (2 * map->Width);
                        return image.Bytes.data() + 4 * (row * image.Width + col);
                    };
                    auto p = map->Bytes.data() + 4 * (y * map->Width + x);
                    p[3] = 255;
                    if (base)
                        std::memcpy(p, pixel(*base), 4);
                    p[2] = 255 - pixel(source)[channel];
                }
            }
            if (!base)
                surface.Material->Floats["IndependentOcclusionOnly"] = 1;
            base = std::move(map);
        }

        void PaintMaterial(GpuTextureData &texture, const GpuTextureData &mask, const DyeRegions &regions,
                           std::stop_token token)
        {
            std::array<Vector4, 4> tints{};
            for (int i = 0; i < 4; ++i)
            {
                auto color = regions.Tint[i];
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

    GpuTextureData Rgba(GpuTextureData texture, int preferredSize)
    {
        int w = texture.Width, h = texture.Height;
        const int format = texture.Format;
        if (w < 1 || h < 1 || w > 8192 || h > 8192 || texture.Dimension != 2 || texture.ImageCount != 1)
            throw std::runtime_error("不支持的贴图尺寸");
        auto &bytes = texture.Bytes;
        // 皮肤和妆容最终合成至独立图集。优先解码素材已有的较小 mip 层，
        // 避免为一张 8K 法线贴图额外分配 256 MiB。未存储完整后续层时仍可解码最高分辨率。
        if (preferredSize > 0 && texture.MipCount > 1)
        {
            auto levelSize = [&](int x, int y)
            {
                if (format == 10 || format == 12 || format == 25 || format == 26 || format == 27)
                    return size_t((x + 3) / 4) * ((y + 3) / 4) * (format == 10 || format == 26 ? 8 : 16);
                return size_t(x) * y * (format == 1 ? 1 : format == 3 ? 3 : 4);
            };
            size_t offset = 0;
            for (int i = 1; i < texture.MipCount && std::min(w, h) / 2 >= preferredSize; ++i)
            {
                size_t next = offset + levelSize(w, h);
                if (next + levelSize(w / 2, h / 2) > bytes.size())
                    break;
                offset = next;
                w /= 2;
                h /= 2;
            }
            if (offset)
            {
                bytes = Bytes(bytes.begin() + offset, bytes.begin() + offset + levelSize(w, h));
                texture.Width = w;
                texture.Height = h;
            }
        }
        auto size = size_t(w) * h;
        auto require = [&](size_t length)
        {
            if (bytes.size() < length)
                throw std::runtime_error("材质贴图数据不完整");
        };
        if (format == 10 || format == 12 || format == 25 || format == 26 || format == 27)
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

    std::optional<GpuTextureData> NamedTexture(NativeGpuAssetReader &reader, const std::string &name, int preferredSize)
    {
        if (!name.empty() && name != "0" && name != "-")
            if (auto id = reader.TryFind(name, 28); id && id->PathId && !id->FileId)
                return Rgba(reader.Texture(id->PathId), preferredSize);
        return {};
    }

    std::shared_ptr<const GpuTextureData>
    ApplyDyeMask(GpuTextureData &texture, const GpuTextureData &mask, GpuMaterialData &material,
                 const Parameter &colors, const CharacterDefinition &definition, const std::string &role, int slot,
                 std::stop_token token)
    {
        auto valid = [](const GpuTextureData &data)
        {
            return data.Format == 4 && data.Width > 0 && data.Width <= 8192 && data.Height > 0 &&
                   data.Height <= 8192 && data.Bytes.size() >= size_t(data.Width) * data.Height * 4;
        };
        if (!valid(texture) || !valid(mask))
            throw std::runtime_error("服饰染色图尺寸或格式无效");
        auto field = role == "clothes" ? "baseColor" : "color";
        auto regions = RegionsFor(colors, field, material, definition, role, slot);
        PaintMaterial(texture, mask, regions, token);
        if (regions.Override)
            material.Floats["IndependentDyeRegions"] = 1;
        material.Colors["_Color"] = {1, 1, 1, 1};
        return colors.Children.size() > 1 || regions.Override ? FinishMap(mask, regions, token) : nullptr;
    }

    void ApplyMaterialEdits(Surface &surface, CharacterDefinition &definition, const std::string &role, int slot,
                            std::stop_token token)
    {
        if (definition.MaterialEdits.empty())
            return;
        auto &material = *surface.Material;
        int type = role == "hair" ? 3 : role == "clothes" ? 1 : 2;
        auto name = MaterialName(material.Name);
        if (name.empty())
            return;
        for (auto &edit : definition.MaterialEdits)
        {
            if (edit.ObjectType != type || edit.Slot != slot || edit.Name != name)
                continue;
            CheckCancelled(token);
            if (material.Floats.contains("IndependentDyeRegions") &&
                (edit.Property == "_Color" || edit.Property == "_Metallic" || edit.Property == "_Glossiness"))
                continue;
            if (edit.Kind == "queue" && std::isfinite(edit.Number) && edit.Number >= -1 && edit.Number <= 5000)
                material.Queue = int(edit.Number);
            if (edit.Kind == "color" &&
                (edit.Property == "_Color" || edit.Property == "_BaseColor" || edit.Property == "_EmissionColor") &&
                edit.Values.size() >= 3)
            {
                auto channel = [&](int i)
                {
                    return std::isfinite(edit.Values.at(i)) ? std::clamp(edit.Values.at(i), 0.f, 1.f) : 1.f;
                };
                material.Colors[edit.Property == "_EmissionColor" ? "_EmissionColor" : "_Color"] = {
                    channel(0), channel(1), channel(2), 1};
            }
            else if (edit.Kind == "float" && std::isfinite(edit.Number))
            {
                if (edit.Property == "_Glossiness" || edit.Property == "_Smoothness")
                    material.Floats["IndependentGloss"] = std::clamp(edit.Number, 0.f, 1.f);
                if (edit.Property == "_Metallic")
                    material.Floats["IndependentMetal"] = std::clamp(edit.Number, 0.f, 1.f);
                if (edit.Property == "_ExGloss")
                    material.Floats["IndependentExtraGloss"] = std::clamp(edit.Number, 0.f, 1.f);
                if (edit.Property == "_Cutoff")
                    material.Floats["IndependentCutoff"] = std::clamp(edit.Number, 0.f, 1.f);
                if (edit.Property == "_EmissionStrength")
                    material.Floats["IndependentEmission"] = std::clamp(edit.Number, 0.f, 4.f);
                if (edit.Property == "_OcclusionStrength")
                    material.Floats["_OcclusionStrength"] = std::clamp(edit.Number, 0.f, 1.f);
                if (edit.Property == "_Mode" && edit.Number >= 0 && edit.Number <= 3)
                    material.Floats["_Mode"] = edit.Number;
            }
            else if (edit.Kind == "texture" && edit.Texture &&
                     (edit.Property == "_MainTex" || edit.Property == "_BumpMap" || edit.Property == "_NormalMap" ||
                      edit.Property == "_MetallicGlossMap" || edit.Property == "_OcclusionMap"))
            {
                try
                {
                    auto image = std::make_shared<GpuTextureData>(ImageLayer(*edit.Texture));
                    image->Name = name + edit.Property;
                    image->Srgb = edit.Property == "_MainTex";
                    if (image->Srgb)
                        surface.Texture = image;
                    else if (edit.Property == "_BumpMap" || edit.Property == "_NormalMap")
                        surface.Normal = image;
                    else if (edit.Property == "_OcclusionMap")
                        Occlusion(surface, *image, 1, token);
                    else
                        surface.Properties = image;
                }
                catch (const Cancelled &)
                {
                    throw;
                }
                catch (const std::exception &e)
                {
                    definition.Diagnostics.push_back("材质贴图未应用 " + name + " " + edit.Property + " " + e.what());
                }
            }
        }
    }

    std::string DyeMaskName(const NativeAssetEntry &entry, std::string_view material, std::string_view texture)
    {
        if (texture.empty() || texture == "0" || texture == "-")
            return {};
        // 名称查找与资源包的索引一致。多片共用一张图集时先按材质序号消歧。
        auto matches = [&](std::string_view key)
        {
            auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : int(c); };
            auto value = entry.Get(key);
            return std::equal(value.begin(), value.end(), texture.begin(), texture.end(),
                              [&](char a, char b) { return fold(a) == fold(b); });
        };
        if (material.size() >= 2 && (material[0] == 'm' || material[0] == 'M') &&
            (material.size() == 2 || material[2] == '_' || material[2] == ' '))
        {
            if (material[1] == '2' && matches("MainTex02"))
                return entry.Get("ColorMask02Tex");
            if (material[1] == '3' && matches("MainTex03"))
                return entry.Get("ColorMask03Tex");
        }
        if (matches("MainTex"))
            return entry.Get("ColorMaskTex");
        if (matches("MainTex02"))
            return entry.Get("ColorMask02Tex");
        if (matches("MainTex03"))
            return entry.Get("ColorMask03Tex");
        return {};
    }

    Surface LoadSurface(NativeGpuAssetReader &reader, const GpuAssetPointer &pointer, const NativeAssetEntry &entry,
                        CharacterDefinition &definition, const Parameter &parameters, const std::string &role, int slot,
                        int ornament, std::stop_token token)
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
        std::shared_ptr<const GpuTextureData> finish;
        auto opacity = role == "accessory" || ornament >= 0 ? TextureOpacity(*tex) : OpacityRange::Solid;
        if (opacity == OpacityRange::Veil)
            mat->Floats["IndependentVeil"] = 1;
        std::string name = tex->Name;
        for (auto &c : name)
            if (c >= 'A' && c <= 'Z')
                c = char(c - 'A' + 'a');
        // 发箍、金属夹等有独立底图，只有发束才按发根、发梢对 RGB 通道重染。
        if (ornament >= 0 && main && opacity == OpacityRange::Solid)
        {
            mat->Floats["IndependentOrnament"] = 1;
            mat->Colors["_Color"] = Color(ItemAt(parameters.Get("acsColorInfo"), ornament).Get("color"));
        }
        else if (!hair && opacity == OpacityRange::Cutout && name.find("hair") != std::string::npos)
        {
            mat->Floats["IndependentHair"] = 1;
            mat->Colors["_Color"] = {1, 1, 1, 1};
        }
        else if (hair)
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
                        float taper = std::max(t - .73f, 0.f) * 3.34f;
                        float fibers = .24f * std::sin(88.f * u + 2.f * t);
                        pixel[3] = uint8_t(255 * std::clamp(.84f + strand * .36f + fibers - taper, 0.f, 1.f));
                    }
            }
            // 彩色发束图中的通道用作发根、发干和发梢遮罩。将染色烘入贴图，导出模型也使用同一发色。
            auto base = role == "hair" ? Color(parameters.Get("baseColor")) : Color(ItemAt(colors, 0).Get("color"));
            auto dark = Color(parameters.Get("topColor"), base), light = Color(parameters.Get("underColor"), base);
            if (ornament >= 0)
                dark = light = base = Color(ItemAt(parameters.Get("acsColorInfo"), ornament).Get("color"), base);
            float chroma = std::max({base.x, base.y, base.z}) - std::min({base.x, base.y, base.z});
            float saturation = std::clamp(chroma * 2.7f, 0.f, 1.f);
            float high = std::max({base.x, base.y, base.z});
            bool painted = main && role == "hair" && definition.Hair.Int("shaderType") == 0 &&
                           high - chroma >= .88f && PaintedStrands(*tex);
            for (size_t i = 0; i < tex->Bytes.size(); i += 4)
            {
                if (i % 262144 == 0)
                    CheckCancelled(token);
                auto p = tex->Bytes.data() + i;
                if (painted)
                {
                    float neutral = p[0] * .28f + p[1] * .53f + p[2] * .19f;
                    auto dye = [neutral](uint8_t value, float c)
                    {
                        float strand = std::lerp(neutral, float(value), .31f);
                        return uint8_t(std::clamp((strand * .96f + 21.f) * c, 0.f, 255.f) + .5f);
                    };
                    p[0] = dye(p[0], base.x);
                    p[1] = dye(p[1], base.y);
                    p[2] = dye(p[2], base.z);
                    continue;
                }
                float root = std::max(0.f, (float(p[0]) - p[2]) / 255.f);
                float tip = std::max(0.f, (float(p[2]) - p[0]) / 255.f);
                // 只有透明度的发片有时把 RGB 留黑。黑底不能把浅发染成暗灰。
                float value = .95f + (.26f * p[0] + .46f * p[1] + .28f * p[2]) * (.20f / 255.f);
                value -= saturation * (.21f - .19f * p[1] / 255.f);
                auto dye = [&](float Vector4::*channel)
                {
                    auto c = std::lerp(base.*channel, dark.*channel, .68f * root);
                    c = std::lerp(c, light.*channel, .56f * tip);
                    float tone = c - saturation * .38f * std::max(0.f, high - c);
                    if (high < .11f)
                        tone = std::max(tone, .115f - .35f * high);
                    return uint8_t(std::clamp(tone * value, 0.f, 1.f) * 255.f + .5f);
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
            auto maskName = DyeMaskName(entry, mat->Name, tex->Name);
            // 一个预制件内的不同衣片可能各自携带材质，条目里的主遮罩只适合配对的底图。
            auto mask = NamedTexture(reader, maskName);
            if (!mask)
                mask = texture("_ColorMask");
            if (mask)
                finish = ApplyDyeMask(*tex, *mask, *mat, colors, definition, role, slot, token);
            else if (!entry.Get("MainTex").empty() && (!main || tex->Name == entry.Get("MainTex")))
                mat->Colors["_Color"] = Color(ItemAt(colors, 0).Get(field));
            else if (mat->Colors.contains("_BaseColor") && !mat->Colors.contains("_Color"))
                mat->Colors["_Color"] = mat->Colors.at("_BaseColor");
            if (!mask && main && entry.Get("MainTex").empty())
                mat->Floats["IndependentUndyed"] = 1;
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
        if (!properties)
            properties = map("_MetalicGlossMap");
        if (!normal)
            normal = map("_NormalMap");
        Surface result{std::move(tex), std::move(mat), std::move(normal), std::move(properties), std::move(finish)};
        if (auto it = result.Material->Textures.find("_OcclusionMap"); it != result.Material->Textures.end())
        {
            auto ptr = it->second.Texture;
            try
            {
                if (ptr.PathId && !ptr.FileId && reader.AssetClass(ptr.PathId) == 28)
                {
                    auto image = reader.Texture(ptr.PathId);
                    int channel = image.Format == 26 ? 0 : image.Format == 1 ? 3 : 1;
                    Occlusion(result, Rgba(std::move(image), 512), channel, token);
                }
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &e)
            {
                definition.Diagnostics.push_back("遮蔽贴图未应用 " + result.Material->Name + " " + e.what());
            }
        }
        ApplyMaterialEdits(result, definition, role, slot, token);
        ApplyLayers(*result.Texture, definition, role, slot, token);
        return result;
    }
}
