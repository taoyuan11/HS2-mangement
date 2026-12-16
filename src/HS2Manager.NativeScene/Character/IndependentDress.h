#pragma once
#include "Character/IndependentRig.h"

namespace hs2::independent
{
    // 原版目录中使用该编号的立领连衣裙，以自制模型和纹样在独立库里显示。
    constexpr int MandarinDress = 202;
    struct CostumeHints;
    void BuildDress(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &clothes,
                    std::span<const uint8_t> pattern, bool bodice = false,
                    std::shared_ptr<const GpuTextureData> jersey = {}, const CostumeHints *cut = nullptr);
}
