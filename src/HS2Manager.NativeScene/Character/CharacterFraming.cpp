#include "Character/CharacterFraming.h"
#include "Common/Core.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace hs2
{
    NativeRendererBounds MeasureDrawnBounds(const NativeCharacterScene &scene, bool face, std::stop_token token)
    {
        Vector3 lo{FLT_MAX, FLT_MAX, FLT_MAX}, hi{-FLT_MAX, -FLT_MAX, -FLT_MAX};
        bool found = false;
        for (auto &r : scene.Renderers)
        {
            CheckCancelled(token);
            if (!r->Visible() || !r->HasGeometry() || (face && r->Node->Name != "o_head"))
                continue;
            auto positions = r->BakeReferenceMesh().Positions;
            auto &mesh = *r->Mesh;
            // 分材质、遮挡和辅助网格会保留不再绘制的顶点。仅测量各子网格实际使用的蒙皮位置。
            std::vector<bool> used(positions.size());
            for (auto &sub : mesh.Submeshes)
                for (int j = 0; j < sub.IndexCount; ++j)
                {
                    if (!(j & 32767))
                        CheckCancelled(token);
                    auto index = int64_t(mesh.Index(size_t(sub.FirstIndex) + j)) + sub.BaseVertex;
                    if (index < 0 || size_t(index) >= positions.size())
                        throw std::runtime_error("人物网格引用了无效的顶点");
                    if (used[size_t(index)])
                        continue;
                    used[size_t(index)] = true;
                    auto p = r->Node->TransformPoint(positions[size_t(index)]);
                    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                        continue;
                    lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
                    hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
                    found = true;
                }
        }
        if (!found)
        {
            if (face)
                return MeasureDrawnBounds(scene, false, token);
            throw std::runtime_error("人物没有可显示的几何结构。");
        }
        NativeRendererBounds bounds{{(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f, (lo.z + hi.z) * .5f},
                                    {(hi.x - lo.x) * .5f, (hi.y - lo.y) * .5f, (hi.z - lo.z) * .5f}};
        if (face)
            bounds.Center.y += bounds.Extents.y * .20f;
        return bounds;
    }

    float CharacterDistance(NativeRendererBounds bounds, float aspect, bool face)
    {
        auto e = bounds.Extents;
        const float half = std::max(e.x / std::max(aspect, .001f), e.y);
        const float margin = face ? 1.64f : 1.11f;
        const float depth = std::min(half * .185f, e.z * .37f);
        const float projected = half / std::tan(17.5f * (DirectX::XM_PI / 180));
        // 长披风和前伸手臂可使包围盒中心远离躯干。最近端的投影也必须落入画框内。
        // 面部构图仅围绕头部，不用整身衣物和长发计算近端距离。
        float distance = projected * margin + depth;
        if (!face)
            distance = std::max(distance, projected * 1.045f + e.z);
        return std::max(.12f, distance);
    }
}
