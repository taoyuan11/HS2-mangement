#include "Preview/TemporaryPreviewSession.h"
#include "Archive/PackageArchive.h"
#include "Archive/ZipArchive.h"
#include "Common/ProgressRange.h"
#include "Library/StandaloneLibrary.h"
#include "Library/CardPackages.h"
#include "Mods/ModAssets.h"
#include <windows.h>
#include <algorithm>
#include <fstream>
#include <set>

namespace hs2
{
    namespace
    {
        constexpr char LockContents[] = "HS2Manager temporary preview v1\n";

        std::string Lower(std::string value)
        {
            for (auto &c : value)
                if (c >= 'A' && c <= 'Z')
                    c = char(c - 'A' + 'a');
            return value;
        }

        fs::path Extended(const fs::path &path)
        {
            auto full = fs::absolute(path).lexically_normal().wstring();
            if (full.starts_with(L"\\\\?\\"))
                return full;
            if (full.starts_with(L"\\\\"))
                return L"\\\\?\\UNC\\" + full.substr(2);
            return L"\\\\?\\" + full;
        }

        void Require(bool valid, const char *message)
        {
            if (!valid)
                throw std::runtime_error(message);
        }

        bool Reparse(const fs::path &path)
        {
            auto value = GetFileAttributesW(path.c_str());
            return value != INVALID_FILE_ATTRIBUTES && (value & FILE_ATTRIBUTE_REPARSE_POINT);
        }

        bool Installation(const fs::path &dir)
        {
            return ResourceContext::Installation(dir) || fs::exists(dir / ".hs2-library.json");
        }

        // 展开后的角色包直接只读索引，不再把几十 GiB 的重复素材复制进临时目录。
        // 只快照有效人物卡，目录模式不需要游戏的 abdata、插件 DLL 或配置文件。
        void CollectFolder(const fs::path &folder, bool modsOnly, std::vector<fs::path> &paths,
                           std::stop_token cancellation, bool cardsOnly = false)
        {
            Require(folder != folder.root_path() && !Reparse(folder) && !Installation(folder) &&
                        !ResourceContext::InsideInstallation(folder.parent_path()),
                    "请选择独立的角色包文件夹，不能使用磁盘根目录、链接、资源库或游戏目录。");
            auto start = modsOnly ? folder / "mods" : folder;
            Require(!Reparse(start), "角色素材目录不能是链接。");
            size_t visited = 0;
            for (fs::recursive_directory_iterator it(start), end; it != end; ++it)
            {
                CheckCancelled(cancellation);
                Require(++visited <= 100000 && it.depth() < 64, "所选目录过大或层级过深，请打开具体的角色包。");
                const auto &path = it->path();
                if (Reparse(path))
                {
                    it.disable_recursion_pending();
                    continue;
                }
                if (it->is_directory())
                {
                    auto name = Lower(Utf8(path.filename()));
                    if ((cardsOnly && name == "mods") || name == "bepinex" || name == "abdata" || name == "dhh_data" ||
                        name == ".hs2managertrash" || name == "temporarypreview" || Installation(path))
                        it.disable_recursion_pending();
                    continue;
                }
                if (!it->is_regular_file())
                    continue;
                auto ext = Lower(Utf8(path.extension()));
                if (cardsOnly && ext != ".png")
                    continue;
                if (ext == ".zipmod" || (ext == ".png" && !modsOnly))
                    paths.push_back(path);
                else if (ext == ".zip")
                {
                    auto relative = path.lexically_relative(folder).parent_path();
                    if (std::any_of(relative.begin(), relative.end(),
                                    [](const fs::path &p)
                                    {
                                        return Lower(Utf8(p)) == "mods";
                                    }))
                        paths.push_back(path);
                }
            }
        }

        void SafeRoot(const fs::path &path)
        {
            auto full = fs::absolute(path).lexically_normal();
            for (auto parent = full; !parent.empty();)
            {
                Require(!Reparse(parent), "临时预览目录不能包含链接。");
                auto next = parent.parent_path();
                if (next == parent)
                    break;
                parent = next;
            }
        }

