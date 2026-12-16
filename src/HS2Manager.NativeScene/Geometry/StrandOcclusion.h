#pragma once
#include "Scene/SceneTypes.h"
#include <span>
#include <stop_token>

namespace hs2::independent
{
    // 有法线的衣物和发饰只测朝外半球，不让背面遮住凸起。双面发片同时统计两侧。
    // 超出采样预算、中止或格式无效时返回空数组。
    std::vector<float> StrandOcclusion(const GpuMeshData &mesh, std::span<const Vector3> positions,
                                       std::span<const Vector3> normals = {}, std::stop_token token = {});
}
