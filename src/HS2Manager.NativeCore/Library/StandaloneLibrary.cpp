#include "Library/StandaloneLibrary.h"
#include "Library/CardPackages.h"
#include "Mods/ModIndex.h"
#include <windows.h>
#include <algorithm>
#include <map>
#include <set>

namespace hs2
{
    namespace
    {
        fs::path LocalLibrary(const fs::path &data)
        {
            std::wstring local(32768, L'\0');
            auto size = GetEnvironmentVariableW(L"LOCALAPPDATA", local.data(), static_cast<DWORD>(local.size()));
            if (!size || size >= local.size())
                throw std::runtime_error("无法确定本机资源库位置，请使用 --data 指定游戏目录外的数据目录");
            local.resize(size);
            auto identity = fs::absolute(data).lexically_normal().wstring();
            CharUpperBuffW(identity.data(), static_cast<DWORD>(identity.size()));
            auto key =
                Sha256({reinterpret_cast<const std::uint8_t *>(identity.data()), identity.size() * sizeof(wchar_t)});
            return fs::path(local) / "HS2Manager" / "Libraries" / Path(key.substr(0, 24));
        }

        // lexically_relative 区分大小写。按 Windows 规则找到祖先后再拼接原文件名。
        fs::path RelativeTo(fs::path path, const fs::path &parent)
        {
            fs::path suffix = path.filename();
            for (path = path.parent_path(); !SamePath(path, parent); path = path.parent_path())
            {
                if (path.empty() || path == path.parent_path())
                    throw std::runtime_error("迁移源路径无效");
                suffix = path.filename() / suffix;
            }
            return suffix;
        }

        struct Pending
        {
            std::map<std::string, std::string> Cards;
            std::set<std::string> ModRoots;

            explicit Pending(const CardRepository &repo)
            {
                if (auto value = repo.LoadMetadata("pending-migration"))
                {
                    value->at("cards").get_to(Cards);
                    value->at("mods").get_to(ModRoots);
                }
            }

            bool Empty() const
            {
                return Cards.empty() && ModRoots.empty();
            }
        };

        void NoLinks(fs::path path)
        {
            for (; !path.empty(); path = path.parent_path())
            {
                DWORD attributes = GetFileAttributesW(path.c_str());
                if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
                    throw std::runtime_error("资源路径不能经过链接：" + Utf8(path));
                if (path == path.parent_path())
                    break;
            }
        }

        DWORD CALLBACK CheckCopy(LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD, HANDLE,
                                 HANDLE, LPVOID arg)
        {
            return static_cast<std::stop_token *>(arg)->stop_requested() ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
        }

        void Copy(const fs::path &source, const fs::path &target, std::stop_token token, std::string hash = {})
        {
            NoLinks(target);
            if (hash.empty())
                hash = HashFile(source, token);
            if (fs::exists(target))
            {
                if (HashFile(target, token) != hash)
                    throw std::runtime_error("迁移文件冲突，已保留双方：" + Utf8(target));
                return;
            }
            fs::create_directories(target.parent_path());
            auto staging = target.parent_path() / Path(".migrate-" + NewId() + ".tmp");
            if (!CopyFileExW(NativeFilePath(source).c_str(), NativeFilePath(staging).c_str(), CheckCopy, &token,
                             nullptr, COPY_FILE_FAIL_IF_EXISTS))
            {
                auto error = GetLastError();
                CheckCancelled(token);
                throw std::system_error(error, std::system_category(), Utf8(source));
            }
            try
            {
                if (HashFile(staging, token) != hash)
                    throw std::runtime_error("迁移校验失败：" + Utf8(source));
                // MoveFileW 不会覆盖复制过程中出现的同名文件。
                if (!MoveFileW(NativeFilePath(staging).c_str(), NativeFilePath(target).c_str()))
                    throw std::system_error(GetLastError(), std::system_category(), Utf8(target));
            }
            catch (...)
            {
                std::error_code ignored;
                fs::remove(staging, ignored);
                throw;
            }
        }
    }

    namespace
    {
        bool HexKey(std::string_view key, size_t size)
        {
            return key.size() == size && key.find_first_not_of("0123456789abcdefABCDEF") == key.npos;
        }

