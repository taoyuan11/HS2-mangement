#include "Character/IndependentTexture.h"
#include "Character/IndependentAppearance.h"
#include "Common/Core.h"
#include <algorithm>
#include <cmath>

namespace hs2::independent
{
    namespace
    {
        using Image = std::shared_ptr<const GpuTextureData>;

        bool Safe(float value)
        {
            return std::isfinite(value) && std::abs(value) <= 1024;
        }

        bool Transform(const GpuTextureBinding &binding, Vector4 &uv)
        {
            uv = {binding.Scale.x, binding.Scale.y, binding.Offset.x, binding.Offset.y};
            return Safe(uv.x) && Safe(uv.y) && Safe(uv.z) && Safe(uv.w);
        }

        bool DefaultUV(const GpuTextureBinding &binding)
        {
            return binding.Scale.x == 1 && binding.Scale.y == 1 && !binding.Offset.x && !binding.Offset.y;
        }

        bool UsesDetailUV(const GpuMaterialData &material, const std::string &key)
        {
            const auto &f = material.Floats;
            return key.starts_with("_DetailGlossMap") &&
                   (f.contains("_DetailOcculusionScale") || f.contains("_DetailOcclusionContrast") ||
                    f.contains("_IriBrightness") || f.contains("IndependentCoatedFabric"));
        }

        // 内嵌的线性数据图只有一层。生成连续的缩小层供预览及烘焙按实际像素覆盖范围选取。
        void PrepareEmbedded(GpuTextureData &image, std::stop_token token)
        {
            image.Srgb = false;
            image.Anisotropy = 4;
            image.Filter = 2;
            int w = image.Width, h = image.Height;
            size_t start = 0;
            image.MipCount = 1;
            while (w > 1 || h > 1)
            {
                int width = std::max(1, w / 2), height = std::max(1, h / 2);
                size_t offset = start + size_t(w) * h * 4;
                image.Bytes.resize(offset + size_t(width) * height * 4);
                for (int y = 0; y < height; ++y)
                {
                    if (!(y & 31))
                        CheckCancelled(token);
                    for (int x = 0; x < width; ++x)
                    {
                        int firstX = x*w/width, endX = (x+1)*w/width;
                        int firstY = y*h/height, endY = (y+1)*h/height;
                        int count = (endX-firstX)*(endY-firstY);
                        int sum[4]{};
                        for (int j = firstY; j < endY; ++j)
                            for (int i = firstX; i < endX; ++i)
                            {
                                auto source = image.Bytes.data() + start + 4*(j*w+i);
                                for (int c = 0; c < 4; ++c)
                                    sum[c] += source[c];
                            }
                        auto dest = image.Bytes.data() + offset + 4*(y*width+x);
                        for (int c = 0; c < 4; ++c)
                            dest[c] = uint8_t((sum[c] + count/2) / count);
                    }
                }
                start = offset;
                w = width;
                h = height;
                ++image.MipCount;
            }
        }

        bool Describe(const GpuMaterialData &material, const std::string &key, const GpuTextureBinding &binding,
                      const GpuTextureData &map, NativeClothDetail::Layer &layer)
        {
            bool normal = key == "_DetailNormalMap" || key == "_DetailNormalMap2";
            bool second = key.ends_with('2');
            if ((!normal && key != "_DetailGlossMap" && key != "_DetailGlossMap2") ||
                material.Floats.contains("IndependentHair") || !Transform(binding, layer.UV) ||
                map.Width < 4 || map.Height < 4 || map.Bytes.empty() || map.Dimension != 2 || map.ImageCount != 1)
                return false;
            auto value = [&](const char *primary, const char *alternate, float fallback)
            {
                auto it = material.Floats.find(second ? alternate : primary);
                return it == material.Floats.end() ? fallback : std::isfinite(it->second) ? it->second : 0.f;
            };
            // 仅声明 _DetailUV 的材质没有对应贴图的 _ST。此时单独的向量才是实际平铺。
            // 其他着色器保留非默认的贴图缩放，两套平铺参数不能相乘。
            if (DefaultUV(binding) || UsesDetailUV(material, key))
            {
                auto entry = material.Colors.find(normal && !second ? "_DetailTilingOffset" :
                                                  second ? "_DetailUV2" : "_DetailUV");
                if (entry != material.Colors.end())
                {
                    auto uv = entry->second;
                    if (Safe(uv.x) && Safe(uv.y) && uv.x && uv.y && Safe(uv.z) && Safe(uv.w))
                        layer.UV = uv;
                }
            }
            float bump = value("_DetailNormalMapScale", "_DetailNormalMapScale2",
                               value("_DetailBumpScale", "_DetailBumpScale2", 1.f));
            bump = std::clamp(bump, 0.f, 16.f);
            float gloss = normal ? 0.f : std::clamp(value("_DetailGlossScale", "_DetailGlossScale2", 0.f), 0.f, 2.f);
            float angle = value("_DetailUVRotator", "_DetailUV2Rotator",
                                value("_DetailUVRotator", "_DetailUVRotator2", 0.f));
            if (normal && !second)
                angle = value("_DetailBumpUVRotator", "_DetailBumpUVRotator2", angle);
            angle = std::remainder(angle, 1.f) * 6.283185307f;
            layer.Response = {};
            if (normal || StrandDetailNormal(map))
            {
                layer.Relief = {bump, 0, HasEncodedNormalY(map) ? 2.f : 1.f, angle};
                return bump > 0;
            }
            const auto &f = material.Floats;
            // AIT 在 R/G/B 中分别保存金属度、高度与光泽。另一类材质用 R 做光泽，
            // 也有共用 RGB 的灰度图。只有明确的材质族才从 G 的空间梯度求斜率。
            bool gray = f.contains("_DetailOcclusionContrast") || f.contains("_IriBrightness");
            bool packed = !gray && (f.contains("_DetailOcculusionScale") || f.contains("IndependentCoatedFabric"));
            if (!packed && !gray)
            {
                layer.Relief = {0, gloss, 3.f, angle};
                return gloss > 0;
            }
            float metal = value("_DetailMetallicScale", "_DetailMetallicScale2", 0.f);
            float shade = value("_DetailOcclusionScale", "_DetailOcclusionScale2",
                                value("_DetailOcculusionScale", "_DetailOcculusionScale2", 0.f));
            float contrast = value("_DetailOcclusionContrast", "_DetailOcclusionContrast2", 0.f);
            layer.Relief = {bump, gloss, packed ? 4.f : 5.f, angle};
            layer.Response = {std::clamp(metal, 0.f, 2.f), std::clamp(shade, 0.f, 1.f),
                              std::clamp(contrast, 0.f, 8.f), GrayDetailCenter(map).value_or(.5f)};
            return bump || gloss || layer.Response.x || layer.Response.y;
        }

