#include "CreationService.h"
#include "SharedAssets.h"
#include "Character/CharacterAssembly.h"
#include "Character/IndependentTexture.h"
#include "Character/IndependentAppearance.h"
#include "Character/IndependentFitting.h"
#include "Character/IndependentContours.h"
#include "Character/IndependentAttachmentFit.h"
#include "Character/IndependentStrandFit.h"
#include "Character/IndependentEnvelope.h"
#include "Character/IndependentDrapeBatch.h"
#include "Character/IndependentJointCorrections.h"
#include "Character/IndependentMorph.h"
#include "Character/IndependentWearable.h"
#include "Character/IndependentHair.h"
#include "Character/IndependentCostume.h"
#include "Character/IndependentDress.h"
#include "Runtime/CharacterRuntime.h"
#include "Pipeline/IndependentFrame.h"
#include "CreationRender.h"
#include "Library/StandaloneLibrary.h"
#include "Model/ModelExportInternal.h"
#include "Images/ImageFiles.h"
#include "Tools/MakerImport.h"
#include <iostream>
#include <map>
#include <numbers>

using namespace hs2;

namespace
{
    void Check(bool ok, std::string message)
    {
        if (!ok)
            throw std::runtime_error(message);
    }

    void CheckStrandDye()
    {
        GpuTextureData atlas, zones;
        atlas.Width = 6;
        atlas.Height = 1;
        atlas.Format = 4;
        atlas.Bytes.assign(24, 255);
        atlas.Bytes[3] = 93;
        zones = atlas;
        zones.Width = 3;
        zones.Bytes = {255, 0, 255, 255, 255, 0, 0, 255, 255, 255, 0, 255};
        CharacterDefinition def;
        MaterialEdit edit;
        edit.ObjectType = 3;
        edit.Slot = 1;
        edit.Name = "locks";
        edit.Kind = "color";
        for (auto [property, tone] : {std::pair{"_Color", .42f}, {"_TopColor", .1f}, {"_UnderColor", .8f},
                                      {"_Specular", .24f}})
        {
            edit.Property = property;
            edit.Values = {tone, tone, tone, 1.f};
            def.MaterialEdits.push_back(edit);
        }
        edit.Kind = "float";
        edit.Property = "_Smoothness";
        edit.Number = .91f;
        def.MaterialEdits.push_back(edit);
        edit.Property = "_Metallic";
        edit.Number = .26f;
        def.MaterialEdits.push_back(edit);
        auto tint = [&](const GpuTextureData *mask)
        {
            auto material = std::make_shared<GpuMaterialData>();
            material->Name = "locks (Instance)";
            material->Floats["_HighLight"] = 1.f;
            Parameter params;
            independent::SetHairFinish(*material, params);
            independent::Surface surface{std::make_shared<GpuTextureData>(atlas), material, {}, {}, {}};
            independent::ApplyHairDye(*surface.Texture, mask, *material, params, def, "hair", 1, -1);
            independent::ApplyMaterialEdits(surface, def, "hair", 1);
            auto spec = material->Colors.at("IndependentHairSpecular");
            Check(material->Colors.at("_Color").x == 1 && spec.x == .24f && spec.w == .91f &&
                      material->Floats.at("IndependentHairMetal") == .26f,
                  "strand dye applied twice or lost its reflective finish");
            return surface.Texture->Bytes;
        };
        auto bytes = tint(&zones);
        Check(bytes[0] == bytes[4] && bytes[0] < bytes[8] && bytes[8] < bytes[16] && bytes[3] == 93 &&
                  bytes[8] >= 121 && bytes[8] <= 124,
              "root, shaft and tip colors are out of order or changed strand coverage");
        std::swap(atlas.Width, atlas.Height);
        std::swap(zones.Width, zones.Height);
        Check(bytes == tint(&zones), "rotating a strand atlas changed its dye");
        zones.Bytes.pop_back();
        Check(tint(&zones) == tint(nullptr), "truncated strand mask was sampled");
        Parameter style;
        auto &ornaments = style.Children.emplace_back();
        ornaments.Name = "acsColorInfo";
        ornaments.Children.resize(3);
        auto &color = ornaments.Children[1].Children.emplace_back();
        color.Name = "color";
        for (double value : {.17, .53, .81, 1.})
            color.Children.emplace_back().Number = value;
        GpuMaterialData jewel;
        jewel.Floats["_Mode"] = 0;
        Check(!independent::ApplyHairOrnament(jewel, style, -1, false) &&
                  !independent::ApplyHairOrnament(jewel, style, 0, false) &&
                  !independent::ApplyHairOrnament(jewel, style, 3, false) && jewel.Colors.empty(),
              "missing accessory color slot replaced a material");
        Check(independent::ApplyHairOrnament(jewel, style, 1, false) &&
                  jewel.Floats.contains("IndependentOrnamentAlpha") && jewel.Floats.contains("IndependentOrnament") &&
                  !jewel.Floats.contains("IndependentHair") && jewel.Colors.at("_Color").z == .81f,
              "cutout hair jewelry was recolored as a strand");
        GpuMaterialData fiber;
        fiber.Floats["_HighLight"] = 1;
        Check(!independent::ApplyHairOrnament(fiber, style, 1, false) && fiber.Colors.empty(),
              "hair shader lost its separate root and tip colors");
        GpuMaterialData band;
        Check(independent::ApplyHairOrnament(band, style, 1, true) &&
                  !band.Floats.contains("IndependentOrnamentAlpha"),
              "opaque headband was rendered with partial coverage");
        GpuTextureData ids;
        ids.Format = 4;
        ids.Width = ids.Height = 64;
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
            {
                bool clear = x < 32;
                ids.Bytes.insert(ids.Bytes.end(),
                                 {uint8_t(x * 7), uint8_t(y * 4), uint8_t(clear ? 252 : 198), uint8_t(clear ? 0 : 231)});
            }
        GpuMaterialData locks;
        locks.Textures["_BumpMap"].Texture.PathId = 1;
        locks.Textures["_ColorMask"] = {};
        locks.Colors["_BaseColor"] = {.0f, .07f, .12f, 1};
        auto art = ids;
        for (size_t i = 0; i < art.Bytes.size(); i += 4)
            art.Bytes[i + 1] = art.Bytes[i] / 2;
        auto before = art.Bytes;
        Check(!independent::DecodeStrandIds(art, locks) && art.Bytes == before,
              "blue-purple painted hair was mistaken for a strand ID map");
        Check(independent::DecodeStrandIds(ids, locks) && ids.Bytes[0] < 10 && ids.Bytes[3] == 0 &&
                  ids.Bytes[254] > ids.Bytes[253] && ids.Bytes[253] > ids.Bytes[252] && ids.Bytes[255] == 231 &&
                  locks.Floats.contains("IndependentStrandIds"),
              "strand ID map was displayed as RGB or lost its alpha");
        ids.Bytes.pop_back();
        Check(!independent::DecodeStrandIds(ids, locks), "truncated strand ID map was accepted");

        Parameter platinum;
        auto &tintColor = platinum.Children.emplace_back();
        tintColor.Name = "baseColor";
        for (int i = 0; i < 4; ++i)
            tintColor.Children.emplace_back().Number = 1;
        GpuTextureData map;
        map.Format = 4;
        map.Width = map.Height = 64;
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                map.Bytes.insert(map.Bytes.end(), {uint8_t(51 + (37 * x + 31 * y) % 143),
                                                   uint8_t(52 + (7 * x + 43 * y) % 151),
                                                   uint8_t(58 + (13 * x + 18 * y) % 156),
                                                   uint8_t(x < 16 ? 0 : 223)});
        auto painted = map;
        for (size_t i = 0; i < painted.Bytes.size(); i += 4)
        {
            painted.Bytes[i + 1] = painted.Bytes[i] + 4;
            painted.Bytes[i + 2] = painted.Bytes[i] + 42;
        }
        GpuMaterialData paintedMat, idsMat;
        paintedMat.Floats["_HighLight"] = idsMat.Floats["_HighLight"] = 1;
        independent::ApplyHairDye(map, nullptr, idsMat, platinum, {}, "hair", 0, -1);
        independent::ApplyHairDye(painted, nullptr, paintedMat, platinum, {}, "hair", 0, -1);
        Check(idsMat.Floats.contains("IndependentStrandVariation") && map.Bytes[3] == 0 &&
                  map.Bytes[64] != map.Bytes[68] && map.Bytes[67] == 223 &&
                  map.Bytes[64] == map.Bytes[65] && map.Bytes[65] == map.Bytes[66],
              "strand IDs introduced colored noise, lost luminance variation or changed coverage");
        Check(!paintedMat.Floats.contains("IndependentStrandVariation") && painted.Bytes[64] < painted.Bytes[66],
              "painted highlights were stripped from silver strands");
    }

    void CheckIndependentTextures()
    {
        {
            GpuTextureData mask;
            mask.Format = 4;
            mask.Width = mask.Height = 16;
            mask.Bytes.assign(16 * 16 * 4, 255);
            for (size_t i = 16 * 4; i < mask.Bytes.size(); i += 4)
                mask.Bytes[i] = 0;
            Check(independent::MasksWholeBody(mask), "full-body suit alpha mask was ignored");
            auto partial = mask;
            std::fill_n(partial.Bytes.begin(), partial.Bytes.size() / 4, uint8_t{255});
            Check(!independent::MasksWholeBody(partial), "partial UV mask hid a different rig's torso");
            mask.Bytes.pop_back();
            Check(!independent::MasksWholeBody(mask), "truncated suit mask was accepted");
        }
        NativeAssetEntry entry;
        entry.Values = {{"MainTex", "C1"}, {"ColorMaskTex", "mask1"}, {"MainTex02", "c1"},
                        {"ColorMask02Tex", "mask2"}, {"MainTex03", "C3"}, {"ColorMask03Tex", "mask3"}};
        Check(independent::DyeMaskName(entry, "trim", "c1") == "mask1" &&
                  independent::DyeMaskName(entry, "M2_trim", "C1") == "mask2" &&
                  independent::DyeMaskName(entry, "trim", "c3") == "mask3" &&
                  independent::DyeMaskName(entry, "m2", "c11").empty(),
              "case-insensitive atlas matching mixed dye regions");
        entry.Values = {{"TexD", "crown_BaseColor"}, {"TexC", "black"}};
        Check(!independent::UsesHairDye(entry), "ordinary accessory lost its diffuse texture");
        entry.Values["TexC"] = "C_Hair_T_C_main_01";
        Check(independent::UsesHairDye(entry), "missed second hair atlas");
        entry.Values = {{"TexD", "c_hair_t_D_main_00"}};
        Check(independent::UsesHairDye(entry), "missed primary hair atlas");
        GpuTextureData cloth, zones;
        {
            GpuTextureData stripe, rays;
            stripe.Format = rays.Format = 4;
            stripe.Width = stripe.Height = rays.Height = 1;
            stripe.Bytes = {154, 40, 240, 200};
            rays.Width = 4;
            rays.Bytes = {0, 0, 0, 255, 255, 255, 255, 0, 128, 255, 255, 255, 255, 0, 0, 255};
            GpuMaterialData fx;
            fx.Floats["_Emission"] = 1.5f;
            Check(!independent::ApplyGlowMask(stripe, rays, fx) && stripe.Width == 1,
                  "opaque fabric mistaken for an additive effect");
            fx.Floats["_Blend2"] = 1.f;
            Check(independent::ApplyGlowMask(stripe, rays, fx) && stripe.Width == 4 && stripe.Height == 1 &&
                      stripe.Bytes.size() == 16 && !stripe.Bytes[3] && !stripe.Bytes[7] &&
                      stripe.Bytes[11] == 100 && stripe.Bytes[15] == 200 && stripe.Bytes[12] == 154 &&
                      fx.Floats.at("IndependentGlow") == 1.5f,
                  "additive effect omitted coverage, intensity, or lower-resolution source");
            rays.Bytes.pop_back();
            Check(!independent::ApplyGlowMask(stripe, rays, fx), "truncated emission mask accepted");
            stripe.Width = 1;
            stripe.Bytes = {255, 255, 255, 255};
            rays.Bytes = {192, 0, 0, 255, 0, 48, 96, 255, 128, 128, 128, 128, 0, 0, 0, 255};
            fx.Floats["_SeparateEmission"] = 2.f;
            Check(independent::ApplyGlowMask(stripe, rays, fx) && stripe.Bytes[0] == 255 && !stripe.Bytes[1] &&
                      !stripe.Bytes[2] && stripe.Bytes[3] == 192 && !stripe.Bytes[4] && stripe.Bytes[5] == 128 &&
                      stripe.Bytes[6] == 255 && stripe.Bytes[7] == 96 && stripe.Bytes[8] == 255 &&
                      stripe.Bytes[11] == 64 && !stripe.Bytes[15],
                  "emission-only layer lost hue, alpha, or the transparent background");
            {
                independent::Surface moving;
                auto band = std::make_shared<GpuTextureData>();
                band->Format = 4;
                band->Width = 2;
                band->Height = 1;
                band->Bytes = {13, 30, 84, 255, 255, 128, 0, 96};
                moving.Texture = band;
                moving.Material = std::make_shared<GpuMaterialData>(fx);
                auto &effect = *moving.Material;
                effect.Colors["_SpeedMainTexUVNoiseZW"] = {.2f, -.3f, 0, .7f};
                effect.Textures["_MainTex"].Scale = {.5f, 1.f};
                effect.Textures["_Noise"].Offset = {.25f, .125f};
                Check(independent::PrepareGlow(moving, rays, "_Noise") && moving.GlowLayer &&
                          moving.GlowLayer->Color == band && moving.GlowLayer->Mask->Bytes == rays.Bytes &&
                          moving.GlowLayer->Speed.y == -.3f && moving.GlowLayer->Speed.w == .7f &&
                          moving.GlowLayer->MaskUV.z == .25f && moving.GlowLayer->ColorUV.x == .5f &&
                          moving.GlowLayer->ColoredMask && !moving.GlowLayer->Mask->Srgb &&
                          moving.Texture != band && moving.Texture->Width == 4 && band->Width == 2,
                      "animated emission lost separate textures, transforms or its static fallback");
                independent::Surface fixed;
                fixed.Texture = std::make_shared<GpuTextureData>(*band);
                fixed.Material = std::make_shared<GpuMaterialData>(fx);
                Check(independent::PrepareGlow(fixed, rays, "_Noise") && !fixed.GlowLayer &&
                          fixed.Texture->Bytes == moving.Texture->Bytes,
                      "stationary emission mask changed its fallback texture");
            }
            {
                independent::Surface trail;
                trail.Material = std::make_shared<GpuMaterialData>();
                trail.Texture = std::make_shared<GpuTextureData>();
                auto &effect = *trail.Material;
                auto &noise = *trail.Texture;
                noise.Width = 2;
                noise.Format = 4;
                noise.Height = 1;
                noise.Bytes = {0, 0, 0, 255, 255, 255, 255, 255};
                auto falloff = noise;
                falloff.Bytes = {255, 255, 255, 255, 255, 255, 255, 0};
                auto ramp = noise;
                ramp.Bytes = {4, 65, 94, 255, 57, 220, 205, 96};
                effect.Floats["_ShapeYSpeed"] = .2f;
                effect.Floats["_Shape2AlphaWeight"] = .5f;
                effect.Textures["_MainTex"].Scale = {2, 1};
                effect.Textures["_Shape2Tex"].Offset = {1, 0};
                Check(!independent::PrepareGradientGlow(trail, falloff, ramp),
                      "regular material interpreted as a gradient glow");
                effect.Keywords = {"SHAPE2_ON", "COLORRAMP_ON", "COLORRAMPGRAD_ON", "ADDITIVECONFIG_ON"};
                auto broken = ramp;
                broken.Bytes.pop_back();
                Check(!independent::PrepareGradientGlow(trail, falloff, broken) && !trail.GlowLayer &&
                          !effect.Floats.contains("IndependentGlow"),
                      "truncated gradient changed the original surface");
                Check(independent::PrepareGradientGlow(trail, falloff, ramp) && trail.GlowLayer &&
                          trail.GlowLayer->Speed.y == .2f && trail.GlowLayer->MaskUV.z == 1 &&
                          trail.GlowLayer->ColorUV.x == 2 && trail.GlowLayer->Ramp->Bytes == ramp.Bytes &&
                          trail.GlowLayer->Mask->Srgb && trail.GlowLayer->Color->Width == 2 &&
                          trail.Texture->Width == 4 && trail.Texture->Bytes.size() == 16 &&
                          trail.Texture->Bytes[3] == 0 && trail.Texture->Bytes[4] == 57 &&
                          trail.Texture->Bytes[7] == 48 && trail.Texture->Bytes[15] == 0,
                      "two-layer effect lost ramp endpoint, motion, opacity or tiled mask on export");
            }
            GpuTextureData metal, placeholder;
            metal.Format = placeholder.Format = 4;
            metal.Width = 2;
            metal.Height = placeholder.Width = placeholder.Height = 1;
            metal.Bytes = {255, 255, 255, 24, 255, 255, 255, 255};
            placeholder.Bytes = {0, 0, 255, 255};
            Check(independent::ReflectiveInlay(metal, placeholder), "missed reflective alpha pattern");
            metal.Bytes[5] = 127;
            Check(!independent::ReflectiveInlay(metal, placeholder), "colored fabric was treated as a white inlay");
            metal.Bytes[5] = 255;
            placeholder.Bytes[1] = 120;
            Check(!independent::ReflectiveInlay(metal, placeholder), "lost actual occlusion data");
        }
        {
            GpuTextureData pattern, shadow;
            pattern.Width = pattern.Height = shadow.Width = shadow.Height = 80;
            pattern.Format = shadow.Format = 4;
            pattern.Bytes.resize(4 * 80 * 80, 255);
            shadow.Bytes.resize(pattern.Bytes.size(), 255);
            uint32_t seed = 713;
            for (size_t i = 0; i < pattern.Bytes.size(); i += 4)
            {
                seed = seed * 1664525u + 1013904223u;
                pattern.Bytes[i] = (seed >> 31) ? 204 : 0;
                shadow.Bytes[i] = 0;
                shadow.Bytes[i + 1] = (seed & 0x40000000) ? 255 : 0;
            }
            Check(independent::UnrelatedOcclusion(pattern, shadow), "unrelated garment atlas left dark patches");
            for (size_t i = 0; i < pattern.Bytes.size(); i += 4)
                shadow.Bytes[i + 1] = pattern.Bytes[i];
            Check(!independent::UnrelatedOcclusion(pattern, shadow), "matching shadow was discarded");
            pattern.Bytes.pop_back();
            Check(!independent::UnrelatedOcclusion(pattern, shadow), "truncated garment texture used for detection");
        }
        {
            GpuTextureData strand;
            strand.Width = strand.Height = 64;
            strand.Format = 4;
            strand.Bytes.resize(64 * 64 * 4, 255);
            auto slope = strand;
            for (size_t i = 3; i < slope.Bytes.size(); i += 4)
                slope.Bytes[i] = 128;
            Check(!independent::ApplyStrandCoverage(strand, slope) && strand.Bytes[3] == 255,
                  "flat normal erased the strands");
            for (int y = 0; y < 64; ++y)
                for (int x = 16; x < 48; ++x)
                    slope.Bytes[4 * (y * 64 + x) + 3] = (x & 1) ? 73 : 165;
            Check(independent::ApplyStrandCoverage(strand, slope) &&
                      strand.Bytes[4 * 32 + 3] > strand.Bytes[3] + 70 &&
                      strand.Bytes[4 * 32 + 3] > strand.Bytes[4 * (63 * 64 + 32) + 3] && strand.Bytes[0] == 255,
                  "strand coverage lost the gap, taper, or dye");
            auto shadow = strand;
            std::fill(shadow.Bytes.begin(), shadow.Bytes.end(), uint8_t{222});
            Check(independent::StrandRidges(slope, shadow).empty(), "constant map created a strand mask");
            for (int y = 0; y < 64; ++y)
                for (int x = 16; x < 48; ++x)
                    std::fill_n(shadow.Bytes.begin() + 4 * (y * 64 + x), 3, uint8_t{153});
            auto mask = independent::StrandRidges(slope, shadow);
            Check(mask.size() == 4096 && mask[32] == 255 && mask[0] == 0 && mask[63] == 0,
                  "hair ridges lost a fiber or bridged a clear region");
            for (int y = 0; y < 64; ++y)
                std::rotate(shadow.Bytes.begin() + 4 * y * 64, shadow.Bytes.begin() + 4 * (y * 64 + 32),
                            shadow.Bytes.begin() + 4 * (y + 1) * 64);
            Check(independent::StrandRidges(slope, shadow).empty(), "unrelated shade map created a strand mask");
            shadow.Bytes.pop_back();
            Check(independent::StrandRidges(slope, shadow).empty(), "accepted a truncated strand shadow");
            slope.Bytes.pop_back();
            Check(!independent::ApplyStrandCoverage(strand, slope), "accepted a truncated normal");
        }
        cloth.Width = 4;
        cloth.Height = 1;
        cloth.Format = 4;
        cloth.Bytes.assign(16, 255);
        zones = cloth;
        zones.Bytes = {0, 0, 0, 255, 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255};
        CharacterDefinition def;
        MaterialEdit edit;
        edit.ObjectType = 1;
        edit.Slot = 2;
        edit.Kind = "color";
        edit.Name = "fabric";
        edit.Property = "_Color4";
        edit.Values = {1, .6f, .1f, 1};
        def.MaterialEdits.push_back(edit);
        edit.Kind = "float";
        edit.Property = "_Glossiness4";
        edit.Number = .5f;
        def.MaterialEdits.push_back(edit);
        edit.Property = "_Metallic";
        edit.Number = .75f;
        def.MaterialEdits.push_back(edit);
        edit.Slot = 1;
        edit.Number = .02f;
        def.MaterialEdits.push_back(edit);
        independent::Surface surface;
        surface.Material = std::make_shared<GpuMaterialData>();
        surface.Material->Name = "fabric (Instance)";
        surface.Finish = independent::ApplyDyeMask(cloth, zones, *surface.Material, {}, def, "clothes", 2);
        independent::ApplyMaterialEdits(surface, def, "clothes", 2);
        Check(cloth.Bytes[0] == 255 && cloth.Bytes[6] == 255 && cloth.Bytes[10] == 255 &&
                  cloth.Bytes[12] == 255 && cloth.Bytes[14] < 64 && cloth.Bytes[13] > cloth.Bytes[14],
              "fourth dye region lost its override or tinted the entire texture");
        Check(surface.Finish && surface.Finish->Bytes[0] == 191 && surface.Finish->Bytes[4] == 0 &&
                  surface.Finish->Bytes[13] == 128 && !surface.Material->Floats.contains("IndependentMetal"),
              "per-zone metallic and gloss edits were replaced by whole-material settings");
        edit.Slot = 2;
        edit.Property = "_Metallic2";
        edit.Number = 5.f;
        def.MaterialEdits.push_back(edit);
        auto metal = independent::ApplyDyeMask(cloth, zones, *surface.Material, {}, def, "clothes", 2);
        Check(metal && metal->Bytes[3] == 255 && metal->Bytes[4] == 255 && metal->Bytes[7] == 0 &&
                  metal->Bytes[11] == 255, "extended metallic setting affected a neighboring region");
        edit.Kind = "color";
        edit.Property = "_Color";
        edit.Values = {4, 3.8f, 6, 1};
        def.MaterialEdits.push_back(edit);
        cloth.Bytes.assign(16, 255);
        independent::ApplyDyeMask(cloth, zones, *surface.Material, {}, def, "clothes", 2);
        independent::ApplyMaterialEdits(surface, def, "clothes", 2);
        auto gain = surface.Material->Colors.at("_Color");
        Check(gain.x == 4 && gain.y == 3.8f && gain.z == 6 &&
                  cloth.Bytes[0] == 255 && cloth.Bytes[2] == 255 && cloth.Bytes[3] == 255 &&
                  std::abs(cloth.Bytes[4] * gain.x - 255) <= 2 && std::abs(cloth.Bytes[6] * gain.z - 255) <= 3 &&
                  cloth.Bytes[7] == 255, "HDR dye was clipped, applied twice, or leaked into a neighboring zone");
        independent::Surface plain;
        plain.Material = std::make_shared<GpuMaterialData>();
        plain.Material->Name = "fabric";
        independent::ApplyMaterialEdits(plain, def, "clothes", 2);
        Check(plain.Material->Colors.at("_Color").z == 6, "unmasked HDR edit lost its range");
        Parameter colors;
        colors.Children.resize(3);
        for (int index = 0; index < 3; ++index)
        {
            auto &fields = colors.Children[index].Children;
            auto &tint = fields.emplace_back();
            tint.Name = "baseColor";
            for (double v : {1., 1., 1., index == 2 ? .25 : index == 1 ? 0. : 1.})
                tint.Children.emplace_back().Number = v;
        }
        cloth.Bytes.assign(16, 255);
        cloth.Bytes[11] = 128;
        GpuMaterialData gauze;
        independent::ApplyDyeMask(cloth, zones, gauze, colors, {}, "clothes", 5);
        Check(cloth.Bytes[3] == 255 && cloth.Bytes[7] == 0 && cloth.Bytes[11] == 32 && cloth.Bytes[15] == 255 &&
                  gauze.Floats.contains("IndependentDyeOpacity") && gauze.Colors.at("_Color").w == 1,
              "dye alpha ignored the mask, the source opacity or the fourth region");
        {
            auto yarn = cloth;
            yarn.Width = yarn.Height = 64;
            yarn.Bytes.assign(64 * 64 * 4, 255);
            GpuMaterialData sock;
            sock.Floats = {{"_DitherSwitch", 1.f}, {"_Translucency", 6.f}, {"_TransmissionStrength", 0.f}};
            for (int i = 0; i < 64; ++i)
                yarn.Bytes[4 * i + 3] = 238;
            Check(!independent::SheerLegwear(sock, yarn), "opaque boot with a soft edge classified as sheer");
            for (int i = 0; i < 64 * 64; ++i)
                yarn.Bytes[4 * i + 3] = i % 3 == 0 ? 0 : 246;
            Check(independent::SheerLegwear(sock, yarn), "dark sheer knit removed its underlying skin");
            sock.Floats["_Mode"] = 0;
            Check(!independent::SheerLegwear(sock, yarn), "opaque material mode overridden");
            sock.Floats.erase("_Mode");
            yarn.Bytes.pop_back();
            Check(!independent::SheerLegwear(sock, yarn), "truncated knit accepted");
        }
        {
            auto layered = colors;
            layered.Children.resize(4);
            auto &base = layered.Children[2].Children;
            base[0].Children[0].Number = 0;
            base.emplace_back().Name = "metallicPower";
            base.back().Number = 1;
            auto &pattern = layered.Children[3].Children;
            pattern.emplace_back().Name = "baseColor";
            for (double value : {1., 0., 0., 1.})
                pattern[0].Children.emplace_back().Number = value;
            auto print = zones;
            print.Bytes = {0, 255, 0, 255, 0, 255, 128, 255, 0, 255, 255, 255, 0, 255, 0, 255};
            cloth.Bytes.assign(16, 255);
            GpuMaterialData mantle;
            auto map = independent::ApplyDyeMask(cloth, print, mantle, layered, {}, "clothes", 0);
            Check(map && map->Bytes[0] == 255 && map->Bytes[4] == 127 && !map->Bytes[8] &&
                      cloth.Bytes[0] < 20 && cloth.Bytes[1] == 255 && cloth.Bytes[3] == 64 &&
                      cloth.Bytes[4] == 128 && cloth.Bytes[7] == 160 && cloth.Bytes[8] == 255 &&
                      cloth.Bytes[9] < 20 && cloth.Bytes[11] == 255,
                  "a solid mask channel diluted a contrasting overlay or its finish");
            print.Bytes[0] = 255;
            cloth.Bytes.assign(16, 255);
            GpuMaterialData combined;
            map = independent::ApplyDyeMask(cloth, print, combined, layered, {}, "clothes", 0);
            Check(map && map->Bytes[8] == 128 && !combined.Floats.contains("IndependentLayeredDye"),
                  "a multicolor mask was interpreted as a single background with a print");
        }
        GpuTextureData bc;
        bc.Width = 5;
        bc.Height = 3;
        bc.Format = 10;
        bc.Bytes = {0, 248, 0, 0, 0, 0, 0, 0, 224, 7, 0, 0, 0, 0, 0, 0};
        auto image = independent::Rgba(bc);
        Check(image.Format == 4 && image.Bytes.size() == 60 && image.Bytes[0] == 255 && image.Bytes[1] == 0 &&
                  image.Bytes[57] == 255 && image.Bytes[59] == 255,
              "BC1 edge blocks or RGB order");
        bc.Width = bc.Height = 4;
        bc.Format = 12;
        bc.Bytes = {220, 0, 1, 0, 0, 0, 0, 0, 31, 0, 0, 0, 0, 0, 0, 0};
        image = independent::Rgba(bc);
        Check(image.Bytes[2] == 255 && image.Bytes[3] == 0 && image.Bytes[7] == 220, "BC3 alpha index");
        bc.Bytes.pop_back();
        bool refused = false;
        try
        {
            independent::Rgba(bc);
        }
        catch (const std::runtime_error &)
        {
            refused = true;
        }
        Check(refused, "truncated BC3 block accepted");
        Check(!independent::HasEncodedNormalY(bc), "truncated normal map accepted");
        GpuMaterialData fiber;
        auto &fiberMap = fiber.Textures["_DetailMask"];
        fiberMap.Texture.PathId = 211;
        fiberMap.Scale = {-2, 3};
        fiberMap.Offset = {.4f, -.3f};
        fiber.Floats["_DetailScale"] = .83f;
        fiber.Floats["_HighLight"] = 3;
        Vector4 detailUV{};
        float amplitude = 0;
        Check(!independent::StrandDetailBinding(fiber, detailUV, amplitude), "detail applied to cloth mask");
        fiber.Floats["IndependentHair"] = 1;
        Check(independent::StrandDetailBinding(fiber, detailUV, amplitude) && detailUV.x == -2 && detailUV.y == 3 &&
                  detailUV.z == .4f && detailUV.w == -.3f && amplitude == .83f,
              "hair detail did not preserve scale and offset");
        fiberMap.Texture.FileId = 1;
        Check(!independent::StrandDetailBinding(fiber, detailUV, amplitude), "external hair texture binding");
        fiberMap.Texture.FileId = 0;
        fiberMap.Scale.y = std::numeric_limits<float>::infinity();
        Check(!independent::StrandDetailBinding(fiber, detailUV, amplitude), "invalid detail UV accepted");
        fiberMap.Scale.y = 3;
        fiber.Floats["_DetailScale"] = 0;
        Check(!independent::StrandDetailBinding(fiber, detailUV, amplitude), "zero detail scale accepted");
        Check(!independent::StrandDetailNormal(bc), "truncated detail normal accepted");
        bc.Bytes = {128, 128, 0, 0, 0, 0, 0, 0, 247, 253, 247, 253, 0, 0, 0, 0};
        Check(independent::HasEncodedNormalY(bc), "gamma encoded BC3 normal not recognized");
        Check(independent::StrandDetailNormal(bc), "gamma encoded strand normal not recognized");
        bc.Bytes[8] = 16;
        bc.Bytes[9] = 252;
        Check(!independent::HasEncodedNormalY(bc), "linear BC3 normal would be gamma corrected");
        Check(independent::StrandDetailNormal(bc), "linear strand normal not recognized");
        bc.Bytes[8] = 247;
        bc.Bytes[9] = 253;
        bc.Bytes[0] = 255;
        Check(!independent::HasEncodedNormalY(bc), "opaque color pixels mistaken for DXT5nm");
        Check(!independent::StrandDetailNormal(bc), "opaque mask mistaken for strand normal");
        bc.Width = 3;
        bc.Height = 5;
        bc.Format = 25;
        bc.Bytes.assign(32, 255);
        bc.Bytes[0] = 0xc0; // BC7 模式 6，首块白色，末块透明。
        std::fill(bc.Bytes.begin() + 16, bc.Bytes.end(), uint8_t{0});
        bc.Bytes[16] = 0x40;
        image = independent::Rgba(bc);
        Check(image.Format == 4 && image.Bytes.size() == 60 && image.Bytes[0] == 255 && image.Bytes[47] == 255 &&
                  image.Bytes[48] == 0 && image.Bytes[59] == 0,
              "BC7 mode 6 partial blocks");
        bc.Bytes.pop_back();
        refused = false;
        try
        {
            independent::Rgba(bc);
        }
        catch (const std::runtime_error &)
        {
            refused = true;
        }
        Check(refused, "truncated BC7 block accepted");
        bc.Width = bc.Height = 1;
        bc.Format = 26;
        bc.Bytes = {32, 192, 7, 0, 0, 0, 0, 0};
        Check(independent::Rgba(bc).Bytes == Bytes{255, 0, 0, 255}, "BC4 upper endpoint");
        bc.Format = 27;
        bc.Bytes.insert(bc.Bytes.end(), {99, 47, 1, 0, 0, 0, 0, 0});
        Check(independent::Rgba(bc).Bytes == Bytes{255, 47, 0, 255}, "BC5 channel order");
        bc.Format = 5;
        bc.Bytes = {45, 30, 15, 85};
        Check(independent::Rgba(bc).Bytes == Bytes{30, 15, 85, 45}, "ARGB order");
        bc.Width = bc.Height = 8;
        bc.Format = 10;
        bc.MipCount = 2;
        bc.Bytes.assign(32, 0);
        bc.Bytes.insert(bc.Bytes.end(), {0, 248, 0, 0, 0, 0, 0, 0});
        auto mip = independent::Rgba(bc, 4);
        Check(mip.Width == 4 && mip.Height == 4 && mip.Bytes.size() == 64 && mip.Bytes[0] == 255,
              "compressed mip selection");
        bc.Bytes.pop_back();
        Check(independent::Rgba(bc, 4).Width == 8, "partial mip consumed as a complete image");
        independent::AppearanceMaps maps;
        GpuTextureData swatch;
        swatch.Width = swatch.Height = 1;
        swatch.Format = 4;
        swatch.Bytes = {158, 128, 108, 255};
        maps.Store("ChaFileBody.skinId", swatch);
        GpuTextureData skin;
        skin.Width = 2;
        skin.Height = 1;
        skin.Format = 4;
        skin.Bytes = {214, 171, 146, 255, 46, 51, 62, 255};
        const uint8_t coverage[]{0, 0, 255, 0};
        maps.Body(skin, {}, coverage, {});
        Check(skin.Bytes[0] < 200 && skin.Bytes[1] < 160 && skin.Bytes[4] == 46 && skin.Bytes[5] == 51,
              "body palette lost or bled into clothing");
        swatch.Bytes = {128, 128, 255, 255};
        maps.Store("ChaFileBody.detailId", swatch);
        auto detail = maps.Body(skin, {}, coverage, {});
        Check(detail && !detail->Srgb && detail->Bytes == Bytes{128, 128, 255, 255, 128, 128, 255, 255},
              "flat body detail changed tangent-space normals");
        {
            independent::AppearanceMaps layers;
            GpuTextureData canvas;
            canvas.Width = canvas.Height = 1024;
            canvas.Format = 4;
            canvas.Bytes.assign(4 * 1024 * 1024, 192);
            Check(!layers.Skin(canvas, {}, {}) && canvas.Width == 1024, "empty face allocated a surface");
            auto auxiliary = swatch;
            auxiliary.Bytes = {255, 165, 128, 71};
            layers.Store("ChaFileFace.skinId.NormalMapTex", auxiliary);
            auxiliary.Bytes = {157, 87, 0, 255};
            layers.Store("ChaFileFace.skinId.OcclusionMapTex", auxiliary);
            auto layer = layers.Skin(canvas, {}, {});
            Check(layer && !layer->Srgb && layer->Width == canvas.Width && layer->Height == canvas.Height &&
                      layer->Format == 4 && layer->Bytes.size() == canvas.Bytes.size(),
                  "face normal array dimensions or gamma incorrect");
            auto p = layer->Bytes.data() + (2 * 529 * layer->Width + 2 * 890) * 4;
            Check(p[0] < 112 && p[1] > 146 && p[2] > 10 && p[2] < 64 && p[3] == 255,
                  "facial slopes not rotated or occlusion lost");
            Check(layer->Bytes[0] == 128 && layer->Bytes[1] == 128 && !layer->Bytes[2] && layer->Bytes[3] == 255 &&
                      canvas.Bytes[0] == 192,
                  "head material bled beyond the face");
        }
        {
            Parameter body;
            GpuMaterialData skinMaterial;
            independent::SetNailPolish(skinMaterial, body);
            Check(skinMaterial.Colors.empty(), "body without nail color received nail polish");
            auto &paint = body.Children.emplace_back();
            paint.Name = "nailColor";
            for (float v : {.875f, .625f, .25f, .75f})
                paint.Children.emplace_back().Number = v;
            auto &gloss = body.Children.emplace_back();
            gloss.Name = "nailGlossPower";
            gloss.Number = .375;
            independent::SetNailPolish(skinMaterial, body);
            auto nail = skinMaterial.Colors.at("IndependentNail");
            Check(nail.x == .875f && nail.y == .625f && nail.z == .25f && nail.w == .75f &&
                      skinMaterial.Floats.at("IndependentNailGloss") == .375f,
                  "nail polish lost card tint, opacity or gloss");
            body.Children[0].Children[3].Number = -1;
            gloss.Number = 1.25;
            independent::SetNailPolish(skinMaterial, body);
            Check(!skinMaterial.Colors.at("IndependentNail").w && skinMaterial.Floats.at("IndependentNailGloss") == 1,
                  "nail opacity and gloss escaped the valid range");
        }
        Parameter face;
        for (auto name : {"eyebrowColor", "eyelashesColor"})
        {
            auto &tint = face.Children.emplace_back();
            tint.Name = name;
            tint.Children.resize(4);
            tint.Children[3].Number = .5;
        }
        auto brow = swatch;
        maps.BrowsAndLashes(brow, face, true);
        Check(brow.Bytes[3] == 128, "independent brow ignored tint alpha");
        maps.Store("ChaFileFace.eyelashesId", swatch);
        swatch.Bytes[3] = 255;
        face.Children.back().Children[3].Number = 0;
        maps.BrowsAndLashes(swatch, face, false);
        Check(!swatch.Bytes[3], "MOD lashes remained opaque at zero alpha");
        auto &setting = face.Children.emplace_back();
        setting.Name = "pupilSameSetting";
        setting.Number = 1;
        auto &pupils = face.Children.emplace_back();
        pupils.Name = "pupil";
        pupils.Children.resize(2);
        auto &first = pupils.Children[0].Children;
        first.resize(4);
        auto &black = first[0];
        black.Name = "blackColor";
        black.Children.resize(4);
        auto eyes = [&](float opacity)
        {
            black.Children[3].Number = opacity;
            GpuTextureData texture;
            texture.Width = texture.Height = 128;
            texture.Format = 4;
            texture.Bytes.assign(128 * 128 * 4, 255);
            maps.Eyes(texture, face);
            return texture.Bytes;
        };
        auto clear = eyes(0), dark = eyes(1);
        for (int i : {4 * (36 * 128 + 90), 4 * (89 * 128 + 37)})
            Check(clear[i] > dark[i] + 4 && clear[i + 3] == 255 && dark[i + 3] == 255,
                  "black pupil opacity failed to reveal the iris or changed corneal coverage");
        auto &iris = first[1];
        iris.Name = "pupilColor";
        iris.Children.resize(4);
        iris.Children[0].Number = .86;
        iris.Children[3].Number = 1;
        black.Children[2].Number = .88;
        first[2].Name = "blackW";
        first[2].Number = .08;
        first[3].Name = "blackH";
        first[3].Number = .9;
        auto slit = eyes(1);
        first[2].Number = .9;
        auto round = eyes(1);
        constexpr int pupil = 4 * (35 * 128 + 91);
        Check(slit[pupil + 2] > slit[pupil] + 64 && slit[pupil + 2 + 128 * 8] > slit[pupil + 128 * 8] + 48 &&
                  round[pupil + 8 + 2] > slit[pupil + 8 + 2] + 48,
              "independent pupil ignored width, height or ink");
        first[2].Number = first[3].Number = .5;
        swatch.Bytes = {0, 0, 0, 0};
        maps.Store("ChaFileFace.EyeBlack1", swatch);
        swatch.Bytes[3] = 255;
        maps.Store("ChaFileFace.EyeBlack2", swatch);
        pupils.Children[1] = pupils.Children[0];
        constexpr int left = 4 * (36 * 128 + 90), right = 4 * (89 * 128 + 37);
        auto sharedEyes = eyes(1);
        Check(sharedEyes[left] > sharedEyes[left + 2] && sharedEyes[right] > sharedEyes[right + 2],
              "shared pupil setting ignored the clear first MOD mask");
        face.Children[2].Number = 0;
        auto separateEyes = eyes(1);
        Check(separateEyes[left] == sharedEyes[left] && separateEyes[right + 2] > separateEyes[right] + 64,
              "individual MOD pupil mask lost transparent pixels, color or laterality");
        iris.Children[3].Number = 0;
        auto noIris = eyes(0);
        Check(noIris[left + 1] > separateEyes[left + 1] + 48 && noIris[left + 3] == separateEyes[left + 3],
              "transparent iris failed to reveal the sclera or changed the corneal outline");
        // A white dot with an alpha mask tests the card's placement, color and opacity independently.
        Parameter glintFace;
        glintFace.Children.resize(2);
        auto &glint = glintFace.Children[0], &layout = glintFace.Children[1];
        glint.Name = "hlColor";
        layout.Name = "hlLayout";
        glint.Children.resize(4);
        glint.Children[1].Number = 1;
        layout.Children.resize(4);
        for (auto &slider : layout.Children)
            slider.Number = .5;
        GpuTextureData dot;
        dot.Width = dot.Height = 32;
        dot.Format = 4;
        dot.Bytes.assign(32 * 32 * 4, 0);
        for (int row = 14; row <= 17; ++row)
            for (int col = 14; col <= 17; ++col)
                std::fill_n(dot.Bytes.data() + 4 * (row * 32 + col), 4, uint8_t(255));
        independent::AppearanceMaps eyeMaps;
        auto lens = [&]
        {
            GpuTextureData ball;
            ball.Width = ball.Height = 256;
            ball.Format = 4;
            ball.Bytes.resize(256 * 256 * 4, 137);
            eyeMaps.Eyes(ball, glintFace);
            return ball.Bytes;
        };
        auto unlit = lens();
        eyeMaps.Store("ChaFileFace.hlId", dot);
        Check(lens() == unlit, "transparent corneal highlight modified the underlying eye");
        glint.Children[3].Number = 1;
        auto bright = lens();
        layout.Children[3].Number = .68;
        auto below = lens();
        for (int at : {4 * (65 * 256 + 183), 4 * (167 * 256 + 72)})
        {
            int down = at + 4 * 256 * 10;
            Check(bright[at + 1] > unlit[at + 1] + 80 && bright[at + 1] > bright[at] + 80 &&
                      below[at + 1] == unlit[at + 1] && below[down + 1] > bright[down + 1] + 80 &&
                      bright[at + 3] == 137 && below[down + 3] == 137,
                  "corneal reflection lost its tint, vertical layout or alpha mask");
        }
        GpuTextureData large;
        large.Width = large.Height = 512;
        large.Format = 4;
        large.Bytes.assign(512u * 512 * 4, 179);
        for (int y = 0; y < 512; ++y)
            for (int x = 0; x < 512; ++x)
                large.Bytes[4 * (y * 512 + x) + 3] = x < 256 ? 43 : 237;
        eyeMaps.Eyes(large, glintFace);
        Check(large.Width == 1024 && large.Height == 1024 && large.Bytes.size() == 1024u * 1024 * 4,
              "high-resolution corneal texture missing");
        for (int y = 0; y < 1024; ++y)
        {
            auto alphaAt = [&](int x) { return large.Bytes[4 * (y * 1024 + x) + 3]; };
            Check(alphaAt(287) == 43 && alphaAt(511) == 92 && alphaAt(512) == 189 && alphaAt(738) == 237,
                  "resampling an iris changed coverage or swapped eye regions");
        }
        auto upper = independent::LashLayout(.413f, .039f);
        auto mirror = independent::LashLayout(.408f, .307f);
        auto lower = independent::LashLayout(.69f, .643f);
        Check(upper.Upper && mirror.Upper && !lower.Upper && upper.Height > .95f && mirror.Height > .95f &&
                  lower.Height < .10f,
              "the paired eyelash UV islands must have matching root-to-tip directions");
    }

