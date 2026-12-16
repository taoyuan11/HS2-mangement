#pragma once
#include "Mods/ModIndex.h"
#include <unordered_map>
#include <unordered_set>

namespace hs2
{
    struct ModAssetRow
    {
        int Category = -1, Slot = -1;
        std::unordered_map<std::string, std::string> Fields;
        std::string Get(const std::string &name) const;
    };

    bool CharacterModList(std::string name);
    std::string AtlasPng(std::string_view bundle, std::string_view texture);
    std::vector<ModAssetRow> ReadModAssetRows(const ModFileInfo &mod, std::stop_token token = {});

    // 先按类别、资源编号和 GUID 查表。保留迁移所用的清单包，导出时仍需携带。
    struct ModMatch
    {
        bool Found = false;
        std::vector<const ModFileInfo *> Mods;
        std::optional<ModReference> Reference;
        bool MissingTarget = false;
    };
    using HasModRow = std::function<bool(const ModFileInfo &, const ModReference &)>;
    ModMatch MatchModReference(const ModReference &reference, std::span<const ModFileInfo> selected, bool migrate,
                               const HasModRow &hasRow, std::stop_token token = {});

    // 原始引用与显示决定分开。模型缺包时即使有替代外观也要保留原始故障。
    enum class ResourceState
    {
        Unchecked,
        MissingMod,
        MissingEntry,
        MissingBundle,
        MissingModel,
        IncompleteMaterial,
        Unsupported,
        UnsupportedPlugin,
        Available,
        Loaded,
        Builtin,
        Unmatched,
        Decoded
    };
    enum class ResourceDisplay
    {
        Pending,
        Original,
        Substitute,
        NotShown,
        Hidden,
        Covered,
        Applied,
        Partial,
        Inactive,
        Preserved,
        Named,
        Manual
    };

    // 解析途径在预检时确定，不能从显示状态、译文或材质诊断倒推。
    enum class ResourceOrigin
    {
        Unspecified,
        Reference,
        SavedName,
        Manual
    };

    struct ResourceResolution
    {
        ModReference Original;
        std::string Role;
        int Slot = -1; // 人物槽位，从零开始。Original.Slot 为原清单资源编号。
        std::string ResolvedGuid, ModName, Version, Archive, Bundle, Model, Provider, Source;
        std::string TextureBundle, TextureProvider, SavedName;
        int ResolvedId = -1;
        std::vector<std::string> DeclaredTextures, Textures, FallbackTextures, Materials;
        ResourceState State = ResourceState::Unchecked;
        ResourceDisplay Display = ResourceDisplay::Pending;
        ResourceOrigin Origin = ResourceOrigin::Unspecified;
        std::string Substitute, Reason;

        static ResourceResolution For(const ModReference &reference);
        void Identify(const ModFileInfo &mod);
        void DeclareTexture(const std::string &name);
        void Texture(const std::string &name);
        void FallbackTexture(const std::string &description);
        void Material(const std::string &name);
        void Fail(ResourceState state, std::string reason);
        std::string Label() const;
        std::string Advice() const;
        std::string Detail() const;
        bool Missing() const;
    };
    void to_json(Json &json, const ResourceResolution &resource);
    // 仅接收本角色包范围内的同类清单名。优先手动补充，同一层多个候选时不猜测。
    struct AccessoryLookup
    {
        explicit AccessoryLookup(const AccessoryHint &hint, const ModIndex *index = nullptr);
        ResourceResolution Record;
        bool HasTarget() const { return choice_.has_value() || !Record.SavedName.empty(); }
        bool Consider(int category, int id, std::string_view name, std::string_view guid, size_t rank);
        bool Finish();

    private:
        size_t rank_ = 0;
        bool ambiguous_ = false;
        std::optional<AccessoryChoice> choice_;
    };

    struct PreviewResourceContext;
    struct BundleProvider
    {
        fs::path File;
        bool Loose = false, Ambiguous = false;
    };
    BundleProvider ChooseBundleProvider(std::string_view relative, const fs::path &owner,
                                        std::span<const fs::path> archives, const PreviewResourceContext *context,
                                        const ModIndex *source = nullptr);

    // 裸卡入库仅保留实际引用的共享文件，包括参与迁移的中间清单与分离的资源提供包。
    std::unordered_set<std::string> ReferencedModPaths(const CardRecord &card, const ModIndex &index,
                                                        std::stop_token token = {},
                                                        const PreviewResourceContext *context = nullptr);
    std::vector<ResourceResolution> InspectModReferences(const CardRecord &card, const ModIndex &index,
                                                         std::stop_token token = {},
                                                         const PreviewResourceContext *context = nullptr);
}
