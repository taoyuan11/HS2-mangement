#pragma once
#include "Scene/SceneTypes.h"
#include <span>

namespace hs2::independent
{
    // 非负的局部遮蔽量。过大的输入退回普通照明。
    std::vector<float> StrandOcclusion(const GpuMeshData &mesh, std::span<const Vector3> positions);
}
