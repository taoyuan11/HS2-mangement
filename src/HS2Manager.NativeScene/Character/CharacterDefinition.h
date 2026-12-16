#pragma once
#include <set>
#include "Scene/SceneTypes.h"
#include "Environment/EnvironmentDefinition.h"

namespace hs2
{
    struct CharacterPreviewVisibility
    {
        int Clothing = 0;
        bool Accessories = true;

        bool operator==(CharacterPreviewVisibility const &) const = default;

        bool ClothesVisible(int slot) const
        {
            return Clothing == 0 || (Clothing == 1 && slot >= 2 && slot <= 6);
        }
    };

    struct AssetReference
    {
        std::filesystem::path Bundle;
        std::string Asset;
        bool operator==(const AssetReference &) const = default;
    };

    struct AssetSelection
    {
        std::string Key;
        AssetReference Reference;
        bool operator==(const AssetSelection &) const = default;
    };

    struct ComponentDefinition
    {
        std::string Node, Type;
        Parameter Data;
    };

    struct SpringProfile
    {
        float Damping = .29f, Elasticity = .18f, Stiffness = .34f;
        unsigned Samples = 0;
        bool Fixed = false;
    };

    struct IndependentSpring
    {
        enum class Type { Hair, Skirt, Pendant };
        Type Kind = Type::Hair;
        std::string Bone;
        SpringProfile Profile;
        float Length = 0, Side = 0;
        // 原包骨链按累积弧长分摊弯曲。0 表示仍使用整片或独立替代物的摆动。
        float Arc = 0, ParentArc = 0, Inertia = 0, Radius = 0, Shoulder = 0;
        int Chain = -1;
    };

    struct CharacterPart
    {
        std::string Role;
        int Slot = 0;
        AssetReference Prefab;
        std::string Parent, RuntimeName;
        std::vector<BoneDefinition> Bones, UnmodifiedBones;
        std::vector<ComponentDefinition> Components;
        std::vector<float> Adjustments, Colors;
        std::vector<bool> HideOptions;
        Parameter List, Parameters;
        int CoveredBySlot = -1;
        SpringProfile Spring;
        // 仅在装配包含固定发束的外部发型时使用。多个材质共用，写入新骨骼权重后释放。
        std::vector<float> SpringWeights;
    };

    struct EmbeddedTextureReference
    {
        std::filesystem::path Path;
        std::uint64_t Offset = 0;
        int Length = 0;
        bool operator==(const EmbeddedTextureReference &) const = default;
    };

    struct MaterialEdit
    {
        int ObjectType = 0, Slot = 0;
        std::string Name, Property, Kind, Text;
        float Number = 0;
        std::vector<float> Values, Offset, Scale;
        std::optional<EmbeddedTextureReference> Texture;
        bool operator==(const MaterialEdit &) const = default;
    };

    struct OverlayDefinition
    {
        int Type = 0;
        std::string Name;
        bool Replace = false;
        std::optional<EmbeddedTextureReference> Texture;
        bool operator==(const OverlayDefinition &) const = default;
    };

    struct HeelBone
    {
        std::string Name;
        Vector3 Move{}, Roll{}, Scale{1, 1, 1};
        bool Fixed = false;
    };

    struct HeelDefinition
    {
        float Height = 0;
        std::vector<HeelBone> Bones;
        bool HasRoot = false; // 清单明确给出的零高度也有效。
    };

    // 首次准备时缓存三种着装状态的塑形数据，预览切换不再读取资源或重建网格。
    struct CharacterClothingState
    {
        Parameter Body;
        std::vector<BoneDefinition> Bones, UnmodifiedBones;
        HeelDefinition Heels;
        std::vector<int> HiddenAccessories;
    };

    struct ColliderSupportDefinition
    {
        bool Breast = false, Floor = false;
    };

    struct ShaderDefault
    {
        std::string Property, Type;
        std::vector<float> Values;
        std::optional<AssetReference> Texture;
    };

    struct ShaderDefinition
    {
        std::string Name;
        bool AutoReplace = false;
        std::optional<AssetReference> Source;
        int RenderQueue = -1;
        std::vector<ShaderDefault> Defaults;
    };

    struct CharacterDefinition
    {
        bool Standalone = false;
        int SchemaVersion = 1;
        std::int64_t EditRevision = 0;
        CharacterPreviewVisibility Visibility;
        std::vector<CharacterClothingState> ClothingStates;
        // 只在独立装配阶段生成。不修改卡片原有的插件参数或源模型。
        std::vector<IndependentSpring> Springs;
        std::string Name, CardHash, MotionState;
        int Sex = 0;
        std::vector<std::filesystem::path> BundlePaths;
        std::vector<std::shared_ptr<CharacterPart>> Parts;
        std::vector<AssetSelection> Selections;
        Parameter Face, Body, Hair, Clothes;
        std::vector<std::string> Diagnostics;
        bool BodyVisible = true;
        float EyeOpenMax = 1;
        // 仅记录独立场景处理过的卡内序号。一个编辑可用于多个子网格，计数时去重。
        std::set<size_t> UsedMaterialEdits, UsedOverlays;
        std::vector<MaterialEdit> MaterialEdits;
        std::vector<BoneAdjustment> BoneModifiers;
        std::vector<ShaderDefinition> Shaders;
        std::vector<OverlayDefinition> Overlays;
        HeelDefinition Heels;
        std::optional<ColliderSupportDefinition> ColliderSupport;
        EnvironmentDefinition Environment;
    };

    struct NativeScenePart
    {
        std::shared_ptr<CharacterPart> Definition;
        NativeSceneNode *Root = nullptr;
        std::vector<NativeSceneNode *> Nodes;
        std::unordered_map<std::string, NativeSceneNode *> ByName;
        std::vector<GpuComponentData> Components;
        std::vector<GpuNodeData> SourceNodes;
    };
}
