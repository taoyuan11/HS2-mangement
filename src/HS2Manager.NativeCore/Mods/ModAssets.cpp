#include "Preview/PreviewResourceContext.h"
#include "Mods/ModAssets.h"
#include "Editing/ClothingPattern.h"
#include "Archive/ZipArchive.h"
#include <Windows.h>
#include <algorithm>
#include <charconv>
#include <cctype>
#include <set>
#include <unordered_set>

namespace hs2
{
    namespace
    {
        std::string Lower(std::string value)
        {
            std::transform(value.begin(), value.end(), value.begin(),
                           [](unsigned char c)
                           {
                               return char(std::tolower(c));
                           });
            return value;
        }

        std::string Normal(std::string value)
        {
            std::replace(value.begin(), value.end(), '\\', '/');
            return Lower(std::move(value));
        }

        std::optional<int> Number(std::string_view value)
        {
            int n = 0;
            auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), n);
            if (error != std::errc{} || end != value.data() + value.size())
                return {};
            return n;
        }

        std::string Trim(std::string value)
        {
            auto first = value.find_first_not_of(" \t\r\n"), last = value.find_last_not_of(" \t\r\n");
            return first == value.npos ? std::string{} : value.substr(first, last - first + 1);
        }

        // 匹配 StreamReader 的 BOM 检测与替换回退规则，使显示名称包含旧编码字节的 MOD 清单行仍可读取。
        std::vector<uint8_t> CsvUtf8(std::span<const uint8_t> data)
        {
            if (data.empty())
                return {};
            std::wstring text;
            bool utf32 = data.size() >= 4 && ((data[0] == 0xff && data[1] == 0xfe && data[2] == 0 && data[3] == 0) ||
                                              (data[0] == 0 && data[1] == 0 && data[2] == 0xfe && data[3] == 0xff));
            bool utf16 =
                data.size() >= 2 && ((data[0] == 0xff && data[1] == 0xfe) || (data[0] == 0xfe && data[1] == 0xff));
            if (utf32)
            {
                bool big = data[0] == 0;
                for (size_t i = 4; i < data.size(); i += 4)
                {
                    uint32_t cp = 0xfffd;
                    if (data.size() - i >= 4)
                    {
                        cp = 0;
                        for (int b = 0; b < 4; ++b)
                            cp |= uint32_t(data[i + b]) << (big ? (3 - b) * 8 : b * 8);
                        if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
                            cp = 0xfffd;
                    }
                    if (cp <= 0xffff)
                        text.push_back(static_cast<wchar_t>(cp));
                    else
                    {
                        cp -= 0x10000;
                        text.push_back(static_cast<wchar_t>(0xd800 + (cp >> 10)));
                        text.push_back(static_cast<wchar_t>(0xdc00 + (cp & 1023)));
                    }
                }
            }
            else if (utf16)
            {
                bool big = data[0] == 0xfe;
                for (size_t i = 2; i < data.size(); i += 2)
                    text.push_back(i + 1 < data.size() ? static_cast<wchar_t>(big ? (data[i] << 8) | data[i + 1]
                                                                                  : data[i] | (data[i + 1] << 8))
                                                       : L'\ufffd');
            }
            else
            {
                int size = MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char *>(data.data()),
                                               static_cast<int>(data.size()), nullptr, 0);
                if (size <= 0)
                    throw std::runtime_error("MOD CSV text cannot be decoded.");
                text.resize(size);
                MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char *>(data.data()),
                                    static_cast<int>(data.size()), text.data(), size);
            }
            if (text.empty())
                return {};
            int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr,
                                           nullptr);
            if (size <= 0)
                throw std::runtime_error("MOD CSV text cannot be encoded.");
            std::vector<uint8_t> result(size);
            WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                reinterpret_cast<char *>(result.data()), size, nullptr, nullptr);
            return result;
        }

        std::vector<std::vector<std::string>> Csv(std::span<const uint8_t> data)
        {
            auto decoded = CsvUtf8(data);
            data = decoded;
            std::vector<std::vector<std::string>> rows;
            std::vector<std::string> row;
            std::string cell;
            bool quote = false, started = false;
            size_t i = data.size() >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf ? 3 : 0;
            for (; i < data.size(); ++i)
            {
                char c = static_cast<char>(data[i]);
                if (c == '"')
                {
                    if (quote && i + 1 < data.size() && data[i + 1] == '"')
                    {
                        cell += '"';
                        ++i;
                    }
                    else if (!started || quote)
                    {
                        quote = !quote;
                        started = true;
                    }
                    else
                        cell += c;
                }
                else if (!quote && (c == ',' || c == '\n' || c == '\r'))
                {
                    if (row.size() >= 4096)
                        throw std::runtime_error("MOD list exceeds column limit.");
                    row.push_back(Trim(std::move(cell)));
                    cell.clear();
                    started = false;
                    if (c != ',')
                    {
                        if (c == '\r' && i + 1 < data.size() && data[i + 1] == '\n')
                            ++i;
                        if (row.size() != 1 || !row[0].empty())
                            rows.push_back(std::move(row));
                        row.clear();
                        if (rows.size() > 100010)
                            throw std::runtime_error("MOD list exceeds row limit.");
                    }
                }
                else
                {
                    cell += c;
                    if (c != ' ' && c != '\t')
                        started = true;
                }
            }
            if (quote)
                throw std::runtime_error("Unterminated MOD CSV quoted field.");
            if (!cell.empty() || !row.empty())
            {
                row.push_back(Trim(std::move(cell)));
                rows.push_back(std::move(row));
            }
            return rows;
        }

    }

    std::string AtlasPng(std::string_view bundle, std::string_view texture)
    {
        if (texture.empty() || texture == "0" || texture == "-" || texture == "." || texture == ".." ||
            texture.find_first_of("/\\:") != texture.npos || texture.find('\0') != texture.npos)
            return {};
        auto path = Normal(std::string(bundle));
        if (!path.ends_with(".unity3d") || path.starts_with('/') || path.find(':') != path.npos ||
            ("/" + path).find("/../") != path.npos)
            return {};
        return path.substr(0, path.size() - 8) + "/" + Lower(std::string(texture)) + ".png";
    }

    bool CharacterModList(std::string name)
    {
        name = Normal(std::move(name));
        return name.starts_with("abdata/list/characustom/") && name.ends_with(".csv");
    }

    std::vector<ModAssetRow> ReadModAssetRows(const ModFileInfo &mod, std::stop_token token)
    {
        std::vector<ModAssetRow> result;
        ZipArchive zip(Path(mod.Path));
        for (auto &file : zip.Entries())
        {
            if (!CharacterModList(file.Name))
                continue;
            CheckCancelled(token);
            auto rows = Csv(zip.Read(file, 8 * 1024 * 1024));
            if (rows.empty() || rows.front().empty())
                continue;
            auto category = Number(rows.front()[0]);
            if (!category)
                continue;
            size_t header = 1;
            while (header < rows.size() && header <= 8 && (rows[header].empty() || Lower(rows[header][0]) != "id"))
                ++header;
            if (header >= rows.size() || header > 8)
                continue;
            for (size_t i = header + 1; i < rows.size(); ++i)
            {
                CheckCancelled(token);
                auto id = rows[i].empty() ? std::optional<int>{} : Number(rows[i][0]);
                if (!id)
                    continue;
                ModAssetRow e;
                e.Category = *category;
                e.Slot = *id;
                for (size_t k = 0; k < std::min(rows[header].size(), rows[i].size()); ++k)
                    if (!rows[header][k].empty())
                        e.Fields[rows[header][k]] = rows[i][k];
                result.push_back(std::move(e));
            }
        }
        return result;
    }

    std::string ModAssetRow::Get(const std::string &name) const
    {
        auto i = Fields.find(name);
        return i == Fields.end() || i->second == "0" ? std::string() : i->second;
    }

    ModMatch MatchModReference(const ModReference &reference, std::span<const ModFileInfo> selected, bool migrate,
                               const HasModRow &hasRow, std::stop_token token)
    {
        std::set<std::tuple<std::string, int, int>> visited;
        auto resolve = [&](auto &&self, const ModReference &ref, int depth) -> ModMatch
        {
            CheckCancelled(token);
            auto guid = Lower(ref.Guid);
            if (depth >= 16 || !visited.emplace(guid, ref.Category, ref.Slot).second)
                return {};
            ModMatch partial;
            if (migrate)
                for (bool all : {false, true})
                    for (auto &mod : selected)
                        for (auto &rule : mod.Migrations)
                        {
                            if (rule.Kind.ends_with("All") != all || Lower(rule.OldGuid) != guid ||
                                (!all && (rule.OldSlot != ref.Slot ||
                                         NativeModCategories::Parse(rule.Category) != ref.Category)))
                                continue;
                            if (rule.Kind == "Strip" || rule.Kind == "StripAll")
                                return {true, {&mod}, {}};
                            if (rule.Kind != "Migrate" && rule.Kind != "MigrateAll")
                                continue;
                            auto child = self(self, {rule.NewGuid, all ? ref.Slot : rule.NewSlot, ref.Category,
                                                     ref.Property}, depth + 1);
                            // 目标暂缺时仍保留迁移所经清单，用户只需补齐末端的包。循环和深度截止例外。
                            if (child.Mods.empty() && !child.Reference)
                                continue;
                            if (child.Mods.empty())
                                child.MissingTarget = true;
                            if (std::find(child.Mods.begin(), child.Mods.end(), &mod) == child.Mods.end())
                                child.Mods.insert(child.Mods.begin(), &mod);
                            if (child.Found)
                                return child;
                            if (partial.Mods.empty())
                                partial = std::move(child);
                        }
            for (auto &mod : selected)
                if (Lower(mod.Guid) == guid)
                    return {hasRow(mod, ref), {&mod}, ref};
            if (partial.Mods.empty())
                partial.Reference = ref;
            return partial;
        };
        return resolve(resolve, reference, 0);
    }

    namespace
    {
        constexpr std::string_view States[] = {"unchecked", "missingMod", "missingEntry", "missingBundle",
                                               "missingModel", "incompleteMaterial", "unsupported", "unsupportedPlugin",
                                               "available", "loaded", "builtin", "unmatched", "decoded"};
        constexpr std::string_view Displays[] = {"pending", "original", "substitute", "notShown", "hidden", "covered",
                                                "applied", "partial", "inactive", "preserved", "named", "manual"};
        constexpr std::string_view Origins[] = {"unspecified", "reference", "savedName", "manual"};
        constexpr const char *StateText[] = {"尚未核实", "未找到 MOD", "缺少清单项", "缺少资源包",
                                             "缺少模型", "材质或贴图不完整", "暂不支持该格式", "扩展参数暂未适配",
                                             "资源包可用，待装配", "已加载", "独立基础素材", "未匹配模型", "已读取卡内参数"};
        constexpr const char *DisplayText[] = {"", "原始资源", "独立替代", "未显示", "手动隐藏", "按穿戴规则隐藏",
                                               "已应用", "部分应用", "未启用", "按原卡保留", "按名匹配", "手动指定"};
        void AppendUnique(std::vector<std::string> &values, const std::string &name)
        {
            if (!name.empty() && name != "0" && std::find(values.begin(), values.end(), name) == values.end())
                values.push_back(name);
        }
    }

    ResourceResolution ResourceResolution::For(const ModReference &ref)
    {
        ResourceResolution result;
        result.Original = ref;
        if (!ref.Guid.empty())
            result.Origin = ResourceOrigin::Reference;
        if (ref.Category >= 300 && ref.Category <= 303)
        {
            result.Role = "hair";
            result.Slot = ref.Category - 300;
        }
        else if ((ref.Category >= 140 && ref.Category <= 147) || (ref.Category >= 240 && ref.Category <= 247))
        {
            result.Role = "clothes";
            result.Slot = ref.Category % 100 - 40;
        }
        else if (ref.Category >= 351 && ref.Category <= 363)
        {
            result.Role = "accessory";
            constexpr std::string_view prefix = "outfit.accessory";
            if (ref.Property.starts_with(prefix))
            {
                auto digits = std::string_view(ref.Property).substr(prefix.size());
                result.Slot = Number(digits.substr(0, digits.find('.'))).value_or(-1);
            }
        }
        else if (ref.Category == 110 || ref.Category == 210)
            result.Role = "head";
        else
        {
            result.Role = "texture";
            if (ref.Category == 348)
                if (auto pattern = ClothingPattern::Parse(ref.Property))
                    result.Slot = pattern->Slot;
        }
        return result;
    }

    AccessoryLookup::AccessoryLookup(const AccessoryHint &hint, const ModIndex *index)
    {
        Record = ResourceResolution::For({"", 99999999, hint.Category,
            "outfit.accessory" + std::to_string(hint.Slot) + ".ChaFileAccessory.PartsInfo.id"});
        if (hint.Name.size() <= 1024 && hint.Name != "Empty")
            Record.SavedName = hint.Name;
        if (index)
        {
            auto choice = index->AccessoryChoices.find(hint.Slot);
            if (choice != index->AccessoryChoices.end() && choice->second.Category == hint.Category)
            {
                choice_ = choice->second;
                Record.Origin = ResourceOrigin::Manual;
                Record.Source = "MOD · 手动指定";
            }
        }
    }

    bool AccessoryLookup::Consider(int category, int id, std::string_view name, std::string_view guid, size_t rank)
    {
        if (!rank || rank < rank_ || guid.empty() || id < 0 || id == 99999999 || category != Record.Original.Category)
            return false;
        // 指定目标失效时保留诊断，不能悄悄回退到另一份同名素材。
        if (choice_ ? (choice_->Id != id || choice_->Guid != guid)
                    : (Record.SavedName.empty() || name != Record.SavedName))
            return false;
        if (rank == rank_)
        {
            if (Record.ResolvedId != id || Record.ResolvedGuid != guid)
                ambiguous_ = true;
            return false;
        }
        rank_ = rank;
        ambiguous_ = false;
        Record.ResolvedGuid = guid;
        Record.ResolvedId = id;
        return true;
    }

    bool AccessoryLookup::Finish()
    {
        if (!rank_ || ambiguous_)
        {
            Record.ResolvedGuid.clear();
            Record.ResolvedId = -1;
            Record.Fail(ResourceState::Unmatched, choice_
                ? "此卡指定的配饰不可用，请补充对应的 MOD 或撤销指定。"
                : Record.SavedName.empty()
                ? "原卡只有占位编号，没有有效的配饰 GUID 或保存名称。"
                : ambiguous_ ? "该层有多个同类同名配饰，无法唯一确定原件。"
                             : "原卡没有配饰 GUID，本角色包内找不到同类同名清单项。");
            return false;
        }
        if (!choice_)
        {
            Record.Origin = ResourceOrigin::SavedName;
            Record.Source = "MOD · 卡内名称";
        }
        Record.Reason = choice_ ? "原卡没有 GUID，已使用此卡手动指定的配饰。"
                                : "原卡没有 GUID，按角色包内的类别和保存名称唯一匹配。";
        Record.State = ResourceState::Available;
        return true;
    }

    void ResourceResolution::Identify(const ModFileInfo &mod)
    {
        ResolvedGuid = mod.Guid;
        ModName = mod.Name;
        Version = mod.Version;
        Archive = mod.Path;
    }

    void ResourceResolution::DeclareTexture(const std::string &name)
    {
        if (name != "-")
            AppendUnique(DeclaredTextures, name);
    }

    void ResourceResolution::FallbackTexture(const std::string &description)
    {
        AppendUnique(FallbackTextures, description);
    }

    void ResourceResolution::Texture(const std::string &name)
    {
        AppendUnique(Textures, name);
    }

    void ResourceResolution::Material(const std::string &name)
    {
        AppendUnique(Materials, name);
    }

    void ResourceResolution::Fail(ResourceState state, std::string reason)
    {
        // 同一服装的不同材质可能分别缺少底图、光泽和法线。避免后一个问题覆盖前一条。
        if (state == ResourceState::IncompleteMaterial && state == State && !Reason.empty())
        {
            if (Reason.size() < 4096 && !reason.empty() && Reason.find(reason) == std::string::npos)
                Reason += "\n" + reason;
            return;
        }
        State = state;
        Reason = std::move(reason);
    }

    bool ResourceResolution::Missing() const
    {
        return State == ResourceState::MissingMod || State == ResourceState::MissingEntry ||
               State == ResourceState::MissingBundle || State == ResourceState::MissingModel ||
               State == ResourceState::IncompleteMaterial || State == ResourceState::Unmatched;
    }

    std::string ResourceResolution::Label() const
    {
        std::string value = StateText[static_cast<size_t>(State)];
        if (Display != ResourceDisplay::Pending)
            value += std::string(" · ") + DisplayText[static_cast<size_t>(Display)];
        return value;
    }

    std::string ResourceResolution::Advice() const
    {
        switch (State)
        {
        case ResourceState::MissingMod:
            return "为此角色补充含对应 GUID 的配套 MOD。";
        case ResourceState::MissingEntry:
            return "检查 MOD 版本，补充包含该类别和原资源编号的清单。";
        case ResourceState::MissingBundle:
            return "补充包含对应完整路径的资源包。仅有清单无法恢复模型。";
        case ResourceState::MissingModel:
            return "核对模型名和版本，补充角色原配模型，或选择替代素材。";
        case ResourceState::Unmatched:
            if (Origin == ResourceOrigin::Manual)
                return "在指定配饰中重选或撤销，或补回指定的 MOD。";
            if (Original.Slot == 99999999 && Original.Guid.empty())
                return SavedName.empty() ? "请在编辑器中为该槽位重新选择配饰。"
                                         : "为此卡单独补充含该类别和名称的 MOD，或在编辑器中明确选择配饰。";
            return "核对模型名和版本，补充角色原配模型，或选择替代素材。";
        case ResourceState::IncompleteMaterial:
            return "检查配套贴图、材质及共享资源是否齐全。";
        case ResourceState::Unsupported:
            return "检查文件完整性和资源格式，尝试兼容版本。";
        case ResourceState::UnsupportedPlugin:
            return "保留原卡扩展数据。独立程序不会加载插件 DLL。";
        case ResourceState::Unchecked:
            return "更新 MOD 索引并检查扫描警告。";
        default:
            return Display == ResourceDisplay::Hidden ? "在预览的显示选项中恢复此部件。" : "";
        }
    }

    std::string ResourceResolution::Detail() const
    {
        std::string text = Label();
        auto add = [&](const std::string &label, const std::string &value)
        {
            if (!value.empty())
                text += "\n" + label + value;
        };
        add("", Original.Property);
        if (Slot >= 0)
            add("人物槽位  ", Role + " " + std::to_string(Slot + 1));
        if (Original.Category >= 0)
            add("类别 / 编号  ", std::to_string(Original.Category) + " / " + std::to_string(Original.Slot));
        add("卡内保存名称  ", SavedName);
        if (Origin == ResourceOrigin::Manual || Origin == ResourceOrigin::SavedName)
            add("", "原 PNG 没有此槽的 GUID 映射。此匹配仅在资料库中生效。");
        if (Original.Guid != ResolvedGuid)
            add("解析 GUID  ", ResolvedGuid);
        if (ResolvedId >= 0 && Original.Slot != ResolvedId)
            add("匹配编号  ", std::to_string(ResolvedId));
        add(Role == "plugin" ? "数据版本  " : "MOD  ",
            ModName + (Version.empty() ? "" : (ModName.empty() ? "" : " ") + Version));
        add("清单  ", Archive);
        add("资源包  ", Bundle);
        if (Provider != Archive)
            add("提供方  ", Provider);
        add("模型  ", Model);
        for (auto &m : Materials)
            add("材质  ", m);
        if (TextureBundle != Bundle)
            add("贴图包  ", TextureBundle);
        if (TextureProvider != Provider)
            add("贴图提供方  ", TextureProvider);
        for (auto &t : DeclaredTextures)
            add("声明贴图  ", t);
        for (auto &t : Textures)
            add("已读取贴图  ", t);
        for (auto &t : FallbackTextures)
            add("替代贴图  ", t);
        add("来源  ", Source);
        add("替代  ", Substitute);
        add("", Reason);
        add("", Advice());
        return text;
    }

    void to_json(Json &json, const ResourceResolution &r)
    {
        json = {{"guid", r.Original.Guid}, {"category", r.Original.Category}, {"id", r.Original.Slot},
                {"property", r.Original.Property}, {"role", r.Role}, {"slot", r.Slot},
                {"origin", Origins[static_cast<size_t>(r.Origin)]}, {"savedName", r.SavedName}, {"resolvedId", r.ResolvedId},
                {"resolvedGuid", r.ResolvedGuid}, {"mod", r.ModName}, {"version", r.Version}, {"archive", r.Archive},
                {"bundle", r.Bundle}, {"model", r.Model}, {"provider", r.Provider}, {"source", r.Source},
                {"textureBundle", r.TextureBundle}, {"textureProvider", r.TextureProvider},
                {"declaredTextures", r.DeclaredTextures}, {"textures", r.Textures},
                {"fallbackTextures", r.FallbackTextures}, {"materials", r.Materials},
                {"state", States[static_cast<size_t>(r.State)]}, {"display", Displays[static_cast<size_t>(r.Display)]},
                {"substitute", r.Substitute}, {"reason", r.Reason}, {"advice", r.Advice()}};
    }

    BundleProvider ChooseBundleProvider(std::string_view relative, const fs::path &owner,
                                        std::span<const fs::path> archives, const PreviewResourceContext *context,
                                        const ModIndex *source)
    {
        if (context)
            source = &context->Index;
        BundleProvider choice;
        size_t priority = 0;
        if (context)
        {
            if (auto loose = context->Loose("abdata/" + std::string(relative)))
                choice = {*loose, true};
        }
        else if (source)
        {
            auto loose = source->CardBundles.find("abdata/" + Normal(std::string(relative)));
            if (loose != source->CardBundles.end())
                choice = {loose->second, true};
        }
        if (choice.Loose)
            priority = source->Priority(choice.File);
        for (const auto &file : archives)
        {
            auto rank = source ? source->Priority(file) : size_t{};
            if (choice.File.empty() || rank > priority ||
                (rank == priority && !choice.Loose && file == owner))
            {
                choice = {file};
                priority = rank;
            }
            else if (rank == priority && !choice.Loose && choice.File != owner && choice.File != file)
                choice.Ambiguous = true;
        }
        // 不依照目录枚举顺序或文件名长度选一个可能属于其他角色的同名模型。
        if (choice.Ambiguous)
            choice.File.clear();
        return choice;
    }

    static std::vector<ResourceResolution> InspectFiles(const CardRecord &card, const ModIndex &index,
                                                        std::stop_token token, const PreviewResourceContext *context,
                                                        std::unordered_set<std::string> *referenced)
    {
        auto selected = NativeModSelection::Select(index.Files);
        std::unordered_map<std::string, std::vector<ModAssetRow>> lists;
        std::unordered_map<std::string, std::vector<fs::path>> providers;
        for (auto &mod : selected)
        {
            CheckCancelled(token);
            if (mod.ArchiveEntries)
                for (auto &entry : *mod.ArchiveEntries)
                {
                    auto name = Normal(entry.Name);
                    if (entry.Length > 0 && name.starts_with("abdata/") &&
                        (name.ends_with(".unity3d") || name.ends_with(".png")))
                        providers[name.substr(7)].push_back(Path(mod.Path));
                }
        }
        bool ambiguous = false;
        auto locate = [&](const std::string &file, const std::string &owner)
        {
            auto it = providers.find(Normal(file));
            std::span<const fs::path> candidates;
            if (it != providers.end())
                candidates = it->second;
            auto provider = ChooseBundleProvider(file, Path(owner), candidates, context, &index);
            ambiguous = provider.Ambiguous;
            return Utf8(provider.File);
        };

        std::vector<ResourceResolution> results;
        results.reserve(card.Dependencies.size() + card.AccessoryHints.size());
        auto list = [&](const ModFileInfo &mod) -> const std::vector<ModAssetRow> &
        {
            auto it = lists.find(mod.Path);
            if (it == lists.end())
                it = lists.emplace(mod.Path, ReadModAssetRows(mod, token)).first;
            return it->second;
        };
        auto describe = [&](ResourceResolution &r, const ModAssetRow &row)
        {
            r.Bundle = row.Get("MainAB");
            if (card.Sex == 0)
                r.Model = row.Get("MainData02");
            if (r.Model.empty() || r.Model == "0")
                r.Model = row.Get("MainData");
            for (auto name : {"MainTex", "AddTex", "GlossTex", "NormalMapTex", "OcclusionMapTex"})
                r.DeclareTexture(row.Get(name));
            if (auto name = row.Get("TexAB"); Normal(name).ends_with(".unity3d"))
            {
                r.TextureBundle = std::move(name);
                r.TextureProvider = locate(r.TextureBundle, r.Archive);
                if (referenced && !r.TextureProvider.empty())
                    referenced->insert(r.TextureProvider);
                for (auto key : {"TexD", "TexC"})
                {
                    auto value = row.Get(key);
                    r.DeclareTexture(value);
                    if (auto png = AtlasPng(r.TextureBundle, value); !png.empty())
                    {
                        auto provider = locate(png, r.Archive);
                        if (provider.empty())
                            continue;
                        if (referenced)
                            referenced->insert(provider);
                        if (r.TextureProvider.empty() ||
                            index.Priority(Path(provider)) >= index.Priority(Path(r.TextureProvider)))
                            r.TextureProvider = provider;
                    }
                }
            }
            if (r.Role == "texture" && (r.Bundle.empty() || r.Bundle == "0" || r.Bundle == "-" ||
                                        r.Original.Category == 348))
                for (auto name : {"MainTexAB", "AddTexAB", "NormalMapTexAB"})
                    if (auto path = row.Get(name); !path.empty() && path != "0" && path != "-")
                    {
                        r.Bundle = std::move(path);
                        break;
                    }
            if (r.Bundle.empty())
            {
                r.Fail(ResourceState::Unsupported, "此清单没有可识别的资源包路径。");
                return;
            }
            r.Provider = locate(r.Bundle, r.Archive);
            if (r.Provider.empty() && r.Role == "texture")
            {
                for (const auto &texture : r.DeclaredTextures)
                    if (auto png = AtlasPng(r.Bundle, texture); !png.empty() &&
                        !(r.Provider = locate(png, r.Archive)).empty())
                        break;
            }
            if (r.Provider.empty())
                r.Fail(ResourceState::MissingBundle, ambiguous ?
                       "多个同优先级的 MOD 提供同一路径，请为当前角色指定原配资源。" :
                       "已读取清单，未找到声明的文件。");
            else if (r.Model.empty() && r.Role != "texture")
                r.Fail(ResourceState::MissingModel, "清单没有为当前性别声明模型。");
            else
                r.State = ResourceState::Available;
        };
        for (auto &reference : card.Dependencies)
        {
            CheckCancelled(token);
            auto &r = results.emplace_back(ResourceResolution::For(reference));
            try
            {
                const ModAssetRow *row = nullptr;
                auto matched = MatchModReference(reference, selected, index.MigrationEnabled,
                    [&](auto &mod, auto &ref)
                    {
                        r.Identify(mod);
                        for (auto &item : list(mod))
                            if (item.Category == ref.Category && item.Slot == ref.Slot)
                            {
                                row = &item;
                                return true;
                            }
                        return false;
                    }, token);
                if (referenced)
                    for (auto *mod : matched.Mods)
                        referenced->insert(mod->Path);
                if (matched.Mods.empty())
                {
                    r.Fail(index.Complete ? ResourceState::MissingMod : ResourceState::Unchecked,
                           index.Complete ? "当前角色的资源范围内没有匹配的 MOD。" : "资源索引不完整。");
                    continue;
                }
                if (matched.MissingTarget)
                {
                    r.Identify(*matched.Mods.back());
                    r.Fail(ResourceState::MissingMod, "清单迁移目标缺失：" + matched.Reference->Guid);
                    continue;
                }
                if (!matched.Reference)
                {
                    r.Identify(*matched.Mods.back());
                    r.State = ResourceState::Available;
                    r.Display = ResourceDisplay::Covered;
                    r.Reason = "MOD 迁移规则已移除此引用。";
                    continue;
                }
                if (!matched.Found || !row)
                {
                    r.Fail(ResourceState::MissingEntry, "清单中不存在对应的类别与编号。");
                    continue;
                }
                r.ResolvedId = row->Slot;
                describe(r, *row);
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &e)
            {
                r.Fail(ResourceState::Unsupported, e.what());
            }
        }
        if (!card.AccessoryHints.empty())
        {
            std::vector<AccessoryLookup> lookups;
            std::vector<std::pair<const ModFileInfo *, const ModAssetRow *>> matches(card.AccessoryHints.size());
            for (const auto &hint : card.AccessoryHints)
                lookups.emplace_back(hint, &index);
            bool unreadable = false;
            for (const auto &mod : selected)
            {
                auto rank = index.Priority(Path(mod.Path));
                if (!rank)
                    continue;
                try
                {
                    std::set<std::pair<int, int>> seen;
                    for (const auto &row : list(mod))
                    {
                        if (row.Category < 351 || row.Category > 363 || !seen.emplace(row.Category, row.Slot).second)
                            continue;
                        const auto name = row.Get("Name");
                        for (size_t i = 0; i < lookups.size(); ++i)
                            if (lookups[i].Consider(row.Category, row.Slot, name, mod.Guid, rank))
                                matches[i] = {&mod, &row};
                    }
                }
                catch (const Cancelled &)
                {
                    throw;
                }
                catch (const std::exception &)
                {
                    unreadable = true;
                }
            }
            for (size_t i = 0; i < lookups.size(); ++i)
            {
                auto &lookup = lookups[i];
                if (lookup.Finish())
                {
                    const auto [mod, row] = matches[i];
                    lookup.Record.Identify(*mod);
                    describe(lookup.Record, *row);
                }
                else if (unreadable && !lookup.Record.SavedName.empty())
                    lookup.Record.Reason += "部分配套清单读取失败。";
                results.push_back(std::move(lookup.Record));
            }
        }
        return results;
    }

    std::vector<ResourceResolution> InspectModReferences(const CardRecord &card, const ModIndex &index,
                                                         std::stop_token token, const PreviewResourceContext *context)
    {
        return InspectFiles(card, index, token, context, nullptr);
    }

    std::unordered_set<std::string> ReferencedModPaths(const CardRecord &card, const ModIndex &index,
                                                        std::stop_token token, const PreviewResourceContext *context)
    {
        CheckCancelled(token);
        std::unordered_set<std::string> paths;
        if (card.Dependencies.empty() && card.AccessoryHints.empty())
            return paths;
        auto reports = InspectFiles(card, index, token, context, &paths);
        for (const auto &report : reports)
        {
            // 主模型、发丝图和清单可来自三个不同的文件。按实际路径保留，不按文件名猜测。
            for (const auto *path : {&report.Archive, &report.Provider, &report.TextureProvider})
                if (!path->empty())
                    paths.insert(*path);
        }
        return paths;
    }
}
