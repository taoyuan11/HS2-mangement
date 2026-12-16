#include "Editor/NativeEditor.h"
#include "Creation/NativeCreation.h"
#include "Creation/NativeProjects.h"
#include "Preview/NativePreview.h"
#include "Preview/TemporaryPreviewSession.h"
#include "Application/NativeWindow.h"
#include "Library/StandaloneLibrary.h"
#include "Library/CardPackages.h"
#include "Mods/ModAssets.h"
#include "Character/IndependentAssets.h"
#include "Infrastructure/UiEvents.h"
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <ShlObj.h>
#include <Shobjidl.h>
#include <fstream>
#include <shellapi.h>

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;

namespace hs2::ui
{
    namespace
    {
        std::string Trim(std::string text)
        {
            auto first = text.find_first_not_of(" \t\r\n");
            if (first == text.npos)
                return {};
            return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
        }

        std::vector<std::string> ParseTags(std::string text)
        {
            std::vector<std::string> result;
            size_t offset = 0;
            while (offset < text.size())
            {
                auto end = text.find_first_of(",;\r\n", offset);
                auto part = text.substr(offset, end == text.npos ? text.npos : end - offset);
                auto a = part.find_first_not_of(" \t"), b = part.find_last_not_of(" \t");
                if (a != part.npos)
                {
                    part = part.substr(a, b - a + 1);
                    if (std::find(result.begin(), result.end(), part) == result.end())
                        result.push_back(part);
                }
                if (end == text.npos)
                    break;
                offset = end + 1;
            }
            return result;
        }

        std::string Results(std::vector<FileOperationResult> const &results)
        {
            size_t success = 0;
            std::string errors;
            for (auto const &item : results)
            {
                if (item.Success)
                    ++success;
                else
                    errors += '\n' + item.Source + ": " + item.Message;
            }
            return "完成 " + std::to_string(success) + " 项，失败 " + std::to_string(results.size() - success) + " 项" +
                   errors;
        }

        void Reveal(fs::path const &path)
        {
            PIDLIST_ABSOLUTE item{};
            check_hresult(SHParseDisplayName(path.c_str(), nullptr, &item, 0, nullptr));
            auto result = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
            CoTaskMemFree(item);
            check_hresult(result);
        }
    } // 命名空间

    fire_and_forget NativeWindow::ImportCards(std::vector<fs::path> paths)
    {
        auto lifetime = shared_from_this();
        try
        {
            if (paths.empty() || busy_ || closing_ || librarySetupPending_ || !libraryReady_)
                co_return;
            bool companions = false;
            bool folder = std::any_of(paths.begin(), paths.end(),
                                      [](const auto &path)
                                      {
                                          return fs::is_directory(path);
                                      });
            if (folder || std::any_of(paths.begin(), paths.end(),
                                      [](const auto &path)
                                      {
                                          return TemporaryPreviewSession::CompanionRoot(path).has_value();
                                      }))
            {
                ContentDialog dialog;
                dialog.XamlRoot(root_.XamlRoot());
                dialog.RequestedTheme(root_.RequestedTheme());
                dialog.Title(box_value(L"导入人物卡和配套素材"));
                dialog.Content(box_value(
                    L"选择“连同 MOD 导入”会复制角色包中与 UserData 同级的 mods 文件夹里的兼容素材，"
                    L"相同文件只保存一份。导入后可以移走原目录。\n\n"
                    L"只导入 PNG 占用空间较少。缺少的模型会用内置素材代替。只想查看时可取消并使用“预览文件夹”。"));
                dialog.PrimaryButtonText(L"连同 MOD 导入");
                dialog.SecondaryButtonText(L"只导入 PNG");
                dialog.CloseButtonText(L"取消");
                dialog.DefaultButton(ContentDialogButton::Primary);
                auto choice = co_await dialog.ShowAsync();
                if (choice == ContentDialogResult::None || busy_ || closing_ || editor_)
                    co_return;
                companions = choice == ContentDialogResult::Primary;
            }
            Work("导入人物卡",
                 [this, paths = std::move(paths), companions](auto stop, auto progress)
                 {
                     std::vector<fs::path> sources;
                     for (auto &path : paths)
                         if (fs::is_directory(path))
                         {
                             auto cards = TemporaryPreviewSession::FolderCards(path, stop);
                             sources.insert(sources.end(), cards.begin(), cards.end());
                         }
                         else if (_wcsicmp(path.extension().c_str(), L".png") == 0)
                             sources.push_back(path);
                     if (sources.empty())
                         return std::string("未找到可导入的 PNG 人物卡。压缩包请使用临时预览。");
                     auto result = files_->Import(sources, Path(settings_.GamePath), {}, progress, stop, companions);
                     auto summary = Results(result);
                     if (companions)
                     {
                         auto paired = std::count_if(result.begin(), result.end(),
                                                     [](const auto &entry)
                                                     {
                                                         return entry.Success && entry.CompanionCount > 0;
                                                     });
                         summary += " · " + std::to_string(paired) + " 张已保存配套 MOD";
                         for (auto &item : result)
                             if (item.Success && !item.Warning.empty())
                             {
                                 summary += " · " + item.Warning;
                                 break;
                             }
                     }
                     return summary;
                 });
        }
        catch (const hresult_error &e)
        {
            Report(to_string(e.message()));
        }
        catch (const std::exception &e)
        {
            Report(e.what());
        }
    }

    struct NativeWindow::AccessoryOptions
    {
        std::map<int, std::vector<std::pair<AccessoryChoice, std::string>>> Rows;
        std::map<int, AccessoryChoice> Previous;
        bool Ready = false;
    };

