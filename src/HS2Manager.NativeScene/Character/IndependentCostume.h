#pragma once
#include "Character/IndependentFitting.h"

namespace hs2::independent
{
    void BuildBoots(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &shoe, float rise,
                    std::span<const Vector3> points, std::span<const Corner> body, bool sneakers = false);

    struct CostumeHints
    {
        Vector3 Accent{}, SleeveColor{};
        float Hem = 0, Shoulders = 0;
        bool CroppedCrown = false;
    };

    CostumeHints ReadCostumeHints(std::span<const uint8_t> portrait);
    void BuildSkirt(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &upper, const Parameter &lower,
                    const CostumeHints &hints);
    void BuildSleeves(NativeSceneRenderer &renderer, const Rig &rig, const CostumeHints &hints);
    void BuildCrest(NativeSceneRenderer &renderer, const Rig &rig, const CostumeHints &hints, float scale);
    void BuildVisor(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &accessory, float scale);
    void BuildPleatedSkirt(NativeSceneRenderer &renderer, const Rig &rig,
                           std::shared_ptr<const GpuTextureData> pattern);
}
