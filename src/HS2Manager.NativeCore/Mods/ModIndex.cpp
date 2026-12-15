#include "Mods/ModIndex.h"
#include "Library/CardPackages.h"
#include "Library/StandaloneLibrary.h"
#include "Archive/ZipArchive.h"
#include <windows.h>
#include <shlwapi.h>
#include <xmllite.h>
#include <wrl/client.h>
#include <algorithm>
#include <charconv>
#include <fstream>
#include <set>
#include <sstream>

namespace hs2
{
    namespace
    {
        std::string Lower(std::string text)
        {
            for (auto &c : text)
                if (c >= 'A' && c <= 'Z')
                    c = char(c - 'A' + 'a');
            return text;
        }

        std::string Trim(std::string text)
        {
            auto first = text.find_first_not_of(" \t\r\n"), last = text.find_last_not_of(" \t\r\n");
            return first == std::string::npos ? std::string() : text.substr(first, last - first + 1);
        }

        std::optional<int> Integer(std::string text)
        {
            text = Trim(text);
            int result{};
            auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), result);
            return error == std::errc() && end == text.data() + text.size() ? std::optional(result) : std::nullopt;
        }

        struct XmlNode
        {
            std::string Name, Text;
            std::map<std::string, std::string> Attributes;
            std::vector<XmlNode> Children;

            const XmlNode *Child(const std::string &name) const
            {
                for (auto &child : Children)
                    if (child.Name == name)
                        return &child;
                return nullptr;
            }

            std::string Attribute(const std::string &name, std::string fallback = {}) const
            {
                auto at = Attributes.find(name);
                return at == Attributes.end() ? fallback : at->second;
            }
        };

        std::string XmlText(const wchar_t *value, UINT size)
        {
            return value ? Utf8(fs::path(std::wstring(value, size))) : std::string();
        }

        XmlNode ReadXml(std::span<const std::uint8_t> bytes)
        {
            using Microsoft::WRL::ComPtr;
            ComPtr<IStream> input;
            input.Attach(SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size())));
            if (!input)
                throw std::runtime_error("XML 输入分配失败");
            ComPtr<IXmlReader> reader;
            auto check = [](HRESULT code)
            {
                if (FAILED(code))
                    throw std::runtime_error("MOD XML 清单无效");
            };
            check(CreateXmlReader(__uuidof(IXmlReader), reinterpret_cast<void **>(reader.GetAddressOf()), nullptr));
            check(reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit));
            check(reader->SetInput(input.Get()));
            XmlNode document;
            std::vector<XmlNode *> parents{&document};
            XmlNodeType type;
            HRESULT code;
            std::size_t nodes = 0;
            while ((code = reader->Read(&type)) == S_OK)
            {
                if (++nodes > 100000 || parents.size() > 64)
                    throw std::runtime_error("MOD XML 嵌套或节点数量超限");
                if (type == XmlNodeType_Element)
                {
                    const wchar_t *name{};
                    UINT size{};
                    check(reader->GetLocalName(&name, &size));
                    XmlNode node;
                    node.Name = XmlText(name, size);
                    if (reader->MoveToFirstAttribute() == S_OK)
                    {
                        do
                        {
                            const wchar_t *key{}, *value{};
                            UINT keySize{}, valueSize{};
                            check(reader->GetLocalName(&key, &keySize));
                            check(reader->GetValue(&value, &valueSize));
                            node.Attributes.emplace(XmlText(key, keySize), XmlText(value, valueSize));
                        } while (reader->MoveToNextAttribute() == S_OK);
                        check(reader->MoveToElement());
                    }
                    parents.back()->Children.push_back(std::move(node));
                    if (!reader->IsEmptyElement())
                        parents.push_back(&parents.back()->Children.back());
                }
                else if (type == XmlNodeType_EndElement)
                {
                    if (parents.size() < 2)
                        throw std::runtime_error("MOD XML 结束元素无效");
                    parents.pop_back();
                }
                else if (type == XmlNodeType_Text || type == XmlNodeType_CDATA || type == XmlNodeType_Whitespace)
                {
                    const wchar_t *value{};
                    UINT size{};
                    check(reader->GetValue(&value, &size));
                    parents.back()->Text += XmlText(value, size);
                }
                else if (type == XmlNodeType_DocumentType)
                    throw std::runtime_error("MOD XML 禁止 DTD");
            }
            check(code);
            if (document.Children.size() != 1 || parents.size() != 1)
                throw std::runtime_error("MOD XML 根元素无效");
            return std::move(document.Children[0]);
        }

        std::vector<fs::path> Files(const fs::path &directory, std::stop_token token,
                                    const std::function<bool(const fs::path &)> &accept)
        {
            std::vector<fs::path> result, pending{directory};
            while (!pending.empty())
            {
                CheckCancelled(token);
                auto folder = pending.back();
                pending.pop_back();
                for (auto &entry : fs::directory_iterator(folder))
                {
                    CheckCancelled(token);
                    auto attributes = GetFileAttributesW(entry.path().c_str());
                    if (attributes == INVALID_FILE_ATTRIBUTES)
                        throw std::system_error(GetLastError(), std::system_category(), "读取目录");
                    if (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
                        continue;
                    if (attributes & FILE_ATTRIBUTE_DIRECTORY)
                        pending.push_back(entry.path());
                    else if (accept(entry.path()))
                        result.push_back(entry.path());
                }
            }
            std::sort(result.begin(), result.end(),
                      [](auto &a, auto &b)
                      {
                          return Lower(Utf8(a)) < Lower(Utf8(b));
                      });
            return result;
        }
    }

