#pragma once
#include "Character/IndependentRig.h"
#include <unordered_map>

namespace hs2::independent
{
    constexpr int Bangle = 10;
    Vector3 AccessoryPosition(Vector3 point, const Parameter &parameters);
    void BuildBangle(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &parameters);
    void BuildEarring(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &parameters,
                      const GpuMeshData &head, float size);

    // MOD 的中间骨骼、物理骨骼不需要在内置骨架里有同名节点。
    class Wearable
    {
    public:
        Wearable(const GpuPrefabData &prefab, const Rig &rig, std::string role, int slot, const Parameter &parameters,
                 const Parameter &body, std::string parent = {});
        const GpuNodeData *Visible(const GpuRendererData &renderer) const;
        void Fit(NativeSceneRenderer &renderer, const BoneAdjustment *mount = nullptr) const;

    private:
        Matrix4x4 LocalToRoot(int64_t id) const;
        const Rig &rig_;
        std::string role_, parent_;
        int slot_;
        const Parameter &parameters_, &body_;
        int64_t root_;
        std::unordered_map<int64_t, const GpuNodeData *> nodes_;
        std::unordered_map<int64_t, bool> clothingStates_;
    };
}
