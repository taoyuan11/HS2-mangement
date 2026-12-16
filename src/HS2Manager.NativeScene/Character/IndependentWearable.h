#pragma once
#include "Character/IndependentRig.h"
#include <span>
#include <unordered_map>

namespace hs2::independent
{
    constexpr int Bangle = 10;
    void RebuildWearableTangents(const GpuMeshData &mesh, std::span<Vertex> vertices);
    Vector3 AccessoryPosition(Vector3 point, const Parameter &parameters);
    void BuildBangle(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &parameters);
    void BuildEarring(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &parameters,
                      const GpuMeshData &head, float size, bool longDrop = false);

    // MOD 的中间骨骼、物理骨骼不需要在内置骨架里有同名节点。
    class Wearable
    {
    public:
        Wearable(const GpuPrefabData &prefab, const Rig &rig, std::string role, int slot, const Parameter &parameters,
                 const Parameter &body, std::string parent = {}, bool unlockedHair = false);
        const SpringProfile &Spring() const { return spring_; }
        std::vector<float> SpringWeights(const GpuRendererData &source, const GpuMeshData &mesh) const;
        const GpuNodeData *Visible(const GpuRendererData &renderer) const;
        // 返回 true 表示按全身骨架贴合了配饰，调用方据此提示坐标系修正。
        bool Fit(NativeSceneRenderer &renderer, const BoneAdjustment *mount = nullptr,
                 const HeelDefinition *heels = nullptr, std::span<const BoneAdjustment> modifiers = {},
                 std::vector<Vector3> *hairPivots = nullptr) const;

    private:
        Matrix4x4 LocalToRoot(int64_t id, Matrix4x4 &afterMove) const;
        void ReadHairAdjustments(const GpuPrefabData &prefab, bool unlocked);
        std::vector<Matrix4x4> HairTransforms(const GpuRendererData &renderer) const;
        const Rig &rig_;
        std::string role_, parent_;
        int slot_;
        const Parameter &parameters_, &body_;
        int64_t root_;
        float hairPull_ = 0;
        SpringProfile spring_;
        std::unordered_map<int64_t, bool> movingRoots_;
        bool partialMotion_ = false;
        std::unordered_map<int64_t, const GpuNodeData *> nodes_;
        std::unordered_map<int64_t, bool> clothingStates_;
        std::unordered_map<int64_t, Matrix4x4> adjustedHair_;
    };
}