    void CheckLipFinish()
    {
        independent::AppearanceMaps maps;
        Parameter face;
        GpuMaterialData skin;
        auto &makeup = face.Children.emplace_back();
        makeup.Name = "makeup";
        makeup.Children.resize(3);
        auto &fields = makeup.Children;
        fields[0].Name = "lipId";
        fields[0].Number = 4;
        fields[1].Name = "lipColor";
        for (double value : {.375, .125, .25, .625})
            fields[1].Children.emplace_back().Number = value;
        fields[2].Name = "lipGloss";
        fields[2].Number = .75;
        maps.SetLipFinish(skin, face);
        const auto &f = skin.Floats;
        Check(f.at("IndependentLipStyle") == 4 && f.at("IndependentLipValue") == .375f &&
                  f.at("IndependentLipAlpha") == .625f && f.at("IndependentLipGloss") == .75f,
              "builtin lipstick lost color, gloss or style");
        fields[2].Number = 2;
        fields[1].Children[3].Number = -1;
        maps.SetLipFinish(skin, face);
        Check(f.at("IndependentLipAlpha") == 0 && f.at("IndependentLipGloss") == 1,
              "lipstick opacity and gloss escaped their valid range");
        GpuTextureData mask;
        mask.Width = mask.Height = 1;
        mask.Format = 4;
        mask.Bytes = {255, 128, 128, 255};
        maps.Store("MakeupInfo.lipId", std::move(mask));
        fields[1].Children[3].Number = 1;
        maps.SetLipFinish(skin, face);
        Check(f.at("IndependentLipStyle") == 0 && f.at("IndependentLipAlpha") == 0,
              "builtin lipstick applied over a provided lip mask");
    }

    void CheckFaceDecal()
    {
        independent::AppearanceMaps maps;
        GpuTextureData decal;
        decal.Width = decal.Height = 96;
        decal.Format = 4;
        decal.Bytes.resize(96 * 96 * 4);
        for (int y = 35; y < 61; ++y)
            for (int x = 10; x < 86; ++x)
                decal.Bytes[(96 * y + x) * 4] = decal.Bytes[(96 * y + x) * 4 + 3] = 255;
        maps.Store("MakeupInfo.PaintID1", std::move(decal));
        Parameter face;
        auto &makeup = face.Children.emplace_back();
        makeup.Name = "makeup";
        auto &paint = makeup.Children.emplace_back();
        paint.Name = "paintInfo";
        auto &fields = paint.Children.emplace_back().Children;
        fields.resize(3);
        fields[0].Name = "layout";
        for (double value : {-.22, -.24, .48, .7})
            fields[0].Children.emplace_back().Number = value;
        fields[1].Name = "color";
        for (double value : {1., .5, .15, 1.})
            fields[1].Children.emplace_back().Number = value;
        fields[2].Name = "rotation";
        auto check = [&](double angle, bool across, bool down)
        {
            fields[2].Number = angle;
            GpuTextureData canvas;
            canvas.Width = canvas.Height = 1024;
            canvas.Format = 4;
            canvas.Bytes.assign(1024 * 1024 * 4, 103);
            independent::FaceDecalLayer decals;
            maps.Skin(canvas, face, {}, &decals);
            auto &mask = decals.Image;
            if (across || down)
            {
                Check(mask && !mask->Srgb && mask->Name == "face_decal", "missing close-up decal");
                auto layer = [&](int x, int y)
                { return mask->Bytes[4 * (6 * (y - 400) * mask->Width + 6 * (x - 728)) + 3]; };
                Check((layer(829, 528) > 145) == across && (layer(836, 524) > 145) == down,
                      "close-up and baked face decals disagree");
            }
            else
                Check(!mask, "transparent tattoo allocated a second layer");
            auto at = [&](int x, int y, int channel = 0)
            { return canvas.Bytes[(2 * y * canvas.Width + 2 * x) * 4 + channel]; };
            Check(at(870, 529) == 103 && at(883, 507) == 103 && at(829, 521, 3) == 103,
                  "reduced decal reached the nose or damaged the skin mask");
            Check((at(829, 528) > 170) == across && (at(836, 524) > 170) == down,
                  "facial decal ignored its signed scale, rotation or opacity");
            if (across || down)
                Check(at(829, 524, 2) < 80, "local facial mark lost its color");
        };
        check(.5, true, false);
        check(.75, false, true);
        fields[1].Children.back().Number = 0;
        check(.5, false, false);

        independent::AppearanceMaps marks;
        Check(!maps.UsePointPaint("MakeupInfo.PaintID1", "t_mole_000") &&
                  !marks.UsePointPaint("ChaFileFace.moleId", "t_mole_000") &&
                  !marks.UsePointPaint("MakeupInfo.PaintID1", "unknown") &&
                  marks.UsePointPaint("MakeupInfo.PaintID1", "t_mole_000"),
              "point fallback replaced an available texture or an unknown pattern");
        fields[0].Children[0].Number = .83;
        fields[0].Children[1].Number = .92;
        fields[1].Children.back().Number = 1;
        auto dot = [&](double shift, int expectedRow)
        {
            fields[0].Children[2].Number = shift;
            GpuTextureData skin;
            skin.Width = skin.Height = 1024;
            skin.Format = 4;
            skin.Bytes.assign(1024 * 1024 * 4, 103);
            independent::FaceDecalLayer layer;
            marks.Skin(skin, face, {}, &layer);
            Check(layer.Image && skin.Width == 2048, "independent paint was not baked into both layers");
            auto &m = *layer.Image;
            auto index = 4 * (6 * (expectedRow - 400) * m.Width + 6 * (830 - 728));
            Check(m.Bytes.at(index + 3) >= 220 && m.Bytes.at(index + 3 + 6 * 9 * 4) == 0 &&
                      m.Bytes.at(index) > m.Bytes.at(index + 2),
                  "independent point ignored its color, layout or edge");
            Check(skin.Bytes.at(4 * ((2 * expectedRow) * skin.Width + 2 * 830)) > 130,
                  "independent paint missing in exported skin");
        };
        dot(.48, 529);
        dot(.56, 549);
    }

    void CheckEyePaint()
    {
        independent::AppearanceMaps layers;
        GpuTextureData stroke;
        stroke.Width = stroke.Height = 192;
        stroke.Format = 4;
        stroke.Bytes.resize(192 * 192 * 4);
        for (int y = 103; y < 110; ++y)
            for (int x = 58; x < 79; ++x)
                for (int u : {x, 191 - x})
                {
                    auto at = (y * 192 + u) * 4;
                    stroke.Bytes[at] = stroke.Bytes[at + 3] = 255;
                }
        layers.Store("MakeupInfo.PaintID1", stroke);
        Parameter face;
        auto &makeup = face.Children.emplace_back();
        makeup.Name = "makeup";
        auto &paints = makeup.Children.emplace_back();
        paints.Name = "paintInfo";
        auto &paint = paints.Children.emplace_back();
        paint.Children.resize(2);
        auto &layout = paint.Children[0];
        layout.Name = "layout";
        for (double value : {1., 1., .5, .5})
            layout.Children.emplace_back().Number = value;
        auto &tint = paint.Children[1];
        tint.Name = "color";
        for (double c : {0., 0., 0., 1.})
            tint.Children.emplace_back().Number = c;
        auto sample = [&]()
        {
            GpuTextureData canvas;
            canvas.Width = canvas.Height = 1024;
            canvas.Format = 4;
            canvas.Bytes.assign(4 * 1024 * 1024, 192);
            layers.Skin(canvas, face, {});
            auto at = [&](int x, int y)
            {
                return canvas.Bytes[(2 * y * canvas.Width + 2 * x) * 4];
            };
            Check(at(840, 495) == 192 && at(855, 529) == 192 && at(885, 495) == 192,
                  "paired eyeliner stained forehead, nose or cheeks");
            Check(at(855, 495) == at(855, 563), "paired eyeliner lost its mirrored layout");
            return at(855, 495);
        };
        Check(sample() < 8, "opaque upper eyeliner did not reach both eyelids");
        tint.Children[3].Number = 0;
        Check(sample() == 192, "transparent eyeliner left a second crease");
        face.Children.resize(4);
        auto &spot = face.Children[1], &size = face.Children[2], &ink = face.Children[3];
        spot.Name = "moleId";
        size.Name = "moleLayout";
        ink.Name = "moleColor";
        for (double value : {.5, .5, .25, .5})
            size.Children.emplace_back().Number = value;
        for (double value : {0., 0., 0., 1.})
            ink.Children.emplace_back().Number = value;
        auto dots = [&](int id)
        {
            spot.Number = id;
            GpuTextureData canvas;
            canvas.Width = canvas.Height = 1024;
            canvas.Format = 4;
            canvas.Bytes.assign(4 * 1024 * 1024, 192);
            layers.Skin(canvas, face, {});
            auto at = [&](int x, int y)
            {
                return canvas.Bytes[(2 * y * canvas.Width + 2 * x) * 4];
            };
            Check(at(871, 575) == 192 && at(894, 529) == 192, "mirrored mark or spurious nose dot");
            return at(871, 483);
        };
        Check(dots(1) < 8 && dots(99999999) == 192 && dots(0) == 192, "incorrect independent facial mark");
    }

    void CheckLashStrips()
    {
        independent::AppearanceMaps maps;
        auto &mask = maps.Maps["ChaFileFace.eyelashesId"];
        mask.Width = 16;
        mask.Height = 8;
        mask.Format = 4;
        mask.Bytes.assign(16 * 8 * 4 - 1, 255);
        Check(!maps.LashMask(), "short lash mask accepted");
        mask.Bytes.push_back(255);
        mask.Bytes[0] = mask.Bytes[7] = 0;
        mask.Bytes[8] = 128;
        Check(maps.LashMask() == &mask, "two-row lash texture rejected");
        Parameter face;
        auto &tint = face.Children.emplace_back();
        tint.Name = "eyelashesColor";
        tint.Children.resize(4);
        tint.Children[3].Number = .5;
        GpuTextureData image;
        independent::AppearanceMaps::PaintLashStrips(image, face, mask);
        Check(image.Width == 16 && image.Height == 8 && !image.Bytes[3] && !image.Bytes[7] &&
                  image.Bytes[11] < image.Bytes[15] && image.Bytes[15] < image.Bytes.back() && image.Bytes.back() < 128,
              "lash mask lost red, alpha or tint information");
        std::vector<independent::Corner> corners;
        std::vector<unsigned> indices;
        std::vector<Vector3> positions;
        for (int side : {-1, 1})
            for (unsigned cols : {13u, 12u})
            {
                auto start = unsigned(corners.size());
                for (unsigned row = 0; row < 5; ++row)
                    for (unsigned col = 0; col < cols; ++col)
                    {
                        auto a = start + cols * row + col;
                        float x = float(col) / (cols - 1);
                        float y = row * (cols == 13 ? .1f : -.1f);
                        corners.push_back({a, {x, .5f - y}});
                        positions.push_back({side * (.2f + x * .3f), y, .5f});
                        if (col + 1 < cols && row < 4)
                            indices.insert(indices.end(), {a, a + 1, a + cols + 1, a, a + cols + 1, a + cols});
                    }
            }
        auto bad = indices;
        bad.back() = unsigned(corners.size());
        Check(!independent::FitLashStrips(corners, bad, positions) && corners[0].UV.y == .5f &&
                  positions[12].z == .5f,
              "invalid grid partly rewrote lashes");
        Check(independent::FitLashStrips(corners, indices, positions) && corners[0].UV.y > .3f &&
                  corners[12].UV.x > .99f && corners[64].UV.y > .99f && corners[65].UV.y < .3f &&
                  corners[124].UV.y < .01f && std::abs(positions[64].x + positions[189].x) < 1.e-5f &&
                  positions[64].y > positions[12].y && positions[124].y < positions[76].y,
              "upper and lower eyelashes no longer follow both eyelids symmetrically");
    }

    void CheckSkinSurface(const independent::Rig &rig)
    {
        NativeSceneRenderer item;
        item.Mesh = std::make_shared<GpuMeshData>();
        std::array<independent::Vertex, 4> quad{};
        for (int i = 0; i < 4; ++i)
        {
            quad[i].Position = {float(i & 1), float(i >> 1), 0};
            quad[i].Normal = {0, 0, 1};
            quad[i].UV = {quad[i].Position.x, quad[i].Position.y};
            quad[i].Attach(i & 1);
        }
        rig.SetMesh(item, quad);
        auto &mesh = *item.Mesh;
        const unsigned ids[]{0, 1, 2, 2, 1, 3};
        mesh.IndexSize = 4;
        mesh.IndexBytes.resize(sizeof(ids));
        std::memcpy(mesh.IndexBytes.data(), ids, sizeof(ids));
        mesh.Submeshes = {{0, 6}};
        auto &frame = mesh.BlendShapes.emplace_back().Frames.emplace_back();
        frame.Weight = 100;
        frame.Indices = {1};
        frame.Positions = {{0, .4f, 0}};
        independent::RefineSkin(mesh, {});
        Check(mesh.VertexCount == 9 && mesh.Submeshes.front().IndexCount == 24, "subdivision duplicated shared edge");
        int center = 0;
        for (int i = 4; i < mesh.VertexCount; ++i)
        {
            if (mesh.Read(0, i, 0) != .5f || mesh.Read(0, i, 1) != .5f)
                continue;
            ++center;
            auto it = std::find(frame.Indices.begin(), frame.Indices.end(), unsigned(i));
            Check(it != frame.Indices.end() && frame.Positions.at(it - frame.Indices.begin()).y == .2f &&
                      mesh.Read(12, i, 0) == .5f && mesh.Read(12, i, 1) == .5f && mesh.Read(4, i, 0) == .5f &&
                      mesh.Read(4, i, 1) == .5f,
                  "subdivision lost skin, morph or UV interpolation");
        }
        Check(center == 1, "subdivision lost planar midpoint");
    }

    void CheckHairCoverage(const independent::Rig &rig)
    {
        using independent::HairCoverage;

        independent::MissingSetBundles missing;
        Check(!missing.MissingIntegratedHair(), "empty catalogue treated as a missing set");
        missing.Top = missing.Bottom = {"set.zipmod", "shared"};
        missing.BackHair = {"set.zipmod", "hair"};
        Check(!missing.MissingIntegratedHair(), "a separate hairstyle lost its independent replacement");
        missing.BackHair = {"other.zipmod", "shared"};
        Check(!missing.MissingIntegratedHair(), "two different archives treated as one set");
        missing.BackHair = missing.Top;
        Check(missing.MissingIntegratedHair(), "missing integrated hair received unrelated long locks");
        NativeCharacterScene scene;
        auto skull = std::make_shared<NativeSceneRenderer>();
        skull->Mesh = std::make_shared<GpuMeshData>();
        skull->Role = "head";
        std::array<independent::Vertex, 2> bounds{};
        bounds[0].Position = {-1, -1, -1};
        bounds[1].Position = {1, 1, 1};
        for (auto &v : bounds)
            v.Attach(independent::Rig::Head);
        rig.SetMesh(*skull, bounds);
        scene.Renderers.push_back(skull);
        Check(independent::CheckHairCoverage(scene, {}) == HairCoverage::None, "empty scalp was classified as hair");

        auto strands = std::make_shared<NativeSceneRenderer>();
        strands->Mesh = std::make_shared<GpuMeshData>();
        strands->Part = std::make_shared<CharacterPart>();
        strands->Role = "hair";
        strands->Slot = 1;
        std::vector<independent::Vertex> vertices;
        for (int i = 0; i <= 6; ++i)
            for (auto point : {Vector3{0, 1, 0}, Vector3{0, .50f, -1}, Vector3{0, -.35f, -1}})
            {
                auto &v = vertices.emplace_back();
                point.x = (i - 3) * .25f;
                v.Position = point;
                v.Normal = {0, 0, -1};
                v.Attach(independent::Rig::Head);
            }
        rig.SetMesh(*strands, vertices);
        auto &mesh = *strands->Mesh;
        const unsigned ids[]{1, 2, 19, 19, 2, 20};
        mesh.IndexSize = 4;
        mesh.IndexBytes.resize(sizeof(ids));
        std::memcpy(mesh.IndexBytes.data(), ids, sizeof(ids));
        mesh.Submeshes = {{0, 6}};
        auto texture = std::make_shared<GpuTextureData>();
        texture->Format = 4;
        texture->Width = texture->Height = 1;
        texture->Bytes = {255, 255, 255, 21};
        strands->Diffuse = texture;
        scene.Renderers.push_back(strands);
        Check(independent::CheckHairCoverage(scene, {}) == HairCoverage::Sparse, "transparent fringe hid the scalp");
        texture->Bytes[3] = 255;
        Check(independent::CheckHairCoverage(scene, {}) == HairCoverage::Full, "complete hair gained a second wig");

        // 长发和短内衬共用发根。两者的顶点间距应保留，刘海、发梢和蒙皮不应跟着发顶移位。
        auto addHair = [&](float top, float end)
        {
            auto part = std::make_shared<NativeSceneRenderer>();
            part->Mesh = std::make_shared<GpuMeshData>();
            part->Role = "hair";
            part->Slot = 0;
            part->Part = std::make_shared<CharacterPart>();
            part->Part->Prefab.Bundle = "pack";
            std::array<independent::Vertex, 2> points{};
            points[0].Position = {0, top, 0};
            points[1].Position = {.3f, end, -.3f};
            for (auto &v : points)
                v.Attach(independent::Rig::HairRoot);
            rig.SetMesh(*part, points);
            scene.Renderers.push_back(part);
            return part->Mesh;
        };
        auto outer = addHair(1.56f, -3.f);
        auto inner = addHair(1.51f, -.15f);
        auto fringe = strands->Mesh->VertexBytes;
        independent::FitHairCrown(scene, *outer, {}, 1, {});
        Check(outer->Read(0, 0, 1) > 1.56f && outer->Read(0, 1, 1) == -3.f &&
                  std::abs(outer->Read(0, 0, 1) - inner->Read(0, 0, 1) - .05f) < 1.e-5f &&
                  inner->Read(0, 1, 1) == -.15f && strands->Mesh->VertexBytes == fringe,
              "hair cap moved through the outer strands");

        strands->Materials.push_back(std::make_shared<GpuMaterialData>());
        auto &floats = strands->Materials.front()->Floats;
        floats["IndependentHair"] = 1;
        strands->Slot = 0;
        for (int i = 0; i < 6; ++i)
            vertices[i].Position = {(i < 3 ? 1.f : -1.f) * (.38f + .083f * (i % 3)), .57f, .89f};
        rig.SetMesh(*strands, std::span(vertices).first(5));
        Check(!independent::HasFrontLocks(scene, {}, 1), "one side of the forehead lost its fringe");
        rig.SetMesh(*strands, std::span(vertices).first(6));
        Check(independent::HasFrontLocks(scene, {}, 1) && !independent::HasFrontLocks(scene, {}, 0),
              "full front locks gained a second fringe");
        auto original = strands->Mesh->VertexBytes;
        independent::FitDenseHair(scene, {}, 1, 1, {});
        Check(strands->Mesh->VertexBytes == original, "hair thickness changed unrelated strands");
        floats["_HairThickness"] = 1.f;
        independent::FitDenseHair(scene, {}, 1, 1, {});
        Check(strands->Mesh->Read(0, 0, 1) < .55f && strands->Mesh->Read(0, 0, 2) == .89f &&
                  strands->Mesh->Read(13, 0, 0) == vertices[0].Indices[0] &&
                  strands->Mesh->Read(12, 0, 0) == vertices[0].Weights[0],
              "thick hair lost its forehead contour or skin weights");
    }