        struct DetailSource
        {
            GpuTextureBinding Binding;
            Image Map;
            std::vector<size_t> Edits;
        };

        bool ApplyTransform(const MaterialEdit &edit, GpuTextureBinding &binding)
        {
            auto pair = [](const std::vector<float> &v)
            {
                return v.empty() || (v.size() == 2 && Safe(v[0]) && Safe(v[1]));
            };
            if (!pair(edit.Scale) || !pair(edit.Offset))
                return false;
            if (!edit.Scale.empty())
                binding.Scale = {edit.Scale[0], edit.Scale[1]};
            if (!edit.Offset.empty())
                binding.Offset = {edit.Offset[0], edit.Offset[1]};
            return true;
        }

        bool Applies(const GpuMaterialData &values, const std::string &prop, const std::string &key, const NativeClothDetail::Layer &layer,
                     const GpuTextureBinding &binding)
        {
            bool second = key.ends_with('2');
            if (key == "_DetailNormalMap" && values.Floats.contains("_DetailBumpUVRotator") &&
                (prop == "_DetailUVRotator" || prop == "_DetailBumpUVRotator"))
                return prop == "_DetailBumpUVRotator";
            if (prop == (second ? "_DetailUV2Rotator" : "_DetailUVRotator") ||
                (second && prop == "_DetailUVRotator2"))
                return true;
            if (prop.ends_with('2') != second)
                return false;
            std::string_view base(prop);
            if (second)
                base.remove_suffix(1);
            if (base == "_DetailUV")
                return (DefaultUV(binding) || UsesDetailUV(values, key)) && key != "_DetailNormalMap";
            if (base == "_DetailTilingOffset")
                return DefaultUV(binding) && key == "_DetailNormalMap";
            if (base == "_DetailBumpScale")
                return key.starts_with("_DetailNormalMap") && !values.Floats.contains(
                    second ? "_DetailNormalMapScale2" : "_DetailNormalMapScale");
            if (base == "_DetailNormalMapScale")
                return layer.Relief.z != 3;
            if (base == "_DetailGlossScale")
                return layer.Relief.z >= 3;
            if (layer.Relief.z < 4)
                return false;
            return base == "_DetailMetallicScale" || base == "_DetailOcclusionScale" ||
                   base == "_DetailOcculusionScale" || (base == "_DetailOcclusionContrast" && layer.Response.y > 0);
        }
    }

    bool ClothDetailBinding(const GpuMaterialData &material, const std::string &key,
                            const GpuTextureData &map, NativeClothDetail::Layer &layer)
    {
        auto it = material.Textures.find(key);
        return it != material.Textures.end() && it->second.Texture.PathId && !it->second.Texture.FileId &&
               Describe(material, key, it->second, map, layer);
    }

