#include "Preview/NativePreviewWorker.h"
#include "Character/CharacterFraming.h"
#include "Preview/TemporaryPreviewSession.h"
#include <cmath>
#include <iostream>
#include <map>

using namespace hs2;
using namespace hs2::ui;

int wmain(int argc, wchar_t **argv)
{
    bool loadOnly = argc == 6 && std::wstring_view(argv[5]) == L"--load-only";
    bool imported = argc == 6 && std::wstring_view(argv[5]) == L"--import-standalone";
    bool standalone = imported || (argc >= 6 && std::wstring_view(argv[5]) == L"--temporary-standalone");
    bool temporary = standalone || (argc == 6 && std::wstring_view(argv[5]) == L"--temporary-maker");
    if (argc != 5 && !loadOnly && !temporary)
    {
        std::cerr << "Usage: hs2_preview_visibility_checks library data classdata.tpk card-folder-or-archive "
                     "[--load-only|--temporary-maker|--temporary-standalone [sha256 ...]|--import-standalone]\n";
        return 2;
    }
    try
    {
        fs::path output = fs::path(argv[2]) / ("visibility-" + NewId());
        std::mutex mutex;
        std::condition_variable changed;
        int views = 0, ready = 0, progress = 0, screenshots = 0;
        int motionChanges = 0, selectedMotion = 0;
        std::string motionError;
        uint64_t viewGeneration = 0;
        uint64_t progressGeneration = 0;
        double lastProgress = 0;
        NativeRendererBounds viewBounds;
        UINT firstPresentCount = 0;
        std::string error;
        std::optional<PreviewReady> result;
        PreviewCallbacks events;
        events.PrepareView = [&](uint64_t generation, NativeRendererBounds body, NativeRendererBounds)
        {
            std::lock_guard lock(mutex);
            viewGeneration = generation;
            viewBounds = body;
            ++views;
            changed.notify_all();
        };
        events.Ready = [&](PreviewReady value)
        {
            std::lock_guard lock(mutex);
            if (ready == 0 && FAILED(value.Chain->GetLastPresentCount(&firstPresentCount)))
                error = "Cannot inspect the first presented frame.";
            result = std::move(value);
            ++ready;
            changed.notify_all();
        };
        events.Progress = [&](uint64_t generation, const WorkProgress &value)
        {
            std::lock_guard lock(mutex);
            if (generation != progressGeneration)
            {
                if (generation < progressGeneration || value.Completed != 0)
                    error = "Preview progress did not reset for a new character.";
                progressGeneration = generation;
                lastProgress = 0;
            }
            if (value.Total <= 0 || value.Completed < 0 || value.Completed >= value.Total ||
                double(value.Completed) / value.Total < lastProgress)
                error = "Preview progress regressed or completed before the first frame.";
            else
                lastProgress = double(value.Completed) / value.Total;
            ++progress;
        };
        events.Failure = [&](auto, std::string message)
        {
            std::lock_guard lock(mutex);
            error = std::move(message);
            changed.notify_all();
        };
        events.Screenshot = [&](auto, std::string message)
        {
            std::lock_guard lock(mutex);
            error = std::move(message);
            ++screenshots;
            changed.notify_all();
        };
        events.MotionChanged = [&](auto, int, int selected, auto, auto, std::string message)
        {
            std::lock_guard lock(mutex);
            selectedMotion = selected;
            motionError = std::move(message);
            ++motionChanges;
            changed.notify_all();
        };
        auto wait = [&](auto complete)
        {
            std::unique_lock lock(mutex);
            if (!changed.wait_for(lock, std::chrono::seconds(60),
                                  [&]
                                  {
                                      return !error.empty() || complete();
                                  }))
                throw std::runtime_error("Preview command timed out.");
            if (!error.empty())
                throw std::runtime_error(error);
        };
        std::shared_ptr<TemporaryPreviewSession> session;
        PreviewResources packageResources;
        if (imported)
        {
            // 只用于独立测试库。让预览工作线程用正式卡片记录查找配套素材，不传临时资源。
            CardRepository repository(argv[2]);
            CardFileService service(repository);
            auto copies = service.Import({argv[4]}, argv[1], {}, {}, {}, true);
            if (copies.size() != 1 || !copies.front().Success)
                throw std::runtime_error(copies.empty() ? "No card was imported" : copies.front().Message);
            auto entry = repository.FindByPath(Path(copies.front().Destination)).value();
            auto resources = TemporaryPreviewSession::LibraryResources(entry, argv[1], argv[2]);
            if (!resources || resources->Index.Files.empty() || !resources->PackageOnly)
                throw std::runtime_error("Imported companion MODs were not found");
            std::cout << "imported MODs=" << resources->Index.Files.size() << std::endl;
            auto verifyEdit = [&](const CardEditSaveResult &result)
            {
                auto stored = TemporaryPreviewSession::LibraryResources(result.Card, argv[1], argv[2]);
                auto opened = TemporaryPreviewSession::Open(Path(result.Card.Path), argv[1], argv[2],
                                                            fs::path(argv[3]).parent_path() / "native/win-x64/7z.dll");
                auto same = [&](const PreviewResources &current)
                {
                    return current && current->PackageOnly &&
                           std::equal(current->Index.Files.begin(), current->Index.Files.end(),
                                      resources->Index.Files.begin(), resources->Index.Files.end(),
                                      [](auto &a, auto &b)
                                      {
                                          return a.Path == b.Path;
                                      });
                };
                if (!result.PackageWarning.empty() || !same(stored) || !same(opened->Cards.at(0).Resources))
                    throw std::runtime_error("Lost companion MODs after editing");
            };
            CardEditService editor(repository, argv[1]);
            auto doc = CharacterDocument::Open(Path(entry.Path));
            auto copy = editor.Save(doc.WithValue("face.shapeValueFace[0]", .811f), entry, false);
            verifyEdit(copy);
            auto replaced = editor.Save(copy.Document.WithValue("face.shapeValueFace[0]", .143f), copy.Card, true);
            verifyEdit(replaced);
            auto operations = service.Operations();
            auto backup = std::find_if(operations.begin(), operations.end(),
                                       [&](auto &op)
                                       {
                                           return op.Id == replaced.OperationId;
                                       });
            if (backup == operations.end() || copy.Card.Hash == replaced.Card.Hash)
                throw std::runtime_error("Missing backup or unchanged edit");
            auto restored = editor.RestoreBackup(*backup);
            verifyEdit(restored);
            if (restored.Card.Hash != copy.Card.Hash || HashFile(Path(entry.Path)) != entry.Hash)
                throw std::runtime_error("Backup restoration changed the source or the copied card");
            std::cout << "companion association survived save, overwrite, restore and direct PNG reopen" << std::endl;
            session = std::make_shared<TemporaryPreviewSession>();
            session->Cards.push_back({entry, {}, {}});
        }
        else if (temporary)
        {
            auto decoder = fs::path(argv[3]).parent_path() / "native/win-x64/7z.dll";
            session = TemporaryPreviewSession::Open(argv[4], argv[1], argv[2], decoder, {}, {}, {});
            if (argc > 6)
            {
                // 从同一批次中按哈希指定要导航的卡。允许重复选中，检查切换后再返回的资源与缓存。
                std::cout << "discovered=" << session->Cards.size() << std::endl;
                std::map<std::string, size_t> ids;
                for (size_t i = 0; i < session->Cards.size(); ++i)
                    ids.try_emplace(HashFile(Path(session->Cards[i].Card.Path)), i);
                std::vector<TemporaryPreviewCard> sequence;
                for (int i = 6; i < argc; ++i)
                    sequence.push_back(session->Cards.at(ids.at(Utf8(fs::path(argv[i])))));
                session->Cards = std::move(sequence);
            }
            packageResources = session->Cards.at(0).Resources;
            std::cout << "cards=" << session->Cards.size() << " mods=" << packageResources->Index.Files.size()
                      << std::endl;
        }
        auto card = session ? session->Cards.at(0).Card : CardParser().Parse(argv[4]);
        if (card.Status != CardStatus::Valid)
            throw std::runtime_error(card.Error);
        NativePreviewWorker worker(argv[1], argv[2], argv[3], std::move(events));
        worker.Paused(true);
        NativeFrameOptions options;
        options.StaticReference = !temporary;
        worker.Environment(options);
        worker.Resize(temporary ? PreviewViewportSize{946, 484, 1} : PreviewViewportSize{480, 640, 1});
        auto generation = worker.Load(card, {}, {}, false, packageResources);
        CharacterPreviewVisibility initialVisibility{loadOnly || temporary ? 0 : 2, temporary};
        worker.Visibility(initialVisibility);
        wait(
            [&]
            {
                return views == 1;
            });
        if (progressGeneration != generation || lastProgress <= 0 || progress < 2)
            throw std::runtime_error("Preview did not report loading progress before framing.");
        // 普通镜头命令或已过期的界面回调都不能放行新人物的默认镜头。
        worker.View({}, false);
        if (worker.ConfirmView(generation - 1, {}))
            throw std::runtime_error("A stale camera acknowledgement was accepted.");
        {
            std::unique_lock lock(mutex);
            if (changed.wait_for(lock, std::chrono::milliseconds(250),
                                 [&]
                                 {
                                     return ready != 0 || !error.empty();
                                 }))
                throw std::runtime_error("Preview became ready before the UI framed the character: " + error);
        }
        if (viewGeneration != generation)
            throw std::runtime_error("Camera preparation belongs to a stale character.");
        auto frameCamera = [&](NativeRendererBounds bounds)
        {
            NativeRenderCamera camera;
            camera.Target = bounds.Center;
            float aspect = temporary ? 946.f / 484 : .75f;
            float distance = std::max(bounds.Extents.x * 2 / aspect, bounds.Extents.y * 2) /
                                 (2 * std::tan(35.f * 3.14159265f / 360)) * 1.12f +
                             bounds.Extents.z * 2;
            if (standalone)
                distance = CharacterDistance(bounds, aspect, false);
            float pitch = temporary && !standalone ? 5 * DirectX::XM_PI / 180 : 0;
            camera.Position = {bounds.Center.x, bounds.Center.y + distance * std::sin(pitch),
                               bounds.Center.z + distance * std::cos(pitch)};
            camera.FieldOfView = 35;
            return camera;
        };
        auto bounds = viewBounds;
        auto camera = frameCamera(bounds);
        if (!worker.ConfirmView(generation, camera))
            throw std::runtime_error("The current character camera was rejected.");
        wait(
            [&]
            {
                return ready == 1;
            });
        if (firstPresentCount != 1)
            throw std::runtime_error(
                "Ready must follow exactly one framed presentation, without a default-camera frame.");
        if (result->Generation != generation || result->Definition->Visibility != initialVisibility)
            throw std::runtime_error("Navigation during loading lost the latest visibility state.");
        if (standalone)
        {
            // 走与窗口相同的交换链和摄像机握手，逐张切换，防止复用前一张卡的素材上下文。
            int index = 0;
            std::map<std::string, std::string> frames;
            for (auto &item : session->Cards)
            {
                ++index;
                if (index > 1)
                {
                    generation = worker.Load(item.Card, {}, {}, false, item.Resources);
                    wait(
                        [&]
                        {
                            return views == index;
                        });
                    if (viewGeneration != generation || !worker.ConfirmView(generation, frameCamera(viewBounds)))
                        throw std::runtime_error("Stale ZIP view during navigation.");
                    wait(
                        [&]
                        {
                            return ready == index;
                        });
                }
                auto &definition = *result->Definition;
                if (!definition.Standalone || result->Generation != generation ||
                    definition.CardHash != HashFile(Path(item.Card.Path)) ||
                    definition.Visibility != initialVisibility || result->Body.Extents.y < 1 ||
                    result->Face.Extents.y <= 0)
                    throw std::runtime_error("Unexpected standalone character or camera bounds.");
                auto path = output / ("standalone-" + std::to_string(index) + ".png");
                worker.Screenshot({path, {}});
                wait(
                    [&]
                    {
                        return screenshots == index;
                    });
                if (!fs::is_regular_file(path) || fs::file_size(path) < 4096)
                    throw std::runtime_error("Missing standalone frame.");
                if (item.Resources && item.Resources->Storage)
                {
                    auto root = item.Resources->Storage->Root();
                    auto leases = root / "TemporaryPreview";
                    if (fs::is_directory(leases) &&
                        std::distance(fs::directory_iterator(leases), fs::directory_iterator{}) > 1)
                        throw std::runtime_error("Previous card's extracted assets survived a renderer switch.");
                    auto blocks = item.Resources->Data / "NativeCpp/blocks-v1";
                    if (fs::is_directory(blocks) && !fs::is_empty(blocks))
                        throw std::runtime_error("Temporary card retained a disk cache of decoded blocks.");
                }
                auto digest = HashFile(path);
                auto [frame, first] = frames.try_emplace(definition.CardHash, digest);
                if (!first && frame->second != digest)
                    throw std::runtime_error("Repeated paused standalone frame differs after navigation.");
                std::cout << "PASS standalone " << index << " " << definition.CardHash << " " << Utf8(path)
                          << std::endl;
            }
            worker.Quiesce();
            worker.Unload();
            return 0;
        }
        if (temporary)
        {
            if (result->Definition->Standalone)
                throw std::runtime_error("ZIP preview used the builtin substitute instead of the imported maker.");
            for (auto &warning : result->Diagnostics)
                std::cout << warning << std::endl;
            auto path = output / "temporary-maker.png";
            worker.Screenshot({path, {}});
            wait(
                [&]
                {
                    return screenshots == 1;
                });
            if (!fs::is_regular_file(path))
                throw std::runtime_error("No ZIP preview frame.");
            std::cout << "PASS: temporary maker " << result->Definition->CardHash << " " << Utf8(path) << std::endl;
            return 0;
        }
        auto cancelReload = [&]
        {
            worker.Quiesce();
            worker.Unload();
            // 资源就绪、等待界面取景时取消也必须立即返回；不能等待一个已离开的界面确认。
            generation = worker.Load(card);
            wait(
                [&]
                {
                    return views == 2;
                });
            worker.Quiesce();
            worker.Unload();
            if (progressGeneration != generation || lastProgress <= 0 || worker.ConfirmView(generation, camera))
                throw std::runtime_error("Reload progress or cancellation before the first frame failed.");
        };
        if (loadOnly)
        {
            cancelReload();
            std::cout << "PASS: " << progress << " progress updates, first presentation and cancelled reload\n";
            return 0;
        }
        int frame = 0;
        auto screenshot = [&]
        {
            auto path = output / (std::to_string(++frame) + ".png");
            worker.Screenshot({path, {}});
            wait(
                [&]
                {
                    return screenshots == frame;
                });
            return HashFile(path);
        };
        auto bare = screenshot();
        if (result->Motions.size() < 3 || result->MotionIndex != 0)
            throw std::runtime_error("Preview did not publish the character's motion choices.");
        auto chooseMotion = [&](int index, bool reject = false, bool optionalMod = false)
        {
            int before;
            int previous;
            {
                std::lock_guard lock(mutex);
                before = motionChanges;
                previous = selectedMotion;
            }
            worker.Motion(generation, index);
            wait(
                [&]
                {
                    return motionChanges > before;
                });
            if (optionalMod && !motionError.empty())
            {
                if (selectedMotion != previous)
                    throw std::runtime_error("An unavailable MOD motion replaced the current pose.");
                std::cout << "Unavailable MOD motion: " << result->Motions.at(index) << ": " << motionError << '\n';
            }
            else if (reject ? motionError.empty() : !motionError.empty() || selectedMotion != index)
                throw std::runtime_error("Motion selection failed: " + motionError);
            return screenshot();
        };
        // 遍历真实清单，验证跨资源包动作可以绑定，并在暂停时直接重绘。
        bool changedPose = false;
        for (size_t index = 1; index < result->Motions.size(); ++index)
        {
            auto hash =
                chooseMotion(static_cast<int>(index), false, result->Motions[index].find(" · ") != std::string::npos);
            changedPose = changedPose || hash != bare;
        }
        if (!changedPose)
            throw std::runtime_error("Switching motions never changed the paused pose.");
        auto lastMotion = selectedMotion;
        chooseMotion(static_cast<int>(result->Motions.size()) + 5, true);
        if (selectedMotion != lastMotion)
            throw std::runtime_error("Invalid motion changed the current selection.");
        chooseMotion(0);
        worker.Motion(generation - 1, 1);
        screenshot();
        if (selectedMotion != 0)
            throw std::runtime_error("A stale character changed the motion.");
        // 覆盖超过旧远裁剪面和最大滚轮距离的实际 GPU 帧。
        for (float zoom : {110.f, 250.f, 500.f})
        {
            auto distant = camera;
            distant.Position.z = bounds.Center.z + zoom;
            worker.View(distant, false);
            screenshot();
        }
        worker.View(camera, false);
        bare = chooseMotion(2);
        std::cout << "PASS motion choices=" << result->Motions.size()
                  << ", paused switching, invalid/stale selection, and zoom frames to distance 500\n";
        int initialProgress;
        {
            std::lock_guard lock(mutex);
            initialProgress = progress;
        }
        for (auto visibility : {CharacterPreviewVisibility{0, true}, {1, false}, {2, false}})
        {
            auto start = std::chrono::steady_clock::now();
            worker.Visibility(visibility);
            auto hash = screenshot();
            if (visibility.Clothing != 2 && hash == bare)
                throw std::runtime_error("Paused visibility switch did not redraw the clothes.");
            auto milliseconds =
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
            std::cout << "Visibility " << visibility.Clothing << " screenshot completed in " << milliseconds << " ms\n";
        }
        for (int index = 0; index < 60; ++index)
            worker.Visibility({index % 3, index % 2 == 0});
        worker.Visibility({2, false});
        // 后处理与物理重置不保证 PNG 字节相同；重绘完成后检查没有发起新的资源加载。
        screenshot();
        {
            std::lock_guard lock(mutex);
            if (ready != 1 || progress != initialProgress)
                throw std::runtime_error("Visibility-only navigation reloaded character resources.");
        }
        auto original = CharacterDocument::Open(argv[4]);
        auto draft = original;
        auto path = "body.shapeValueBody[0]";
        draft = draft.WithValue(path, .7f);
        auto chain = result->Chain.Get();
        auto update = [&](CharacterDocument next, const char *label)
        {
            int completed;
            {
                std::lock_guard lock(mutex);
                completed = ready;
            }
            auto start = std::chrono::steady_clock::now();
            worker.Update(std::move(next), {});
            worker.Visibility({2, false});
            wait(
                [&]
                {
                    return ready > completed;
                });
            if (result->Generation != generation || result->Chain.Get() != chain || progress != initialProgress ||
                result->Definition->Visibility != CharacterPreviewVisibility{2, false} || result->MotionIndex != 2)
                throw std::runtime_error("A parameter edit reloaded the preview or lost the current visibility.");
            auto milliseconds =
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
            std::cout << "Draft " << label << " applied in " << milliseconds
                      << " ms; resource loads=" << result->ResourceLoads << '\n';
        };
        update(draft, "body shape");
        if (screenshot() == bare)
            throw std::runtime_error("A pending draft update was lost during navigation.");
        auto resources = result->ResourceLoads;
        draft = draft.WithValue(path, .3f);
        update(draft, "body shape again");
        if (result->ResourceLoads != resources)
            throw std::runtime_error("A shape edit reread character resources.");
        draft = draft.WithValue("face.shapeValueFace[0]", .8f);
        update(draft, "face shape");
        if (result->ResourceLoads != resources)
            throw std::runtime_error("A face edit reread character resources.");
        for (auto color : {"body.skinColor", "hair.parts[0].baseColor"})
            if (draft.Contains(color))
            {
                auto before = screenshot();
                draft = CharacterEditRules::Color(draft, color, {.1f, .8f, .2f, 1});
                update(draft, color);
                if (screenshot() == before)
                    throw std::runtime_error("A color edit did not redraw the material.");
            }
        auto edited = draft;
        auto eyeOpen = result->Definition->EyeOpenMax;
        auto extensions = draft.Extensions().value_or(MessagePack::Map());
        extensions = extensions.Set(
            std::string("com.deathweasel.bepinex.eyecontrol"),
            MessagePack::Array({MessagePack::Scalar(int64_t(0)),
                                MessagePack::Map({{std::string("EyeOpenMax"), MessagePack::Scalar(.25f)},
                                                  {std::string("DisableBlinking"), MessagePack::Scalar(true)}})}),
            true);
        update(draft.WithExtensions(extensions), "extension eye control");
        if (std::abs(result->Definition->EyeOpenMax - .25f) > 1e-6 ||
            result->Definition->Face.Get("disableBlinking").Number != 1)
            throw std::runtime_error("Changed extensions reused stale cached parameters.");
        update(draft, "restore extensions");
        if (std::abs(result->Definition->EyeOpenMax - eyeOpen) > 1e-6)
            throw std::runtime_error("Restored extensions did not invalidate the cache.");
        update(original, "undo all");
        update(edited, "redo all");
        if (draft.Contains("accessory.parts[0].type") && draft.Node("accessory.parts[0].type").Integer() > 350)
        {
            auto parts = result->Definition->Parts.size();
            update(draft.WithValue("accessory.parts[0].type", int64_t(350)), "remove accessory");
            if (result->Definition->Parts.size() >= parts)
                throw std::runtime_error("Removing an accessory did not update the scene.");
            update(draft, "restore accessory");
            if (result->Definition->Parts.size() != parts)
                throw std::runtime_error("Restoring an accessory lost a scene part.");
        }
        for (int index = 0; index < 60; ++index)
            worker.Update(draft.WithValue(path, .1f + index * .01f), {2, false});
        wait(
            [&]
            {
                return std::abs(result->Definition->Body.Get("shapeValueBody").Children[0].Number - .69f) < 1e-6;
            });
        screenshot();
        if (result->Chain.Get() != chain || result->Generation != generation || progress != initialProgress)
            throw std::runtime_error("Rapid parameter edits rebuilt the preview surface.");
        cancelReload();
        std::cout << "PASS: framed first presentation, delayed/stale camera callbacks, cancel before first frame, "
                     "paused redraw, reversible clothing, live shape/color/part edits, undo/redo and rapid "
                     "edits; frames="
                  << Utf8(output) << '\n';
        return 0;
    }
    catch (std::exception const &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
