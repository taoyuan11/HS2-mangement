#pragma once
#include "Character/IndependentRig.h"
#include <stop_token>

namespace hs2::independent
{
    // 缺少发型模型时，由独立头模的实际轮廓和人物卡的发色、分束参数生成。
    void BuildLayeredHair(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                          const Parameter &parameters, bool fringe, bool rootsOnly);
    void BuildPartedFringe(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                           const Parameter &parameters);
    void BuildHairline(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                       const Parameter &parameters, const GpuTextureData &strands);
    void FitHairRoots(const GpuMeshData &skull, NativeSceneRenderer &hair, std::stop_token token);
}