        fs::path PackageManifest(const fs::path &library, const CardRecord &card)
        {
            if (library.empty() || !ResourceContext::Initialized(library))
                return {};
            auto root = library / "Assets/CardMods";
            if (HexKey(card.Id, 32))
            {
                auto file = root / "sets" / Path(card.Id + ".json");
                if (fs::is_regular_file(file))
                {
                    NoLinks(file);
                    return file;
                }
            }
            if (!HexKey(card.Hash, 64) || !Within(Path(card.Path), library / "UserData/chara"))
                return {};
            auto file = root / "cards" / Path(card.Hash + ".json");
            if (!fs::is_regular_file(file))
                return {};
            NoLinks(file);
            return file;
        }

        void BindPackage(const fs::path &library, const CardRecord &card, const Json &manifest)
        {
            if (!HexKey(card.Id, 32) || !HexKey(card.Hash, 64))
                throw std::runtime_error("配套 MOD 关联标识无效");
            auto root = library / "Assets/CardMods";
            auto set = root / "sets" / Path(card.Id + ".json");
            auto byHash = root / "cards" / Path(card.Hash + ".json");
            NoLinks(set);
            NoLinks(byHash);
            WriteJson(set, manifest);
            // 正常预览按持久化的卡片 ID 区分版本。直接用工具打开库内 PNG 时才按卡片内容查找。
            if (!fs::exists(byHash))
                WriteJson(byHash, manifest);
        }

        Json PackageContents(const fs::path &file, std::stop_token token)
        {
            auto manifest = Json::parse(ReadFile(file, 4 * 1024 * 1024, token));
            if (manifest.value("version", 0) != 1 || !manifest.contains("mods") || !manifest.at("mods").is_array() ||
                manifest.at("mods").size() > 16384)
                throw std::runtime_error("配套 MOD 索引格式无效");
            for (auto &key : manifest.at("mods"))
                if (!key.is_string() || !HexKey(key.get_ref<const std::string &>(), 64))
                    throw std::runtime_error("配套 MOD 标识无效");
            return manifest;
        }
    }

    void InheritCardPackage(const fs::path &library, const CardRecord &source, const CardRecord &saved)
    {
        auto file = PackageManifest(library, source);
        if (!file.empty())
        {
            // 只延续内容索引。另存不会重读来源，也不重写或复制可能很大的 zipmod。
            auto content = PackageContents(file, {});
            BindPackage(library, saved, {{"version", 1}, {"mods", content.at("mods")}});
        }
    }

    size_t StoreCardPackage(const fs::path &library, const CardRecord &card, const ModIndex &mods,
                            std::stop_token token)
    {
        if (!ResourceContext::Initialized(library) || !HexKey(card.Id, 32) || !HexKey(card.Hash, 64))
            throw std::runtime_error("无法将配套 MOD 关联到独立库");
        auto root = library / "Assets/CardMods";
        Json hashes = Json::array();
        for (auto &file : mods.Files)
        {
            CheckCancelled(token);
            if (!file.Compatible || file.Guid.empty() || !file.Error.empty())
                continue;
            auto source = Path(file.Path);
            auto hash = HashFile(source, token);
            Copy(source, root / "files" / Path(hash + ".zipmod"), token, hash);
            hashes.push_back(hash);
        }
        if (hashes.empty())
            return 0;
        CheckCancelled(token);
        BindPackage(library, card, {{"version", 1}, {"mods", hashes}});
        return hashes.size();
    }

    std::optional<ModIndex> ReadCardPackage(const fs::path &library, const CardRecord &card, std::stop_token token)
    try
    {
        CheckCancelled(token);
        auto manifest = PackageManifest(library, card);
        if (manifest.empty())
            return {};
        auto root = library / "Assets/CardMods";
        auto files = PackageContents(manifest, token);
        ModIndex index;
        index.GamePath = Utf8(library);
        index.Complete = true;
        for (auto &item : files.at("mods"))
        {
            CheckCancelled(token);
            auto key = item.get<std::string>();
            auto path = root / "files" / Path(key + ".zipmod");
            try
            {
                NoLinks(path);
                auto mod = ModDependencyService::ReadManifest(path);
                if (!mod.Compatible || !mod.Error.empty() || mod.Guid.empty())
                    throw std::runtime_error(mod.Error.empty() ? "清单无效或不兼容" : mod.Error);
                index.Files.push_back(std::move(mod));
            }
            catch (const std::exception &e)
            {
                index.Complete = false;
                index.Warnings.push_back("配套 MOD 不可用 " + key.substr(0, 12) + " · " + e.what());
            }
        }
        return index;
    }
    catch (const Cancelled &)
    {
        throw;
    }
    catch (const std::exception &e)
    {
        // 保持单卡资源隔离。损坏的清单不能导致详情页退出，也不能回退到其他卡的同名素材。
        ModIndex incomplete;
        incomplete.GamePath = Utf8(library);
        incomplete.Complete = false;
        incomplete.Warnings.push_back("配套 MOD 索引无法读取，使用独立基础模型 · " + std::string(e.what()));
        return incomplete;
    }

