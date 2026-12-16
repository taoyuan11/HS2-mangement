#pragma once
#include "Character/CharacterCatalog.h"
#include "Character/IndependentPattern.h"
#include <compare>
#include <functional>
#include <map>
#include <tuple>

namespace hs2::independent
{
    // 统一为独立预览、覆盖图合成、模型导出共用的 RGBA 纹理。
    GpuTextureData Rgba(GpuTextureData texture, int preferredSize = 0);
    inline bool HasRgbaPixels(const GpuTextureData &map)
    {
        return map.Format == 4 && map.Width > 0 && map.Width <= 8192 && map.Height > 0 && map.Height <= 8192 &&
               map.Bytes.size() >= size_t(map.Width) * map.Height * 4;
    }

    void MissingMaterialChannel(ResourceResolution &report, const GpuMaterialData &material,
                                const std::string &channel, std::string_view detail = {});
    std::string MaterialName(std::string name);
    using ClothImageLoader = std::function<std::shared_ptr<const GpuTextureData>(GpuAssetPointer)>;
    std::shared_ptr<const NativeClothDetail>
    ResolveClothDetail(const GpuMaterialData &material, CharacterDefinition &definition, std::string_view role,
                       int slot, const ClothImageLoader &load, ResourceResolution *report, std::stop_token token = {});
    std::optional<float> GrayDetailCenter(const GpuTextureData &map);
    bool ClothDetailBinding(const GpuMaterialData &material, const std::string &key,
                            const GpuTextureData &map, NativeClothDetail::Layer &layer);
    bool UsesGlossAlpha(const GpuTextureData &map);
    bool UsesFabricBlend(const GpuMaterialData &material, const GpuTextureData &map);
    bool HasEncodedNormalY(const GpuTextureData &map);
    bool StrandOcclusionBinding(const GpuMaterialData &material, Vector4 &uv);
    bool StrandDetailNormal(const GpuTextureData &map);
    bool StrandDetailBinding(const GpuMaterialData &material, Vector4 &uv, float &amplitude);
    bool MasksWholeBody(const GpuTextureData &mask);
    bool ApplyGlowMask(GpuTextureData &texture, const GpuTextureData &mask, GpuMaterialData &material,
                       std::stop_token token = {});
    std::optional<GpuTextureData> NamedTexture(NativeGpuAssetReader &reader, const std::string &name,
                                               int preferredSize = 0);
    std::string DyeMaskName(const NativeAssetEntry &entry, std::string_view material, std::string_view texture);
    bool DecodeStrandIds(GpuTextureData &texture, GpuMaterialData &material, std::stop_token token = {});
    bool ApplyHairOrnament(GpuMaterialData &material, const Parameter &parameters, int slot, bool opaque);
    bool UsesHairDye(const NativeAssetEntry &entry);
    bool UnrelatedOcclusion(const GpuTextureData &albedo, const GpuTextureData &occlusion);
    bool SheerLegwear(const GpuMaterialData &material, const GpuTextureData &image);
    bool ReflectiveInlay(const GpuTextureData &albedo, const GpuTextureData &occlusion);

    // 同一角色共用未修改的材质图。染色、覆盖层与材质编辑仍单独保存在各个部件中。
    class SharedMaterialMaps
    {
      public:
        SharedMaterialMaps(CharacterCatalog &catalog, std::shared_ptr<UnityBlockCache> cache)
            : catalog_(catalog), cache_(std::move(cache))
        {
        }
        std::optional<GpuTextureData> Strands(const NativeAssetEntry &entry, std::string_view field,
                                              std::stop_token token, std::string *provider,
                                              bool explicitHair = false, bool embedded = false);
        std::shared_ptr<const GpuTextureData> Texture(NativeGpuAssetReader &reader, const std::filesystem::path &bundle,
                                                      GpuAssetPointer pointer, std::stop_token token);
        bool Recover(GpuTextureData &image, const std::shared_ptr<const GpuTextureData> &normal,
                     const std::shared_ptr<const GpuTextureData> &shade, std::stop_token token);
        void Bind(NativeSceneRenderer &renderer, NativeGpuAssetReader &reader, const std::filesystem::path &bundle,
                  std::stop_token token, ResourceResolution *resolution = nullptr);

