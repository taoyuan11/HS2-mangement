#pragma once
#include "Character/IndependentRig.h"
#include <stop_token>

namespace hs2::independent
{
    struct Corner
    {
        unsigned Index;
        Vector2 UV;
    };

    constexpr int MeshTights = 6, Tights = 14, StrapShorts = 204;
    constexpr float HeelBlendTop = 3.25f;
    void RefineSkin(GpuMeshData &mesh, std::stop_token token);
    void SmoothFace(std::vector<Vector3> &points, Vector3 eye, std::span<const Corner> corners,
                    std::span<const unsigned> indices);
    void BuildBodyLayer(NativeSceneRenderer &renderer, const Rig &rig, const NativeSceneRenderer &model,
                        const Parameter &info, Vector4 skin, std::span<const unsigned> bodyIndices);
    std::shared_ptr<GpuMeshData> SeparateBootLining(GpuMeshData &mesh, float cuff, bool &fullyCovered);
    float BootCuff(const GpuMeshData &mesh, const Rig &rig);
    bool IsBootTrim(const NativeSceneRenderer &part, const NativeCharacterScene &scene);
    enum class HairCoverage
    {
        None,
        Sparse,
        Full
    };
    HairCoverage CheckHairCoverage(const NativeCharacterScene &scene, std::stop_token token);
    void TuckHairUnderCap(const Rig &rig, const NativeCharacterScene &scene, const Parameter &cap, float scale,
                          std::stop_token token);
    void RelaxHands(const Rig &rig, const NativeCharacterScene &scene, std::span<Vector3> body);

    // 只在装配时采样身体表面，逐帧沿用校正过的参考姿势和蒙皮。
    struct LegCover
    {
        int Slot = -1;
        float Bottom = 0, Top = 0;
    };

    LegCover FitClothes(const Rig &rig, const NativeCharacterScene &scene, std::vector<Vector3> &body,
                        std::span<const Corner> corners, std::span<const unsigned> indices, std::vector<int> &hidden,
                        std::stop_token token);
}