    void CheckSlotEnvelopes(const independent::Rig &rig)
    {
        NativeCharacterScene scene;
        auto add = [&](std::string role, int slot, float side, float length, float depth)
        {
            auto r = std::make_shared<NativeSceneRenderer>();
            r->Role = std::move(role);
            r->Slot = slot;
            r->Mesh = std::make_shared<GpuMeshData>();
            std::array<independent::Vertex, 3> vertices{};
            vertices[0].Position = {side, 10 - length, -depth};
            vertices[1].Position = {side + .125f, 10, .5f};
            vertices[2].Position = {side, 10, 0};
            for (auto &v : vertices)
                v.Attach(0);
            rig.SetMesh(*r, vertices);
            r->Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
            r->Mesh->Submeshes = {{0, 3}};
            scene.Renderers.push_back(r);
            return r;
        };
        auto skirt = add("clothes", 1, -3, 6, 2);
        auto trim = add("clothes", 1, 4, 9, 3);
        auto shirt = add("clothes", 0, 6, 2, 2);
        auto lock = add("hair", 1, -9, 7, 6);
        add("clothes", 1, -12, 22, 8)->Enabled = false;
        add("clothes", 1, 10, 20, 9)->ShadowCasting = 3;
        add("clothes", 1, 0, 17, 5)->GlowLayer = std::make_shared<NativeGlowLayer>();
        independent::SlotEnvelopes group(scene);
        auto a = group.Get(*skirt), b = group.Get(*trim);
        Check(a.Valid && b.Valid && a.Low.x == -3 && a.Low.y == 1 && a.Low.z == -3 && a.High.x == 4.125f &&
                  b.Low.x == a.Low.x && b.High.x == a.High.x && b.High.y == 10 && b.High.z == .5f,
              "skirt layers lost their shared bind bounds or included shadow and emission copies");
        Check(group.Get(*shirt).Low.x == 6 && group.Get(*lock).Low.x == -9 &&
                  !group.Get(NativeSceneRenderer{}).Valid,
              "different roles and slots shared a bind envelope");
    }

    void CheckDrapeChains(const independent::Rig &rig)
    {
        using namespace sim;
        using namespace independent;
        auto child = [](Parameter &p, std::string name, double number = 0.) -> Parameter &
        {
            auto &q = p.Children.emplace_back();
            q.Name = std::move(name);
            q.Number = number;
            return q;
        };
        auto make = [&](double force = -.02, bool enabled = true, bool remote = false, bool exclude = false)
        {
            GpuPrefabData prefab;
            prefab.RootId = 1;
            for (int i = 1; i <= 6; ++i)
            {
                auto &node = prefab.Nodes.emplace_back();
                node.Id = i;
                node.ParentId = i == 5 ? 2 : i - 1;
                if (node.ParentId)
                    prefab.Nodes[node.ParentId - 1].Children.push_back(i);
            }
            auto &component = prefab.Components.emplace_back();
            component.PathId = 8101;
            component.ClassId = 114;
            auto &d = component.Data;
            auto &root = child(d, "m_Root");
            child(root, "m_FileID", remote);
            child(root, "m_PathID", 2);
            child(d, "m_Enabled", enabled);
            child(d, "m_Elasticity", .1);
            child(d, "m_Stiffness", .35);
            child(child(d, "m_Force"), "y", force);
            if (exclude)
            {
                auto &entry = child(child(child(d, "m_Exclusions"), "Array"), "data");
                child(entry, "m_PathID", 3);
            }
            auto &info = child(child(child(d, "boneInfo"), "Array"), "data");
            child(child(child(child(info, "dynamicBone"), "Array"), "data"), "m_PathID", 8101);
            return prefab;
        };
        auto prefab = make();
        Parameter settings;
        child(child(settings, "0"), "noShake", 1);
        Check(DrapeChains(prefab, settings).Empty(), "global fixed hair group still moved");
        child(child(settings, "1"), "noShake", 0);
        Check(DrapeChains(prefab, settings).Empty(), "disabled hair group was ignored");
        Check(DrapeChains(make(0.)).Empty() && DrapeChains(make(-.02, false)).Empty() &&
                  DrapeChains(make(-.02, true, true)).Empty() &&
                  DrapeChains(make(std::numeric_limits<double>::quiet_NaN())).Empty(),
              "disabled, external or invalid drape controls were accepted");
        NativeSceneRenderer r;
        r.Mesh = std::make_shared<GpuMeshData>();
        std::array<Vertex, 6> vertices{};
        for (int j = 0; j < int(vertices.size()); ++j)
        {
            vertices[j].Position = {float(j < 3 ? j : 2 - j), 8, 0};
            vertices[j].Normal = {0, 0, 1};
            vertices[j].Tangent = {1, 0, 0, 1};
            vertices[j].Attach(j);
            r.Source.Bones.push_back({{}, j == 5 ? 1 : 0, j == 5 ? 3 : j + 2});
        }
        rig.SetMesh(r, vertices);
        r.Source.NodeId = 7;
        r.Source.Mesh.PathId = 33;
        const auto original = r.Mesh->VertexBytes;
        auto &mesh = *r.Mesh;
        DrapeChains chains(prefab);
        auto binding = chains.Capture(r.Source, mesh);
        Check(binding.Weights.size() == 5, "external or local bone misidentified");
        chains.Include(binding, mesh);
        chains.Solve();
        auto d = chains.Offsets(binding, mesh);
        chains.Solve();
        Check(d.Indices.size() == 4 && d.Indices.front() == 1 && d.Indices.back() == 4 &&
                  d.Indices == chains.Offsets(binding, mesh).Indices && mesh.VertexBytes == original,
              "invalid root, branch, external influence or duplicate solve");
        std::array<Vector3, 6> p{};
        for (size_t j = 0; j < p.size(); ++j)
            p[j] = vertices[j].Position;
        for (size_t j = 0; j < d.Indices.size(); ++j)
            p[d.Indices[j]] += d.Positions[j];
        Check(p[1].y < p[0].y && p[2].y < p[1].y && p[4].y < p[3].y &&
                  std::abs(Length(p[1] - p[0]) - 1) < .00001f && std::abs(Length(p[2] - p[1]) - 1) < .00001f &&
                  std::abs(Length(p[3] - p[0]) - 1) < .00001f && std::abs(Length(p[4] - p[3]) - 1) < .00001f,
              "hanging links changed length or lost gravity direction");
        DrapeChains partial(make(-.02, true, false, true));
        auto subset = partial.Capture(r.Source, mesh);
        Check(subset.Weights.size() == 3, "exclusion did not stop at its subtree");
        auto baked = std::make_shared<NativeSceneRenderer>(r);
        baked->Mesh = std::make_shared<GpuMeshData>(mesh);
        auto retained = std::make_shared<NativeSceneRenderer>(r);
        retained->Mesh = std::make_shared<GpuMeshData>(mesh);
        auto project = [&](auto &target, bool keep)
        {
            DrapeBatch batch(prefab, {}, .325f, false);
            batch.Capture(r.Source, mesh);
            batch.Track(target);
            batch.Apply(keep, {});
        };
        project(baked, false);
        project(retained, true);
        Check(!baked->Mesh->BlendShapes.size() && baked->BlendWeights.empty() &&
                  retained->Mesh->BlendShapes.size() == 1 && retained->BlendWeights.size() == 1 &&
                  retained->Mesh->VertexBytes == original && baked->Mesh->VertexBytes != original,
              "drape control leaked into the preview or was omitted from the sweep");
        Check(DrapeBatch::Strength("accessory", 0, "N_Back") == 0 &&
                  DrapeBatch::Strength("accessory", 5, "N_Shoulder_R") > 0 &&
                  DrapeBatch::Strength("hair", 1, "") == 0 && DrapeBatch::Strength("clothes", 1, "") == 0,
              "drape solver keyed to a slot number or overridden fitting");
        const auto &frame = retained->Mesh->BlendShapes[0].Frames.at(0);
        float weight = retained->BlendWeights.front() / frame.Weight;
        for (size_t j = 0; j < frame.Indices.size(); ++j)
        {
            auto i = frame.Indices[j];
            auto point = vertices[i].Position + frame.Positions[j] * weight;
            auto &m = *baked->Mesh;
            auto actual = Vector3{m.Read(0, i, 0), m.Read(0, i, 1), m.Read(0, i, 2)};
            Check(Length(point - actual) < .00001f && m.Read(13, i, 0) == i && m.Read(12, i, 0) == 1,
                  "retained shape disagreed with independent positions or weights");
        }
    }

    void CheckLongSkirt(const independent::Rig &rig)
    {
        using namespace sim;
        NativeCharacterScene scene;
        const auto origin = rig.Rest.at(0);
        auto make = [&](int slot, float length, float side)
        {
            auto r = std::make_shared<NativeSceneRenderer>();
            r->Mesh = std::make_shared<GpuMeshData>();
            r->Role = "clothes";
            r->Slot = slot;
            std::array<independent::Vertex, 5> points{};
            points[0].Position = origin + Vector3{side, -length, -2.4f};
            points[1].Position = origin + Vector3{0, -length, 2.1f};
            points[2].Position = origin + Vector3{0, 2.8f, 0};
            points[3].Position = origin + Vector3{side, -length, -1.7f};
            points[4].Position = origin;
            for (auto &v : points)
            {
                v.Normal = {0, 0, 1};
                v.Tangent = {1, 0, 0, 1};
                v.Attach(0);
            }
            points[3].Attach(8);
            rig.SetMesh(*r, points);
            r->Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
            r->Mesh->Submeshes = {{0, 3}};
            scene.Renderers.push_back(r);
            return r;
        };
        auto fabric = make(1, 8, -3), border = make(1, 8, 3);
        auto overlay = make(1, 8, 3);
        overlay->GlowLayer = std::make_shared<NativeGlowLayer>();
        auto lining = std::make_shared<NativeSceneRenderer>(*fabric);
        scene.Renderers.push_back(lining);
        auto shirt = make(0, 8, -4);
        auto original = shirt->Mesh->VertexBytes;
        independent::FitLongSkirt(rig, scene, {});
        auto &m = *fabric->Mesh;
        Check(std::abs(m.Read(0, 0, 0) - origin.x + 3.21f) < .0001f &&
                  std::abs(m.Read(0, 1, 0) - origin.x + .13f) < .0001f &&
                  std::abs(m.Read(0, 1, 2) - origin.z - 2.218f) < .0001f &&
                  m.Read(0, 4, 1) == origin.y && m.Read(0, 3, 0) == origin.x - 3 &&
                  m.Read(13, 3, 0) == 8 && m.Read(12, 3, 0) == 1,
              "skirt fit doubled a shared mesh, moved the waist or changed leg skinning");
        Check(border->Mesh->VertexBytes == overlay->Mesh->VertexBytes && shirt->Mesh->VertexBytes == original,
              "skirt fit separated glow and trim or moved the top");
        Vector3 normal{m.Read(1, 1, 0), m.Read(1, 1, 1), m.Read(1, 1, 2)};
        Vector3 tangent{m.Read(2, 1, 0), m.Read(2, 1, 1), m.Read(2, 1, 2)};
        Check(std::abs(Length(normal) - 1) < .001f && std::abs(Length(tangent) - 1) < .001f &&
                  std::abs(Dot(normal, tangent)) < .001f, "skirt tangent frame was damaged");
        scene.Renderers.clear();
        auto shortSkirt = make(1, 1.5f, -4);
        make(1, 9, 6)->Enabled = false;
        make(1, 8, 4)->ShadowCasting = 3;
        original = shortSkirt->Mesh->VertexBytes;
        independent::FitLongSkirt(rig, scene, {});
        Check(shortSkirt->Mesh->VertexBytes == original, "hidden or shadow meshes lengthened a short skirt");

        scene.Definition = std::make_shared<CharacterDefinition>();
        auto &body = scene.Definition->Body.Children.emplace_back();
        body.Name = "shapeValueBody";
        body.Children.resize(24);
        auto hem = [&](float level, float size)
        {
            scene.Renderers.clear();
            body.Children[18].Number = level;
            body.Children[23].Number = size;
            auto cloth = make(1, 8, 4);
            auto trim = make(1, 8, -4);
            auto glow = make(1, 8, 4);
            glow->GlowLayer = std::make_shared<NativeGlowLayer>();
            auto &mesh = *cloth->Mesh;
            auto &frame = mesh.BlendShapes.emplace_back().Frames.emplace_back();
            frame.Indices = {1};
            frame.Positions = {{4, 0, -4.5f}};
            independent::FitLongSkirt(rig, scene, {});
            Check(glow->Mesh->VertexBytes == mesh.VertexBytes && mesh.Read(0, 3, 0) == origin.x + 4 &&
                      mesh.Read(0, 4, 1) == origin.y && mesh.Read(0, 3, 1) == origin.y - 8,
                  "waist response broke the lining, leg anchor or waistband");
            Vector3 end{mesh.Read(0, 0, 0), mesh.Read(0, 0, 1), mesh.Read(0, 0, 2)};
            Vector3 start{mesh.Read(0, 1, 0), mesh.Read(0, 1, 1), mesh.Read(0, 1, 2)};
            Check(Length(start + frame.Positions[0] - end) < .0001f &&
                      std::abs(end.x + trim->Mesh->Read(0, 0, 0) - 2 * origin.x) < .0001f,
                  "skirt morph or mirrored trim drifted at the hem");
            return end;
        };
        auto neutral = hem(.5f, .5f), lower = hem(-.65f, .5f), fuller = hem(.5f, 1.54f);
        Check(lower.x < neutral.x && lower.y < neutral.y && fuller.x > neutral.x && fuller.y > neutral.y &&
                  fuller.z > neutral.z && Length(hem(-5, 6) - hem(-1, 2)) < .00001f,
              "skirt ignored the waist and hip sliders or did not limit extreme inputs");
    }

    void CheckLayeredClothes(const independent::Rig &rig)
    {
        // 两层面料都比常用碰撞间隔更接近体表，拟合后仍应看得见外圈的腰带。
        NativeCharacterScene scene;
        auto r = std::make_shared<NativeSceneRenderer>();
        r->Mesh = std::make_shared<GpuMeshData>();
        r->Part = std::make_shared<CharacterPart>();
        r->Role = "clothes";
        r->Slot = 1;
        std::vector<Vector3> body{{0, 8, 1}, {.4f, 8, 1}, {0, 8.4f, 1}};
        std::array<independent::Vertex, 6> vertices{};
        for (int i = 0; i < 6; ++i)
        {
            vertices[i].Position = body[i % 3];
            vertices[i].Position.z += i < 3 ? -.01f : .04f;
            vertices[i].Normal = {0, 0, 1};
            vertices[i].Attach(0);
        }
        rig.SetMesh(*r, vertices);
        r->Mesh->IndexSize = 2;
        r->Mesh->IndexBytes = {0, 0, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0};
        r->Mesh->Submeshes = {{0, 6}};
        scene.Renderers.push_back(r);
        const independent::Corner corners[]{{0, {}}, {1, {}}, {2, {}}};
        const unsigned indices[]{0, 1, 2};
        std::vector<int> hidden(body.size(), -1);
        independent::FitClothes(rig, scene, body, corners, indices, hidden, {});
        for (int i = 0; i < 3; ++i)
        {
            float cloth = r->Mesh->Read(0, i, 2), belt = r->Mesh->Read(0, i + 3, 2);
            Check(cloth > 1.02f && belt > cloth + .012f, "fitting flattened overlapping layers");
        }
    }

    void CheckGarmentSeam(const independent::Rig &rig)
    {
        NativeCharacterScene scene;
        auto r = std::make_shared<NativeSceneRenderer>();
        r->Mesh = std::make_shared<GpuMeshData>();
        r->Part = std::make_shared<CharacterPart>();
        r->Role = "clothes";
        r->Slot = 1;
        std::vector<Vector3> body{{0, 8, 1}, {.8f, 8, 1}, {0, 8.8f, 1}};
        const independent::Corner corners[]{{0, {}}, {1, {}}, {2, {}}};
        const unsigned indices[]{0, 1, 2};
        std::vector<int> hidden(body.size(), -1);
        std::array<independent::Vertex, 6> fabric{};
        fabric[0].Position = fabric[3].Position = {.20f, 8.25f, 1.f};
        fabric[1].Position = {.12f, 8.25f, .89f};
        fabric[2].Position = {.12f, 8.19f, .89f};
        fabric[4].Position = {.28f, 8.25f, 1.16f};
        fabric[5].Position = {.28f, 8.31f, 1.16f};
        fabric[3].UV.x = 1.f;
        rig.SetMesh(*r, fabric);
        r->Mesh->IndexSize = 2;
        r->Mesh->IndexBytes = {0, 0, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0};
        r->Mesh->Submeshes = {{0, 3}, {3, 3}};
        scene.Renderers.push_back(r);
        independent::FitClothes(rig, scene, body, corners, indices, hidden, {});
        Check(r->Mesh->Read(0, 0, 2) > 1.f && r->Mesh->Read(0, 0, 2) == r->Mesh->Read(0, 3, 2) &&
                  r->Mesh->Read(4, 0, 0) == 0.f && r->Mesh->Read(4, 3, 0) == 1.f,
              "garment projection opened a UV seam or welded its texture coordinates");
    }

    void CheckWaistBinding(independent::Rig rig)
    {
        NativeCharacterScene scene;
        auto panel = std::make_shared<NativeSceneRenderer>();
        panel->Mesh = std::make_shared<GpuMeshData>();
        panel->Part = std::make_shared<CharacterPart>();
        panel->Role = "clothes";
        panel->Slot = 0;
        const float y = rig.Rest[0].y + 1.5f;
        std::vector<Vector3> body{{.3f, y, -.5f}, {.3f, y + .4f, -.5f}, {.7f, y, -.5f}};
        const independent::Corner corners[]{{0, {}}, {1, {}}, {2, {}}};
        const unsigned indices[]{0, 1, 2};
        std::vector<int> hidden(body.size(), -1);
        rig.Weights.assign(body.size(), independent::Skin{{0, 1, 0, 0}, {.44f, .56f, 0, 0}});
        std::array<independent::Vertex, 4> fabric{};
        for (auto &v : fabric)
        {
            v.Position = {.4f, y + .15f, -.551f};
            v.Normal = {0, 0, -1};
            v.Attach(1);
        }
        fabric[1].Position = {.5f, y + .2f, -.551f};
        fabric[2].Attach(independent::Rig::LeftArm + 1);
        fabric[3].Position.z = -1.1f;
        rig.SetMesh(*panel, fabric);
        scene.Renderers.push_back(panel);
        independent::FitClothes(rig, scene, body, corners, indices, hidden, {});
        auto &mesh = *panel->Mesh;
        for (int i = 0; i < 2; ++i)
        {
            Check(mesh.Read(13, i, 0) == 0 && mesh.Read(13, i, 1) == 1 &&
                      std::abs(mesh.Read(12, i, 0) - .44f) < .02f && std::abs(mesh.Read(12, i, 1) - .56f) < .02f,
                  "close waist panel did not follow the hips and spine together");
            float sum = 0;
            for (int j = 0; j < 4; ++j)
            {
                float weight = mesh.Read(12, i, j);
                Check(weight >= 0, "waist interpolation produced a negative weight");
                sum += weight;
            }
            Check(std::abs(1 - sum) < .00001f, "waist skinning lost weight");
        }
        Check(mesh.Read(13, 2, 0) == independent::Rig::LeftArm + 1 && mesh.Read(12, 2, 0) == 1 &&
                  mesh.Read(13, 3, 0) == 1 && mesh.Read(12, 3, 0) == 1,
              "waist fitting rebound the hanging fabric or a forearm");
    }

    void CheckBackPanel(const independent::Rig &rig)
    {
        // 腰封两端都离身体很远，只有长边中点穿进背部。
        NativeCharacterScene scene;
        auto panel = std::make_shared<NativeSceneRenderer>();
        panel->Mesh = std::make_shared<GpuMeshData>();
        panel->Part = std::make_shared<CharacterPart>();
        panel->Role = "clothes";
        panel->Slot = 1;
        const float y = rig.Rest[0].y + 1.7f;
        std::vector<Vector3> body{{-.1f, y - .1f, -.5f}, {0, y + .11f, -.5f}, {.1f, y - .1f, -.5f}};
        const independent::Corner corners[]{{0, {}}, {1, {}}, {2, {}}};
        const unsigned indices[]{0, 1, 2};
        std::vector<int> hidden(body.size(), -1);
        std::array<independent::Vertex, 3> vertices{};
        vertices[0].Position = {-.53f, y, -.47f};
        vertices[1].Position = {.53f, y, -.47f};
        vertices[2].Position = {0, y + .62f, -.47f};
        for (auto &v : vertices)
        {
            v.Normal = {0, 0, -1};
            v.Attach(0);
        }
        rig.SetMesh(*panel, vertices);
        panel->Mesh->IndexSize = 2;
        panel->Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
        panel->Mesh->Submeshes = {{0, 3}};
        scene.Renderers.push_back(panel);
        independent::FitClothes(rig, scene, body, corners, indices, hidden, {});
        Check(panel->Mesh->Read(0, 0, 2) < -.51f && panel->Mesh->Read(0, 1, 2) < -.51f,
              "sparse waistband edge cuts through the back");
    }

    void CheckUpperCollar(const independent::Rig &rig)
    {
        // 脖颈上段的索引属于头部。衣领贴近后颈，颌下的垂坠饰片不应跟着抬起。
        NativeCharacterScene scene;
        auto panel = std::make_shared<NativeSceneRenderer>();
        panel->Mesh = std::make_shared<GpuMeshData>();
        panel->Part = std::make_shared<CharacterPart>();
        panel->Role = "clothes";
        panel->Slot = 0;
        std::vector<Vector3> body;
        std::array<independent::Vertex, 6> fabric{};
        auto neck = rig.Rest.at(3);
        for (int j = 0; j < 2; ++j)
        {
            float z = neck.z + (j ? .94f : -.07f);
            float y = neck.y + .43f;
            body.insert(body.end(), {{-.19f, y - .12f, z}, {0, y + .19f, z}, {.19f, y - .12f, z}});
            for (int k = 3 * j; k < 3 * j + 3; ++k)
            {
                fabric[k].Position = body[k];
                fabric[k].Position.z += .025f;
                fabric[k].Normal = {0, 0, -1};
                fabric[k].Attach(3);
            }
        }
        rig.SetMesh(*panel, fabric);
        panel->Mesh->IndexSize = 2;
        panel->Mesh->IndexBytes = {0, 0, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0};
        panel->Mesh->Submeshes = {{0, 6}};
        scene.Renderers.push_back(panel);
        const independent::Corner corners[]{{0, {}}, {1, {}}, {2, {}}, {3, {}}, {4, {}}, {5, {}}};
        const unsigned indices[]{0, 1, 2, 3, 4, 5};
        std::vector<int> hidden(body.size(), -1);
        independent::FitClothes(rig, scene, body, {}, {}, hidden, {}, {corners, indices});
        for (int i = 0; i < 3; ++i)
        {
            Check(panel->Mesh->Read(0, i, 2) < body[i].z - .02f, "high collar cuts through upper neck");
            Check(panel->Mesh->Read(0, 3 + i, 2) == fabric[3 + i].Position.z, "jaw pulled the neckline");
        }
    }

    void CheckHeels(const independent::Rig &rig)
    {
        NativeCharacterScene scene;
        auto add = [&](int slot, float floor)
        {
            auto r = std::make_shared<NativeSceneRenderer>();
            r->Mesh = std::make_shared<GpuMeshData>();
            r->Part = std::make_shared<CharacterPart>();
            r->Role = "clothes";
            r->Slot = slot;
            std::array<independent::Vertex, 3> vertices{};
            vertices[0].Position = {rig.Rest[10].x, floor, 1.84f};
            vertices[1].Position = {rig.Rest[16].x, floor, 1.84f};
            vertices[2].Position = {1, slot == 7 ? .73f : 6.f, 1.06f};
            for (auto &v : vertices)
                v.Attach(0);
            rig.SetMesh(*r, vertices);
            r->Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
            r->Mesh->Submeshes = {{0, 3}};
            scene.Renderers.push_back(r);
            return r->Mesh;
        };
        auto shoes = add(7, -.51f), socks = add(6, .18f);
        std::vector<Vector3> body{{rig.Rest[10].x, .18f, 1.84f}, {rig.Rest[16].x, .18f, 1.84f}};
        std::vector<int> hidden(body.size(), -1);
        independent::FitClothes(rig, scene, body, {}, {}, hidden, {});
        Check(socks->Read(0, 2, 1) == 6.f && socks->Read(0, 2, 2) == 1.06f, "heel changed upper leg");
        for (int i = 0; i < 2; ++i)
            Check(socks->Read(0, i, 2) > body[i].z && socks->Read(0, i, 1) > shoes->Read(0, i, 1) &&
                      socks->Read(0, i, 0) * body[i].x > 0,
                  "hosiery lost heel alignment");
        // 高于靴口的三角形裁到同一平面。关闭鞋子后可以用内层补全原来的三角形。
        auto &shape = socks->BlendShapes.emplace_back();
        shape.Name = "Barefoot";
        auto &bare = shape.Frames.emplace_back();
        bare.Weight = 100;
        bare.Indices = {1, 0};
        for (auto i : bare.Indices)
            bare.Positions.push_back({0, (6.f - socks->Read(0, i, 1)) * .1f, 0});
        bare.Normals.resize(2);
        bare.Tangents.resize(2);
        bool full = false;
        auto lining = independent::SeparateBootLining(*socks, 2.055f, full);
        Check(lining && !full && socks->VertexCount == 5 && socks->Submeshes[0].IndexCount == 3 &&
                  lining->Submeshes[0].IndexCount == 6,
              "incorrect split at boot cuff");
        for (int j = 0; j < 2; ++j)
        {
            auto &piece = j ? *socks : *lining;
            auto &frame = piece.BlendShapes.at(0).Frames.at(0);
            Check(frame.Indices.size() == 4 && frame.Indices[2] == 3 && frame.Indices[3] == 4 &&
                      std::abs(frame.Positions[2].y - .4f) < .0001f && std::abs(frame.Positions[3].y - .4f) < .0001f,
                  "boot cut lost sparse foot offsets");
            for (int k = 0; k < piece.Submeshes[0].IndexCount; ++k)
            {
                auto idx = piece.Index(k);
                Check((piece.Read(0, idx, 1) - 2.f) * (j ? 1 : -1) >= -.0001f, "boot lining crosses the cuff");
                Check(piece.Read(12, idx, 0) == 1, "boot boundary lost skin weights");
            }
        }
    }

    void CheckBootCuffs(const independent::Rig &rig)
    {
        // Two opaque ankle straps on opposite sides must not add up to a closed boot.
        // Each leg also has a complete shaft with its own alpha map.
        NativeCharacterScene scene;
        auto add = [&](int side, int first, int sectors, uint8_t alpha)
        {
            auto r = std::make_shared<NativeSceneRenderer>();
            r->Role = "clothes";
            r->Slot = 7;
            r->Part = std::make_shared<CharacterPart>();
            r->Mesh = std::make_shared<GpuMeshData>();
            auto fabric = std::make_shared<GpuTextureData>();
            fabric->Width = fabric->Height = 1;
            fabric->Bytes = {255, 255, 255, alpha};
            r->Diffuse = fabric;
            std::vector<independent::Vertex> vertices;
            auto ankle = rig.Rest[side ? 16 : 10];
            for (int i = first; i <= first + sectors; ++i)
            {
                float a = (i + .5f) * std::numbers::pi_v<float> / 8.f;
                for (float y : {.22f, 2.47f})
                {
                    auto &v = vertices.emplace_back();
                    v.Position = {ankle.x + .45f * std::cos(a), y, ankle.z + .45f * std::sin(a)};
                    v.Attach(0);
                }
            }
            rig.SetMesh(*r, vertices);
            auto &mesh = *r->Mesh;
            for (int i = 0; i < sectors; ++i)
                for (int k : {0, 1, 2, 2, 1, 3})
                {
                    mesh.IndexBytes.push_back(uint8_t(i * 2 + k));
                    mesh.IndexBytes.push_back(0);
                }
            mesh.Submeshes = {{0, sectors * 6}};
            scene.Renderers.push_back(r);
        };
        add(0, 0, 8, 255);
        add(1, 8, 8, 255);
        add(0, 0, 16, 6);
        auto cuff = independent::BootCuffs(scene, rig, {});
        Check(!cuff[0] && !cuff[1], "open straps or sheer fabric hid the calves");
        add(1, 0, 8, 255);
        cuff = independent::BootCuffs(scene, rig, {});
        Check(!cuff[0] && std::abs(cuff[1] - 2.47f) < .09f, "multi-part boot did not cover just one calf");
    }

