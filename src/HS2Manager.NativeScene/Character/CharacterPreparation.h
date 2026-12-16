#pragma once
#include "Character/CharacterAssembly.h"
#include "Character/CharacterCatalog.h"
#include "Character/CharacterBodyCatalog.h"

namespace hs2
{
    class NativeShapeRig;

    struct PreparedCharacter
    {
        std::shared_ptr<NativeCharacterScene> Scene;
        std::shared_ptr<NativeGpuAssetStore> Assets;
        std::optional<CharacterDocument> Document;
        std::vector<ResourceResolution> Resources;
        void RefreshResourceVisibility();
    };

    class NativeCharacterService
    {
    public:
        NativeCharacterService(std::filesystem::path game, std::filesystem::path data, std::filesystem::path tpk,
                               PreviewResources resources = {});
        PreparedCharacter Prepare(const CardRecord &card, const CharacterDocument *draft = nullptr,
                                  CharacterPreviewVisibility visibility = {}, Progress progress = {},
                                  std::stop_token cancellation = {}, bool cacheClothingStates = false,
                                  const PreparedCharacter *reuse = nullptr);

        // 开发工具可保留装配生成的悬挂形变，原始独立预览直接写入绑定网格。
        bool KeepDrapeShapes = false;
        // 仅用于开发渲染器对照实验。选项由调用方提供，不从卡片或随卡包读取。
        std::string OmitEyeLayer;
        Json *EyeTrace = nullptr;
        std::optional<size_t> OmitMaterialEdit;

        CharacterCatalog &Catalog()
        {
            return catalog_;
        }

    private:
        PreparedCharacter PrepareFromCatalog(const CardRecord &card, const CharacterDocument *draft,
                                             CharacterPreviewVisibility visibility, Progress progress,
                                             std::stop_token cancellation, bool cacheClothingStates,
                                             const PreparedCharacter *reuse);
        std::filesystem::path game_, data_, builtin_;
        std::shared_ptr<const Json> standaloneModel_;
        PreparedCharacter Independent(const CardRecord &card, CharacterDocument document,
                                      CharacterPreviewVisibility visibility, Progress progress, std::stop_token token);
        PreviewResources resources_;
        CharacterCatalog catalog_;
        std::shared_ptr<UnityBlockCache> blockCache_;
        std::shared_ptr<NativeShapeRig> shapes_;
        bool unlocked_ = false;

        struct PartTemplate
        {
            CharacterPart Part;
            std::vector<std::string> Diagnostics;
        };

        std::unordered_map<std::string, PartTemplate> partTemplates_;
        std::unordered_map<std::string, Bytes> texts_;
        std::unordered_map<std::string, AssetReference> references_;
        std::vector<AssetSelection> environmentSelections_;
        std::shared_ptr<const CharacterExtensionState> extensions_;
        std::shared_ptr<const CharacterDefinition> extensionDefinition_;
        std::optional<CharacterDocument> extensionDocument_;
        Bytes bodyParameterBytes_;
        Parameter bodySelection_;
        std::vector<BodyCatalogEntry> bodyParts_;
        bool bodySelectionCached_ = false, overlayLoaded_ = false;
        std::vector<AssetSelection> overlaySelections_;
        std::string shoeKey_;
        HeelDefinition heels_;
        std::vector<std::string> heelDiagnostics_;
    };
}
