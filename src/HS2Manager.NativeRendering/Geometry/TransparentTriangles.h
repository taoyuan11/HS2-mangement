#pragma once
#include "Scene/SceneTypes.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <span>

namespace hs2::independent
{
    // 视图空间中，离相机更远的点 Z 更小。只改变单个子网格的绘制次序，保留绕序、材质和基址。
    // 共用每帧的临时数组，按深度稳定分桶，避免头像转动时对每根发丝作比较排序。
    class TransparentTriangles
    {
    public:
        static bool Supported(const GpuMeshData &mesh)
        {
            return mesh.VertexCount > 0 && mesh.VertexCount <= 262144 &&
                   (mesh.IndexSize == 2 || mesh.IndexSize == 4) &&
                   mesh.IndexBytes.size() / mesh.IndexSize <= 3 * 400000;
        }

        std::vector<float> Depth;
        std::vector<uint8_t> Bytes;

        bool Order(const GpuMeshData &mesh)
        {
            if (!Supported(mesh) || Depth.size() != size_t(mesh.VertexCount))
                return false;
            const size_t count = mesh.IndexBytes.size() / mesh.IndexSize;
            Bytes = mesh.IndexBytes;
            for (auto &part : mesh.Submeshes)
            {
                if (part.Topology != 0 || part.IndexCount <= 3)
                    continue;
                if (part.FirstIndex < 0 || part.IndexCount % 3 || size_t(part.FirstIndex) + part.IndexCount > count)
                    return false;
                const size_t triangles = part.IndexCount / 3;
                centers_.resize(triangles);
                float low = 0, high = 0;
                for (size_t j = 0; j < triangles; ++j)
                {
                    float z = 0;
                    for (size_t k = 0; k < 3; ++k)
                    {
                        auto v = int64_t(mesh.Index(part.FirstIndex + j * 3 + k)) + part.BaseVertex;
                        if (v < 0 || size_t(v) >= Depth.size())
                            return false;
                        z += Depth[size_t(v)];
                    }
                    if (!std::isfinite(z))
                        return false;
                    centers_[j] = z;
                    low = j == 0 ? z : std::min(low, z);
                    high = j == 0 ? z : std::max(high, z);
                }
                if (high - low <= 1e-6f)
                    continue;
                if (!std::isfinite(high - low))
                    return false;
                constexpr size_t bins = 2048;
                std::array<uint32_t, bins> offsets{};
                auto key = [scale = float(bins - 1) / (high - low), low](float z)
                {
                    return std::min(uint32_t((z - low) * scale), uint32_t(bins - 1));
                };
                for (float z : centers_)
                    ++offsets[key(z)];
                uint32_t start = 0;
                for (auto &offset : offsets)
                {
                    auto n = offset;
                    offset = start;
                    start += n;
                }
                size_t width = size_t(mesh.IndexSize) * 3;
                size_t base = size_t(part.FirstIndex) * mesh.IndexSize;
                for (size_t j = 0; j < triangles; ++j)
                {
                    auto target = offsets[key(centers_[j])]++;
                    std::memcpy(Bytes.data() + base + target * width, mesh.IndexBytes.data() + base + j * width, width);
                }
            }
            return true;
        }

    private:
        std::vector<float> centers_;
    };
}