#define HS2_DEFINE_JSON(type, ...)                                                                                     \
    void to_json(Json &nlohmann_json_j, const type &nlohmann_json_t)                                                   \
    {                                                                                                                  \
        NLOHMANN_JSON_EXPAND(NLOHMANN_JSON_PASTE(NLOHMANN_JSON_TO, __VA_ARGS__))                                       \
    }                                                                                                                  \
    void from_json(const Json &nlohmann_json_j, type &nlohmann_json_t)                                                 \
    {                                                                                                                  \
        const type nlohmann_json_default_obj{};                                                                        \
        NLOHMANN_JSON_EXPAND(NLOHMANN_JSON_PASTE(NLOHMANN_JSON_FROM_WITH_DEFAULT, __VA_ARGS__))                        \
    }
    HS2_DEFINE_JSON(ModMigration, Kind, OldGuid, NewGuid, Category, OldSlot, NewSlot)
    HS2_DEFINE_JSON(ModArchiveEntry, Name, Length)
    HS2_DEFINE_JSON(ExportShader, Name, Bundles)
    HS2_DEFINE_JSON(ModExportMetadata, Shaders, BodyGuids, BodyBundles, BonesFramework, Version)
    HS2_DEFINE_JSON(PluginDependency, Guid, MinimumVersion, Optional)
    HS2_DEFINE_JSON(PluginAssemblyReference, Name, Version)
    HS2_DEFINE_JSON(PluginDefinition, Guid, Name, Version, Dependencies, DataIds)
    HS2_DEFINE_JSON(PluginFileInfo, Path, Size, ModifiedUtcTicks, AssemblyName, Version, Plugins, References,
                    NativeReferences, Error)
    HS2_DEFINE_JSON(ModIndex, GamePath, UpdatedUtc, Complete, MigrationEnabled, Files, Plugins, PluginFiles, Warnings)