    ResourceContext ResourceContext::Resolve(AppSettings &s, const fs::path &data, const fs::path &runtime)
    {
        if (!s.Standalone)
        {
            s.MigrationSource = s.GamePath;
            s.GamePath.clear();
            s.Standalone = true;
        }
        auto defaultLibrary = fs::absolute(data / "Library").lexically_normal();
        if (s.GamePath.empty())
            s.GamePath = Utf8(defaultLibrary);
        // 兼容管理器安装在游戏内的旧便携包，包括此前已写入默认路径但初始化失败的配置。
        if (!s.MigrationSource.empty() && SamePath(Path(s.GamePath), defaultLibrary) &&
            Within(defaultLibrary, Path(s.MigrationSource)))
            s.GamePath = Utf8(LocalLibrary(data));
        return {Path(s.GamePath).lexically_normal(), runtime / "Resources/Standalone"};
    }

    void ResourceContext::PrepareApplication(AppSettings &settings, CardRepository &repo, const fs::path &data,
                                             const fs::path &runtime)
    {
        const bool legacy = !settings.Standalone && !settings.GamePath.empty();
        auto context = Resolve(settings, data, runtime);
        auto old = Path(settings.MigrationSource);
        // 老版可能已经写入 LibraryPath，但尚未完成从游戏自动迁入。仅恢复有独立库标记的迁移。
        auto pending = repo.LoadMetadata("pending-migration");
        bool obsolete = pending && !pending->value("independent", false) && !Pending(repo).Empty();
        std::error_code error;
        // 旧版的待迁移记录可指向已拔掉的游戏盘。清理时不等待重连，保留独立库的离线重试。
        bool detach = legacy || (!old.empty() && !Initialized(old) && (obsolete || fs::is_directory(old, error)));
        if (!detach && !obsolete)
            return;
        if (obsolete)
            repo.StoreMetadata("legacy-pending-migration", *pending);
        std::vector<CardRecord> offline;
        auto archived = repo.LoadMetadata("legacy-operation-ids").value_or(Json::object());
        if (detach)
        {
            auto legacyPath = [&](const std::string &value)
            {
                return !value.empty() && (SamePath(Path(value), old) || Within(Path(value), old));
            };
            repo.StoreMetadata("legacy-library-location",
                               {{"path", settings.MigrationSource}, {"roots", settings.ExtraRoots}});
            for (auto &op : CardFileService(repo).Operations())
                if (legacyPath(op.Source) || legacyPath(op.Destination) || legacyPath(op.Staging))
                    archived[op.Id] = true;
            for (auto &card : repo.All())
                if (card.Availability == FileAvailability::Available && legacyPath(card.Path) &&
                    !Within(Path(card.Path), context.Library))
                {
                    card.Availability = FileAvailability::Offline;
                    offline.push_back(std::move(card));
                }
            std::erase_if(settings.ExtraRoots, legacyPath);
            settings.MigrationSource.clear();
        }
        repo.CommitRelocation(offline, {{"cards", Json::object()}, {"mods", Json::array()}, {"independent", true}},
                              archived);
    }

    std::string ResourceContext::PendingSummary(const CardRepository &repo)
    {
        Pending pending(repo);
        if (pending.Empty())
            return {};
        return "待补迁 " + std::to_string(pending.Cards.size()) + " 张人物卡、" +
               std::to_string(pending.ModRoots.size()) + " 个 MOD 目录，恢复后刷新重试：" +
               (pending.Cards.empty() ? *pending.ModRoots.begin() : pending.Cards.begin()->second);
    }

    bool ResourceContext::Initialized(const fs::path &root)
    {
        std::error_code ec;
        return root.is_absolute() && fs::is_regular_file(root / ".hs2-library.json", ec);
    }