      private:
        CharacterCatalog &catalog_;
        std::shared_ptr<UnityBlockCache> cache_;
        std::uint64_t remaining_ = 96 * 1024 * 1024;
        using Image = std::shared_ptr<const GpuTextureData>;
        using StrandKey = std::tuple<std::filesystem::path, std::string, std::string, std::string, std::string, bool>;
        std::map<std::pair<Image, Image>, Bytes> ridges_;
        struct StrandSource
        {
            std::optional<GpuTextureData> Image;
            std::string Provider;
        };
        std::map<StrandKey, StrandSource> strands_;
        std::map<std::pair<std::filesystem::path, int64_t>, Image> images_, cubes_;
    };

    struct Surface
    {
        std::shared_ptr<GpuTextureData> Texture;
        std::shared_ptr<GpuMaterialData> Material;
        std::shared_ptr<const GpuTextureData> Normal, Properties, Finish;
        std::shared_ptr<const NativeGlowLayer> GlowLayer;
        std::shared_ptr<const GpuTextureData> Emissive;
        bool MissingOcclusion = false;
        std::shared_ptr<const NativeClothDetail> ClothDetail;
    };

    class MeshOcclusion
    {
      public:
        // 按切分后的子网格计算。材质可共享，几何遮蔽不跨子网格复用。
        bool Apply(NativeSceneRenderer &renderer, ResourceResolution &record, std::stop_token token = {});

      private:
        size_t vertices_ = 380000, pixels_ = 4 * 1024 * 1024;
        int remaining_ = 20;
    };

    bool IsGradientGlow(const GpuMaterialData &material);
    bool PrepareGradientGlow(Surface &surface, GpuTextureData mask, GpuTextureData ramp, std::stop_token token = {});
    bool PrepareGlow(Surface &surface, GpuTextureData mask, std::string_view maskProperty, std::stop_token token = {});

    std::shared_ptr<const GpuTextureData>
    ApplyDyeMask(GpuTextureData &texture, const GpuTextureData &mask, GpuMaterialData &material,
                 const Parameter &colors, const CharacterDefinition &definition, const std::string &role, int slot,
                 std::stop_token token = {}, const FabricPatterns *patterns = nullptr,
                 Bytes *patternZones = nullptr);

    bool ApplyStrandTexture(GpuTextureData &texture, GpuMaterialData &material, CharacterDefinition &definition, int slot,
                            std::stop_token token = {});
    Bytes StrandRidges(const GpuTextureData &normal, const GpuTextureData &shade, std::stop_token token = {});
    bool ApplyStrandCoverage(GpuTextureData &texture, const GpuTextureData &normal, std::stop_token token = {});
    // 同一个预制件里可能有多组发片使用同一材质，染色区开关由各自的 CmpHair 指定。
    struct StrandSettings
    {
        bool Explicit = false, Top = true, Under = true;
        auto operator<=>(const StrandSettings &) const = default;
    };
    void SetStrandSettings(GpuMaterialData &material, const NativeAssetEntry &entry, StrandSettings settings);
    void ApplyHairDye(GpuTextureData &texture, const GpuTextureData *gradient, GpuMaterialData &material,
                      const Parameter &parameters, const CharacterDefinition &definition, const std::string &role,
                      int slot, int ornament, std::stop_token token = {});
    void ApplyMaterialEdits(Surface &surface, CharacterDefinition &definition, const std::string &role, int slot,
                            std::stop_token token = {});
    Surface LoadSurface(NativeGpuAssetReader &reader, const GpuAssetPointer &pointer, const NativeAssetEntry &entry,
                        CharacterDefinition &definition, const Parameter &parameters, const std::string &role, int slot,
                        int ornament, SharedMaterialMaps &images, const std::filesystem::path &bundle,
                        std::stop_token token, ResourceResolution *resolution = nullptr, StrandSettings settings = {},
                        const FabricPatterns *patterns = nullptr);
}