        bool OwnedName(const fs::path &path)
        {
            auto name = Utf8(path.filename());
            return name.size() == 32 && std::all_of(name.begin(), name.end(),
                                                    [](unsigned char c)
                                                    {
                                                        return std::isxdigit(c) != 0;
                                                    });
        }

        void RemoveTree(const fs::path &root, const fs::path &path)
        {
            auto full = fs::absolute(path).lexically_normal();
            auto relative = full.lexically_relative(root);
            Require(full == root || (!relative.empty() && *relative.begin() != ".."), "临时预览清理目录越界。");
            auto attributes = GetFileAttributesW(full.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES)
            {
                auto error = GetLastError();
                if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
                    return;
                throw std::system_error(static_cast<int>(error), std::system_category());
            }
            if ((attributes & FILE_ATTRIBUTE_DIRECTORY) && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT))
                for (auto &entry : fs::directory_iterator(full))
                    RemoveTree(root, entry.path());
            auto removed =
                attributes & FILE_ATTRIBUTE_DIRECTORY ? RemoveDirectoryW(full.c_str()) : DeleteFileW(full.c_str());
            if (!removed)
                throw std::system_error(static_cast<int>(GetLastError()), std::system_category());
        }

        void Cleanup(const fs::path &root) noexcept
        {
            try
            {
                Require(OwnedName(root) && root.parent_path().filename() == L"TemporaryPreview", "临时目录标识无效。");
                SafeRoot(root);
                // 锁文件最后移除，失败时下次启动仍能确认目录归属。
                for (auto &entry : fs::directory_iterator(root))
                    if (entry.path().filename() != L"session.lock")
                        RemoveTree(root, entry.path());
                fs::remove(root / "session.lock");
                fs::remove(root);
            }
            catch (...)
            {
                try
                {
                    SafeRoot(root);
                    if (fs::is_directory(root))
                        WriteJson(root / "cleanup-pending.json", Json{{"Pending", true}});
                }
                catch (...)
                {
                }
            }
        }

        size_t CommonDepth(const fs::path &first, const fs::path &second)
        {
            auto a = first.begin(), b = second.begin();
            size_t depth = 0;
            for (; a != first.end() && b != second.end() && Lower(Utf8(*a)) == Lower(Utf8(*b)); ++a, ++b)
                ++depth;
            return depth;
        }

        struct PackageFile
        {
            fs::path Path, Root;
            std::string Logical;
            std::optional<ModFileInfo> Mod;
            std::optional<PluginFileInfo> Plugin;
            size_t Scope = 0;
        };

        void Identify(PackageFile &file, const fs::path &payload)
        {
            auto relative = file.Path.lexically_relative(payload);
            fs::path root = payload, logical;
            bool found = false;
            for (auto &part : relative)
            {
                auto name = Lower(Utf8(part));
                if (!found && (name == "abdata" || name == "mods" || name == "userdata" || name == "bepinex" ||
                               name == "dhh_data"))
                    found = true;
                if (found)
                    logical /= part;
                else
                    root /= part;
            }
            if (found)
            {
                file.Root = root;
                file.Logical = Lower(Utf8(logical));
                std::replace(file.Logical.begin(), file.Logical.end(), '\\', '/');
            }
        }

