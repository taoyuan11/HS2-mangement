#pragma once
#include "Character/IndependentRig.h"
#include <array>
#include <stop_token>

namespace hs2::independent
{
    struct Corner
    {
        unsigned Index;
        Vector2 UV;
    };

    constexpr int MeshTights = 6, Tights = 14, StrapShorts = 204, LongSocks = 11;
    constexpr float HeelBlendTop = 3.25f;
    void RefineSkin(GpuMeshData &mesh, std::stop_token token);
    void SmoothFace(std::vector<Vector3> &points, Vector3 eye, Vector3 head, std::span<const Corner> corners,
                    std::span<const unsigned> indices);
    void FitEyelids(std::span<Vector3> points, std::span<const Corner> corners, std::span<Vector3> blink,
                    bool female);
    bool FitLashStrips(std::span<Corner> corners, std::span<const unsigned> indices, std::span<Vector3> points,
                       std::span<Vector3> blink = {});
    void BuildBodyLayer(NativeSceneRenderer &renderer, const Rig &rig, const NativeSceneRenderer &model,
                        const Parameter &info, Vector4 skin, std::span<const unsigned> bodyIndices,
                        std::span<const Vector3> pattern = {});
    std::shared_ptr<GpuMeshData> SeparateBootLining(GpuMeshData &mesh, float cuff, bool &fullyCovered);
    std::array<float, 2> BootCuffs(const NativeCharacterScene &scene, const Rig &rig, std::stop_token token);
    bool IsBootTrim(const NativeSceneRenderer &part, const NativeCharacterScene &scene);
    enum class HairCoverage
    {
        None,
        Sparse,
        Full
    };
    HairCoverage CheckHairCoverage(const NativeCharacterScene &scene, std::stop_token token,
                                   const GpuMeshData *scalp = nullptr);
    void TuckHairUnderCap(const Rig &rig, const NativeCharacterScene &scene, const Parameter &cap, float scale,
                          std::stop_token token);

    void FitExposedScalp(NativeSceneRenderer &head, Vector3 pivot, float size, std::stop_token token);
    void FitForeheadOrnament(GpuMeshData &mesh, const GpuMeshData &skull, Vector3 head, float scale);
    void FitCollar(const Rig &rig, GpuMeshData &mesh, std::stop_token token);
    void SeatHeadbands(const NativeCharacterScene &scene, Vector3 head, float scale, std::stop_token token);
    void RelaxHands(const Rig &rig, const NativeCharacterScene &scene, std::span<Vector3> body);
    struct HandJoints;
    void FitBodyProportions(const Rig &rig, const NativeCharacterScene &scene, std::stop_token token,
                            HandJoints *hands = nullptr);
    void FitShortDress(const Rig &rig, const NativeCharacterScene &scene, std::stop_token token);
    void FitLongSkirt(const Rig &rig, const NativeCharacterScene &scene, std::stop_token token);
    void FitLowerLegs(const Rig &rig, const NativeCharacterScene &scene, float heelHeight, std::stop_token token);

    struct SkinPatch
    {
        std::span<const Corner> Corners;
        std::span<const unsigned> Indices;
    };

    // 只在装配时采样身体表面，逐帧沿用校正过的参考姿势和蒙皮。
    struct LegCover
    {
        int Slot = -1;
        float Bottom = 0, Top = 0;
        bool Trousers = false;
    };

    void CoverSuitTorso(const Rig &rig, const NativeCharacterScene &scene, std::span<const Vector3> body,
                        std::span<int> hidden, std::stop_token token);
    LegCover FitClothes(const Rig &rig, const NativeCharacterScene &scene, std::vector<Vector3> &body,
                        std::span<const Corner> corners, std::span<const unsigned> indices, std::vector<int> &hidden,
                        std::stop_token token, SkinPatch head = {});
}