    fire_and_forget NativeWindow::ChooseAccessory(CardRecord card, std::shared_ptr<AccessoryOptions> options)
    {
        auto lifetime = shared_from_this();
        if (!options->Ready || !preview_ || preview_->Card().Id != card.Id || dialogOpen_ || closing_)
            co_return;
        try
        {
            StackPanel panel;
            panel.Spacing(12);
            TextBlock note;
            note.TextWrapping(TextWrapping::Wrap);
            note.Text(L"只列出此卡配套包中同类别的配饰。没有合适的选项时，请先补充素材。选择仅保存在本卡的资料库记录中。原 PNG 没有此槽的 GUID 映射，导出 PNG 不写入此选择。");
            panel.Children().Append(note);
            ComboBox slots, assets;
            Automation::AutomationProperties::SetName(slots, L"配饰槽位");
            Automation::AutomationProperties::SetName(assets, L"配饰来源");
            slots.HorizontalAlignment(HorizontalAlignment::Stretch);
            assets.HorizontalAlignment(HorizontalAlignment::Stretch);
            for (const auto &hint : card.AccessoryHints)
            {
                auto text = "槽位 " + std::to_string(hint.Slot + 1) + " · " +
                            (hint.Name.empty() ? "未命名" : hint.Name) + " · 类别 " + std::to_string(hint.Category);
                slots.Items().Append(box_value(to_hstring(text)));
            }
            slots.SelectionChanged([options, assets, hints = card.AccessoryHints](const auto &sender, const auto &)
            {
                auto i = sender.template as<ComboBox>().SelectedIndex();
                if (i < 0)
                    return;
                const auto &hint = hints.at(i);
                assets.Items().Clear();
                assets.Items().Append(box_value(L"自动匹配（撤销手动指定）"));
                auto last = options->Previous.find(hint.Slot);
                int selected = last == options->Previous.end() ? 0 : -1;
                for (const auto &[target, label] : options->Rows.at(hint.Category))
                {
                    assets.Items().Append(box_value(to_hstring(label)));
                    if (last != options->Previous.end() && last->second == target)
                        selected = int(assets.Items().Size()) - 1;
                }
                assets.PlaceholderText(L"原指定素材不可用，请重选或撤销");
                assets.SelectedIndex(selected);
            });
            panel.Children().Append(slots);
            panel.Children().Append(assets);
            slots.SelectedIndex(0);
            ContentDialog dialog;
            dialog.XamlRoot(root_.XamlRoot());
            dialog.RequestedTheme(root_.RequestedTheme());
            dialog.Title(box_value(L"指定配饰"));
            dialog.Content(panel);
            dialog.PrimaryButtonText(L"保存");
            dialog.CloseButtonText(L"取消");
            dialogOpen_ = true;
            auto answer = co_await dialog.ShowAsync();
            dialogOpen_ = false;
            if (answer != ContentDialogResult::Primary || closing_ || busy_ || !preview_ ||
                preview_->Card().Id != card.Id || slots.SelectedIndex() < 0 || assets.SelectedIndex() < 0)
                co_return;
            auto hint = card.AccessoryHints.at(slots.SelectedIndex());
            std::optional<AccessoryChoice> target;
            if (int n = assets.SelectedIndex())
                target = options->Rows.at(hint.Category).at(n - 1).first;
            Work("保存配饰选择", [this, card, slot = hint.Slot, target, library = Path(settings_.GamePath)](auto stop, auto)
            {
                auto current = repository_->FindById(card.Id);
                if (!current || !SamePath(Path(current->Path), Path(card.Path)) || current->Hash != card.Hash)
                    throw std::runtime_error("人物卡已变更，请重新选择。");
                SaveAccessoryChoice(library, card, slot, target, stop);
                return target ? std::string("已为此卡指定配饰。") : std::string("已恢复自动匹配。");
            }, [this, id = card.Id]
            {
                if (preview_ && !temporaryPreview_ && preview_->Card().Id == id)
                    preview_->Load(preview_->Card(), root_, false, {}, {}, true);
            });
        }
        catch (...)
        {
            dialogOpen_ = false;
            Report(to_string(to_message()));
        }
    }