        PreviewResources ResourcesFor(const fs::path &payload, const TemporaryPreviewCard &card,
                                      const std::vector<PackageFile> &files, const ModIndex &base, bool packageOnly,
                                      const std::shared_ptr<TemporaryPreviewStorage> &storage, const fs::path &game,
                                      const fs::path &data, std::stop_token token)
        {
            auto context = std::make_shared<PreviewResourceContext>();
            context->Game = fs::absolute(game);
            context->Package = payload;
            context->Storage = storage;
            context->Data = storage->Root() / "cache" / Path(context->Id);
            context->PackageOnly = packageOnly;
            if (!packageOnly)
                context->CatalogCache = fs::absolute(data) / "NativeCpp/resources";
            context->Index = base;
            context->Index.Files.clear();
            context->Index.PluginFiles.clear();
            context->Index.Plugins.clear();
            std::map<size_t, std::vector<const PackageFile *>, std::greater<size_t>> layers;
            auto parent = (payload / card.Relative).parent_path();
            for (auto &file : files)
            {
                CheckCancelled(token);
                auto depth = CommonDepth(parent, file.Path.parent_path());
                if (depth == file.Scope)
                    layers[depth].push_back(&file);
            }
            std::set<std::string> guids, assemblies, filenames, pluginGuids, roots;
            auto appendMods = [&](const std::vector<ModFileInfo> &mods)
            {
                for (auto &mod : NativeModSelection::Select(mods))
                    if (guids.insert(Lower(mod.Guid)).second)
                        context->Index.Files.push_back(mod);
            };
            auto appendPlugins = [&](std::vector<PluginFileInfo> plugins)
            {
                std::stable_sort(plugins.begin(), plugins.end(),
                                 [](auto &a, auto &b)
                                 {
                                     return PluginFileIndex::CompareVersions(a.Version, b.Version) > 0;
                                 });
                for (auto &plugin : plugins)
                {
                    auto name = Lower(Utf8(Path(plugin.Path).filename()));
                    if (filenames.contains(name) ||
                        (!plugin.AssemblyName.empty() && assemblies.contains(Lower(plugin.AssemblyName))) ||
                        std::any_of(plugin.Plugins.begin(), plugin.Plugins.end(),
                                    [&](auto &p)
                                    {
                                        return pluginGuids.contains(Lower(p.Guid));
                                    }))
                        continue;
                    filenames.insert(name);
                    if (!plugin.AssemblyName.empty())
                        assemblies.insert(Lower(plugin.AssemblyName));
                    for (auto &p : plugin.Plugins)
                    {
                        pluginGuids.insert(Lower(p.Guid));
                        context->Index.Plugins[p.Guid] = Utf8(Path(plugin.Path).filename());
                    }
                    context->Index.PluginFiles.push_back(std::move(plugin));
                }
            };
            for (auto &[depth, layer] : layers)
            {
                std::vector<ModFileInfo> mods;
                std::vector<PluginFileInfo> plugins;
                for (auto file : layer)
                {
                    context->Index.Priorities.emplace(file->Path, depth + 1);
                    if (file->Mod)
                        mods.push_back(*file->Mod);
                    if (file->Plugin)
                        plugins.push_back(*file->Plugin);
                    if (!file->Logical.empty())
                    {
                        context->Files.try_emplace(file->Logical, file->Path);
                        if (roots.insert(Lower(Utf8(file->Root))).second)
                            context->Roots.push_back(file->Root);
                    }
                }
                appendMods(mods);
                appendPlugins(std::move(plugins));
            }
            appendMods(base.Files);
            appendPlugins(base.PluginFiles);
            fs::create_directories(context->Data);
            return context;
        }
    }

    std::shared_ptr<TemporaryPreviewStorage> TemporaryPreviewStorage::Create(const fs::path &data)
    {
        auto storage = std::shared_ptr<TemporaryPreviewStorage>(new TemporaryPreviewStorage());
        auto parent = Extended(data) / "TemporaryPreview";
        SafeRoot(parent);
        fs::create_directories(parent);
        storage->root_ = parent / Path(NewId());
        Require(OwnedName(storage->root_), "临时会话标识无效。");
        Require(fs::create_directory(storage->root_), "无法创建临时预览目录。");
        auto handle = CreateFileW((storage->root_ / "session.lock").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                  CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        Require(handle != INVALID_HANDLE_VALUE, "无法锁定临时预览目录。");
        storage->lock_ = handle;
        DWORD written = 0;
        Require(WriteFile(handle, LockContents, sizeof(LockContents), &written, nullptr) &&
                    written == sizeof(LockContents),
                "无法写入临时预览目录标识。");
        return storage;
    }

    TemporaryPreviewStorage::~TemporaryPreviewStorage()
    {
        if (lock_)
            CloseHandle(static_cast<HANDLE>(lock_));
        if (!root_.empty())
            Cleanup(root_);
    }

    void TemporaryPreviewStorage::CleanAbandoned(const fs::path &data)
    {
        auto parent = Extended(data) / "TemporaryPreview";
        SafeRoot(parent);
        if (!fs::is_directory(parent))
            return;
        for (auto &entry : fs::directory_iterator(parent))
        {
            if (!entry.is_directory() || Reparse(entry.path()) || !OwnedName(entry.path()))
                continue;
            auto lockPath = entry.path() / "session.lock";
            if (Reparse(lockPath))
                continue;
            auto handle = CreateFileW(lockPath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (handle == INVALID_HANDLE_VALUE)
                continue;
            char marker[sizeof(LockContents)]{};
            DWORD read = 0;
            auto owned = ::ReadFile(handle, marker, sizeof(marker), &read, nullptr) && read == sizeof(marker) &&
                         std::equal(std::begin(marker), std::end(marker), std::begin(LockContents));
            CloseHandle(handle);
            if (owned)
                Cleanup(entry.path());
        }
    }

    std::optional<fs::path> TemporaryPreviewSession::CompanionRoot(const fs::path &card)
    {
        auto path = fs::absolute(card).lexically_normal();
        auto gender = path.parent_path();
        // 扁平角色包也可直接打开单张 PNG。仅匹配同目录的 mods，不向上查找可能属于其他包的素材。
        std::error_code ec;
        if (gender != gender.root_path() && !Reparse(gender) && !Reparse(gender / "mods") &&
            fs::is_directory(gender / "mods", ec) && !Installation(gender))
            return gender;
        for (int level = 0; level < 8; ++level)
        {
            auto sex = Lower(Utf8(gender.filename()));
            if ((sex == "female" || sex == "male") && Lower(Utf8(gender.parent_path().filename())) == "chara")
                break;
            if (gender.empty() || gender == gender.root_path())
                return {};
            gender = gender.parent_path();
        }
        auto chara = gender.parent_path(), userData = chara.parent_path();
        auto sex = Lower(Utf8(gender.filename()));
        if ((sex != "female" && sex != "male") || Lower(Utf8(chara.filename())) != "chara" ||
            Lower(Utf8(userData.filename())) != "userdata")
            return {};
        auto root = userData.parent_path();
        if (root == root.root_path())
            return {};
        for (auto p = path.parent_path(); p != root; p = p.parent_path())
            if (p.empty() || p == p.root_path() || Reparse(p))
                return {};
        if (Reparse(root) || Reparse(root / "mods") || !fs::is_directory(root / "mods") || Installation(root))
            return {};
        return root;
    }

    std::vector<fs::path> TemporaryPreviewSession::FolderCards(const fs::path &folder, std::stop_token cancellation)
    {
        std::vector<fs::path> paths;
        auto absolute = fs::absolute(folder).lexically_normal();
        Require(absolute != absolute.root_path(), "请选择具体的角色包文件夹。");
        CollectFolder(absolute, false, paths, cancellation, true);
        std::sort(paths.begin(), paths.end());
        return paths;
    }

    PreviewResources TemporaryPreviewSession::LibraryResources(const CardRecord &card, const fs::path &library,
                                                               const fs::path &data, std::stop_token token)
    {
        auto index = ReadCardPackage(library, card, token);
        if (!index)
            return {};
        auto context = std::make_shared<PreviewResourceContext>();
        context->PackageOnly = true;
        context->Game = fs::absolute(library);
        context->Package = context->Game / "Assets/CardMods";
        context->Storage = TemporaryPreviewStorage::Create(data);
        context->Data = context->Storage->Root() / "cache";
        context->Files = index->CardBundles;
        context->Index = std::move(*index);
        fs::create_directories(context->Data);
        return context;
    }

    PreviewResources TemporaryPreviewSession::CardResources(const CardRecord &card, const fs::path &library,
                                                            const fs::path &data, Progress progress,
                                                            std::stop_token token)
    {
        if (card.Path.empty())
            return {};
        if (auto stored = LibraryResources(card, library, data, token))
            return stored;
        auto path = Path(card.Path);
        if (Lower(Utf8(path.extension())) != ".png" || !CompanionRoot(path))
            return {};
        // 只打开角色包原位 PNG，保留调用方的卡片标识和编辑草稿。上下文持有临时缓存的生命周期。
        return Open(path, library, data, {}, {}, {}, progress, token)->Cards.at(0).Resources;
    }

    PreviewAdditions TemporaryPreviewSession::UnpackAdditions(std::span<const fs::path> inputs, const fs::path &data,
                                                             const fs::path &decoder, Progress progress,
                                                             std::stop_token token)
    {
        CheckCancelled(token);
        // 只在全部校验成功后转交目录租约。异常、取消时由本地对象回收解压内容。
        std::shared_ptr<TemporaryPreviewStorage> storage;
        std::vector<fs::path> paths;
        for (const auto &input : inputs)
        {
            CheckCancelled(token);
            auto ext = Lower(Utf8(input.extension()));
            Require(fs::is_regular_file(input), "补充素材不存在。");
            if (ext == ".zipmod" || ext == ".unity3d" || (ext == ".zip" && ZipArchive(input).Find("manifest.xml")))
            {
                paths.push_back(input);
                continue;
            }
            Require(ext == ".zip" || ext == ".7z" || ext == ".rar", "请选择 MOD、UnityFS 资源包或压缩包。");
            if (!storage)
                storage = TemporaryPreviewStorage::Create(data);
            auto target = storage->Root() / Path(NewId());
            ExtractPackage(input, target, decoder, {}, [&](uint64_t done, uint64_t total)
                           {
                               if (progress)
                                   progress({total ? int(1000.0 * done / total) : 0, 1000,
                                             "解压补充素材 " + Utf8(input.filename())});
                           }, token);
            auto previous = paths.size();
            for (const auto &entry : fs::recursive_directory_iterator(target))
            {
                CheckCancelled(token);
                auto &path = entry.path();
                Require(!Reparse(path), "补充包内不能包含链接。");
                if (!entry.is_regular_file())
                    continue;
                auto type = Lower(Utf8(path.extension()));
                // 含人物卡的合集必须按原目录分组，不能把多个角色的同名资源混到一起。
                if (type == ".png" && CardParser{}.Parse(path, token).Status == CardStatus::Valid)
                    throw std::runtime_error("压缩包包含人物卡。请直接临时预览该包，选中角色后连同素材入库。");
                if (type == ".zipmod" || type == ".unity3d" || (type == ".zip" && ZipArchive(path).Find("manifest.xml")))
                    paths.push_back(path);
            }
            Require(previous != paths.size(), "压缩包内未找到可补充的 MOD 或 UnityFS 文件。");
        }
        Require(!paths.empty(), "请选择要补充的素材。");
        return {std::move(paths), std::move(storage)};
    }

    ModIndex TemporaryPreviewSession::Companions(const TemporaryPreviewCard &item, std::stop_token token)
    {
        CheckCancelled(token);
        Require(item.Resources && item.Card.Status == CardStatus::Valid, "临时预览人物卡已失效。");
        auto &source = item.Resources->Index;
        ModIndex index;
        index.GamePath = source.GamePath;
        index.Complete = source.Complete;
        index.MigrationEnabled = source.MigrationEnabled;
        index.CardBundles = source.CardBundles;
        index.Priorities = source.Priorities;
        index.HairSubstitute = source.HairSubstitute;
        index.Outfit = source.Outfit;
        index.AccessoryChoices = source.AccessoryChoices;
        index.Warnings = source.Warnings;
        // 单张散卡只能携带它引用的共享素材，不能把整个共享目录固化到每一张卡。
        if (item.Resources->PackageOnly)
            index.Files = source.Files;
        else
        {
            auto paths = ReferencedModPaths(item.Card, source, token, item.Resources.get());
            for (const auto &file : source.Files)
                if (paths.contains(file.Path))
                    index.Files.push_back(file);
        }
        return index;
    }

    PreviewResources TemporaryPreviewSession::Supplement(const TemporaryPreviewCard &item,
                                                        const PreviewAdditions &additions, std::stop_token token)
    {
        CheckCancelled(token);
        auto index = Companions(item, token);
        auto [mods, bundles] = ReadCardAdditions(additions.Paths, token);
        std::erase_if(index.Files, [&](const auto &file) { return mods.contains(Lower(file.Guid)); });
        auto priority = index.NextPriority();
        for (const auto &[guid, data] : mods)
        {
            CheckCancelled(token);
            index.Files.push_back(ModDependencyService::ReadManifest(data.second));
            index.Priorities[data.second] = priority;
        }
        // 补充时重查逻辑缺口，允许修复上一次绑定的错误或损坏散包。
        auto previous = std::move(index.CardBundles);
        index.CardBundles.clear();
        auto matches = MatchCardBundles(item.Card, index, bundles, token);
        index.CardBundles = std::move(previous);
        auto result = std::make_shared<PreviewResourceContext>(*item.Resources);
        Require(result->Storage != nullptr, "临时预览目录已失效。");
        result->Id = NewId();
        result->Data = result->Storage->Root() / "cache" / Path(result->Id);
        result->PackageOnly = true;
        result->CatalogCache.clear();
        for (auto &[name, data] : matches)
        {
            result->Files[name] = index.CardBundles[name] = data.second;
            index.Priorities[data.second] = priority;
        }
        result->Index = std::move(index);
        if (additions.Storage)
            result->Supplements.push_back(additions.Storage);
        std::erase_if(result->Supplements, [&](const auto &storage)
        {
            for (const auto &mod : result->Index.Files)
                if (Within(Path(mod.Path), storage->Root()))
                    return false;
            for (const auto &[name, file] : result->Index.CardBundles)
                if (Within(file, storage->Root()))
                    return false;
            return true;
        });
        fs::create_directories(result->Data);
        return result;
    }

    std::shared_ptr<TemporaryPreviewSession> TemporaryPreviewSession::Open(
        const fs::path &source, const fs::path &game, const fs::path &data, const fs::path &decoder,
        const std::optional<ModIndex> &previous, const std::optional<std::wstring> &password, Progress progress,
        std::stop_token cancellation)
    {
        CheckCancelled(cancellation);
        bool folder = fs::is_directory(source);
        if (folder)
        {
            auto path = fs::absolute(source).lexically_normal();
            Require(path != path.root_path(), "请打开具体的角色包文件夹。");
        }
        Require(folder || fs::is_regular_file(source), "请选择角色卡、文件夹或压缩包。");
        auto extension = folder ? std::string{} : Lower(Utf8(source.extension()));
        Require(folder || extension == ".png" || extension == ".zip" || extension == ".7z" || extension == ".rar",
                "临时预览支持角色文件夹、PNG 角色卡及 ZIP、7Z、RAR 压缩包。");
        auto session = std::make_shared<TemporaryPreviewSession>();
        session->Source = fs::absolute(source);
        session->Storage = TemporaryPreviewStorage::Create(data);
        auto snapshots = session->Storage->Root() / "files";
        fs::create_directory(snapshots);
        auto payload = snapshots;
        std::vector<fs::path> paths;
        bool onDisk = folder || extension == ".png";
        if (onDisk)
        {
            if (progress)
                progress({0, 1000, "查找角色卡与配套 MOD"});
            auto full = Extended(source);
            if (folder)
            {
                payload = full;
                CollectFolder(payload, false, paths, cancellation);
                // 单独选择 UserData、chara 或性别子目录，仍匹配同一角色包的 mods。
                // 扩展的范围只包括素材。不能把用户未选中的其他性别、子目录中的 PNG 加入预览。
                for (size_t i = 0; i < paths.size(); ++i)
                {
                    CheckCancelled(cancellation);
                    if (Lower(Utf8(paths[i].extension())) != ".png")
                        continue;
                    auto root = CompanionRoot(paths[i]);
                    if (root && *root != full && Within(full, *root))
                    {
                        payload = *root;
                        CollectFolder(payload, true, paths, cancellation);
                        break;
                    }
                }
            }
            else
            {
                auto root = CompanionRoot(full);
                payload = root.value_or(full.parent_path());
                paths.push_back(full);
                if (root)
                    CollectFolder(payload, true, paths, cancellation);
            }
        }
        else
        {
            try
            {
                if (progress)
                    progress({0, 1000, "正在打开压缩包"});
                ExtractPackage(
                    source, payload, decoder, password,
                    [&](uint64_t completed, uint64_t total)
                    {
                        if (progress)
                            progress({total ? static_cast<int>(400.0 * completed / total) : 0, 1000,
                                      "正在解压临时预览资源"});
                    },
                    cancellation);
            }
            catch (...)
            {
                CheckCancelled(cancellation);
                throw;
            }
        }
        if (progress)
            progress({400, 1000, "整理临时预览文件"});
        if (!onDisk)
            for (auto &entry : fs::recursive_directory_iterator(payload))
            {
                CheckCancelled(cancellation);
                Require(!Reparse(entry.path()), "临时预览资源不能包含链接。");
                if (entry.is_regular_file())
                    paths.push_back(entry.path());
            }
        std::sort(paths.begin(), paths.end(),
                  [](auto &a, auto &b)
                  {
                      return Lower(Utf8(a)) < Lower(Utf8(b));
                  });
        CardParser parser;
        size_t ignored = 0;
        auto identify = ProgressRange(progress, 420, 550);
        std::vector<fs::path> cardParents;
        uint64_t copied = 0;
        for (size_t i = 0; i < paths.size(); ++i)
        {
            CheckCancelled(cancellation);
            auto &path = paths[i];
            if (Lower(Utf8(path.extension())) != ".png")
                continue;
            if (identify)
                identify({static_cast<int>(i), static_cast<int>(paths.size()), "识别包内角色卡"});
            auto card = parser.Parse(path, cancellation);
            if (card.Status != CardStatus::Valid)
            {
                ++ignored;
                continue;
            }
            if (onDisk)
            {
                auto bytes = ReadFile(path, 512ULL * 1024 * 1024, cancellation);
                copied += bytes.size();
                Require(copied <= 32ULL * 1024 * 1024 * 1024, "人物卡快照超出临时预览容量，请分批预览。");
                auto copy = snapshots / path.lexically_relative(payload);
                WriteAtomic(copy, bytes);
                card = parser.Parse(copy, cancellation);
                Require(card.Status == CardStatus::Valid, "建立快照时源人物卡发生变化。");
            }
            card.OriginalPath = extension == ".png" ? Utf8(source) : Utf8(path.lexically_relative(payload));
            card.CoverFile = Utf8(session->Storage->Root() / "covers" / Path(card.Id + ".png"));
            CardParser::CopyCover(Path(card.Path), card.PngLength, Path(card.CoverFile), cancellation);
            if (cardParents.empty() || cardParents.back() != path.parent_path())
                cardParents.push_back(path.parent_path());
            session->Cards.push_back({std::move(card), path.lexically_relative(payload), {}});
        }
        Require(!session->Cards.empty(),
                "未找到有效角色卡。普通图片、服装卡和损坏卡不能用于角色预览；普通嵌套压缩包请先解压。");
        if (ignored)
            session->Warnings.push_back("已跳过 " + std::to_string(ignored) + " 张普通图片、服装卡或无效卡。");
        std::vector<PackageFile> files;
        const bool independent = ResourceContext::Initialized(game);
        if (independent && onDisk && fs::is_directory(game / "Assets/CardMods"))
        {
            auto input = fs::absolute(source).lexically_normal();
            std::unique_ptr<CardRepository> records;
            if (fs::is_regular_file(data / "library.db"))
                records = std::make_unique<CardRepository>(data);
            for (auto &item : session->Cards)
            {
                auto file = folder ? input / item.Relative : input;
                if (!Within(file, game / "UserData/chara"))
                    continue;
                auto original = item.Card;
                original.Path = Utf8(file);
                if (records)
                    if (auto saved = records->FindByPath(file); saved && saved->Hash == original.Hash)
                        original.Id = saved->Id;
                item.Resources = LibraryResources(original, game, data, cancellation);
                if (!item.Resources)
                    continue;
                auto &messages = item.Resources->Index.Warnings;
                session->Warnings.insert(session->Warnings.end(), messages.begin(), messages.end());
            }
            if (std::all_of(session->Cards.begin(), session->Cards.end(),
                            [](auto &item)
                            {
                                return bool(item.Resources);
                            }))
            {
                if (progress)
                    progress({1000, 1000, "已匹配库内配套 MOD"});
                return session;
            }
        }
        auto index = ProgressRange(progress, 550, 700);
        for (size_t i = 0; i < paths.size(); ++i)
        {
            CheckCancelled(cancellation);
            PackageFile file;
            file.Path = paths[i];
            if (onDisk && Lower(Utf8(file.Path.extension())) == ".png")
                continue;
            Identify(file, payload);
            auto ext = Lower(Utf8(file.Path.extension()));
            if (independent && (ext == ".dll" || file.Logical.starts_with("abdata/") ||
                                file.Logical.starts_with("bepinex/") || file.Logical.starts_with("dhh_data/")))
                continue;
            if (index && i % 40 == 0)
                index({static_cast<int>(i), static_cast<int>(paths.size()), "索引包内预览资源"});
            if (ext == ".zipmod" || ext == ".zip")
            {
                try
                {
                    file.Mod = ModDependencyService::ReadManifest(file.Path);
                    if (!file.Mod->Compatible)
                        session->Warnings.push_back("跳过不兼容的 MOD：" + Utf8(file.Path.filename()));
                }
                catch (const std::exception &e)
                {
                    session->Warnings.push_back("无法作为 MOD 加载 " + Utf8(file.Path.filename()) + "：" + e.what() +
                                                "；普通嵌套压缩包请先解压。");
                }
            }
            else if (ext == ".7z" || ext == ".rar")
                session->Warnings.push_back("普通嵌套压缩包请先解压：" + Utf8(file.Path.filename()));
            if (file.Logical.starts_with("bepinex/plugins/") && ext == ".dll")
            {
                try
                {
                    file.Plugin = PluginFileIndex::Read(file.Path);
                }
                catch (const std::exception &e)
                {
                    session->Warnings.push_back("插件元数据读取失败：" + Utf8(file.Path.filename()) + "：" + e.what());
                }
            }
            auto parent = file.Path.parent_path();
            for (auto &cardParent : cardParents)
                file.Scope = std::max(file.Scope, CommonDepth(cardParent, parent));
            files.push_back(std::move(file));
        }
        // 有损坏或不兼容的配套文件也应保留包的边界，防止换成其他目录或旧索引中的同名 MOD。
        auto packaged = [&](const TemporaryPreviewCard &card)
        {
            if (card.Resources)
                return true;
            if (!independent)
                return false;
            auto parent = (payload / card.Relative).parent_path();
            return std::any_of(files.begin(), files.end(),
                               [&](auto &file)
                               {
                                   auto ext = Lower(Utf8(file.Path.extension()));
                                   bool companion =
                                       ext == ".zipmod" || (ext == ".zip" && file.Logical.starts_with("mods/"));
                                   return (companion || (file.Mod && file.Mod->Compatible)) &&
                                          file.Scope == CommonDepth(parent, file.Path.parent_path());
                               });
        };
        ModIndex base, empty;
        empty.GamePath = Utf8(game);
        empty.Complete = true;
        if (!std::all_of(session->Cards.begin(), session->Cards.end(), packaged))
        {
            if (progress)
                progress({700, 1000, "匹配独立库中的素材"});
            base = ModDependencyService::ScanTransient(game, previous ? &*previous : nullptr,
                                                       ProgressRange(progress, 700, 900), cancellation);
        }
        auto resolve = ProgressRange(progress, 900, 1000);
        int completed = 0;
        for (auto &card : session->Cards)
        {
            if (resolve)
                resolve({completed++, static_cast<int>(session->Cards.size()), "准备角色预览资源"});
            if (card.Resources)
                continue;
            bool isolated = packaged(card);
            card.Resources = ResourcesFor(payload, card, files, isolated ? empty : base, isolated, session->Storage,
                                          game, data, cancellation);
        }
        CheckCancelled(cancellation);
        if (progress)
            progress({1000, 1000, "临时预览资源已就绪"});
        return session;
    }
}
