#include "Library/StandaloneLibrary.h"
#include "Library/CardPackages.h"
#include "Mods/ModAssets.h"
#include <fstream>
#include <cmath>
#include <windows.h>
#include <algorithm>
#include <map>
#include <cctype>
#include <mutex>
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

        std::mutex packageLock;

        fs::path PathBinding(const fs::path &library, const CardRecord &card)
        {
            if (card.Path.empty())
                return {};
            // 库内按相对路径绑定，以便整库搬移。额外扫描目录只写路径摘要，不能把外部目录写进库。
            auto source = fs::absolute(Path(card.Path)).lexically_normal();
            auto relative = (Within(source, library / "UserData/chara") ||
                             Within(source, library / ".HS2ManagerTrash"))
                                ? RelativeTo(source, library).wstring()
                                : source.wstring();
            CharUpperBuffW(relative.data(), static_cast<DWORD>(relative.size()));
            auto key = Sha256({reinterpret_cast<const std::uint8_t *>(relative.data()),
                               relative.size() * sizeof(wchar_t)});
            return library / "Assets/CardMods/paths" / Path(key + ".json");
        }

        fs::path PackageManifest(const fs::path &library, const CardRecord &card)
        {
            if (library.empty() || !ResourceContext::Initialized(library))
                return {};
            auto root = library / "Assets/CardMods";
            // 路径绑定是明确的选版记录。换卡后数据库可能仍沿用同一个 ID，不能绕过内容校验。
            auto binding = PathBinding(library, card);
            if (!binding.empty() && fs::is_regular_file(binding))
            {
                NoLinks(binding);
                auto link = Json::parse(ReadFile(binding, 4096));
                auto id = link.value("id", "");
                if (!HexKey(id, 32))
                    return {};
                auto hash = card.Hash.empty() ? HashFile(Path(card.Path)) : card.Hash;
                if (link.value("hash", "") != hash)
                    return {};
                auto set = root / "sets" / Path(id + ".json");
                NoLinks(set);
                auto owner = root / "owners" / set.filename();
                NoLinks(owner);
                if (fs::is_regular_file(owner) && Json::parse(ReadFile(owner, 4096)).value("path", "") !=
                                                      Utf8(binding.stem()))
                    return {};
                return set;
            }
            if (HexKey(card.Id, 32))
            {
                auto file = root / "sets" / Path(card.Id + ".json");
                if (fs::is_regular_file(file))
                {
                    NoLinks(file);
                    // 旧版清单只有 ID，工程快照也只持有 ID。已绑定路径的新清单禁止跨路径回退。
                    if (!binding.empty() && fs::is_regular_file(root / "owners" / file.filename()))
                        return {};
                    return file;
                }
            }
            if (card.Path.empty() || !HexKey(card.Hash, 64) || !Within(Path(card.Path), library / "UserData/chara"))
                return {};
            // 兼容尚无路径绑定的旧索引。相同 PNG 有多个不同版本时，哈希不具备选择能力。
            auto conflict = root / "ambiguous" / Path(card.Hash + ".json");
            NoLinks(conflict);
            if (fs::is_regular_file(conflict))
                return {};
            auto bound = root / "bound" / Path(card.Hash + ".json");
            NoLinks(bound);
            if (fs::is_regular_file(bound))
                return {};
            auto file = root / "cards" / Path(card.Hash + ".json");
            if (!fs::is_regular_file(file))
                return {};
            NoLinks(file);
            return file;
        }

        // 调用方持有 packageLock。只在存在旧关联或旧版哈希索引时才需要写失效标记。
        void ClearPath(const fs::path &library, const CardRecord &card)
        {
            auto binding = PathBinding(library, card);
            if (binding.empty())
                return;
            auto root = library / "Assets/CardMods";
            if (fs::is_regular_file(binding) ||
                (HexKey(card.Id, 32) && fs::is_regular_file(root / "sets" / Path(card.Id + ".json"))) ||
                (HexKey(card.Hash, 64) && fs::is_regular_file(root / "cards" / Path(card.Hash + ".json"))))
            {
                NoLinks(binding);
                WriteJson(binding, {{"moved", true}});
            }
        }

        void BindPackage(const fs::path &library, const CardRecord &card, const Json &manifest,
                         std::string_view previousHash = {}, const fs::path &previous = {})
        {
            if (!HexKey(card.Id, 32) || !HexKey(card.Hash, 64))
                throw std::runtime_error("配套 MOD 关联标识无效");
            auto root = library / "Assets/CardMods";
            auto set = root / "sets" / Path(card.Id + ".json");
            auto byHash = root / "cards" / Path(card.Hash + ".json");
            NoLinks(set);
            NoLinks(byHash);
            std::lock_guard guard(packageLock);
            if (card.Path.empty())
            {
                // 工程快照只有自己的 ID，不能反向改变同内容 PNG 的默认关联。
                WriteJson(set, manifest);
                return;
            }
            auto path = PathBinding(library, card);
            NoLinks(path);
            auto id = card.Id;
            auto key = !previous.empty() && fs::is_regular_file(previous) ? previous : path;
            NoLinks(key);
            if (fs::is_regular_file(key))
            {
                auto link = Json::parse(ReadFile(key, 4096));
                auto current = link.value("id", "");
                auto hash = link.value("hash", "");
                // 重新扫描会分配新 ID。相同文件沿用原专属版本，另存、换卡各自独立。
                if (HexKey(current, 32) && (hash == card.Hash || (!previousHash.empty() && hash == previousHash)))
                    id = current;
                else if (current == id)
                    id = NewId();
            }
            auto owner = root / "owners" / Path(id + ".json");
            NoLinks(owner);
            if (fs::is_regular_file(owner))
            {
                auto prior = Json::parse(ReadFile(owner, 4096)).value("path", "");
                if (prior != Utf8(path.stem()) && prior != Utf8(key.stem()))
                {
                    id = NewId();
                    owner = root / "owners" / Path(id + ".json");
                    NoLinks(owner);
                }
            }
            set = root / "sets" / Path(id + ".json");
            NoLinks(set);
            auto conflict = root / "ambiguous" / Path(card.Hash + ".json");
            NoLinks(conflict);
            if (!fs::exists(byHash))
            {
                // 新建的哈希索引仅供迁移及恢复。无路径绑定的新副本不能继承他人的私有素材。
                auto bound = root / "bound" / Path(card.Hash + ".json");
                NoLinks(bound);
                WriteJson(bound, {{"scoped", true}});
                WriteJson(byHash, manifest);
            }
            else if (!fs::exists(conflict) &&
                     Json::parse(ReadFile(byHash, 4 * 1024 * 1024), nullptr, false) != manifest)
                WriteJson(conflict, {{"ambiguous", true}});
            WriteJson(set, manifest);
            WriteJson(owner, {{"path", Utf8(path.stem())}});
            // 新路径在完整清单可读后才生效，重放未完成操作时不需要重新打开原 MOD。
            WriteJson(path, {{"id", id}, {"hash", card.Hash}});
        }

        std::map<int, AccessoryChoice> ReadChoices(const Json &manifest)
        {
            std::map<int, AccessoryChoice> result;
            if (!manifest.contains("accessories"))
                return result;
            const auto &rows = manifest.at("accessories");
            if (!rows.is_array() || rows.size() > 4096)
                throw std::runtime_error("配饰指定列表无效。");
            for (const auto &row : rows)
            {
                auto number = [&](const char *key, int max)
                {
                    const auto &n = row.at(key);
                    if (!n.is_number_integer() || n < 0 || n > max)
                        throw std::runtime_error("配饰指定编号无效。");
                    return n.get<int>();
                };
                AccessoryChoice choice{number("category", 363), number("id", INT_MAX), row.at("guid").get<std::string>()};
                if (choice.Category < 351 || choice.Id == 99999999 || choice.Guid.empty() || choice.Guid.size() > 1024 ||
                    !result.emplace(number("slot", 4095), choice).second)
                    throw std::runtime_error("配饰指定记录无效。");
            }
            return result;
        }

        void WriteChoices(Json &manifest, const std::map<int, AccessoryChoice> &choices)
        {
            manifest.erase("accessories");
            for (auto &[slot, c] : choices)
                manifest["accessories"].push_back({{"slot", slot}, {"category", c.Category}, {"id", c.Id}, {"guid", c.Guid}});
        }

        OutfitPreferences ReadOutfit(const Json &manifest)
        {
            if (!manifest.contains("outfit"))
                return {};
            auto &item = manifest.at("outfit");
            auto style = [&](const char *name)
            {
                auto &n = item.at(name);
                if (!n.is_number_integer() || n < 0 || n > 4)
                    throw std::runtime_error("独立服饰版型无效。");
                return n.get<int>();
            };
            const auto height = item.at("height").get<double>();
            if (!std::isfinite(height) || height < 0 || height > 3)
                throw std::runtime_error("鞋跟校正应在 0 到 3 个场景单位之间。");
            int bottom = item.contains("bottom") ? style("bottom") : 0;
            if (bottom > 3)
                throw std::runtime_error("独立下装版型无效。");
            return {style("style"), style("shoes"), item.at("enabled").get<bool>(), float(height), bottom};
        }

        void WriteOutfit(Json &manifest, const OutfitPreferences &settings)
        {
            if (settings == OutfitPreferences{})
                manifest.erase("outfit");
            else
                manifest["outfit"] = {{"style", settings.Style}, {"shoes", settings.Shoes},
                                      {"enabled", settings.CorrectHeight}, {"height", settings.Height},
                                      {"bottom", settings.Bottom}};
        }

        void ValidatePackage(const Json &manifest)
        {
            if (manifest.value("version", 0) != 1 || !manifest.contains("mods") || !manifest.at("mods").is_array() ||
                manifest.at("mods").size() > 16384)
                throw std::runtime_error("配套 MOD 索引格式无效");
            for (auto &key : manifest.at("mods"))
                if (!key.is_string() || !HexKey(key.get_ref<const std::string &>(), 64))
                    throw std::runtime_error("配套 MOD 标识无效");
            ReadChoices(manifest);
            ReadOutfit(manifest);
            auto hair = manifest.value("hair", "");
            if (hair.size() > 64 || hair.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != hair.npos ||
                (manifest.contains("migration") && !manifest.at("migration").is_boolean()) ||
                (manifest.contains("shared") && !manifest.at("shared").is_boolean()))
                throw std::runtime_error("配套资源选项无效。");
            if (manifest.contains("priorities"))
            {
                auto &priorities = manifest.at("priorities");
                if (!priorities.is_object() || priorities.size() > 20480)
                    throw std::runtime_error("配套资源优先级列表无效。");
                for (auto &[key, value] : priorities.items())
                    if (!HexKey(key, 64) || !value.is_number_unsigned() || value > 1000000)
                        throw std::runtime_error("配套资源优先级无效。");
            }
            if (manifest.contains("bundles"))
            {
                auto &bundles = manifest.at("bundles");
                if (!bundles.is_object() || bundles.size() > 4096)
                    throw std::runtime_error("配套资源包列表无效。");
                for (auto &[name, value] : bundles.items())
                    if (!name.starts_with("abdata/") || !name.ends_with(".unity3d") ||
                        name.find("..") != name.npos || name.find_first_of(":\\") != name.npos ||
                        !value.is_string() || !HexKey(value.get_ref<const std::string &>(), 64))
                        throw std::runtime_error("配套资源包索引无效。");
            }
        }

        Json PackageContents(const fs::path &file, std::stop_token token)
        {
            auto manifest = Json::parse(ReadFile(file, 4 * 1024 * 1024, token));
            ValidatePackage(manifest);
            return manifest;
        }
    }

    fs::path CardPackageRoot(const fs::path &path)
    {
        auto dir = path.lexically_normal().parent_path();
        while (dir.has_relative_path())
        {
            fs::path library;
            if (!_wcsicmp(dir.filename().c_str(), L"chara") &&
                !_wcsicmp(dir.parent_path().filename().c_str(), L"UserData"))
                library = dir.parent_path().parent_path();
            else if (!_wcsicmp(dir.filename().c_str(), L".HS2ManagerTrash"))
                library = dir.parent_path();
            if (!library.empty() && ResourceContext::Initialized(library))
                return library;
            dir = dir.parent_path();
        }
        return {};
    }

    Json SnapshotCardPackage(const fs::path &library, const CardRecord &source)
    {
        std::lock_guard guard(packageLock);
        auto file = PackageManifest(library, source);
        return file.empty() ? Json::object() : PackageContents(file, {});
    }

    void DetachCardPackage(const fs::path &library, const CardRecord &source)
    {
        if (ResourceContext::Initialized(library) && !source.Path.empty() && !fs::exists(Path(source.Path)))
        {
            std::lock_guard guard(packageLock);
            ClearPath(library, source);
        }
    }

    void CommitCardPackage(const fs::path &library, const FileOperationRecord &operation, const CardRecord &saved)
    {
        if (!ResourceContext::Initialized(library) || operation.Package.is_null())
            return;
        if (!operation.Package.is_object() || saved.Path.empty() || saved.Hash != operation.Hash ||
            !SamePath(Path(saved.Path), Path(operation.Destination)))
            throw std::runtime_error("待恢复的配套资源与人物卡不符");
        bool edit = operation.Kind == "EditOverwrite" || operation.Kind == "EditRestore";
        bool moving = operation.Kind == "Move" || operation.Kind == "Rename" || operation.Kind == "Quarantine" ||
                      operation.Kind == "Restore";
        auto old = saved;
        old.Path = operation.Source;
        if (!operation.Package.empty())
        {
            ValidatePackage(operation.Package);
            auto previousHash = edit ? std::string_view(operation.ExpectedSourceHash) : std::string_view{};
            BindPackage(library, saved, operation.Package, previousHash, moving ? PathBinding(library, old) : fs::path{});
        }
        else
        {
            std::lock_guard guard(packageLock);
            ClearPath(library, saved);
        }
        if (moving)
            DetachCardPackage(library, old);
    }

    size_t StoreCardPackage(const fs::path &library, const CardRecord &card, const ModIndex &mods,
                            std::stop_token token, Json *staged)
    {
        if (!ResourceContext::Initialized(library) || !HexKey(card.Id, 32) || !HexKey(card.Hash, 64))
            throw std::runtime_error("无法将配套 MOD 关联到独立库");
        if (staged)
            *staged = Json::object();
        auto root = library / "Assets/CardMods";
        Json hashes = Json::array();
        std::map<std::string, size_t> priorities;
        auto remember = [&](const std::string &hash, const fs::path &source)
        {
            if (auto priority = mods.Priority(source))
                priorities[hash] = std::max(priorities[hash], priority);
        };
        std::set<std::string> unique;
        for (auto &file : mods.Files)
        {
            CheckCancelled(token);
            if (!file.Compatible || file.Guid.empty() || !file.Error.empty())
                continue;
            auto source = Path(file.Path);
            auto hash = HashFile(source, token);
            remember(hash, source);
            if (unique.insert(hash).second)
            {
                Copy(source, root / "files" / Path(hash + ".zipmod"), token, hash);
                hashes.push_back(hash);
            }
        }
        Json manifest{{"version", 1}, {"mods", hashes}};
        WriteChoices(manifest, mods.AccessoryChoices);
        WriteOutfit(manifest, mods.Outfit);
        if (!mods.HairSubstitute.empty())
            manifest["hair"] = mods.HairSubstitute;
        for (auto &[name, source] : mods.CardBundles)
        {
            CheckCancelled(token);
            auto hash = HashFile(source, token);
            Copy(source, root / "bundles" / Path(hash + ".unity3d"), token, hash);
            manifest["bundles"][name] = hash;
            remember(hash, source);
        }
        // 空表也要保留。散卡入库时，因明确 GUID 而带入的共享包不能成为无 GUID 配饰的来源。
        manifest["priorities"] = priorities;
        if (!mods.MigrationEnabled)
            manifest["migration"] = false;
        if (hashes.empty() && !manifest.contains("bundles") && !manifest.contains("hair") &&
            mods.AccessoryChoices.empty() && !manifest.contains("outfit") && !card.Path.empty())
            return 0;
        CheckCancelled(token);
        ValidatePackage(manifest);
        if (staged)
            *staged = std::move(manifest);
        else
            BindPackage(library, card, manifest);
        return hashes.size();
    }

    namespace
    {
        Json CurrentPackage(const fs::path &library, CardRecord &card, std::stop_token token)
        {
            if (!ResourceContext::Initialized(library) || !HexKey(card.Id, 32) || card.Path.empty())
                throw std::runtime_error("请先将人物卡加入独立资料库。");
            auto hash = HashFile(Path(card.Path), token);
            if (!card.Hash.empty() && card.Hash != hash)
                throw std::runtime_error("人物卡已在外部更改，请刷新资料库后重试。");
            card.Hash = hash;
            auto file = PackageManifest(library, card);
            if (file.empty())
                return {{"version", 1}, {"mods", Json::array()}, {"shared", true}};
            return PackageContents(file, token);
        }

        std::string LowerGuid(std::string value)
        {
            for (char &c : value)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return value;
        }

        // 只修复本程序按内容散列保存的副本。损坏字节移入独立备份，用户原文件始终只读。
        void StoreSupplement(const fs::path &source, const fs::path &target, std::stop_token token,
                             const std::string &hash)
        {
            NoLinks(target);
            if (!fs::exists(target) || HashFile(target, token) == hash)
            {
                if (!fs::exists(target))
                    Copy(source, target, token, hash);
                return;
            }
            auto backup = target.parent_path().parent_path() / "damaged" / Path(hash + "-" + NewId() + ".bak");
            auto staging = target.parent_path() / Path(".repair-" + NewId() + ".tmp");
            NoLinks(backup);
            fs::create_directories(backup.parent_path());
            Copy(source, staging, token, hash);
            if (!ReplaceFileW(NativeFilePath(target).c_str(), NativeFilePath(staging).c_str(),
                              NativeFilePath(backup).c_str(), REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr))
            {
                auto error = GetLastError();
                std::error_code ignored;
                fs::remove(staging, ignored);
                throw std::system_error(error, std::system_category(), "无法修复配套素材副本。");
            }
        }

        void VerifyStoredMod(const fs::path &path, const std::string &key, std::stop_token token)
        {
            // 缓存已校验的文件戳，避免每次预览和编辑重复读取大包。
            static std::mutex mutex;
            static std::map<fs::path, std::pair<std::int64_t, std::uintmax_t>> verified;
            auto stamp = std::make_pair(ModifiedTicks(path), fs::file_size(path));
            {
                std::lock_guard lock(mutex);
                if (auto found = verified.find(path); found != verified.end() && found->second == stamp)
                    return;
            }
            if (HashFile(path, token) != key || stamp.first != ModifiedTicks(path))
                throw std::runtime_error("配套 MOD 校验不符，请重新补充完整文件。");
            std::lock_guard lock(mutex);
            if (verified.size() >= 4096)
                verified.clear();
            verified[path] = stamp;
        }
    }

    CardAdditions ReadCardAdditions(std::span<const fs::path> additions, std::stop_token token)
    {
        CheckCancelled(token);
        if (additions.empty())
            throw std::runtime_error("请选择要补充的 MOD。");
        CardAdditions result;
        auto &chosen = result.Mods;
        auto include = [&](const fs::path &path)
        {
            CheckCancelled(token);
            auto mod = ModDependencyService::ReadManifest(path);
            if (!mod.Compatible || mod.Guid.empty() || !mod.Error.empty())
                throw std::runtime_error("不是兼容的 MOD：" + Utf8(path.filename()));
            auto guid = LowerGuid(mod.Guid);
            auto hash = HashFile(path, token);
            if (chosen.contains(guid) && chosen.at(guid).first != hash)
                throw std::runtime_error("同时选择了多个版本，请只保留一个：" + mod.Guid);
            chosen[guid] = {hash, path};
        };
        for (auto &file : additions)
            if (LowerGuid(Utf8(file.extension())) == ".unity3d")
                result.Bundles.push_back(file);
            else
                include(file);
        return result;
    }

    CardAssetFiles MatchCardBundles(const CardRecord &card, const ModIndex &index,
                                   std::span<const fs::path> bundles, std::stop_token token,
                                   std::vector<std::string> *warnings)
    {
        CheckCancelled(token);
        if (bundles.empty())
            return {};
        std::set<std::string> needed;
        auto requireBundle = [&](std::string name)
        {
            name = LowerGuid(name);
            std::replace(name.begin(), name.end(), '\\', '/');
            if (!name.starts_with("abdata/"))
                name.insert(0, "abdata/");
            if (name.ends_with(".unity3d") && name.find("..") == name.npos &&
                name.find(':') == name.npos && name.find("//") == name.npos)
                needed.insert(std::move(name));
        };
        for (auto &r : InspectModReferences(card, index, token))
        {
            if (r.State == ResourceState::MissingBundle)
                requireBundle(r.Bundle);
            if (!r.TextureBundle.empty() && r.TextureProvider.empty())
                requireBundle(r.TextureBundle);
        }
        std::map<std::string, std::vector<fs::path>> candidates;
        for (auto &file : bundles)
        {
            CheckCancelled(token);
            auto filename = LowerGuid(Utf8(file.filename()));
            // 保留源路径中已有的 abdata 层级，不能用其它子目录下的同名文件冒充。
            auto full = LowerGuid(Utf8(file.lexically_normal()));
            std::replace(full.begin(), full.end(), '\\', '/');
            auto prefix = full.rfind("/abdata/");
            std::string match;
            for (auto &name : needed)
                if (prefix == full.npos ? name.ends_with("/" + filename) : name == full.substr(prefix + 1))
                {
                    if (!match.empty())
                    {
                        auto message = "资源路径有歧义，请补充完整的 MOD 包：" + filename;
                        if (!warnings)
                            throw std::runtime_error(message);
                        warnings->push_back(message);
                        match.clear();
                        break;
                    }
                    match = name;
                }
            if (match.empty())
            {
                if (warnings)
                    continue;
                throw std::runtime_error("此卡没有对应的缺包记录：" + filename);
            }
            auto &group = candidates[match];
            if (warnings && !group.empty())
            {
                auto rank = index.Priority(file), previous = index.Priority(group.front());
                if (rank < previous)
                    continue;
                if (rank > previous)
                    group.clear();
            }
            group.push_back(file);
        }
        CardAssetFiles attached;
        for (const auto &[match, group] : candidates)
        {
            try
            {
                for (const auto &file : group)
                {
                    CheckCancelled(token);
                    std::ifstream stream(fs::path(NativeFilePath(file)), std::ios::binary);
                    char signature[8]{};
                    if (!stream.read(signature, sizeof(signature)) ||
                        std::string_view(signature, 8) != std::string_view("UnityFS\0", 8))
                        throw std::runtime_error("资源包格式无效：" + Utf8(file.filename()));
                    auto hash = HashFile(file, token);
                    if (attached.contains(match) && attached.at(match).first != hash)
                        throw std::runtime_error("同一路径存在多份不同资源：" + match);
                    attached[match] = {hash, file};
                }
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &e)
            {
                if (!warnings)
                    throw;
                attached.erase(match);
                warnings->push_back(e.what());
            }
        }
        return attached;
    }

    size_t SupplementCardPackage(const fs::path &library, CardRecord card, std::span<const fs::path> additions,
                                 const ModIndex *companions, std::stop_token token)
    {
        auto manifest = CurrentPackage(library, card, token);
        auto [chosen, bundles] = ReadCardAdditions(additions, token);
        auto folder = library / "Assets/CardMods/files";
        auto count = chosen.size();
        auto priorities = manifest.value("priorities", std::map<std::string, size_t>{});
        if (!manifest.contains("priorities") && !manifest.value("shared", false))
            for (const auto &key : manifest.at("mods"))
                priorities[key.get<std::string>()] = 1;
        size_t rank = 1;
        for (auto &[key, value] : priorities)
            rank = std::max(rank, value + 1);
        if (companions)
            rank = std::max(rank, companions->NextPriority());
        for (const auto &[guid, data] : chosen)
            priorities[data.first] = rank;
        if (companions && manifest.at("mods").empty())
        {
            for (auto &file : NativeModSelection::Select(companions->Files))
            {
                auto guid = LowerGuid(file.Guid);
                if (!chosen.contains(guid))
                {
                    auto source = Path(file.Path);
                    auto hash = HashFile(source, token);
                    chosen.emplace(guid, std::pair{hash, source});
                    if (auto priority = companions->Priority(source))
                        priorities[hash] = priority;
                }
            }
            manifest.erase("shared");
            manifest["migration"] = companions->MigrationEnabled;
        }
        std::set<std::string> hashes;
        for (auto &[guid, item] : chosen)
        {
            auto &[hash, path] = item;
            StoreSupplement(path, folder / Path(hash + ".zipmod"), token, hash);
            hashes.insert(hash);
        }
        for (auto &item : manifest.at("mods"))
        {
            CheckCancelled(token);
            auto key = item.get<std::string>();
            auto path = folder / Path(key + ".zipmod");
            NoLinks(path);
            if (hashes.contains(key))
                continue;
            try
            {
                auto mod = ModDependencyService::ReadManifest(path);
                if (chosen.contains(LowerGuid(mod.Guid)))
                    continue;
            }
            catch (const std::exception &)
            {
                // 旧包丢失时仍保留原关联及其诊断，不能因为补充其它素材而静默删除。
            }
            hashes.insert(key);
        }
        manifest["mods"] = hashes;
        // 仅将用户逐个明确选择的散包绑定到本卡实际缺失的清单路径，不枚举来源目录。
        // 若同名文件对应多个不同的逻辑路径，禁止按文件名任意选择。
        if (!bundles.empty())
        {
            ModIndex index;
            index.Complete = true;
            index.MigrationEnabled = manifest.value("migration", true);
            for (auto &key : hashes)
            {
                auto file = folder / Path(key + ".zipmod");
                if (fs::exists(file))
                {
                    index.Files.push_back(ModDependencyService::ReadManifest(file));
                    if (priorities.contains(key))
                        index.Priorities[file] = priorities.at(key);
                }
            }
            if (manifest.value("shared", false))
            {
                auto shared = ModDependencyService::ScanTransient(library, nullptr, {}, token);
                for (auto &file : NativeModSelection::Select(shared.Files))
                    if (std::none_of(index.Files.begin(), index.Files.end(), [&](auto &own)
                        { return LowerGuid(own.Guid) == LowerGuid(file.Guid); }))
                        index.Files.push_back(std::move(file));
            }
            auto attached = MatchCardBundles(card, index, bundles, token);
            for (auto &[match, data] : attached)
            {
                auto &[hash, file] = data;
                StoreSupplement(file, folder.parent_path() / "bundles" / Path(hash + ".unity3d"), token, hash);
                manifest["bundles"][match] = hash;
                priorities[hash] = rank;
            }
            count += attached.size();
        }
        std::set<std::string> active = hashes;
        if (manifest.contains("bundles"))
            for (auto &value : manifest.at("bundles"))
                active.insert(value.get<std::string>());
        std::erase_if(priorities, [&](auto &item) { return !active.contains(item.first); });
        // 只记录相对层级，不把用户路径写进卡的清单。反复替换同一包不会无限提升数值。
        std::map<size_t, size_t> layers;
        for (auto &[key, value] : priorities)
            layers.emplace(value, 0);
        size_t ordinal = 0;
        for (auto &[value, number] : layers)
            number = ++ordinal;
        for (auto &[key, value] : priorities)
            value = layers.at(value);
        manifest["priorities"] = priorities;
        ValidatePackage(manifest);
        CheckCancelled(token);
        BindPackage(library, card, manifest);
        return count;
    }

    OutfitPreferences ReadOutfitPreferences(const fs::path &library, const CardRecord &card, std::stop_token token)
    {
        auto file = PackageManifest(library, card);
        return file.empty() ? OutfitPreferences{} : ReadOutfit(PackageContents(file, token));
    }

    void SaveOutfitPreferences(const fs::path &library, CardRecord card, const OutfitPreferences &settings,
                               std::stop_token token)
    {
        auto manifest = CurrentPackage(library, card, token);
        if (ReadOutfit(manifest) == settings)
            return;
        WriteOutfit(manifest, settings);
        ValidatePackage(manifest);
        CheckCancelled(token);
        BindPackage(library, card, manifest);
    }

    void SaveAccessoryChoice(const fs::path &library, CardRecord card, int slot,
                             const std::optional<AccessoryChoice> &choice, std::stop_token token)
    {
        auto manifest = CurrentPackage(library, card, token);
        auto choices = ReadChoices(manifest);
        if (choice)
        {
            auto index = ReadCardPackage(library, card, token);
            if (!index)
                throw std::runtime_error("请先为此卡补充配饰 MOD。");
            index->AccessoryChoices[slot] = *choice;
            const auto records = InspectModReferences(card, *index, token);
            if (std::none_of(records.begin(), records.end(), [&](const ResourceResolution &item)
                {
                    return item.Role == "accessory" && item.Slot == slot && item.Original.Guid.empty() &&
                           item.Original.Slot == 99999999 && item.Original.Category == choice->Category &&
                           item.ResolvedGuid == choice->Guid && item.ResolvedId == choice->Id;
                }))
                throw std::runtime_error("配饰与该槽位或本卡的素材不匹配。");
            choices[slot] = *choice;
        }
        else if (!choices.erase(slot))
            return;
        WriteChoices(manifest, choices);
        ValidatePackage(manifest);
        CheckCancelled(token);
        BindPackage(library, card, manifest);
    }

    void SaveHairSubstitute(const fs::path &library, CardRecord card, std::string mesh, std::stop_token token)
    {
        auto manifest = CurrentPackage(library, card, token);
        if (mesh.empty())
            manifest.erase("hair");
        else
        {
            if (mesh.size() > 64 || mesh.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != mesh.npos)
                throw std::runtime_error("替代发型标识无效。");
            manifest["hair"] = mesh;
        }
        CheckCancelled(token);
        BindPackage(library, card, manifest);
    }

    std::string ReadHairSubstitute(const fs::path &library, const CardRecord &card, std::stop_token token)
    {
        auto file = PackageManifest(library, card);
        return file.empty() ? std::string() : PackageContents(file, token).value("hair", "");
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
        index.HairSubstitute = files.value("hair", "");
        index.Outfit = ReadOutfit(files);
        index.AccessoryChoices = ReadChoices(files);
        index.MigrationEnabled = files.value("migration", true);
        auto priority = [&](const fs::path &path, const std::string &key)
        {
            if (files.contains("priorities") && files.at("priorities").contains(key))
                index.Priorities[path] = files.at("priorities").at(key).get<size_t>();
            else if (!files.contains("priorities") && !files.value("shared", false))
                index.Priorities[path] = 1; // 旧版已经隔离的角色整包。
        };
        if (files.contains("bundles"))
            for (auto &[name, value] : files.at("bundles").items())
            {
                CheckCancelled(token);
                auto key = value.get<std::string>();
                auto path = root / "bundles" / Path(key + ".unity3d");
                try
                {
                    NoLinks(path);
                    VerifyStoredMod(path, key, token);
                    index.CardBundles[name] = path;
                    priority(path, key);
                }
                catch (const Cancelled &)
                {
                    throw;
                }
                catch (const std::exception &e)
                {
                    index.Complete = false;
                    index.Warnings.push_back("单卡补充资源不可用 " + name + " · " + e.what());
                }
            }
        std::set<std::string> seen;
        for (auto &item : files.at("mods"))
        {
            CheckCancelled(token);
            auto key = item.get<std::string>();
            if (!seen.insert(key).second)
                continue;
            auto path = root / "files" / Path(key + ".zipmod");
            try
            {
                NoLinks(path);
                VerifyStoredMod(path, key, token);
                auto mod = ModDependencyService::ReadManifest(path);
                if (!mod.Compatible || !mod.Error.empty() || mod.Guid.empty())
                    throw std::runtime_error(mod.Error.empty() ? "清单无效或不兼容" : mod.Error);
                priority(path, key);
                index.Files.push_back(std::move(mod));
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &e)
            {
                index.Complete = false;
                index.Warnings.push_back("配套 MOD 不可用 " + key.substr(0, 12) + " · " + e.what());
            }
        }
        if (files.value("shared", false))
        {
            auto shared = ModDependencyService::ScanTransient(library, nullptr, {}, token);
            std::set<std::string> guids;
            for (auto &file : index.Files)
                guids.insert(LowerGuid(file.Guid));
            // 先用私有版本覆盖同 GUID 共享版本，再解析跨包的迁移、模型和发丝纹理。
            // 私有素材即使在本次穿戴中未显示，也须保留以便后续换装。
            size_t privateCount = index.Files.size();
            for (auto &file : NativeModSelection::Select(shared.Files))
                if (!guids.contains(LowerGuid(file.Guid)))
                    index.Files.push_back(std::move(file));
            index.MigrationEnabled = shared.MigrationEnabled;
            auto required = ReferencedModPaths(card, index, token);
            auto first = index.Files.begin() + privateCount;
            index.Files.erase(std::remove_if(first, index.Files.end(), [&](const auto &file)
                                             { return !required.contains(file.Path); }), index.Files.end());
            index.Complete &= shared.Complete;
            index.Warnings.insert(index.Warnings.end(), shared.Warnings.begin(), shared.Warnings.end());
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

    bool ResourceContext::Installation(const fs::path &directory)
    {
        if (directory.empty())
            return false;
        for (auto marker : {"HoneySelect2.exe", "HoneySelect2_Data", "StudioNEOV2.exe", "StudioNEOV2_Data", "abdata"})
            if (fs::exists(directory / marker))
                return true;
        return false;
    }

    bool ResourceContext::InsideInstallation(fs::path directory)
    {
        directory = fs::absolute(directory).lexically_normal();
        while (directory != directory.root_path())
        {
            if (Installation(directory))
                return true;
            directory = directory.parent_path();
        }
        return false;
    }

    void ResourceContext::VerifyResources(std::stop_token token) const
    {
        // 清单解析、文件缺失和校验不符共用恢复提示。取消不应误报为文件损坏。
        auto file = Builtin / "manifest.json";
        try
        {
            CheckCancelled(token);
            auto manifest = Json::parse(ReadFile(file, 4096, token));
            if (manifest.at("version") != 1 || !manifest.at("files").is_object())
                throw std::runtime_error("清单版本或格式不兼容");
            for (auto name : {"character.hsm", "male.png", "female.png", "classdata.tpk"})
            {
                const auto expected = manifest.at("files").at(name).get<std::string>();
                if (!HexKey(expected, 64))
                    throw std::runtime_error(std::string("清单中的校验值无效，涉及 ") + name);
                file = std::string_view(name) == "classdata.tpk" ? Builtin.parent_path().parent_path() / name
                                                               : Builtin / name;
                if (HashFile(file, token) != expected)
                    throw std::runtime_error("SHA-256 校验不符");
                file = Builtin / "manifest.json";
            }
        }
        catch (const Cancelled &)
        {
            throw;
        }
        catch (const std::exception &error)
        {
            throw std::runtime_error("内置资源不可用 " + Utf8(file.filename()) +
                                     "。请将同版本完整程序包重新解压到新目录，保留原 Data 和人物库。详情：" +
                                     error.what());
        }
    }

    void ResourceContext::Initialize(const fs::path &data, const fs::path &source) const
    {
        if (!source.empty() && (SamePath(source, Library) || Within(source, Library) || Within(Library, source)))
            throw std::invalid_argument("新旧资源库必须使用互不包含的独立路径");
        if (!Library.is_absolute() || Library == Library.root_path() || SamePath(Library, data) ||
            Within(data, Library) || Within(Library, Builtin) || SamePath(Library, Builtin) ||
            InsideInstallation(Library))
            throw std::invalid_argument("请在游戏安装目录之外选择空文件夹或已有独立库");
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
        for (auto dir : {"UserData/chara/female", "UserData/chara/male", "UserData/chara/pictures",
                         "mods", "Assets", ".HS2ManagerTrash"})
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
