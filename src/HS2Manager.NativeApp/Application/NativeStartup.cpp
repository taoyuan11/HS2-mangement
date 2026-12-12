#include "Application/NativeWindow.h"
#include "Library/StandaloneLibrary.h"
#include "Preview/NativePreview.h"
#include "Tools/MakerImport.h"

namespace hs2::ui
{
    void NativeWindow::StartLibraryScan()
    {
        if (gameSetupPending_ || busy_ || closing_)
            return;
        auto context = ResourceContext::Resolve(settings_, dataDirectory_, ExecutableDirectory());

        struct Migration
        {
            bool Pending, OfferMaker = false;
        };

        auto migration = std::make_shared<Migration>(!settings_.MigrationSource.empty());
        settings_.Save(dataDirectory_);
        gameSetupPending_ = true;
        auto settings = settings_;
        Work(
            "准备独立资源库",
            [this, context, settings, migration](auto stop, auto progress) mutable
            {
                context.Initialize(dataDirectory_, Path(settings.MigrationSource));
                context.VerifyResources(stop);
                TemporaryPreviewStorage::CleanAbandoned(dataDirectory_);
                std::string warning;
                if (migration->Pending || !ResourceContext::PendingSummary(*repository_).empty())
                {
                    try
                    {
                        context.Migrate(*repository_, Path(settings.MigrationSource), progress, stop);
                        migration->Pending = false;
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
                        std::error_code ignored;
                        if (settings.MigrationSource.empty() ||
                            fs::is_directory(Path(settings.MigrationSource), ignored))
                            throw;
                        warning = std::string(" · 旧库迁移暂停，刷新可重试。") + error.what();
                    }
                    if (!settings.MigrationSource.empty())
                        settings.ExtraRoots.clear();
                }
                auto recovered = migration->Pending ? std::vector<std::string>{} : files_->Recover(stop);
                auto scan = library_->Scan(settings.ScanRoots(), progress, stop, settings.RecursiveCardSearch);
                auto index = ModDependencyService(*repository_).Scan(context.Library, progress, stop);
                std::string result = "独立库已就绪 · " + std::to_string(scan.Valid) + " 张人物卡 · " +
                                     std::to_string(index.Files.size()) + " 个 MOD";
                for (auto &message : recovered)
                    result += "；" + message;
                if (!scan.Warnings.empty())
                    result += "；" + scan.Warnings.front();
                if (!migration->Pending && !settings.MigrationSource.empty() && !stop.stop_requested())
                    migration->OfferMaker = CanOfferMakerImport(Path(settings.MigrationSource), context.Library);
                return result + warning;
            },
            [this, migration]
            {
                gameSetupPending_ = false;
                if (!migration->Pending && !settings_.MigrationSource.empty())
                {
                    auto source = Path(settings_.MigrationSource);
                    settings_.MigrationSource.clear();
                    settings_.ExtraRoots.clear();
                    try
                    {
                        settings_.Save(dataDirectory_);
                        if (migration->OfferMaker)
                            OfferMakerImport(source);
                    }
                    catch (const std::exception &e)
                    {
                        Report(e.what());
                    }
                }
            });
    }

    winrt::fire_and_forget NativeWindow::OfferMakerImport(fs::path source)
    {
        auto lifetime = shared_from_this();
        if (dialogOpen_ || busy_ || closing_ || editor_ || temporaryPreview_)
            co_return;
        try
        {
            auto library = Path(settings_.GamePath);
            if (source.empty())
            {
                if (!preview_ || !model_->Bool(L"CanImportMaker"))
                    co_return;
                dialogOpen_ = true;
                auto folder = co_await PickFolder(L"选择 HS2 游戏根目录");
                dialogOpen_ = false;
                if (folder.empty() || closing_)
                    co_return;
                source = fs::path(folder.c_str());
            }
            auto message = "导入后，预览将使用本机的角色模型、服装、动作和灯光。通常需要约 5.5 GiB，原文件保持不变。"
                           "\n\n来源\n" +
                           Utf8(source) + "\n\n独立库\n" + Utf8(library) +
                           "\n\n取消后继续使用内置替代模型，随时可以在人物预览页导入。";
            if (!(co_await Confirm(L"导入捏人资源", winrt::to_hstring(message))) || closing_ || busy_)
                co_return;
            auto imported = std::make_shared<bool>(false);
            Work(
                "检查捏人资源",
                [source, library, imported](auto stop, auto progress)
                {
                    ImportMakerResources(source, library, progress, stop);
                    *imported = true;
                    return "捏人资源已导入当前独立库";
                },
                [this, imported]
                {
                    if (*imported && preview_ && !editor_ && !temporaryPreview_)
                        preview_->Reload(false);
                });
        }
        catch (const winrt::hresult_error &e)
        {
            dialogOpen_ = false;
            Report(winrt::to_string(e.message()));
        }
        catch (const std::exception &e)
        {
            dialogOpen_ = false;
            Report(e.what());
        }
    }
}