#undef HS2_DEFINE_JSON

    void to_json(Json &j, const ModFileInfo &v)
    {
        j = Json{{"Path", v.Path},
                 {"Size", v.Size},
                 {"ModifiedUtcTicks", v.ModifiedUtcTicks},
                 {"Guid", v.Guid},
                 {"Name", v.Name},
                 {"Version", v.Version},
                 {"Error", v.Error},
                 {"Compatible", v.Compatible},
                 {"Migrations", v.Migrations},
                 {"ArchiveEntries", v.ArchiveEntries ? Json(*v.ArchiveEntries) : Json()},
                 {"ExportMetadata", v.ExportMetadata ? Json(*v.ExportMetadata) : Json()}};
    }

    void from_json(const Json &j, ModFileInfo &v)
    {
        v.Path = j.value("Path", "");
        v.Size = j.value("Size", std::int64_t(0));
        v.ModifiedUtcTicks = j.value("ModifiedUtcTicks", std::int64_t(0));
        v.Guid = j.value("Guid", "");
        v.Name = j.value("Name", "");
        v.Version = j.value("Version", "");
        v.Error = j.value("Error", "");
        v.Compatible = j.value("Compatible", true);
        v.Migrations = j.value("Migrations", std::vector<ModMigration>());
        if (j.contains("ArchiveEntries") && !j["ArchiveEntries"].is_null())
            v.ArchiveEntries = j["ArchiveEntries"].get<std::vector<ModArchiveEntry>>();
        if (j.contains("ExportMetadata") && !j["ExportMetadata"].is_null())
            v.ExportMetadata = j["ExportMetadata"].get<ModExportMetadata>();
    }

    int NativeModSelection::CompareVersions(const std::string &first, const std::string &second)
    {
        if (first == second)
            return 0;
        auto split = [](std::string value)
        {
            value = Trim(value);
            std::vector<std::variant<int, std::string>> parts;
            std::size_t start = 0;
            for (std::size_t i = 0; i <= value.size(); i++)
                if (i == value.size() || std::string_view(". -,_").find(value[i]) != std::string_view::npos)
                {
                    auto part = value.substr(start, i - start);
                    auto number = Integer(part);
                    if (number)
                        parts.emplace_back(*number);
                    else
                        parts.emplace_back(part);
                    start = i + 1;
                }
            return parts;
        };
        auto a = split(first), b = split(second);
        for (std::size_t i = 0; i < (std::max)(a.size(), b.size()); i++)
        {
            auto left = i < a.size() ? a[i] : std::variant<int, std::string>(std::string()),
                 right = i < b.size() ? b[i] : std::variant<int, std::string>(std::string());
            if (left.index() != right.index())
                continue;
            if (left != right)
                return left < right ? -1 : 1;
        }
        return a.size() == b.size() ? 0 : a.size() < b.size() ? -1 : 1;
    }

    std::vector<ModFileInfo> NativeModSelection::Select(const std::vector<ModFileInfo> &files)
    {
        std::map<std::string, std::vector<const ModFileInfo *>> groups;
        for (auto &file : files)
            if (file.Compatible && file.Error.empty() && !file.Guid.empty())
                groups[file.Guid].push_back(&file);
        std::vector<ModFileInfo> result;
        for (auto &[guid, group] : groups)
        {
            bool versioned = std::all_of(group.begin(), group.end(),
                                         [](auto *file)
                                         {
                                             return !file->Version.empty();
                                         });
            auto selected = group.front();
            for (auto *file : group)
            {
                if (versioned)
                {
                    int compare = CompareVersions(file->Version, selected->Version);
                    if (compare > 0 || (compare == 0 && file->Path.size() > selected->Path.size()))
                        selected = file;
                }
                else if (file->ModifiedUtcTicks > selected->ModifiedUtcTicks)
                    selected = file;
            }
            result.push_back(*selected);
        }
        return result;
    }

    std::optional<int> NativeModCategories::Parse(std::string category)
    {
        if (auto number = Integer(category))
            return number;
        category = Lower(category);
        static const std::map<std::string, int> names{
            {"mo_head", 110},    {"mt_skin_f", 111},      {"mt_detail_f", 112}, {"mt_beard", 121},
            {"mt_skin_b", 131},  {"mt_detail_b", 132},    {"mt_sunburn", 133},  {"mo_top", 140},
            {"mo_bot", 141},     {"mo_gloves", 144},      {"mo_shoes", 147},    {"fo_head", 210},
            {"ft_skin_f", 211},  {"ft_detail_f", 212},    {"ft_skin_b", 231},   {"ft_detail_b", 232},
            {"ft_sunburn", 233}, {"fo_top", 240},         {"fo_bot", 241},      {"fo_inner_t", 242},
            {"fo_inner_b", 243}, {"fo_gloves", 244},      {"fo_panst", 245},    {"fo_socks", 246},
            {"fo_shoes", 247},   {"so_hair_b", 300},      {"so_hair_f", 301},   {"so_hair_s", 302},
            {"so_hair_o", 303},  {"st_hairmeshptn", 306}, {"st_paint", 313},    {"st_eyebrow", 314},
            {"st_eyelash", 315}, {"st_eyeshadow", 316},   {"st_eye", 317},      {"st_eyeblack", 318},
            {"st_eye_hl", 319},  {"st_cheek", 320},       {"st_lip", 322},      {"st_mole", 323},
            {"st_nip", 334},     {"st_underhair", 335},   {"st_pattern", 348},  {"ao_none", 350},
            {"ao_head", 351},    {"ao_ear", 352},         {"ao_glasses", 353},  {"ao_face", 354},
            {"ao_neck", 355},    {"ao_shoulder", 356},    {"ao_chest", 357},    {"ao_waist", 358},
            {"ao_back", 359},    {"ao_arm", 360},         {"ao_hand", 361},     {"ao_leg", 362},
            {"ao_kokan", 363}};
        auto found = names.find(category);
        return found == names.end() ? std::nullopt : std::optional(found->second);
    }

    ModFileInfo ModDependencyService::ReadManifest(const fs::path &path)
    {
        ModFileInfo info;
        info.Path = Utf8(fs::absolute(path));
        info.Size = fs::file_size(path);
        info.ModifiedUtcTicks = ModifiedTicks(path);
        ZipArchive zip(path);
        info.ArchiveEntries.emplace();
        for (auto &entry : zip.Entries())
            if (!entry.Directory)
                info.ArchiveEntries->push_back({entry.Name, static_cast<std::int64_t>(entry.Size)});
        auto manifest = zip.Find("manifest.xml");
        if (!manifest)
        {
            info.Compatible = false;
            return info;
        }
        auto root = ReadXml(zip.Read(*manifest, 2 * 1024 * 1024));
        auto schema = root.Attribute("schema-ver");
        if (!schema.empty() && schema != "1")
            throw std::runtime_error("尚不支持的 MOD 清单版本");
        auto text = [&](const std::string &name, std::string fallback = {})
        {
            auto child = root.Child(name);
            return child ? Trim(child->Text) : fallback;
        };
        info.Guid = text("guid");
        if (info.Guid.empty())
            throw std::runtime_error("MOD 清单缺少 GUID");
        info.Name = text("name", info.Guid);
        info.Version = text("version");
        bool hasGame = false, compatible = false;
        for (auto &child : root.Children)
            if (Lower(child.Name) == "game")
            {
                auto game = Lower(Trim(child.Text));
                if (game.empty())
                    continue;
                hasGame = true;
                if (game == "ai" || game == "hs2" || game.find("honeyselect2") != std::string::npos ||
                    game.find("honey select 2") != std::string::npos || game.find("ai girl") != std::string::npos ||
                    game.find("ai-girl") != std::string::npos || game.find("ai shoujo") != std::string::npos ||
                    game.find("ai-shoujo") != std::string::npos || game.find("ai-syoujyo") != std::string::npos ||
                    game.find("aisyoujyo") != std::string::npos)
                    compatible = true;
            }
        info.Compatible = !hasGame || compatible;
        if (auto migrations = root.Child("migrationInfo"))
            for (auto &entry : migrations->Children)
                if (entry.Name == "info")
                {
                    auto old = entry.Attribute("guidOld");
                    if (old.empty())
                        continue;
                    info.Migrations.push_back({entry.Attribute("migrationType", "Migrate"), old,
                                               entry.Attribute("guidNew", info.Guid), entry.Attribute("category"),
                                               Integer(entry.Attribute("idOld")).value_or(-1),
                                               Integer(entry.Attribute("idNew")).value_or(-1)});
                }
        info.ExportMetadata.emplace();
        info.ExportMetadata->Version = 2;
        if (const auto *bodies = root.Child("KK_UncensorSelector"))
            for (const auto &part : bodies->Children)
                if (part.Name == "body" || part.Name == "penis" || part.Name == "balls")
                    if (const auto *guid = part.Child("guid"); guid && !Trim(guid->Text).empty())
                    {
                        auto id = Trim(guid->Text);
                        info.ExportMetadata->BodyGuids.push_back(id);
                        const auto *source = part.Name == "body" ? part.Child("oo_base") : &part;
                        if (source)
                            if (const auto *file = source->Child("file"); file && !Trim(file->Text).empty())
                                info.ExportMetadata->BodyBundles[id].push_back(Trim(file->Text));
                    }
        std::function<void(const XmlNode &, bool)> visit = [&](const XmlNode &node, bool materialEditor)
        {
            if (Lower(node.Name) == "bonesframework")
                info.ExportMetadata->BonesFramework = true;
            materialEditor = materialEditor || node.Name == "MaterialEditor" || node.Name == "HS2_MaterialEditor";
            if (materialEditor && node.Name == "Shader")
            {
                ExportShader shader;
                shader.Name = node.Attribute("Name");
                std::function<void(const XmlNode &)> collect = [&](const XmlNode &child)
                {
                    for (auto &[key, value] : child.Attributes)
                        if ((key == "AssetBundle" || key == "DefaultValueAssetBundle") && !value.empty() &&
                            std::find(shader.Bundles.begin(), shader.Bundles.end(), value) == shader.Bundles.end())
                            shader.Bundles.push_back(value);
                    for (auto &nested : child.Children)
                        collect(nested);
                };
                collect(node);
                info.ExportMetadata->Shaders.push_back(std::move(shader));
            }
            for (auto &child : node.Children)
                visit(child, materialEditor);
        };
        visit(root, false);
        return info;
    }

    ModDependencyService::ModDependencyService(CardRepository &repository) : repository_(repository)
    {
        if (auto saved = repository_.LoadMetadata("mods-v1"))
            index_ = saved->get<ModIndex>();
    }

    ModIndex ModDependencyService::Scan(const fs::path &gamePath, Progress progress, std::stop_token token)
    {
        auto index = ScanTransient(gamePath, index_ ? &*index_ : nullptr, std::move(progress), token);
        repository_.StoreMetadata("mods-v1", index);
        index_ = index;
        return index;
    }

    std::vector<fs::path> ModDependencyService::AdditionalRoots(const fs::path &game, bool *migrationEnabled)
    {
        std::vector<fs::path> roots;
        // 从旧版升级的库可能还保留外部 Sideloader 路径。独立库只扫描自己的 mods。
        if (ResourceContext::Initialized(game))
            return roots;
        std::ifstream config(game / L"BepInEx" / L"config" / L"com.bepis.bepinex.sideloader.cfg");
        std::string line;
        while (std::getline(config, line))
        {
            if (line.starts_with("\xEF\xBB\xBF"))
                line.erase(0, 3);
            auto equal = line.find('=');
            if (equal == std::string::npos)
                continue;
            auto key = Lower(Trim(line.substr(0, equal)));
            if (key == "additional mods directory")
            {
                auto additional = Trim(line.substr(equal + 1));
                if (!additional.empty())
                {
                    auto path = Path(additional);
                    roots.push_back((path.is_absolute() ? path : game / path).lexically_normal());
                }
            }
            if (migrationEnabled && key == "migration enabled")
                *migrationEnabled = Lower(Trim(line.substr(equal + 1))) != "false";
        }
        return roots;
    }

    std::vector<fs::path> ModDependencyService::ModArchives(const fs::path &root, std::stop_token token)
    {
        return Files(root, token,
                     [](const auto &path)
                     {
                         auto extension = Lower(Utf8(path.extension()));
                         return extension == ".zipmod" || extension == ".zip";
                     });
    }

    ModIndex ModDependencyService::ScanTransient(const fs::path &gamePath, const ModIndex *previous, Progress progress,
                                                 std::stop_token token)
    {
        ModIndex index;
        auto game = fs::absolute(gamePath);
        index.GamePath = Utf8(game);
        index.UpdatedUtc = UtcNow();
        index.Complete = true;
        auto roots = AdditionalRoots(game, &index.MigrationEnabled);
        roots.insert(roots.begin(), game / L"mods");
        std::map<std::string, fs::path> paths;
        for (auto &root : roots)
        {
            CheckCancelled(token);
            try
            {
                for (auto &path : ModArchives(root, token))
                    paths.emplace(Lower(Utf8(fs::absolute(path))), path);
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &error)
            {
                index.Complete = false;
                index.Warnings.push_back(Utf8(root) + "：" + error.what());
            }
        }
        std::map<std::string, const ModFileInfo *> cached;
        if (previous && SamePath(Path(previous->GamePath), game))
            for (auto &item : previous->Files)
                cached.emplace(Lower(item.Path), &item);
        int done = 0;
        for (auto &[key, path] : paths)
        {
            CheckCancelled(token);
            ModFileInfo item;
            try
            {
                auto found = cached.find(key);
                if (found != cached.end() && found->second->Size == static_cast<std::int64_t>(fs::file_size(path)) &&
                    found->second->ModifiedUtcTicks == ModifiedTicks(path) && found->second->Error.empty() &&
                    found->second->ArchiveEntries && found->second->ExportMetadata &&
                    found->second->ExportMetadata->Version >= 2)
                    item = *found->second;
                else
                    item = ReadManifest(path);
            }
            catch (const std::exception &error)
            {
                item.Path = Utf8(path);
                item.Error = error.what();
                index.Complete = false;
                index.Warnings.push_back(Utf8(path.filename()) + "：" + error.what());
            }
            index.Files.push_back(std::move(item));
            done++;
            if (progress && (done % 10 == 0 || done == static_cast<int>(paths.size())))
                progress({done, static_cast<int>(paths.size()),
                          "读取 MOD 清单 " + std::to_string(done) + " / " + std::to_string(paths.size())});
        }
        if (ResourceContext::Initialized(game))
            return index;
        index.PluginFiles = PluginFileIndex::Scan(game / L"BepInEx" / L"plugins", index.Warnings, token);
        auto plugins = index.PluginFiles;
        std::stable_sort(plugins.begin(), plugins.end(),
                         [](auto &a, auto &b)
                         {
                             return PluginFileIndex::CompareVersions(a.Version, b.Version) < 0;
                         });
        for (auto &file : plugins)
            for (auto &plugin : file.Plugins)
                index.Plugins[plugin.Guid] = Utf8(Path(file.Path).filename());
        return index;
    }

    std::vector<DependencyResult> ModDependencyService::Diagnose(const CardRecord &card, const fs::path &game,
                                                                 bool available) const
    {
        auto package = available ? ReadCardPackage(game, card) : std::optional<ModIndex>{};
        auto &effective = package ? package : index_;
        bool usable = available && effective && SamePath(Path(effective->GamePath), game);
        std::map<std::string, ModFileInfo> selected;
        std::map<std::string, std::vector<ModMigration>> migrations;
        if (effective)
            for (auto &mod : NativeModSelection::Select(effective->Files))
            {
                selected.emplace(Lower(mod.Guid), mod);
                for (auto &migration : mod.Migrations)
                    migrations[Lower(migration.OldGuid)].push_back(migration);
            }
        std::function<DependencyState(const ModReference &, std::set<std::string>)> resolve =
            [&](const ModReference &reference, std::set<std::string> visited)
        {
            auto guid = Lower(reference.Guid);
            if (selected.contains(guid))
                return DependencyState::Found;
            if (!visited.insert(guid).second || visited.size() > 16)
                return DependencyState::Unknown;
            if (!effective || !effective->MigrationEnabled || !migrations.contains(guid))
                return DependencyState::Missing;
            bool unknown = false;
            for (auto &rule : migrations.at(guid))
            {
                bool all = Lower(rule.Kind).ends_with("all");
                if (!all)
                {
                    if (rule.OldSlot != reference.Slot)
                        continue;
                    auto category = NativeModCategories::Parse(rule.Category);
                    if (!category)
                    {
                        unknown = true;
                        continue;
                    }
                    if (*category != reference.Category)
                        continue;
                }
                if (rule.Kind == "Strip" || rule.Kind == "StripAll")
                    return DependencyState::Found;
                if (rule.Kind != "Migrate" && rule.Kind != "MigrateAll")
                {
                    unknown = true;
                    continue;
                }
                auto state =
                    resolve({rule.NewGuid, all ? reference.Slot : rule.NewSlot, reference.Category, reference.Property},
                            visited);
                if (state == DependencyState::Found)
                    return state;
                unknown = unknown || state == DependencyState::Unknown;
            }
            return unknown ? DependencyState::Unknown : DependencyState::Missing;
        };
        std::map<std::string, std::vector<ModReference>> groups;
        for (auto &ref : card.Dependencies)
            groups[Lower(ref.Guid)].push_back(ref);
        std::vector<DependencyResult> result;
        if (package)
            for (auto &warning : package->Warnings)
                result.push_back({"配套 MOD", DependencyState::Unknown, warning});
        for (auto &[guid, references] : groups)
        {
            auto name = references.front().Guid;
            if (!usable)
            {
                result.push_back({name, DependencyState::Unknown, "请先更新 MOD 索引，或检查独立库是否可用"});
                continue;
            }
            if (auto found = selected.find(guid); found != selected.end())
            {
                result.push_back({name, DependencyState::Found, found->second.Name + " " + found->second.Version});
                continue;
            }
            bool found = true, unknown = false;
            for (auto &reference : references)
            {
                auto state = resolve(reference, {});
                found = found && state == DependencyState::Found;
                unknown = unknown || state == DependencyState::Unknown;
            }
            if (found)
                result.push_back({name, DependencyState::Found, "已通过 MOD 迁移映射满足依赖"});
            else if (unknown || !effective->Complete)
                result.push_back({name, DependencyState::Unknown, "清单扫描不完整，或无法确认迁移规则"});
            else
                result.push_back({name, DependencyState::Missing, "当前已扫描的 MOD 清单中未找到"});
        }
        for (auto &id : card.PluginDataIds)
        {
            auto guid = Lower(PluginFileIndex::PluginGuid(id));
            std::string file;
            if (usable)
                for (auto &[key, path] : effective->Plugins)
                    if (Lower(key) == guid)
                    {
                        file = path;
                        break;
                    }
            result.push_back(
                {id, file.empty() ? DependencyState::Unknown : DependencyState::Found,
                 file.empty() ? "扩展数据标识；无法仅凭标识确认插件依赖" : "插件文件：" + file + "（未验证启用状态）"});
        }
        if (!card.DependenciesComplete)
            result.push_back({"部分扩展数据", DependencyState::Unknown, card.Error});
        return result;
    }
}
