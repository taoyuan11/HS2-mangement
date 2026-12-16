#pragma once
#include "Character/IndependentAppearance.h"
#include "Editing/ClothingPattern.h"
#include <array>
#include <span>

namespace hs2::independent
{
    // 原始花纹与独立纹样使用相同的采样和染色流程，卡内选择始终不变。
    struct FabricPatterns
    {
        std::array<const GpuTextureData *, 3> Masks{};
        Vector2 Scale{1, 1};
        bool Active() const { return Masks[0] || Masks[1] || Masks[2]; }
    };

    std::optional<GpuTextureData> IndependentPattern(int id);

    // 按目标纹理的像素覆盖范围选取花纹细节层次，重复采样在边缘也要连续。
    class FabricPrint
    {
    public:
        FabricPrint(const FabricPatterns &patterns, const Parameter &colors, int width, int height,
                    std::stop_token token = {});
        uint8_t Apply(int x, int y, const std::array<int, 3> &mask, int sum, std::array<Vector4, 4> &tints) const;

    private:
        struct Region
        {
            int Width = 0, Height = 0;
            std::vector<uint8_t> Coverage;
            Vector4 Dye{};
            Vector2 Origin{}, Right{}, Down{};
            float Sample(int x, int y) const;
        };
        std::array<Region, 3> regions_{};
    };
}
