#include "Baking/IndependentPbrBake.h"
#include "Images/ImageFiles.h"
#include "IndependentBytecode.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace hs2
{
    namespace
    {
        using Image = std::shared_ptr<const GpuTextureData>;
        using independent::MaterialConstants;

        // 单通道纹理在打包后按目标通道分开写文件。只有整个通道确实为常量才缩为一个像素。
        struct Extent
        {
            int Width = 1, Height = 1;

            void Include(const Image &source, Vector4 uv = {1, 1, 0, 0})
            {
                if (!source)
                    return;
                auto size = [](int input, float scale)
                {
                    if (!std::isfinite(scale))
                        throw std::runtime_error("材质 UV 比例无效");
                    return int(std::clamp(std::ceil(input * std::max(1.f, std::abs(scale))), 1.f, 4096.f));
                };
                Width = std::max(Width, size(source->Width, uv.x));
                Height = std::max(Height, size(source->Height, uv.y));
            }
        };

        bool Constant(const Bytes &pixels)
        {
            for (size_t i = 4; i < pixels.size(); i += 4)
                if (std::memcmp(pixels.data(), pixels.data() + i, 4))
                    return false;
            return true;
        }

        void EnsureFinite(const MaterialConstants &values)
        {
            static_assert(std::is_trivially_copyable_v<MaterialConstants> && sizeof(MaterialConstants) % 16 == 0);
            std::array<float, sizeof(MaterialConstants) / sizeof(float)> fields;
            std::memcpy(fields.data(), &values, sizeof(values));
            if (!std::all_of(fields.begin(), fields.end(),
                             [](float f)
                             {
                                 return std::isfinite(f);
                             }))
                throw std::runtime_error("材质包含无效浮点参数");
        }
    }

    IndependentPbrBake::IndependentPbrBake(GraphicsDevice &graphics, const fs::path &directory, bool hasHead)
        : graphics_(graphics), directory_(directory), hasHead_(hasHead),
          pass_(graphics, {IndependentBackVS, IndependentBackVSSize}, {IndependentBakePS, IndependentBakePSSize},
                sizeof(MaterialConstants))
    {
        fs::create_directories(directory_ / "Textures");
    }

    Json IndependentPbrBake::Bake(const NativeSceneRenderer &r, const std::string &id, std::stop_token token)
    {
        CheckCancelled(token);
        if (id.empty() || id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789") !=
                              std::string::npos)
            throw std::invalid_argument("材质编号无效");
        if (!r.Diffuse || r.Materials.empty() || !r.Materials.front())
            throw std::runtime_error("独立模型缺少底色材质");
        const auto &source = *r.Materials.front();
        const auto &main = r.GlowLayer ? r.GlowLayer->Color : r.Diffuse;
        const auto &name = source.Name.empty() ? r.Diffuse->Name : source.Name;
        std::array<std::unique_ptr<GpuTexture>, 18> textures;
        std::array<ID3D11ShaderResourceView *, 18> views{};
        std::array<ID3D11SamplerState *, 7> samplers{};
        auto upload = [&](size_t slot, int sampler, const Image &image, const char *channel, bool required = false,
                          bool linear = false)
        {
            CheckCancelled(token);
            if (!image)
            {
                if (required)
                    throw std::runtime_error(std::string("导出缺少贴图 ") + channel);
                return false;
            }
            try
            {
                if (image->Dimension != 2 || image->ImageCount != 1 || image->Width < 1 || image->Height < 1 ||
                    image->Width > 8192 || image->Height > 8192)
                    throw std::runtime_error("不支持的贴图尺寸或类型");
                auto &tex = textures[slot];
                if (required && image->Format == 4 && image->Width > 1 && image->Height > 1 &&
                    image->Bytes.size() >= size_t(image->Width) * image->Height * 4)
                {
                    auto format = linear ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                    tex = std::make_unique<GpuTexture>(graphics_, image->Width, image->Height, false, format, true,
                                                       D3D11_FILTER_ANISOTROPIC, 4);
                    graphics_.Context()->UpdateSubresource(tex->Texture.Get(), 0, nullptr, image->Bytes.data(),
                                                           image->Width * 4, 0);
                    tex->GenerateMips(graphics_);
                }
                else
                    tex = std::make_unique<GpuTexture>(graphics_, *image);
                views[slot] = tex->View.Get();
                if (sampler >= 0)
                    samplers[sampler] = tex->Sampler.Get();
                return true;
            }
            catch (const std::exception &error)
            {
                if (required || FAILED(graphics_.Device()->GetDeviceRemovedReason()))
                    throw;
                Issues.insert(id + " " + name + " 缺少 " + channel + " 通道 " + error.what());
                return false;
            }
        };
        upload(0, 0, main, "BaseColor", true);
        bool normal = upload(2, 6, r.NormalMap, "Normal");
        bool surface = upload(3, -1, r.SurfaceMap, "Surface",
                              r.Role == "head" && r.SurfaceMap && r.SurfaceMap->Name == "face_decal", true);
        bool finish = upload(6, -1, r.FinishMap, "Finish", independent::IsCornea(r));
        bool emissive = false;
        if (auto &glow = r.GlowLayer)
        {
            upload(9, -1, glow->Mask, "GlowMask", true, !glow->Ramp);
            if (glow->Ramp)
                upload(10, -1, glow->Ramp, "GlowRamp", true);
            Warnings.insert("流光层按导出时刻烘焙，动画速度和视角相关的光晕未写入 FBX。");
        }
        else if (!source.Floats.contains("IndependentGlow"))
            emissive = upload(9, -1, r.EmissiveMap, "Emission");
        auto state = independent::ResolveMaterial(
            r, {normal, surface, finish, bool(r.ReflectionCube), bool(r.RefractionCube), emissive}, hasHead_);
        independent::DetailMaps detail{};
        detail.StrandDetail = upload(12, 2, r.StrandDetail, "StrandDetail");
        detail.StrandOcclusion = upload(17, 5, r.StrandOcclusion, "StrandOcclusion");
        if (auto &cloth = r.ClothDetail)
        {
            detail.First = upload(14, 3, cloth->Layers[0].Map, "ClothFirst");
            detail.Second = upload(15, 4, cloth->Layers[1].Map, "ClothSecond");
            detail.Mask = upload(16, -1, cloth->Mask, "ClothMask");
        }

        MaterialConstants params{};
        params.Eye = {0, 0, 1, 0};
        params.Tint = source.Colors.at("_Color");
        params.Settings = {1, 0, state.Translucent ? -1.f : 1.f, 0};
        independent::BindMaterial(params, r, state, detail, 1);
        EnsureFinite(params);
        auto draw = [&](Extent size, int mode)
        {
            CheckCancelled(token);
            params.Head.w = float(mode);
            auto format = mode == 0 || mode == 3 ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : DXGI_FORMAT_B8G8R8A8_UNORM;
            GpuTexture target(graphics_, size.Width, size.Height, true, format, false);
            pass_.Draw(target, {reinterpret_cast<const uint8_t *>(&params), sizeof(params)}, views, samplers);
            auto pixels = graphics_.Readback(target.Texture.Get());
            CheckCancelled(token);
            return pixels;
        };
        auto save = [&](const std::string &key, Extent size, Bytes pixels)
        {
            // 同一通道的相同内容可在多个材质间复用，不同色彩空间或行跨度不可共用。
            CheckCancelled(token);
            if (Constant(pixels))
            {
                pixels.resize(4);
                size = {};
            }
            std::string digest = key + "/" + std::to_string(size.Width) + "/" + Sha256(pixels);
            if (auto it = files_.find(digest); it != files_.end())
                return it->second;
            auto path = "Textures/" + id + "_" + key + ".png";
            SavePng(directory_ / Path(path), size.Width, size.Height, pixels);
            files_.emplace(std::move(digest), path);
            CheckCancelled(token);
            return path;
        };

        Extent base;
        base.Include(main, r.GlowLayer ? params.ColorUV : Vector4{1, 1, 0, 0});
        if (r.GlowLayer)
            base.Include(r.GlowLayer->Mask, params.MaskUV);
        if (state.Cornea.w > 0)
            base.Include(r.FinishMap);
        auto albedo = draw(base, 0);
        bool opaque = true;
        for (size_t i = 3; i < albedo.size(); i += 4)
            if (albedo[i] != 255)
            {
                opaque = false;
                break;
            }
        auto kind = state.Category == 1   ? "Hair"
                    : state.Category == 2 ? "Eye"
                    : state.Category == 3 ? "Skin"
                    : state.Category == 4 ? "Eyelash"
                                          : "Surface";
        // 屏幕位置相关的采样不烘入纹理。外部应用能用连续 Alpha 还原发丝间隙，
        // 固定裁切才以 Mask 输出。
        bool blend = state.Translucent || state.HairCoverage == 1.f;
        float cut = state.FinishParams.y;
        if (cut >= 0 && state.Category == 6)
            cut = std::max(.012f * cut, (cut - .53f) / .47f);
        if (cut < 0)
            cut = state.Category == 1 ? std::clamp(.71f * state.StrandResponse.z, .12f, .68f) : .36f;
        Json record = {{"Id", id},
                       {"Name", name},
                       {"SourceShader", "Independent"},
                       {"Role", r.Role},
                       {"Kind", kind},
                       {"BaseColor", save("BaseColor", base, std::move(albedo))},
                       {"Emission", ""},
                       {"HairStreakMask", ""},
                       {"AlphaMode", opaque ? "Opaque" : blend ? "Blend" : "Mask"},
                       {"AlphaCutoff", std::clamp(cut, .001f, 1.f)},
                       {"DoubleSided", true},
                       {"BaseColorSpace", "sRGB"},
                       {"DataColorSpace", "Linear"},
                       {"NormalConvention", "OpenGL +Y"},
                       {"HairExtraGloss", state.FinishParams.w},
                       {"HairStreakStrength", 0},
                       {"HairStreakUv", 1},
                       {"HairStreakColor", {1, 1, 1, 1}}};

        Extent bump, properties;
        if (normal)
            bump.Include(r.NormalMap, params.NormalUV);
        if (detail.StrandDetail)
            bump.Include(r.StrandDetail, params.StrandDetailUV);
        if (surface && state.SkinResponse.z == 0)
            properties.Include(r.SurfaceMap);
        if (finish && state.SkinResponse.y == 0 && state.Cornea.w == 0)
            properties.Include(r.FinishMap);
        if (detail.StrandOcclusion)
            properties.Include(r.StrandOcclusion, params.StrandOcclusionUV);
        if (r.ClothDetail)
        {
            for (int i = 0; i < 2; ++i)
                if (i == 0 ? detail.First : detail.Second)
                {
                    auto include = [&](Extent &size)
                    {
                        size.Include(r.ClothDetail->Layers[i].Map, params.ClothUV[i]);
                        if (detail.Mask)
                            size.Include(r.ClothDetail->Mask, params.ClothMaskUV);
                    };
                    if (params.ClothRelief[i].x != 0)
                        include(bump);
                    auto response = params.ClothResponse[i];
                    if (params.ClothRelief[i].y != 0 || response.x != 0 || response.y != 0)
                        include(properties);
                }
        }
        record["Normal"] = save("Normal", bump, draw(bump, 1));
        auto packed = draw(properties, 2);
        size_t channel = 2;
        for (auto key : {"Metallic", "Roughness", "Occlusion"})
        {
            Bytes gray(packed.size());
            for (size_t i = 0; i < gray.size(); i += 4)
            {
                gray[i] = gray[i + 1] = gray[i + 2] = packed[i + channel];
                gray[i + 3] = 255;
            }
            record[key] = save(key, properties, std::move(gray));
            if (channel)
                --channel;
        }
        auto peak = [](Vector4 c)
        {
            return std::max({c.x, c.y, c.z, 0.f});
        };
        float power = state.EmissiveColor.w * peak(state.EmissiveColor);
        if (state.FabricResponse.w > 0)
            power = state.FabricResponse.w * .29f * peak(params.Tint);
        else if (!emissive)
            power = std::max(1.f, peak(params.Tint)) * state.FinishParams.z * .31f * peak(state.Emission);
        if (power > 0)
        {
            Extent light;
            if (emissive)
                light.Include(r.EmissiveMap, state.EmissiveUV);
            else
            {
                light = base;
                if (surface)
                    light.Include(r.SurfaceMap);
            }
            params.Head.x = std::max(1.f, power);
            EnsureFinite(params);
            record["Emission"] = save("Emission", light, draw(light, 3));
            record["EmissionStrength"] = params.Head.x;
        }
        return record;
    }
}
