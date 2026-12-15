#pragma once
#include "Scene/SceneTypes.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <utility>

namespace hs2::independent
{
    // 基于独立装配后的绑定顶点。外衣、里衬、饰边常分为多张网格，同槽位使用同一组边界。
    struct BindEnvelope
    {
        Vector3 Low{}, High{};
        bool Valid = false;

        void Include(Vector3 p)
        {
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                throw std::invalid_argument("独立网格坐标无效");
            if (!Valid)
            {
                Low = High = p;
                Valid = true;
                return;
            }
            Low = {std::min(Low.x, p.x), std::min(Low.y, p.y), std::min(Low.z, p.z)};
            High = {std::max(High.x, p.x), std::max(High.y, p.y), std::max(High.z, p.z)};
        }

        void Include(const GpuMeshData &mesh)
        {
            for (int i = 0; i < mesh.VertexCount; ++i)
                Include(Vector3{mesh.Read(0, i, 0), mesh.Read(0, i, 1), mesh.Read(0, i, 2)});
        }
    };

    struct SlotEnvelopes
    {
        using Key = std::pair<std::string, int>;
        std::map<Key, BindEnvelope> Bounds;

        explicit SlotEnvelopes(const NativeCharacterScene &scene)
        {
            for (const auto &r : scene.Renderers)
                if (r && r->Mesh && !r->GlowLayer && r->Source.Skinned && r->Enabled && r->ShadowCasting != 3 &&
                    !r->Mesh->IndexBytes.empty() && r->Mesh->VertexCount > 0)
                    Bounds[{r->Role, r->Slot}].Include(*r->Mesh);
        }

        BindEnvelope Get(const NativeSceneRenderer &r) const
        {
            auto it = Bounds.find({r.Role, r.Slot});
            return it == Bounds.end() ? BindEnvelope{} : it->second;
        }
    };
}
