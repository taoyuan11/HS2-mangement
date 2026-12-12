#pragma once
#include "Character/IndependentRig.h"
#include <stop_token>

namespace hs2::independent
{
    struct Corner
    {
        unsigned Index;
        Vector2 UV;
    };

    constexpr int Tights = 14, StrapShorts = 204;
    void RefineSkin(GpuMeshData &mesh, std::stop_token token);
    void BuildLegwear(NativeSceneRenderer &renderer, const Rig &rig, const NativeSceneRenderer &model,
                      const Parameter &info, Vector4 skin, std::span<const unsigned> bodyIndices);

    // 只在装配时采样身体表面，逐帧沿用校正过的参考姿势和蒙皮。
    void FitClothes(const Rig &rig, const NativeCharacterScene &scene, std::vector<Vector3> &body,
                    std::span<const Corner> corners, std::span<const unsigned> indices, std::vector<int> &hidden,
                    std::stop_token token);
}