    void CheckFootwear(const independent::Rig &rig)
    {
        for (int scenario : {0, 1, 2, 3})
        {
            float rise = scenario == 1 || scenario == 2 ? .55f : 0.f;
            NativeCharacterScene scene;
            scene.Definition = std::make_shared<CharacterDefinition>();
            scene.Definition->Heels.Height = scenario == 2 ? 0.f : rise;
            auto shoes = std::make_shared<NativeSceneRenderer>();
            if (scenario == 2)
            {
                shoes->FittedSole = true;
                auto &arch = scene.Definition->Heels.Bones.emplace_back();
                arch.Name = "cf_J_Foot02_L";
                arch.Roll.x = 27.f;
            }
            scene.Renderers.push_back(shoes);
            shoes->Role = "clothes";
            shoes->Slot = 7;
            shoes->Part = std::make_shared<CharacterPart>();
            shoes->Mesh = std::make_shared<GpuMeshData>();
            std::vector<independent::Vertex> vertices;
            auto x = rig.Rest[10].x - .105f;
            auto bed = [&](float axis, float y)
            {
                for (float z : {.25f, 1.48f})
                    for (float dx : {-.30f, .30f})
                    {
                        auto &v = vertices.emplace_back();
                        v.Position = {axis + dx, y, z};
                        v.Attach(0);
                    }
            };
            bed(x, .27f - rise);
            if (scenario == 3)
                for (auto &v : vertices)
                    v.Position.x = x + .015f * std::copysign(1.f, v.Position.x - x);
            bed(-x, .27f - rise);
            bed(-x, .62f - rise);
            if (scenario == 2)
            {
                // 厚鞋床两侧的上表面等高。封闭鞋头从中间到两侧明显弯曲。
                vertices[8].Position.y += .13f;
                vertices[10].Position.y += .13f;
            }
            // 一侧是脚链或露趾鞋，另一侧鞋尖封闭。用同一个网格验证不会合并左右脚的样本。
            vertices.emplace_back().Position = {x, 1.70f, .2f};
            vertices.emplace_back().Position = {x, .04f - rise, .39f};
            vertices.emplace_back().Position = {-x, .04f - rise, .03f};
            for (auto &v : vertices)
                v.Attach(0);
            rig.SetMesh(*shoes, vertices);
            auto &mesh = *shoes->Mesh;
            for (int base : {0, 4, 8})
                for (int k : {0, 1, 2, 2, 1, 3})
                {
                    mesh.IndexBytes.push_back(uint8_t(base + k));
                    mesh.IndexBytes.push_back(0);
                }
            mesh.Submeshes = {{0, 18}};
            auto socks = std::make_shared<NativeSceneRenderer>();
            socks->Role = "clothes";
            socks->Slot = 6;
            socks->Part = std::make_shared<CharacterPart>();
            socks->Mesh = std::make_shared<GpuMeshData>();
            if (scenario == 1)
            {
                // 一侧为平足长袜，另一侧已经按鞋跟倾斜。脱鞋时只撤销新增的袜尖形变。
                std::vector<independent::Vertex> fabric;
                for (float side : {1.f, -1.f})
                    for (float z : {1.13f, 1.7f})
                        for (float dx : {-.17f, .17f})
                        {
                            auto &v = fabric.emplace_back();
                            v.Position = {side * x + dx, side > 0 ? .084f : -.35f, z};
                            v.Normal = {0, 1, 0};
                            v.Tangent = {1, 0, 0, 1};
                            v.Attach(side > 0 ? 10 : 16);
                        }
                rig.SetMesh(*socks, fabric);
                socks->Mesh->IndexBytes.assign(mesh.IndexBytes.begin(), mesh.IndexBytes.begin() + 24);
                socks->Mesh->Submeshes = {{0, 12}};
                scene.Renderers.push_back(socks);
            }
            std::vector<Vector3> body{{x, .12f, 1.68f}, {-x, .12f, 1.68f}, {x, 3.f, .12f}};
            std::vector<int> hidden(body.size(), -1);
            independent::FitClothes(rig, scene, body, {}, {}, hidden, {});
            Check(hidden[0] == -1 && hidden[2] == -1 && body[2].y == 3.f, "open shoe removed foot or changed leg");
            if (rise > 0)
            {
                Check(body[0].z < 1.48f && body[0].y < -.12f && hidden[1] == 7,
                      "open and closed toe boxes did not fit independently");
                if (scenario == 1)
                {
                    Check(mesh.Read(0, 13, 2) < .11f && std::abs(mesh.Read(0, 14, 2) - .03f) < .001f,
                          "misaligned thin heel or shifted normal heel");
                    auto &sock = *socks->Mesh;
                    sock.Validate();
                    Check(sock.Read(0, 3, 1) < -.19f && sock.Read(0, 3, 2) < 1.48f &&
                              std::abs(sock.Read(0, 7, 1) + .35f) < .001f,
                          "flat sock missed the shoe bed or an already fitted tip moved twice");
                    Check(sock.BlendShapes.size() == 1 && sock.BlendShapes.front().Name == "Barefoot" &&
                              socks->BlendWeights == std::vector<float>{0},
                          "shoe visibility cannot restore the stocking");
                    auto &flat = sock.BlendShapes.front().Frames.front();
                    Check(flat.Indices.size() == 4 && flat.Indices[3] == 3 &&
                              std::abs(sock.Read(0, 3, 1) + flat.Positions[3].y - .084f) < .001f &&
                              std::abs(sock.Read(0, 3, 2) + flat.Positions[3].z - 1.7f) < .001f,
                          "removing shoes lost the original stocking position");
                }
            }
            else
                Check(body[0].z == 1.68f && body[0].y == .12f && hidden[1] == 7,
                      "flat ankle ornament removed the toes or exposed a closed shoe");
        }
    }

    void CheckShoePose(const independent::Rig &rig)
    {
        using namespace sim;
        GpuPrefabData shoe;
        shoe.RootId = 1;
        HeelDefinition heel;
        heel.Height = .6f;
        for (std::string name : {"shoe", "cf_J_Foot01_L", "cf_J_Foot02_L", "cf_J_Toes01_L"})
        {
            auto &node = shoe.Nodes.emplace_back();
            node.Id = int64_t(shoe.Nodes.size());
            node.ParentId = node.Id - 1;
            node.Name = name;
            node.Active = true;
            if (node.Id > 1)
            {
                auto &joint = heel.Bones.emplace_back();
                joint.Name = name;
                joint.Roll.x = node.Id == 3 ? 35.f : node.Id == 4 ? -35.f : 0.f;
            }
        }
        Parameter empty;
        shoe.Nodes[2].Position = {0, -.50f, 0};
        shoe.Nodes[3].Position = {0, -.15f, 1.1f};
        independent::Wearable wearable(shoe, rig, "clothes", 7, empty, empty);
        auto fit = [&](float angle, bool complete, bool ornament = false)
        {
            NativeSceneRenderer r;
            r.Mesh = std::make_shared<GpuMeshData>();
            r.Source.NodeId = 1;
            std::array<independent::Vertex, 3> tri{};
            Vector3 pivot{-.88f, .46f, -.412f};
            auto q = AngleAxisDegrees(angle, {1, 0, 0});
            for (int i = 0; i < 3; ++i)
            {
                tri[i].Position = pivot + Rotate(q, {i == 1 ? .15f : -.15f, -.23f, i == 2 ? 1.08f : .49f});
                tri[i].Normal = Rotate(q, {0, 1, 0});
                tri[i].Attach(ornament ? 0 : 1);
            }
            rig.SetMesh(r, tri);
            auto &shoeMesh = *r.Mesh;
            shoeMesh.BindPoses.clear();
            for (int j = ornament ? 1 : 0; j < (complete ? 3 : 2); ++j)
            {
                auto m = IdentityMatrix();
                if (j == 1)
                {
                    auto axis = Rotate(q, {0, 1, 0});
                    m._22 = m._33 = axis.y;
                    m._23 = axis.z;
                    m._32 = -axis.z;
                }
                auto point = j == 2 ? pivot + Rotate(q, {0, -.15f, 1.1f}) : pivot;
                m._41 = point.x;
                m._42 = j == 0 ? .96f : point.y;
                m._43 = point.z;
                shoeMesh.BindPoses.push_back(InverseMatrix(m));
                r.Source.Bones.emplace_back().PathId = 2 + j;
            }
            shoeMesh.IndexBytes = {0, 0, 1, 0, 2, 0};
            shoeMesh.Submeshes = {{0, 3}};
            wearable.Fit(r, nullptr, &heel);
            Check(r.FittedSole == complete, "incomplete shoe pose treated as fully bound");
            return r.Mesh;
        };
        auto flat = fit(0, true), tilted = fit(35, true), partial = fit(0, false);
        auto jewel = fit(0, true, true);
        Check(std::abs(jewel->Read(0, 2, 1) - flat->Read(0, 2, 1)) < .0001f,
              "instep ornament did not follow the parent binding");
        Check(flat->Read(0, 2, 1) + .38f < partial->Read(0, 2, 1), "shoe did not follow the arch rotation");
        for (int i = 0; i < 3; ++i)
            for (int channel : {0, 1})
                for (int j = 0; j < 3; ++j)
                    Check(std::abs(flat->Read(channel, i, j) - tilted->Read(channel, i, j)) < .0001f,
                          "pre-rotated shoe was tilted twice");
    }

