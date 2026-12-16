#include "Character/IndependentTexture.h"
#include "Character/IndependentRig.h"
#include "Geometry/StrandOcclusion.h"
#include "Common/Core.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace hs2::independent
{
    namespace
    {
        struct Texel
        {
            Vector2 UV;
            float Blocked;
        };

        // 只给有真实 UV 覆盖的部分写入遮蔽。重叠图集取最亮的一层，避免前后片共享
        // UV 时把内层的阴影投射到外层。越过重复边界的三角形按贴图环绕方式处理。
        bool Raster(std::span<uint8_t> mask, int width, int height, const Texel &a, const Texel &b,
                    const Texel &c, bool repeatU, bool repeatV, int &budget)
        {
            const float u = b.UV.x - a.UV.x, v = b.UV.y - a.UV.y;
            const float s = c.UV.x - a.UV.x, t = c.UV.y - a.UV.y;
            const float det = u * t - v * s;
            if (std::abs(det) < .0001f)
                return true;
            const int left = int(std::ceil(std::min({a.UV.x, b.UV.x, c.UV.x})));
            const int right = int(std::floor(std::max({a.UV.x, b.UV.x, c.UV.x})));
            const int top = int(std::ceil(std::min({a.UV.y, b.UV.y, c.UV.y})));
            const int bottom = int(std::floor(std::max({a.UV.y, b.UV.y, c.UV.y})));
            const int64_t cost = int64_t(right - left + 1) * (bottom - top + 1);
            if (cost > budget)
                return false;
            budget -= int(cost);
            for (int y = top; y <= bottom; ++y)
            {
                if (!repeatV && (y < 0 || y >= height))
                    continue;
                const int row = ((y % height + height) % height) * width;
                for (int x = left; x <= right; ++x)
                {
                    if (!repeatU && (x < 0 || x >= width))
                        continue;
                    const float dx = x - a.UV.x, dy = y - a.UV.y;
                    const float db = (dx * t - dy * s) / det;
                    const float dc = (dy * u - dx * v) / det;
                    const float da = 1.f - db - dc;
                    if (std::min({da, db, dc}) < -.0001f)
                        continue;
                    const float shade = std::clamp(da * a.Blocked + db * b.Blocked + dc * c.Blocked, 0.f, 1.f);
                    auto &cell = mask[row + (x % width + width) % width];
                    cell = std::min(cell, uint8_t(164 * shade + .5f));
                }
            }
            return true;
        }
    }

    bool MeshOcclusion::Apply(NativeSceneRenderer &renderer, ResourceResolution &record, std::stop_token token)
    {
        CheckCancelled(token);
        if (!renderer.Mesh || renderer.Materials.empty() || !renderer.Materials.front() || !remaining_)
            return false;
        auto &material = *renderer.Materials.front();
        const auto &mesh = *renderer.Mesh;
        auto source = renderer.FinishMap;
        if (material.Floats.contains("IndependentOcclusionOverride") ||
            material.Floats.contains("IndependentHair") || mesh.VertexCount < 3 ||
            size_t(mesh.VertexCount) > vertices_ || mesh.VertexBytes.size() != size_t(mesh.VertexCount) * sizeof(Vertex) ||
            (source && (!HasRgbaPixels(*source) || source->Width > 1024 || source->Height > 1024)))
            return false;

        const int width = source ? source->Width : 256, height = source ? source->Height : 256;
        const size_t count = size_t(width) * height;
        if (pixels_ < count)
            return false;
        --remaining_;
        pixels_ -= count;
        vertices_ -= mesh.VertexCount;
        std::vector<Vector3> positions(mesh.VertexCount), normals(mesh.VertexCount);
        std::vector<Texel> vertices(mesh.VertexCount);
        for (int i = 0; i < mesh.VertexCount; ++i)
        {
            Vertex vertex;
            std::memcpy(&vertex, mesh.VertexBytes.data() + i * sizeof(Vertex), sizeof(Vertex));
            if (!(std::abs(vertex.UV.x) < 128 && std::abs(vertex.UV.y) < 128))
                return false;
            positions[i] = vertex.Position;
            normals[i] = sim::Unit(vertex.Normal);
            vertices[i].UV = {vertex.UV.x * width - .5f, vertex.UV.y * height - .5f};
        }
        auto shade = StrandOcclusion(mesh, positions, normals, token);
        CheckCancelled(token);
        if (shade.empty())
            return false;
        for (size_t i = 0; i < vertices.size(); ++i)
            vertices[i].Blocked = shade[i];

        // 投影阶段已检查所有三角形的索引范围。逐段使用同样的 BaseVertex 和 FirstIndex。
        std::vector<uint8_t> mask(count, 255);
        int budget = 8 * 1024 * 1024;
        const bool repeatU = !source || source->WrapU == 0, repeatV = !source || source->WrapV == 0;
        for (const auto &part : mesh.Submeshes)
        {
            if (part.Topology != 0)
                continue;
            for (int i = 0; i < part.IndexCount; i += 3)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                auto at = [&](int j) -> const Texel &
                {
                    return vertices[size_t(int64_t(mesh.Index(size_t(part.FirstIndex) + i + j)) + part.BaseVertex)];
                };
                if (!Raster(mask, width, height, at(0), at(1), at(2), repeatU, repeatV, budget))
                    return false;
            }
        }
        if (std::none_of(mask.begin(), mask.end(), [](auto v) { return v != 255 && v > 0; }))
            return false;
        auto result = std::make_shared<GpuTextureData>();
        if (source)
            *result = *source;
        else
        {
            result->Width = width;
            result->Height = height;
            result->Srgb = false;
            result->Format = 4;
            result->Bytes.resize(count * 4);
        }
        result->Name = (source ? source->Name : material.Name) + ".meshAO";
        for (size_t i = 0; i < count; ++i)
        {
            result->Bytes[i * 4 + 2] = mask[i] == 255 ? 0 : mask[i];
            if (!source)
                result->Bytes[i * 4 + 3] = 255;
        }
        if (!source)
        {
            auto copy = std::make_shared<GpuMaterialData>(material);
            copy->Floats["IndependentOcclusionOnly"] = 1;
            renderer.Materials.front() = std::move(copy);
        }
        renderer.FinishMap = std::move(result);
        record.FallbackTexture(renderer.Materials.front()->Name + " · 按当前网格计算的环境遮蔽");
        return true;
    }
}
