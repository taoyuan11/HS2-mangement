#include "Geometry/StrandOcclusion.h"
#include "Animation/SimulationMath.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <future>
#include <limits>
#include <thread>

namespace hs2::independent
{
    using namespace sim;

    namespace
    {
        // 发片通常是双面、开口的三角面。按投影方向各记一次最外层，避免重复三角形把内部压成黑色。
        struct Range
        {
            float Near = -std::numeric_limits<float>::max(), Far = std::numeric_limits<float>::max();
            void Add(float value)
            {
                Near = std::max(Near, value);
                Far = std::min(Far, value);
            }
        };

        struct Triangle
        {
            uint32_t A, B, C;
        };

        constexpr int Side = 320;
        constexpr int MaxTriangles = 400000;
        constexpr int MaxSamples = 8 * 1024 * 1024;

        bool Draw(std::span<Range> grid, const Vector3 &a, const Vector3 &b, const Vector3 &c, int &budget)
        {
            auto u = b - a, v = c - a;
            float area = u.x * v.y - u.y * v.x;
            if (std::abs(area) < .001f)
                return true;
            int left = int(std::ceil(std::min({a.x, b.x, c.x})));
            int right = int(std::floor(std::max({a.x, b.x, c.x})));
            int top = int(std::ceil(std::min({a.y, b.y, c.y})));
            int bottom = int(std::floor(std::max({a.y, b.y, c.y})));
            budget -= (right - left + 1) * (bottom - top + 1);
            if (budget < 0)
                return false;
            float inverse = 1 / area;
            for (int y = top; y <= bottom; ++y)
                for (int x = left; x <= right; ++x)
                {
                    float dx = x - a.x, dy = y - a.y;
                    float i = (dx * v.y - dy * v.x) * inverse;
                    float j = (dy * u.x - dx * u.y) * inverse;
                    if (i >= 0 && j >= 0 && i + j <= 1)
                        grid[y * Side + x].Add(a.z + i * u.z + j * v.z);
                }
            return true;
        }

        // 用斜投影补足几乎平行于正面的发片。同一张图可同时测量前后两侧。
        bool Project(std::span<const Vector3> points, std::span<const Triangle> triangles, Vector3 axis,
                     std::span<Vector3> projected, std::span<Range> grid, std::span<float> result,
                     std::span<const Vector3> normals, std::stop_token token)
        {
            auto forward = Unit(axis);
            auto right = Unit(Cross(forward, std::abs(forward.y) < .9f ? Vector3{0, 1, 0} : Vector3{1, 0, 0}));
            auto up = Cross(right, forward);
            Range u, v;
            for (size_t i = 0; i < points.size(); ++i)
            {
                auto p = points[i];
                projected[i] = {Dot(p, right), Dot(p, up), Dot(p, forward)};
                u.Add(projected[i].x);
                v.Add(projected[i].y);
            }
            float scale = (Side - 6) / std::max({1.f, u.Near - u.Far, v.Near - v.Far});
            for (auto &p : projected)
            {
                p.x = (p.x - u.Far) * scale + 2;
                p.y = (p.y - v.Far) * scale + 2;
            }
            std::fill(grid.begin(), grid.end(), Range{});
            int budget = MaxSamples;
            for (const auto &t : triangles)
                if (!Draw(grid, projected[t.A], projected[t.B], projected[t.C], budget))
                    return false;

            for (size_t i = 0; i < projected.size(); ++i)
            {
                if ((i & 4095) == 0 && token.stop_requested())
                    return false;
                auto p = projected[i];
                float cosine = normals.empty() ? 0 : Dot(normals[i], forward);
                int x = int(p.x + .5f), y = int(p.y + .5f);
                float shade = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                    {
                        auto &depth = grid[(y + dy) * Side + x + dx];
                        if (depth.Near < depth.Far)
                            continue;
                        auto block = [](float gap) { return std::clamp((gap - .03f) * 6.f, 0.f, 1.f); };
                        float high = block(depth.Near - p.z), low = block(p.z - depth.Far);
                        if (!normals.empty())
                        {
                            shade += std::abs(cosine) * (cosine > 0 ? high : low) * 2;
                            continue;
                        }
                        // 侧光在单面外层仍有贡献。两边都有外层挡光时，环境光进一步衰减。
                        shade += (.38f + .25f * forward.y) * high + (.38f - .25f * forward.y) * low +
                                 .24f * high * low;
                    }
                result[i] = shade * (1.f / 9);
            }
            return true;
        }
    }

