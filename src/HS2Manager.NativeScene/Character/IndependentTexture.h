#pragma once
#include "Character/CharacterCatalog.h"

namespace hs2::independent
{
    // 统一为独立预览、覆盖图合成、模型导出共用的 RGBA 纹理。
    GpuTextureData Rgba(GpuTextureData texture);
    std::optional<GpuTextureData> NamedTexture(NativeGpuAssetReader &reader, const std::string &name);

    struct Surface
    {
        std::shared_ptr<GpuTextureData> Texture;
        std::shared_ptr<GpuMaterialData> Material;
        std::shared_ptr<const GpuTextureData> Normal, Properties;
    };

    void ApplyMaterialEdits(Surface &surface, CharacterDefinition &definition, const std::string &role, int slot,
                            std::stop_token token = {});
    Surface LoadSurface(NativeGpuAssetReader &reader, const GpuAssetPointer &pointer, const NativeAssetEntry &entry,
                        CharacterDefinition &definition, const Parameter &parameters, const std::string &role, int slot,
                        std::stop_token token);
}
