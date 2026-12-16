#pragma once
#include "Character/IndependentFitting.h"

namespace hs2::independent
{
    bool PrepareGarmentFit(NativeCharacterScene &scene, const Rig &rig, const Parameter &settings, std::stop_token token);
    constexpr float PlatformStart = .75f;
    void AddPlatform(NativeCharacterScene &scene, const Rig &rig, const NativeSceneRenderer &shoe, float rise);
    float BootHeightOffset(float rise);
    Vector3 FitPlatform(Vector3 point, float rise, bool leather);
    void BuildBoots(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &shoe, float rise,
                    std::span<const Vector3> points, std::span<const Corner> body, bool sneakers = false);

    struct CostumeHints
    {
        Vector3 Accent{}, SleeveColor{};
        float Hem = 0, Shoulders = 0;
        bool CroppedCrown = false;
        float PortraitFill = -1;
        bool SeparateLocks = false;
        Vector3 Ribbon{};
        float HemBias = 0;
        // 只用于替代网格。无可靠轮廓时保留原始版型。
        float NeckOpening = 0, SkirtScale = 1, Width = 1, SleeveLength = 1;
        bool ShortSleeves = false;
        bool LowerLegs = false, BootCuff = false, ContinuousShaft = false, AnkleTrim = false;
        bool Torso = false, CompactSkirt = false, TaperedCuff = false;
        Vector3 Fabric{}, LowerFabric{};
        float DyeWeight = 0, LowerDyeWeight = 0, SideLocks = 0;
        bool DividedLegs = false, BeltSeam = false, LongHem = false;
    };

    CostumeHints ReadCostumeHints(std::span<const uint8_t> portrait);
    void ReadSilhouette(CostumeHints &hints, std::span<const uint8_t> rgba, int shoulder);
    void BuildBottom(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &garment, const CostumeHints &hints,
                     std::span<const Vector3> points, std::span<const Corner> body, bool pants);
    int ChooseFootwear(const CostumeHints &hints, bool longPants, bool hosiery, bool coordinated, float contrast);
    void BuildBodice(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &upper, const CostumeHints &hints);
    void BuildSkirt(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &upper, const Parameter &lower,
                    const CostumeHints &hints);
    void BuildSleeves(NativeSceneRenderer &renderer, const Rig &rig, const CostumeHints &hints);
    void BuildCrest(NativeSceneRenderer &renderer, const Rig &rig, const CostumeHints &hints, float scale);
    void BuildVisor(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &accessory, float scale);
    void BuildHairPins(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &accessory,
                       const CostumeHints &hints, float scale);
    struct Ornament;
    const Ornament *MatchOrnament(const Parameter &accessory);
    void BuildOrnament(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &accessory, const Ornament &style,
                       float headScale);
    void BuildHeadpiece(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &accessory, float scale);
    std::shared_ptr<const GpuTextureData> CutPatch(const GpuTextureData &atlas);
    bool BuildPatch(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &accessory, float headScale,
                    std::shared_ptr<const GpuTextureData> patch);
    void BuildArmband(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &accessory);
    void BuildShoulderBag(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &accessory);
    bool PleatedSkirtHidden(std::span<const MaterialEdit> edits);
    void BuildPleatedSkirt(NativeSceneRenderer &renderer, const Rig &rig,
                           std::shared_ptr<const GpuTextureData> pattern, const Parameter &garment = {});
}
