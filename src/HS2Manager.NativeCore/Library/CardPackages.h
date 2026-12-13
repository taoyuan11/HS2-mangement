#pragma once
#include "Mods/ModIndex.h"

namespace hs2
{
    // 仅用于用户主动导入的配套素材。内容按 SHA-256 去重，索引中不保存下载目录的路径。
    size_t StoreCardPackage(const fs::path &library, const CardRecord &card, const ModIndex &mods,
                            std::stop_token cancellation);
    std::optional<ModIndex> ReadCardPackage(const fs::path &library, const CardRecord &card,
                                            std::stop_token cancellation = {});
    void InheritCardPackage(const fs::path &library, const CardRecord &source, const CardRecord &saved);
}