    void CheckGloveCoverage(independent::Rig rig)
    {
        using namespace sim;
        using independent::PalmFrame;
        Check(!PalmFrame::FromKnuckles({}, {}, 1).Length, "missing knuckles caused invalid glove alignment");
        for (float side : {1.f, -1.f})
        {
            auto palm = PalmFrame::FromKnuckles({side * .85f, -.02f, .21f}, {side * .81f, -.07f, -.24f}, side);
            Vector3 local{.73f, .12f, .16f};
            Check(palm.Length > .8f && palm.Width > .44f && palm.Back.y > .9f && palm.Across.z > .9f &&
                      Length(palm.Local(palm.Model(local)) - local) < .00001f,
                  "left and right glove frames should preserve palm orientation");
        }
        NativeCharacterScene scene;
        auto glove = std::make_shared<NativeSceneRenderer>();
        glove->Part = std::make_shared<CharacterPart>();
        glove->Role = "clothes";
        glove->Slot = 4;
        glove->Mesh = std::make_shared<GpuMeshData>();
        scene.Renderers.push_back(glove);
        const auto axis = Unit({.38f, -.71f, .61f});
        const auto across = Unit(Cross(axis, {0, 0, 1}));
        const auto up = Unit(Cross(axis, across));
        auto tip = rig.Rest[7] + axis * 1.35f;
        std::vector<Vector3> points{tip, rig.Rest[13] + Vector3{-.5f, -1, .8f}};
        rig.Weights.assign(2, {});
        for (int i = 0; i < 2; ++i)
        {
            rig.Weights[i].Bone[0] = i ? 13 : 7;
            rig.Weights[i].Weight[0] = 1;
        }
        std::vector<independent::Vertex> verts;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 12; ++j)
            {
                auto &vertex = verts.emplace_back();
                auto a = j * std::numbers::pi_v<float> / 6;
                vertex.Position = tip - axis * (.05f + i * .27f) + across * (.31f * std::cos(a)) +
                                  up * (.14f * std::sin(a));
                vertex.Attach(7);
                if (i)
                    for (int delta : {-12, 0, -11, -11, 0, 1})
                    {
                        int index = 12 * (delta < 0 ? i - 1 : i) + (j + 12 + delta) % 12;
                        glove->Mesh->IndexBytes.push_back(uint8_t(index));
                        glove->Mesh->IndexBytes.push_back(0);
                    }
            }
        rig.SetMesh(*glove, verts);
        glove->Mesh->IndexSize = 2;
        glove->Mesh->Submeshes = {{0, 216}};
        auto fit = [&]()
        {
            std::vector<int> hidden(2, -1);
            independent::FitClothes(rig, scene, points, {}, {}, hidden, {});
            return hidden;
        };
        Check(fit() == std::vector<int>{4, -1}, "full glove coverage did not respect hand side");
        points[0] = tip + across * .57f;
        Check(fit()[0] == -1, "wide glove with an exposed fingertip hid the hand");
        points[0] = tip;
        auto mask = std::make_shared<GpuTextureData>();
        mask->Width = mask->Height = 1;
        mask->Bytes = {255, 255, 255, 0};
        glove->Diffuse = mask;
        Check(fit()[0] == -1, "transparent glove hides fingers");
        mask->Bytes.back() = 255;
        glove->Mesh->Submeshes = {{72, 144}};
        Check(fit()[0] == -1, "unreferenced fingertips covered the hand inside a fingerless glove");
    }

    void CheckGarmentInsets(const independent::Rig &rig)
    {
        auto covered = [&](bool inset, bool shared, bool collar = false)
        {
            NativeCharacterScene scene;
            for (int slot : {0, 2})
            {
                auto r = std::make_shared<NativeSceneRenderer>();
                r->Role = "clothes";
                r->Slot = slot;
                r->Part = std::make_shared<CharacterPart>();
                r->Part->Prefab.Bundle = shared || !slot ? "dress" : "lining";
                r->Mesh = std::make_shared<GpuMeshData>();
                std::vector<independent::Vertex> vertices;
                float size = slot ? .7f : 1.15f;
                for (auto p : {Vector3{-1, -1, 1}, Vector3{1, 0, -1}, Vector3{0, 1, 1}})
                {
                    auto &v = vertices.emplace_back();
                    float height = rig.Rest.at(independent::Rig::LeftArm).y - (collar ? .42f : 2.f);
                    v.Position = {p.x * size, height + p.y * size, inset && slot ? .86f : p.z * size};
                    v.Attach(2);
                }
                rig.SetMesh(*r, vertices);
                r->Mesh->IndexSize = 2;
                r->Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
                r->Mesh->Submeshes = {{0, 3}};
                scene.Renderers.push_back(r);
            }
            std::vector<Vector3> body;
            std::vector<int> hidden;
            independent::FitClothes(rig, scene, body, {}, {}, hidden, {});
            return scene.Renderers.back()->Part->CoveredBySlot;
        };
        Check(covered(true, true) == -1, "inset on the front of the same garment was hidden");
        Check(covered(false, true, true) == -1 && covered(false, false, true) == 0,
              "a wrapped shoulder insert must stay visible only with its matching coat");
        Check(covered(false, true) == 0 && covered(true, false) == 0, "unrelated layers protrude through outerwear");
    }

    void CheckIndependentProportions(const independent::Rig &rig)
    {
        using namespace sim;
        NativeCharacterScene scene;
        auto renderer = std::make_shared<NativeSceneRenderer>();
        renderer->Role = "clothes";
        renderer->Mesh = std::make_shared<GpuMeshData>();
        std::array<independent::Vertex, 5> samples{};
        for (auto &v : samples)
        {
            v.Position = rig.Rest.at(3) + Vector3{.23f, .36f, .25f};
            v.Normal = Unit({1, 0, 1});
            auto t = Unit({1, 0, -1});
            v.Tangent = {t.x, t.y, t.z, -1};
            v.Attach(3);
        }
        samples[1].Attach(independent::Rig::Head);
        samples[2].Indices[1] = independent::Rig::Head;
        samples[2].Weights[0] = .75f;
        samples[2].Weights[1] = .25f;
        samples[3].Position = samples[0].Position + Vector3{.1f, .2f, .3f};
        samples[4].Position = rig.Rest.at(3);
        rig.SetMesh(*renderer, samples);
        auto &m = *renderer->Mesh;
        auto &frame = m.BlendShapes.emplace_back().Frames.emplace_back();
        frame.Indices = {0};
        frame.Positions = {{.1f, .2f, .3f}};
        scene.Renderers = {renderer, std::make_shared<NativeSceneRenderer>(*renderer)};
        independent::FitBodyProportions(rig, scene, {});
        auto at = [&](int attribute, int index)
        {
            return Vector3{m.Read(attribute, index, 0), m.Read(attribute, index, 1), m.Read(attribute, index, 2)};
        };
        auto coincident = [](Vector3 a, Vector3 b) { return LengthSquared(a - b) < 1e-9f; };
        Check(coincident(at(0, 4), samples[4].Position) && coincident(at(0, 1), samples[1].Position) &&
                  !coincident(at(0, 0), samples[0].Position),
              "proportion fitting moved a joint or an unrelated vertex");
        Check(coincident(at(0, 2), at(0, 0) * .75f + at(0, 1) * .25f),
              "proportions ignored partial weights or changed a shared mesh twice");
        Check(coincident(at(0, 0) + frame.Positions[0], at(0, 3)), "proportions did not preserve morph endpoints");
        Check(std::abs(Dot(at(1, 0), at(2, 0))) < .00001f && m.Read(2, 0, 3) == -1,
              "non-uniform fitting damaged the tangent frame");

        auto adjustLeg = [&](float slider)
        {
            auto &shape = scene.Definition->Body.Children.front();
            shape.Children[18].Number = slider;
            samples[0].Position = rig.Rest.at(9) + Vector3{.08f, .08f, -.13f};
            samples[0].Attach(9);
            samples[3] = samples[0];
            samples[3].Position += Vector3{.1f, .2f, .3f};
            frame.Positions[0] = {.1f, .2f, .3f};
            rig.SetMesh(*renderer, samples);
            independent::FitBodyProportions(rig, scene, {});
            Check(coincident(at(0, 0) + frame.Positions[0], at(0, 3)), "leg mapping changed morph endpoint");
            Check(std::abs(Dot(at(1, 0), at(2, 0))) < .00001f, "leg mapping distorted tangent frame");
            return at(0, 0);
        };
        scene.Definition = std::make_shared<CharacterDefinition>();
        auto &length = scene.Definition->Body.Children.emplace_back();
        length.Name = "shapeValueBody";
        length.Children.resize(19);
        auto shortLeg = adjustLeg(-.25f);
        Check(shortLeg.y > adjustLeg(.5f).y && coincident(shortLeg, adjustLeg(-2)),
              "leg length adjustment is reversed or extrapolates without a bound");

        auto chest = rig.Rest.at(2);
        auto drape = [&](float offset)
        {
            samples[0].Attach(2);
            samples[0].Position = chest + Vector3{0, -offset, 0};
            samples[3] = samples[0];
            samples[3].Position += Vector3{0, -2.6f, 0};
            frame.Positions[0] = {0, -2.6f, 0};
            rig.SetMesh(*renderer, samples);
            independent::FitBodyProportions(rig, scene, {});
            Check(coincident(at(0, 0) + frame.Positions[0], at(0, 3)), "drape morph lost its target position");
            return at(0, 0) - (chest + Vector3{0, -1.005f * offset, 0});
        };
        Check(LengthSquared(drape(3.1f)) > 1e-6f && LengthSquared(drape(6.f)) < 1e-9f,
              "chest fitting bent the far end of a long drape");
        for (float edge : {3.4f, 5.5f})
            Check(LengthSquared(drape((edge - .001f) / 1.005f) - drape((edge + .001f) / 1.005f)) < 1e-7f,
                  "local fitting left a seam across the falloff");

        auto skull = rig.Rest.at(independent::Rig::Head);
        renderer->Role = "head";
        renderer->Materials.push_back(std::make_shared<GpuMaterialData>());
        samples[0].Position = skull + Vector3{0, 1.21f, 0};
        samples[1].Position = skull + Vector3{.32f, .25f, .74f};
        samples[2].Position = skull + Vector3{0, -.78f, 0};
        samples[3].Position = skull + Vector3{.66f, .22f, -.04f};
        samples[4].Position = skull + Vector3{-.66f, .22f, -.04f};
        rig.SetMesh(*renderer, samples);
        independent::FitExposedScalp(*renderer, skull, 1, {});
        Check(at(0, 0).y > samples[0].Position.y && coincident(at(0, 1), samples[1].Position) &&
                  coincident(at(0, 2), samples[2].Position), "exposed scalp altered eyelids or neck");
        Check(at(0, 3).x > samples[3].Position.x && std::abs(at(0, 3).x + at(0, 4).x - 2 * skull.x) < .0001f &&
                  std::abs(Dot(at(1, 3), at(2, 3))) < .00001f, "asymmetric or invalid ear adjustment");

        renderer->Role = "accessory";
        auto &values = renderer->Materials.front()->Floats;
        auto headAnchor = std::find_if(rig.Bones.begin(), rig.Bones.end(),
                                       [](auto *bone) { return bone && bone->Name == "N_Head"; });
        Check(headAnchor != rig.Bones.end(), "missing independent head accessory anchor");
        samples[0].Attach(int(headAnchor - rig.Bones.begin()));
        samples[0].Position = skull + Vector3{.65f, .85f, .3f};
        samples[3] = samples[0];
        samples[3].Position += Vector3{.1f, .2f, .3f};
        auto adjustMount = [&](float size)
        {
            length.Children[0].Number = .64;
            length.Children[9].Number = size;
            frame.Positions[0] = {.1f, .2f, .3f};
            rig.SetMesh(*renderer, samples);
            independent::FitBodyProportions(rig, scene, {});
            Check(coincident(at(0, 0) + frame.Positions[0], at(0, 3)) && coincident(at(0, 1), samples[1].Position),
                  "rigid mount adjustment distorted morphs or touched an adjacent anchor");
            Check(std::abs(Dot(at(1, 0), at(2, 0))) < .00001f && m.Read(2, 0, 3) == -1,
                  "mount changed tangent handedness or normal");
            return at(0, 0);
        };
        auto narrowMount = adjustMount(.16f), wideMount = adjustMount(.42f);
        Check(wideMount.x > narrowMount.x && wideMount.y > narrowMount.y && coincident(wideMount, adjustMount(3)),
              "head accessory sizing is reversed or extrapolates without a bound");
        values["IndependentHair"] = 1;
        auto mountedStrand = adjustMount(.42f);
        independent::IndependentContours contours;
        contours.Configure(rig, length);
        independent::LocalDeformation strand;
        contours.Strands(samples[0].Position, 0, 1, strand);
        Check(coincident(mountedStrand, samples[0].Position + strand.Move) &&
                  !coincident(mountedStrand, wideMount) && !coincident(mountedStrand, samples[0].Position),
              "hair fitted to the rigid headwear transform instead of its own root");
        values["IndependentOrnament"] = 1;
        Check(coincident(adjustMount(.42f), wideMount), "tinted ornament was mistaken for hair");
    }

    void CheckStrandFit()
    {
        using namespace sim;
        using Fit = independent::StrandFit;
        Parameter body, face;
        Fit fit;
        fit.Configure(body, face);
        Check(!fit.Active, "strand fit accepted empty sliders");
        body.Children.resize(19);
        face.Children.resize(3);
        GpuMaterialData mat;
        mat.Floats["IndependentHair"] = 1;
        mat.Floats["_HighLight"] = 3;
        Check(!Fit::Applies(mat), "strand fit touched a painted lock");
        mat.Floats["IndependentStrandMask"] = 1;
        Check(Fit::Applies(mat), "missing fine hair response");
        mat.Floats["_HairThickness"] = .5f;
        Check(!Fit::Applies(mat), "strand fit moved a solid cap");
        mat.Floats["_HairThickness"] = 0;
        mat.Floats["IndependentOrnament"] = 1;
        Check(!Fit::Applies(mat), "strand fit moved an ornament");
        auto n = Unit({.31f, .5f, .91f}), t = Unit(Cross(n, {.77f, .28f, -.34f}));
        for (int mask = 0; mask <= 513; ++mask)
        {
            int k = 0;
            auto value = [&] { return mask % 257 == 256 ? std::numeric_limits<double>::quiet_NaN()
                                                  : mask & (1 << k++) ? -8. : 9.; };
            for (size_t j : {0, 9, 10, 11, 18})
                body.Children[j].Number = value();
            for (auto &child : face.Children)
                child.Number = value();
            fit.Configure(body, face, mask >= 257);
            Check(fit.Active, "strand fit skipped a full parameter set");
            float moved = 0;
            for (int i = 0; i < 76; ++i)
            {
                Vector3 p = Vector3{std::sin(2.37f*i), std::cos(1.76f*i), std::cos(2.37f*i)} * (i * .09f);
                auto d = fit.Evaluate(p, 1.f);
                auto x = d.Direction({1, 0, 0}), y = d.Direction({0, 1, 0}), z = d.Direction({0, 0, 1});
                Check(Dot(Cross(x, y), z) > .25f && std::abs(Dot(d.Normal(n), d.Direction(t))) < .0001f,
                      "strand fit invalid differential");
                auto a = fit.Evaluate(p + t*.002f, 1.f), b = fit.Evaluate(p - t*.002f, 1.f);
                Check(LengthSquared(d.Direction(t) - t - (a.Move - b.Move)*250.f) < .000004f,
                      "strand tangent and position differential disagree");
                Check(LengthSquared(fit.Evaluate(p, 0).Move) == 0 &&
                      LengthSquared(fit.Evaluate(p, .5f).Move - d.Move*.5f) < 1.e-10f,
                      "strand correction ignored the anchor weight");
                if (i >= 54)
                    Check(LengthSquared(d.Move) == 0, "strand fit moved distant points");
                moved = std::max(moved, LengthSquared(d.Move));
            }
            Check(moved > 1.e-7f && moved < .5f, "strand fit outside expected bounds");
        }
    }

    void CheckAttachmentFit()
    {
        using namespace sim;
        using Fit = independent::AttachmentFit;
        using Rig = independent::Rig;
        Parameter body;
        Fit fit;
        fit.Configure(body);
        Check(!fit.Active, "attachment fit accepted an incomplete slider list");
        body.Children.resize(33);
        Rig rig;
        rig.Back = 25;
        rig.Rest.resize(26);
        const auto normal = Unit({.31f, .82f, -.37f});
        const auto tangent = Unit(Cross(normal, {.61f, -.28f, -.42f}));
        for (unsigned mask = 0; mask <= 32; ++mask)
        {
            unsigned digit = 0;
            for (size_t index : {0, 9, 10, 11, 18})
                body.Children[index].Number = mask == 32 ? std::numeric_limits<double>::quiet_NaN()
                                                         : (mask & (1u << digit++)) ? -9. : 8.;
            fit.Configure(body);
            Check(fit.Active, "attachment fit skipped a complete slider list");
            for (auto group : {Fit::Fringe, Fit::Crown, Fit::Mantle, Fit::Ribbon})
            {
                float moved = 0;
                for (int k = 0; k < 137; ++k)
                {
                    float t = k * 2.4f, h = k * 1.87f;
                    Vector3 p = Vector3{std::cos(t), std::cos(h), std::sin(t)} * (k * .084f);
                    float side = group == Fit::Ribbon && k % 2 ? -1.f : 1.f;
                    auto d = fit.Evaluate(group, p, side);
                    auto x = d.Direction({1, 0, 0}), y = d.Direction({0, 1, 0}), z = d.Direction({0, 0, 1});
                    Check(Dot(Cross(x, y), z) > .25f && std::abs(Dot(d.Normal(normal), d.Direction(tangent))) < .0001f,
                          "attachment inverted or normal no longer perpendicular");
                    const float step = .002f;
                    auto a = fit.Evaluate(group, p + tangent * step, side);
                    auto b = fit.Evaluate(group, p - tangent * step, side);
                    auto slope = (a.Move - b.Move) * (.5f / step);
                    Check(LengthSquared(d.Direction(tangent) - tangent - slope) < .000004f,
                          "attachment tangent differs from position derivative");
                    if (group == Fit::Ribbon)
                    {
                        auto mirror = fit.Evaluate(group, {-p.x, p.y, p.z}, -side);
                        Check(LengthSquared(d.Move - Vector3{-mirror.Move.x, mirror.Move.y, mirror.Move.z}) < 1.e-10f,
                              "left and right arm attachments are asymmetric");
                    }
                    if ((group == Fit::Fringe || group == Fit::Crown) && k > 72)
                        Check(LengthSquared(d.Move) == 0, "head fitting moved a distant loose end");
                    moved = std::max(moved, LengthSquared(d.Move));
                }
                Check(moved > .0001f, "inactive attachment field");
            }
        }
        // 混合权重作用于同一变形前坐标，不能顺序叠加两次位移。
        independent::Vertex v;
        v.Attach(Rig::Head);
        v.Indices[1] = float(rig.Back);
        v.Weights[0] = .25f;
        v.Weights[1] = .75f;
        independent::LocalDeformation shape;
        Vector3 p{1, -1, .3f};
        fit.Apply(rig, v, p, false, shape);
        auto expected = fit.Evaluate(Fit::Crown, p).Move * .25f + fit.Evaluate(Fit::Mantle, p).Move * .75f;
        Check(LengthSquared(shape.Move - expected) < 1.e-10f, "attachment skin weights differ from joint weights");
        independent::LocalDeformation unaffected;
        fit.Apply(rig, v, p, true, unaffected);
        Check(LengthSquared(unaffected.Move) == 0, "accessory shape applied to ordinary hair");
        v.Attach(Rig::HairRoot + 1);
        fit.Apply(rig, v, p, true, unaffected);
        Check(LengthSquared(unaffected.Move - fit.Evaluate(Fit::Fringe, p).Move) < 1.e-10f,
              "mounted bangs omitted their head correction");
    }

    void CheckJointCorrections(const independent::Rig &rig)
    {
        using namespace sim;
        independent::JointCorrections fit;
        Parameter sliders;
        sliders.Children.resize(33);
        const auto direction = Unit({.67f, -.37f, .84f});
        const auto tangent = Unit({-.19f, .78f, .52f});
        float moved = 0;
        for (unsigned mask = 0; mask <= 64; ++mask)
        {
            for (size_t i = 0; i < sliders.Children.size(); ++i)
                sliders.Children[i].Number = mask == 64 ? std::numeric_limits<double>::quiet_NaN()
                                                        : mask & (1u << (i % 6)) ? -8 : 7;
            fit.Configure(sliders);
            Check(fit.Active, "joint response skipped a complete slider list");
            for (size_t j = 0; j < std::min(rig.Rest.size(), fit.Values.size()); ++j)
            {
                independent::Vertex v;
                v.Attach(int(j));
                auto sample = [&](Vector3 point)
                {
                    independent::LocalDeformation shape;
                    fit.Apply(rig, v, point, shape);
                    return shape;
                };
                for (float radius : {0.f, 2.8f, 3.6f, 4.37f, 5.15f, 6.4f})
                {
                    auto point = rig.Rest[j] + direction * radius;
                    auto d = sample(point);
                    auto x = d.Direction({1, 0, 0}), y = d.Direction({0, 1, 0}), z = d.Direction({0, 0, 1});
                    auto normal = d.Normal(Unit(Cross(tangent, direction)));
                    Check(Dot(Cross(x, y), z) > .36f && std::abs(Dot(normal, d.Direction(tangent))) < .0001f,
                          "joint response inverted a surface or skewed a normal");
                    const float step = .002f;
                    auto a = sample(point + tangent * step), b = sample(point - tangent * step);
                    auto slope = (a.Move - b.Move) * (.5f / step);
                    Check(LengthSquared(d.Direction(tangent) - tangent - slope) < .000004f,
                          "joint tangent differs from its position derivative");
                    if (radius > 6 || j == independent::Rig::HairRoot || j == independent::Rig::HairRoot + 1)
                        Check(LengthSquared(d.Move) == 0, "joint fitting leaked into a loose end or hair anchor");
                    moved = std::max(moved, LengthSquared(d.Move));
                }
            }
        }
        Check(moved > .0001f, "joint response did not move any vertex");

        // 组合蒙皮的形变端点须与同位置的原网格顶点重合，法线和切线仍要正交。
        NativeCharacterScene scene;
        scene.Definition = std::make_shared<CharacterDefinition>();
        scene.Definition->Sex = 1;
        auto &body = scene.Definition->Body.Children.emplace_back();
        body.Name = "shapeValueBody";
        body.Children.resize(33);
        for (auto &p : body.Children)
            p.Number = .53;
        auto renderer = std::make_shared<NativeSceneRenderer>();
        renderer->Role = "clothes";
        renderer->Mesh = std::make_shared<GpuMeshData>();
        std::array<independent::Vertex, 2> samples{};
        auto &v = samples.front();
        v.Attach(2);
        v.Indices[1] = 1;
        v.Weights[0] = .73f;
        v.Weights[1] = .27f;
        v.Position = rig.Rest.at(2) + direction * 2.67f;
        v.Normal = Unit(Cross(tangent, direction));
        v.Tangent = {tangent.x, tangent.y, tangent.z, -1};
        samples.back() = v;
        samples.back().Position += direction * .64f;
        rig.SetMesh(*renderer, samples);
        auto &mesh = *renderer->Mesh;
        auto &frame = mesh.BlendShapes.emplace_back().Frames.emplace_back();
        frame.Indices = {0};
        frame.Positions = {samples.back().Position - v.Position};
        scene.Renderers = {renderer};
        independent::FitBodyProportions(rig, scene, {});
        auto read = [&](int channel, int i)
        {
            return Vector3{mesh.Read(channel, i, 0), mesh.Read(channel, i, 1), mesh.Read(channel, i, 2)};
        };
        Check(LengthSquared(read(0, 0) + frame.Positions[0] - read(0, 1)) < 1e-8f &&
                  std::abs(Dot(read(1, 0), read(2, 0))) < .0001f,
              "combined joint response lost a blend shape endpoint or tangent");

        sliders.Children.resize(12);
        fit.Configure(sliders);
        Check(!fit.Active && LengthSquared(fit.Values[0].Offset) == 0, "joint response retained an unrelated shape");
    }

    void CheckIndependentContours(const independent::Rig &rig)
    {
        using namespace sim;
        independent::IndependentContours shape;
        Parameter sliders;
        sliders.Children.resize(40);
        constexpr int neutral = 1 << 8;
        for (int mask = 0; mask <= neutral; ++mask)
        {
            auto value = [mask](int bit) { return mask == neutral ? .5 : (mask & bit) ? 1.5 : -.5; };
            sliders.Children[0].Number = value(1);
            sliders.Children[1].Number = value(2);
            sliders.Children[2].Number = value(32);
            sliders.Children[4].Number = value(64);
            sliders.Children[5].Number = value(128);
            sliders.Children[16].Number = value(4);
            sliders.Children[18].Number = value(8);
            sliders.Children[22].Number = value(16);
            shape.Configure(rig, sliders);
            auto sample = [&](Vector3 p, bool face)
            {
                independent::LocalDeformation d;
                if (face)
                    shape.Face(shape.Head + p, .85f, d);
                else
                    shape.Body(p + Vector3{0, shape.Hips, 0}, d);
                return d;
            };
            auto verify = [&](Vector3 p, bool face)
            {
                auto d = sample(p, face);
                auto mirror = sample({-p.x, p.y, p.z}, face).Move;
                Check(LengthSquared(d.Move - Vector3{-mirror.x, mirror.y, mirror.z}) < 1e-9f, "asymmetric contour");
                auto tangent = Unit({.81f, .53f, -.25f}), n = Unit(Cross(tangent, {.61f, -.23f, .81f}));
                auto x = d.Direction({1, 0, 0}), y = d.Direction({0, 1, 0}), z = d.Direction({0, 0, 1});
                Check(Dot(x, Cross(y, z)) > .085f, "contour would invert the skin or collapse a face");
                float step = .00075f;
                auto delta = sample(p + tangent * step, face).Move - sample(p - tangent * step, face).Move;
                Check(LengthSquared(tangent + delta / (2 * step) - d.Direction(tangent)) < 1e-5f,
                      "contour derivative disagrees with deformed positions");
                Check(std::abs(Dot(d.Normal(n), d.Direction(tangent))) < .00001f, "invalid contour tangent frame");
            };
            for (float x : {0.f, .34f, .97f, 1.36f, 1.72f, 2.1f})
                for (float y = -1.9f; y < 5.94f; y += .14f)
                    for (float z : {-.71f, -.26f, .056f, .34f, .78f, 1.61f, 2.07f})
                        verify({x, y, z}, false);
            for (float x : {0.f, .26f, .84f, 1.21f, 1.94f, 2.59f})
                for (float y = shape.Foot - shape.Hips - 1.34f; y < -.12f; y += .115f)
                    for (float z : {-.84f, -.32f, .19f, .57f, 1.95f})
                        verify({x, y, z}, false);
            for (float t = -.22f; t <= 1.34f; t += .037f)
                for (float y : {-.83f, -.25f, .43f})
                    for (float z : {-.52f, -.24f, .08f, .51f})
                        verify(shape.Shoulder + shape.ArmAxis * t + Vector3{0, y - shape.Hips, z}, false);
            // 配饰槽发束只根据自己的绑定权重移动。长发的远端和没有挂点权重的顶点保持原位。
            sliders.Children[9].Number = value(4);
            shape.Configure(rig, sliders);
            auto hair = [&](Vector3 p, float root, float mount)
            {
                independent::LocalDeformation d;
                shape.Strands(shape.Head + p, root, mount, d);
                return d;
            };
            Check(LengthSquared(hair({.1f, -4.f, .52f}, 0, 1).Move) == 0 &&
                      LengthSquared(hair({.1f, .18f, .52f}, 0, 0).Move) == 0 &&
                      LengthSquared(hair({.1f, .18f, .52f}, 0, 1).Move) > 1e-6f,
                  "hair influence leaked to long tips or missed the scalp");
            for (float y = -3.7f; y < 1.7f; y += .07f)
                for (float root : {0.f, .31f, 1.f})
                {
                    Vector3 p{.59f, y, .41f};
                    auto t = Unit({.24f, .93f, -.5f});
                    auto h = hair(p, root, 1 - root);
                    auto dx = hair(p + t * .001f, root, 1 - root).Move - hair(p - t * .001f, root, 1 - root).Move;
                    Check(LengthSquared(t + dx / .002f - h.Direction(t)) < 1e-5f, "hair gradient");
                    Check(Dot(h.Direction({1, 0, 0}), Cross(h.Direction({0, 1, 0}), h.Direction({0, 0, 1}))) > .20f,
                          "hair stretch inverted a patch");
                }
            if (mask == neutral)
            {
                for (float x : {0.f, .012f, .18f, .29f, .48f, .7f})
                    for (float y = -1.13f; y < .45f; y += .032f)
                        for (float z : {.25f, .53f, .79f, .93f})
                            verify({x, y, z}, true);
                Check(LengthSquared(sample({0, -.3f, -.39f}, true).Move) == 0 &&
                          LengthSquared(sample({.26f, -.23f, .79f}, true).Move) > .0000001f,
                      "facial landmarks missed the eyes or moved the back of the skull");
                // Reconfiguring a new card must reset all landmark responses, even for absent or invalid sliders.
                auto reference = sample({.27f, -.22f, .78f}, true).Move;
                Parameter face;
                face.Children.resize(54);
                for (auto &v : face.Children)
                    v.Number = std::numeric_limits<double>::quiet_NaN();
                shape.ConfigureFace(&face);
                Check(LengthSquared(reference - sample({.27f, -.22f, .78f}, true).Move) < 1e-12f, "invalid facial slider");
                face.Children[19].Number = -.3;
                shape.ConfigureFace(&face);
                auto lowEye = sample({.27f, -.22f, .78f}, true).Move;
                face.Children[19].Number = 1.3;
                shape.ConfigureFace(&face);
                Check(sample({.27f, -.22f, .78f}, true).Move.y > lowEye.y + .005f, "eye height response");
                for (int pattern = 0; pattern < 40; ++pattern)
                {
                    for (size_t i = 0; i < face.Children.size(); ++i)
                    {
                        bool high = pattern < 2 ? pattern != 0 : ((i * 31 + i * i * 7 + pattern * 17) % 41 < 20);
                        face.Children[i].Number = high ? 1.5 : -.5;
                    }
                    // Exercise the coupled head/face fit, including out-of-range body values.
                    for (size_t i = 0; i < sliders.Children.size(); ++i)
                        sliders.Children[i].Number = (i * 19 + i * i * 5 + pattern * 7) % 43 < 19 ? -2. : 3.;
                    shape.Configure(rig, sliders, &face);
                    for (float x : {0.f, .012f, .18f, .29f, .48f, .7f})
                        for (float y = -1.13f; y < .45f; y += .037f)
                            for (float z : {.25f, .53f, .79f})
                                verify({x, y, z}, true);
                }
                shape.Configure(rig, sliders);
                Check(LengthSquared(reference - sample({.27f, -.22f, .78f}, true).Move) < 1e-12f, "stale landmark");
            }
        }
    }

    void CheckLowerLegs(const independent::Rig &rig)
    {
        auto sample = [&](float rise, bool shared)
        {
            NativeCharacterScene scene;
            auto r = std::make_shared<NativeSceneRenderer>();
            r->Role = "body";
            r->Mesh = std::make_shared<GpuMeshData>();
            std::array<independent::Vertex, 6> vertices{};
            for (int i = 0; i < 6; ++i)
            {
                auto &v = vertices[i];
                v.Position = {i == 1 ? -1.8f : 1.8f, 1.27f, .42f};
                v.Normal = {1, 0, 0};
                v.Tangent = {0, 1, 0, 1};
                v.Attach(i == 1 ? 16 : 10);
            }
            vertices[2].Attach(2);
            vertices[3].Weights[0] = vertices[3].Weights[1] = .5f;
            vertices[3].Indices[1] = 2;
            vertices[4].Position.y = 11;
            vertices[5].Position = {1.78f, .53f, .68f};
            rig.SetMesh(*r, vertices);
            auto &blend = r->Mesh->BlendShapes.emplace_back();
            blend.Name = "Barefoot";
            auto &frame = blend.Frames.emplace_back();
            frame.Indices.push_back(0);
            frame.Positions.push_back(sim::operator-(vertices[5].Position, vertices[0].Position));
            scene.Renderers.push_back(r);
            if (shared)
                scene.Renderers.push_back(std::make_shared<NativeSceneRenderer>(*r));
            independent::FitLowerLegs(rig, scene, rise, {});
            return r->Mesh;
        };
        auto base = sample(0, false), boot = sample(.92f, true);
        Check(boot->VertexBytes == sample(.92f, false)->VertexBytes, "applied boot shaping twice to shared mesh");
        auto delta = boot->BlendShapes.at(0).Frames.at(0).Positions.at(0);
        for (int j = 0; j < 3; ++j)
        {
            auto sole = boot->Read(0, 0, j);
            Check(std::abs(sole + (j == 0 ? delta.x : j == 1 ? delta.y : delta.z) - base->Read(0, 5, j)) < .0001f,
                  "shoe removal lost the fitted bare foot");
            Check(std::abs(sole - (j ? 1.f : -1.f) * boot->Read(0, 1, j)) < .0001f, "asymmetric ankle shaping");
            Check(std::abs(boot->Read(0, 3, j) - .5f * (sole + boot->Read(0, 2, j))) < .0001f,
                  "leg fitting ignored partial weights");
        }
        Check(boot->Read(0, 2, 0) == 1.8f && boot->Read(0, 2, 1) == 1.27f && boot->Read(0, 4, 1) == 11 &&
                  base->Read(0, 0, 1) < boot->Read(0, 0, 1),
              "shoe rise or unrelated garment moved incorrectly");
    }

    void CheckSeparateGaiters(const independent::Rig &rig)
    {
        // 双腿独立的靴筒被导出到下装槽。单腿、透明材质和鞋底均不能把双腿的织物隐藏。
        NativeCharacterScene scene;
        std::vector<Vector3> body;
        std::vector<int> hidden;
        auto fit = [&]()
        {
            return independent::FitClothes(rig, scene, body, {}, {}, hidden, {});
        };
        auto tube = [&](int ankle, float bottom = 1.55f, float top = 4.7f)
        {
            auto r = std::make_shared<NativeSceneRenderer>();
            r->Role = "clothes";
            r->Slot = 3;
            r->Part = std::make_shared<CharacterPart>();
            r->Mesh = std::make_shared<GpuMeshData>();
            std::vector<independent::Vertex> vertices;
            for (int i = 0; i <= 16; ++i)
            {
                float angle = (i + .25f) * std::numbers::pi_v<float> / 8;
                for (float y : {bottom, top})
                {
                    auto &v = vertices.emplace_back();
                    if (ankle)
                    {
                        auto a = rig.Rest[ankle], b = rig.Rest[ankle - 1];
                        float t = std::clamp((y - a.y) / (b.y - a.y), 0.f, 1.f);
                        v.Position = {std::lerp(a.x, b.x, t) + .51f * std::cos(angle), y,
                                      std::lerp(a.z, b.z, t) + .51f * std::sin(angle)};
                        v.Attach(ankle - 1);
                    }
                    else
                    {
                        v.Position = {1.38f * std::cos(angle), y, 1.04f * std::sin(angle)};
                        v.Attach(0);
                    }
                }
                if (i)
                    for (int offset : {0, 1, 2, 2, 1, 3})
                    {
                        r->Mesh->IndexBytes.push_back(uint8_t(2 * i - 2 + offset));
                        r->Mesh->IndexBytes.push_back(0);
                    }
            }
            rig.SetMesh(*r, vertices);
            r->Mesh->Submeshes = {{0, 16 * 6}};
            scene.Renderers.push_back(r);
            return r;
        };
        {
            auto suit = rig;
            suit.Weights.assign(4, {});
            for (auto &skin : suit.Weights)
                skin.Weight[0] = 1;
            suit.Weights[2].Bone[0] = independent::Rig::LeftArm;
            float hip = suit.Rest[0].y, neck = suit.Rest[3].y;
            std::vector<Vector3> torso{{0, hip + .5f, 0}, {0, neck + .2f, 0}, {2, neck - .2f, 0}, {0, hip, 0}};
            std::vector<int> slots{-1, -1, -1, 1};
            for (int i = 0; i < 3; ++i)
            {
                auto coat = tube(0, std::lerp(hip, neck, float(2 * i + .5) / 6),
                                 std::lerp(hip, neck, float(2 * i + 1.5) / 6));
                coat->Slot = 0;
                coat->Part->Prefab.Bundle = "suit";
                if (i == 0)
                {
                    independent::CoverSuitTorso(suit, scene, torso, slots, {});
                    Check(slots[0] < 0, "short waist trim suppressed the torso");
                }
            }
            independent::CoverSuitTorso(suit, scene, torso, slots, {});
            Check(slots == std::vector<int>({0, -1, -1, 1}), "body mask lost an arm, neck or existing coverage");
            scene.Renderers.clear();
        }
        tube(10);
        Check(fit().Slot == -1, "single gaiter covers both legs");
        auto second = tube(16);
        auto mask = std::make_shared<GpuTextureData>();
        mask->Width = mask->Height = 1;
        mask->Bytes = {255, 255, 255, 0};
        second->Diffuse = mask;
        Check(fit().Slot == -1, "transparent gaiter covers legwear");
        mask->Bytes[3] = 255;
        auto span = fit();
        Check(span.Slot == 3 && span.Bottom > 1.3f && span.Bottom < 1.9f && span.Top > 4.4f && span.Top < 5,
              "separate gaiter span incorrect");
        for (auto &part : scene.Renderers)
            part->Slot = 2;
        Check(fit().Slot == 2, "inner body suit not considered for leg coverage");
        mask->Bytes[3] = 0;
        Check(fit().Slot == -1, "sheer body suit hides the lining");
        auto &boot = *scene.Renderers.front();
        boot.Slot = 7;
        second->Slot = 6;
        boot.Mesh->Name = second->Mesh->Name = "shoe";
        boot.Part->Prefab.Bundle = second->Part->Prefab.Bundle = "outfit";
        boot.Source.Mesh.PathId = 17;
        second->Source.Mesh.PathId = 18;
        Check(independent::IsBootTrim(*second, scene), "matching trim was cut off at boot cuff");
        second->Part->Prefab.Bundle = "socks";
        Check(!independent::IsBootTrim(*second, scene), "matching names in different bundles joined");
        second->Part->Prefab.Bundle = "outfit";
        second->Mesh->Name = "socks";
        Check(!independent::IsBootTrim(*second, scene), "regular socks joined with boots");

        // 合拢的腰部与分开的裤腿必须连续。透明、单侧或与腰带分离的裤腿不能遮住连裤袜上端。
        auto pants = [&](bool joined, bool opaque, bool both)
        {
            scene.Renderers.clear();
            float hip = rig.Rest[8].y, knee = rig.Rest[9].y;
            for (int ankle : {10, 16})
            {
                tube(ankle, 1.55f, knee);
                if (both || ankle == 10)
                    tube(ankle - 1, knee, hip - .41f);
            }
            auto torso = tube(0, hip + (joined ? -.55f : .18f), hip + 1.31f);
            torso->Diffuse = mask;
            mask->Bytes[3] = opaque ? 255 : 0;
            for (auto &piece : scene.Renderers)
                piece->Slot = 1;
            return fit();
        };
        auto closed = pants(true, true, true);
        Check(closed.Slot == 1 && closed.Trousers && closed.Top > rig.Rest[8].y + .95f,
              "closed waist did not cover the tights");
        Check(!pants(false, true, true).Trousers && !pants(true, false, true).Trousers &&
                  !pants(true, true, false).Trousers,
              "detached waistband, sheer panel or single leg covered tights");
    }

    void CheckGeneratedParts(independent::Rig rig, const GpuMeshData &head)
    {
        using namespace independent;
        auto empty = ReadCostumeHints(Bytes{1, 2, 3});
        Check(!empty.CroppedCrown && empty.Hem == 0 && empty.Shoulders == 0 && empty.PortraitFill < 0 &&
                  !empty.SeparateLocks, "invalid portrait created an outfit or a hair silhouette");
        CostumeHints hints{{.82f, .33f, .09f}, {.22f, .15f, .36f}, 1.f, 1.f, true};
        NativeSceneRenderer skirt, cuffs, crest, hair, cap, fringe, jersey, pleats, sneakers, bodice;
        BuildBodice(bodice, rig, {}, hints);
        BuildSkirt(skirt, rig, {}, {}, hints);
        BuildSleeves(cuffs, rig, hints);
        BuildCrest(crest, rig, hints, .97f);
        NativeSceneRenderer pins;
        hints.Ribbon = {.8f, .08f, .02f};
        BuildHairPins(pins, rig, {}, hints, .97f);
        Check(pins.Diffuse && pins.Mesh && pins.Mesh->VertexCount > 0 &&
                  pins.Mesh->Read(12, 0, 0) == 1 && pins.Mesh->Read(13, 0, 0) == Rig::Head,
              "generated pins detached from the head");
        BuildVisor(cap, rig, {}, 1.f);
        BuildPartedFringe(fringe, rig, head, {});
        BuildDress(jersey, rig, {}, {}, false, skirt.Diffuse);
        BuildPleatedSkirt(pleats, rig, skirt.Diffuse);
        BuildBoots(sneakers, rig, {}, 0, {}, {}, true);
        Check(jersey.Diffuse == skirt.Diffuse && pleats.Diffuse == skirt.Diffuse, "embedded sportswear atlas lost");
        {
            std::array<MaterialEdit, 2> states;
            for (auto &edit : states)
            {
                edit.Kind = "renderer";
                edit.ObjectType = edit.Slot = 1;
                edit.Name = "o_bot_skirt_sailormini_a";
                edit.Number = 0;
            }
            Check(!PleatedSkirtHidden(states), "one hidden variant suppressed both skirt states");
            states[1].Name = "o_bot_skirt_sailormini_b";
            Check(PleatedSkirtHidden(states), "disabled skirt was replaced with a visible garment");
            states[0].Property = "receiveShadows";
            Check(!PleatedSkirtHidden(states), "shadow switch was mistaken for visibility");
            states[0].Property.clear();
            states[0].Slot = 0;
            Check(!PleatedSkirtHidden(states), "unrelated slot suppressed the skirt");
            NativeSceneRenderer plain;
            BuildPleatedSkirt(plain, rig, nullptr);
            Check(plain.Diffuse && plain.Diffuse->Height == 512 && plain.Mesh->VertexCount == pleats.Mesh->VertexCount,
                  "missing custom atlas disabled the independent skirt");
        }
        GpuTextureData atlas;
        atlas.Width = atlas.Height = 32;
        atlas.Format = 4;
        Check(!CutPatch(atlas), "truncated patch accepted");
        atlas.Bytes.resize(32 * 32 * 4);
        Check(!CutPatch(atlas), "empty patch accepted");
        for (int y = 3; y < 10; ++y)
            for (int x = 11; x < 21; ++x)
            {
                auto p = &atlas.Bytes[(y * 32 + x) * 4];
                p[0] = uint8_t(y);
                p[1] = uint8_t(x);
                p[3] = 255;
            }
        auto patch = CutPatch(atlas);
        Check(patch && patch->Width == 14 && patch->Height == 11 && patch->Bytes[120] == 3 &&
                  patch->Bytes[121] == 11 && patch->Bytes[123] == 255 && patch->Bytes[3] == 0,
              "card patch lost orientation or transparent margin");
        std::fill(atlas.Bytes.begin(), atlas.Bytes.end(), uint8_t{255});
        Check(!CutPatch(atlas), "full atlas incorrectly interpreted as a single patch");
        auto mount = [](const char *key)
        {
            Parameter accessory;
            auto &parent = accessory.Children.emplace_back();
            parent.Name = "parentKey";
            parent.Text = key;
            return accessory;
        };
        auto ornament = [&](int id, const char *key)
        {
            auto p = mount(key);
            auto &identifier = p.Children.emplace_back();
            identifier.Name = "id";
            identifier.Number = id;
            return p;
        };
        for (auto [id, key] : {std::pair{4, "N_Head"}, {7, "N_Hair_pony"}, {17, "N_Head_top"}, {20, "N_Nose"},
                               {39, "N_Head_top"}, {106, "N_Hitai"}})
        {
            NativeSceneRenderer piece;
            BuildHeadpiece(piece, rig, ornament(id, key), 1.f);
            Check(piece.Mesh && piece.Mesh->VertexCount > 200 && piece.Diffuse && piece.Diffuse->Width > 1,
                  "head decoration is missing its geometry or color");
            if (id == 7)
            {
                // 折带和中心结有实际厚度，主色来自卡片。两级偏移由通用挂点变换处理。
                float left = 20, right = -20, high = -20, low = 20;
                for (int i = 0; i < piece.Mesh->VertexCount; ++i)
                {
                    left = std::min(left, piece.Mesh->Read(0, i, 0));
                    right = std::max(right, piece.Mesh->Read(0, i, 0));
                    high = std::max(high, piece.Mesh->Read(0, i, 1) - rig.Rest[Rig::Head].y);
                    low = std::min(low, piece.Mesh->Read(0, i, 1) - rig.Rest[Rig::Head].y);
                }
                Check(right - left > 1.6f && low > .85f && high > 1.42f && high - low > .31f,
                      "folded bow collapsed or fell below the crown");
            }
            for (int i = 0; i < piece.Mesh->VertexCount; ++i)
                Check(piece.Mesh->Read(13, i, 0) == Rig::Head && piece.Mesh->Read(12, i, 0) == 1 &&
                          std::isfinite(piece.Mesh->Read(0, i, 0)),
                      "head decoration detached from head");
        }
        NativeSceneRenderer drop, looseLocks;
        BuildEarring(drop, rig, ornament(5, "N_Earring_R"), head, 1.f);
        Check(drop.Mesh->Name == "flower_drop" && drop.Mesh->VertexCount > 750, "flower earring lost its chain");
        for (auto side : {-1.f, 1.f})
        {
            NativeSceneRenderer chain;
            BuildEarring(chain, rig, ornament(11, side < 0 ? "N_Earring_L" : "N_Earring_R"), head, 1.f, true);
            auto &m = *chain.Mesh;
            Check(m.Name == "chain_drop" && m.VertexCount > 1200 && chain.Diffuse->Height == 2,
                  "paired earring fallback lost its metal or stone");
            float low = 1e5f, high = -1e5f;
            for (int i = 0; i < m.VertexCount; ++i)
            {
                Check(std::isfinite(m.Read(0, i, 2)) && m.Read(13, i, 0) == Rig::Head &&
                          m.Read(12, i, 0) == 1 && m.Read(0, i, 0) * side > .39f,
                      "earring chain crossed ears or lost skinning");
                low = std::min(low, m.Read(0, i, 1));
                high = std::max(high, m.Read(0, i, 1));
            }
            Check(high - low > .79f && high - low < 1.1f, "earring chain length outside head scale");
        }
        BuildHairAccessory(looseLocks, rig, head, ornament(48, "N_Hitai"));
        Check(looseLocks.Mesh->Name == "hairfront_lock" && looseLocks.Mesh->IndexBytes.size() > 1024 &&
                  looseLocks.Materials.front()->Floats.contains("IndependentHair"),
              "stray locks lost the hair material");
        for (auto [id, parent] : {std::pair{43, "N_Hitai"}, {44, "N_Head"}})
        {
            NativeSceneRenderer braid;
            BuildHairAccessory(braid, rig, head, ornament(id, parent));
            Check(braid.Mesh->Name == "hairfront_braid" && braid.Mesh->VertexCount % 3 == 0 &&
                      braid.Materials.front()->Floats.contains("IndependentHair"),
                  "three-strand braid missing");
            int count = braid.Mesh->VertexCount / 3;
            for (int i = 0; i < braid.Mesh->VertexCount; ++i)
                Check(braid.Mesh->Read(13, i, 0) == Rig::Head && std::isfinite(braid.Mesh->Read(0, i, 1)) &&
                          std::isfinite(braid.Mesh->Read(1, i, 1)),
                      "braid attachment or geometry invalid");
            Check(std::abs(braid.Mesh->Read(0, 0, 0) - braid.Mesh->Read(0, count, 0)) +
                          std::abs(braid.Mesh->Read(0, 0, 1) - braid.Mesh->Read(0, count, 1)) >
                      .0001f,
                  "strands overlap");
        }
        for (auto [key, bone] : {std::pair{"N_Knee_R", Rig::LeftArm + 4}, std::pair{"N_Knee_L", Rig::RightArm + 4},
                                 std::pair{"N_Head_top", Rig::Head}, std::pair{"N_Waist", 0}})
        {
            NativeSceneRenderer badge;
            BuildPatch(badge, rig, mount(key), 1.f, patch);
            Check(badge.Diffuse == patch && badge.Mesh->VertexCount > 200, "attached patch missing");
            for (int i = 0; i < badge.Mesh->VertexCount; ++i)
                Check(badge.Mesh->Read(13, i, 0) == bone && badge.Mesh->Read(12, i, 0) == 1,
                      "card patch attached to the wrong joint");
        }
        NativeSceneRenderer arm, bag;
        BuildArmband(arm, rig, mount("N_Arm_L"));
        BuildShoulderBag(bag, rig, mount("N_Shoulder_R"));
        Check(arm.Mesh->Read(13, 0, 0) == Rig::RightArm, "armband attached on the wrong side");
        NativeSceneNode anchor("ct_hairB", "ct_hairB");
        rig.BackHair = int(rig.Bones.size());
        rig.Bones.push_back(&anchor);
        rig.Rest.push_back(rig.Rest.at(Rig::Head));
        BuildLayeredHair(hair, rig, head, {}, true, false);
        GpuTextureData strands;
        strands.Format = 4;
        strands.Width = 2;
        strands.Height = 1;
        strands.Bytes = {255, 0, 0, 0, 45, 112, 195, 255};
        NativeSceneRenderer roots;
        BuildHairline(roots, rig, head, {}, strands);
        Check(roots.Diffuse && roots.Diffuse->Bytes[2] > roots.Diffuse->Bytes[1] &&
                  roots.Diffuse->Bytes[1] > roots.Diffuse->Bytes[0],
              "hairline inherited the color of transparent pixels");
        Parameter hairData;
        auto &bundles = hairData.Children.emplace_back();
        bundles.Name = "dictBundle";
        auto &move = bundles.Children.emplace_back().Children.emplace_back();
        move.Name = "moveRate";
        move.Children.resize(3);
        auto tied = [&](float lateral)
        {
            NativeSceneRenderer tiedHair;
            move.Children.front().Number = lateral;
            BuildLayeredHair(tiedHair, rig, head, hairData, true, false);
            return tiedHair.Mesh;
        };
        auto leftBundle = tied(.16f), rightBundle = tied(.84f);
        Check(leftBundle->VertexCount == rightBundle->VertexCount && leftBundle->VertexCount > hair.Mesh->VertexCount,
              "missing gathered rear hair");
        int moved = 0;
        for (int i = 0; i < leftBundle->VertexCount; ++i)
            if (rightBundle->Read(0, i, 0) - leftBundle->Read(0, i, 0) > .02f)
                ++moved;
        Check(moved > 100 && moved < hair.Mesh->VertexCount,
              "single bundle ignored its card offset or moved the fringe");
        NativeSceneRenderer twin;
        auto pair = hairData;
        pair.Children.front().Children.resize(2);
        BuildLayeredHair(twin, rig, head, pair, false, false);
        bool leftTip = false, rightTip = false;
        for (int i = 0; i < twin.Mesh->VertexCount; ++i)
            if (twin.Mesh->Read(0, i, 1) < rig.Rest[Rig::Head].y - 4.f)
            {
                leftTip |= twin.Mesh->Read(0, i, 0) < -.45f;
                rightTip |= twin.Mesh->Read(0, i, 0) > .45f;
            }
        Check(leftTip && rightTip, "one side of the twin tails is missing");
        NativeSceneRenderer sideLocks, adjusted;
        auto split = hairData;
        auto &locks = split.Children.front().Children;
        locks.resize(3);
        locks[1] = locks[0];
        locks[2] = locks[0];
        BuildPartedFringe(sideLocks, rig, head, split);
        locks[1].Children.front().Children.front().Number = .15f;
        BuildPartedFringe(adjusted, rig, head, split);
        Check(sideLocks.Mesh->VertexCount > fringe.Mesh->VertexCount &&
                  sideLocks.Mesh->VertexCount == adjusted.Mesh->VertexCount, "missing side hair");
        int changed = 0;
        for (int i = 0; i < sideLocks.Mesh->VertexCount; ++i)
            if (std::abs(sideLocks.Mesh->Read(0, i, 0) - adjusted.Mesh->Read(0, i, 0)) > .001f)
            {
                Check(sideLocks.Mesh->Read(0, i, 0) > 0.f, "left lock affected the opposite side");
                ++changed;
            }
        Check(changed > 100, "side lock did not follow its own control point");
        auto style = split;
        auto &spec = style.Children.emplace_back();
        spec.Name = "specular";
        for (float c : {.125f, .25f, .875f})
            spec.Children.emplace_back().Number = c;
        auto &metal = style.Children.emplace_back();
        metal.Name = "metallic";
        metal.Number = .625;
        auto &smooth = style.Children.emplace_back();
        smooth.Name = "smoothness";
        smooth.Number = .375;
        auto &id = style.Children.emplace_back();
        id.Name = "id";
        id.Number = 4;
        Check(FrontShape(style) == FrontStyle::Center, "split fringe missing");
        NativeSceneRenderer centerLocks, straightLocks, sweptLocks;
        BuildFrontHair(centerLocks, rig, head, style, FrontShape(style));
        id.Number = 17;
        Check(FrontShape(style) == FrontStyle::Straight, "straight fringe missing");
        BuildFrontHair(straightLocks, rig, head, style, FrontShape(style));
        id.Number = 52;
        Check(FrontShape(style) == FrontStyle::Swept, "swept fringe missing");
        BuildFrontHair(sweptLocks, rig, head, style, FrontShape(style));
        id.Number = 0;
        Check(FrontShape(style) == FrontStyle::None, "adding hair to an empty slot");
        auto &hairMaterial = *centerLocks.Materials.front();
        auto shine = hairMaterial.Colors.at("IndependentHairSpecular");
        Check(shine.x == .125f && shine.y == .25f && shine.z == .875f && shine.w == .375f &&
                  hairMaterial.Floats.at("IndependentHairMetal") == .625f, "fringe lost specular settings");
        Check(centerLocks.Mesh->VertexBytes != straightLocks.Mesh->VertexBytes &&
                  straightLocks.Mesh->VertexBytes != sweptLocks.Mesh->VertexBytes, "fringe shapes are identical");
        NativeSceneRenderer bob, gathered, curls, shifted;
        for (auto &lock : locks)
        {
            auto &values = lock.Children.front().Children;
            values[0].Number = values[2].Number = 1. / 3;
            values[1].Number = 3. / 13;
        }
        BuildLayeredHair(bob, rig, head, split, true, false, HairShape::Bob, .7f);
        BuildLayeredHair(gathered, rig, head, split, true, false, HairShape::Gathered);
        BuildLayeredHair(curls, rig, head, split, false, false, HairShape::TwinCurls);
        // 额前按发束透光，内衬与后发不应继承同一系数。不同发型共用的第一组 UV 保持原有布局。
        for (auto *renderer : {&bob, &gathered})
        {
            const auto &m = *renderer->Mesh;
            Check(renderer->Materials[0]->Floats.at("IndependentLocks") == 2 &&
                      m.StreamOffsets.size() == 2 && m.StreamStrides.back() == 1,
                  "layered fringe lost its opacity stream");
            int opaque = 0, partial = 0, wisps = 0;
            for (int i = 0; i < m.VertexCount; ++i)
            {
                float weight = m.Read(5, i, 0);
                Check(weight >= 0 && weight <= 1, "invalid fringe opacity weight");
                if (weight == 0)
                    ++opaque;
                else if (weight < .52f)
                    ++partial;
                else
                    ++wisps;
            }
            Check(std::min({opaque, partial, wisps}) > 1000, "fringe and scalp share one coverage level");
        }
        Check(curls.Mesh->StreamOffsets.size() == 1 && curls.Mesh->Read(5, 0, 0) == 0,
              "a hairstyle without bangs retained an opacity stream");
        locks[1].Children.front().Children.front().Number = .67f;
        BuildLayeredHair(shifted, rig, head, split, false, false, HairShape::TwinCurls);
        Check(curls.Mesh->VertexCount == shifted.Mesh->VertexCount, "changing the tie altered the topology");
        int affected = 0;
        for (int i = 0; i < curls.Mesh->VertexCount; ++i)
        {
            float x = curls.Mesh->Read(0, i, 0);
            if (std::abs(x - shifted.Mesh->Read(0, i, 0)) > .001f)
            {
                Check(x > 0, "moving a tie displaced the scalp or opposite tail");
                ++affected;
            }
        }
        Check(affected > 1000, "lateral tie did not move the attached locks");
        for (auto part : {&bodice, &skirt, &cuffs, &crest, &hair, &cap, &fringe, &jersey, &pleats, &sneakers, &twin, &roots,
                          &arm, &bag, &bob, &gathered, &curls, &centerLocks, &straightLocks, &sweptLocks})
        {
            auto &m = *part->Mesh;
            m.Validate();
            Check(m.VertexCount > 500 && part->Diffuse && !part->Diffuse->Bytes.empty(), "empty generated part");
            bool left = false, right = false, root = false, back = false;
            for (int i = 0; i < m.VertexCount; ++i)
            {
                float total = 0;
                for (int j = 0; j < 3; ++j)
                    Check(std::isfinite(m.Read(0, i, j)) && std::isfinite(m.Read(1, i, j)),
                          "invalid generated shape or normals");
                for (int j = 0; j < 4; ++j)
                {
                    auto weight = m.Read(12, i, j);
                    auto index = m.Read(13, i, j);
                    Check(weight >= 0 && index >= 0 && index < part->Bones.size(), "invalid attachment");
                    if (weight > .01f)
                    {
                        if (part == &bodice)
                            Check(index >= 1 && index <= 3, "bodice pulled by arm or head");
                        left |= index == Rig::LeftArm;
                        right |= index == Rig::RightArm;
                        root |= index == Rig::Head;
                        back |= index == rig.BackHair;
                        if (part == &crest || part == &cap || part == &fringe || part == &roots ||
                            part == &centerLocks || part == &straightLocks || part == &sweptLocks)
                            Check(index == Rig::Head, "ornament not attached to the head");
                    }
                    total += weight;
                }
                Check(std::abs(1 - total) < .0001f, "generated geometry has unnormalized weights");
            }
            if (part == &cuffs)
                Check(left && right, "cuffs do not follow both arms");
            if (part == &hair || part == &bob || part == &gathered || part == &curls)
                Check(root && back, "scalp and back hair are not independently attached");
        }
    }

    void CheckRibbonHints(const fs::path &directory)
    {
        auto source = directory / "hair-trim.png";
        Bytes pixels(96 * 128 * 4);
        auto mark = [&](int x)
        {
            for (int y = 15; y <= 19; ++y)
                for (int j = x; j < x + 5; ++j)
                {
                    auto p = pixels.data() + 4 * (y * 96 + j);
                    p[0] = p[1] = 12;
                    p[2] = 184;
                    p[3] = 255;
                }
            SavePng(source, 96, 128, pixels);
            return independent::ReadCostumeHints(hs2::ReadFile(source)).Ribbon;
        };
        Check(mark(26).x == 0, "single portrait accent created a pair of pins");
        auto ribbon = mark(65);
        Check(ribbon.x > .8f && ribbon.y < .09f && ribbon.z < .09f, "paired accent lost its dye");
        Check(mark(45).x == 0, "solid hair color was used for missing pins");
    }

    void CheckFacePaint(const fs::path &directory)
    {
        auto source = directory / "paint-check.png";
        Bytes pixels(1024 * 1024 * 4);
        auto mark = [&](int x, int y, int color)
        {
            for (int row = y - 14; row <= y + 14; ++row)
                for (int col = x - 14; col <= x + 14; ++col)
                {
                    auto *p = pixels.data() + (row * 1024 + col) * 4;
                    p[color] = 255;
                    p[3] = 128;
                }
        };
        mark(512, 263, 2);
        SavePng(source, 1024, 1024, pixels);
        CharacterDefinition def;
        def.Overlays.push_back({2, {}, false, EmbeddedTextureReference{source, 0, 0}});
        GpuTextureData result;
        result.Width = result.Height = 1024;
        result.Format = 4;
        result.Bytes.resize(1024 * 1024 * 4);
        std::shared_ptr<GpuTextureData> paint;
        auto apply = [&]
        {
            independent::ApplyLayers(result, def, "head", 0, independent::TextureLayout::Builtin, {}, &paint);
        };
        apply();
        Check(paint && paint->Width == 320 && paint->Height == 352 && !paint->Srgb && paint->Name == "face_paint",
              "forehead mark did not get its own coverage map");
        size_t offset = ((529 - 352) * 320 + (789 - 704)) * 4;
        Check(paint->Bytes.at(offset) == 128 && paint->Bytes.at(offset + 3) == 128 &&
                  result.Bytes.at((529 * 1024 + 789) * 4) == 128,
              "forehead paint lost opacity or moved to the wrong side of the atlas");
        mark(638, 480, 0);
        for (int y = 501; y <= 507; ++y)
            for (int x = 617; x <= 624; ++x)
            {
                auto p = pixels.data() + (y * 1024 + x) * 4;
                p[1] = p[3] = 255;
            }
        SavePng(source, 1024, 1024, pixels);
        def.Overlays.front().Type = 4;
        apply();
        Check(paint && paint->Name == "face_makeup" &&
                  paint->Bytes.at(((564 - 352) * 320 + (860 - 704)) * 4 + 2) == 128 &&
                  paint->Bytes.at(((494 - 352) * 320 + (860 - 704)) * 4 + 2) == 0,
              "eye makeup was mirrored or blended twice");
        auto rim = ((564 - 352) * 320 + (866 - 704)) * 4;
        Check(paint->Bytes.at(rim + 1) >= 96 && paint->Bytes.at(rim + 1) == paint->Bytes.at(rim + 3),
              "small lower lid markings moved under the lash line or lost coverage");
        // Exercise the scaler in both directions, including a zero-opacity background with nonzero RGB.
        for (int size : {512, 2048})
        {
            Bytes scaled(size_t(size) * size * 4);
            for (int y = 0; y < size; ++y)
                for (int x = 0; x < size; ++x)
                {
                    auto p = scaled.data() + (size_t(y) * size + x) * 4;
                    if (x > size / 2)
                    {
                        p[2] = 255;
                        p[3] = 128;
                    }
                    else
                        p[0] = 255;
                }
            SavePng(source, size, size, scaled);
            apply();
            const auto &image = paint->Bytes;
            auto left = ((494 - 352) * 320 + (860 - 704)) * 4;
            Check(image.at(left) == 0 && image.at(left + 2) == 0 && image.at(left + 3) == 0 &&
                      image.at(rim) == 128 && image.at(rim + 1) == 0 && image.at(rim + 2) == 0 &&
                      image.at(rim + 3) == 128,
                  "resizing premultiplied face paint swapped red and blue or lost coverage");
        }
        def.Overlays.clear();
        apply();
        Check(!paint, "face paint carried over to the next character");
        fs::remove(source);
    }

    void CheckIndependentRig(const fs::path &runtime, const fs::path &data, const CharacterDocument &doc)
    {
        AppSettings settings;
        auto ctx = ResourceContext::Resolve(settings, data, runtime);
        ctx.Initialize(data);
        auto brokenProfile = ctx.Library / "Assets/Maker/profile.json";
        WriteJson(brokenProfile, {{"format", "hs2manager-maker"}, {"version", 1}});
        auto before = HashFile(brokenProfile);
        auto maker = brokenProfile.parent_path();
        fs::create_directories(maker / "Bundles/list/characustom");
        for (auto name :
             {"Bundles/chara/oo_base.unity3d", "Scene/globalgamemanagers", "Types/Assembly-CSharp.types", "rig.shapes"})
            WriteAtomic(maker / name, Bytes{1, 2, 3});
        NativeCharacterService service(ctx.Library, data, runtime / "classdata.tpk");
        auto prepared = service.Prepare({}, &doc);
        auto &scene = *prepared.Scene;
        Check(scene.Definition->Standalone && service.Catalog().Builtin() && !scene.Diagnostics.empty() &&
                  HashFile(brokenProfile) == before,
              "even a complete legacy manifest should not replace the standalone scene");
        Check(!fs::exists(ctx.Library / "abdata") && !fs::exists(ctx.Library / "HoneySelect2_Data"),
              "independent preview accessed game directory");
        auto find = [&](const std::string &role, int slot)
        {
            for (auto &r : scene.Renderers)
                if (r->Role == role && r->Slot == slot)
                    return r;
            throw std::runtime_error("missing independent renderer " + role);
        };
        auto model = find("body", 0);
        auto &mesh = *model->Mesh;
        auto browHeight = [&](float thickness)
        {
            auto edit = doc.WithValue("face.eyebrowLayout[3]", thickness);
            auto adjusted = service.Prepare({}, &edit);
            for (auto &r : adjusted.Scene->Renderers)
                if (r->Role == "face" && r->Slot == 1)
                {
                    auto &brow = *r->Mesh;
                    float low = brow.Read(0, 0, 1), high = low;
                    for (int i = 1; i < brow.VertexCount; ++i)
                    {
                        low = std::min(low, brow.Read(0, i, 1));
                        high = std::max(high, brow.Read(0, i, 1));
                    }
                    return high - low;
                }
            throw std::runtime_error("missing brow mesh");
        };
        Check(browHeight(.9f) > browHeight(.1f) * 1.1f, "brow thickness edit lost in preview");
        // 前额主要随上半脸滑块移动，下巴和后脑只保留小幅整体跟随。
        auto forehead = [&](float value)
        {
            auto custom = doc.WithValue("face.shapeValueFace[1]", value);
            auto figure = service.Prepare({}, &custom);
            for (const auto &r : figure.Scene->Renderers)
                if (r->Role == "head")
                {
                    auto &headMesh = *r->Mesh;
                    float upper = 0, lower = 0;
                    int upperCount = 0, lowerCount = 0;
                    for (int i = 0; i < headMesh.VertexCount; ++i)
                    {
                        float u = 1024 * headMesh.Read(4, i, 0);
                        if (std::abs(1024 * headMesh.Read(4, i, 1) - 529) > 30)
                            continue;
                        if (u > 842 && u < 851)
                        {
                            upper += headMesh.Read(0, i, 2);
                            ++upperCount;
                        }
                        if (u > 950 && u < 967)
                        {
                            lower += headMesh.Read(0, i, 2);
                            ++lowerCount;
                        }
                    }
                    Check(upperCount && lowerCount, "missing brow or chin sample");
                    return Vector2{upper / upperCount, lower / lowerCount};
                }
            throw std::runtime_error("missing head for depth control");
        };
        auto shallow = forehead(.05f), deep = forehead(.95f);
        auto atBrow = deep.x - shallow.x, atChin = deep.y - shallow.y;
        Check(atBrow > .03f && atBrow > atChin + .019f && std::abs(atChin) < .065f,
              "upper-face depth edit moved the entire head or lost the brow adjustment");
        // 细分后的共享边既要重合，也要有连续的表面法线。
        auto vectorAt = [](const GpuMeshData &m, int channel, int index)
        {
            return std::array{m.Read(channel, index, 0), m.Read(channel, index, 1), m.Read(channel, index, 2)};
        };
        auto &head = *find("head", 0)->Mesh;
        std::map<std::array<float, 3>, std::array<float, 3>> seam;
        for (int i = 0; i < head.VertexCount; ++i)
            seam.emplace(vectorAt(head, 0, i), vectorAt(head, 1, i));
        int shared = 0;
        for (int i = 0; i < mesh.VertexCount; ++i)
            if (auto it = seam.find(vectorAt(mesh, 0, i)); it != seam.end())
            {
                auto normal = vectorAt(mesh, 1, i);
                for (int axis = 0; axis < 3; ++axis)
                    Check(std::abs(it->second[axis] - normal[axis]) < .0001f, "neck normal discontinuity");
                ++shared;
            }
        Check(shared > 60, "subdivided neck edges do not coincide");
        int blended = 0;
        for (int i = 0; i < mesh.VertexCount; ++i)
        {
            float total = 0;
            for (int k = 0; k < 4; ++k)
            {
                auto weight = mesh.Read(12, i, k);
                auto index = mesh.Read(13, i, k);
                Check(weight >= 0 && index >= 0 && index < model->Bones.size(), "invalid builtin skin index");
                total += weight;
            }
            Check(std::abs(1 - total) < .0001f, "unnormalized builtin weights");
            if (mesh.Read(12, i, 1) > .05f)
                ++blended;
        }
        Check(blended > 100, "rigid skinning at joints");
        NativeCharacterRuntime player(prepared.Scene, prepared.Assets);
        player.Update(0);
        auto hand = scene.Bones.at("cf_J_Hand_L");
        auto y = hand->Position().y;
        player.Motion({"builtin", "wave"});
        player.Update(.7f);
        Check(hand->Position().y > y + 2, "wave did not move hand");
        player.Motion({"builtin", "idle"});
        player.Update(2.4f);
        auto blink = [&](auto renderer)
        {
            return !renderer->BlendWeights.empty() && renderer->Mesh->BlendShapes.back().Name == "Blink" &&
                   renderer->BlendWeights.back() > 95;
        };
        Check(blink(find("head", 0)) && blink(find("face", 2)), "blink detached from eyelashes");
        model->GlowLayer = std::make_shared<NativeGlowLayer>();
        player.Update(.625f);
        Check(model->MaterialTime == .625f, "scrolling material did not follow playback");
        player.Update(0);
        Check(model->MaterialTime == 0, "scrolling material accumulated time across seeks");
        model->GlowLayer.reset();
        Check(std::abs(hand->Position().y - y) < .001f, "wave pose persisted after reset");
        auto idleSpine = scene.Bones.at("cf_J_Spine02"), knee = scene.Bones.at("cf_J_LegLow01_L");
        auto back = idleSpine->LocalPosition(), calf = knee->LocalPosition();
        auto shoulderMount = scene.Bones.at("N_Back"), beltMount = scene.Bones.at("N_Waist_b");
        Check(shoulderMount->Parent() == idleSpine && beltMount->Parent() == scene.Bones.at("cf_J_Hips"),
              "back and belt attachments shared the same pivot");
        auto wing = shoulderMount->TransformPoint({3, -1, 0}), tail = beltMount->TransformPoint({0, -4, -2});
        player.Motion({"builtin", "mannequin"});
        player.Update(0);
        Check(std::abs(shoulderMount->LocalRotation().z) < .0001f &&
                  std::abs(beltMount->LocalRotation().z) < .0001f,
              "mannequin inherited a tilted attachment");
        Check(std::abs(idleSpine->LocalPosition().y - back.y) > .01f, "static pose retained the idle spine offset");
        player.Motion({"builtin", "idle"});
        for (int i = 0; i < 12; ++i)
            player.Update(i * .21f);
        player.Update(0);
        Check(std::abs(idleSpine->LocalPosition().y - back.y) < .0001f &&
                  std::abs(knee->LocalPosition().x - calf.x) < .0001f && std::abs(hand->Position().y - y) < .001f,
              "weight shift accumulated across animation frames");
        Check(std::abs(shoulderMount->TransformPoint({3, -1, 0}).y - wing.y) < .0001f &&
                  std::abs(beltMount->TransformPoint({0, -4, -2}).x - tail.x) < .0001f &&
                  shoulderMount->LocalRotation().z < 0 && beltMount->LocalRotation().z > 0,
              "accessory pose drifted when seeking or did not restore its lean");
        scene.Definition->EyeOpenMax = .6f;
        player.Update(.4f);
        Check(std::abs(find("head", 0)->BlendWeights.back() - 40) < .01f, "eye opening override ignored");
        scene.Definition->EyeOpenMax = 1;
        auto hosiery = doc.WithValue("clothes.parts[5].id", independent::Tights)
                           .WithValue("clothes.parts[3].id", independent::StrapShorts);
        auto layered = service.Prepare({}, &hosiery);
        bool toggled = false, shorts = false;
        for (auto &r : layered.Scene->Renderers)
            if (r->Mesh->Name == "strap_shorts")
            {
                auto &cloth = *r->Diffuse;
                shorts = cloth.Width == 256 && cloth.Height == 256 && cloth.Bytes[3] == 0 &&
                         cloth.Bytes[4 * 95 + 3] == 255 && cloth.Bytes[4 * (128 * 256 + 170) + 3] == 255;
            }
            else if (r->Mesh->Name == "tights")
            {
                Check(!r->Visible(), "tights overlap full length jeans");
                layered.Scene->Definition->Visibility = {1, true};
                ApplyCharacterVisibility(*layered.Scene);
                toggled = r->Visible() && r->Mesh->IndexBytes.size() > 8192;
            }
        Check(toggled && shorts, "layered legwear missing after clothing state change");
        auto skirt = hosiery.WithValue("clothes.parts[1].id", 3);
        auto skirted = service.Prepare({}, &skirt);
        auto innerVisible = [&](int slot)
        {
            return std::any_of(skirted.Scene->Renderers.begin(), skirted.Scene->Renderers.end(),
                               [&](const auto &r)
                               {
                                   return r->Role == "clothes" && r->Slot == slot && r->Visible();
                               });
        };
        Check(!innerVisible(3) && innerVisible(5), "wrong inner layer visible with builtin skirt");
        auto patterned = skirt.WithValue("clothes.parts[5].id", independent::MeshTights)
                             .WithValue("clothes.parts[5].colorInfo[0].baseColor[0]", 0.f)
                             .WithValue("clothes.parts[5].colorInfo[0].baseColor[3]", 1.f);
        auto woven = service.Prepare({}, &patterned);
        Check(std::any_of(woven.Scene->Renderers.begin(), woven.Scene->Renderers.end(),
                          [](const auto &r)
                          {
                              if (r->Role != "clothes" || r->Slot != 5 || !r->Visible() || !r->Diffuse)
                                  return false;
                              auto &t = *r->Diffuse;
                              return t.Width == 1024 && t.Height == 1024 && t.Bytes.size() == 4 * 1024 * 1024 &&
                                     t.Bytes[0] < t.Bytes[32] && t.Bytes[3] == 255 && t.Bytes[35] == 255;
                          }),
              "independent patterned tights lack threads or lining");
        skirted.Scene->Definition->Visibility = {1, true};
        ApplyCharacterVisibility(*skirted.Scene);
        Check(innerVisible(3) && innerVisible(5), "skirt permanently removed the inner layer");
        auto pieces = doc.WithValue("clothes.parts[2].id", 4)
                          .WithValue("clothes.parts[3].id", 8)
                          .WithValue("clothes.parts[6].id", independent::LongSocks)
                          .WithValue("clothes.parts[2].colorInfo[0].baseColor[0]", .1f)
                          .WithValue("clothes.parts[2].colorInfo[0].baseColor[1]", .8f)
                          .WithValue("clothes.parts[6].colorInfo[0].baseColor[3]", .57f);
        auto arranged = service.Prepare({}, &pieces);
        auto lining = [&](int slot, std::string_view name)
        {
            for (auto &r : arranged.Scene->Renderers)
                if (r->Role == "clothes" && r->Slot == slot && r->Mesh->Name == name)
                    return r;
            throw std::runtime_error("independent fabric layer was not created");
        };
        auto top = lining(2, "camisole"), bottom = lining(3, "under_shorts"), socks = lining(6, "long_socks");
        for (auto &r : {top, bottom, socks})
        {
            Check(!r->Visible() && r->Mesh->VertexCount > 200 && !r->Mesh->BindPoses.empty() &&
                      r->Diffuse->Height == 512 && r->Diffuse->Bytes[3] == 0,
                  "undergarment overlapped the outer outfit or lacked a skinned surface");
        }
        arranged.Scene->Definition->Visibility = {1, true};
        ApplyCharacterVisibility(*arranged.Scene);
        Check(top->Visible() && bottom->Visible() && socks->Visible(), "inner clothing did not follow layer visibility");
        auto collared = pieces.WithValue("clothes.parts[2].id", 211);
        auto formal = service.Prepare({}, &collared);
        int collars = 0;
        for (auto &r : formal.Scene->Renderers)
            if (r->Role == "clothes" && r->Slot == 2 && r->Mesh->Name == "camisole")
            {
                Check(!r->Visible() && r->Diffuse && r->Diffuse->Bytes.at(4 * (414 * 512 + 119) + 3) == 255,
                      "stand collar lost layer visibility or cloth texture");
                int rim = 0;
                for (int i = 0; i < r->Mesh->VertexCount; ++i)
                {
                    if (r->Mesh->Read(4, i, 1) < .8f)
                        continue;
                    float weight = 0;
                    for (int j = 0; j < 4; ++j)
                    {
                        auto k = int(r->Mesh->Read(13, i, j));
                        if (k == 2 || k == 3)
                            weight += r->Mesh->Read(12, i, j);
                    }
                    Check(std::abs(1 - weight) < .001f, "collar lost neck and spine weights");
                    ++rim;
                }
                Check(rim > 700, "missing collar rim");
                ++collars;
            }
        Check(collars == 1, "stand collar duplicated or missing");
        auto fabric = top->Diffuse->Bytes.data() + 4 * (186 * 512 + 110);
        Check(fabric[3] == 255 && fabric[1] > fabric[0] + 50 && bottom->Diffuse->Bytes[4 * (288 * 512 + 64) + 3] == 255,
              "independent sewing pattern or card dye was lost");
        Check(socks->Diffuse->Width == 64 && socks->Diffuse->Bytes[4 * 64 * 47 + 3] == 0 &&
                  socks->Diffuse->Bytes[4 * 64 * 48 + 3] == 255 &&
                  socks->Materials.front()->Floats.contains("IndependentHosiery"),
              "long socks lost the cuff or fabric finish");
        independent::Surface surface;
        surface.Material = std::make_shared<GpuMaterialData>();
        surface.Material->Name = " coat (Instance)";
        CharacterDefinition edits;
        MaterialEdit edit;
        edit.Slot = 2;
        edit.ObjectType = 1;
        edit.Kind = "color";
        edit.Name = "coat";
        edit.Property = "_Color";
        edit.Values = {.7f, .3f, .1f, 1.f};
        edits.MaterialEdits.push_back(edit);
        edit.Kind = "float";
        edit.Property = "_Glossiness";
        edit.Number = .8f;
        edits.MaterialEdits.push_back(edit);
        edit.Property = "_Cutoff";
        edit.Number = .013f;
        edits.MaterialEdits.push_back(edit);
        edit.Property = "_ExGloss";
        edit.Number = .56f;
        edits.MaterialEdits.push_back(edit);
        edit.Property = "_EmissionStrength";
        edit.Number = 7.f;
        edits.MaterialEdits.push_back(edit);
        edit.Property = "_Translucency";
        edit.Number = 7.4f;
        edits.MaterialEdits.push_back(edit);
        edit.Property = "_TransDirect";
        edit.Number = 1.4f;
        edits.MaterialEdits.push_back(edit);
        edit.Property = "_DitherSwitch";
        edit.Number = -.13f;
        edits.MaterialEdits.push_back(edit);
        edit.Property = "_TransmissionStrength";
        edit.Number = 3.4f;
        edits.MaterialEdits.push_back(edit);
        edit.Property = "_Mode";
        edit.Number = 1;
        edits.MaterialEdits.push_back(edit);
        edit.Kind = "texture";
        edit.Property = "_MainTex";
        CheckRibbonHints(data);
        CheckFacePaint(data);
        edit.Texture = EmbeddedTextureReference{ctx.Builtin / "female.png", 0, 0};
        edits.MaterialEdits.push_back(edit);
        {
            CharacterDefinition strand;
            auto replacement = edit;
            replacement.Name = "short_locks";
            replacement.ObjectType = 3;
            replacement.Slot = 1;
            strand.MaterialEdits = {replacement};
            auto mat = std::make_shared<GpuMaterialData>();
            mat->Name = "short_locks (Instance)";
            mat->Floats["_HighLight"] = 1.f;
            auto tex = std::make_shared<GpuTextureData>();
            independent::Surface locks{tex, mat, {}, {}, {}};
            Check(!independent::ApplyStrandTexture(*tex, *mat, strand, 0) && tex->Bytes.empty(),
                  "unrelated strand texture applied to another hair slot");
            Check(independent::ApplyStrandTexture(*tex, *mat, strand, 1) && !tex->Bytes.empty(),
                  "strand texture from card unavailable during dye");
            independent::ApplyHairDye(*tex, nullptr, *mat, {}, strand, "hair", 1, -1);
            auto pixels = tex->Bytes;
            independent::ApplyMaterialEdits(locks, strand, "hair", 1);
            Check(locks.Texture == tex && pixels == tex->Bytes, "raw override replaced dyed strands");
            strand.MaterialEdits[0].Texture = EmbeddedTextureReference{data / "missing-strands.png", 0, 0};
            Check(!independent::ApplyStrandTexture(*tex, *mat, strand, 1) && !strand.Diagnostics.empty() &&
                      pixels == tex->Bytes,
                  "invalid strand texture erased valid material");
        }
        {
            CharacterDefinition card;
            independent::Surface gem;
            gem.Material = std::make_shared<GpuMaterialData>();
            gem.Material->Name = "cut";
            auto &p = gem.Material->Floats;
            p = {{"_ReflectInt", 2.f}, {"_RefractInt", 2.f}, {"_BumpScale", 1.f}, {"_IOR", 1.f}};
            auto change = [&](const char *key, float value)
            {
                MaterialEdit f;
                f.Name = "cut";
                f.Slot = 1;
                f.ObjectType = 2;
                f.Kind = "float";
                f.Property = key;
                f.Number = value;
                card.MaterialEdits.push_back(f);
            };
            change("_ReflectInt", 9);
            change("_RefractInt", -2);
            change("_BumpScale", .12f);
            change("_IOR", 1.49f);
            change("_Reflect2Strenth", 1.f);
            change("_BumpScale", std::numeric_limits<float>::infinity());
            independent::ApplyMaterialEdits(gem, card, "accessory", 0);
            Check(p.at("_ReflectInt") == 2, "crystal edit leaked to another slot");
            independent::ApplyMaterialEdits(gem, card, "accessory", 1);
            Check(p.at("_ReflectInt") == 4 && p.at("_RefractInt") == 0 && p.at("_BumpScale") == .12f &&
                      p.at("_IOR") == 1.49f && !p.contains("_Reflect2Strenth"),
                  "crystal material overrides did not preserve layer properties");
            change("_NormalScale", 0.f);
            auto shader = card.MaterialEdits.back();
            shader.Kind = "shader";
            shader.Text = "AIT/Clothes";
            card.MaterialEdits.push_back(shader);
            independent::ApplyMaterialEdits(gem, card, "accessory", 1);
            Check(p.at("_BumpScale") == 0 && p.contains("IndependentCoatedFabric"),
                  "shader switch missed the new normal strength");
            card.MaterialEdits.back().Text = "AIT/main standard2 studio alpha";
            independent::ApplyMaterialEdits(gem, card, "accessory", 1);
            Check(p.contains("IndependentStudioSurface") && !p.contains("IndependentCoatedFabric"),
                  "alpha shader kept the previous coating");
        }
        independent::ApplyMaterialEdits(surface, edits, "clothes", 0);
        Check(!surface.Texture && surface.Material->Colors.empty(), "wrong material edited");
        independent::ApplyMaterialEdits(surface, edits, "clothes", 2);
        Check(surface.Material->Floats.at("IndependentCutoff") == .013f &&
                  surface.Material->Floats.at("IndependentExtraGloss") == .56f &&
                  surface.Material->Floats.at("IndependentEmission") == 4.f &&
                  surface.Material->Floats.at("_Translucency") == 7.4f &&
                  surface.Material->Floats.at("_TransDirect") == 1.f &&
                  surface.Material->Floats.at("_DitherSwitch") == 0.f &&
                  surface.Material->Floats.at("_TransmissionStrength") == 2.f &&
                  surface.Material->Floats.at("_Mode") == 1,
              "per-slot material settings were lost or unclamped");
        Check(surface.Texture && surface.Texture->Width == 504 && surface.Texture->Height == 704 &&
                  surface.Material->Colors.at("_Color").x == .7f &&
                  surface.Material->Floats.at("IndependentGloss") == .8f,
              "embedded material overrides ignored");
        auto picture = independent::ImageLayer(*edit.Texture, independent::TextureLayout::Builtin);
        auto stride = picture.Width * 4;
        Check(picture.Bytes != surface.Texture->Bytes, "test texture must have distinct top and bottom rows");
        for (int rowIndex = 0; rowIndex < picture.Height; ++rowIndex)
        {
            auto row = picture.Bytes.begin() + stride * rowIndex;
            Check(std::equal(row, row + stride, surface.Texture->Bytes.begin() + stride * (picture.Height - 1 - rowIndex)),
                  "embedded texture does not use the MOD mesh UV orientation");
        }
        float layout = 3;
        for (auto property : {"_MetGlossAndAO", "_MetallicRoughMap", "_RMA", "_MetallicSmoothnessMap"})
        {
            edit.Property = property;
            edits.MaterialEdits = {edit};
            independent::ApplyMaterialEdits(surface, edits, "clothes", 2);
            Check(surface.Properties && !surface.Properties->Srgb &&
                      surface.Properties->Bytes == surface.Texture->Bytes &&
                      surface.Material->Floats.at("IndependentSurfaceChannels") == layout,
                  "packed channels, color space or texture orientation lost");
            ++layout;
        }
        edit.Property = "_MetallicGlossMap";
        edits.MaterialEdits = {edit};
        independent::ApplyMaterialEdits(surface, edits, "clothes", 2);
        Check(surface.Properties && !surface.Material->Floats.contains("IndependentSurfaceChannels"),
              "original channel layout remained after a standard material override");
        edit.Property = "_OcclusionMap";
        edits.MaterialEdits = {edit};
        edit.Kind = "float";
        edit.Property = "_OcclusionStrength";
        edit.Number = 3;
        edits.MaterialEdits.push_back(edit);
        independent::ApplyMaterialEdits(surface, edits, "clothes", 2);
        Check(surface.Finish && surface.Finish->Width == 504 && surface.Finish->Height == 512 &&
                  !surface.Finish->Srgb && surface.Finish->Bytes[2] == 255 - surface.Texture->Bytes[1] &&
                  surface.Material->Floats.at("_OcclusionStrength") == 1.f &&
                  surface.Material->Floats.contains("IndependentOcclusionOnly"),
              "occlusion did not preserve independent color and material controls");
        {
            auto packedCloth = surface;
            packedCloth.Material = std::make_shared<GpuMaterialData>(*surface.Material);
            packedCloth.Normal = packedCloth.Properties;
            packedCloth.Properties.reset();
            auto &f = packedCloth.Material->Floats;
            auto &detail = packedCloth.Material->Textures["_DetailGlossMap"];
            detail.Texture.PathId = 19;
            f["_DetailGlossScale"] = f["_DetailNormalMapScale"] = f["_OcculusionStrength"] = 1;
            f.erase("_OcclusionStrength");
            auto packed = edits;
            packed.MaterialEdits.back().Property = "_OcculusionStrength";
            packed.MaterialEdits.back().Number = -2;
            independent::ApplyMaterialEdits(packedCloth, packed, "clothes", 2);
            Check(f.at("_OcculusionStrength") == 0 && f.contains("IndependentWoven") &&
                      packedCloth.Finish->Height == packedCloth.Texture->Height && packedCloth.Finish->Width == packedCloth.Texture->Width &&
                      packedCloth.Finish != surface.Finish && !packedCloth.Finish->Srgb,
                  "dual channel cloth override lost resolution or replaced a shared finish");
            for (size_t k = 0; k < packedCloth.Texture->Bytes.size(); k += 4)
                Check(packedCloth.Finish->Bytes[k] == packedCloth.Texture->Bytes[k] &&
                          packedCloth.Finish->Bytes[k + 2] == 255 - packedCloth.Texture->Bytes[k + 1],
                      "roughness and occlusion channels were mixed");
            detail.Texture.PathId = 0;
            independent::ApplyMaterialEdits(packedCloth, packed, "clothes", 2);
            Check(!f.contains("IndependentWoven"), "empty detail slot enabled the cloth shader");
            detail.Texture.PathId = 19;
            packedCloth.Properties = surface.Properties;
            independent::ApplyMaterialEdits(packedCloth, packed, "clothes", 2);
            Check(!f.contains("IndependentWoven") && !f.contains("_OcclusionStrength") &&
                      !surface.Material->Floats.contains("IndependentWoven"),
                  "packed cloth finish leaked into a material with separate surface channels");
        }
        edit.ObjectType = 3;
        edit.Property = "_HairThickness";
        edits.MaterialEdits = {edit};
        independent::ApplyMaterialEdits(surface, edits, "hair", 2);
        Check(!surface.Material->Floats.contains("_HairThickness"), "hair thickness affected a solid ornament");
        surface.Material->Floats["IndependentHair"] = 1;
        independent::ApplyMaterialEdits(surface, edits, "hair", 2);
        Check(surface.Material->Floats.at("_HairThickness") == 1, "hair thickness override was not limited");
        auto jewellery =
            doc.WithValue("accessory.parts[0].type", 361).WithValue("accessory.parts[0].id", independent::Bangle);
        auto accessorized = service.Prepare({}, &jewellery);
        NativeCharacterRuntime mounted(accessorized.Scene, accessorized.Assets);
        bool checked = false;
        for (auto &r : accessorized.Scene->Renderers)
            if (r->Mesh->Name == "bangle")
            {
                checked = true;
                int bone = int(r->Mesh->Read(13, 0, 0));
                Check(r->Visible() && r->Bones.at(bone) == accessorized.Scene->Bones.at("cf_J_ArmLow01_R"),
                      "accessory not attached to wrist");
                mounted.Visibility({0, false});
                Check(!r->Visible(), "accessory visibility off");
                mounted.Visibility({0, true});
                Check(r->Visible(), "accessory visibility on");
            }
        Check(checked, "missing independent wrist accessory");
        auto pick = [&](const CharacterDocument &source, const std::string &path, int category, int id)
        {
            auto choices = service.Catalog().Query(category);
            auto asset = std::find_if(choices.begin(), choices.end(),
                                      [&](const auto &entry)
                                      {
                                          return entry.Id == id && entry.Guid.empty();
                                      });
            Check(asset != choices.end(), "missing independent catalog selection " + path);
            return service.Catalog().Select(source, path, *asset);
        };
        auto pair = pick(doc.WithValue("accessory.parts[0].type", 352), "accessory.parts[0].id", 352, 3)
                        .WithValue("accessory.parts[1].type", 352)
                        .WithValue("accessory.parts[1].id", 3)
                        .WithValue("accessory.parts[1].parentKey", std::string("N_Earring_R"));
        Check(pair.Node("accessory.parts[0].parentKey").Text() == "N_Earring_L", "selected wrong default ear");
        auto braided = pick(pair.WithValue("accessory.parts[0].type", 351), "accessory.parts[0].id", 351, 43);
        Check(braided.Node("accessory.parts[0].parentKey").Text() == "N_Hitai", "stale earring mount on braid");
        auto rings = service.Prepare({}, &pair);
        int earCount = 0;
        for (auto &r : rings.Scene->Renderers)
            if (r->Mesh->Name == "earring")
            {
                ++earCount;
                auto &m = *r->Mesh;
                m.Validate();
                Check(m.VertexCount > 100 && r->Bones.at(int(m.Read(13, 0, 0))) == rings.Scene->Bones.at("cf_J_Head"),
                      "earring is detached from head");
                Check(m.Read(0, 0, 0) * (r->Slot ? 1.f : -1.f) > .4f, "earring on the wrong side");
            }
        Check(earCount == 2, "paired earring preview missing");
        auto pointed = pair.WithValue("face.shapeValueFace[56]", 1.56f).WithValue("face.shapeValueFace[57]", 1.8f);
        auto elongated = service.Prepare({}, &pointed);
        auto width = [](const auto &scene)
        {
            Vector2 bound{};
            for (auto &r : scene->Renderers)
                if (r->Role == "head")
                    for (int i = 0; i < r->Mesh->VertexCount; ++i)
                    {
                        float x = r->Mesh->Read(0, i, 0);
                        bound.x = std::min(bound.x, x);
                        bound.y = std::max(bound.y, x);
                    }
            return bound;
        };
        auto roundedEars = width(rings.Scene), longEars = width(elongated.Scene);
        Check(longEars.x < roundedEars.x - .1f && longEars.y > roundedEars.y + .1f,
              "extended ear controls did not move both tips");
        for (auto &r : rings.Scene->Renderers)
            if (r->Role == "face" || r->Role == "hair")
            {
                auto &all = elongated.Scene->Renderers;
                auto other = std::find_if(all.begin(), all.end(), [&](const auto &u)
                                          { return u->Role == r->Role && u->Mesh->Name == r->Mesh->Name; });
                Check(other != all.end() && (*other)->Mesh->VertexBytes == r->Mesh->VertexBytes,
                      "ear extension moved the face or hair");
            }
        auto dress = doc.WithValue("clothes.parts[0].id", 202).WithValue("clothes.parts[1].id", 0);
        auto fitted = service.Prepare({}, &dress);
        bool found = false;
        for (auto &r : fitted.Scene->Renderers)
            if (r->Mesh->Name == "mandarin")
            {
                found = r->Visible() && r->Mesh->VertexCount > 1000 && r->Diffuse->Width == 1024;
                r->Mesh->Validate();
                size_t opening = 0;
                for (size_t i = 3; i < r->Diffuse->Bytes.size(); i += 4)
                    opening += r->Diffuse->Bytes[i] == 0;
                Check(opening > 5000 && opening < 20000, "invalid neckline coverage");
                for (int i = 0; i < r->Mesh->VertexCount; ++i)
                {
                    float v = r->Mesh->Read(4, i, 1);
                    Check(v >= 0 && v <= 1, "slanted hem UV outside pattern");
                }
            }
        Check(found && doc.ContentEquals(*prepared.Document), "independent dress or source preservation");
        for (const auto &r : fitted.Scene->Renderers)
            if (r->Role == "body")
                for (const auto &shape : r->Mesh->BlendShapes)
                    if (shape.Name == "Barefoot")
                        for (const auto &frame : shape.Frames)
                            for (size_t i = 0; i < frame.Indices.size(); ++i)
                                Check(r->Mesh->Read(0, frame.Indices[i], 1) + frame.Positions[i].y <
                                          independent::HeelBlendTop + .0001f,
                                      "removing footwear undid upper body fitting");
        independent::Rig rig;
        rig.Bones = model->Bones;
        for (auto b : rig.Bones)
            rig.Rest.push_back(b->Position());
        // The boot fixture builds vertical cylinders around the ankles, before the standing
        // offset. The arm accessory checks below explicitly use the lowered, posed arms.
        Check(rig.Bones.size() == mesh.BindPoses.size(), "body bind pose count");
        independent::Rig bindRig;
        bindRig.Bones = rig.Bones;
        for (const auto &bind : mesh.BindPoses)
            bindRig.Rest.push_back(TransformPoint({}, InverseMatrix(bind)));
        CheckSkinSurface(rig);
        CheckHairCoverage(rig);
        CheckGeneratedParts(rig, head);
        CheckSlotEnvelopes(rig);
        CheckLongSkirt(bindRig);
        CheckDrapeChains(bindRig);
        CheckLayeredClothes(rig);
        CheckGarmentSeam(rig);
        CheckWaistBinding(rig);
        CheckBackPanel(rig);
        CheckUpperCollar(rig);
        CheckHeels(rig);
        CheckBootCuffs(bindRig);
        CheckFootwear(rig);
        CheckShoePose(rig);
        CheckLowerLegs(rig);
        CheckIndependentProportions(bindRig);
        CheckJointCorrections(bindRig);
        CheckAttachmentFit();
        CheckStrandFit();
        CheckIndependentContours(bindRig);
        CheckSeparateGaiters(rig);
        CheckGarmentInsets(rig);
        CheckGloveCoverage(rig);
        GpuPrefabData prefab;
        prefab.RootId = 1;
        auto add = [&](int id, int parent, const std::string &name, bool active)
        {
            auto &n = prefab.Nodes.emplace_back();
            n.Id = id;
            n.ParentId = parent;
            n.Name = name;
            n.Active = active;
        };
        add(1, 0, "wearable", true);
        add(2, 1, "n_top_a", false);
        add(3, 1, "n_top_b", true);
        add(4, 1, "cf_J_Spine03_s", true);
        Parameter empty;
        independent::Wearable wearable(prefab, rig, "clothes", 0, empty, empty);
        NativeSceneRenderer shirt;
        shirt.Mesh = std::make_shared<GpuMeshData>();
        shirt.Source.NodeId = 3;
        shirt.Source.Mesh.PathId = 7;
        Check(!wearable.Visible(shirt.Source), "half and standard meshes drawn together");
        shirt.Source.NodeId = 2;
        Check(wearable.Visible(shirt.Source), "default clothing hidden by prefab selection");
        {
            auto variants = prefab;
            // 组件用 GameObject 编号声明默认状态，与 Transform 编号、名称或打包时激活状态无关。
            variants.Nodes[1].GameObjectId = 120;
            variants.Nodes[1].Name = "B";
            variants.Nodes[2].GameObjectId = 130;
            variants.Nodes[2].Name = "A";
            variants.Nodes[3].GameObjectId = 140;
            variants.Nodes[3].ParentId = 2;
            variants.Nodes[3].Name = "A";
            variants.Nodes.push_back(variants.Nodes[3]);
            variants.Nodes.back().Id = 5;
            variants.Nodes.back().GameObjectId = 150;
            variants.Nodes.back().Name = "panel_a";
            variants.Nodes.push_back(variants.Nodes[3]);
            variants.Nodes.back().Id = 6;
            variants.Nodes.back().GameObjectId = 160;
            variants.Nodes.back().Name = "panel_b";
            auto &component = variants.Components.emplace_back();
            component.ClassId = 114;
            auto pointer = [](std::string key, int id)
            {
                Parameter field;
                field.Name = std::move(key);
                auto &p = field.Children.emplace_back();
                p.Name = "m_PathID";
                p.Number = id;
                return field;
            };
            component.Data.Children.push_back(pointer("objTopDef", 120));
            component.Data.Children.push_back(pointer("objTopHalf", 130));
            auto &option = component.Data.Children.emplace_back();
            option.Name = "objOpt01";
            option.Children.push_back(pointer("data", 140));
            Parameter params;
            auto &hidden = params.Children.emplace_back();
            hidden.Name = "hideOpt";
            hidden.Children.emplace_back().Number = 1;
            auto source = shirt.Source;
            independent::Wearable full(variants, rig, "clothes", 0, params, empty);
            Check(full.Visible(source), "inactive default outfit was skipped");
            source.NodeId = 3;
            Check(!full.Visible(source), "alternate outfit still visible");
            source.NodeId = 4;
            Check(!full.Visible(source), "hidden optional detail still visible");
            hidden.Children.front().Number = 0;
            independent::Wearable detailed(variants, rig, "clothes", 0, params, empty);
            Check(detailed.Visible(source), "detail on inactive default outfit was skipped");
            source.NodeId = 6;
            Check(detailed.Visible(source), "second panel in the default group was mistaken for an alternate outfit");
        }
        std::array<independent::Vertex, 3> tri{};
        tri[0].Position = {0, 12, 1};
        tri[1].Position = {1, 12, 1};
        tri[2].Position = {0, 13, 1};
        for (auto &v : tri)
        {
            v.Normal = {0, 0, 1};
            v.Attach(0);
        }
        rig.SetMesh(shirt, tri);
        shirt.Source.Bones.resize(1);
        shirt.Source.Bones[0].PathId = 4;
        shirt.Mesh->BindPoses = {IdentityMatrix()};
        shirt.Mesh->IndexSize = 2;
        shirt.Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
        shirt.Mesh->Submeshes = {{0, 3}};
        wearable.Fit(shirt);
        Check(shirt.Bones.size() == rig.Bones.size() && shirt.Mesh->Read(0, 0, 1) < 12 && shirt.Mesh->Read(0, 0, 1) > 8,
              "external clothing bone did not fit local rig");
        {
            // 脊柱辅助骨的缩放按源权重工作，旋转的绑定矩阵决定轴和枢轴。
            auto fixture = prefab;
            fixture.Nodes.push_back(fixture.Nodes.back());
            fixture.Nodes.back().Name = "cf_J_Spine02_s";
            fixture.Nodes.back().Id = 5;
            auto panel = [&](float scale, bool skinned = true)
            {
                NativeSceneRenderer r;
                r.Mesh = std::make_shared<GpuMeshData>();
                r.Source.NodeId = 2;
                auto src = tri;
                for (int i = 0; i < 3; ++i)
                {
                    src[i].Position = {1, 12, 1};
                    src[i].Normal = {.707107f, 0, .707107f};
                    src[i].Indices[1] = 1;
                    src[i].Weights[0] = 1 - .5f * i;
                    src[i].Weights[1] = .5f * i;
                }
                rig.SetMesh(r, src);
                r.Source.Skinned = skinned;
                auto bind = IdentityMatrix();
                bind._11 = bind._22 = 0;
                bind._12 = bind._21 = 1;
                bind._33 = -1;
                bind._41 = -12;
                bind._42 = -.5f;
                r.Mesh->BindPoses = {IdentityMatrix(), bind};
                r.Source.Bones.emplace_back().PathId = 4;
                r.Source.Bones.emplace_back().PathId = 5;
                r.Mesh->IndexSize = 2;
                r.Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
                r.Mesh->Submeshes = {{0, 3}};
                BoneAdjustment change;
                change.Name = "cf_J_Spine02_s";
                change.Scale = {1, scale, 1};
                independent::Wearable(fixture, rig, "clothes", 0, empty, empty)
                    .Fit(r, nullptr, nullptr, std::span(&change, 1));
                return r.Mesh;
            };
            auto base = panel(1), tight = panel(.78f), fixed = panel(.78f, false);
            auto delta = [&](int i) { return base->Read(0, i, 0) - tight->Read(0, i, 0); };
            Check(std::abs(delta(0)) < .0001f && delta(2) > .044f && delta(2) < .158f &&
                      std::abs(2 * delta(1) - delta(2)) < .024f &&
                      std::abs(base->Read(0, 2, 0) - fixed->Read(0, 2, 0)) < .0001f &&
                      tight->Read(1, 2, 0) > base->Read(1, 2, 0) + .035f,
                  "auxiliary bone scale lost the cloth weights, local axes or inverse normal transform");
        }
        {
            // 骨骼的父级才是调节节点。两个权重中只有一个继承该节点，另一个保持原位。
            auto fixture = prefab;
            fixture.Nodes[2].ParentId = 2;
            auto &component = fixture.Components.emplace_back();
            component.ClassId = 114;
            auto child = [](Parameter &parent, std::string name, double number = 0) -> Parameter &
            {
                auto &v = parent.Children.emplace_back();
                v.Name = std::move(name);
                v.Number = number;
                return v;
            };
            auto &group = child(child(child(component.Data, "boneInfo"), "Array"), "data");
            child(child(group, "trfCorrect"), "m_PathID", 2);
            child(child(group, "posMin"), "x", -.2);
            child(child(group, "posMax"), "x", .2);
            child(child(group, "rotMin"), "z", 0);
            child(child(group, "rotMax"), "z", 90);
            auto strand = [&](float amount, float turn, bool unlocked = false, bool tip = false, bool fixed = false)
            {
                Parameter parameters;
                auto &bundle = child(child(parameters, "dictBundle"), "0");
                child(bundle, "noShake", fixed);
                auto &move = child(bundle, "moveRate");
                child(move, "0", amount);
                child(move, "1");
                child(move, "2");
                auto &rotation = child(bundle, "rotRate");
                child(rotation, "0");
                child(rotation, "1");
                child(rotation, "2", turn);
                NativeSceneRenderer r;
                r.Mesh = std::make_shared<GpuMeshData>();
                r.Source.NodeId = 1;
                r.Source.Skinned = true;
                auto hair = tri;
                for (auto &v : hair)
                {
                    v.Position = tip ? Vector3{1.2f, -5.7f, -1.4f} : Vector3{.2f, 0, 0};
                    v.Indices[1] = 1;
                    v.Weights[0] = .25f;
                    v.Weights[1] = .75f;
                }
                rig.SetMesh(r, hair);
                r.Mesh->BindPoses = {IdentityMatrix(), IdentityMatrix()};
                r.Source.Bones.emplace_back().PathId = 3;
                r.Source.Bones.emplace_back().PathId = 4;
                r.Mesh->IndexSize = 2;
                r.Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
                r.Mesh->Submeshes = {{0, 3}};
                independent::Wearable(fixture, rig, "hair", 1, parameters, empty, {}, unlocked).Fit(r);
                float nx = r.Mesh->Read(1, 0, 0), ny = r.Mesh->Read(1, 0, 1), nz = r.Mesh->Read(1, 0, 2);
                Check(std::abs(nx * nx + ny * ny + nz * nz - 1) < .0005f, "hair drape invalidated a normal");
                return Vector3{r.Mesh->Read(0, 0, 0), r.Mesh->Read(0, 0, 1), r.Mesh->Read(0, 0, 2)};
            };
            auto rest = strand(.5f, 0);
            auto moved = strand(1, 0);
            auto turned = strand(.5f, 1);
            Check(std::abs(moved.x - rest.x - .04625f) < .0002f && turned.y > rest.y + .043f &&
                      turned.x < rest.x - .044f,
                  "hair adjustment did not respect the control transform and strand weights");
            Check(std::abs(strand(1.5f, 0).x - moved.x) < .0002f && strand(1.5f, 0, true).x > moved.x + .044f,
                  "hair adjustment did not respect unlocked slider limits");
            child(group.Children.front(), "m_FileID", 1);
            Check(std::abs(strand(1, 1).x - rest.x) < .0002f, "external hair transform matched local node");

            auto tip = [&] { return strand(.5f, 0, false, true); };
            auto loose = tip();
            auto &spring = fixture.Components.emplace_back();
            spring.ClassId = 114;
            spring.PathId = 102;
            child(spring.Data, "m_Elasticity", .4);
            child(spring.Data, "m_Stiffness", .2);
            child(child(spring.Data, "m_Force"), "y", -.012);
            child(child(spring.Data, "m_Root"), "m_PathID", 3);
            auto pulled = tip();
            Check(std::abs(strand(.5f, 0).y - rest.y) < .0001f && pulled.x < loose.x - .018f &&
                      pulled.y < loose.y - .014f && pulled.z > loose.z + .17f,
                  "enabled long hair did not settle towards the back without moving the root");
            Check(std::abs(strand(.5f, 0, false, true, true).z - loose.z) < .0001f,
                  "fixed hair inherited a dynamic force");
            child(spring.Data.Children.back(), "m_FileID", 3);
            Check(std::abs(tip().z - loose.z) < .0001f, "external dynamic root matched local hair");
        }
        {
            auto collar = [&](const std::string &joint)
            {
                auto fixture = prefab;
                fixture.Nodes.back().Name = joint;
                NativeSceneRenderer r;
                r.Mesh = std::make_shared<GpuMeshData>();
                r.Source.NodeId = 2;
                r.Source.Skinned = true;
                std::array<independent::Vertex, 8> rim{};
                for (int i = 0; i < int(rim.size()); ++i)
                {
                    rim[i].Position = {i & 1 ? .84f : -.84f, i < 4 ? 16.04f : 15.47f, i & 2 ? .31f : -.82f};
                    rim[i].Normal = {0, 0, 1};
                    rim[i].Attach(0);
                }
                rig.SetMesh(r, rim);
                r.Mesh->BindPoses = {IdentityMatrix()};
                r.Source.Bones.emplace_back().PathId = 4;
                r.Mesh->IndexSize = 2;
                r.Mesh->IndexBytes = {0, 0, 1, 0, 4, 0};
                r.Mesh->Submeshes = {{0, 3}};
                independent::Wearable(fixture, rig, "clothes", 0, empty, empty).Fit(r);
                return r.Mesh;
            };
            auto rigid = collar("cf_J_Spine03_s");
            auto soft = collar("cf_J_Neck_s");
            Check(rigid->Read(0, 0, 1) + .1f < soft->Read(0, 0, 1) && rigid->Read(13, 0, 0) == 2 &&
                      rigid->Read(12, 0, 0) > .99f && soft->Read(13, 0, 1) == 3 && soft->Read(12, 0, 1) > .99f,
                  "rigid chest plate and flexible neckline must follow different joints");
        }
        {
            auto draped = rig;
            draped.Sleeves[0] = int(draped.Bones.size());
            draped.Bones.push_back(draped.Bones[independent::Rig::LeftArm + 1]);
            draped.Rest.push_back(draped.Rest[independent::Rig::LeftArm + 1]);
            auto fixture = prefab;
            for (std::string name : {"cf_J_ArmLow01_L", "scarf", "scarf02", "scarf03"})
            {
                auto &node = fixture.Nodes.emplace_back();
                node.Id = int64_t(fixture.Nodes.size());
                node.Name = name;
                node.Active = true;
                node.ParentId = node.Id == 5 ? 1 : node.Id - 1;
            }
            NativeSceneRenderer sleeve;
            sleeve.Mesh = std::make_shared<GpuMeshData>();
            sleeve.Source.NodeId = 2;
            std::array<Vector3, 4> pivots{{{3.8f, 14.8f, -.32f}, {4.43f, 14.7f, -.55f},
                                           {5.38f, 15.05f, -1.12f}, {6.48f, 15.23f, -1.71f}}};
            std::array<independent::Vertex, 3> silk{};
            for (int i = 0; i < 3; ++i)
            {
                silk[i].Position = pivots[i + 1];
                silk[i].Normal = {0, 0, 1};
                silk[i].Attach(i + 1);
            }
            draped.SetMesh(sleeve, silk);
            auto &veilMesh = *sleeve.Mesh;
            veilMesh.BindPoses.clear();
            for (auto p : pivots)
            {
                auto pose = IdentityMatrix();
                pose._41 = -p.x;
                pose._42 = -p.y;
                pose._43 = -p.z;
                veilMesh.BindPoses.push_back(pose);
                sleeve.Source.Bones.emplace_back().PathId = 4 + int64_t(veilMesh.BindPoses.size());
            }
            veilMesh.IndexBytes = {0, 0, 1, 0, 2, 0};
            veilMesh.Submeshes = {{0, 3}};
            independent::Wearable(fixture, draped, "clothes", 0, empty, empty).Fit(sleeve);
            Check(veilMesh.Read(0, 0, 1) - veilMesh.Read(0, 2, 1) > 1.7f &&
                      std::abs(veilMesh.Read(0, 0, 0) - veilMesh.Read(0, 2, 0)) < .3f &&
                      veilMesh.Read(13, 2, 1) == draped.Sleeves[0] && veilMesh.Read(12, 2, 1) > .95f,
                  "angled silk panel on a top did not hang from the forearm");
        }
        {
            auto draped = rig;
            draped.UpperDrapes[0] = int(draped.Bones.size());
            draped.Bones.push_back(draped.Bones[independent::Rig::LeftArm]);
            draped.Rest.push_back(draped.Rest[independent::Rig::LeftArm]);
            auto fixture = prefab;
            for (std::string n : {"cf_J_ArmUp01_L", "ribbon", "ribbon_end"})
            {
                auto &node = fixture.Nodes.emplace_back();
                node.Id = int64_t(fixture.Nodes.size());
                node.Name = n;
                node.Active = true;
                node.ParentId = node.Id == 5 ? 1 : node.Id - 1;
            }
            NativeSceneRenderer ribbons;
            ribbons.Mesh = std::make_shared<GpuMeshData>();
            ribbons.Source.NodeId = 2;
            std::array<independent::Vertex, 3> cloth{};
            for (int i = 0; i < 3; ++i)
            {
                cloth[i].Position = {i ? 7.9f : 2.f, 14.8f, i == 1 ? -.17f : -.32f};
                cloth[i].Normal = {0, 0, 1};
                cloth[i].Attach(i ? 2 : 1);
            }
            draped.SetMesh(ribbons, cloth);
            auto &panel = *ribbons.Mesh;
            panel.BindPoses.clear();
            for (float x : {1.3f, 2.f, 7.9f})
            {
                auto b = IdentityMatrix();
                b._41 = -x;
                b._42 = -14.8f;
                b._43 = .32f;
                panel.BindPoses.push_back(b);
                auto &ref = ribbons.Source.Bones.emplace_back();
                ref.PathId = 4 + int64_t(panel.BindPoses.size());
            }
            panel.IndexBytes = {0, 0, 1, 0, 2, 0};
            panel.Submeshes = {{0, 3}};
            independent::Wearable(fixture, draped, "clothes", 4, empty, empty).Fit(ribbons);
            Check(panel.Read(0, 0, 1) - panel.Read(0, 1, 1) > 4.f &&
                      std::abs(panel.Read(0, 0, 0) - panel.Read(0, 1, 0)) < .55f &&
                      panel.Read(13, 1, 1) == draped.UpperDrapes[0] && panel.Read(12, 1, 1) > .95f,
                  "long upper-arm ribbon did not hang from its own anchor");
        }
        {
            auto fixture = prefab;
            for (std::string name : {"cf_J_ArmLow02_s_L", "cf_J_Hand_dam_L"})
            {
                auto &bone = fixture.Nodes.emplace_back();
                bone.Id = int64_t(fixture.Nodes.size());
                bone.Name = name;
                bone.ParentId = 1;
                bone.Active = true;
            }
            NativeSceneRenderer sleeve;
            sleeve.Mesh = std::make_shared<GpuMeshData>();
            sleeve.Source.NodeId = 2;
            std::array<independent::Vertex, 19> rim{};
            for (int i = 0; i < int(rim.size()); ++i)
            {
                float t = i * .35f;
                rim[i].Position = {6.23f, 14.785f + .64f * std::sin(t), -.345f + .64f * std::cos(t)};
                rim[i].Normal = {0, std::sin(t), std::cos(t)};
                rim[i].Attach(i < 18 ? 0 : 1);
            }
            rig.SetMesh(sleeve, rim);
            auto &cuffMesh = *sleeve.Mesh;
            cuffMesh.BindPoses.clear();
            for (float x : {5.25f, 5.899f})
            {
                auto b = IdentityMatrix();
                b._41 = -x;
                b._42 = -14.785f;
                b._43 = .345f;
                cuffMesh.BindPoses.push_back(b);
                sleeve.Source.Bones.emplace_back().PathId = 4 + int64_t(cuffMesh.BindPoses.size());
            }
            cuffMesh.IndexSize = 2;
            cuffMesh.IndexBytes = {0, 0, 1, 0, 2, 0};
            cuffMesh.Submeshes = {{0, 3}};
            independent::Wearable(fixture, rig, "clothes", 0, empty, empty).Fit(sleeve);
            auto weight = [&](int vertex, int joint)
            {
                float w = 0;
                for (int j = 0; j < 4; ++j)
                    if (cuffMesh.Read(13, vertex, j) == joint)
                        w += cuffMesh.Read(12, vertex, j);
                return w;
            };
            Check(weight(0, independent::Rig::LeftArm + 1) > .99f &&
                      weight(18, independent::Rig::LeftArm + 2) > .99f,
                  "flared sleeve or palm followed the wrong joint at the wrist");
        }
        {
            // 披肩的下半片只绑定到自定义链，和上半片的公共边仍应贴合。
            auto fixture = prefab;
            for (std::string name : {"cf_J_Shoulder02_s_R", "shawl", "trim"})
            {
                auto &node = fixture.Nodes.emplace_back();
                node.Id = int64_t(fixture.Nodes.size());
                node.ParentId = node.Id == 5 ? 1 : node.Id - 1;
                node.Name = name;
                node.Active = true;
                node.Scale = {1, 1, 1};
                node.Rotation = {0, 0, 0, 1};
            }
            fixture.Nodes.back().Position = {3, 12, -2};
            independent::Wearable cape(fixture, rig, "clothes", 0, empty, empty);
            auto fitPanel = [&](bool withShoulder)
            {
                NativeSceneRenderer panel;
                panel.Mesh = std::make_shared<GpuMeshData>();
                panel.Source.NodeId = 2;
                auto cloth = tri;
                for (auto &v : cloth)
                {
                    v.Position = {3 + .25f * v.Position.x, v.Position.y, -2};
                    v.Weights[1] = v.Weights[2] = v.Weights[3] = .3f;
                    v.Attach(0);
                    Check(v.Weights[1] + v.Weights[2] + v.Weights[3] == 0, "old skin weights survived reattachment");
                }
                rig.SetMesh(panel, cloth);
                auto &mesh = *panel.Mesh;
                auto inverse = IdentityMatrix();
                inverse._41 = -3;
                inverse._42 = -12;
                inverse._43 = 2;
                mesh.BindPoses = {inverse};
                panel.Source.Bones.emplace_back().PathId = 7;
                if (withShoulder)
                {
                    mesh.BindPoses.push_back(IdentityMatrix());
                    panel.Source.Bones.emplace_back().PathId = 5;
                }
                mesh.IndexSize = 2;
                mesh.IndexBytes = {0, 0, 1, 0, 2, 0};
                mesh.Submeshes = {{0, 3}};
                cape.Fit(panel);
                Check(mesh.Read(0, 0, 0) < 2.35f && mesh.Read(0, 0, 1) < 11.8f &&
                          mesh.Read(12, 0, 0) == 1 && mesh.Read(12, 0, 1) == 0,
                      "shoulder drape rotated with the forearm or accumulated old skin weights");
                return panel.Mesh;
            };
            auto collar = fitPanel(true), trim = fitPanel(false);
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    Check(std::abs(collar->Read(0, i, j) - trim->Read(0, i, j)) < .001f, "split shawl has a gap");
        }
        Parameter stature;
        Check(independent::HeightSlider(stature) == 0, "absent height must be neutral");
        stature.Children.resize(1);
        stature.Children.front().Number = 1.5;
        Check(independent::HeightSlider(stature) == 1 && independent::Slider(stature, 0) == .75f,
              "extended stature was clipped or leaked to other sliders");
        stature.Children.front().Number = -30;
        Check(independent::HeightSlider(stature) == -1, "unbounded extended stature");
        std::array<Vector3, 4> brows{{{.15f, .21f, .83f}, {.31f, .24f, .8f}, {.47f, .18f, .75f}, {-.31f, .24f, .8f}}};
        BoneAdjustment change;
        change.Name = "cf_J_MayuMid_s_R";
        change.Scale = {1.7f, 1.7f, 1.7f};
        Check(independent::AdjustBrow(change, brows) && brows[1].y > .24f && brows[3].y == .24f &&
                  std::abs(brows[0].x - .15f) < .001f,
              "brow adjustment leaked to other side or deformed endpoints");
        for (bool left : {true, false})
        {
            NativeSceneRenderer stole;
            stole.Mesh = std::make_shared<GpuMeshData>();
            stole.Source.NodeId = 2;
            auto cloth = tri;
            float side = left ? -1.f : 1.f;
            cloth[0].Position = {0, 0, 0};
            cloth[1].Position = {side * 2, -10, -3};
            cloth[2].Position = {side * 3, -10, -3};
            rig.SetMesh(stole, cloth);
            auto &panel = *stole.Mesh;
            panel.BindPoses.assign(3, IdentityMatrix());
            panel.IndexSize = 2;
            panel.IndexBytes = {0, 0, 1, 0, 2, 0};
            panel.Submeshes = {{0, 3}};
            auto key = left ? "N_Shoulder_L" : "N_Shoulder_R";
            independent::Wearable(prefab, rig, "accessory", 3, empty, empty, key).Fit(stole);
            Check(panel.Read(13, 0, 0) == 2 && panel.Read(13, 2, 0) == 2 && panel.Read(12, 2, 0) == 1 &&
                      panel.Read(0, 1, 0) * side > .5f && panel.Read(0, 0, 1) - panel.Read(0, 1, 1) > 7 &&
                      std::abs(panel.Read(0, 1, 0) - panel.Read(0, 2, 0)) < .9f,
                  "long shoulder ornament rotated with the humerus or crossed the body");
        }
        independent::Wearable earring(prefab, rig, "accessory", 3, empty, empty, "N_Head");
        NativeSceneRenderer ornament;
        ornament.Source.NodeId = 2;
        ornament.Mesh = std::make_shared<GpuMeshData>();
        tri[0].Position = {0, 0, 0};
        tri[1].Position = {.7f, 0, 0};
        tri[2].Position = {0, .7f, 0};
        rig.SetMesh(ornament, tri);
        ornament.Mesh->IndexSize = 2;
        ornament.Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
        ornament.Mesh->Submeshes = {{0, 3}};
        change.Name = "ca_slot03";
        change.Scale = {-1, 1, 1};
        earring.Fit(ornament, &change);
        Check(ornament.Mesh->Read(0, 1, 0) < ornament.Mesh->Read(0, 0, 0) && ornament.Mesh->Index(1) == 2 &&
                  ornament.Mesh->Index(2) == 1,
              "mirrored accessory had the wrong position or face orientation");
        auto shifted = ornament;
        shifted.Mesh = std::make_shared<GpuMeshData>();
        rig.SetMesh(shifted, tri);
        shifted.Mesh->IndexSize = 2;
        shifted.Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
        shifted.Mesh->Submeshes = {{0, 3}};
        Parameter moved;
        auto &rows = moved.Children.emplace_back();
        rows.Name = "addMove";
        rows.Children.resize(6);
        for (int row : {0, 3})
        {
            rows.Children[row].Children.resize(3);
            rows.Children[row].Children[0].Number = 1;
        }
        independent::Wearable(prefab, rig, "accessory", 3, moved, empty, "N_Head").Fit(shifted, &change);
        Check(std::abs(shifted.Mesh->Read(0, 0, 0) - ornament.Mesh->Read(0, 0, 0) + .19f) < .001f,
              "mirrored slot did not reflect both levels of local accessory translation");
        {
            auto fixture = prefab;
            auto &spine = fixture.Nodes.emplace_back();
            spine.Id = 5;
            spine.ParentId = 1;
            spine.Active = true;
            spine.Name = "cf_J_Spine02_s";
            auto belt = [&](float height, bool fullRig, const Parameter &params)
            {
                NativeSceneRenderer r;
                r.Source.NodeId = 2;
                r.Source.Skinned = true;
                r.Mesh = std::make_shared<GpuMeshData>();
                auto points = tri;
                for (auto &v : points)
                    v.Position.y += height;
                rig.SetMesh(r, points);
                auto &mesh = *r.Mesh;
                mesh.BindPoses.clear();
                for (float y : {13.735f, 12.635f})
                {
                    auto matrix = IdentityMatrix();
                    matrix._42 = fullRig ? -y : 0.f;
                    mesh.BindPoses.push_back(matrix);
                    r.Source.Bones.emplace_back().PathId = 3 + int64_t(mesh.BindPoses.size());
                }
                mesh.IndexSize = 2;
                mesh.IndexBytes = {0, 0, 1, 0, 2, 0};
                mesh.Submeshes = {{0, 3}};
                auto fitted = independent::Wearable(fixture, rig, "accessory", 2, params, empty, "N_Waist").Fit(r);
                Check(fitted == (fullRig && height > 10), "local accessory confused with a body-bound garment");
                return Vector3{mesh.Read(0, 0, 0), mesh.Read(0, 0, 1), mesh.Read(0, 0, 2)};
            };
            auto waist = belt(12.64f, true, empty);
            Check(std::abs(waist.y - rig.Rest.at(2).y) < .42f &&
                      std::abs(belt(12.64f, true, moved).x - waist.x - .20f) < .001f &&
                      std::abs(belt(0, true, empty).y - rig.Rest.at(0).y - .8f) < .001f &&
                      std::abs(belt(0, false, empty).y - rig.Rest.at(0).y - .8f) < .001f,
                  "waist rig applied its parent offset twice or discarded user movement");
        }
        {
            auto anchored = prefab;
            auto &holder = anchored.Nodes.emplace_back();
            holder.Id = 5;
            holder.ParentId = 1;
            holder.Name = "holder";
            holder.Position = {.5f, 0, 0};
            auto &local = anchored.Nodes.emplace_back();
            local.Id = 6;
            local.ParentId = 5;
            local.Name = "N_move";
            local.Position = {10, 0, 0};
            anchored.Nodes[1].ParentId = 6;
            auto params = moved;
            auto &scale = params.Children[0].Children[2].Children;
            scale.resize(3);
            for (auto &c : scale)
                c.Number = .1;
            auto place = [&](const GpuPrefabData &fixture)
            {
                NativeSceneRenderer r;
                r.Source.NodeId = 2;
                r.Source.Skinned = true;
                r.Mesh = std::make_shared<GpuMeshData>();
                rig.SetMesh(r, tri);
                r.Mesh->BindPoses.clear();
                r.Mesh->IndexSize = 2;
                r.Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
                r.Mesh->Submeshes = {{0, 3}};
                independent::Wearable(fixture, rig, "accessory", 3, params, empty, "N_Hitai").Fit(r);
                return r.Mesh->Read(0, 0, 0);
            };
            Check(std::abs(place(anchored) - place(prefab) - .475f) < .001f,
                  "outer accessory holder was discarded or scaled by its child");
        }
        auto accessoryMesh = [&](std::string parent, const std::string &mesh)
        {
            independent::Wearable item(prefab, rig, "accessory", 1, empty, empty, std::move(parent));
            NativeSceneRenderer r;
            r.Source.NodeId = 2;
            r.Mesh = std::make_shared<GpuMeshData>();
            r.Mesh->Name = mesh;
            rig.SetMesh(r, tri);
            r.Mesh->IndexSize = 2;
            r.Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
            r.Mesh->Submeshes = {{0, 3}};
            item.Fit(r);
            return r.Mesh;
        };
        tri[0].Position = {};
        tri[1].Position = {-3, 0, 0};
        tri[2].Position = {0, .7f, 0};
        auto backPiece = accessoryMesh("N_Back", "back");
        auto waistPiece = accessoryMesh("N_Waist_b", "rear");
        Check(std::abs(backPiece->Read(0, 0, 1) - rig.BackMount().y) < .001f &&
                  std::abs(waistPiece->Read(0, 0, 1) - rig.WaistMount().y) < .001f &&
                  backPiece->Read(0, 1, 0) > 2.9f && waistPiece->Read(0, 1, 0) > 2.5f,
              "torso attachments lost the pivot or the rear-facing basis without optional helper bones");
        auto chain = accessoryMesh("N_Chest", "chain");
        const float shoulder = .5f * (rig.Rest[independent::Rig::LeftArm].y + rig.Rest[independent::Rig::RightArm].y);
        Check(std::abs(chain->Read(0, 0, 1) - shoulder) < .26f, "pendant was mounted at the waist");
        for (bool left : {true, false})
        {
            auto ribbon = accessoryMesh(left ? "N_Arm_L" : "N_Arm_R", "ribbon");
            Check(ribbon->Read(0, 1, 1) < ribbon->Read(0, 0, 1) - 2.5f &&
                      (ribbon->Read(0, 2, 0) - ribbon->Read(0, 0, 0)) * (left ? -1.f : 1.f) > .5f,
                  "arm ribbon did not follow the lowered arm and point outwards");
        }
        tri[0].Position = {-.25f, .95f, .61f};
        tri[1].Position = {-.26f, -.4f, .67f};
        tri[2].Position = {-.31f, .04f, .72f};
        auto bangs = accessoryMesh("N_Head", "hairfront");
        auto veil = accessoryMesh("N_Head", "veil");
        // Measure lateral clearance along the mount's X axis. The tilted mount also
        // projects part of the fringe's vertical and depth adjustments onto world X.
        auto relative = [](const GpuMeshData &a, int i, const GpuMeshData &b, int j)
        {
            return Vector3{a.Read(0, i, 0) - b.Read(0, j, 0), a.Read(0, i, 1) - b.Read(0, j, 1),
                           a.Read(0, i, 2) - b.Read(0, j, 2)};
        };
        const auto lateral = sim::Unit(relative(*ornament.Mesh, 0, *ornament.Mesh, 1));
        Check(sim::Dot(relative(*bangs, 2, *veil, 2), lateral) < -.1f &&
                  std::abs(sim::Dot(relative(*bangs, 0, *veil, 0), lateral)) < .001f,
              "long side bangs obscured eyes, moved their roots or moved an unrelated face accessory");
    }

    void CheckApplicationLibrary(const fs::path &data, const fs::path &runtime)
    {
        auto game = data / "Game", external = data / "CardFolder";
        auto source = game / "UserData/chara/female/old.png";
        WriteAtomic(source, ReadFile(runtime / "Resources/Standalone/female.png"));
        WriteAtomic(game / "mods/legacy.zipmod", Bytes{1});
        WriteAtomic(game / "HoneySelect2.exe", Bytes{2});
        auto record = CardParser().Parse(source);
        record.Favorite = true;
        CardRepository repo(data);
        repo.Save(record);
        repo.StoreMetadata("pending-migration", {{"cards", Json::object()}, {"mods", {Utf8(game / "mods")}}});
        AppSettings s;
        s.GamePath = Utf8(game);
        s.ExtraRoots = {Utf8(source.parent_path()), Utf8(external)};
        ResourceContext::PrepareApplication(s, repo, data, runtime);
        auto context = ResourceContext::Resolve(s, data, runtime);
        context.Initialize(data);
        auto saved = repo.FindById(record.Id).value();
        Check(s.Standalone && s.MigrationSource.empty() && s.ExtraRoots == std::vector<std::string>{Utf8(external)} &&
                  ResourceContext::PendingSummary(repo).empty() && repo.LoadMetadata("legacy-pending-migration") &&
                  saved.Favorite && saved.Availability == FileAvailability::Offline && fs::exists(source) &&
                  fs::is_empty(context.Library / "mods"),
              "startup attempted legacy imports or lost unrelated roots");
        s.MigrationSource = Utf8(game);
        ResourceContext::PrepareApplication(s, repo, data, runtime);
        Check(s.MigrationSource.empty(), "resumed unmarked game migration");
        auto disconnected = data / "Detached";
        s.MigrationSource = Utf8(disconnected);
        s.ExtraRoots.push_back(Utf8(disconnected / "UserData/chara"));
        repo.StoreMetadata("pending-migration", {{"cards", Json::object()}, {"mods", {Utf8(disconnected / "mods")}}});
        ResourceContext::PrepareApplication(s, repo, data, runtime);
        Check(s.MigrationSource.empty() && s.ExtraRoots == std::vector<std::string>{Utf8(external)} &&
                  ResourceContext::PendingSummary(repo).empty() && !fs::exists(disconnected),
              "old pending game migration blocked startup with the game drive disconnected");
        s.MigrationSource = Utf8(disconnected);
        ResourceContext::PrepareApplication(s, repo, data, runtime);
        Check(s.MigrationSource == Utf8(disconnected), "lost the source of an offline standalone move");
        auto first = context.Library;
        auto stored = first / "UserData/chara/female/original.png";
        WriteAtomic(stored, ReadFile(runtime / "Resources/Standalone/female.png"));
        auto original = CardParser().Parse(stored);
        original.Hash = HashFile(stored);
        repo.Save(original);
        auto manifest = first / "Assets/CardMods/sets" / Path(original.Id + ".json");
        WriteJson(manifest, {{"version", 1}, {"mods", {std::string(64, 'a')}}});
        CardEditService editor(repo, first);
        auto copy =
            editor.Save(CharacterDocument::Open(stored).WithValue("face.shapeValueFace[0]", .846f), original, false);
        auto verifyIndex = [&](auto &edit)
        {
            Check(edit.PackageWarning.empty() && edit.Card.Id != original.Id &&
                      ReadFile(first / "Assets/CardMods/sets" / Path(edit.Card.Id + ".json")) == ReadFile(manifest) &&
                      ReadFile(first / "Assets/CardMods/cards" / Path(edit.Card.Hash + ".json")) == ReadFile(manifest),
                  "lost companion after editing a standalone card");
        };
        verifyIndex(copy);
        auto replaced = editor.Save(copy.Document.WithValue("face.shapeValueFace[0]", .286f), copy.Card, true);
        verifyIndex(replaced);
        Check(replaced.Card.Hash != copy.Card.Hash && replaced.Card.Id == copy.Card.Id &&
                  HashFile(stored) == original.Hash,
              "overwrite changed the wrong imported card");
        WriteAtomic(first / "Assets/CardMods/sets/test.json", Bytes{1});
        WriteAtomic(first / "Assets/Maker/profile.json", Bytes{2});
        WriteAtomic(first / "BepInEx/plugins/unused.dll", Bytes{3});
        s.MigrationSource = Utf8(first);
        s.GamePath = Utf8(data / "Moved");
        ResourceContext::PrepareApplication(s, repo, data, runtime);
        Check(s.MigrationSource == Utf8(first), "interrupted a normal independent library move");
        auto moved = ResourceContext::Resolve(s, data, runtime);
        moved.Initialize(data, first);
        moved.Migrate(repo, first);
        Check(fs::exists(moved.Library / "Assets/CardMods/sets/test.json") &&
                  !fs::exists(moved.Library / "Assets/Maker") && !fs::exists(moved.Library / "BepInEx") &&
                  fs::is_regular_file(moved.Library / "UserData/chara/female/original.png") &&
                  !fs::exists(moved.Library / "UserData/chara/female/old.png") &&
                  repo.FindById(record.Id)->Path == saved.Path,
              "moving a standalone library should leave legacy assets, plugins and external cards alone");
    }

    void CheckMakerUpgrade(const fs::path &source, const fs::path &lib)
    {
        auto assets = lib / "Assets";
        Check(!CanOfferMakerImport({}, lib) && !CanOfferMakerImport(source, lib), "offered missing maker files");
        for (auto file : {"abdata/abdata", "abdata/chara/oo_base.unity3d", "HoneySelect2_Data/globalgamemanagers",
                          "HoneySelect2_Data/globalgamemanagers.assets",
                          "HoneySelect2_Data/Managed/Assembly-CSharp.dll", "DHH_Data/ModData/dhpost"})
            WriteAtomic(source / file, Bytes{1});
        Check(!CanOfferMakerImport(source, lib), "offered unsupported lighting");
        std::string enabled = "?tag=GraphicEnable&=True&", sky = "?tag=SkyboxID&=5&";
        WriteAtomic(source / "DHH_Data/UserSetting.ini", Bytes(enabled.begin(), enabled.end()));
        WriteAtomic(source / "DHH_Data/GraphicSetting.dhs", Bytes(sky.begin(), sky.end()));
        Check(CanOfferMakerImport(source, lib) && fs::is_empty(assets), "upgrade skipped or silently imported maker");
        std::stop_source cancel;
        try
        {
            ImportMakerResources(
                source, lib,
                [&](const WorkProgress &)
                {
                    cancel.request_stop();
                },
                cancel.get_token());
            throw std::runtime_error("maker cancellation ignored");
        }
        catch (const Cancelled &)
        {
        }
        Check(fs::is_empty(assets) && CanOfferMakerImport(source, lib), "cancelled import left partial assets");
        auto existing = assets / "Maker/profile.json";
        WriteJson(existing, {{"format", "hs2manager-maker"}, {"version", 1}});
        auto hash = HashFile(existing);
        Check(!CanOfferMakerImport(source, lib), "existing maker prompted for replacement");
        bool blocked = false;
        try
        {
            ImportMakerResources(source, lib);
        }
        catch (const std::runtime_error &)
        {
            blocked = true;
        }
        Check(blocked && HashFile(existing) == hash, "existing maker was overwritten");
    }

    void CheckUpgrade(const fs::path &sandbox, const fs::path &runtime)
    {
        auto source = sandbox / "OldGame";
        auto data = sandbox / "Data";
        auto embedded = source / "Manager/Data";
        auto folder = source / "UserData/chara/female";
        auto external = sandbox / "External";
        fs::create_directories(folder);
        fs::create_directories(external);
        AppSettings legacy;
        legacy.GamePath = Utf8(source);
        legacy.ExtraRoots = {Utf8(external)};
        legacy.Save(data);
        auto nested = legacy;
        auto outside = ResourceContext::Resolve(nested, embedded, runtime).Library;
        Check(!Within(outside, source) && !fs::exists(embedded / "Library"), "nested default library");
        nested.GamePath = Utf8(embedded / "Library");
        Check(SamePath(ResourceContext::Resolve(nested, embedded, runtime).Library, outside),
              "retry of previously failed nested upgrade");

        auto settings = AppSettings::Load(data);
        auto context = ResourceContext::Resolve(settings, data, runtime);
        auto lib = context.Library;
        context.Initialize(data, source);
        auto good = folder / "test.png", lost = folder / "stale.png", extra = external / "test.png";
        for (auto &path : {good, lost, extra})
            fs::copy_file(context.Builtin / "female.png", path);
        auto cfg = source / "BepInEx/config/com.bepis.bepinex.sideloader.cfg";
        std::string config = "Additional mods directory = ../OfflineMods\n";
        WriteAtomic(cfg, Bytes(config.begin(), config.end()));
        std::string extraId, lostId;
        {
            CardRepository repo(data);
            auto scan = CardLibraryService(repo).Scan(legacy.ScanRoots());
            Check(scan.Valid == 3, "legacy scan");
            extraId = repo.FindByPath(extra)->Id;
            lostId = repo.FindByPath(lost)->Id;
            repo.UpdateMetadata({extraId, lostId},
                                [](auto &card)
                                {
                                    card.Favorite = true;
                                    card.Notes = "升级前";
                                    card.Collection = "旧收藏";
                                    card.Tags = {"标签"};
                                });
            fs::rename(lost, sandbox / "disconnected.png");
            context.Migrate(repo, sandbox / "OLDGAME");
            Check(fs::exists(lib / "UserData/chara/female/test.png") &&
                      repo.FindById(lostId)->Availability == FileAvailability::Missing,
                  "a missing card blocked the migration");
            CheckMakerUpgrade(Path(settings.MigrationSource), lib);
            settings.MigrationSource.clear();
            settings.ExtraRoots.clear();
            settings.Save(data);
            auto first = CardLibraryService(repo).Scan(settings.ScanRoots());
            Check(first.Valid == 2 && repo.All().size() == 3, "external card duplicated");
            auto migrated = repo.FindById(extraId).value();
            Check(migrated.Path.find('/') == std::string::npos && repo.FindByPath(Path(migrated.Path))->Id == extraId &&
                      migrated.Favorite && migrated.Notes == "升级前" &&
                      migrated.Tags == std::vector<std::string>{"标签"} && migrated.Collection == "旧收藏",
                  "external card identity or metadata changed");
            Check(!ResourceContext::PendingSummary(repo).empty(), "offline items forgotten");
        }
        {
            CardRepository repo(data);
            Check(!ResourceContext::PendingSummary(repo).empty(), "retry state not persisted");
            auto modified = lib / "UserData/chara/female/test.png";
            fs::copy_file(context.Builtin / "male.png", modified, fs::copy_options::overwrite_existing);
            auto updated = HashFile(modified);
            fs::rename(sandbox / "disconnected.png", lost);
            context.Migrate(repo, {});
            auto back = repo.FindById(lostId).value();
            Check(back.Availability == FileAvailability::Available && back.Favorite && back.Notes == "升级前" &&
                      HashFile(Path(back.Path)) == HashFile(lost) && HashFile(modified) == updated,
                  "retry did not preserve edits or card metadata");
            Check(!ResourceContext::PendingSummary(repo).empty(), "pending MOD directory lost");
            auto mod = sandbox / "OfflineMods/demo.zipmod";
            WriteAtomic(mod, Bytes{1, 2, 3});
            fs::rename(source, sandbox / "DisconnectedGame");
            context.Migrate(repo, {});
            Check(HashFile(lib / "mods/Additional/demo.zipmod") == HashFile(mod) &&
                      ResourceContext::PendingSummary(repo).empty(),
                  "MOD retry required original game");
            context.Migrate(repo, {});
            Check(CardLibraryService(repo).Scan(settings.ScanRoots()).Valid == 3 && repo.All().size() == 3,
                  "retry created duplicates");
        }
    }
}