    std::shared_ptr<const NativeClothDetail>
    ResolveClothDetail(const GpuMaterialData &material, CharacterDefinition &definition, std::string_view role,
                       int slot, const ClothImageLoader &load, ResourceResolution *report, std::stop_token token)
    {
        if ((role != "clothes" && role != "accessory") || material.Floats.contains("IndependentHair"))
            return {};
        int type = role == "clothes" ? 1 : 2;
        auto name = MaterialName(material.Name);
        std::vector<size_t> edits;
        std::optional<GpuMaterialData> edited;
        for (size_t i = 0; i < definition.MaterialEdits.size(); ++i)
        {
            const auto &e = definition.MaterialEdits[i];
            if (e.ObjectType != type || e.Slot != slot || name.empty() || e.Name != name ||
                !e.Property.starts_with("_Detail"))
                continue;
            CheckCancelled(token);
            if (e.Kind == "color" && (e.Property == "_DetailUV" || e.Property == "_DetailUV2" ||
                                      e.Property == "_DetailTilingOffset") &&
                e.Values.size() == 4 && e.Values[0] && e.Values[1] && std::all_of(e.Values.begin(), e.Values.end(), Safe))
            {
                if (!edited)
                    edited = material;
                edited->Colors[e.Property] = {e.Values[0], e.Values[1], e.Values[2], e.Values[3]};
            }
            else if (e.Kind == "float" && std::isfinite(e.Number) &&
                     (e.Property.starts_with("_DetailNormalMapScale") || e.Property.starts_with("_DetailBumpScale") ||
                      e.Property == "_DetailBumpUVRotator" || e.Property.starts_with("_DetailGlossScale") ||
                      e.Property.starts_with("_DetailMetallicScale") || e.Property.starts_with("_DetailOcc") ||
                      e.Property.starts_with("_DetailUV")))
            {
                if (!edited)
                    edited = material;
                edited->Floats[e.Property] = e.Number;
                if (e.Property == "_DetailUVRotator2")
                    edited->Floats["_DetailUV2Rotator"] = e.Number;
                if (e.Property.starts_with("_DetailOcculusionScale"))
                    edited->Floats[e.Property.ends_with('2') ? "_DetailOcclusionScale2" : "_DetailOcclusionScale"] = e.Number;
            }
            else if (e.Kind != "texture")
                continue;
            edits.push_back(i);
        }
        const auto &values = edited ? *edited : material;
        auto source = [&](const std::string &key)
        {
            DetailSource image;
            auto found = material.Textures.find(key);
            if (found != material.Textures.end())
                image.Binding = found->second;
            for (auto i : edits)
            {
                const auto &edit = definition.MaterialEdits[i];
                if (edit.Kind != "texture" || edit.Property != key ||
                    (!edit.Texture && edit.Scale.empty() && edit.Offset.empty()))
                    continue;
                if (edit.Texture)
                {
                    try
                    {
                        CheckCancelled(token);
                        auto decoded = ImageLayer(*edit.Texture, TextureLayout::Mod);
                        if (!HasRgbaPixels(decoded) || decoded.Width < 4 || decoded.Height < 4)
                            throw std::runtime_error("图像过小或缺少像素");
                        decoded.Name = name + " · 卡内 " + key;
                        PrepareEmbedded(decoded, token);
                        image.Map = std::make_shared<GpuTextureData>(std::move(decoded));
                    }
                    catch (const Cancelled &)
                    {
                        throw;
                    }
                    catch (const std::exception &error)
                    {
                        definition.Diagnostics.push_back("服装细节图未应用 " + name + " " + key + " " + error.what());
                        if (report)
                            report->Fail(ResourceState::IncompleteMaterial, definition.Diagnostics.back());
                        continue;
                    }
                }
                if (ApplyTransform(edit, image.Binding))
                    image.Edits.push_back(i);
            }
            auto ptr = image.Binding.Texture;
            if (!image.Map && ptr.PathId)
            {
                if (auto main = material.Textures.find("_MainTex");
                    key.starts_with("_DetailNormalMap") && main != material.Textures.end() &&
                    main->second.Texture == ptr)
                {
                    definition.Diagnostics.push_back("材质 " + name + " 的 " + key + " 与底色图相同，已跳过该层。");
                    return image;
                }
                if (!ptr.FileId)
                    image.Map = load(ptr);
                if (!image.Map && report)
                    MissingMaterialChannel(*report, material, key);
            }
            return image;
        };
        auto accept = [&](const DetailSource &image)
        {
            definition.UsedMaterialEdits.insert(image.Edits.begin(), image.Edits.end());
            if (report)
                report->Texture(image.Map->Name);
        };
        NativeClothDetail cloth;
        auto bind = [&](int index, const std::string &key)
        {
            auto image = source(key);
            auto &layer = cloth.Layers[index];
            if (!image.Map || !Describe(values, key, image.Binding, *image.Map, layer))
                return false;
            accept(image);
            for (auto i : edits)
            {
                const auto &edit = definition.MaterialEdits[i];
                if (edit.Kind != "texture" && Applies(values, edit.Property, key, layer, image.Binding))
                    definition.UsedMaterialEdits.insert(i);
            }
            layer.Map = std::move(image.Map);
            return true;
        };
        if (!bind(0, "_DetailNormalMap"))
            bind(0, "_DetailGlossMap");
        if (!bind(1, "_DetailNormalMap2"))
            bind(1, "_DetailGlossMap2");
        if (!cloth.Layers[0].Map && !cloth.Layers[1].Map)
            return {};
        auto mask = source("_DetailMask");
        if (mask.Map && Transform(mask.Binding, cloth.MaskUV))
        {
            accept(mask);
            cloth.Mask = std::move(mask.Map);
        }
        return std::make_shared<NativeClothDetail>(std::move(cloth));
    }
}