    void ResourceContext::VerifyResources(std::stop_token token) const
    {
        auto manifest = Json::parse(ReadFile(Builtin / "manifest.json", 4096, token));
        for (auto name : {"character.hsm", "male.png", "female.png"})
        {
            if (manifest.at("version") != 1 ||
                HashFile(Builtin / name, token) != manifest.at("files").at(name).get<std::string>())
                throw std::runtime_error(std::string("内置资源损坏，请重新解压完整程序包。文件名为 ") + name);
        }
    }

    void ResourceContext::Initialize(const fs::path &data, const fs::path &source) const
    {
        if (!source.empty() && (SamePath(source, Library) || Within(source, Library) || Within(Library, source)))
            throw std::invalid_argument("新旧资源库必须使用互不包含的独立路径");
        if (!Library.is_absolute() || Library == Library.root_path() || SamePath(Library, data) ||
            Within(data, Library) || Within(Library, Builtin) || SamePath(Library, Builtin) ||
            fs::exists(Library / "HoneySelect2.exe") || fs::exists(Library / "HoneySelect2_Data") ||
            fs::exists(Library / "StudioNEOV2.exe") || fs::exists(Library / "abdata"))
            throw std::invalid_argument("请选择独立的空文件夹或已有独立库");
        NoLinks(Library);
        auto marker = Library / ".hs2-library.json";
        NoLinks(marker);
        if (Initialized(Library))
        {
            auto meta = Json::parse(ReadFile(marker, 4096));
            if (meta.value("format", "") != "hs2manager-library" || meta.value("version", 0) != 1)
                throw std::runtime_error("独立库版本不兼容");
        }
        else
        {
            if (fs::exists(Library) && !fs::is_empty(Library))
                throw std::runtime_error("所选目录非空，请选择新的子目录");
            fs::create_directories(Library);
            WriteJson(marker, {{"format", "hs2manager-library"}, {"version", 1}});
        }
        for (auto dir : {"UserData/chara/female", "UserData/chara/male", "mods", "Assets", ".HS2ManagerTrash"})
        {
            NoLinks(Library / dir);
            fs::create_directories(Library / dir);
        }
    }

