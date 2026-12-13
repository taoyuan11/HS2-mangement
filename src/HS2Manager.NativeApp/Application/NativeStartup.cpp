#include "Application/NativeWindow.h"
#include "Library/StandaloneLibrary.h"
#include "Preview/NativePreview.h"

namespace hs2::ui
{
    void NativeWindow::StartLibraryScan()
    {
        if (gameSetupPending_ || busy_ || closing_)
            return;
        auto context = ResourceContext::Resolve(settings_, dataDirectory_, ExecutableDirectory());

        auto pending = std::make_shared<bool>(!settings_.MigrationSource.empty());
        settings_.Save(dataDirectory_);
        gameSetupPending_ = true;
        auto settings = settings_;
        Work(
            "准备独立资源库",
            [this, context, settings, pending](auto stop, auto progress) mutable
            {
                context.Initialize(dataDirectory_, Path(settings.MigrationSource));
                context.VerifyResources(stop);
                TemporaryPreviewStorage::CleanAbandoned(dataDirectory_);
                std::string warning;
                if (*pending || !ResourceContext::PendingSummary(*repository_).empty())
                {
                    try
                    {
                        auto source = Path(settings.MigrationSource);
                        if (!source.empty() && !ResourceContext::Initialized(source))
                            throw std::runtime_error("未连接原独立库");
                        context.Migrate(*repository_, source, progress, stop);
                        *pending = false;
                        auto summary = ResourceContext::PendingSummary(*repository_);
                        if (!summary.empty())
                            warning = " · " + summary;
                    }
                    catch (const Cancelled &)
                    {
                        throw;
                    }
                    catch (const std::exception &error)
                    {
                        // 旧目录离线、同名冲突等只暂停迁移，独立库中的卡片仍需正常扫描。
                        warning = std::string(" · 旧库迁移暂停，刷新可重试。") + error.what();
                    }
                }
                auto recovered = *pending ? std::vector<std::string>{} : files_->Recover(stop);
                auto scan = library_->Scan(settings.ScanRoots(), progress, stop, settings.RecursiveCardSearch);
                auto index = ModDependencyService(*repository_).Scan(context.Library, progress, stop);
                std::string result = "独立库已就绪 · " + std::to_string(scan.Valid) + " 张人物卡 · " +
                                     std::to_string(index.Files.size()) + " 个 MOD";
                for (auto &message : recovered)
                    result += "；" + message;
                if (!scan.Warnings.empty())
                    result += "；" + scan.Warnings.front();
                return result + warning;
            },
            [this, pending]
            {
                gameSetupPending_ = false;
                if (!*pending && !settings_.MigrationSource.empty())
                {
                    settings_.MigrationSource.clear();
                    try
                    {
                        settings_.Save(dataDirectory_);
                    }
                    catch (const std::exception &e)
                    {
                        Report(e.what());
                    }
                }
            });
    }
}
