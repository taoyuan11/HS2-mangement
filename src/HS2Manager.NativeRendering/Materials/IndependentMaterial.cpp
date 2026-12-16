#include "Materials/IndependentMaterial.h"
#include "Character/CharacterDefinition.h"
#include "Character/IndependentTransmission.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace hs2::independent
{
    void BindMaterial(MaterialConstants &params, const NativeSceneRenderer &r, const MaterialState &item,
                      DetailMaps detail, float pixelScale)
    {
        params.Settings.y = item.Category;
        params.Settings.w = item.Style;
        params.Surface = item.Channels;
        params.Roughness = item.Roughness;
        params.EmissiveUV = item.EmissiveUV;
        params.EmissiveColor = item.EmissiveColor;
        params.Finish = item.FinishParams;
        params.Cornea = item.Cornea;
        params.HairReflection = item.HairReflection;
        params.HairBayer = item.HairBayer;
        params.NormalUV = item.NormalUV;
        params.Emission = item.Emission;
        params.FabricResponse = item.FabricResponse;
        params.Weave = item.Weave;
        params.FabricTint = item.FabricTint;
        params.NailColor = item.NailColor;
        params.SkinResponse = item.SkinResponse;
        params.ScalpSpace = item.ScalpSpace;
        params.Layers = item.Layers;
        params.StrandDetailUV = r.StrandDetailUV;
        params.StrandRelief = detail.StrandDetail ? r.StrandRelief : Vector4{};
        params.StrandOcclusionUV = r.StrandOcclusionUV;
        params.StrandRelief.z = detail.StrandOcclusion ? 1.f : 0.f;
        params.StrandRelief.w = item.HairCoverage;
        params.ClothChannels = {};
        if (const auto &cloth = r.ClothDetail)
        {
            for (size_t i = 0; i < 2; ++i)
            {
                params.ClothUV[i] = cloth->Layers[i].UV;
                params.ClothResponse[i] = cloth->Layers[i].Response;
                params.ClothRelief[i] = (i == 0 ? detail.First : detail.Second) ? cloth->Layers[i].Relief : Vector4{};
            }
            params.ClothMaskUV = cloth->MaskUV;
            params.ClothChannels = {detail.First ? 1.f : 0.f, detail.Second ? 1.f : 0.f, detail.Mask ? 1.f : 0.f, 0.f};
        }
        params.LipResponse = item.LipResponse;
        params.HairSpecular = item.HairSpecular;
        params.StrandResponse = item.StrandResponse;
        params.StrandMap = item.StrandMap;
        params.Flow = item.Flow;
        if (auto &layer = r.GlowLayer)
        {
            auto scroll = [&](Vector4 uv, float x, float y)
            {
                uv.z += std::fmod(r.MaterialTime * x, 1.f);
                uv.w += std::fmod(r.MaterialTime * y, 1.f);
                return uv;
            };
            auto speed = layer->Speed;
            params.ColorUV = scroll(layer->ColorUV, speed.x, speed.y);
            params.MaskUV = scroll(layer->MaskUV, speed.z, speed.w);
            params.Shape = layer->Shape;
            params.Shape2 = layer->Shape2;
            params.Flow.w = layer->Alpha;
        }
        params.Environment = item.Environment;
        params.FacetColor = item.FacetColor;
        params.FacetRim = item.FacetRim;
        params.Sampling = {pixelScale, item.StrandHighlight, float(item.StrandRidges), item.Locks};
    }

    bool IsCornea(const NativeSceneRenderer &renderer)
    {
        const auto *r = &renderer;
        return r->Role == "face" && r->Slot == 0 && r->FinishMap && r->FinishMap->Name == "cornea" &&
               !r->Materials.empty() && r->Materials.front() &&
               r->Materials.front()->Colors.contains("IndependentCornea");
    }

    MaterialState ResolveMaterial(const NativeSceneRenderer &renderer, MaterialMaps maps, bool hasHead)
    {
        const auto *r = &renderer;
        if (r->Materials.empty() || !r->Materials.front())
            throw std::runtime_error("独立网格缺少材质");
        MaterialState item;
        if (auto &layer = r->GlowLayer)
            item.Flow.x = layer->Ramp ? 3.f : layer->ColoredMask ? 2.f : 1.f;
        bool decal = r->Role == "head" && r->SurfaceMap && r->SurfaceMap->Name == "face_decal";
        item.Ornament = r->Materials.front()->Floats.contains("IndependentOrnament");
        bool cutout = item.Ornament && r->Materials.front()->Floats.contains("IndependentOrnamentAlpha");
        item.Translucent = (r->Role == "hair" && (!item.Ornament || cutout)) || (r->Role == "face" && r->Slot != 0) ||
                           (r->Role == "clothes" && !r->FrontDrape && (r->Slot == 5 || r->Slot == 6)) ||
                           (r->Materials.front()->Floats.contains("IndependentHair"));
        if (decal && maps.Surface)
            item.SkinResponse.z = 1;
        const bool eye = IsCornea(*r);
        if (eye && maps.Finish)
            item.Cornea = r->Materials.front()->Colors.at("IndependentCornea");
        if (r->Role == "head" && maps.Finish && r->FinishMap->Name == "face_paint")
            item.SkinResponse.y = 1;
        else if (r->Role == "head" && maps.Finish && r->FinishMap->Name == "face_makeup")
            item.SkinResponse.y = 2;
        if (r->Part)
        {
            auto &colors = r->Part->Parameters.Get("colorInfo");
            if (!colors.Children.empty())
            {
                auto &info = colors.Children[0];
                item.Gloss = std::clamp(info.Float("glossPower", .24f), 0.f, 1.f);
                item.Metal = std::clamp(info.Float("metallicPower", 0), 0.f, 1.f);
            }
            if (r->Part->Prefab.Asset == "mandarin" && colors.Children.empty())
                item.Gloss = .7f;
        }
        {
            auto &f = r->Materials.front()->Floats;
            if (maps.Reflection || maps.Refraction)
            {
                auto strength = [&](const char *key, float fallback = 1.f)
                {
                    auto it = f.find(key);
                    return it != f.end() && std::isfinite(it->second) ? std::clamp(it->second, 0.f, 4.f) : fallback;
                };
                // 双反射与内外两层的折射材质使用不同的参数命名。
                bool pearl = f.contains("_Reflect2Strenth") || f.contains("_ReflectStrenth");
                bool cut = f.contains("_ReflectStrength") || f.contains("_ReflectInt");
                auto reflect =
                    pearl ? strength("_ReflectStrenth")
                          : strength("_ReflectStrength", strength("_ReflectInt", strength("_ReflectionIntensity")));
                auto refract = pearl ? strength("_Reflect2Strenth") : strength("_RefractInt");
                item.Environment = {maps.Reflection ? reflect : 0.f, maps.Refraction ? refract : 0.f,
                                    pearl ? 2.f
                                    : cut ? 1.f
                                          : 0.f,
                                    1.f / std::clamp(strength("_IOR", 1.5f), 1.f, 3.f)};
                if (cut)
                {
                    auto rim = [&](const char *key, float fallback, float lo, float hi)
                    {
                        auto p = f.find(key);
                        return p == f.end() || !std::isfinite(p->second) ? fallback : std::clamp(p->second, lo, hi);
                    };
                    if (maps.Normal)
                        item.NormalScale = strength("_BumpScale", .57f);
                    item.FacetRim = {rim("_RimBias", 0, -1, 1), strength("_RimScale"), rim("_RimPower", 3, .05f, 64),
                                     strength("_ColorInt")};
                    auto &colors = r->Materials.front()->Colors;
                    if (colors.contains("_RimColor") && strength("_RimEmissionSwitch", 0) > 0)
                    {
                        item.FacetColor = colors.at("_RimColor");
                        item.FacetColor.w = strength("_RimStrength");
                    }
                }
            }
            if (auto &colors = r->Materials.front()->Colors; colors.contains("_EmissionColor"))
            {
                item.Emission = colors.at("_EmissionColor");
                const auto &keywords = r->Materials.front()->Keywords;
                if (f.contains("_EmissionStrength") &&
                    std::find(keywords.begin(), keywords.end(), "_EMISSION") != keywords.end())
                    item.FinishParams.z = std::clamp(f.at("_EmissionStrength"), 0.f, 4.f);
            }
            // 直接烘好颜色且没有染色遮罩的附件沿用材质光泽。不能用同一槽的金属染色值盖掉发片或棉布。
            if (f.contains("IndependentUndyed"))
            {
                item.Gloss = .31f;
                item.Metal = 0;
            }
            if ((!r->Part || r->Part->Prefab.Bundle != "builtin") && (r->Role != "hair" || cutout))
            {
                if (f.contains("_Glossiness"))
                    item.Gloss = std::clamp(std::lerp(item.Gloss, f.at("_Glossiness"), .33f), 0.f, 1.f);
                if (f.contains("_Metallic"))
                    item.Metal = std::clamp(std::lerp(item.Metal, f.at("_Metallic"), .29f), 0.f, 1.f);
                auto mode = f.find("_Mode");
                if (mode != f.end() && (mode->second == 2 || mode->second == 3))
                    item.Translucent = true;
                if (f.contains("IndependentDyeOpacity") || f.contains("IndependentFabricBlend"))
                    item.Translucent = true;
                // 薄纱和不透明刺绣可共用颜色图。着色器仍声明默认模式，
                // 实际混合由双层织物的混合参数和抖动开关决定，零裁切也保留连续透明度。
                if (r->Role == "clothes" && f.contains("_BlendSCR") && f.at("_BlendSCR") == 5 &&
                    f.contains("_BlendDST") && f.at("_BlendDST") == 11 && !f.contains("_DitherSwitch") &&
                    f.contains("_AlphaEx") && f.at("_AlphaEx") <= 0 && mode != f.end() && mode->second == 0)
                    item.Translucent = true;
                // 部分随卡薄纱着色器只声明渲染队列和透明系数，没有标准材质的 _Mode。
                if (r->Role == "clothes" && mode == f.end() && f.contains("_AlphaEx") &&
                    (r->Materials.front()->Queue >= 2900 || (f.contains("_Cutoff") && f.at("_Cutoff") < .1f)))
                    item.Translucent = true;
                if (f.contains("IndependentVeil") && f.contains("IndependentCutoff") &&
                    (mode == f.end() || mode->second == 0))
                    item.Translucent = true;
            }
            // 带独立金属系数及光滑度范围的材质，红色与透明度通道直接指定表面属性。
            if (maps.Surface && f.contains("IndependentSurfaceChannels"))
            {
                item.SurfaceChannels = f.at("IndependentSurfaceChannels");
                auto roughness = [&](const char *name, float fallback)
                {
                    auto value = f.find(name);
                    return value != f.end() && std::isfinite(value->second) ? std::clamp(value->second, 0.f, 1.f)
                                                                            : fallback;
                };
                item.Roughness.x = roughness("_Roughness", 1.f);
                // MetallicRoughMap 的两个旧属性名分别控制光滑度和金属度。
                item.Roughness.y = roughness("_Roughness1", item.SurfaceChannels == 4 ? 1.f : item.Roughness.x);
            }
            else if (maps.Surface && f.contains("_Metal") && f.contains("_GlossMin") && f.contains("_GlossMax") &&
                     std::isfinite(f.at("_Metal")) && std::isfinite(f.at("_GlossMin")) &&
                     std::isfinite(f.at("_GlossMax")))
            {
                item.MetallicMap = true;
                item.Metal = std::clamp(f.at("_Metal"), 0.f, 1.f);
                item.Gloss = std::clamp(f.at("_GlossMax"), 0.f, 1.f);
            }
            if (r->Role == "clothes" || r->Role == "accessory")
            {
                auto mode = [&](const char *name)
                {
                    auto it = f.find(name);
                    return it != f.end() && std::isfinite(it->second) ? it->second : -1.f;
                };
                item.Layers = {mode("_CullMode"), mode("_Cull"), mode("_Mode"), mode("_ZWrite")};
            }
            if (r->Role == "head" && r->Materials.front()->Colors.contains("IndependentScalp"))
                item.ScalpSpace = r->Materials.front()->Colors.at("IndependentScalp");
            if (r->Role == "body" && f.contains("IndependentNailGloss") &&
                r->Materials.front()->Colors.contains("IndependentNail"))
            {
                item.NailColor = r->Materials.front()->Colors.at("IndependentNail");
                item.SkinResponse.x = f.at("IndependentNailGloss");
            }
            if (r->Role == "head" && f.contains("IndependentLipGloss") && f.contains("IndependentLipStyle") &&
                f.contains("IndependentLipValue") && f.contains("IndependentLipAlpha"))
                item.LipResponse = {f.at("IndependentLipGloss"), f.at("IndependentLipStyle"),
                                    f.at("IndependentLipValue"), f.at("IndependentLipAlpha")};
            if (f.contains("IndependentDecalSpecular"))
                item.SkinResponse.w = f.at("IndependentDecalSpecular");
            if (f.contains("IndependentGloss"))
                item.Gloss = f.at("IndependentGloss");
            if (f.contains("IndependentHair") && !item.Ornament)
            {
                auto value = [&](const char *key, float fallback = 0.f)
                {
                    auto it = f.find(key);
                    return it != f.end() && std::isfinite(it->second) ? std::clamp(it->second, 0.f, 1.f) : fallback;
                };
                // 重建遮罩的配饰发束也有发丝高光。其它配饰的同名属性不改变着色分支。
                item.StrandRidges = value("IndependentStrandRidges") > 0;
                if (auto shine = f.find("_HighLight");
                    (r->Role == "hair" || (r->Role == "accessory" && item.StrandRidges)) &&
                    shine != f.end() && std::isfinite(shine->second))
                    item.StrandHighlight = std::clamp(shine->second, 0.f, 64.f);
                auto &flags = r->Materials.front()->Keywords;
                if (value("_SHADERTYPE_HAIRBAYER") > .5f ||
                    std::find(flags.begin(), flags.end(), "_SHADERTYPE_HAIRBAYER") != flags.end())
                    item.HairBayer = {1.f, value("_DitherScale", 1.f), value("_Anisotropy", 1.f),
                                      value("_AnisotropyContrast", .25f)};
                auto rim = f.find("_Rimpower");
                float exponent =
                    rim != f.end() && std::isfinite(rim->second) ? std::clamp(rim->second, .1f, 64.f) : 5.f;
                item.HairReflection = {1.f - value("_Ringoff"), value("_Ringcontrolr_onoff", 1.f), exponent,
                                       f.contains("_HighLight") ? 1.f : 0.f};
                item.StrandResponse = {value("IndependentStrandMask"), value("_HairThickness"),
                                       value("IndependentCutoff", value("_Cutoff", .5f)),
                                       value("IndependentStrandInset")};
                item.StrandMap = {value("IndependentStrandHorizontal"), value("IndependentStrandVariation"),
                                  value("IndependentFringeRoot"), value("IndependentStrandFallback")};
            }
            if (f.contains("IndependentStrandIds"))
                item.StrandMap.y = -1;
            if (f.contains("IndependentFringeLock"))
                item.StrandMap.z = -1;
            if (f.contains("IndependentPaintedHair"))
                item.StrandMap.y = 1;
            if (f.contains("IndependentMetal"))
                item.Metal = f.at("IndependentMetal");
            if (f.contains("IndependentHairMetal") && r->Materials.front()->Colors.contains("IndependentHairSpecular"))
            {
                item.HairSpecular = r->Materials.front()->Colors.at("IndependentHairSpecular");
                item.Metal = f.at("IndependentHairMetal");
            }
            item.Emission.w =
                f.contains("_OcclusionStrength") ? std::clamp(f.at("_OcclusionStrength"), 0.f, 1.f) : .79f;
            if (item.MetallicMap)
            {
                item.FinishParams.x = std::clamp(f.at("_GlossMin"), 0.f, item.Gloss);
                item.FabricTint.w = r->Role == "clothes" && r->Slot == 4 ? 1.f : 0.f;
            }
            else if (maps.Finish && !eye && r->Role != "body" && !f.contains("IndependentOcclusionOnly"))
                item.FinishParams.x =
                    (f.contains("IndependentMetal") ? 0.f : 1.f) + (f.contains("IndependentGloss") ? 0.f : 2.f);
            if (f.contains("IndependentCutoff") && (!item.Translucent || (f.contains("_Mode") && f.at("_Mode") == 1)))
            {
                item.Translucent = false;
                item.FinishParams.y = f.at("IndependentCutoff");
            }
            if (f.contains("IndependentEmission"))
                item.FinishParams.z = f.at("IndependentEmission");
            else if (r->Role == "accessory" && item.Translucent && !f.contains("_EmissionStrength"))
            {
                const auto &mat = *r->Materials.front();
                auto main = mat.Textures.find("_MainTex"), glow = mat.Textures.find("_EmissionMap");
                if (main != mat.Textures.end() && glow != mat.Textures.end() && main->second.Texture.PathId &&
                    main->second.Texture == glow->second.Texture && mat.Colors.contains("_EmissionColor") &&
                    std::find(mat.Keywords.begin(), mat.Keywords.end(), "_EMISSION") != mat.Keywords.end())
                    item.FabricMode = 11;
            }
            if (f.contains("IndependentExtraGloss"))
                item.FinishParams.w = f.at("IndependentExtraGloss");
            item.Inlay = r->Role == "clothes" && maps.Normal && maps.Finish && f.contains("IndependentInlay");
            auto &flags = r->Materials.front()->Keywords;
            if (r->Role == "accessory" && maps.Surface && !item.Translucent && f.contains("_EmissionColorTexBase") &&
                f.at("_EmissionColorTexBase") > 0 && f.contains("_EmissionStrength") &&
                std::isfinite(f.at("_EmissionStrength")) &&
                std::find(flags.begin(), flags.end(), "_EMISSIONCOLORTEXBASE_ON") != flags.end())
            {
                item.FabricMode = 12;
                item.FinishParams.z = std::clamp(f.at("_EmissionStrength") * .119f, 0.f, 2.f);
            }
            else if (r->Role == "clothes" && maps.Surface && maps.Finish && !item.Translucent &&
                     f.contains("IndependentGilt"))
                item.FabricMode = 13;
            else if (r->Role == "accessory" && maps.Finish && !maps.Surface && !item.Translucent &&
                     f.contains("IndependentLayeredDye") && r->Part &&
                     r->Part->Parameters.String("parentKey").starts_with("N_Shoulder"))
                item.FabricMode = 14;
            if (r->Role == "clothes" && f.contains("IndependentTights"))
                item.FabricMode = 15;
            if (r->Mantle && maps.Finish && !maps.Surface && !item.Translucent && f.contains("_Mode") &&
                f.at("_Mode") == 0 && f.contains("_Translucency") && f.at("_Translucency") > 0 &&
                std::find(flags.begin(), flags.end(), "_EMISSION") != flags.end())
                item.FabricMode = r->Part && r->Part->Parameters.String("parentKey").starts_with("N_Arm") ? 17.f : 16.f;
            item.Silk = r->Role == "clothes" && maps.Normal && maps.Finish && !maps.Surface && !f.contains("_Mode") &&
                        f.contains("_Translucency") && f.at("_Translucency") > 4 && f.contains("_DitherSwitch") &&
                        f.at("_DitherSwitch") == 0 &&
                        std::find(flags.begin(), flags.end(), "_ALPHABLEND_ON") != flags.end();
            if (f.contains("_TransmissionStrength") && std::isfinite(f.at("_TransmissionStrength")))
                item.FabricResponse = {.081f, .074f, std::clamp(f.at("_TransmissionStrength"), 0.f, 2.f), 0};
            else if (r->Materials.front()->Colors.contains("_SpecColor"))
                item.FabricResponse = {.081f, .074f, 0, 0};
            if (r->Role == "clothes")
            {
                auto value = [&](const char *key, float maximum)
                {
                    auto it = f.find(key);
                    return it != f.end() && std::isfinite(it->second) ? std::clamp(it->second, 0.f, maximum) : 0.f;
                };
                bool sparkle = value("_SparkleSwitch", 1) > .5f && value("_SparklePower", 100) > 0 &&
                               value("_SparkleStrength", 1) > 0 && maps.Normal && maps.Finish &&
                               std::find(flags.begin(), flags.end(), "_SPARKLESWITCH_ON") != flags.end();
                if (sparkle)
                {
                    item.FabricMode = r->Slot == 0 ? 27.f : r->Slot == 1 ? 28.f : 29.f;
                    item.StrandResponse.x = value("_SparkleStrength", 1);
                }
                else if (r->Slot == 6 && maps.Normal && maps.Finish && !maps.Surface && f.contains("_Mode") &&
                         f.at("_Mode") == 0 && value("_Metallic", 1) < .01f && flags.empty())
                    item.FabricMode = 30;
                bool solid = !item.Translucent && maps.Surface && !item.MetallicMap && f.contains("_Mode") &&
                             f.at("_Mode") == 0 && value("_DitherSwitch", 1) == 0;
                float transmission = value("_Translucency", 16);
                float amount = std::lerp(.36f, .83f, std::clamp(transmission * .23f, 0.f, 1.f));
                if (f.contains("IndependentDyeOpacity"))
                    amount *= .76f;
                item.Weave = {solid ? 1.f : 0.f, amount, transmission, value("_TransDirect", 1)};
                if (!f.contains("_Mode") && value("_DitherSwitch", 1) > .5f && f.contains("_Translucency") &&
                    transmission == 0 && maps.Normal && maps.Finish)
                {
                    if (maps.Surface && item.FabricResponse.z > 1.9f && value("_DetailNormalMapScale", 1) > .75f)
                        item.FabricMode = r->Slot == 4 ? 19.f : 18.f;
                    else if (!maps.Surface && r->Slot == 1 && f.contains("IndependentDyeOpacity"))
                        item.FabricMode = 20;
                    else if (!maps.Surface && item.FabricResponse.z > 1.9f &&
                             value("_DetailNormalMapScale", 1) > .75f && f.contains("_Float0") &&
                             value("_Float0", 1) < .9f)
                        item.FabricMode = 34;
                }
            }
            if (r->Role == "clothes" && !f.contains("_Mode") && !f.contains("IndependentDyeOpacity"))
            {
                auto keyword = [&](const char *flag)
                {
                    return std::find(flags.begin(), flags.end(), flag) != flags.end();
                };
                const auto &colors = r->Materials.front()->Colors;
                if (item.Translucent && !maps.Surface && maps.Finish && maps.Normal && f.contains("_DitherSwitch") &&
                    f.at("_DitherSwitch") > .5f && f.contains("_Translucency") && f.at("_Translucency") > 4 &&
                    f.contains("_Float0") && f.at("_Float0") > 1.f && colors.contains("_BaseColor"))
                {
                    auto color = colors.at("_BaseColor");
                    auto gain = [](float c)
                    {
                        return std::isfinite(c) ? std::clamp(c, 0.f, 4.f) : 1.f;
                    };
                    item.FabricMode = 31;
                    item.FabricTint = {gain(color.x), gain(color.y), gain(color.z), 1};
                }
                else if (item.Translucent && keyword("_DITHERSWITCH_ON") && f.contains("_Translucency") &&
                         f.at("_Translucency") > 4 && item.FabricResponse.z > .31f)
                    item.FabricMode = 7;
                else if (item.Translucent && keyword("ALPHAFADEUSESHAPE1_ON"))
                    item.FabricMode = 8;
                else if (keyword("_IRIDESCENT_ON") && f.contains("_NormalBackDirInvert") &&
                         f.at("_NormalBackDirInvert") == 0)
                    item.FabricMode = 9;
            }
            // 染色面料可在同一透明裁切模式下使用双面绣线或半透缎带。
            if (!maps.Surface && maps.Finish && f.contains("_Mode") && f.at("_Mode") == 0 && f.contains("_BlendSCR") &&
                f.at("_BlendSCR") == 5 && f.contains("_BlendDST") && f.contains("_DitherSwitch") &&
                f.at("_DitherSwitch") > .5f && f.contains("_Cutoff") && f.at("_Cutoff") > 0 &&
                f.contains("_Translucency"))
            {
                bool ribbon = r->Role == "accessory" && maps.Normal && f.at("_BlendDST") == 11 &&
                              f.at("_Translucency") == 1 && !f.contains("_AlphaEx");
                if (ribbon)
                    item.FabricMode = 35;
            }
            if (r->Role == "clothes" && !maps.Surface && maps.Finish && TransmittingSatin(*r->Materials.front()))
            {
                auto scalar = [&](const char *key, float fallback, float maximum)
                {
                    auto it = f.find(key);
                    return it != f.end() && std::isfinite(it->second) ? std::clamp(it->second, 0.f, maximum) : fallback;
                };
                item.FabricMode = 35;
                item.FabricTint = {scalar("_TransAmbient", 0, 1), scalar("_TransScattering", 16, 128),
                                   scalar("IndependentCutoff", 0, 1), 0};
            }
            if (r->Role == "clothes" && item.Translucent && f.contains("IndependentFabricBlend") && !item.FabricMode)
                item.FabricMode = f.contains("_BlendSCR") ? 42.f : 43.f;
            if (r->Role == "clothes" && item.Translucent && f.contains("IndependentSheerKnit"))
                item.FabricMode = f.contains("IndependentDyeOpacity") ? 26.f : 25.f;
            if (r->Role == "accessory" && f.contains("IndependentPile") && !f.contains("IndependentCutoff"))
            {
                item.FabricMode = 10;
                item.Translucent = false;
            }
            if (auto light = f.find("IndependentGlow"); light != f.end())
            {
                item.Translucent = item.Glow = true;
                item.FabricResponse.w = light->second;
                if (f.contains("_UseFresnel") && f.at("_UseFresnel") > 0)
                {
                    auto parameter = [&](const char *key)
                    {
                        auto it = f.find(key);
                        return it != f.end() && std::isfinite(it->second) ? it->second : 1.f;
                    };
                    item.Flow.y = std::clamp(parameter("_Fresnel"), .05f, 16.f);
                    item.Flow.z = std::clamp(parameter("_FresnelEmission"), 0.f, 8.f);
                    if (r->Role == "clothes" && r->Slot == 1)
                        item.FabricMode = 20;
                }
            }
            if (r->Role == "accessory")
            {
                if (f.contains("_ReflectStrength") || f.contains("_ReflectInt"))
                    item.FabricMode = 21;
                else if (r->Part && r->Part->Parameters.String("parentKey") == "N_Back" && maps.Normal && maps.Finish &&
                         !maps.Surface && item.FabricResponse.z > 1.9f && f.contains("_Mode") && f.at("_Mode") == 3 &&
                         f.contains("_Translucency") && f.at("_Translucency") == 0)
                    item.FabricMode = 35;
                else if (f.contains("_IriBrightness") && f.contains("IndependentCutoff") && r->Part &&
                         r->Part->Parameters.String("parentKey") == "N_Head_top")
                {
                    auto optical = [&](const char *key, float fallback)
                    {
                        auto it = f.find(key);
                        return it != f.end() && std::isfinite(it->second) ? std::clamp(it->second, 0.f, 2.f) : fallback;
                    };
                    item.FabricMode = 22;
                    item.FabricTint = {optical("_IriBrightness", .5f), optical("_IriHue", .5f),
                                       optical("_IriContrast", .5f), optical("_IriSaturation", .5f)};
                }
                else if (r->Part && maps.Finish && !maps.Surface && !maps.Normal && !item.Translucent &&
                         std::find(flags.begin(), flags.end(), "_NOTUSETEXSPECULAR_ON") != flags.end())
                {
                    auto parent = r->Part->Parameters.String("parentKey");
                    if (parent.starts_with("N_Earring"))
                        item.FabricMode = 23;
                    else if (parent.starts_with("N_Hair_twin"))
                        item.FabricMode = 24;
                }
            }
            if (maps.Surface && maps.Finish && f.contains("IndependentDyeRegions") &&
                (r->Role == "clothes" || r->Role == "accessory"))
            {
                if (f.contains("IndependentCoatedFabric"))
                {
                    item.FabricMode = 32;
                    item.NormalScale *= 1.45f;
                }
                else if (f.contains("IndependentStudioSurface"))
                {
                    item.FabricMode = 33;
                    item.Translucent = true;
                }
            }
            if (item.FabricMode == 0 && maps.Normal && maps.Finish && !item.Inlay &&
                f.contains("IndependentEncodedNormalY") && f.contains("_Mode") && f.at("_Mode") == 0 &&
                f.contains("_AlphaEx") && f.at("_AlphaEx") == 1 && f.contains("_DitherSwitch") &&
                f.at("_DitherSwitch") == 0 && f.contains("_Translucency"))
            {
                if (r->Role == "clothes" && maps.Surface && !item.MetallicMap && !item.SurfaceChannels &&
                    f.at("_Translucency") == 4)
                    item.FabricMode = 36;
                else if (r->Role == "accessory" && !maps.Surface && item.FinishParams.x >= 2 &&
                         f.at("_Translucency") == 1)
                    item.FabricMode = 37;
                else if (r->Role == "clothes" && r->Slot == 7 && !maps.Surface && item.FinishParams.x >= 2 &&
                         f.at("_Translucency") == 4)
                    item.FabricMode = 38;
            }
            if (item.FabricMode == 0 && maps.Normal && maps.Finish && !maps.Surface &&
                (r->Role == "clothes" || r->Role == "accessory") && f.contains("IndependentWoven"))
            {
                item.FabricMode = 39;
                item.NormalScale = .811f;
                item.FabricTint.w = r->Role == "clothes" && r->Slot == 7 ? 1.f : 0.f;
                if (auto it = f.find("_OcculusionStrength");
                    it != f.end() && !f.contains("_OcclusionStrength") && std::isfinite(it->second))
                    item.Emission.w = std::clamp(it->second, 0.f, 1.f);
            }
            if (item.FabricMode == 0 && r->Role == "accessory" && r->Part && maps.Normal && maps.Finish &&
                !maps.Surface && f.contains("IndependentEncodedNormalY") && f.contains("IndependentUndyed") &&
                f.contains("_Metallic") && f.at("_Metallic") > .85f &&
                r->Part->Parameters.String("parentKey") == "N_Head")
                item.FabricMode = 41;
            if (item.FabricMode == 0 && r->Role == "accessory" && maps.Normal && maps.Finish &&
                !maps.Surface && f.contains("_ExGloss") && f.at("_ExGloss") > 0 &&
                f.contains("_Metallic") && f.at("_Metallic") > .75f && !f.contains("IndependentHair"))
                item.FabricMode = 44;
            if (hasHead && r->Brim && item.FabricMode == 0 && maps.Normal && !maps.Surface && !maps.Finish &&
                r->Materials.front()->Textures.contains("_DetailGlossMap") && f.contains("_OcculusionStrength") &&
                f.contains("IndependentUndyed") && f.contains("_DetailNormalMapScale"))
            {
                item.FabricMode = 40;
                item.NormalScale = .78f;
            }
            // 只有作者确实提供金属/光泽图时才按 R/A 解码。
            // 一些标准材质命名为 _Metallic，缺省染色区的金属度为零，不能相乘后丢掉整张金属图。
            if (maps.Normal && (r->Role == "clothes" || r->Role == "accessory") && !f.contains("IndependentHair"))
            {
                item.Roughness.z = f.contains("IndependentEncodedNormalY") ? 1.f : 0.f;
                // MaterialEditor 换过着色器的复合贴图由目标材质解码。底层资源仍可能带着旧的
                // _GlossMin/Max；把发光遮罩或整张白色占位图当成金属图会覆盖分区染色。
                if (maps.Surface && !item.MetallicMap && !item.SurfaceChannels && f.contains("_Metallic") &&
                    !f.contains("IndependentCoatedFabric") && !f.contains("IndependentStudioSurface") &&
                    f.contains("_GlossMin") && f.contains("_GlossMax") && std::isfinite(f.at("_Metallic")) &&
                    std::isfinite(f.at("_GlossMin")) && std::isfinite(f.at("_GlossMax")))
                {
                    item.Roughness.y = std::clamp(f.at("_GlossMax"), 0.f, 1.f);
                    item.Roughness.x = std::clamp(f.at("_GlossMin"), 0.f, item.Roughness.y);
                    if (!f.contains("IndependentMetal"))
                        item.Metal = std::clamp(f.at("_Metallic"), 0.f, 1.f);
                    item.Roughness.w = 1.f;
                    if (auto amount = f.find("_GlossMapScale"); amount != f.end() && std::isfinite(amount->second))
                        item.Roughness.y *= std::clamp(amount->second, 0.f, 1.f);
                    if (auto scalar = f.find("_Glossiness");
                        f.contains("IndependentScalarGloss") && scalar != f.end() && std::isfinite(scalar->second))
                    {
                        float smoothness = std::clamp(scalar->second, 0.f, 1.f);
                        item.Roughness.x = item.Roughness.y = std::min(smoothness, item.Roughness.y);
                    }
                }
                else if (item.Inlay)
                {
                    item.Roughness.w = 2.f;
                    item.Emission.w = 0.f;
                }
                else if (item.Roughness.z && !item.FabricMode && !maps.Surface && maps.Finish && !f.contains("_Mode") &&
                         !f.contains("IndependentVeil") && f.contains("_OcculusionStrength") &&
                         f.contains("_DetailGlossScale"))
                    item.Roughness.w = 3.f;
            }
            if (maps.Normal)
            {
                auto &bindings = r->Materials.front()->Textures;
                auto key = f.contains("IndependentNormalAlias") ? "_NormalMap" : "_BumpMap";
                if (auto it = bindings.find(key); it != bindings.end())
                {
                    const auto &b = it->second;
                    auto valid = [](float v)
                    {
                        return std::isfinite(v) && std::abs(v) <= 1024;
                    };
                    if (valid(b.Scale.x) && valid(b.Scale.y) && valid(b.Offset.x) && valid(b.Offset.y))
                        item.NormalUV = {b.Scale.x, b.Scale.y, b.Offset.x, b.Offset.y};
                }
            }
            // 自发光通道与流光层共用纹理槽，独立处理颜色空间，不能以金属图的 G 代替。
            if (r->EmissiveMap && !r->GlowLayer && !item.Glow)
            {
                const auto &bindings = r->Materials.front()->Textures;
                if (auto it = bindings.find("_EmissionMap"); it != bindings.end())
                {
                    const auto &b = it->second;
                    item.EmissiveUV = {b.Scale.x, b.Scale.y, b.Offset.x, b.Offset.y};
                }
                if (maps.Emissive)
                {
                    item.EmissiveColor =
                        r->Materials.front()->Colors.contains("_EmissionColor") ? item.Emission : Vector4{1, 1, 1, 1};
                    float power = 1;
                    for (auto name : {"IndependentEmission", "_EmissionStrength", "_EmissionWeight"})
                        if (auto it = f.find(name); it != f.end() && std::isfinite(it->second))
                        {
                            power = std::clamp(it->second, 0.f, 8.f);
                            break;
                        }
                    item.EmissiveColor.w = power;
                    item.FinishParams.z = 0;
                }
            }
            if (r->Role == "accessory" && r->Part && item.Translucent && !item.Glow &&
                f.contains("IndependentVeil") && f.contains("_Metallic") && f.at("_Metallic") > .75f)
            {
                const auto parent = r->Part->Parameters.String("parentKey");
                item.ArmVeil = parent.starts_with("N_Arm");
                // 薄金属发冠使用分区金属度和法线贴图，不能把半透明的切面当作袖纱。
                if (parent.starts_with("N_Head") && !item.FabricMode && maps.Normal && maps.Finish &&
                    !maps.Surface && !maps.Reflection && !maps.Refraction && f.contains("IndependentDyeRegions") &&
                    f.contains("_Translucency") && !f.contains("IndependentHair"))
                {
                    auto response = [&](const char *key, float hi)
                    {
                        auto p = f.find(key);
                        return p != f.end() && std::isfinite(p->second) ? std::clamp(p->second, 0.f, hi) : 0.f;
                    };
                    item.FabricMode = 45;
                    item.Weave = {response("_TransNormalDistortion", 1), response("_TransScattering", 16),
                                  response("_Translucency", 16), response("_TransDirect", 1)};
                    item.FabricTint = {response("_TransAmbient", 1), response("_TransShadow", 1),
                                       response("_TransmissionStrength", 8), 0};
                }
            }
        }
        if (r->Role == "hair")
        {
            auto &f = r->Materials.front()->Floats;
            if (auto locks = f.find("IndependentLocks"); locks != f.end())
                item.Locks = locks->second;
        }
        bool builtin = r->Part && r->Part->Prefab.Bundle == "builtin";
        item.Category = item.Ornament                                                                   ? 0.f
                        : r->Role == "hair" || r->Materials.front()->Floats.contains("IndependentHair") ? 1.f
                        : r->Role == "face"                      ? (r->Slot == 0 ? 2.f : 4.f)
                        : r->Role == "body" || r->Role == "head" ? 3.f
                        : r->Role == "clothes"                   ? (builtin ? 5.f : 6.f)
                                                                 : 0.f;
        bool dyed = r->Materials.front()->Floats.contains("IndependentHair");
        item.Style = item.FabricMode > 0                                                     ? item.FabricMode
                     : item.Inlay                                                            ? 4.f
                     : item.ArmVeil                                                          ? 6.f
                     : item.Silk                                                             ? 5.f
                     : r->FrontDrape                                                         ? -1.f
                     : (r->Role == "head" || (r->Role == "face" && r->Slot == 2)) && builtin ? 2.f
                     : r->Materials.front()->Floats.contains("IndependentHosiery")           ? 3.f
                     : builtin && !dyed                                                      ? 1.f
                                                                                             : 0.f;
        // 布料和饰品的微表面起伏分别计算。折射材质有独立的法线强度。
        float relief = item.NormalScale;
        if (item.Category == 6.f && item.Style != 5.f && item.Style != 38.f && item.Style != 39.f)
            relief *= .44f;
        else if (item.Category == 0.f && !maps.Reflection && !maps.Refraction && item.Style != 39.f &&
                 item.Style != 40.f)
            relief *= .57f;
        if (item.SurfaceChannels == 4 && maps.Normal)
        {
            const auto &f = r->Materials.front()->Floats;
            auto it = f.find("_NormalStrength");
            relief = it != f.end() && std::isfinite(it->second) ? std::clamp(it->second, 0.f, 4.f) : 1.f;
        }
        float channels = item.MetallicMap ? 2.f : maps.Surface && item.SkinResponse.z == 0 ? 1.f : 0.f;
        if (item.Roughness.w > 0 || item.Style == 45 || item.Style == 22 ||
            (item.Category == 6 && (item.Style == 36 || item.Style == 39 || item.Style == 35 || item.Style == 42 ||
                                    item.Style == 43)))
        {
            const auto &f = r->Materials.front()->Floats;
            relief = f.contains("_BumpScale") && std::isfinite(f.at("_BumpScale"))
                         ? std::clamp(f.at("_BumpScale"), 0.f, 2.f)
                         : 1.f;
        }
        item.Channels = {maps.Normal ? relief : 0.f, item.SurfaceChannels ? item.SurfaceChannels : channels, item.Gloss,
                         item.Metal};

        // 有序覆盖和固定裁切在深度通道里各取一次样。无需重复绘制、排序半透明发片。
        if (auto &values = r->Materials.front()->Floats; item.Category == 1 && item.HairBayer.x == 0 &&
            !item.Glow && values.contains("IndependentHairCoverage") && item.StrandMap.w == 0 && !item.Locks)
        {
            item.HairCoverage = values.at("IndependentHairCoverage");
            item.Translucent = false;
            if (item.HairCoverage == 2.f)
                item.FinishParams.y = std::clamp(item.StrandResponse.z, .001f, 1.f);
        }
        return item;
    }
}
