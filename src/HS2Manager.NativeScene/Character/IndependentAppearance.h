#pragma once
#include "Character/CharacterDefinition.h"
#include <span>
#include <stop_token>
#include <map>

namespace hs2::independent
{
    const Parameter &ItemAt(const Parameter &list, size_t index);
    Vector4 Color(const Parameter &parameter, Vector4 fallback = {1, 1, 1, 1});
    float Slider(const Parameter &values, size_t i);

    struct AppearanceMaps
    {
        std::map<std::string, GpuTextureData> Maps;
        static bool Supports(int category);
        void Store(const std::string &property, GpuTextureData texture);
        const GpuTextureData *Get(const std::string &property) const;
        void Skin(GpuTextureData &texture, const Parameter &face) const;
        std::shared_ptr<const GpuTextureData> Body(GpuTextureData &texture, const Parameter &body,
                                                   std::span<const uint8_t> coverage, std::stop_token token) const;
        void Eyes(GpuTextureData &texture, const Parameter &face) const;
        void BrowsAndLashes(GpuTextureData &texture, const Parameter &face, bool brow) const;
    };

    void PaintLining(GpuTextureData &texture, const NativeCharacterScene &scene, std::span<const uint8_t> coverage);
    GpuTextureData ImageLayer(const EmbeddedTextureReference &source, int width = 0, int height = 0);
    void ApplyLayers(GpuTextureData &texture, CharacterDefinition &definition, const std::string &role, int slot,
                     std::stop_token token);
}
