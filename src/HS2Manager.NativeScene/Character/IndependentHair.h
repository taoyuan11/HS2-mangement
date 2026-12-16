#pragma once
#include "Character/IndependentRig.h"
#include <stop_token>

namespace hs2::independent
{

    // 有的套装把后发、上衣和下装都放在同一文件里。整件套装只剩下清单时，
    // 按封面轮廓与原参数选择短发或束发，同时保留缺失提示。
    struct MissingSetBundles
    {
        using Bundle = std::pair<std::filesystem::path, std::string>;
        Bundle Top, Bottom, BackHair;

        bool MissingIntegratedHair() const
        {
            return !BackHair.first.empty() && !BackHair.second.empty() && BackHair == Top && BackHair == Bottom;
        }
    };
    enum class HairShape
    {
        Natural,
        Bob,
        Gathered,
        TwinCurls,
        Waves,
        Braids,
        Bun
    };

    HairShape AlternativeHairShape(std::string_view key);

    enum class FrontStyle
    {
        None,
        Center,
        Straight,
        Swept
    };
    FrontStyle FrontShape(const Parameter &parameters);
    bool HasFrontLocks(const NativeCharacterScene &scene, Vector3 center, float scale);
    void BuildFrontHair(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                        const Parameter &parameters, FrontStyle style);

    // 缺少发型模型时，由独立头模的实际轮廓和人物卡的发色、分束参数生成。
    void BuildLayeredHair(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                          const Parameter &parameters, bool fringe, bool rootsOnly,
                          HairShape shape = HairShape::Natural, float fullness = 0);
    void BuildPartedFringe(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                           const Parameter &parameters, bool templesOnly = false);
    void BuildHairAccessory(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                            const Parameter &parameters);
    void BlendFringe(NativeCharacterScene &scene, Vector3 center, float size, std::stop_token token);
    void BuildFringeRoots(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                          const Parameter &parameters);
    void BuildHairline(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                       const Parameter &parameters, const GpuTextureData &strands);
    void FitDenseHair(NativeCharacterScene &scene, Vector3 center, float scale, float thickness, std::stop_token token);
    void FitHairCrown(NativeCharacterScene &scene, const GpuMeshData &strands, Vector3 center, float size,
                      std::stop_token token, const GpuMeshData *fringeSkull = nullptr);
    void FitStrandProfile(NativeCharacterScene &scene, Vector3 center, float size, std::stop_token token);
    void FitHairRoots(const GpuMeshData &skull, NativeSceneRenderer &hair, std::stop_token token);
    void FitCombinedFringe(NativeCharacterScene &scene, Vector3 left, Vector3 right, float size, std::stop_token token);
    void FitTempleLocks(NativeCharacterScene &scene, Vector3 left, Vector3 right, float size, std::stop_token token);
    void AlignHairline(NativeCharacterScene &scene, Vector3 pivot, float size, std::stop_token token);
}
