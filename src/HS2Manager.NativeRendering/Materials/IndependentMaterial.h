#pragma once
#include "Scene/SceneTypes.h"

namespace hs2::independent
{
    // 预览传入实际上传成功的通道。导出使用同一套参数解释，允许在无 GPU 的测试中检查材质。
    struct MaterialMaps
    {
        bool Normal, Surface, Finish, Reflection, Refraction, Emissive;
    };

    struct MaterialState
    {
        Vector4 Flow{}, Cornea{}, HairReflection{}, NormalUV{1, 1, 0, 0}, HairBayer{};
        Vector4 Environment{}, Roughness{}, EmissiveUV{1, 1, 0, 0}, EmissiveColor{};
        Vector4 FacetColor{}, FacetRim{};
        Vector4 FinishParams{0, -1, 0, 0};
        Vector4 Emission{};
        Vector4 FabricResponse{.040f, .042f, 0, 0};
        Vector4 Weave{}, FabricTint{};
        Vector4 NailColor{}, SkinResponse{}, LipResponse{}, HairSpecular{}, StrandResponse{}, StrandMap{};
        Vector4 ScalpSpace{}, Layers{-1, -1, -1, -1};
        float StrandHighlight = 0, HairCoverage = 0;
        bool StrandRidges = false;
        float Locks = 0;
        float Gloss = .24f, Metal = 0, NormalScale = .57f, SurfaceChannels = 0;
        bool Translucent = false, Glow = false, MetallicMap = false, Inlay = false, Silk = false;
        bool Ornament = false, ArmVeil = false;
        float FabricMode = 0;
        float Category = 0, Style = 0;
        Vector4 Channels{};
    };

    struct MaterialConstants
    {
        Matrix4x4 VP;
        Vector4 Eye, Tint, Settings;
        Matrix4x4 LightVP;
        Vector4 Surface, Roughness{}, Finish{}, Emission{}, Head{};
        Vector4 FabricResponse{};
        Vector4 Weave{}, FabricTint{};
        Vector4 NailColor{}, SkinResponse{}, LipResponse{}, HairSpecular{}, Environment{}, Sampling{}, StrandResponse{};
        Vector4 Flow{}, ColorUV{}, MaskUV{}, StrandMap{}, Shape{}, Shape2{};
        Matrix4x4 HeadwearVP{};
        Vector4 ScalpSpace{}, Layers{};
        Vector4 BindMin{}, BindMax{};
        Vector4 StrandDetailUV{}, StrandRelief{}, EmissiveUV{}, EmissiveColor{};
        Matrix4x4 SkylightVP{};
        Vector4 ClothUV[2]{}, ClothRelief[2]{}, ClothMaskUV{}, ClothChannels{}, StrandOcclusionUV{};
        Vector4 FacetColor{}, FacetRim{};
        Vector4 KeyDirection{}, BackDirection{};
        Matrix4x4 FiberVP{};
        Vector4 FiberGrid{}, Cornea{}, HairReflection{}, NormalUV{1, 1, 0, 0}, HairBayer{};
        Vector4 ClothResponse[2]{};
    };

    struct DetailMaps
    {
        bool StrandDetail, StrandOcclusion, First, Second, Mask;
    };

    void BindMaterial(MaterialConstants &params, const NativeSceneRenderer &r, const MaterialState &item,
                      DetailMaps detail, float pixelScale);
    bool IsCornea(const NativeSceneRenderer &renderer);
    MaterialState ResolveMaterial(const NativeSceneRenderer &renderer, MaterialMaps maps, bool hasHead);
}
