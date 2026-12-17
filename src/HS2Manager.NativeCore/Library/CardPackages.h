#pragma once
#include "Mods/ModIndex.h"

namespace hs2
{
    // 仅用于用户主动导入的配套素材。内容按 SHA-256 去重，索引中不保存下载目录的路径。
    size_t StoreCardPackage(const fs::path &library, const CardRecord &card, const ModIndex &mods,
                            std::stop_token cancellation, Json *staged = nullptr);
    std::optional<ModIndex> ReadCardPackage(const fs::path &library, const CardRecord &card,
                                            std::stop_token cancellation = {});
    // 显式选择的 MOD 及散装资源。临时预览和入库共用相同的版本、路径及完整性检查。
    using CardAssetFiles = std::map<std::string, std::pair<std::string, fs::path>>;
    struct CardAdditions
    {
        CardAssetFiles Mods;
        std::vector<fs::path> Bundles;
    };
    CardAdditions ReadCardAdditions(std::span<const fs::path> paths, std::stop_token token = {});
    // 自动匹配时只取本卡声明的缺件，冲突写入警告。手动补充仍逐项严格校验。
    CardAssetFiles MatchCardBundles(const CardRecord &card, const ModIndex &index,
                                   std::span<const fs::path> bundles, std::stop_token token = {},
                                   std::vector<std::string> *warnings = nullptr);

    // 仅变更此卡的内容索引。用户指定新版本时同 GUID 旧包由其它卡继续引用。
    size_t SupplementCardPackage(const fs::path &library, CardRecord card, std::span<const fs::path> additions,
                                 const ModIndex *companions = nullptr, std::stop_token token = {});
    void SaveHairSubstitute(const fs::path &library, CardRecord card, std::string mesh,
                            std::stop_token token = {});
    std::string ReadHairSubstitute(const fs::path &library, const CardRecord &card, std::stop_token token = {});
    OutfitPreferences ReadOutfitPreferences(const fs::path &library, const CardRecord &card, std::stop_token token = {});
    void SaveOutfitPreferences(const fs::path &library, CardRecord card, const OutfitPreferences &settings,
                               std::stop_token token = {});
    void SaveAccessoryChoice(const fs::path &library, CardRecord card, int slot,
                             const std::optional<AccessoryChoice> &choice, std::stop_token token = {});
    // 空对象明确表示无私有包。待提交的事务只引用已校验、按内容存放的文件。
    fs::path CardPackageRoot(const fs::path &path);
    Json SnapshotCardPackage(const fs::path &library, const CardRecord &source);
    void CommitCardPackage(const fs::path &library, const FileOperationRecord &operation, const CardRecord &saved);
    void DetachCardPackage(const fs::path &library, const CardRecord &source);
}