int wmain(int argc, wchar_t **argv)
{
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    try
    {
        Check(argc >= 2, "Missing runtime");
        fs::path runtime = argv[1];
        auto temp = fs::temp_directory_path() / Path("Standalone-" + NewId());
        auto data = argc > 2 ? fs::absolute(argv[2]) : temp;
        if (argc == 2)
        {
            fs::create_directories(temp / "Runtime/Resources");
            fs::copy(runtime / "Standalone", temp / "Runtime/Resources/Standalone", fs::copy_options::recursive);
            fs::copy_file(runtime / "classdata.tpk", temp / "Runtime/classdata.tpk");
            runtime = temp / "Runtime";
            CheckUpgrade(temp / "Upgrade", runtime);
            CheckApplicationLibrary(temp / "ApplicationData", runtime);
            CheckIndependentTextures();
            CheckStrandDye();
            CheckEyePaint();
            CheckLipFinish();
            CheckFaceDecal();
            CheckLashStrips();
        }
        {
            AppSettings s;
            auto context = ResourceContext::Resolve(s, data, runtime);
            auto lib = context.Library;
            context.Initialize(data);
            context.VerifyResources();
            Check(!fs::exists(lib / "abdata") && !fs::exists(lib / "HoneySelect2_Data"), "game files");
            CardRepository repo(data);
            creation::CreationService service(lib, data, runtime);
            auto old = data / "Old";
            fs::create_directories(old / "UserData/chara/female");
            auto path = old / "UserData/chara/female/test.png";
            fs::copy_file(context.Builtin / "female.png", path);
            for (auto name : {"mods/sample/readme.txt", "BepInEx/plugins/sample/data.bin", "UserData/Overlays/mask.png",
                              "abdata/stock.bin", "HoneySelect2_Data/Managed/stock.dll"})
            {
                fs::create_directories((old / name).parent_path());
                WriteAtomic(old / name, Bytes{1, 2, 3});
            }
            auto legacy = AppSettings{};
            legacy.GamePath = Utf8(old);
            auto upgrade = ResourceContext::Resolve(legacy, data, runtime);
            Check(legacy.Standalone && legacy.MigrationSource == Utf8(old) && upgrade.Library == lib,
                  "legacy configuration");
            bool blocked = false;
            try
            {
                ResourceContext{old / "Inside", context.Builtin}.Initialize(data, old);
            }
            catch (const std::invalid_argument &)
            {
                blocked = true;
            }
            Check(blocked && !fs::exists(old / "Inside"), "migration created a directory under source");
            auto studio = data / "Studio";
            auto detached = ResourceContext{studio, context.Builtin};
            detached.Initialize(data);
            WriteAtomic(studio / "StudioNEOV2.exe", Bytes{1});
            blocked = false;
            try
            {
                detached.Initialize(data);
            }
            catch (const std::invalid_argument &)
            {
                blocked = true;
            }
            Check(blocked, "a library marker allowed a Studio installation as the independent resource library");
            auto card = CardParser().Parse(path);
            Check(card.Status == CardStatus::Valid, card.Error);
            card.Favorite = true;
            card.Notes = "迁移";
            repo.Save(card);
            std::stop_source cancel;
            cancel.request_stop();
            try
            {
                context.Migrate(repo, old, {}, cancel.get_token());
                throw std::runtime_error("cancel ignored");
            }
            catch (Cancelled const &)
            {
            }
            Check(repo.FindById(card.Id)->Path == card.Path, "cancel changed source");
            context.Migrate(repo, old);
            for (auto name :
                 {"mods/sample/readme.txt", "BepInEx/plugins/sample/data.bin", "UserData/Overlays/mask.png"})
                Check(HashFile(old / name) == HashFile(lib / name), "missing migrated resource");
            Check(!fs::exists(lib / "abdata") && !fs::exists(lib / "HoneySelect2_Data"), "copied stock data");
            auto moved = repo.FindById(card.Id).value();
            Check(moved.Favorite && moved.Notes == card.Notes && Within(Path(moved.Path), lib) &&
                      HashFile(Path(moved.Path)) == HashFile(path),
                  "incomplete copy");
            context.Migrate(repo, old);
            Check(repo.All().size() == 1, "duplicate card on retry");
            fs::rename(old, data / "Disconnected");
            s.Save(data);
            Check(AppSettings::Load(data).ScanRoots().size() == 2, "library roots");
            Check(CardLibraryService(repo).Scan(s.ScanRoots()).Valid == 1, "scan");
            for (int sex : {0, 1})
            {
                auto doc = service.DefaultCharacter(sex);
                Check(doc.Sex() == sex && doc.Contains("body.shapeValueBody[32]"), "default card invalid");
                if (argc == 2 && sex == 1)
                    CheckIndependentRig(runtime, temp / "IndependentFixture", doc);
                auto project = service.Create("角色", "character", sex);
                auto geometry = service.Reference(project->State());
                Check(!geometry.Bones.empty() && !geometry.Meshes.empty(), "missing reference");
                auto edited = doc.WithValue("face.shapeValueFace[0]", .95f);
                Check(!edited.ContentEquals(doc), "draft");
                if (argc > 2)
                {
                    auto folder = data / (sex ? "Female" : "Male");
                    creation::CharacterRenderBatch batch(lib, data, runtime, {});
                    Json args = {{"views", {"front", "face"}}, {"width", 480}, {"height", 640}};
                    auto images = batch.Render(doc, args, folder, {});
                    auto changed = batch.Render(edited, args, folder / "Edit", {});
                    Check(HashFile(Path(images["images"][1]["path"])) != HashFile(Path(changed["images"][1]["path"])),
                          "unchanged face");
                    std::cout << images.dump() << std::endl;
                    if (argc > 3)
                    {
                        NativeCharacterService characters(lib, data, runtime / "classdata.tpk");
                        auto result = characters.Prepare(card, &edited);
                        auto head = std::find_if(result.Scene->Renderers.begin(), result.Scene->Renderers.end(),
                                                 [](auto &r)
                                                 {
                                                     return r->Role == "head";
                                                 });
                        Check(head != result.Scene->Renderers.end() && (*head)->Mesh->BlendShapes.size() > 50,
                              "missing face shapes");
                        auto overlay = creation::ApplyOverlay(edited, {{"target", "face"}},
                                                              ReadFile(folder / "face.png", 4096 * 4096));
                        auto layered = characters.Prepare(card, &overlay);
                        auto applied = std::find_if(layered.Scene->Renderers.begin(), layered.Scene->Renderers.end(),
                                                    [](auto &r)
                                                    {
                                                        return r->Role == "head";
                                                    });
                        Check(applied != layered.Scene->Renderers.end() &&
                                  (*applied)->Diffuse->Bytes != (*head)->Diffuse->Bytes,
                              "embedded overlay not applied");
                        auto covered = [&]()
                        {
                            int count = 0;
                            for (auto &r : result.Scene->Renderers)
                                if (r->Role == "body" && r->Slot > 0 && r->Visible())
                                    ++count;
                            return count;
                        };
                        Check(covered() == 0, "base layer not hidden");
                        result.Scene->Definition->Visibility.Clothing = 2;
                        ApplyCharacterVisibility(*result.Scene);
                        Check(covered() > 0, "missing base layer after clothing change");
                        result.Scene->Definition->Visibility.Clothing = 0;
                        ApplyCharacterVisibility(*result.Scene);
                        GraphicsDevice graphics;
                        {
                            auto &scene = *result.Scene;
                            IndependentFrame frame(graphics, scene, {});
                            NativeRenderCamera camera;
                            camera.Near = .08f;
                            camera.Far = 1000;
                            camera.FieldOfView = 35;
                            camera.Position = {0, 8, 32};
                            camera.Target = {0, 8, 0};
                            auto render = [&]()
                            {
                                return graphics.Readback(frame.Draw(camera, 320, 360).Texture.Get());
                            };
                            auto before = render();
                            auto counts = frame.MeasureParts(camera, 320, 360);
                            size_t total = 0;
                            for (auto &[name, count] : counts)
                                total += count;
                            Check(total == 320 * 360 && counts.at("clothes") > 800 && counts.at("head") > 50 &&
                                      counts.at("background") > 1000,
                                  "standalone D3D coverage failed");
                            Check(before == render(), "part coverage altered the regular preview");
                        }
                        auto baseline =
                            ExportNativeCharacter(graphics, *result.Scene, *result.Assets, argv[3], folder / "FBX", 0);
                        if (sex == 1)
                        {
                            auto extended = edited.WithValue("accessory.parts[0].type", 361)
                                                .WithValue("accessory.parts[0].id", independent::Bangle);
                            auto item = characters.Prepare(card, &extended);
                            auto save = [&](const std::string &name, bool visible)
                            {
                                item.Scene->Definition->Visibility.Accessories = visible;
                                ApplyCharacterVisibility(*item.Scene);
                                fs::create_directories(folder / name);
                                auto report = ExportNativeCharacter(graphics, *item.Scene, *item.Assets, argv[3],
                                                                    folder / name, 0);
                                Check(report.at("Meshes") == baseline.at("Meshes").get<int>() + int(visible),
                                      "FBX accessory visibility");
                            };
                            save("Wrist", true);
                            save("Hidden", false);
                        }
                        ExportNativeScene(graphics, *result.Scene, *result.Assets, folder / "FBX", {}, true);
                        if (sex == 1)
                        {
                            project->Edit("选择挂点",
                                          [](auto &state)
                                          {
                                              state.Character = state.Character->WithValue("accessory.parts[0].type",
                                                                                           std::int64_t(351));
                                          });
                            auto item = service.NewAsset(project->State(), "accessory", "accessory.parts[0].id",
                                                         "测试配饰", "351::1");
                            auto part =
                                asset::BuildRecipe({{"operations", Json::array({{{"op", "primitive"},
                                                                                 {"primitive", "sphere"},
                                                                                 {"name", "testAccessory"},
                                                                                 {"radius", .35},
                                                                                 {"rings", 8},
                                                                                 {"segments", 12},
                                                                                 {"position", {1.2, 14.8, .8}}}})}},
                                                   geometry);
                            item.Bones = part.Bones;
                            creation::CreationObject object;
                            object.Mesh = creation::MeshDocument::FromMesh(part.Meshes.at(0));
                            item.Objects.push_back(object);
                            project->Edit("添加配饰",
                                          [&](auto &state)
                                          {
                                              state.Assets.push_back(item);
                                          });
                            auto hair =
                                service.NewAsset(project->State(), "hair", "hair.parts[0].id", "测试发型", "300::1");
                            hair.Bones = part.Bones;
                            object.Id = NewId();
                            hair.Objects.push_back(object);
                            project->Edit("添加素材",
                                          [&](auto &state)
                                          {
                                              state.Assets.push_back(hair);
                                          });
                            auto clothes = service.NewAsset(project->State(), "clothes", "clothes.parts[7].id",
                                                            "测试鞋子", "247::1");
                            clothes.Bones = part.Bones;
                            object.Id = NewId();
                            clothes.Objects.push_back(object);
                            project->Edit("添加服装",
                                          [&](auto &state)
                                          {
                                              state.Assets.push_back(clothes);
                                          });
                            auto build = service.Build(
                                {project->Snapshot(), project->Directory(), project->Guid(), project->Revision()});
                            Check(!build.Mod.empty() && build.Character.has_value(), "missing zipmod/card");
                            project->AcceptBuild(build.Report, *build.Character, project->Revision());
                            auto plan = service.PlanInstall(project->State(), project->Id());
                            Check(plan.Conflicts.empty(), plan.Summary());
                            auto installed = service.Install(plan);
                            Check(installed.Status == "installed", "installation failed");
                            service.Rollback(installed.Id);
                            Check(!fs::exists(lib / "mods/HS2Manager" / Path(project->Id() + ".zipmod")),
                                  "rollback failed");
                        }
                    }
                }
            }
        }
        if (argc == 2)
            fs::remove_all(temp);
        std::cout << "PASS independent library" << std::endl;
        return 0;
    }
    catch (std::exception const &e)
    {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}