    void ResourceContext::Migrate(CardRepository &repo, const fs::path &source, Progress progress,
                                  std::stop_token token) const
    {
        Pending pending(repo);
        if (source.empty() && pending.Empty())
            return;
        if (!source.empty() &&
            (!source.is_absolute() || SamePath(source, Library) || Within(source, Library) || Within(Library, source)))
            throw std::invalid_argument("新旧资源库必须使用互不包含的独立路径");
        if (!source.empty() && !fs::is_directory(source))
            throw std::runtime_error("旧库离线，重连后刷新以继续迁移：" + Utf8(source));
        bool independent =
            !source.empty()
                ? Initialized(source)
                : repo.LoadMetadata("pending-migration").value_or(Json::object()).value("independent", false);
        std::map<fs::path, fs::path> files;
        std::vector<CardRecord> moved;
        std::uintmax_t bytes = 0;
        auto add = [&](const fs::path &from, const fs::path &to)
        {
            CheckCancelled(token);
            if (!Within(to, Library))
                throw std::runtime_error("迁移路径无效");
            NoLinks(from);
            if (auto [it, inserted] = files.emplace(to, from); !inserted)
            {
                if (!SamePath(from, it->second))
                    throw std::runtime_error("迁移路径冲突：" + Utf8(to));
                return;
            }
            if (!fs::exists(to))
                bytes += fs::file_size(from);
        };
        if (!source.empty())
        {
            // 只枚举用户素材目录。补迁时不重复枚举或校验已迁入的文件。
            for (auto folder : {"mods", "BepInEx/plugins", "UserData/chara", "UserData/Overlays", "Assets"})
            {
                if (independent && std::string_view(folder) == "BepInEx/plugins")
                    continue;
                auto root = source / folder;
                if (!fs::is_directory(root))
                    continue;
                NoLinks(root);
                for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it)
                {
                    CheckCancelled(token);
                    auto &item = *it;
                    if (independent && SamePath(item.path(), source / "Assets/Maker"))
                    {
                        it.disable_recursion_pending();
                        continue;
                    }
                    NoLinks(item.path());
                    if (!item.is_regular_file())
                        continue;
                    auto path = item.path();
                    if (std::string_view(folder) == "UserData/chara" && _wcsicmp(path.extension().c_str(), L".png"))
                        continue;
                    add(path, Library / path.lexically_relative(source));
                }
            }
            if (!independent)
                for (auto &root : ModDependencyService::AdditionalRoots(source))
                    if (!SamePath(root, source / "mods") && !Within(root, source / "mods"))
                        pending.ModRoots.insert(Utf8(root));
        }
        for (auto it = pending.ModRoots.begin(); it != pending.ModRoots.end();)
        {
            CheckCancelled(token);
            auto directory = Path(*it);
            if (!directory.is_absolute() || SamePath(directory, Library) || Within(directory, Library) ||
                Within(Library, directory))
                throw std::runtime_error("额外 MOD 目录与新库不能相互包含：" + *it);
            NoLinks(directory);
            std::vector<fs::path> archives;
            try
            {
                archives = ModDependencyService::ModArchives(directory, token);
            }
            catch (const std::system_error &)
            {
                // 离线或暂时不能枚举。只重试这个目录，不再覆盖已迁入并编辑过的内容。
                ++it;
                continue;
            }
            for (auto &p : archives)
                if (source.empty() || !Within(p, source / "mods"))
                    add(p, Library / "mods" / "Additional" / p.filename());
            it = pending.ModRoots.erase(it);
        }
        // 只跟随仍在当前库中的原记录。用户已删除、移动或自行补回的卡片不再从旧位置导入。
        for (auto it = pending.Cards.begin(); it != pending.Cards.end();)
        {
            CheckCancelled(token);
            auto card = repo.FindById(it->first);
            if (card && Within(Path(card->Path), Library) && !fs::exists(Path(card->Path)))
            {
                auto from = Path(it->second);
                std::error_code error;
                if (!fs::is_regular_file(from, error))
                {
                    ++it;
                    continue;
                }
                add(from, Path(card->Path));
                if (card->Availability != FileAvailability::Quarantined)
                    card->Availability = FileAvailability::Available;
                moved.push_back(*card);
            }
            else if (card && !source.empty() && Within(Path(card->Path), source))
            {
                ++it;
                continue;
            }
            it = pending.Cards.erase(it);
        }
        if (!source.empty())
        {
            for (auto card : repo.All())
            {
                auto from = Path(card.Path).lexically_normal();
                if (Within(from, Library) || (independent && !Within(from, source)))
                    continue;
                if (card.Id.empty() || Path(card.Id).has_parent_path() || card.Id == "." || card.Id == "..")
                    throw std::runtime_error("人物卡标识无效");
                auto root = Library / "UserData" / "chara" / (card.Sex == 0 ? "male" : "female");
                auto to = root / from.filename();
                if (card.Availability == FileAvailability::Quarantined)
                {
                    to = Library / ".HS2ManagerTrash" / Path(card.Id) / from.filename();
                    card.OriginalPath = Utf8(root / Path(card.OriginalPath).filename());
                }
                else if (Within(from, source / "UserData/chara"))
                {
                    to = Library / RelativeTo(from, source);
                    root = to.parent_path();
                }
                else
                    to = root / (from.stem().wstring() + L"-" + Path(card.Id).wstring() + L".png");
                std::error_code error;
                if (fs::is_regular_file(from, error))
                    add(from, to);
                else if (card.Availability != FileAvailability::Missing)
                {
                    pending.Cards.try_emplace(card.Id, card.Path);
                    if (card.Availability != FileAvailability::Quarantined)
                        card.Availability = FileAvailability::Missing;
                }
                card.Path = Utf8(to.lexically_normal());
                card.Root = Utf8(root.lexically_normal());
                moved.push_back(std::move(card));
            }
        }
        if (bytes > fs::space(Library).available)
            throw std::runtime_error("磁盘空间不足，迁移需要 " + std::to_string(bytes / 1048576 + 1) + " MiB");
        int count = 0;
        for (auto &[target, from] : files)
        {
            if (progress)
                progress({count++, static_cast<int>(files.size()), "复制并校验 " + Utf8(from.filename())});
            Copy(from, target, token);
        }
        CheckCancelled(token);
        // 移动前的文件操作指向旧库，保留日志供检查，但不再对原件执行恢复操作。
        auto archived = repo.LoadMetadata("legacy-operation-ids").value_or(Json::object());
        if (!source.empty())
        {
            for (auto &op : CardFileService(repo).Operations())
            {
                auto &path = op.Kind == "Import" ? op.Destination : op.Source;
                if (!path.empty() && !Within(Path(path), Library))
                    archived[op.Id] = true;
            }
        }
        repo.CommitRelocation(
            moved, {{"cards", pending.Cards}, {"mods", pending.ModRoots}, {"independent", independent}}, archived);
    }
}