    std::vector<float> StrandOcclusion(const GpuMeshData &mesh, std::span<const Vector3> positions,
                                       std::span<const Vector3> normals, std::stop_token token)
    {
        if (token.stop_requested() || (!normals.empty() && normals.size() != positions.size()))
            return {};
        for (auto n : normals)
            if (!(LengthSquared(n) <= 1.001f))
                return {};
        if (positions.empty() || positions.size() > 300000 || positions.size() != size_t(mesh.VertexCount) ||
            (mesh.IndexSize != 2 && mesh.IndexSize != 4))
            return {};
        for (auto p : positions)
            if (!(LengthSquared(p) < 10000.f))
                return {};
        std::vector<Triangle> triangles;
        size_t size = mesh.IndexBytes.size() / mesh.IndexSize;
        for (const auto &part : mesh.Submeshes)
        {
            if (part.Topology != 0)
                continue;
            if (part.FirstIndex < 0 || part.IndexCount < 0 || part.IndexCount % 3 != 0 ||
                size_t(part.FirstIndex) + part.IndexCount > size ||
                triangles.size() + part.IndexCount / 3 > MaxTriangles)
                return {};
            for (int i = 0; i < part.IndexCount; i += 3)
            {
                auto at = [&](int j)
                {
                    auto index = int64_t(mesh.Index(size_t(part.FirstIndex) + i + j)) + part.BaseVertex;
                    return index >= 0 && index < mesh.VertexCount ? uint32_t(index) : uint32_t(positions.size());
                };
                Triangle t{at(0), at(1), at(2)};
                if (std::max({t.A, t.B, t.C}) >= positions.size())
                    return {};
                triangles.push_back(t);
            }
        }
        if (triangles.empty())
            return {};
        constexpr std::array<Vector3, 7> axes{
            {{0, 1, 0}, {0, 0, 1}, {1, 0, 0}, {1, 1, 1}, {-1, 1, 1}, {1, 1, -1}, {-1, 1, -1}}};
        // 切换发型时只算一次。较大的模型按投影方向分工，按固定顺序求和，避免线程调度改变结果。
        std::array<std::vector<float>, axes.size()> samples;
        const auto workers = triangles.size() < 3000 ? 1u : std::clamp(std::thread::hardware_concurrency(), 1u, 4u);
        auto draw = [&](unsigned first)
        {
            std::vector<Vector3> projected(positions.size());
            std::vector<Range> grid(Side * Side);
            for (size_t j = first; j < axes.size(); j += workers)
            {
                samples[j].resize(positions.size());
                if (token.stop_requested() ||
                    !Project(positions, triangles, axes[j], projected, grid, samples[j], normals, token))
                    return false;
            }
            return true;
        };
        std::array<std::future<bool>, 3> pending;
        for (unsigned j = 1; j < workers; ++j)
            pending[j - 1] = std::async(std::launch::async | std::launch::deferred, draw, j);
        if (!draw(0))
            return {};
        for (unsigned j = 1; j < workers; ++j)
            if (!pending[j - 1].get())
                return {};
        auto result = std::move(samples[0]);
        for (size_t j = 1; j < axes.size(); ++j)
            for (size_t i = 0; i < result.size(); ++i)
                result[i] += samples[j][i];
        for (auto &value : result)
            value = std::clamp(value / float(axes.size()), 0.f, 1.f);
        return result;
    }
}
