#pragma once
#include "Preview/PreviewResourceContext.h"

namespace hs2
{
    class TemporaryPreviewStorage
    {
    public:
        static std::shared_ptr<TemporaryPreviewStorage> Create(const fs::path &data);
        static void CleanAbandoned(const fs::path &data);
        ~TemporaryPreviewStorage();

        const fs::path &Root() const
        {
            return root_;
        }

        TemporaryPreviewStorage(const TemporaryPreviewStorage &) = delete;
        TemporaryPreviewStorage &operator=(const TemporaryPreviewStorage &) = delete;

    private:
        TemporaryPreviewStorage() = default;
        fs::path root_;
        void *lock_ = nullptr;
    };

    struct TemporaryPreviewCard
    {
        CardRecord Card;
        fs::path Relative;
        PreviewResources Resources;
    };

    struct PreviewAdditions
    {
        std::vector<fs::path> Paths;
        std::shared_ptr<TemporaryPreviewStorage> Storage;
    };

    class TemporaryPreviewSession
    {
    public:
        // 单卡只匹配同目录的 mods 或标准 UserData/chara 角色包，不向上搜索任意目录。
        static std::optional<fs::path> CompanionRoot(const fs::path &card);
        static std::vector<fs::path> FolderCards(const fs::path &folder, std::stop_token cancellation = {});
        // 按预览的目录范围分配素材，保留普通图片和异常项供导入服务逐个处理。
        static std::vector<TemporaryPreviewCard> FolderImports(const fs::path &folder, const fs::path &library,
                                                               const fs::path &data, std::stop_token token = {});
        static PreviewResources LibraryResources(const CardRecord &card, const fs::path &library, const fs::path &data,
                                                 std::stop_token token = {});
        static PreviewResources CardResources(const CardRecord &card, const fs::path &library, const fs::path &data,
                                              Progress progress = {}, std::stop_token token = {});
        static PreviewAdditions UnpackAdditions(std::span<const fs::path> inputs, const fs::path &data,
                                                const fs::path &decoder, Progress progress = {},
                                                std::stop_token token = {});
        static PreviewResources Supplement(const TemporaryPreviewCard &item, const PreviewAdditions &additions,
                                           std::stop_token token = {});
        static ModIndex Companions(const TemporaryPreviewCard &item, std::stop_token token = {});
        static std::shared_ptr<TemporaryPreviewSession> Open(const fs::path &source, const fs::path &game,
                                                             const fs::path &data, const fs::path &decoder,
                                                             const std::optional<ModIndex> &previous = {},
                                                             const std::optional<std::wstring> &password = {},
                                                             Progress progress = {}, std::stop_token cancellation = {});

        fs::path Source;
        std::vector<TemporaryPreviewCard> Cards;
        std::vector<std::string> Warnings;
        std::shared_ptr<TemporaryPreviewStorage> Storage;

    private:
        static std::shared_ptr<TemporaryPreviewSession> Prepare(
            const fs::path &source, const fs::path &game, const fs::path &data, const fs::path &decoder,
            const std::optional<ModIndex> &previous, const std::optional<std::wstring> &password, Progress progress,
            std::stop_token cancellation, bool folderImport);
    };
}
