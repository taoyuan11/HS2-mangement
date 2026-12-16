#include "Character/IndependentTexture.h"
#include "Character/IndependentTransmission.h"
#include "Character/IndependentAppearance.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <set>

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

        // 原始 GPU 纹理可以在同包的材质之间共享；通道解释由每个材质单独保留。
        constexpr std::array PackedMaps{"_MetGlossAndAO", "_MetallicRoughMap", "_RMA", "_MetallicSmoothnessMap"};

        float SurfaceChannels(std::string_view key)
        {
            for (size_t i = 0; i < PackedMaps.size(); ++i)
                if (key == PackedMaps[i])
                    return float(i + 3);
            return 0;
        }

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

        struct StrandChannels
        {
            int Count = 0;
            double Red = 0, Green = 0, RR = 0, GG = 0, RG = 0;

            void Add(uint8_t r, uint8_t g)
            {
                ++Count;
                Red += r;
                Green += g;
                RR += r * r;
                GG += g * g;
                RG += r * g;
            }

            bool Independent() const
            {
                if (Count == 0)
                    return false;
                double r2 = RR - Red * Red / Count, g2 = GG - Green * Green / Count;
                return std::min(r2, g2) >= 900. * Count &&
                       std::abs(RG - Red * Green / Count) <= .27 * std::sqrt(r2 * g2);
            }
        };

        enum class StrandMap
        {
            Mask,
            Painted,
            Ids
        };

        // 部分 MOD 将独立的发束编号写入 RGB。在不透明处排除纯色遮罩、黑底图和相关的彩绘明暗。
        StrandMap ClassifyStrands(const GpuTextureData &image)
        {
            StrandChannels rg, gb, br;
            int shaded = 0, clear = 0, neutral = 0;
            for (int i = 0; i < 64; ++i)
                for (int j = 0; j < 64; ++j)
                {
                    int x = image.Width * (2 * i + 1) / 128, y = image.Height * (2 * j + 1) / 128;
                    auto p = image.Bytes.data() + (size_t(y) * image.Width + x) * 4;
                    clear += p[3] < 23;
                    if (p[3] < 128)
                        continue;
                    rg.Add(p[0], p[1]);
                    gb.Add(p[1], p[2]);
                    br.Add(p[2], p[0]);
                    int hi = std::max({p[0], p[1], p[2]}), lo = std::min({p[0], p[1], p[2]});
                    shaded += lo > 20 && hi < 246 && hi - lo < 133;
                    neutral += hi - lo < 12 && lo > 139;
                }
            // 白色或银灰色遮罩的 RGB 是发缕的明暗。保留独立染色区，
            // 避免在发色变浅后突然把灰度识别为已有颜色的彩绘贴图。
            if (shaded < 24 || shaded * 2 <= rg.Count || (clear > 200 && neutral * 10 >= rg.Count * 9))
                return StrandMap::Mask;
            if (clear >= 320 && rg.Count >= 245 && rg.Independent() && gb.Independent() && br.Independent())
                return StrandMap::Ids;
            return StrandMap::Painted;
        }

        // 比较透明通道在两条纹理轴上的变化，沿变化小的一轴计算发束切线。
        std::pair<int, int> AlphaVariation(const GpuTextureData &image)
        {
            int du = 0, dv = 0;
            for (int y = 0; y < 64; ++y)
                for (int x = 0; x < 64; ++x)
                {
                    int row = (image.Height - 1) * (2 * y + 1) / 128;
                    int col = (image.Width - 1) * (2 * x + 1) / 128;
                    auto alpha = image.Bytes.data() + 4 * (row * image.Width + col) + 3;
                    du += std::abs(alpha[0] - alpha[4]);
                    dv += std::abs(alpha[0] - alpha[4 * image.Width]);
                }
            return {du, dv};
        }

        bool HorizontalStrands(const GpuTextureData &image)
        {
            auto [du, dv] = AlphaVariation(image);
            return dv > 2 * du && dv > 4096;
        }

        bool PaintedLocks(const GpuTextureData &image, const GpuMaterialData &material)
        {
            // 仅有彩绘底图的发片需要密集且方向一致的透明细线。金属头饰、贴花和普通染色图集不满足此条件。
            if (image.Format != 4 || image.Width < 128 || image.Height < 128 ||
                image.Bytes.size() < size_t(image.Width) * image.Height * 4)
                return false;
            for (const auto &[name, binding] : material.Textures)
                if (name != "_MainTex" && binding.Texture.PathId)
                    return false;
            auto [du, dv] = AlphaVariation(image);
            return std::max(du, dv) > 4096 && std::max(du, dv) > 2 * std::min(du, dv) &&
                   ClassifyStrands(image) == StrandMap::Painted;
        }

        // Material Editor 支持 HDR 色。对非法值逐通道回退，避免一个过亮的通道把其余通道也变成白色。
        Vector4 EditedColor(const MaterialEdit &edit)
        {
            auto channel = [&](int index)
            {
                float value = edit.Values.at(index);
                return std::isfinite(value) ? std::clamp(value, 0.f, 16.f) : 1.f;
            };
            return {channel(0), channel(1), channel(2), edit.Values.size() < 4 ? 1.f : std::min(channel(3), 1.f)};
        }

        Vector4 DyeColor(const Parameter &input, Vector4 fallback = {1, 1, 1, 1})
        {
            auto value = Color(input, fallback);
            float alpha = input.Children.size() >= 4 ? float(input.Children[3].Number) : 1.f;
            value.w = std::isfinite(alpha) ? std::clamp(alpha, 0.f, 1.f) : 1.f;
            return value;
        }

        // 先解析区域设置，再统一生成染色与表面属性贴图。Material Editor 保存的第四区不一定在 colorInfo 中。
        struct DyeRegions
        {
            std::array<Vector4, 4> Tint{};
            std::array<Vector3, 4> Finish{};
            bool Override = false;
            int Background = -1;

            // 有的遮罩在一个全满的底色通道上再画另一色，不是互斥色区。
            // 花纹覆盖时扣除对应的底色，边缘依然按覆盖率插值。颜色、光泽、透明度要使用相同的权重。
            std::array<int, 3> Weights(const uint8_t *mask) const
            {
                std::array<int, 3> weights{mask[0], mask[1], mask[2]};
                if (Background >= 0)
                    weights[Background] = std::max(0, 510 - weights[0] - weights[1] - weights[2]);
                return weights;
            }
        };

        int MaskBackground(const GpuTextureData &mask, std::stop_token token)
        {
            int background = 7, present = 0;
            for (size_t i = 0, n = size_t(mask.Width) * mask.Height * 4; i < n; i += 4)
            {
                if (i % 262144 == 0)
                    CheckCancelled(token);
                for (int c = 0; c < 3; ++c)
                {
                    if (mask.Bytes[i + c] != 255)
                        background &= ~(1 << c);
                    if (mask.Bytes[i + c] > 4)
                        present |= 1 << c;
                }
                if (!background || present == 7)
                    return -1;
            }
            if (background == present)
                return -1;
            return background == 1 ? 0 : background == 2 ? 1 : background == 4 ? 2 : -1;
        }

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
                auto &color = regions.Tint[i] = DyeColor(ItemAt(colors, i).Get(field), base);
                auto &finish = regions.Finish[i];
                finish = {read(i, "metallicPower", metal, 0, 5), read(i, "glossPower", gloss, .24f, 1), 0};
                for (auto &edit : definition.MaterialEdits)
                {
                    if (edit.ObjectType != (role == "clothes" ? 1 : role == "hair" ? 3 : 2) || edit.Slot != slot ||
                        edit.Name != name || name.empty())
                        continue;
                    if (edit.Kind == "color" && edit.Property == tint && edit.Values.size() >= 3)
                    {
                        color = EditedColor(edit);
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
                    auto m = regions.Weights(mask.Bytes.data() + 4 * (row + (2 * x + 1) * mask.Width / (2 * map->Width)));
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

        // 一些材质将织物的粗糙度和遮蔽分别存放在遮蔽图的 R 和 G 中。
        // 独立的金属图、分区染色图及单通道遮蔽仍沿用原布局。
        bool WovenSurface(const Surface &surface, int channel)
        {
            const auto &material = *surface.Material;
            auto gloss = material.Textures.find("_DetailGlossMap");
            auto scale = material.Floats.find("_DetailGlossScale");
            return channel == 1 && !surface.Properties && surface.Normal &&
                   (!surface.Finish || material.Floats.contains("IndependentOcclusionOnly")) &&
                   gloss != material.Textures.end() && gloss->second.Texture.PathId &&
                   scale != material.Floats.end() && scale->second > 0 &&
                   material.Floats.contains("_OcculusionStrength") && material.Floats.contains("_DetailNormalMapScale");
        }

        bool HasRoughness(const GpuTextureData &map)
        {
            // 普通灰度图、纯色图和仅写入 G 的遮蔽图不能当作双通道材质。
            int lo = 255, hi = 0, independent = 0;
            constexpr int grid = 32;
            for (int y = 0; y < grid; ++y)
                for (int x = 0; x < grid; ++x)
                {
                    int row = (2 * y + 1) * map.Height / (2 * grid);
                    int col = (2 * x + 1) * map.Width / (2 * grid);
                    auto p = map.Bytes.data() + 4 * (row * map.Width + col);
                    lo = std::min(lo, int(p[0]));
                    hi = std::max(hi, int(p[0]));
                    independent += std::abs(p[0] - p[1]) > 8;
                }
            return hi - lo > 16 && independent > grid;
        }

        // 遮蔽仅影响环境光。打包到已有的材质贴图 B 通道中，保留原始漫反射供导出和重新打光。
        void Occlusion(Surface &surface, const GpuTextureData &source, int channel, std::stop_token token)
        {
            auto &base = surface.Finish;
            auto map = std::make_shared<GpuTextureData>();
            map->Name = base ? base->Name : source.Name + ".occlusion";
            bool woven = WovenSurface(surface, channel) && HasRoughness(source);
            bool occlusionOnly = surface.Material->Floats.contains("IndependentOcclusionOnly");
            int limit = woven ? 1024 : 512;
            map->Width = std::max(base ? base->Width : 1, std::min(source.Width, limit));
            map->Height = std::max(base ? base->Height : 1, std::min(source.Height, limit));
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
                    auto shade = pixel(source);
                    if (woven)
                        p[0] = shade[0];
                    else if (occlusionOnly)
                        p[0] = 0;
                    p[2] = 255 - shade[channel];
                }
            }
            if (!base)
                surface.Material->Floats["IndependentOcclusionOnly"] = 1;
            if (woven)
                surface.Material->Floats["IndependentWoven"] = 1;
            else
                surface.Material->Floats.erase("IndependentWoven");
            base = std::move(map);
        }

        template<bool Printed>
        Vector4 PaintMaterial(GpuTextureData &texture, const GpuTextureData &mask, const DyeRegions &regions,
                              std::stop_token token, const FabricPrint *pattern = nullptr, Bytes *zones = nullptr)
        {
            std::array<Vector4, 4> tints{};
            Vector4 scale{1, 1, 1, 1};
            for (int i = 0; i < 4; ++i)
            {
                auto color = regions.Tint[i];
                // 染色区在漫反射底图上相乘。对饱和的中间色作补偿，保留黑白区域和原有明暗细节。
                float high = std::max({color.x, color.y, color.z}), low = std::min({color.x, color.y, color.z});
                if (high > 1)
                {
                    tints[i] = color;
                    scale.x = std::max(scale.x, color.x);
                    scale.y = std::max(scale.y, color.y);
                    scale.z = std::max(scale.z, color.z);
                    continue;
                }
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
                tints[i] = {dye(color.x), dye(color.y), dye(color.z), color.w};
            }
            bool translucent = std::any_of(tints.begin(), tints.end(), [](Vector4 t) { return t.w < 1; });
            // HS2 的黑底是主色，RGB 分别标记第二、第三和第四分区。
            for (int y = 0; y < texture.Height; ++y)
            {
                if ((y & 63) == 0)
                    CheckCancelled(token);
                const auto row = (y * mask.Height / texture.Height) * mask.Width;
                for (int x = 0; x < texture.Width; ++x)
                {
                    auto m = regions.Weights(mask.Bytes.data() + 4 * (row + x * mask.Width / texture.Width));
                    int sum = m[0] + m[1] + m[2];
                    auto p = texture.Bytes.data() + 4 * (y * texture.Width + x);
                    auto ink = tints;
                    uint8_t applied = 0;
                    if constexpr (Printed)
                        applied = pattern->Apply(x, y, m, sum, ink);
                    auto tint = [&](const auto &mix, float Vector4::*channel)
                    {
                        float v = (mix[0].*channel * std::max(0, 255 - sum) + mix[1].*channel * m[0] +
                                   mix[2].*channel * m[1] + mix[3].*channel * m[2]) /
                                  std::max(255, sum);
                        // 将超出 8 位图集的动态范围留给浮点材质参数。每区先混色，再除以同一增益。
                        return std::min(1.f, std::max(.055f, v) / (scale.*channel));
                    };
                    auto pixel = [&](const auto &mix)
                    {
                        return std::array<uint8_t, 3>{uint8_t(p[0] * tint(mix, &Vector4::x) + .5f),
                                                      uint8_t(p[1] * tint(mix, &Vector4::y) + .5f),
                                                      uint8_t(p[2] * tint(mix, &Vector4::z) + .5f)};
                    };
                    auto result = pixel(ink);
                    if constexpr (Printed)
                    {
                        if (applied && zones)
                        {
                            // 全黑底图、相同染色、混合后不足一个量化级的变化均不形成可见花纹。
                            if (result == pixel(tints))
                                applied = 0;
                            else if (applied & (applied - 1))
                                for (int i = 0; i < 3; ++i)
                                    if (applied & (1 << i))
                                    {
                                        auto saved = ink[i];
                                        ink[i] = tints[i];
                                        if (result == pixel(ink))
                                            applied &= uint8_t(~(1 << i));
                                        ink[i] = saved;
                                    }
                        }
                    }
                    std::memcpy(p, result.data(), result.size());
                    if (translucent)
                    {
                        // 覆盖率与原图透明度相乘。不能套用颜色的亮度下限，完全透明的区域要保留为零。
                        float opacity = (tints[0].w * std::max(0, 255 - sum) + tints[1].w * m[0] +
                                         tints[2].w * m[1] + tints[3].w * m[2]) / std::max(255, sum);
                        p[3] = uint8_t(p[3] * opacity + .5f);
                    }
                    if constexpr (Printed)
                        if (zones && p[3])
                            (*zones)[size_t(y) * texture.Width + x] = applied;
                }
            }
            return scale;
        }
    }

    std::string MaterialName(std::string name)
    {
        for (size_t pos; (pos = name.find("(Instance)")) != std::string::npos;)
            name.erase(pos, 10);
        auto start = name.find_first_not_of(" \t\r\n");
        return start == std::string::npos ? "" : name.substr(start, name.find_last_not_of(" \t\r\n") - start + 1);
    }

    // 部分随卡的 DXT5nm 把绿色通道存成了颜色值，中性的切线法线约为 (A=128, G=188)。
    // 素材的色彩空间标志并不总是正确。在首层均匀取样，跳过透明空白与普通 RGB 法线。
    // 部分发丝材质在 _DetailMask 内存储第二层 DXT5nm，普通服装也会使用同名分区图。
    // 只有 R 近白、G/B 相近且 A 为斜率的本包图才视为法线，局部异常块不改变整体分类。
    bool StrandDetailNormal(const GpuTextureData &map)
    {
        if (map.Format != 12 || map.Width < 4 || map.Height < 4 || map.Width > 2048 || map.Height > 2048 ||
            map.Dimension != 2 || map.ImageCount != 1)
            return false;
        const int nx = (map.Width + 3) / 4, ny = (map.Height + 3) / 4;
        if (map.Bytes.size() < size_t(nx) * ny * 16)
            return false;
        int valid = 0;
        const int w = std::min(16, nx), h = std::min(16, ny);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                const int i = (2*x + 1) * nx / (2*w), j = (2*y + 1) * ny / (2*h);
                Pixel p{};
                DecodeBlock(map.Bytes.data() + 16*(j*nx+i), map.Format, p.data(), 4, 1, 1);
                if (p[0] >= 240 && p[3] >= 41 && p[3] <= 210 && p[1] >= 47 && p[1] < 228 &&
                    std::abs(int(p[1]) - p[2]) <= 16)
                    ++valid;
            }
        return valid * 4 >= w * h * 3;
    }

    bool StrandDetailBinding(const GpuMaterialData &material, Vector4 &uv, float &amplitude)
    {
        const auto &values = material.Floats;
        auto strength = values.find("_DetailScale");
        auto tex = material.Textures.find("_DetailMask");
        if (!values.contains("IndependentHair") || values.contains("IndependentOrnament") ||
            !values.contains("_HighLight") || strength == values.end() || !std::isfinite(strength->second) ||
            strength->second <= 0 || tex == material.Textures.end())
            return false;
        const auto &t = tex->second;
        auto valid = [](float value) { return std::isfinite(value) && std::abs(value) <= 1024.f; };
        if (!t.Texture.PathId || t.Texture.FileId || !valid(t.Scale.x) || !valid(t.Scale.y) ||
            !valid(t.Offset.x) || !valid(t.Offset.y))
            return false;
        uv = {t.Scale.x, t.Scale.y, t.Offset.x, t.Offset.y};
        amplitude = std::min(strength->second, 4.f);
        return true;
    }

    namespace
    {
        bool DetailUV(const GpuTextureBinding &binding, Vector4 &uv)
        {
            auto valid = [](float v) { return std::isfinite(v) && std::abs(v) <= 1024; };
            if (!binding.Texture.PathId || binding.Texture.FileId || !valid(binding.Scale.x) ||
                !valid(binding.Scale.y) || !valid(binding.Offset.x) || !valid(binding.Offset.y))
                return false;
            uv = {binding.Scale.x, binding.Scale.y, binding.Offset.x, binding.Offset.y};
            return true;
        }
    }

    bool StrandOcclusionBinding(const GpuMaterialData &material, Vector4 &uv)
    {
        const auto &values = material.Floats;
        if (!values.contains("IndependentHair") || values.contains("IndependentOrnament") ||
            values.contains("IndependentStrandRidges"))
            return false;
        auto it = material.Textures.find("_Occlusion");
        return it != material.Textures.end() && DetailUV(it->second, uv);
    }

    // 有些自定义材质仍保存标准着色器的默认 _Mode=0。只有作者启用了织物混合，
    // 且实际贴图含有连续透明度，才把低覆盖率像素作为纱层处理。镂空孔洞仍走裁切路径。
    bool UsesFabricBlend(const GpuMaterialData &material, const GpuTextureData &map)
    {
        if (!HasRgbaPixels(map))
            return false;
        auto &f = material.Floats;
        auto value = [&](const char *key, float fallback = -1.f)
        {
            auto it = f.find(key);
            return it == f.end() || !std::isfinite(it->second) ? fallback : it->second;
        };
        if (value("_Mode") != 0 || value("_AlphaMaster") <= 0)
            return false;
        bool over = value("_BlendSCR") == 5 && value("_BlendDST") == 10 && value("_DitherSwitch") > 0;
        bool queued = material.Queue >= 2900 && value("_CullMode") == 0 &&
                      (!f.contains("_BlendSCR") || (value("_BlendSCR") == 5 && value("_BlendDST") == 11));
        if (!over && !queued)
            return false;
        int partial = 0, covered = 0;
        for (int y = 0; y < 48; ++y)
            for (int x = 0; x < 48; ++x)
            {
                auto pixel = size_t((2*y+1) * map.Height / 96) * map.Width + (2*x+1) * map.Width / 96;
                auto alpha = map.Bytes[4*pixel+3];
                partial += alpha > 8 && alpha < 241;
                covered += alpha > 8;
            }
        return partial >= 48 && partial * 16 >= covered;
    }

    // 部分金属图只有 RGB 数据，即使容器是 BC3，透明通道也可能全为 254/255。
    // 采样首层中分布均匀的块，无需解压整张图。均匀的中间值也属于有效光滑度。
    bool UsesGlossAlpha(const GpuTextureData &map)
    {
        const int f = map.Format;
        const bool blocks = f == 12 || f == 25;
        if ((!blocks && f != 4 && f != 5 && f != 14) || map.Width <= 0 || map.Height <= 0 ||
            map.Width > 8192 || map.Height > 8192 || map.Dimension != 2 || map.ImageCount != 1)
            return false;
        int nx = blocks ? (map.Width + 3) / 4 : map.Width, ny = blocks ? (map.Height + 3) / 4 : map.Height;
        int step = blocks ? 16 : 4;
        if (map.Bytes.size() < size_t(nx) * ny * step)
            return false;
        int w = std::min(32, nx), h = std::min(32, ny);
        for (int j = 0; j < h; ++j)
            for (int i = 0; i < w; ++i)
            {
                int x = (2 * i + 1) * nx / (2 * w), y = (2 * j + 1) * ny / (2 * h);
                const auto *src = map.Bytes.data() + step * (y * nx + x);
                if (!blocks)
                {
                    if (src[f == 5 ? 0 : 3] < 253)
                        return true;
                    continue;
                }
                int width = std::min(4, map.Width - 4 * x), height = std::min(4, map.Height - 4 * y);
                std::array<Pixel, 16> pixels{};
                DecodeBlock(src, f, pixels.front().data(), 16, width, height);
                for (int v = 0; v < height; ++v)
                    for (int u = 0; u < width; ++u)
                        if (pixels[v * 4 + u][3] < 253)
                            return true;
            }
        return false;
    }

    // 灰度织纹的亮度中点由图像决定。此类纹理的 RGB 通道高度相关，
    // 直接把恒定的亮底加到金属度会让整件布料变成金属。
    std::optional<float> GrayDetailCenter(const GpuTextureData &map)
    {
        int f = map.Format;
        bool rgba = f == 4;
        if ((!rgba && f != 10 && f != 12 && f != 25) || map.Width <= 0 || map.Height <= 0 ||
            map.Width > 8192 || map.Height > 8192 || map.Dimension != 2 || map.ImageCount != 1)
            return {};
        int width = rgba ? map.Width : (map.Width + 3) / 4;
        int height = rgba ? map.Height : (map.Height + 3) / 4;
        int stride = rgba ? 4 : f == 10 ? 8 : 16;
        if (map.Bytes.size() < size_t(width) * height * stride)
            return {};
        int samples = 0, gray = 0, sum = 0, lowest = 255, highest = 0;
        // 质数间隔减少与重复的针脚周期重合的机会。
        int w = std::min(width, 31), h = std::min(height, 29);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                auto index = (2*y + 1) * height / (2*h) * width + (2*x + 1) * width / (2*w);
                auto src = map.Bytes.data() + index * stride;
                Pixel p{};
                if (rgba)
                    std::memcpy(p.data(), src, 4);
                else
                    DecodeBlock(src, f, p.data(), 4, 1, 1);
                ++samples;
                if (std::max({p[0],p[1],p[2]}) - std::min({p[0],p[1],p[2]}) <= 8)
                    ++gray;
                sum += p[1];
                lowest = std::min(lowest, int(p[1]));
                highest = std::max(highest, int(p[1]));
            }
        if (gray * 10 < samples * 9 || highest - lowest < 10)
            return {};
        return float(sum) / (255.f * samples);
    }

    bool HasEncodedNormalY(const GpuTextureData &map)
    {
        if (map.Format != 12 || map.Width <= 0 || map.Height <= 0 || map.Width > 8192 || map.Height > 8192 ||
            map.Dimension != 2 || map.ImageCount != 1)
            return false;
        int nx = (map.Width + 3) / 4, ny = (map.Height + 3) / 4;
        if (map.Bytes.size() < size_t(nx) * ny * 16)
            return false;
        int count = 0, high = 0;
        int w = std::min(16, nx), h = std::min(16, ny);
        for (int j = 0; j < h; ++j)
            for (int i = 0; i < w; ++i)
            {
                int x = (2 * i + 1) * nx / (2 * w), y = (2 * j + 1) * ny / (2 * h);
                Pixel p{};
                DecodeBlock(map.Bytes.data() + 16 * (y * nx + x), map.Format, p.data(), 4, 1, 1);
                if (p[0] < 240 || p[3] < 56 || p[3] > 199 || std::abs(int(p[1]) - p[2]) > 14)
                    continue;
                ++count;
                if (p[1] > 162 && p[1] < 219)
                    ++high;
            }
        return count >= std::max(1, w * h / 8) && high * 3 > count * 2;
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

    bool MasksWholeBody(const GpuTextureData &mask)
    {
        // 只有红通道整体关闭的遮挡图可以跨 UV 使用。局部图块沿用独立模型按衣片求出的遮挡。
        if (mask.Format != 4 || mask.Width < 8 || mask.Height < 8 || mask.Width > 8192 || mask.Height > 8192 ||
            mask.Bytes.size() < size_t(mask.Width) * mask.Height * 4)
            return false;
        constexpr int grid = 64;
        int hidden = 0;
        for (int y = 0; y < grid; ++y)
        {
            int row = (2 * y + 1) * mask.Height / (2 * grid);
            for (int x = 0; x < grid; ++x)
            {
                int col = (2 * x + 1) * mask.Width / (2 * grid);
                auto pixel = mask.Bytes.data() + 4 * (row * mask.Width + col);
                hidden += pixel[0] < 32 && pixel[1] > 223 && pixel[2] > 223;
            }
        }
        return hidden >= grid * grid * 9 / 10;
    }

    std::optional<GpuTextureData> NamedTexture(NativeGpuAssetReader &reader, const std::string &name, int preferredSize)
    {
        if (!name.empty() && name != "0" && name != "-")
            if (auto id = reader.TryFind(name, 28); id && id->PathId && !id->FileId)
                return Rgba(reader.Texture(id->PathId), preferredSize);
        return {};
    }

    // 部分服装换了底图和 UV，却保留旧图集的打包遮蔽。只在遮罩有大面积深色、高反差，
    // 且明暗分界和底图边缘几乎无关时判为错配。低对比褶皱、纯色和单通道贴图均保留。
    bool UnrelatedOcclusion(const GpuTextureData &albedo, const GpuTextureData &occlusion)
    {
        constexpr int grid = 80;
        for (const auto *image : {&albedo, &occlusion})
            if (image->Format != 4 || image->Width < grid || image->Height < grid || image->Width > 8192 ||
                image->Height > 8192 || image->Bytes.size() != size_t(image->Width) * image->Height * 4)
                return false;
        int dark = 0, boundary = 0;
        double sumA = 0, sumB = 0, aa = 0, bb = 0, ab = 0;
        auto pixel = [](const GpuTextureData &image, int x, int y)
        {
            size_t row = (2 * y + 1) * image.Height / (2 * grid);
            size_t col = (2 * x + 1) * image.Width / (2 * grid);
            return image.Bytes.data() + 4 * (row * image.Width + col);
        };
        for (int y = 0; y < grid; ++y)
            for (int x = 0; x < grid; ++x)
            {
                auto m = pixel(occlusion, x, y);
                if (m[0] > 8 || m[2] < 247)
                    return false;
                dark += m[1] < 55;
                auto p = pixel(albedo, x, y);
                auto edge = [&](int u, int v)
                {
                    auto q = pixel(albedo, u, v);
                    int a = 0;
                    for (int j = 0; j < 4; ++j)
                        a = std::max(a, std::abs(p[j] - q[j]));
                    int b = std::abs(m[1] - pixel(occlusion, u, v)[1]);
                    boundary += b > 58;
                    sumA += a;
                    sumB += b;
                    aa += a * a;
                    bb += b * b;
                    ab += a * b;
                };
                if (x > 0)
                    edge(x - 1, y);
                if (y > 0)
                    edge(x, y - 1);
            }
        constexpr int count = 2 * grid * (grid - 1);
        if (dark < grid * grid / 6 || boundary < count / 7)
            return false;
        double varA = count * aa - sumA * sumA, varB = count * bb - sumB * sumB;
        return varA > 144. * count * count && varB > 2500. * count * count &&
               std::abs(count * ab - sumA * sumB) < .067 * std::sqrt(varA * varB);
    }

    bool ReflectiveInlay(const GpuTextureData &albedo, const GpuTextureData &occlusion)
    {
        // 有些反射材质只用纯白底图的透明通道刻画纹路，纯蓝占位图的 G 不能解释为全遮挡。
        // 检查整张底图，避免把普通织物的一小片白色高光误当成独立镶片。
        auto solid = [](const GpuTextureData &image, int r, int g, int b)
        {
            if (image.Format != 4 || image.Width < 1 || image.Height < 1 ||
                image.Bytes.size() < size_t(image.Width) * image.Height * 4)
                return false;
            for (size_t j = 0, n = size_t(image.Width) * image.Height * 4; j < n; j += 4)
                if (std::abs(image.Bytes[j] - r) > 4 || std::abs(image.Bytes[j + 1] - g) > 4 ||
                    std::abs(image.Bytes[j + 2] - b) > 4)
                    return false;
            return true;
        };
        return solid(occlusion, 0, 0, 255) && solid(albedo, 255, 255, 255);
    }

    std::shared_ptr<const GpuTextureData>
    ApplyDyeMask(GpuTextureData &texture, const GpuTextureData &mask, GpuMaterialData &material,
                 const Parameter &colors, const CharacterDefinition &definition, const std::string &role, int slot,
                 std::stop_token token, const FabricPatterns *patterns, Bytes *patternZones)
    {
        if (!HasRgbaPixels(texture) || !HasRgbaPixels(mask))
            throw std::runtime_error("服饰染色图尺寸或格式无效");
        auto field = role == "clothes" ? "baseColor" : "color";
        auto regions = RegionsFor(colors, field, material, definition, role, slot);
        regions.Background = MaskBackground(mask, token);
        if (regions.Background >= 0)
            material.Floats["IndependentLayeredDye"] = 1;
        // 超出普通金属度的暖色绣边要单独计算反射。保留染色前的分区信息，
        // 避免把底图自带的黄褐色或彩色印花当成金属。
        if (role == "clothes")
            for (size_t i = 0; i < regions.Tint.size(); ++i)
            {
                auto color = regions.Tint[i];
                if (regions.Finish[i].z < .94f && std::min(color.x, color.y) - color.z > .23f)
                    material.Floats["IndependentGilt"] = 1;
            }
        if (patternZones)
            patternZones->clear();
        if (role == "clothes" && patterns && patterns->Active())
        {
            FabricPrint print(*patterns, colors, texture.Width, texture.Height, token);
            if (patternZones)
                patternZones->resize(size_t(texture.Width) * texture.Height, 0);
            material.Colors["_Color"] = PaintMaterial<true>(texture, mask, regions, token, &print, patternZones);
        }
        else
            material.Colors["_Color"] = PaintMaterial<false>(texture, mask, regions, token);
        if (std::any_of(regions.Tint.begin(), regions.Tint.end(), [](Vector4 t) { return t.w < 1; }))
            material.Floats["IndependentDyeOpacity"] = 1;
        if (regions.Override)
            material.Floats["IndependentDyeRegions"] = 1;
        return colors.Children.size() > 1 || regions.Override ? FinishMap(mask, regions, token) : nullptr;
    }

    bool ApplyStrandTexture(GpuTextureData &texture, GpuMaterialData &material, CharacterDefinition &definition, int slot,
                            std::stop_token token)
    {
        bool replaced = false;
        auto target = MaterialName(material.Name);
        for (const auto &edit : definition.MaterialEdits)
        {
            if (target.empty() || edit.ObjectType != 3 || edit.Slot != slot || edit.Name != target ||
                edit.Kind != "texture" || edit.Property != "_MainTex" || !edit.Texture)
                continue;
            CheckCancelled(token);
            try
            {
                auto source = ImageLayer(*edit.Texture, TextureLayout::Mod);
                source.Name = target + edit.Property;
                source.Srgb = true;
                texture = std::move(source);
                material.Floats["IndependentStrandTexture"] = 1;
                if (edit.Scale.empty() && edit.Offset.empty())
                    definition.UsedMaterialEdits.insert(size_t(&edit - definition.MaterialEdits.data()));
                replaced = true;
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &e)
            {
                definition.Diagnostics.push_back("发丝底图未替换 " + target + " " + e.what());
            }
        }
        return replaced;
    }

    // 一些发片只随卡携带切线空间法线，没有发丝底图。DXT5nm 的横向斜率可区分
    // 平坦的发束间隙和细发，邻域平均保留单根发丝的两侧，避免切掉法线朝前的中心。
    // 部分发片有随卡法线和遮蔽图，但缺了公共底图。两侧法线反向的窄脊对应发丝，
    // 坡度与遮蔽均平坦时保留空隙。先在原分辨率计算再缩小，以免细丝在 mip 中相互抵消。
    Bytes StrandRidges(const GpuTextureData &normal, const GpuTextureData &shade, std::stop_token token)
    {
        const int w = normal.Width, h = normal.Height;
        if (w < 32 || h < 32 || w > 2048 || h > 2048 || normal.Format != 4 || shade.Format != 4 ||
            shade.Width != w || shade.Height != h || normal.Bytes.size() < size_t(w) * h * 4 ||
            shade.Bytes.size() < size_t(w) * h * 4)
            return {};
        std::array<unsigned, 256> levels{};
        auto slope = [&](int i)
        {
            auto p = normal.Bytes.data() + 4 * i;
            return p[0] * p[3] * (2.f / 65025.f) - 1.f;
        };
        int left{}, right{}, neutral{}, colored{};
        auto visit = [&](auto sample)
        {
            for (int y = 0; y < 64; ++y)
                for (int x = 0; x < 64; ++x)
                    sample(((2 * y + 1) * h / 128) * w + (2 * x + 1) * w / 128);
        };
        visit([&](int i)
        {
            float x = slope(i);
            left += x < -.12f;
            right += x > .12f;
            auto p = shade.Bytes.data() + 4 * i;
            colored += std::abs(int(p[0]) - p[2]) > 12 || std::abs(int(p[0]) - p[1]) > 12;
            if (std::abs(x) <= .03f)
            {
                ++levels[p[0]];
                ++neutral;
            }
        });
        if (std::min(left, right) < 62 || neutral < 410 || colored > 120)
            return {};
        auto peak = std::max_element(levels.begin(), levels.end());
        float base = float(peak - levels.begin());
        if (*peak * 2 < unsigned(neutral) || base < 96)
            return {};
        // 无关的打包材质或常量图不能决定发丝的透明度。
        int relief{}, shared{}, shadowed{};
        visit([&](int i)
        {
            if (std::abs(shade.Bytes[4 * i] - base) > 12)
            {
                ++relief;
                shadowed += shade.Bytes[4 * i] < base;
                shared += std::abs(slope(i)) > .03f;
            }
        });
        // 发丝的遮蔽通常低于间隙。还需排除碰巧与高密度法线重合的无关灰度图。
        const float overlap = 1.f - float(neutral) / 4096.f;
        if (relief < 96 || shadowed * 2 <= relief || shared < relief * std::max(.68f, overlap + .035f))
            return {};
        Bytes mask(size_t(w) * h);
        auto occlusion = [&](int i) { return std::abs(shade.Bytes[4 * i] - base) * (1.f / 55.f); };
        for (int y = 0; y < h; ++y)
        {
            if ((y & 31) == 0)
                CheckCancelled(token);
            int row = y * w;
            float before = slope(row), here = before, a = occlusion(row), b = a;
            for (int x = 0; x < w; ++x)
            {
                int next = row + std::min(w - 1, x + 1);
                float after = slope(next), c = occlusion(next);
                float curvature = after - before;
                float outer = std::max(0.f, here < 0 ? after : -before);
                float sides = std::abs(before) + std::abs(after);
                float ridge = .45f * std::abs(here) + .30f * here + .29f * curvature +
                              std::max(0.f, curvature) + .68f * outer + .05f * sides +
                              .19f * std::min(std::abs(before), std::abs(after));
                float t = std::clamp((ridge + b + .61f * std::min(a, c) - .12f) / .88f, 0.f, 1.f);
                mask[row + x] = uint8_t(255 * t * t * (3 - 2 * t) + .5f);
                before = here;
                here = after;
                a = b;
                b = c;
            }
        }
        return mask;
    }

    bool SharedMaterialMaps::Recover(GpuTextureData &image, const Image &normalMap, const Image &shadeMap,
                                     std::stop_token token)
    {
        if (!normalMap || !shadeMap)
            return false;
        CheckCancelled(token);
        const auto &normal = *normalMap, &shade = *shadeMap;
        if (image.Format != 4 || image.Width != 512 || image.Height != 512 ||
            image.Bytes.size() != size_t(image.Width) * image.Height * 4 || normal.Width != normal.Height ||
            (normal.Width != 1024 && normal.Width != 2048) || shade.Width != normal.Width || shade.Height != normal.Height)
            return false;
        auto [it, inserted] = ridges_.try_emplace(std::pair{normalMap, shadeMap});
        if (inserted)
        {
            try
            {
                it->second = StrandRidges(Rgba(normal), Rgba(shade), token);
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &)
            {
                // 次要的遮蔽图无法解码时，让调用端继续使用法线推断覆盖率。
                CheckCancelled(token);
                return false;
            }
        }
        auto &mask = it->second;
        if (mask.empty())
            return false;
        constexpr int size = 1024;
        Bytes pixels(size * size * 4);
        int step = normal.Width / size;
        for (int y = 0; y < size; ++y)
        {
            if ((y & 63) == 0)
                CheckCancelled(token);
            for (int x = 0; x < size; ++x)
            {
                int col = (y * normal.Width + x) * step;
                int coverage = mask[col];
                if (step == 2)
                    coverage = (coverage + mask[col + 1] + mask[col + normal.Width] +
                                mask[col + normal.Width + 1] + 2) / 4;
                auto dst = pixels.data() + (y * size + x) * 4;
                auto src = image.Bytes.data() + (y / 2 * image.Width + x / 2) * 4;
                std::copy_n(src, 3, dst);
                // 横截面中心应形成不透明的发芯，原来的线性插值会把法线的灰度
                // 当成整片的透光率。保留发片间真正的空洞，并在边缘保留抗锯齿。
                float core = std::clamp((coverage - 7.f) / 196.f, 0.f, 1.f);
                dst[3] = uint8_t(255.f * core * core * (3 - 2 * core) + .5f);
            }
        }
        image.Bytes = std::move(pixels);
        image.Width = image.Height = size;
        image.WrapU = normal.WrapU;
        image.WrapV = normal.WrapV;
        image.Filter = normal.Filter;
        image.Anisotropy = std::max(4, normal.Anisotropy);
        return true;
    }

    bool ApplyStrandCoverage(GpuTextureData &texture, const GpuTextureData &normal, std::stop_token token)
    {
        auto valid = [](const GpuTextureData &t)
        {
            return t.Format == 4 && t.Width >= 16 && t.Width <= 2048 && t.Height >= 16 && t.Height <= 2048 &&
                   t.Bytes.size() >= size_t(t.Width) * t.Height * 4;
        };
        if (!valid(texture) || !valid(normal))
            return false;
        auto slope = [&](int x, int y)
        {
            auto p = normal.Bytes.data() + 4 * (size_t(y) * normal.Width + std::clamp(x, 0, normal.Width - 1));
            return (p[0] * p[3]) * (1.f / 65025.f) - .5f;
        };
        int active = 0, positive = 0, negative = 0;
        for (int i = 0; i < 64; ++i)
            for (int j = 0; j < 64; ++j)
            {
                float s = slope((2 * i + 1) * normal.Width / 128, (2 * j + 1) * normal.Height / 128);
                active += std::abs(s) > .023f;
                positive += s > .06f;
                negative += s < -.06f;
            }
        // 整幅同向或几乎平坦的贴图不能提供分束信息。
        if (active < 243 || active > 3850 || std::min(positive, negative) < 62)
            return false;
        for (int y = 0; y < texture.Height; ++y)
        {
            if ((y & 31) == 0)
                CheckCancelled(token);
            int row = (2 * y + 1) * normal.Height / (2 * texture.Height);
            float length = (y + .5f) / texture.Height;
            for (int x = 0; x < texture.Width; ++x)
            {
                int column = (2 * x + 1) * normal.Width / (2 * texture.Width);
                auto p = texture.Bytes.data() + 4 * (size_t(y) * texture.Width + x);
                float s = slope(column, row);
                float detail = .38f * std::abs(s);
                for (int dx : {-2, -1, 1, 2})
                    detail += .155f * std::abs(slope(column + dx, row));
                float t = std::clamp((detail - .005f) * 25.f, 0.f, 1.f);
                float mask = t * t * (3 - 2 * t);
                float end = std::clamp((length - .72f) * 3.57f, 0.f, 1.f);
                float base = p[3] / 255.f;
                float fiber = std::clamp(.75f + .37f * base + .58f * s - .39f * end, 0.f, 1.f);
                float opacity = std::lerp(base, fiber * (.14f + .86f * mask), .62f);
                p[3] = uint8_t(255.f * opacity + .5f);
            }
        }
        return true;
    }

    void SetStrandSettings(GpuMaterialData &material, const NativeAssetEntry &entry, StrandSettings settings)
    {
        // 随卡明确关闭发环时不应由模型材质的默认开关重新打开。没有该字段时保留原材质。
        auto ring = entry.Get("RingOff");
        if (ring == "0" || ring == "1")
            material.Floats["_Ringoff"] = ring == "1" ? 1.f : 0.f;
        if (settings.Explicit)
        {
            material.Floats["IndependentTopDye"] = settings.Top ? 1.f : 0.f;
            material.Floats["IndependentUnderDye"] = settings.Under ? 1.f : 0.f;
        }
    }

    void ApplyHairDye(GpuTextureData &texture, const GpuTextureData *gradient, GpuMaterialData &material,
                      const Parameter &parameters, const CharacterDefinition &definition, const std::string &role,
                      int slot, int ornament, std::stop_token token)
    {
        if (!HasRgbaPixels(texture))
            throw std::runtime_error("无效的发束贴图");
        if (texture.Width > 1 && texture.Height > 1 && HorizontalStrands(texture))
            material.Floats["IndependentStrandHorizontal"] = 1;
        if (gradient && !HasRgbaPixels(*gradient))
            gradient = nullptr;
        auto &colors = parameters.Get("colorInfo");
        bool main = !material.Floats.contains("IndependentStrandFallback");
        // 彩色发束图中的通道用作发根、发干和发梢遮罩。将染色烘入贴图，导出模型也使用同一发色。
        auto base = role == "hair" ? Color(parameters.Get("baseColor")) : Color(ItemAt(colors, 0).Get("color"));
        auto zone = [&](const char *flag, const char *key, const char *property)
        {
            if (auto it = material.Floats.find(flag); it == material.Floats.end() || it->second != 0)
                return Color(parameters.Get(key), base);
            // 未启用的染色区维持原始材质值。材质没有默认色时沿用主色，不使用卡中停用的色槽。
            auto saved = material.Colors.find(property);
            if (saved == material.Colors.end())
                return base;
            auto value = saved->second;
            if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z))
                return base;
            return value;
        };
        auto dark = zone("IndependentTopDye", "topColor", "_TopColor");
        auto light = zone("IndependentUnderDye", "underColor", "_UnderColor");
        if (role == "accessory" && colors.Children.size() >= 3)
        {
            // 发饰复用配饰颜色槽。保留卡片里各束的挑染，避免主色覆盖根部和末梢。
            dark = Color(ItemAt(colors, 1).Get("color"), base);
            light = Color(ItemAt(colors, 2).Get("color"), base);
        }
        if (ornament >= 0)
            dark = light = base = Color(ItemAt(parameters.Get("acsColorInfo"), ornament).Get("color"), base);
        // 三色发丝材质在烘焙之前接收编辑值，普通发饰仍按表面材质着色。
        bool strands = material.Floats.contains("_HighLight") && !material.Floats.contains("_Mode");
        // 发卡决定发丝的覆盖方式，切换 TexD / TexC 时同步更新。缺失图集的独立纤维、
        // 配饰以及另有专用着色器的发片保持各自的透明策略。
        if (main && strands && role == "hair" && ornament < 0)
            material.Floats["IndependentHairCoverage"] = definition.Hair.Int("shaderType") == 0 ? 1.f : 2.f;
        if (strands && role == "hair" && ornament < 0 && !definition.MaterialEdits.empty())
        {
            auto name = MaterialName(material.Name);
            for (const auto &edit : definition.MaterialEdits)
            {
                if (edit.ObjectType != 3 || edit.Slot != slot || name.empty() || edit.Name != name)
                    continue;
                auto &prop = edit.Property;
                if (edit.Kind == "color" && edit.Values.size() >= 3)
                {
                    if (prop == "_Color")
                    {
                        base = EditedColor(edit);
                        material.Floats["IndependentStrandDye"] = 1;
                    }
                    if (prop == "_TopColor")
                        dark = EditedColor(edit);
                    if (prop == "_UnderColor")
                        light = EditedColor(edit);
                }
                if (edit.Kind == "float" && std::isfinite(edit.Number) &&
                    (prop == "_TopGradation" || prop == "_UnderGradation"))
                    material.Floats[prop] = std::clamp(edit.Number, .1f, 16.f);
            }
        }
        // 有的 MOD 以纯白加透明度记录发丝，并把根梢渐变单独放在双色遮罩里。
        // 预计算两条渐变曲线，沿原图坐标读取，支持横排发丝以及与底图分辨率不同的遮罩。
        std::array<float, 256> top{}, under{};
        if (gradient)
        {
            material.Floats["IndependentStrandGradient"] = 1;
            auto curve = [&](const char *key, float fallback)
            {
                auto it = material.Floats.find(key);
                return it != material.Floats.end() && std::isfinite(it->second)
                           ? std::clamp(it->second, .1f, 16.f)
                           : fallback;
            };
            float rootPower = curve("_TopGradation", 5), tipPower = curve("_UnderGradation", 2);
            for (int j = 0; j < 256; ++j)
            {
                top[j] = std::pow(j / 255.f, rootPower);
                under[j] = std::pow(j / 255.f, tipPower);
            }
        }
        float chroma = std::max({base.x, base.y, base.z}) - std::min({base.x, base.y, base.z});
        float saturation = std::clamp(chroma * 2.7f, 0.f, 1.f);
        float high = std::max({base.x, base.y, base.z});
        auto map = main && role == "hair" && definition.Hair.Int("shaderType") == 0 && high - chroma >= .88f
                       ? ClassifyStrands(texture)
                       : StrandMap::Mask;
        if (map == StrandMap::Ids)
            material.Floats["IndependentStrandVariation"] = 1;
        // 纯遮罩没有漫反射明暗。保留带有颜色和明暗的原画发片，避免重复计算发束的吸光。
        if (map == StrandMap::Mask && strands)
            material.Floats["IndependentStrandMask"] = 1;
        for (size_t i = 0, n = size_t(texture.Width) * texture.Height * 4; i < n; i += 4)
        {
            if (i % 262144 == 0)
                CheckCancelled(token);
            auto p = texture.Bytes.data() + i;
            if (map != StrandMap::Mask)
            {
                float neutral = p[0] * .28f + p[1] * .53f + p[2] * .19f;
                auto dye = [neutral, map](uint8_t value, float c)
                {
                    float strand = map == StrandMap::Ids ? neutral : std::lerp(neutral, float(value), .31f);
                    return uint8_t(std::clamp((strand * .96f + 21.f) * c, 0.f, 255.f) + .5f);
                };
                p[0] = dye(p[0], base.x);
                p[1] = dye(p[1], base.y);
                p[2] = dye(p[2], base.z);
                continue;
            }
            float root = std::max(0.f, (float(p[0]) - p[2]) / 255.f);
            float tip = std::max(0.f, (float(p[2]) - p[0]) / 255.f);
            if (gradient)
            {
                const size_t pixel = i / 4;
                const size_t u = (2 * (pixel % texture.Width) + 1) * gradient->Width / (2 * texture.Width);
                const size_t v = (2 * (pixel / texture.Width) + 1) * gradient->Height / (2 * texture.Height);
                const auto g = gradient->Bytes.data() + 4 * (v * gradient->Width + u);
                root = top[g[2]] * (g[0] / 255.f);
                tip = under[g[1]] * (g[0] / 255.f);
            }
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
        material.Colors["_Color"] = {1, 1, 1, 1};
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
        for (size_t index = 0; index < definition.MaterialEdits.size(); ++index)
        {
            const auto &edit = definition.MaterialEdits[index];
            if (edit.ObjectType != type || edit.Slot != slot || edit.Name != name)
                continue;
            CheckCancelled(token);
            auto used = [&] { definition.UsedMaterialEdits.insert(index); };
            // 法线独立于底图平铺。MaterialEditor 允许仅覆盖 UV，也可以同时替换纹理与 UV。
            bool normalMap = edit.Property == "_BumpMap" || edit.Property == "_NormalMap";
            auto applyNormalUV = [&]
            {
                auto valid = [](const std::vector<float> &v)
                {
                    return v.empty() || (v.size() == 2 && std::all_of(v.begin(), v.end(),
                        [](float value){ return std::isfinite(value) && std::abs(value) <= 1024; }));
                };
                if (!valid(edit.Scale) || !valid(edit.Offset) || !surface.Normal)
                    return;
                bool alias = material.Floats.contains("IndependentNormalAlias");
                if (edit.Property != (alias ? "_NormalMap" : "_BumpMap"))
                    return;
                auto &binding = material.Textures[edit.Property];
                if (!edit.Scale.empty())
                    binding.Scale = {edit.Scale[0], edit.Scale[1]};
                if (!edit.Offset.empty())
                    binding.Offset = {edit.Offset[0], edit.Offset[1]};
                used();
            };
            if (normalMap && edit.Kind == "texture" && !edit.Texture && (!edit.Scale.empty() || !edit.Offset.empty()))
            {
                applyNormalUV();
                continue;
            }
            // 仅识别卡中明确指定的材质语义。贴图和着色仍由独立管线完成。
            if (edit.Kind == "shader")
            {
                material.Floats.erase("IndependentCoatedFabric");
                material.Floats.erase("IndependentStudioSurface");
                if (edit.Text == "AIT/Clothes")
                    material.Floats["IndependentCoatedFabric"] = 1;
                else if (edit.Text == "AIT/main standard2 studio alpha")
                    material.Floats["IndependentStudioSurface"] = 1;
                else
                    continue;
                used();
                continue;
            }
            if (material.Floats.contains("IndependentStrandTexture") && edit.Property == "_MainTex")
                continue;
            if (material.Floats.contains("IndependentStrandDye") && edit.Property == "_Color")
            {
                used();
                continue;
            }
            if (role == "hair" && material.Floats.contains("IndependentStrandGradient") &&
                ((edit.Kind == "color" && (edit.Property == "_TopColor" || edit.Property == "_UnderColor")) ||
                 (edit.Kind == "float" && (edit.Property == "_TopGradation" || edit.Property == "_UnderGradation"))))
                used();
            if (material.Floats.contains("IndependentHairMetal") && material.Colors.contains("IndependentHairSpecular"))
            {
                auto &spec = material.Colors.at("IndependentHairSpecular");
                if (edit.Kind == "color" && edit.Values.size() >= 3 && edit.Property == "_Specular")
                {
                    auto color = EditedColor(edit);
                    color.w = spec.w;
                    spec = color;
                    used();
                }
                if (edit.Kind == "float" && std::isfinite(edit.Number))
                {
                    if (edit.Property == "_Smoothness")
                        spec.w = std::clamp(edit.Number, 0.f, 1.f);
                    if (edit.Property == "_Metallic")
                        material.Floats["IndependentHairMetal"] = std::clamp(edit.Number, 0.f, 1.f);
                }
            }
            if (material.Floats.contains("IndependentDyeRegions"))
            {
                auto prefix = std::string_view(edit.Property);
                if (!prefix.empty() && prefix.back() >= '2' && prefix.back() <= '4')
                    prefix.remove_suffix(1);
                if ((edit.Kind == "color" && prefix == "_Color") ||
                    (edit.Kind == "float" && (prefix == "_Metallic" || prefix == "_Glossiness")))
                {
                    used();
                    continue;
                }
            }
            bool crystal = material.Floats.contains("_ReflectStrength") || material.Floats.contains("_ReflectInt");
            if (crystal && edit.Kind == "color" && edit.Property == "_RimColor" && edit.Values.size() >= 3 &&
                material.Colors.contains("_RimColor"))
            {
                material.Colors["_RimColor"] = EditedColor(edit);
                used();
                continue;
            }
            if (edit.Kind == "queue" && std::isfinite(edit.Number) && edit.Number >= -1 && edit.Number <= 5000)
            {
                material.Queue = int(edit.Number);
                used();
            }
            if (edit.Kind == "color" &&
                (edit.Property == "_Color" || edit.Property == "_BaseColor" || edit.Property == "_EmissionColor") &&
                edit.Values.size() >= 3)
            {
                used();
                material.Colors[edit.Property == "_EmissionColor" ? "_EmissionColor" : "_Color"] = EditedColor(edit);
            }
            else if (edit.Kind == "float" && std::isfinite(edit.Number))
            {
                auto set = [&](const std::string &key, float value)
                {
                    material.Floats[key] = value;
                    used();
                };
                if (edit.Property == "_Glossiness" || edit.Property == "_Smoothness")
                    set("IndependentGloss", std::clamp(edit.Number, 0.f, 1.f));
                if (edit.Property == "_Metallic")
                    set("IndependentMetal", std::clamp(edit.Number, 0.f, 1.f));
                if (edit.Property == "_ExGloss")
                    set("IndependentExtraGloss", std::clamp(edit.Number, 0.f, 1.f));
                if (edit.Property == "_Cutoff")
                    set("IndependentCutoff", std::clamp(edit.Number, 0.f, 1.f));
                if (edit.Property == "_NormalStrength" && surface.Normal && surface.Properties &&
                    material.Floats.contains("IndependentSurfaceChannels") &&
                    material.Floats.at("IndependentSurfaceChannels") == 4)
                    set(edit.Property, std::clamp(edit.Number, 0.f, 4.f));
                if (edit.Property == "_NormalScale")
                    set("_BumpScale", std::clamp(edit.Number, 0.f, 4.f));
                if (edit.Property == "_HighLight" && material.Floats.contains("IndependentHair"))
                    set("_HighLight", std::clamp(edit.Number, 0.f, 64.f));
                if (material.Floats.contains("IndependentHair"))
                {
                    auto &keys = material.Keywords;
                    if ((edit.Property == "_DitherScale" || edit.Property == "_Anisotropy" ||
                         edit.Property == "_AnisotropyContrast") &&
                        ((material.Floats.contains("_SHADERTYPE_HAIRBAYER") &&
                          material.Floats.at("_SHADERTYPE_HAIRBAYER") > .5f) ||
                         std::find(keys.begin(), keys.end(), "_SHADERTYPE_HAIRBAYER") != keys.end()))
                        set(edit.Property, std::clamp(edit.Number, 0.f, 1.f));
                    if (edit.Property == "_Ringoff" || edit.Property == "_Ringcontrolr_onoff")
                        set(edit.Property, edit.Number > .5f ? 1.f : 0.f);
                    if (edit.Property == "_Rimpower")
                        set(edit.Property, std::clamp(edit.Number, .1f, 64.f));
                }
                if (edit.Property == "_HairThickness" && material.Floats.contains("IndependentHair"))
                    set("_HairThickness", std::clamp(edit.Number, 0.f, 1.f));
                if (edit.Property == "_Emission")
                {
                    for (auto key : {"_Emission", "IndependentGlow"})
                        if (material.Floats.contains(key))
                            set(key, std::clamp(edit.Number, 0.f, 6.f));
                }
                if (edit.Property == "_EmissionStrength")
                    set("IndependentEmission", std::clamp(edit.Number, 0.f, 4.f));
                // 随卡的分层宝石可以分别编辑内外层法线、环境反射和折射。
                if (material.Floats.contains(edit.Property))
                {
                    if (edit.Property == "_ReflectStrength" || edit.Property == "_ReflectInt" ||
                        edit.Property == "_RefractInt" || edit.Property == "_ReflectionIntensity" ||
                        edit.Property == "_ReflectStrenth" || edit.Property == "_Reflect2Strenth" ||
                        edit.Property == "_BumpScale")
                        set(edit.Property, std::clamp(edit.Number, 0.f, 4.f));
                    if (crystal)
                    {
                        if (edit.Property == "_RimBias")
                            set(edit.Property, std::clamp(edit.Number, -1.f, 1.f));
                        if (edit.Property == "_RimPower")
                            set(edit.Property, std::clamp(edit.Number, .05f, 64.f));
                        if (edit.Property == "_RimScale" || edit.Property == "_RimStrength" ||
                            edit.Property == "_ColorInt")
                            set(edit.Property, std::clamp(edit.Number, 0.f, 4.f));
                        if (edit.Property == "_RimEmissionSwitch")
                            set(edit.Property, edit.Number > 0 ? 1.f : 0.f);
                    }
                    if (edit.Property == "_IOR")
                        set(edit.Property, std::clamp(edit.Number, 1.f, 3.f));
                }
                if (edit.Property == "_OcclusionStrength" || edit.Property == "_OcculusionStrength" ||
                    edit.Property == "_Roughness" || edit.Property == "_Roughness1")
                    set(edit.Property, std::clamp(edit.Number, 0.f, 1.f));
                if (edit.Property == "_Translucency" && role == "clothes")
                    set(edit.Property, std::clamp(edit.Number, 0.f, 16.f));
                if ((edit.Property == "_TransDirect" || edit.Property == "_DitherSwitch") && role == "clothes")
                    set(edit.Property, std::clamp(edit.Number, 0.f, 1.f));
                bool foil = role == "accessory" && material.Floats.contains("IndependentVeil") &&
                            material.Floats.contains("IndependentDyeRegions") && material.Floats.contains("_Metallic") &&
                            material.Floats.at("_Metallic") > .75f;
                if (foil && material.Floats.contains(edit.Property))
                {
                    if (edit.Property == "_Translucency" || edit.Property == "_TransScattering")
                        set(edit.Property, std::clamp(edit.Number, 0.f, 16.f));
                    if (edit.Property == "_TransNormalDistortion" || edit.Property == "_TransDirect" ||
                        edit.Property == "_TransAmbient" || edit.Property == "_TransShadow")
                        set(edit.Property, std::clamp(edit.Number, 0.f, 1.f));
                }
                if (role == "accessory" && material.Floats.contains("_IriBrightness") &&
                    (edit.Property == "_IriBrightness" || edit.Property == "_IriHue" ||
                     edit.Property == "_IriContrast" || edit.Property == "_IriSaturation"))
                    set(edit.Property, std::clamp(edit.Number, 0.f, 2.f));
                if (edit.Property == "_TransmissionStrength")
                    set("_TransmissionStrength", std::clamp(edit.Number, 0.f, foil ? 8.f : 2.f));
                if (edit.Property == "_Mode" && edit.Number >= 0 && edit.Number <= 3)
                    set("_Mode", edit.Number);
            }
            else if (edit.Kind == "texture" && edit.Texture &&
                     (edit.Property == "_MainTex" || edit.Property == "_BumpMap" || edit.Property == "_NormalMap" ||
                      edit.Property == "_MetallicGlossMap" || edit.Property == "_MetalicGlossMap" ||
                      SurfaceChannels(edit.Property) || edit.Property == "_OcclusionMap" || edit.Property == "_EmissionMap"))
            {
                try
                {
                    auto image = std::make_shared<GpuTextureData>(ImageLayer(*edit.Texture, TextureLayout::Mod));
                    image->Name = name + edit.Property;
                    image->Srgb = edit.Property == "_MainTex";
                    if (edit.Property == "_EmissionMap")
                        surface.Emissive = image;
                    else if (image->Srgb)
                    {
                        material.Floats["IndependentMainOverride"] = 1;
                        surface.Texture = image;
                    }
                    else if (normalMap)
                    {
                        surface.Normal = image;
                        if (edit.Property == "_NormalMap")
                            material.Floats["IndependentNormalAlias"] = 1;
                        else
                            material.Floats.erase("IndependentNormalAlias");
                        applyNormalUV();
                    }
                    else if (edit.Property == "_OcclusionMap")
                    {
                        Occlusion(surface, *image, 1, token);
                        surface.Material->Floats["IndependentOcclusionOverride"] = 1;
                        surface.MissingOcclusion = false;
                    }
                    else
                    {
                        surface.Properties = image;
                        if (auto channels = SurfaceChannels(edit.Property))
                            material.Floats["IndependentSurfaceChannels"] = channels;
                        else
                            material.Floats.erase("IndependentSurfaceChannels");
                    }
                    if (edit.Scale.empty() && edit.Offset.empty())
                        used();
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
        // 在所有贴图和透光开关处理后再匹配，避免编辑在原卡内的排列顺序决定是否生效。
        if (role != "clothes" || !surface.Finish || surface.Properties || !TransmittingSatin(material))
            return;
        for (size_t index = 0; index < definition.MaterialEdits.size(); ++index)
        {
            const auto &edit = definition.MaterialEdits[index];
            if (edit.ObjectType != type || edit.Slot != slot || edit.Name != name || edit.Kind != "float" ||
                !std::isfinite(edit.Number) || !material.Floats.contains(edit.Property) ||
                (edit.Property != "_TransAmbient" && edit.Property != "_TransScattering"))
                continue;
            material.Floats[edit.Property] = std::clamp(edit.Number, 0.f, edit.Property == "_TransAmbient" ? 1.f : 128.f);
            definition.UsedMaterialEdits.insert(index);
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

    // 发片的 ID 图将两个独立的分束值写进 R/G，B 在空白区接近白色、在发束内降低。
    // 共同变化的蓝紫色漫反射图不能按这种方式解码，否则会丢失作者手绘的颜色。
    bool DecodeStrandIds(GpuTextureData &texture, GpuMaterialData &material, std::stop_token token)
    {
        auto base = material.Colors.find("_BaseColor");
        auto assigned = [&](const char *key)
        {
            auto p = material.Textures.find(key);
            return p != material.Textures.end() && p->second.Texture.PathId != 0;
        };
        if (base == material.Colors.end() || !assigned("_BumpMap") || assigned("_ColorMask") ||
            texture.Format != 4 || texture.Width < 64 ||
            texture.Height < 64 || texture.Width > 8192 || texture.Height > 8192 ||
            texture.Bytes.size() < 4 * size_t(texture.Width) * texture.Height)
            return false;
        auto color = base->second;
        if (!std::isfinite(color.x) || !std::isfinite(color.y) || !std::isfinite(color.z) ||
            std::max({color.x, color.y, color.z}) > .5f)
            return false;
        StrandChannels channels;
        int clear = 0;
        double background = 0, foreground = 0;
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
            {
                int row = (2 * y + 1) * texture.Height / 128, col = (2 * x + 1) * texture.Width / 128;
                auto p = texture.Bytes.data() + 4 * (row * texture.Width + col);
                if (p[3] < 23)
                {
                    ++clear;
                    background += p[2];
                }
                if (p[3] <= 158)
                    continue;
                channels.Add(p[0], p[1]);
                foreground += p[2];
            }
        if (channels.Count < 245 || clear < 320 || background < 226. * clear ||
            foreground / channels.Count + 19 > background / clear || !channels.Independent())
            return false;
        // 在 CPU 上先合成底图，导出、透明度检测和实时预览都使用相同的发色。
        for (size_t i = 0, n = 4 * size_t(texture.Width) * texture.Height; i < n; i += 4)
        {
            if (i % 262144 == 0)
                CheckCancelled(token);
            auto p = texture.Bytes.data() + i;
            float strand = (p[0] + p[1]) / 510.f;
            auto dye = [&](float value)
            {
                float level = std::max(.022f, value) * (.71f + .58f * strand);
                return uint8_t(255 * std::clamp(level, 0.f, 1.f) + .5f);
            };
            p[0] = dye(color.x);
            p[1] = dye(color.y);
            p[2] = dye(color.z);
        }
        material.Floats["IndependentStrandIds"] = 1;
        material.Colors["_Color"] = {1, 1, 1, 1};
        return true;
    }

    // rendAccessory 只描述挂件，底图仍可能带羽毛、蕾丝或镂空边缘。
    // 与头发共用发丝着色器的细束则保留原来的发根和发梢染色。
    bool ApplyHairOrnament(GpuMaterialData &material, const Parameter &parameters, int slot, bool opaque)
    {
        if (slot < 0 || slot >= 3)
            return false;
        const auto &colors = parameters.Get("acsColorInfo");
        if (!ItemAt(colors, slot).Has("color"))
            return false;
        auto &f = material.Floats;
        if (!opaque && f.contains("_HighLight") && !f.contains("_Mode"))
            return false;
        f["IndependentOrnament"] = 1;
        if (!opaque)
            f["IndependentOrnamentAlpha"] = 1;
        material.Colors["_Color"] = Color(ItemAt(colors, slot).Get("color"));
        return true;
    }

    bool UsesHairDye(const NativeAssetEntry &entry)
    {
        // 配饰的 TexD、TexC 也可指向普通的漫反射图和染色遮罩。仅发束图集约定了发根和发梢通道。
        for (auto key : {"TexD", "TexC"})
        {
            auto name = entry.Get(key);
            for (auto &c : name)
                if (c >= 'A' && c <= 'Z')
                    c = char(c - 'A' + 'a');
            if (name.find("hair_t_d_") != std::string::npos || name.find("hair_t_c_") != std::string::npos)
                return true;
        }
        return false;
    }

    std::optional<GpuTextureData> SharedMaterialMaps::Strands(const NativeAssetEntry &entry, std::string_view field,
                                                               std::stop_token token, std::string *provider,
                                                               bool explicitHair, bool embedded)
    {
        // 按清单明确声明的路径查当前角色的发束图集。备用预制件限定同一归档、同一贴图声明。
        // 每个角色只查询同一图集一次，并限制额外读盘和解压量。
        if (entry.Archive.empty() || entry.Guid.empty() || (field != "TexD" && field != "TexC") ||
            (!explicitHair && !UsesHairDye(entry) && (entry.Category < 300 || entry.Category > 303)))
            return {};
        auto name = entry.Get(field);
        auto group = entry.Get("TexAB");
        if (name.empty() || name == "0" || name == "-" || group.empty() || group == "0" || group == "-")
            return {};
        auto [result, inserted] = strands_.try_emplace(
            StrandKey{entry.Archive, entry.Guid, std::string(field), group, name, embedded});
        auto cached = [&]()
        {
            if (provider)
                *provider = result->second.Provider;
            return result->second.Image;
        };
        if (!inserted)
            return cached();
        auto candidates = catalog_.AtlasSources(entry, field);
        // 已有同名本地贴图时，只需查询本层或更高层的单图覆盖。避免重读整个预制件。
        if (embedded)
        {
            if (candidates.empty() || !candidates.front().ends_with(".png"))
                return {};
            candidates.resize(1);
        }
        else
        {
            // 精确路径始终先于同包中的备用图集，避免按字母顺序先取到另一版同名纹理。
            for (const auto &other : catalog_.Entries())
            {
                if (other.Archive != entry.Archive || other.Guid != entry.Guid || other.Bundle == entry.Bundle ||
                    other.Bundle.empty() || other.Get("TexAB") != group || other.Get(field) != name)
                    continue;
                if (other.Bundle != group && std::find(candidates.begin(), candidates.end(), other.Bundle) == candidates.end())
                    candidates.push_back(other.Bundle);
                if (candidates.size() >= 32)
                    break;
            }
        }
        if (candidates.empty() || !remaining_)
            return {};
        for (const auto &relative : candidates)
        {
            CheckCancelled(token);
            try
            {
                auto path = catalog_.ArchivedBundle(entry, relative, remaining_);
                if (!path)
                    continue;
                GpuTextureData texture;
                if (relative.ends_with(".png"))
                {
                    texture = ImageLayer({*path}, TextureLayout::Mod);
                    texture.Name = name;
                }
                else
                {
                    NativeGpuAssetReader source(*path, catalog_.Database().get(), cache_, token);
                    auto id = source.TryFind(name, 28);
                    if (!id || !id->PathId || id->FileId)
                        continue;
                    texture = source.Texture(id->PathId);
                }
                if (texture.Width < 64 || texture.Height < 64 || texture.Width > 4096 || texture.Height > 4096 ||
                    texture.Dimension != 2 || texture.ImageCount != 1 || texture.Bytes.size() > 64 * 1024 * 1024)
                    continue;
                auto decoded = Rgba(std::move(texture), 1024);
                // 纯色占位图和没有透明通道的同名遮罩不能替换透空的发丝。
                if (TextureOpacity(decoded) != OpacityRange::Cutout)
                    continue;
                result->second.Provider = Utf8(catalog_.Provider(*path));
                result->second.Image = std::move(decoded);
                break;
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &)
            {
                CheckCancelled(token);
            }
        }
        return cached();
    }

    std::shared_ptr<const GpuTextureData> SharedMaterialMaps::Texture(NativeGpuAssetReader &reader,
                                                                      const std::filesystem::path &bundle,
                                                                      GpuAssetPointer ptr, std::stop_token token)
    {
        if (!ptr.PathId || ptr.FileId)
            return {};
        CheckCancelled(token);
        auto [entry, inserted] = images_.try_emplace(std::pair{bundle, ptr.PathId});
        if (!inserted)
            return entry->second;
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
            entry->second = std::make_shared<GpuTextureData>(std::move(data));
            return entry->second;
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
    }

    void SharedMaterialMaps::Bind(NativeSceneRenderer &renderer, NativeGpuAssetReader &reader,
                                  const std::filesystem::path &bundle, std::stop_token token,
                                  ResourceResolution *resolution)
    {
        const auto &material = *renderer.Materials.front();
        auto load = [&](const char *name) -> std::shared_ptr<const GpuTextureData>
        {
            auto binding = material.Textures.find(name);
            if (binding == material.Textures.end())
                return {};
            const auto pointer = binding->second.Texture;
            if (pointer.FileId || !pointer.PathId)
                return {};
            // 同一立方贴图可同时供内外两个材质和多件饰品使用。PathID 只在当前包内唯一。
            auto [entry, inserted] = cubes_.try_emplace(std::pair{bundle, pointer.PathId});
            if (!inserted)
                return entry->second;
            try
            {
                CheckCancelled(token);
                if (reader.AssetClass(pointer.PathId) != 89)
                    return {};
                auto cube = reader.Texture(pointer.PathId);
                if (cube.Dimension != 4 || cube.ImageCount != 6 || cube.Width != cube.Height || cube.Width > 4096 ||
                    cube.Bytes.empty() || cube.Bytes.size() > 128 * 1024 * 1024)
                    return {};
                entry->second = std::make_shared<GpuTextureData>(std::move(cube));
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &)
            {
                // 损坏的可选反射贴图不会影响部件的底色、法线或几何。
                CheckCancelled(token);
            }
            return entry->second;
        };
        Vector4 uv{};
        float amplitude = 0;
        // _Occlusion 的 RGB 保存发片遮蔽，A 保存细丝起伏。缺图后从法线重建的发束已使用同一张图。
        if (StrandOcclusionBinding(material, uv))
        {
            auto shade = Texture(reader, bundle, material.Textures.at("_Occlusion").Texture, token);
            if (shade)
            {
                renderer.StrandOcclusion = shade;
                renderer.StrandOcclusionUV = uv;
                if (resolution)
                    resolution->Texture(shade->Name);
            }
            else if (resolution)
                MissingMaterialChannel(*resolution, material, "_Occlusion");
        }
        if (StrandDetailBinding(material, uv, amplitude))
        {
            auto detail = Texture(reader, bundle, material.Textures.at("_DetailMask").Texture, token);
            if (detail && StrandDetailNormal(*detail))
            {
                renderer.StrandDetail = detail;
                renderer.StrandDetailUV = uv;
                renderer.StrandRelief = {amplitude, HasEncodedNormalY(*detail) ? 1.f : 0.f, 0, 0};
            }
            else if (!detail && resolution)
                MissingMaterialChannel(*resolution, material, "_DetailMask");
        }
        auto reflection = [&](const char *key)
        {
            auto cube = load(key);
            if (!cube && resolution)
                MissingMaterialChannel(*resolution, material, key, "立方贴图缺失或不是可读取的六面纹理");
            return cube;
        };
        renderer.ReflectionCube = reflection("_ReflectCube");
        if (!renderer.ReflectionCube && material.Floats.contains("_UseCubemap") &&
            material.Floats.at("_UseCubemap") > 0)
            renderer.ReflectionCube = reflection("_CubeMap");
        renderer.RefractionCube = reflection("_RefractCube");
        if (!renderer.RefractionCube)
            renderer.RefractionCube = reflection("_Reflect2Cube");
    }

    bool SheerLegwear(const GpuMaterialData &material, const GpuTextureData &image)
    {
        const auto &f = material.Floats;
        auto enabled = [&](const char *key, float minimum)
        {
            auto it = f.find(key);
            return it != f.end() && std::isfinite(it->second) && it->second >= minimum;
        };
        if (f.contains("_Mode") || !enabled("_DitherSwitch", .5f) || !enabled("_Translucency", 4.f) ||
            enabled("_TransmissionStrength", .01f) || image.Width < 16 || image.Height < 16 || image.Width > 8192 ||
            image.Height > 8192 || image.Format != 4 || image.Bytes.size() < size_t(image.Width) * image.Height * 4)
            return false;
        // 部分纱织物的底色接近不透明。只检查有效区域，并区分整片透光和边缘的抗锯齿。
        int fabric{}, sheer{};
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
            {
                int row = (2 * y + 1) * image.Height / 128;
                int col = (2 * x + 1) * image.Width / 128;
                auto a = image.Bytes[4 * (row * image.Width + col) + 3];
                if (a > 35)
                {
                    ++fabric;
                    sheer += a < 252;
                }
            }
        return fabric >= 96 && sheer * 2 > fabric;
    }

    void MissingMaterialChannel(ResourceResolution &report, const GpuMaterialData &material,
                                const std::string &channel, std::string_view detail)
    {
        auto it = material.Textures.find(channel);
        if (it == material.Textures.end() || !it->second.Texture.PathId)
            return; // 只声明了槽位、未指定贴图时采用默认材质是正常情况。
        const auto &ptr = it->second.Texture;
        std::string message = material.Name + " " + channel + " #" + std::to_string(ptr.PathId) + " ";
        if (ptr.FileId)
            message += "引用了未解析的外部文件 " + std::to_string(ptr.FileId);
        else
            message += detail.empty() ? "缺少可用的贴图" : std::string(detail);
        report.Fail(ResourceState::IncompleteMaterial, std::move(message));
    }

    Surface LoadSurface(NativeGpuAssetReader &reader, const GpuAssetPointer &pointer, const NativeAssetEntry &entry,
                        CharacterDefinition &definition, const Parameter &parameters, const std::string &role, int slot,
                        int ornament, SharedMaterialMaps &images, const std::filesystem::path &bundle,
                        std::stop_token token, ResourceResolution *resolution, StrandSettings settings,
                        const FabricPatterns *patterns)
    {
        Bytes patternZones;
        const bool explicitHair = settings.Explicit;
        auto mat = std::make_shared<GpuMaterialData>();
        if (pointer.PathId && !pointer.FileId)
        {
            try
            {
                *mat = reader.Material(pointer.PathId);
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &e)
            {
                CheckCancelled(token);
                if (resolution)
                    resolution->Fail(ResourceState::IncompleteMaterial, "材质 #" + std::to_string(pointer.PathId) +
                                             " 无法读取，已保留模型并使用独立材质。" + e.what());
            }
        }
        auto texture = [&](const std::string &name, int size = 0) -> std::optional<GpuTextureData>
        {
            if (auto it = mat->Textures.find(name); it != mat->Textures.end())
            {
                auto ptr = it->second.Texture;
                if (!ptr.PathId)
                    return {};
                try
                {
                    if (!ptr.FileId && reader.AssetClass(ptr.PathId) == 28)
                    {
                        auto decoded = Rgba(reader.Texture(ptr.PathId), size);
                        if (resolution && name != "_MainTex")
                            resolution->Texture(decoded.Name);
                        return decoded;
                    }
                    if (resolution && name != "_MainTex")
                        MissingMaterialChannel(*resolution, *mat, name, "包内没有对应的纹理对象");
                }
                catch (const Cancelled &)
                {
                    throw;
                }
                catch (const std::exception &e)
                {
                    CheckCancelled(token);
                    if (resolution && name != "_MainTex")
                        MissingMaterialChannel(*resolution, *mat, name, e.what());
                }
            }
            return {};
        };
        auto named = [&](const std::string &name, bool channel = false) -> std::optional<GpuTextureData>
        {
            try
            {
                auto image = NamedTexture(reader, name);
                if (channel && image && resolution)
                    resolution->Texture(image->Name);
                return image;
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &e)
            {
                CheckCancelled(token);
                if (resolution)
                    resolution->Fail(ResourceState::IncompleteMaterial, "贴图 " + name + " 无法读取。" + e.what());
                return {};
            }
        };
        auto main = texture("_MainTex");
        if (!main)
            main = named(entry.Get("MainTex"));
        bool hair = role == "hair" || (role == "accessory" && (explicitHair || UsesHairDye(entry)));
        if (hair && ornament < 0)
        {
            auto field = definition.Hair.Int("shaderType") == 0 ? "TexD" : "TexC";
            auto requested = entry.Get(field);
            if (resolution)
                resolution->DeclareTexture(requested);
            // 仅对 CmpHair.rendHair 或 CmpAccessory.typeHair 指定的发片应用图集切换。
            // 未声明的挂件仍优先使用自己的材质。缺图时只恢复当前发束，保留其他子材质。
            bool strandShader = mat->Floats.contains("_HighLight") && !mat->Floats.contains("_Mode");
            if (!main || (explicitHair && (strandShader || main->Name == requested)))
            {
                if (!main || main->Name != requested)
                    if (auto local = named(requested))
                        main = std::move(local);
                std::string provider;
                bool embedded = main && main->Name == requested;
                if (auto selected = images.Strands(entry, field, token, &provider, explicitHair, embedded))
                {
                    main = std::move(selected);
                    mat->Floats["IndependentSharedStrands"] = 1;
                    if (resolution && !provider.empty())
                        resolution->TextureProvider = std::move(provider);
                }
            }
            if (resolution && main && resolution->TextureProvider.empty())
                resolution->TextureProvider = resolution->Provider;
        }
        if (!main && role == "accessory" && !hair)
            main = named(entry.Get("TexD"));
        if (resolution)
        {
            resolution->Material(mat->Name);
            if (!pointer.PathId || pointer.FileId)
                resolution->Fail(ResourceState::IncompleteMaterial, "网格没有可直接读取的材质，已用独立材质。");
        }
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
        const bool ramp = !hair && main && IsGradientGlow(*mat);
        const bool noise = !hair && mat->Floats.contains("_Blend2") && mat->Floats.at("_Blend2") == 1 &&
                           mat->Floats.contains("_Emission");
        if (ramp || noise)
        {
            try
            {
                // 有的发光层只给颜色和噪声纹理，主纹理缺失时用白色单位像素。
                auto mask = texture(ramp ? "_Shape2Tex" : "_Noise");
                bool flow = !ramp && !mask && main.has_value();
                if (flow)
                    mask = texture("_Flow");
                auto gradient = ramp ? texture("_ColorRampTexGradient") : std::nullopt;
                if (mask && (!ramp || gradient))
                {
                    // 先应用人物卡对主纹理和发光强度的修改，动态和导出路径共用修改后的图。
                    Surface overlay{tex, std::make_shared<GpuMaterialData>(*mat), {}, {}, {}, {}};
                    overlay.Material->Colors.try_emplace("_Color", Vector4{1, 1, 1, 1});
                    ApplyMaterialEdits(overlay, definition, role, slot, token);
                    if (gradient ? PrepareGradientGlow(overlay, std::move(*mask), std::move(*gradient), token)
                                 : PrepareGlow(overlay, std::move(*mask), flow ? "_Flow" : "_Noise", token))
                        return overlay;
                }
                if (ramp)
                {
                    definition.Diagnostics.push_back("随卡渐变特效缺少可用遮罩或色带 " + mat->Name);
                    if (resolution)
                        resolution->Fail(ResourceState::IncompleteMaterial, definition.Diagnostics.back());
                }
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &e)
            {
                definition.Diagnostics.push_back("发光遮罩未应用 " + mat->Name + " " + e.what());
            }
        }
        bool decorated = main && ApplyHairOrnament(*mat, parameters, ornament, opacity == OpacityRange::Solid);
        if (decorated && opacity != OpacityRange::Solid && mat->Textures.contains("_ColorMask"))
        {
            // 发饰图集可同时含有宝石、金属和羽毛，各区的光泽和颜色不能互相覆盖。
            if (auto mask = texture("_ColorMask"))
                finish = ApplyDyeMask(*tex, *mask, *mat, parameters.Get("acsColorInfo"), definition, role, slot, token);
        }
        else if (!decorated && !hair && role == "accessory" && (entry.Category == 351 || entry.Category == 352) &&
                 opacity == OpacityRange::Cutout &&
                 (DecodeStrandIds(*tex, *mat, token) || PaintedLocks(*tex, *mat)))
        {
            SetHairFinish(*mat, parameters);
            mat->Colors["_Color"] = {1, 1, 1, 1};
        }
        else if (hair && !decorated)
        {
            SetHairFinish(*mat, parameters);
            // 编辑器保存的发丝底图也需要参与染色。若替换图损坏，继续用随卡资源包的原始底图。
            const bool strands = role == "hair" && ornament < 0 && mat->Floats.contains("_HighLight") &&
                                 !mat->Floats.contains("_Mode");
            if (strands)
                SetStrandSettings(*mat, entry, settings);
            bool original = main.has_value();
            if (strands && ApplyStrandTexture(*tex, *mat, definition, slot, token))
                original = true;
            if (!original)
            {
                // 发饰可能只引用原始程序中的公共发丝纹理。依照发束 UV 生成有尖梢的发丝透明度。
                mat->Floats["IndependentStrandFallback"] = 1;
                tex->Width = tex->Height = 512;
                tex->Bytes.resize(size_t(tex->Width) * tex->Height * 4);
                for (int y = 0; y < tex->Height; ++y)
                    for (int x = 0; x < tex->Width; ++x)
                    {
                        float t = y / 512.f, u = x / 512.f;
                        float strand = std::sin((u + .013f * t) * 551.f) + .5f * std::sin((u - .017f * t) * 259.f);
                        auto pixel = tex->Bytes.data() + 4 * (y * 512 + x);
                        // 缺少发丝图的发片使用沿 UV 方向的发根、发梢两层遮罩，兼容下方的分区染发。
                        float root = std::clamp((.49f - t) * 2.1f, 0.f, 1.f);
                        float tip = std::clamp((t - .49f) * 2.1f, 0.f, 1.f);
                        float grain = 127.f + 49.f * strand;
                        pixel[0] = uint8_t(grain + 43.f * root - 44.f * tip);
                        pixel[1] = uint8_t(grain);
                        pixel[2] = uint8_t(grain + 44.f * tip - 43.f * root);
                        float taper = std::max(t - .73f, 0.f) * 3.34f;
                        float fibers = .24f * std::sin(88.f * u + 2.f * t);
                        pixel[3] = uint8_t(255 * std::clamp(.91f + strand * .36f + fibers - taper, 0.f, 1.f));
                    }
            }
            std::optional<GpuTextureData> gradient;
            if (((!original || mat->Floats.contains("IndependentSharedStrands")) && mat->Floats.contains("_HighLight")) ||
                (original && strands && (ClassifyStrands(*tex) == StrandMap::Mask || mat->Floats.contains("_ColorMask_A0B1"))))
            {
                // B 遮罩即使全红也表示作者指定的单色发束。只有缺图或解码失败时才回退到 A。
                auto read = [&](const char *key)
                {
                    CheckCancelled(token);
                    try
                    {
                        gradient = texture(key, 1024);
                    }
                    catch (const Cancelled &)
                    {
                        throw;
                    }
                    catch (const std::exception &e)
                    {
                        definition.Diagnostics.push_back("发色渐变未加载 " + mat->Name + " " + key + " " + e.what());
                    }
                };
                if (mat->Floats.contains("_ColorMask_A0B1") && mat->Floats.at("_ColorMask_A0B1") > .5f)
                    read("_ColorMask_B");
                if (!gradient)
                    read("_ColorMask");
            }
            ApplyHairDye(*tex, gradient ? &*gradient : nullptr, *mat, parameters, definition, role, slot, ornament,
                         token);
        }
        else if (!decorated)
        {
            // 只用于共用头围的配饰拟合。镂空头饰仍按原材质裁切，不能统一改为半透明。
            if (role == "accessory" && (entry.Category == 351 || entry.Category == 352) &&
                opacity == OpacityRange::Cutout && mat->Floats.contains("_Mode") && mat->Floats.at("_Mode") == 0)
                mat->Floats["IndependentOpenwork"] = 1;
            auto field = role == "clothes" ? "baseColor" : "color";
            auto maskName = DyeMaskName(entry, mat->Name, tex->Name);
            // 一个预制件内的不同衣片可能各自携带材质，条目里的主遮罩只适合配对的底图。
            auto mainName = entry.Get("MainTex");
            bool placeholder = mainName == "0" || mainName == "-";
            // 未配色的衣片保留作者绘制的颜色。带毛发效果的绒边有自己的多色遮罩。
            bool fixed = role == "clothes" && placeholder &&
                         std::find(mat->Keywords.begin(), mat->Keywords.end(), "_HAIREFFECT_ON") == mat->Keywords.end();
            // 部分清单把金属度贴图也填进染色栏，不能用它为已经上色的底图分区。
            if (role == "clothes" && mat->Textures.contains("_ColorMask") && !maskName.empty())
                if (auto id = reader.TryFind(maskName, 28); id && id->PathId && !id->FileId)
                    for (auto key : {"_MetallicGlossMap", "_MetalicGlossMap"})
                        if (auto prop = mat->Textures.find(key); prop != mat->Textures.end() &&
                            prop->second.Texture.FileId == 0 && prop->second.Texture.PathId == id->PathId &&
                            mat->Textures.at("_ColorMask").Texture.PathId)
                        {
                            maskName.clear();
                            fixed = true;
                        }
            auto mask = named(maskName, true);
            if (!mask && !fixed)
                mask = texture("_ColorMask");
            // 指定切面反射图的内外层使用各自的材质色。清单的 TexC 只给普通染色层，
            // 否则同一底图会把两层的光滑度、法线和颜色全部烘成一个区域。
            if (!mask && role == "accessory" && !mat->Textures.contains("_ReflectCube") &&
                !tex->Name.empty() && tex->Name == entry.Get("TexD"))
                mask = named(entry.Get("TexC"), true);
            if (fixed && !mask)
                mat->Colors["_Color"] = {1, 1, 1, 1};
            else if (mask)
                finish = ApplyDyeMask(*tex, *mask, *mat, colors, definition, role, slot, token, patterns,
                                      &patternZones);
            else if ((!mainName.empty() && (!main || tex->Name == mainName)) ||
                     (placeholder && role == "accessory" && !colors.Children.empty()))
            {
                mat->Colors["_Color"] = DyeColor(ItemAt(colors, 0).Get(field));
                if (mat->Colors.at("_Color").w < 1)
                    mat->Floats["IndependentDyeOpacity"] = 1;
            }
            else if (mat->Colors.contains("_BaseColor") && !mat->Colors.contains("_Color"))
                mat->Colors["_Color"] = mat->Colors.at("_BaseColor");
            // 列表的 0 和 - 表示不提供颜色图集。配饰仍能以第一槽着色，光泽沿用材质本身。
            if (!mask && main && (mainName.empty() || placeholder || fixed))
                mat->Floats["IndependentUndyed"] = 1;
        }
        mat->Colors.try_emplace("_Color", Vector4{1, 1, 1, 1});
        auto map = [&](const std::string &key) -> std::shared_ptr<const GpuTextureData>
        {
            auto it = mat->Textures.find(key);
            if (it == mat->Textures.end())
                return {};
            auto ptr = it->second.Texture;
            return images.Texture(reader, bundle, ptr, token);
        };
        auto normal = map("_BumpMap"), properties = map("_MetallicGlossMap");
        if (!properties)
            properties = map("_MetalicGlossMap");
        if (!properties && !hair)
            for (auto key : PackedMaps)
                if ((properties = map(key)))
                {
                    mat->Floats["IndependentSurfaceChannels"] = SurfaceChannels(key);
                    break;
                }
        if (!normal)
        {
            normal = map("_NormalMap");
            if (normal)
                mat->Floats["IndependentNormalAlias"] = 1;
        }
        if (role == "accessory" && !hair && opacity == OpacityRange::Cutout && normal &&
            (parameters.String("parentKey") == "N_Back" || parameters.String("parentKey") == "N_Neck"))
        {
            auto label = normal->Name;
            for (auto &c : label)
                if (c >= 'A' && c <= 'Z')
                    c = char(c - 'A' + 'a');
            // 纤维和皮革内衬经常共用配饰色槽。绒面只继承染色，不能使用搭扣的金属度。
            if (label.find("fur") != std::string::npos || label.find("fluff") != std::string::npos)
                mat->Floats["IndependentPile"] = 1;
        }
        if (hair && normal && mat->Floats.contains("IndependentStrandFallback") &&
            normal->Width <= 2048 && normal->Height <= 2048)
        {
            try
            {
                auto shade = map("_Occlusion");
                if (images.Recover(*tex, normal, shade, token))
                    mat->Floats["IndependentStrandRidges"] = 1;
                else
                    ApplyStrandCoverage(*tex, Rgba(*normal, 1024), token);
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &e)
            {
                definition.Diagnostics.push_back("未能从随卡法线生成发束遮罩 " + mat->Name + " " + e.what());
            }
        }
        // 普通材质的自发光贴图独立于染色区和 AO。仅使用随包显式启用的绑定。
        auto active = [&](std::string_view flag)
        {
            return std::find(mat->Keywords.begin(), mat->Keywords.end(), flag) != mat->Keywords.end();
        };
        bool emissionEnabled = !hair && (active("_EMISSION_TEXTURED") || active("_EMISSION"));
        auto emissive = emissionEnabled ? map("_EmissionMap") : nullptr;
        Surface result{std::move(tex), std::move(mat), std::move(normal), std::move(properties), std::move(finish), {},
                       std::move(emissive)};
        std::string occlusionFailure;
        if (auto it = result.Material->Textures.find("_OcclusionMap"); it != result.Material->Textures.end())
        {
            auto ptr = it->second.Texture;
            try
            {
                if (ptr.PathId && !ptr.FileId && reader.AssetClass(ptr.PathId) == 28)
                {
                    auto image = reader.Texture(ptr.PathId);
                    if (resolution)
                        resolution->Texture(image.Name);
                    int channel = image.Format == 26 ? 0 : image.Format == 1 ? 3 : 1;
                    auto occlusion = Rgba(std::move(image), WovenSurface(result, channel) ? 1024 : 512);
                    if (role == "clothes" && result.Normal && result.Finish &&
                        ReflectiveInlay(*result.Texture, occlusion))
                        result.Material->Floats["IndependentInlay"] = 1;
                    if (role != "clothes" || channel != 1 || !result.Finish ||
                        !UnrelatedOcclusion(*result.Texture, occlusion))
                        Occlusion(result, occlusion, channel, token);
                }
                else if (ptr.PathId)
                    occlusionFailure = "包内没有对应的纹理对象";
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &e)
            {
                CheckCancelled(token);
                occlusionFailure = e.what();
                if (occlusionFailure.empty())
                    occlusionFailure = "无法读取包内的遮蔽贴图";
            }
        }
        result.MissingOcclusion = !occlusionFailure.empty();
        ApplyMaterialEdits(result, definition, role, slot, token);
        if (!result.GlowLayer && (role == "clothes" || role == "accessory"))
        {
            auto load = [&](GpuAssetPointer id) { return images.Texture(reader, bundle, id, token); };
            result.ClothDetail = ResolveClothDetail(*result.Material, definition, role, slot, load, resolution, token);
        }
        if (resolution)
        {
            auto &f = result.Material->Floats;
            if (result.MissingOcclusion)
                MissingMaterialChannel(*resolution, *result.Material, "_OcclusionMap", occlusionFailure);
            else if (f.contains("IndependentOcclusionOverride"))
                resolution->Texture(result.Material->Name + " · 卡内 _OcclusionMap");
            if (f.contains("IndependentMainOverride") || main || f.contains("IndependentStrandTexture"))
                resolution->Texture(result.Texture->Name);
            else if (hair || (result.Material->Textures.contains("_MainTex") &&
                              result.Material->Textures.at("_MainTex").Texture.PathId))
            {
                MissingMaterialChannel(*resolution, *result.Material, "_MainTex", "包内没有对应的主贴图");
                auto fallback = f.contains("IndependentStrandRidges") ? "根据随卡法线和遮蔽图重建发丝遮罩" :
                                f.contains("IndependentStrandFallback") ? "独立发束遮罩" : "保留材质颜色";
                resolution->FallbackTexture(result.Material->Name + " · " + fallback);
                resolution->Fail(ResourceState::IncompleteMaterial, "缺少主贴图，已使用替代材质。");
            }
            // 同义通道或卡内 MaterialEditor 替换图成功时，该通道已有数据。
            auto check = [&](const char *name)
            {
                auto binding = result.Material->Textures.find(name);
                if (binding == result.Material->Textures.end() || !binding->second.Texture.PathId)
                    return;
                auto &ptr = binding->second.Texture;
                bool present = !ptr.FileId && reader.AssetClass(ptr.PathId) == 28;
                MissingMaterialChannel(*resolution, *result.Material, name, present ?
                                       "纹理无法解码或尺寸超过限制" : "包内没有对应的纹理对象");
            };
            if (!result.Normal)
            {
                check("_BumpMap");
                check("_NormalMap");
            }
            if (!result.Properties)
            {
                check("_MetallicGlossMap");
                check("_MetalicGlossMap");
                if (!hair)
                    for (auto key : PackedMaps)
                        check(key);
            }
            if (!result.Emissive && emissionEnabled)
                check("_EmissionMap");
        }
        if (result.Properties && (role == "clothes" || role == "accessory") &&
            result.Material->Floats.contains("_GlossMin") && result.Material->Floats.contains("_Metallic") &&
            !UsesGlossAlpha(*result.Properties))
            result.Material->Floats["IndependentScalarGloss"] = 1;
        if (result.Normal && result.Finish && (role == "clothes" || role == "accessory") &&
            HasEncodedNormalY(*result.Normal))
            result.Material->Floats["IndependentEncodedNormalY"] = 1;
        if (role == "accessory" && hair && result.Material->Floats.contains("IndependentHair") &&
            !result.Material->Floats.contains("IndependentStrandFallback"))
            DecodeStrandIds(*result.Texture, *result.Material, token);
        if (result.Material->Floats.contains("IndependentMainOverride"))
            patternZones.clear();
        ApplyLayers(*result.Texture, definition, role, slot, TextureLayout::Mod, token, nullptr, patternZones);
        // 只有仍有可见染色像素的区域算作已应用。替换底图和全覆盖的印花会清空相应位。
        if (!patternZones.empty())
        {
            int mask = 0;
            for (auto zones : patternZones)
                mask |= zones;
            if (mask)
                result.Material->Floats["IndependentPatternMask"] = float(mask);
        }
        if (result.Material->Floats.contains("IndependentDyeOpacity"))
        {
            // 无遮罩时材质只有一个染色槽。烘入同一通道，使衣物遮挡检测和导出的贴图也能读取覆盖率。
            auto &coverage = result.Material->Colors.at("_Color").w;
            if (coverage < 1 && std::isfinite(coverage))
            {
                for (size_t i = 3; i < result.Texture->Bytes.size(); i += 4)
                {
                    if (i % 262144 == 3)
                        CheckCancelled(token);
                    result.Texture->Bytes[i] = uint8_t(result.Texture->Bytes[i] * std::max(0.f, coverage) + .5f);
                }
                coverage = 1;
            }
        }
        if (role == "clothes" && UsesFabricBlend(*result.Material, *result.Texture))
            result.Material->Floats["IndependentFabricBlend"] = 1;
        if (role == "clothes" && (slot == 5 || slot == 6) && SheerLegwear(*result.Material, *result.Texture))
            result.Material->Floats["IndependentSheerKnit"] = 1;
        return result;
    }
}
