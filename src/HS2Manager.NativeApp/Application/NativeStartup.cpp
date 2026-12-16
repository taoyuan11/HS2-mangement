#include "Application/NativeWindow.h"
#include "Library/StandaloneLibrary.h"
#include "Preview/NativePreview.h"

namespace hs2::ui
{
    bool NativeWindow::RequestPreview(fs::path source)
    {
        // 二次启动只分派预览。任何编辑、导出、迁移或模态操作都由原窗口完成。
        if (!libraryReady_ || busy_ || closing_ || closePrompt_ || editor_ || creation_ || dialogOpen_ ||
            librarySetupPending_ || !pendingPreview_.empty() || installRequested_)
            return false;
        pendingPreview_ = std::move(source);
        if (dispatcher_.TryEnqueue([weak = weak_from_this()]
            {
                auto self = weak.lock();
                if (!self || self->closing_)
                    return;
                auto path = std::exchange(self->pendingPreview_, fs::path{});
                if (self->busy_ || self->editor_ || self->creation_ || self->dialogOpen_ || self->closePrompt_ ||
                    !self->libraryReady_ || self->installRequested_)
                {
                    self->Report("当前操作尚未完成，请稍后重新打开人物卡。");
                    return;
                }
                try
                {
                    if (IsIconic(self->Handle()))
                        ShowWindow(self->Handle(), SW_RESTORE);
                    SetForegroundWindow(self->Handle());
                    if (self->model_->Bool(L"IsProjects"))
                        self->Navigate("all");
                    self->OpenTemporaryPreview(std::move(path));
                }
                catch (const std::exception &error)
                {
                    self->Report(error.what());
                }
                catch (const winrt::hresult_error &error)
                {
                    self->Report(winrt::to_string(error.message()));
                }
            }))
            return true;
        pendingPreview_.clear();
        return false;
    }

    void NativeWindow::StartLibraryScan()
    {
        if (librarySetupPending_ || busy_ || closing_)
            return;
        auto context = ResourceContext::Resolve(settings_, dataDirectory_, ExecutableDirectory());

        auto pending = std::make_shared<bool>(!settings_.MigrationSource.empty());
        auto ready = std::make_shared<bool>(false);
        settings_.Save(dataDirectory_);
        librarySetupPending_ = true;
        libraryReady_ = false;
        auto settings = settings_;
        Work(
            "准备独立资源库",
            [this, context, settings, pending, ready](auto stop, auto progress) mutable
            {
                context.Initialize(dataDirectory_, Path(settings.MigrationSource));
                context.VerifyResources(stop);
                *ready = true;
                TemporaryPreviewStorage::CleanAbandoned(dataDirectory_);
                std::string warning;
                if (*pending || !ResourceContext::PendingSummary(*repository_).empty())
                {
                    try
                    {
                        auto source = Path(settings.MigrationSource);
                        if (!source.empty() && (!ResourceContext::Initialized(source) ||
                                                ResourceContext::InsideInstallation(source)))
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
            [this, pending, ready]
            {
                librarySetupPending_ = false;
                libraryReady_ = *ready;
                if (!libraryReady_)
                {
                    model_->Put(L"GameConnection", L"独立库未就绪");
                    return;
                }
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
                if (!pendingPreview_.empty())
                    OpenTemporaryPreview(std::exchange(pendingPreview_, fs::path{}));
            });
    }
}
