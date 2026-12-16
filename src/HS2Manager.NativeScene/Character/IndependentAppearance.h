#pragma once
#include "Character/CharacterDefinition.h"
#include "Common/Core.h"
#include <array>
#include <span>
#include <stop_token>
#include <map>

namespace hs2
{
    struct ResourceResolution;
}

namespace hs2::independent
{
    const Parameter &ItemAt(const Parameter &list, size_t index);
    Vector4 Color(const Parameter &parameter, Vector4 fallback = {1, 1, 1, 1});
    float Slider(const Parameter &values, size_t i);
    void SetHairFinish(GpuMaterialData &material, const Parameter &parameters);

    struct LashCoordinates
    {
        float Along, Height;
        bool Upper;
    };
    LashCoordinates LashLayout(float u, float v);

    struct FaceDecalLayer
    {
        std::shared_ptr<GpuTextureData> Image;
        float Specular = 0;
    };

    struct AppearanceMaps
    {
        std::map<std::string, GpuTextureData> Maps;
        std::array<bool, 2> PointPaint{}, MissingPupil{};
        void DescribeEyes(const Parameter &face, std::map<std::string, ResourceResolution> &records);
        static bool Supports(int category);
        bool UsePointPaint(const std::string &property, const std::string &mask);
        void Store(const std::string &property, GpuTextureData texture);
        const GpuTextureData *Get(const std::string &property) const;
        void SetLipFinish(GpuMaterialData &material, const Parameter &face) const;
        std::shared_ptr<const GpuTextureData> Skin(GpuTextureData &texture, const Parameter &face, std::stop_token token,
                                                   FaceDecalLayer *decals = nullptr) const;
        std::shared_ptr<const GpuTextureData> Body(GpuTextureData &texture, const Parameter &body,
                                                   std::span<const uint8_t> coverage, std::stop_token token) const;
        void Eyes(GpuTextureData &texture, const Parameter &face,
                  std::shared_ptr<GpuTextureData> *cornea = nullptr, std::stop_token token = {},
                  std::string_view omit = {}, Json *trace = nullptr) const;
        const GpuTextureData *LashMask() const;
        static void PaintLashStrips(GpuTextureData &texture, const Parameter &face, const GpuTextureData &map);
        void BrowsAndLashes(GpuTextureData &texture, const Parameter &face, bool brow) const;
    };

    void SetNailPolish(GpuMaterialData &material, const Parameter &body);
    void PaintLining(GpuTextureData &texture, const NativeCharacterScene &scene, std::span<const uint8_t> coverage);
    enum class TextureLayout { Builtin, Mod };
    GpuTextureData ImageLayer(const EmbeddedTextureReference &source, TextureLayout layout, int width = 0,
                              int height = 0);
    void ApplyLayers(GpuTextureData &texture, CharacterDefinition &definition, const std::string &role, int slot,
                     TextureLayout layout, std::stop_token token,
                     std::shared_ptr<GpuTextureData> *makeup = nullptr, std::span<uint8_t> patternZones = {});
}