    fire_and_forget NativeWindow::Action(std::wstring name, Object sender)
    {
        auto lifetime = shared_from_this();
        try
        {
            if (closing_ || closePrompt_)
                co_return;
            if (librarySetupPending_ && name != L"Cancel_Click")
                co_return;
            // 库初始化失败时保留设置、日志与重试入口，不能把未验证的路径交给旧版素材服务。
            if ((!libraryReady_ || !ResourceContext::Initialized(Path(settings_.GamePath))) &&
                name != L"Settings_Click" && name != L"Refresh_Click" && name != L"Logs_Click" &&
                name != L"Cancel_Click" && name != L"Cards_SelectionChanged" && name != L"ClosePreview_Click")
            {
                Report("独立库尚未就绪。请检查设置和内置资源，点刷新重试。");
                co_return;
            }
            if (name == L"CharacterProjects_Click" || name == L"ModProjects_Click")
            {
                ShowProjects(name == L"ModProjects_Click" ? "mod" : "character");
                co_return;
            }
            if (model_->Bool(L"IsProjects") && !editor_)
            {
                // 工程页不允许隐藏的人物卡菜单或快捷键修改此前选中的人物卡。
                bool allowed = name == L"Navigate_Click" || name == L"Collection_SelectionChanged" ||
                               name == L"Duplicates_Click" || name == L"Settings_Click" || name == L"Logs_Click" ||
                               name == L"Operations_Click" || name == L"Cancel_Click" ||
                               name == L"NewCollection_Click" || name == L"RenameCollection_Click" ||
                               name == L"RemoveCollection_Click";
                if (!allowed)
                    co_return;
            }
            if (name == L"CreateFromCard_Click")
            {
                auto selected = Selected();
                if (selected.empty())
                    co_return;
                OpenCreation("character", Path(selected.front().Path));
                co_return;
            }
            if (name == L"Cancel_Click" && creation_)
                creation_->Cancel();
            if (preview_ && preview_->Action(name, sender))
                co_return;
            if (name == L"ImportPreviewCard_Click")
            {
                if (!temporaryPreview_ || busy_ || editor_ || dialogOpen_ || !preview_ || temporaryOpening_)
                    co_return;
                for (const auto &item : temporaryPreview_->Cards)
                    if (item.Card.Id == preview_->Card().Id)
                    {
                        Work("导入预览人物卡和配套素材",
                             [this, item, owner = temporaryPreview_, library = Path(settings_.GamePath)](auto stop, auto progress)
                             {
                                 auto result = files_->ImportPreview(item, library, progress, stop);
                                 if (!result.Success)
                                     throw std::runtime_error(result.Message);
                                 return result.Message + " · " + Utf8(item.Relative.filename()) +
                                        (result.Warning.empty() ? "" : " · " + result.Warning);
                             });
                        break;
                    }
                co_return;
            }
            if (name == L"AssignAccessory_Click")
            {
                if (!preview_ || busy_ || editor_ || dialogOpen_)
                    co_return;
                auto card = preview_->Card();
                if (temporaryPreview_ || card.AccessoryHints.empty())
                {
                    Report(temporaryPreview_ ? "请先将临时预览卡与素材导入资料库，再为该卡指定配饰。"
                                             : "此卡没有缺少 GUID 的配饰占位槽。");
                    co_return;
                }
                auto options = std::make_shared<AccessoryOptions>();
                Work("读取本卡配饰", [options, card, library = Path(settings_.GamePath)](auto stop, auto)
                {
                    auto index = ReadCardPackage(library, card, stop);
                    if (!index)
                        throw std::runtime_error("请先为此卡补充含配饰的 MOD。");
                    options->Previous = index->AccessoryChoices;
                    for (const auto &hint : card.AccessoryHints)
                        options->Rows.try_emplace(hint.Category);
                    for (const auto &mod : NativeModSelection::Select(index->Files))
                    {
                        if (!index->Priority(Path(mod.Path)) || mod.Guid.empty())
                            continue;
                        std::set<std::pair<int, int>> seen;
                        for (const auto &row : ReadModAssetRows(mod, stop))
                            if (options->Rows.contains(row.Category) && row.Slot >= 0 && row.Slot != 99999999 &&
                                seen.emplace(row.Category, row.Slot).second)
                                options->Rows.at(row.Category).push_back({{row.Category, row.Slot, mod.Guid},
                                    row.Get("Name") + " · " + mod.Guid + " / " + std::to_string(row.Slot)});
                    }
                    options->Ready = true;
                    return std::string("已读取本卡的配饰清单。");
                }, [this, card, options] { ChooseAccessory(card, options); });
                co_return;
            }
            if (name == L"CardSupplements_Click" || name == L"FallbackHair_Click" || name == L"FallbackOutfit_Click")
            {
                if (busy_ || editor_ || dialogOpen_)
                    co_return;
                auto selection = preview_ ? std::vector<CardRecord>{preview_->Card()} : Selected();
                if (selection.size() != 1 || selection.front().Status != CardStatus::Valid)
                {
                    Report("请选择一张有效人物卡。");
                    co_return;
                }
                auto card = selection.front();
                auto library = Path(settings_.GamePath);
                auto temporary = temporaryPreview_;
                std::optional<std::string> hair;
                std::vector<fs::path> paths;
                std::optional<OutfitPreferences> outfit;
                if (name == L"FallbackHair_Click" || name == L"FallbackOutfit_Click")
                {
                    if (name == L"FallbackOutfit_Click")
                    {
                        OutfitPreferences previous;
                        if (temporary)
                        {
                            for (const auto &item : temporary->Cards)
                                if (item.Card.Id == card.Id)
                                    previous = item.Resources->Index.Outfit;
                        }
                        else
                            previous = ReadOutfitPreferences(library, card);
                        StackPanel panel;
                        panel.Spacing(10);
                        TextBlock note;
                        note.TextWrapping(TextWrapping::Wrap);
                        note.Text(temporary ? L"仅用于本次预览，入库时保留。可用的随卡原件优先。"
                                            : L"选择仅保存在此卡的资料库记录中，原 PNG 不变。可用的随卡原件优先。");
                        panel.Children().Append(note);
                        auto select = [&](const wchar_t *title, int selected, std::initializer_list<const wchar_t *> items)
                        {
                            ComboBox box;
                            box.Header(box_value(hstring(title)));
                            Automation::AutomationProperties::SetName(box, title);
                            box.HorizontalAlignment(HorizontalAlignment::Stretch);
                            for (auto text : items)
                                box.Items().Append(box_value(hstring(text)));
                            box.SelectedIndex(selected);
                            panel.Children().Append(box);
                            return box;
                        };
                        auto clothes = select(L"替代服装", previous.Style, {L"自动", L"日常款", L"休闲款", L"正装", L"运动款"});
                        auto lower = select(L"单独替代下装", previous.Bottom,
                                            {L"跟随服装", L"长裤", L"及踝长裙", L"A 字短裙"});
                        auto shoes = select(L"替代鞋型", previous.Shoes, {L"自动", L"皮鞋", L"运动鞋", L"高帮鞋", L"长靴"});
                        CheckBox enabled;
                        enabled.Content(box_value(L"缺少鞋模和清单高度时使用手动校正"));
                        enabled.IsChecked(previous.CorrectHeight);
                        panel.Children().Append(enabled);
                        NumberBox height;
                        height.Header(box_value(L"鞋跟高度（0–3 场景单位，取消勾选保留数值）"));
                        height.Minimum(0);
                        height.Maximum(3);
                        height.SmallChange(.05);
                        height.SpinButtonPlacementMode(NumberBoxSpinButtonPlacementMode::Inline);
                        height.Value(previous.Height);
                        panel.Children().Append(height);
                        TextBlock rule;
                        rule.TextWrapping(TextWrapping::Wrap);
                        rule.Text(L"有效清单高度（含零）优先，其次沿用原鞋位置。四种替代鞋都可抬升，超出足弓范围的部分按厚底近似。实际模型和高度来源见预览诊断。");
                        panel.Children().Append(rule);
                        ContentDialog dialog;
                        dialog.XamlRoot(root_.XamlRoot());
                        dialog.RequestedTheme(root_.RequestedTheme());
                        dialog.Title(box_value(L"替代服装与鞋跟校正"));
                        dialog.Content(panel);
                        dialog.PrimaryButtonText(L"应用");
                        dialog.SecondaryButtonText(L"重置全部");
                        dialog.CloseButtonText(L"取消");
                        dialogOpen_ = true;
                        auto answer = co_await dialog.ShowAsync();
                        dialogOpen_ = false;
                        if (answer == ContentDialogResult::None || closing_)
                            co_return;
                        outfit.emplace();
                        if (answer == ContentDialogResult::Primary)
                        {
                            if (!std::isfinite(height.Value()))
                                throw std::runtime_error("请输入有效鞋跟高度。");
                            *outfit = {clothes.SelectedIndex(), shoes.SelectedIndex(), enabled.IsChecked().Value(),
                                       float(height.Value()), lower.SelectedIndex()};
                        }
                    }
                    else
                    {
                        ComboBox choices;
                        choices.HorizontalAlignment(HorizontalAlignment::Stretch);
                        choices.Items().Append(box_value(L"按卡片自动匹配"));
                        std::string previous;
                        if (temporary)
                        {
                            for (auto &item : temporary->Cards)
                                if (item.Card.Id == card.Id)
                                    previous = item.Resources->Index.HairSubstitute;
                        }
                        else
                            previous = ReadHairSubstitute(library, card);
                        int selected = 0;
                        std::vector<std::string> identifiers{""};
                        auto addStyles = [&](const auto &styles)
                        {
                            for (const auto &style : styles)
                            {
                                identifiers.emplace_back(style.Mesh);
                                choices.Items().Append(box_value(to_hstring(style.Name)));
                                if (previous == style.Mesh)
                                    selected = int(identifiers.size()) - 1;
                            }
                        };
                        addStyles(independent::Hair);
                        addStyles(independent::ProceduralHair);
                        choices.SelectedIndex(selected);
                        StackPanel panel;
                        panel.Spacing(12);
                        TextBlock message;
                        message.TextWrapping(TextWrapping::Wrap);
                        message.Text(temporary ? L"仅对此次临时预览有效，原配后发可用时优先使用原配模型。"
                                               : L"保存在此卡的独立库记录中，不改动 PNG。原配后发可用时优先使用原配模型。");
                        panel.Children().Append(message);
                        panel.Children().Append(choices);
                        ContentDialog dialog;
                        dialog.XamlRoot(root_.XamlRoot());
                        dialog.RequestedTheme(root_.RequestedTheme());
                        dialog.Title(box_value(L"选择替代发型"));
                        dialog.Content(panel);
                        dialog.PrimaryButtonText(L"应用");
                        dialog.CloseButtonText(L"取消");
                        dialogOpen_ = true;
                        auto answer = co_await dialog.ShowAsync();
                        dialogOpen_ = false;
                        if (answer != ContentDialogResult::Primary || closing_ || choices.SelectedIndex() < 0)
                            co_return;
                        hair = identifiers.at(choices.SelectedIndex());
                    }
                    if (temporary)
                    {
                        if (temporary != temporaryPreview_ || !preview_ || preview_->Card().Id != card.Id)
                            co_return;
                        for (auto &item : temporary->Cards)
                            if (item.Card.Id == card.Id)
                            {
                                auto context = std::make_shared<PreviewResourceContext>(*item.Resources);
                                context->Id = NewId();
                                if (hair)
                                    context->Index.HairSubstitute = *hair;
                                else
                                    context->Index.Outfit = *outfit;
                                item.Resources = context;
                                preview_->Load(card, root_, false, {}, {}, true, context);
                                model_->Text(L"PreviewFileName", Utf8(item.Relative));
                                model_->Text(L"PreviewFilePath", Utf8(temporary->Source) + " · " + Utf8(item.Relative));
                                break;
                            }
                        co_return;
                    }
                }
                else
                {
                    winrt::Windows::Storage::Pickers::FileOpenPicker picker;
                    for (auto ext : {L".zipmod", L".zip", L".7z", L".rar", L".unity3d"})
                        picker.FileTypeFilter().Append(ext);
                    picker.CommitButtonText(temporary ? L"临时补充" : L"为此卡补充");
                    check_hresult(picker.as<IInitializeWithWindow>()->Initialize(Handle()));
                    auto files = co_await picker.PickMultipleFilesAsync();
                    for (auto const &file : files)
                        paths.emplace_back(file.Path().c_str());
                    if (paths.empty() || closing_ || busy_ || temporary != temporaryPreview_)
                        co_return;
                    if (temporary)
                    {
                        if (!preview_ || preview_->Card().Id != card.Id)
                            co_return;
                        for (auto &item : temporary->Cards)
                            if (item.Card.Id == card.Id)
                            {
                                auto result = std::make_shared<PreviewResources>();
                                Work("临时补充素材",
                                     [item, paths = std::move(paths), data = dataDirectory_, result]
                                     (auto stop, auto progress)
                                     {
                                         auto additions = TemporaryPreviewSession::UnpackAdditions(
                                             paths, data, ExecutableDirectory() / L"native/win-x64/7z.dll", progress, stop);
                                         auto context = TemporaryPreviewSession::Supplement(item, additions, stop);
                                         CheckCancelled(stop);
                                         *result = std::move(context);
                                         return std::string("已更新本次预览。可连同当前素材导入资料库。");
                                     },
                                     [this, id = card.Id, temporary, result]
                                     {
                                         if (!*result || temporaryPreview_ != temporary)
                                             return;
                                         for (auto &entry : temporary->Cards)
                                             if (entry.Card.Id == id)
                                             {
                                                 entry.Resources = *result;
                                                 if (preview_ && preview_->Card().Id == id)
                                                 {
                                                     preview_->Load(entry.Card, root_, false, {}, {}, true, *result);
                                                     model_->Text(L"PreviewFileName", Utf8(entry.Relative));
                                                     model_->Text(L"PreviewFilePath",
                                                                  Utf8(temporary->Source) + " · " + Utf8(entry.Relative));
                                                 }
                                                 break;
                                             }
                                     });
                                break;
                            }
                        co_return;
                    }
                }
                auto changed = std::make_shared<bool>(false);
                Work(hair || outfit ? "保存替代外观" : "校验并补充配套素材",
                    [this, card, paths = std::move(paths), library, hair, outfit, changed](auto stop, auto progress)
                    {
                        auto current = repository_->FindById(card.Id);
                        if (!current || !SamePath(Path(current->Path), Path(card.Path)))
                            throw std::runtime_error("人物卡已变更，请重新选择。");
                        PreviewResources context;
                        if (!ReadCardPackage(library, card, stop) && !Within(Path(card.Path), library / "UserData/chara"))
                            context = TemporaryPreviewSession::CardResources(card, library, dataDirectory_, progress, stop);
                        auto base = context && context->PackageOnly ? &context->Index : nullptr;
                        size_t count = 0;
                        if (hair || outfit)
                        {
                            if (base)
                            {
                                auto bound = card;
                                bound.Hash = HashFile(Path(card.Path), stop);
                                StoreCardPackage(library, bound, *base, stop);
                            }
                            if (hair)
                                SaveHairSubstitute(library, card, *hair, stop);
                            else
                                SaveOutfitPreferences(library, card, *outfit, stop);
                        }
                        else
                        {
                            auto additions = TemporaryPreviewSession::UnpackAdditions(
                                paths, dataDirectory_, ExecutableDirectory() / L"native/win-x64/7z.dll", progress, stop);
                            count = SupplementCardPackage(library, card, additions.Paths, base, stop);
                        }
                        *changed = true;
                        return hair || outfit ? std::string("已更新此卡的替代外观。") :
                                      "已为此卡补充 " + std::to_string(count) + " 个素材，原始人物卡未改动。";
                    }, [this, id = card.Id, changed]
                    {
                        if (*changed && preview_ && !temporaryPreview_ && preview_->Card().Id == id)
                            preview_->Load(preview_->Card(), root_, false, {}, {}, true);
                    });
                co_return;
            }
            if (name == L"TemporaryPreview_Click")
            {
                OpenTemporaryPreview();
                co_return;
            }
            if (name == L"TemporaryFolder_Click")
            {
                if (busy_ || dialogOpen_ || closing_ || editor_)
                    co_return;
                auto folder = co_await PickFolder(L"预览角色文件夹");
                if (!folder.empty())
                    OpenTemporaryPreview(fs::path(folder.c_str()));
                co_return;
            }
            if (model_->Bool(L"IsTemporaryPreview"))
            {
                // 临时模式不让快捷键或隐藏菜单落到资料库写入操作。
                bool navigation =
                    name == L"Navigate_Click" || name == L"Collection_SelectionChanged" || name == L"Settings_Click";
                bool allowed = name == L"ClosePreview_Click" || name == L"Cancel_Click" ||
                               name == L"ToggleRail_Click" || name == L"PreviewRail_Selected" ||
                               (name == L"SaveDetails_Click" && preview_) || navigation;
                if (!allowed || (navigation && busy_))
                    co_return;
            }
            if (name == L"CloseEditor_Click")
            {
                co_await CloseEditor();
                co_return;
            }
            if (name == L"ClosePreview_Click")
            {
                ClosePreview();
                co_return;
            }
            if (name == L"ToggleRail_Click")
            {
                model_->Put(L"ShowPreviewRail", !model_->Bool(L"ShowPreviewRail"));
                if (preview_ && model_->Bool(L"ShowPreviewRail"))
                    preview_->SyncRail(true);
                co_return;
            }
            if (name == L"PreviewRail_Selected")
            {
                if (updating_ || busy_ || editor_ || !preview_ || !model_->Bool(L"IsPreview"))
                    co_return;
                auto item = Control<ListView>(L"PreviewRail").SelectedItem();
                if (item)
                {
                    auto id = to_string(get_self<Observable>(item.as<data::ICustomPropertyProvider>())->String(L"Id"));
                    if (temporaryPreview_)
                    {
                        LoadTemporaryCard(id);
                        co_return;
                    }
                    auto found = std::find_if(cards_.begin(), cards_.end(),
                                              [&](auto const &c)
                                              {
                                                  return c.Id == id;
                                              });
                    if (found != cards_.end() && (!preview_ || preview_->Card().Id != found->Id))
                    {
                        if (!preview_)
                            preview_ = NativePreview::Create(lifetime);
                        preview_->Load(*found, root_, false);
                    }
                }
                co_return;
            }
            if (name == L"Cancel_Click")
            {
                work_.request_stop();
                CancelTemporaryPreview();
                if (editor_)
                    editor_->CancelPending();
                co_return;
            }
            if (name == L"SaveDetails_Click" && editor_)
            {
                co_await editor_->Save();
                co_return;
            }
            if (name == L"SaveDetails_Click" && preview_)
            {
                preview_->Action(L"Screenshot_Click", nullptr);
                co_return;
            }
            if (name == L"Cards_SelectionChanged")
            {
                Select();
                co_return;
            }
            if (name == L"Navigate_Click")
            {
                if (auto button = sender.try_as<Button>())
                    Navigate(to_string(unbox_value<hstring>(button.Tag())));
                co_return;
            }
            if (name == L"Collection_SelectionChanged")
            {
                if (updating_)
                    co_return;
                auto item = Control<ListView>(L"CollectionList").SelectedItem();
                if (item)
                {
                    HideProjects();
                    ClosePreview();
                    collection_ = to_string(unbox_value<hstring>(item));
                    folder_.clear();
                    mode_ = "all";
                    model_->Put(L"CurrentNavigation", L"");
                    model_->Put(L"IsTrash", false);
                    updating_ = true;
                    Control<TreeView>(L"FolderTree").SelectedNode(nullptr);
                    updating_ = false;
                    Filter();
                }
                co_return;
            }
            if (name == L"Settings_Click")
            {
                if (!busy_)
                {
                    ClosePreview();
                    Settings();
                }
                co_return;
            }
            if (name == L"Refresh_Click")
            {
                Refresh();
                co_return;
            }
            if (name == L"Mods_Click")
            {
                Work("更新 MOD 索引",
                     [this](auto stop, auto progress)
                     {
                         ModDependencyService service(*repository_);
                         auto index = service.Scan(Path(settings_.GamePath), progress, stop);
                         return "MOD 索引：" + std::to_string(index.Files.size()) + " 个资源包，" +
                                std::to_string(index.PluginFiles.size()) + " 个插件文件" +
                                (index.Complete ? "" : "；部分清单无法读取，缺失状态保守标为待确认");
                     });
                co_return;
            }
            if (name == L"Logs_Click")
            {
                auto path = dataDirectory_ / L"Logs";
                fs::create_directories(path);
                ShellExecuteW(Handle(), L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                co_return;
            }
            if (name == L"Operations_Click")
            {
                auto records = files_->Operations();
                std::string message;
                for (auto const &record : records)
                    message += record.Kind + " · " + record.Phase + "\n" + record.Source + "\n" + record.Error + "\n\n";
                if (message.empty())
                    message = "暂无文件操作记录。";
                if (co_await Confirm(L"操作日志", to_hstring(message + "\n是否检查并恢复未完成操作？")))
                    Work("恢复未完成操作",
                         [this](auto stop, auto)
                         {
                             auto records = files_->Recover(stop);
                             std::string result;
                             for (auto const &record : records)
                                 result += record + '\n';
                             return result.empty() ? "没有需要恢复的操作" : result;
                         });
                co_return;
            }
            if (busy_ || closing_)
                co_return;
            if (name == L"Duplicates_Click")
            {
                HideProjects();
                ClosePreview();
                Work("校验重复文件",
                     [this](auto stop, auto progress)
                     {
                         library_->ComputeHashes(progress, stop);
                         return "重复文件校验完成";
                     });
                mode_ = "duplicates";
                model_->Text(L"CurrentNavigation", mode_);
                folder_.clear();
                collection_.clear();
                model_->Put(L"IsTrash", false);
                updating_ = true;
                Control<ListView>(L"CollectionList").SelectedItem(nullptr);
                Control<TreeView>(L"FolderTree").SelectedNode(nullptr);
                updating_ = false;
                co_return;
            }
            if (name == L"MultiSelect_Click")
            {
                bool enabled = !model_->Bool(L"IsMultiSelectMode");
                model_->Put(L"IsMultiSelectMode", enabled);
                model_->Put(L"MultiSelectLabel", enabled ? L"退出多选" : L"多选");
                auto list = Control<GridView>(L"CardList");
                std::vector<Object> selected;
                for (auto const &item : list.SelectedItems())
                    selected.push_back(item);
                list.SelectionMode(enabled ? ListViewSelectionMode::Multiple : ListViewSelectionMode::Extended);
                for (auto const &item : selected)
                {
                    uint32_t index{};
                    if (!list.SelectedItems().IndexOf(item, index))
                        list.SelectedItems().Append(item);
                }
                co_return;
            }
            if (name == L"SelectAllCards_Click")
            {
                Control<GridView>(L"CardList").SelectAll();
                co_return;
            }
            if (name == L"ClearCardSelection_Click")
            {
                Control<GridView>(L"CardList").SelectedItems().Clear();
                co_return;
            }
            if (name == L"Import_Click")
            {
                winrt::Windows::Storage::Pickers::FileOpenPicker picker;
                picker.ViewMode(winrt::Windows::Storage::Pickers::PickerViewMode::Thumbnail);
                picker.FileTypeFilter().Append(L".png");
                check_hresult(picker.as<IInitializeWithWindow>()->Initialize(Handle()));
                auto files = co_await picker.PickMultipleFilesAsync();
                std::vector<fs::path> paths;
                for (auto const &file : files)
                    paths.emplace_back(file.Path().c_str());
                ImportCards(std::move(paths));
                co_return;
            }
            if (name == L"NewCollection_Click")
            {
                auto text = co_await Prompt(L"新建分类", L"虚拟分类不会移动原始人物卡文件。");
                if (text.empty())
                    co_return;
                auto value = Trim(to_string(text));
                if (value.empty())
                    co_return;
                if (std::find(settings_.Collections.begin(), settings_.Collections.end(), value) ==
                    settings_.Collections.end())
                    settings_.Collections.push_back(value);
                settings_.Save(dataDirectory_);
                Reload();
                co_return;
            }
            if (name == L"RenameCollection_Click" || name == L"RemoveCollection_Click")
            {
                auto item = Control<ListView>(L"CollectionList").SelectedItem();
                if (!item)
                    co_return;
                auto old = to_string(unbox_value<hstring>(item));
                std::string next;
                if (name == L"RenameCollection_Click")
                {
                    auto text = co_await Prompt(L"重命名分类", L"人物卡关联会一起更新。", to_hstring(old));
                    if (text.empty())
                        co_return;
                    next = Trim(to_string(text));
                    if (next.empty())
                        co_return;
                }
                else if (!(co_await Confirm(L"删除虚拟分类",
                                            to_hstring("删除分类“" + old + "”？人物卡文件、收藏和标签都会保留。"))))
                    co_return;
                std::vector<std::string> ids;
                for (auto const &card : cards_)
                    if (card.Collection == old)
                        ids.push_back(card.Id);
                repository_->UpdateMetadata(ids,
                                            [&](auto &card)
                                            {
                                                card.Collection = next;
                                            });
                std::erase(settings_.Collections, old);
                if (!next.empty() && std::find(settings_.Collections.begin(), settings_.Collections.end(), next) ==
                                         settings_.Collections.end())
                    settings_.Collections.push_back(next);
                settings_.Save(dataDirectory_);
                if (collection_ == old)
                    collection_ = next;
                Reload();
                co_return;
            }
            auto cards = Selected();
            if (preview_ && (name == L"EditCharacter_Click" || name == L"ExportModel_Click"))
                cards = {preview_->Card()};
            if (cards.empty())
                co_return;
            auto ids = SelectedIds();
            if (name == L"Preview_Click")
            {
                if (cards.front().Status == CardStatus::Valid &&
                    cards.front().Availability == FileAvailability::Available)
                {
                    if (!preview_)
                        preview_ = NativePreview::Create(lifetime);
                    preview_->Load(cards.front(), root_, false);
                }
                co_return;
            }
            if (name == L"EditCharacter_Click")
            {
                if (cards.front().Status == CardStatus::Valid &&
                    cards.front().Availability == FileAvailability::Available)
                    OpenEditor(cards.front());
                co_return;
            }
            if (name == L"Favorite_Click" || name == L"BatchFavorite_Click")
            {
                if (name == L"Favorite_Click")
                {
                    cards.resize(1);
                    ids.resize(1);
                }
                bool value = std::any_of(cards.begin(), cards.end(),
                                         [](auto const &card)
                                         {
                                             return !card.Favorite;
                                         });
                repository_->UpdateMetadata(ids,
                                            [&](auto &card)
                                            {
                                                card.Favorite = value;
                                            });
                Reload();
                co_return;
            }
            if (name == L"SaveDetails_Click")
            {
                auto tags = ParseTags(to_string(model_->String(L"EditTags")));
                auto notes = to_string(model_->String(L"EditNotes"));
                repository_->UpdateMetadata({cards.front().Id},
                                            [&](auto &card)
                                            {
                                                card.Tags = tags;
                                                card.Notes = notes;
                                            });
                Reload();
                Report("标签与备注已保存");
                co_return;
            }
            if (name == L"BatchTags_Click")
            {
                auto text = co_await Prompt(L"添加标签", L"用逗号分隔，已有标签会保留。");
                if (text.empty())
                    co_return;
                auto tags = ParseTags(to_string(text));
                repository_->UpdateMetadata(ids,
                                            [&](auto &card)
                                            {
                                                for (auto const &tag : tags)
                                                    if (std::find(card.Tags.begin(), card.Tags.end(), tag) ==
                                                        card.Tags.end())
                                                        card.Tags.push_back(tag);
                                            });
                Reload();
                co_return;
            }
            if (name == L"AssignCollection_Click")
            {
                MenuFlyout menu;
                std::weak_ptr<NativeWindow> weak = shared_from_this();
                auto add = [&](hstring label, std::string value)
                {
                    MenuFlyoutItem item;
                    item.Text(label);
                    item.Click(
                        [weak, ids, value](auto &&, auto &&)
                        {
                            if (auto self = weak.lock())
                                if (!self->busy_ && !self->closing_)
                                    try
                                    {
                                        self->repository_->UpdateMetadata(ids,
                                                                          [&](auto &card)
                                                                          {
                                                                              card.Collection = value;
                                                                          });
                                        self->Reload();
                                        self->Report(value.empty() ? "已移出分类" : "已加入分类：" + value);
                                    }
                                    catch (std::exception const &e)
                                    {
                                        self->Report(e.what());
                                    }
                        });
                    menu.Items().Append(item);
                };
                add(L"移出虚拟分类", {});
                std::set<std::string> collections(settings_.Collections.begin(), settings_.Collections.end());
                for (auto const &card : cards_)
                    if (!card.Collection.empty())
                        collections.insert(card.Collection);
                for (auto const &value : collections)
                    add(to_hstring(value), value);
                menu.Items().Append(MenuFlyoutSeparator{});
                MenuFlyoutItem create;
                create.Text(L"新建分类并加入…");
                create.Click(
                    [weak](auto &&, auto &&)
                    {
                        if (auto self = weak.lock())
                            self->Action(L"AssignNewCollection_Click", nullptr);
                    });
                menu.Items().Append(create);
                menu.ShowAt(sender.try_as<FrameworkElement>() ? sender.as<FrameworkElement>()
                                                              : Control<GridView>(L"CardList"));
                co_return;
            }
            if (name == L"AssignNewCollection_Click")
            {
                auto text = co_await Prompt(L"新建分类", L"虚拟分类不会移动原始文件。");
                if (text.empty())
                    co_return;
                auto value = Trim(to_string(text));
                if (value.empty())
                    co_return;
                repository_->UpdateMetadata(ids,
                                            [&](auto &card)
                                            {
                                                card.Collection = value;
                                            });
                if (!value.empty() && std::find(settings_.Collections.begin(), settings_.Collections.end(), value) ==
                                          settings_.Collections.end())
                    settings_.Collections.push_back(value);
                settings_.Save(dataDirectory_);
                Reload();
                co_return;
            }
            if (name == L"ExportModel_Click")
            {
                std::vector<ModelExportSource> sources;
                for (auto const &card : cards)
                    sources.push_back({card, {}});
                ExportModels(std::move(sources));
                co_return;
            }
            if (name == L"Export_Click")
            {
                ExportCards(cards);
                co_return;
            }
            if (name == L"ExportPng_Click")
            {
                auto folder = co_await PickFolder(L"导出原始人物卡");
                if (folder.empty())
                    co_return;
                Work("导出原始 PNG",
                     [this, cards, folder](auto stop, auto progress)
                     {
                         return Results(files_->Export(cards, fs::path(folder.c_str()), progress, stop));
                     });
                co_return;
            }
            if (name == L"Move_Click")
            {
                if (mode_ == "trash")
                    co_return;
                auto folder = co_await PickFolder(L"将选中的人物卡移动到文件夹");
                if (folder.empty())
                    co_return;
                Work("移动人物卡",
                     [this, cards, folder](auto stop, auto)
                     {
                         for (auto const &card : cards)
                         {
                             CheckCancelled(stop);
                             files_->Move(card, fs::path(folder.c_str()), stop);
                         }
                         return "人物卡已移动";
                     });
                co_return;
            }
            if (name == L"Rename_Click")
            {
                if (cards.size() != 1 || mode_ == "trash")
                    co_return;
                auto text = co_await Prompt(L"重命名人物卡", L"仅修改文件名，卡片内容保持完整。",
                                            to_hstring(cards.front().FileName()));
                if (text.empty())
                    co_return;
                Work("重命名人物卡",
                     [this, card = cards.front(), text](auto stop, auto)
                     {
                         files_->Rename(card, to_string(text), stop);
                         return "人物卡已重命名";
                     });
                co_return;
            }
            if (name == L"Quarantine_Click")
            {
                if (mode_ == "trash" || preview_ || editor_ || dialogOpen_)
                    co_return;
                if (!(co_await Confirm(L"移入可恢复隔离区", to_hstring("将选中的 " + std::to_string(cards.size()) +
                                                                       " 项移入隔离区？之后可在可恢复隔离区恢复。"))))
                    co_return;
                if (closing_ || preview_ || editor_)
                    co_return;
                Work("隔离人物卡",
                     [this, cards](auto stop, auto)
                     {
                         for (auto const &card : cards)
                         {
                             CheckCancelled(stop);
                             files_->Quarantine(card, Path(settings_.GamePath), stop);
                         }
                         return "人物卡已移入可恢复隔离区";
                     });
                co_return;
            }
            if (name == L"Restore_Click")
            {
                if (mode_ != "trash")
                    co_return;
                Work("恢复人物卡",
                     [this, cards](auto stop, auto)
                     {
                         for (auto const &card : cards)
                         {
                             CheckCancelled(stop);
                             files_->Restore(card, stop);
                         }
                         return "人物卡已恢复";
                     });
                co_return;
            }
            if (name == L"Delete_Click")
            {
                if (preview_ || editor_ || dialogOpen_)
                    co_return;
                std::string message = "将永久删除以下 " + std::to_string(cards.size()) +
                                      " 个原始文件及管理记录。不经过回收站，无法恢复。\n\n";
                std::vector<CardDeleteRequest> requests;
                for (auto const &card : cards)
                {
                    message += card.FileName() + "\n" + card.Path + "\n\n";
                    requests.push_back(CardDeleteRequest::FromCard(card));
                }
                if (!(co_await Confirm(L"永久删除人物卡", to_hstring(message), true)))
                    co_return;
                if (closing_ || preview_ || editor_)
                    co_return;
                Work("永久删除人物卡",
                     [this, requests](auto stop, auto progress)
                     {
                         return Results(files_->Delete(requests, progress, stop));
                     });
                co_return;
            }
            if (name == L"Reveal_Click")
            {
                Reveal(Path(cards.front().Path));
                co_return;
            }
            if (name == L"More_Click")
            {
                MenuFlyout menu;
                auto add = [&](wchar_t const *label, wchar_t const *action)
                {
                    MenuFlyoutItem item;
                    item.Text(label);
                    if (std::wstring_view(action) == L"Delete_Click")
                        item.Foreground(
                            Application::Current().Resources().Lookup(box_value(L"DangerBrush")).as<Media::Brush>());
                    std::weak_ptr<NativeWindow> weak = shared_from_this();
                    item.Click(
                        [weak, action](auto const &sender, auto &&)
                        {
                            if (auto self = weak.lock())
                                self->Action(action, sender);
                        });
                    menu.Items().Append(item);
                };
                add(L"仅导出原始 PNG…", L"ExportPng_Click");
                add(L"导出 3D 模型…", L"ExportModel_Click");
                if (mode_ == "trash")
                    add(L"恢复到原目录", L"Restore_Click");
                else
                {
                    add(L"移动到文件夹…", L"Move_Click");
                    if (cards.size() == 1)
                        add(L"重命名…", L"Rename_Click");
                    add(L"移入可恢复隔离区…", L"Quarantine_Click");
                }
                add(L"在资源管理器中显示", L"Reveal_Click");
                menu.Items().Append(MenuFlyoutSeparator{});
                add(L"永久删除…", L"Delete_Click");
                menu.ShowAt(sender.try_as<FrameworkElement>() ? sender.as<FrameworkElement>()
                                                              : Control<GridView>(L"CardList"));
                co_return;
            }
        }
        catch (hresult_error const &e)
        {
            Report("操作未完成：" + to_string(e.message()));
        }
        catch (std::exception const &e)
        {
            Report(std::string("操作未完成：") + e.what());
        }
    }

    fire_and_forget NativeWindow::Settings()
    {
        auto lifetime = shared_from_this();
        if (dialogOpen_ || librarySetupPending_)
            co_return;
        try
        {
            auto view = LoadView(L"SettingsView");
            view.Width(std::min(850.0, static_cast<double>(root_.XamlRoot().Size().Width) - 160));
            view.MaxHeight(std::min(650.0, static_cast<double>(root_.XamlRoot().Size().Height) - 200));
            auto find = [&]<typename T>(wchar_t const *name)
            {
                return view.FindName(name).as<T>();
            };
            find.operator()<TextBox>(L"GamePathBox").Text(to_hstring(settings_.GamePath));
            std::error_code spaceError;
            auto space = fs::space(Path(settings_.GamePath), spaceError);
            auto summary =
                spaceError ? "尚未连接资源库" : "可用空间 " + std::to_string(space.available / 1073741824) + " GiB";
            if (!settings_.MigrationSource.empty())
                summary += " · 迁移来源 " + settings_.MigrationSource + "，重连后刷新继续";
            auto pending = ResourceContext::PendingSummary(*repository_);
            if (!pending.empty())
                summary += " · " + pending;
            find.operator()<TextBlock>(L"LibraryCapacity").Text(to_hstring(summary));
            find.operator()<TextBox>(L"BlenderPathBox").Text(to_hstring(settings_.BlenderPath));
            find.operator()<TextBox>(L"UnrealPathBox").Text(to_hstring(settings_.UnrealEditorPath));
            find.operator()<CheckBox>(L"RecursiveBox").IsChecked(settings_.RecursiveCardSearch);
            find.operator()<TextBlock>(L"DataPathText").Text(dataDirectory_.wstring());
            find.operator()<TextBlock>(L"CachePathText").Text((dataDirectory_ / L"NativeCpp").wstring());
            find.operator()<RadioButton>(settings_.Theme == "Dark"    ? L"DarkTheme"
                                         : settings_.Theme == "Light" ? L"LightTheme"
                                                                      : L"SystemTheme")
                .IsChecked(true);
            auto roots = single_threaded_observable_vector<Object>();
            for (auto const &root : settings_.ExtraRoots)
                roots.Append(box_value(to_hstring(root)));
            auto rootsList = find.operator()<ListView>(L"RootsList");
            rootsList.ItemsSource(roots);
            auto weakSettings = make_weak(view);
            auto updateRoots = [weakSettings]
            {
                if (auto view = weakSettings.get())
                {
                    auto list = view.FindName(L"RootsList").as<ListView>();
                    auto count = list.Items().Size();
                    list.Height(count ? 124 : 64);
                    view.FindName(L"EmptyRootsHint")
                        .as<UIElement>()
                        .Visibility(count ? Visibility::Collapsed : Visibility::Visible);
                    view.FindName(L"RemoveRootButton").as<Button>().IsEnabled(list.SelectedIndex() >= 0);
                }
            };
            rootsList.SelectionChanged(
                [updateRoots](auto &&, auto &&)
                {
                    updateRoots();
                });
            roots.VectorChanged(
                [updateRoots](auto &&, auto &&)
                {
                    updateRoots();
                });
            updateRoots();
            auto weakView = make_weak(view);
            auto nav = find.operator()<ListView>(L"SettingsNavigation");
            auto change = [weakView](auto const &sender, auto const &)
            {
                auto view = weakView.get();
                if (!view)
                    return;
                auto item = sender.template as<ListView>().SelectedItem().template try_as<ListViewItem>();
                if (!item)
                    return;
                auto section = unbox_value<hstring>(item.Tag());
                view.FindName(L"UpdatePage")
                    .as<UIElement>()
                    .Visibility(section == L"update" ? Visibility::Visible : Visibility::Collapsed);
                view.FindName(L"LibraryPage")
                    .as<UIElement>()
                    .Visibility(section == L"library" ? Visibility::Visible : Visibility::Collapsed);
                view.FindName(L"AppearancePage")
                    .as<UIElement>()
                    .Visibility(section == L"appearance" ? Visibility::Visible : Visibility::Collapsed);
                view.FindName(L"ModelExportPage")
                    .as<UIElement>()
                    .Visibility(section == L"model-export" ? Visibility::Visible : Visibility::Collapsed);
                view.FindName(L"DataPage")
                    .as<UIElement>()
                    .Visibility(section == L"data" ? Visibility::Visible : Visibility::Collapsed);
                view.FindName(L"SectionTitle")
                    .as<TextBlock>()
                    .Text(section == L"update"         ? L"程序更新"
                          : section == L"library"      ? L"资源库"
                          : section == L"appearance"   ? L"外观主题"
                          : section == L"model-export" ? L"模型导出"
                                                       : L"数据与维护");
                view.FindName(L"SectionDescription")
                    .as<TextBlock>()
                    .Text(section == L"update"         ? L"从 GitHub 获取正式版本，确认后下载与安装。"
                          : section == L"library"      ? L"管理独立资源库与人物卡检索范围。"
                          : section == L"appearance"   ? L"让工作空间适应你的使用习惯。"
                          : section == L"model-export" ? L"配置生成原生模型所需的本机软件。"
                                                       : L"管理本地数据、数据库备份与预览缓存。");
            };
            nav.SelectionChanged(change);
            nav.SelectedIndex(updateRelease_ ? 4 : 0);
            for (auto const &event : UiEvents)
                if (event.View == L"SettingsView" && event.Event == L"Click")
                    if (auto button = view.FindName(hstring(event.Name)).try_as<Button>())
                    {
                        auto handler = std::wstring(event.Handler);
                        button.Click(
                            [this, weakView, roots, handler](auto &&, auto &&) -> fire_and_forget
                            {
                                auto lifetime = shared_from_this();
                                auto view = weakView.get();
                                if (!view)
                                    co_return;
                                try
                                {
                                    if (handler == L"BrowseGame_Click" || handler == L"AddRoot_Click")
                                    {
                                        auto path = co_await PickFolder(
                                            handler == L"BrowseGame_Click" ? L"选择独立资源库" : L"选择人物卡目录");
                                        if (!path.empty())
                                        {
                                            if (handler == L"BrowseGame_Click")
                                                view.FindName(L"GamePathBox").as<TextBox>().Text(path);
                                            else
                                            {
                                                bool exists = false;
                                                for (auto const &value : roots)
                                                    if (SamePath(Path(to_string(unbox_value<hstring>(value))),
                                                                 fs::path(path.c_str())))
                                                        exists = true;
                                                if (!exists)
                                                    roots.Append(box_value(path));
                                            }
                                        }
                                    }
                                    else if (handler == L"RemoveRoot_Click")
                                    {
                                        auto list = view.FindName(L"RootsList").as<ListView>();
                                        if (list.SelectedIndex() >= 0)
                                            roots.RemoveAt(list.SelectedIndex());
                                    }
                                    else if (handler == L"BrowseBlender_Click" || handler == L"BrowseUnreal_Click")
                                    {
                                        winrt::Windows::Storage::Pickers::FileOpenPicker picker;
                                        picker.FileTypeFilter().Append(L".exe");
                                        check_hresult(picker.as<IInitializeWithWindow>()->Initialize(Handle()));
                                        auto file = co_await picker.PickSingleFileAsync();
                                        if (file)
                                            view.FindName(handler == L"BrowseBlender_Click" ? L"BlenderPathBox"
                                                                                            : L"UnrealPathBox")
                                                .as<TextBox>()
                                                .Text(file.Path());
                                    }
                                    else if (handler == L"Backup_Click")
                                    {
                                        winrt::Windows::Storage::Pickers::FileSavePicker picker;
                                        picker.SuggestedFileName(L"HS2Manager-library.db");
                                        picker.FileTypeChoices().Insert(L"SQLite 数据库",
                                                                        single_threaded_vector<hstring>({L".db"}));
                                        check_hresult(picker.as<IInitializeWithWindow>()->Initialize(Handle()));
                                        auto file = co_await picker.PickSaveFileAsync();
                                        if (file)
                                        {
                                            repository_->Backup(fs::path(file.Path().c_str()));
                                            auto bar = view.FindName(L"ResultBar").as<InfoBar>();
                                            bar.Message(L"管理数据库已备份。");
                                            bar.Severity(InfoBarSeverity::Success);
                                            bar.IsOpen(true);
                                        }
                                    }
                                    else if (handler == L"Logs_Click")
                                    {
                                        auto path = dataDirectory_ / L"Logs";
                                        fs::create_directories(path);
                                        ShellExecuteW(Handle(), L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                                    }
                                }
                                catch (std::exception const &e)
                                {
                                    auto bar = view.FindName(L"ResultBar").as<InfoBar>();
                                    bar.Severity(InfoBarSeverity::Error);
                                    bar.Message(to_hstring(e.what()));
                                    bar.IsOpen(true);
                                }
                                catch (hresult_error const &e)
                                {
                                    auto bar = view.FindName(L"ResultBar").as<InfoBar>();
                                    bar.Severity(InfoBarSeverity::Error);
                                    bar.Message(e.message());
                                    bar.IsOpen(true);
                                }
                            });
                    }
            ContentDialog dialog;
            dialog.Resources().Insert(box_value(L"ContentDialogMaxWidth"), box_value(1000.0));
            dialog.XamlRoot(root_.XamlRoot());
            dialog.RequestedTheme(root_.RequestedTheme());
            dialog.Title(box_value(L"设置与连接"));
            dialog.Content(view);
            BindUpdates(view, dialog);
            dialog.PrimaryButtonText(L"保存");
            dialog.CloseButtonText(L"取消");
            dialog.DefaultButton(ContentDialogButton::Primary);
            dialog.PrimaryButtonClick(
                [this, view, roots](auto const &, ContentDialogButtonClickEventArgs const &args)
                {
                    try
                    {
                        auto next = settings_;
                        auto path = Trim(to_string(view.FindName(L"GamePathBox").as<TextBox>().Text()));
                        if (path.empty() || !Path(path).is_absolute())
                            throw std::runtime_error("请选择独立资源库的完整路径。");
                        next.GamePath = Utf8(Path(path).lexically_normal());
                        if (!SamePath(Path(next.GamePath), Path(settings_.GamePath)))
                        {
                            if (next.MigrationSource.empty() && ResourceContext::Initialized(Path(settings_.GamePath)) &&
                                !ResourceContext::InsideInstallation(Path(settings_.GamePath)))
                                next.MigrationSource = settings_.GamePath;
                            ResourceContext::Resolve(next, dataDirectory_, ExecutableDirectory())
                                .Initialize(dataDirectory_, Path(next.MigrationSource));
                        }
                        next.ExtraRoots.clear();
                        for (auto const &value : roots)
                        {
                            auto root = fs::absolute(Path(to_string(unbox_value<hstring>(value))));
                            if (ResourceContext::InsideInstallation(root))
                                throw std::runtime_error("请从额外人物目录移除游戏安装路径：" + Utf8(root));
                            next.ExtraRoots.push_back(Utf8(root));
                        }
                        next.AutoCheckUpdates =
                            unbox_value_or<bool>(view.FindName(L"AutoUpdateBox").as<CheckBox>().IsChecked(), true);
                        next.RecursiveCardSearch =
                            unbox_value_or<bool>(view.FindName(L"RecursiveBox").as<CheckBox>().IsChecked(), false);
                        next.BlenderPath = Trim(to_string(view.FindName(L"BlenderPathBox").as<TextBox>().Text()));
                        next.UnrealEditorPath = Trim(to_string(view.FindName(L"UnrealPathBox").as<TextBox>().Text()));
                        next.Theme =
                            unbox_value_or<bool>(view.FindName(L"DarkTheme").as<RadioButton>().IsChecked(), false)
                                ? "Dark"
                            : unbox_value_or<bool>(view.FindName(L"LightTheme").as<RadioButton>().IsChecked(), false)
                                ? "Light"
                                : "System";
                        next.Save(dataDirectory_);
                        settings_ = std::move(next);
                    }
                    catch (std::exception const &e)
                    {
                        args.Cancel(true);
                        auto bar = view.FindName(L"ResultBar").as<InfoBar>();
                        bar.Severity(InfoBarSeverity::Error);
                        bar.Message(to_hstring(e.what()));
                        bar.IsOpen(true);
                        view.FindName(L"SettingsNavigation").as<ListView>().SelectedIndex(0);
                        view.FindName(L"GamePathBox").as<TextBox>().Focus(FocusState::Programmatic);
                    }
                });
            dialogOpen_ = true;
            auto result = co_await dialog.ShowAsync();
            dialogOpen_ = false;
            updateView_ = {};
            if (installRequested_)
            {
                RequestClose();
                co_return;
            }
            if (result == ContentDialogResult::Primary)
            {
                files_ = std::make_unique<CardFileService>(*repository_, Path(settings_.GamePath));
                ApplyTheme();
                Reload();
                StartLibraryScan();
            }
        }
        catch (hresult_error const &e)
        {
            dialogOpen_ = false;
            Report(to_string(e.message()));
        }
        catch (std::exception const &e)
        {
            dialogOpen_ = false;
            Report(e.what());
        }
    }
} // 命名空间 hs2::ui
