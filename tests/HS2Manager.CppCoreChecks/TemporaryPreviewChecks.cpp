#include "Preview/TemporaryPreviewSession.h"
#include "Archive/PackageArchive.h"
#include "Archive/ZipArchive.h"
#include "Character/CharacterCatalog.h"
#include <windows.h>
#include <algorithm>
#include <fstream>
#include <iostream>

using namespace hs2;

namespace
{
    int checks = 0;

    void Check(bool value, const char *name)
    {
        if (!value)
            throw std::runtime_error(name);
        ++checks;
    }

    template <class F> void Reject(F action, const char *name)
    {
        bool rejected = false;
        try
        {
            action();
        }
        catch (std::exception const &)
        {
            rejected = true;
        }
        Check(rejected, name);
    }

    Bytes Data(std::string value)
    {
        return {value.begin(), value.end()};
    }

    void Append(Bytes &out, const Bytes &value)
    {
        out.insert(out.end(), value.begin(), value.end());
    }

    void Number(Bytes &out, uint64_t value, int bytes)
    {
        for (int i = 0; i < bytes; ++i)
            out.push_back(static_cast<uint8_t>(value >> (i * 8)));
    }

    void Text(Bytes &out, const std::string &value)
    {
        auto size = value.size();
        while (size >= 128)
        {
            out.push_back(static_cast<uint8_t>((size & 127) | 128));
            size >>= 7;
        }
        out.push_back(static_cast<uint8_t>(size));
        Append(out, Data(value));
    }

    MessagePack S(std::string value)
    {
        return MessagePack::Scalar(std::move(value));
    }

    MessagePack I(int64_t value)
    {
        return MessagePack::Scalar(value);
    }

    Bytes Card(Bytes png, std::string name, int sex = 1)
    {
        auto parameter = MessagePack::Map({{std::string("fullname"), S(name)}, {std::string("sex"), I(sex)}}).ToBytes();
        auto entry = MessagePack::Map({{std::string("name"), S("Parameter")},
                                       {std::string("version"), S("1.0.0")},
                                       {std::string("pos"), I(0)},
                                       {std::string("size"), I(parameter.size())}});
        auto table = MessagePack::Map({{std::string("lstInfo"), MessagePack::Array({entry})}}).ToBytes();
        Number(png, 100, 4);
        Text(png, "【AIS_Chara】");
        Text(png, "1.0.0");
        Number(png, 0, 4);
        Text(png, "temporary-preview-fixture");
        Text(png, "fixture");
        Number(png, table.size(), 4);
        Append(png, table);
        Number(png, parameter.size(), 8);
        Append(png, parameter);
        return png;
    }

    Bytes Zip(const std::vector<std::pair<std::string, Bytes>> &entries, bool symlink = false)
    {
        Bytes result, directory;
        for (auto &[name, data] : entries)
        {
            auto offset = result.size();
            auto crc = Crc32(data);
            Number(result, 0x04034b50, 4);
            Number(result, 20, 2);
            Number(result, 0x800, 2);
            Number(result, 0, 2);
            Number(result, 0, 4);
            Number(result, crc, 4);
            Number(result, data.size(), 4);
            Number(result, data.size(), 4);
            Number(result, name.size(), 2);
            Number(result, 0, 2);
            Append(result, Data(name));
            Append(result, data);
            Number(directory, 0x02014b50, 4);
            Number(directory, symlink ? 0x314 : 20, 2);
            Number(directory, 20, 2);
            Number(directory, 0x800, 2);
            Number(directory, 0, 2);
            Number(directory, 0, 4);
            Number(directory, crc, 4);
            Number(directory, data.size(), 4);
            Number(directory, data.size(), 4);
            Number(directory, name.size(), 2);
            Number(directory, 0, 2);
            Number(directory, 0, 2);
            Number(directory, 0, 2);
            Number(directory, 0, 2);
            Number(directory, symlink ? (0120777U << 16) : 0, 4);
            Number(directory, offset, 4);
            Append(directory, Data(name));
        }
        auto offset = result.size();
        Append(result, directory);
        Number(result, 0x06054b50, 4);
        Number(result, 0, 2);
        Number(result, 0, 2);
        Number(result, entries.size(), 2);
        Number(result, entries.size(), 2);
        Number(result, directory.size(), 4);
        Number(result, offset, 4);
        Number(result, 0, 2);
        return result;
    }

    Bytes Mod(std::string guid, std::string version, std::string label)
    {
        return Zip({{"manifest.xml", Data("<manifest schema-ver=\"1\"><guid>" + guid + "</guid><name>" + label +
                                          "</name><version>" + version + "</version><game>HS2</game></manifest>")},
                    {"abdata/list/characustom/fixture.csv",
                     Data("300,1\nID,Name,MainAB,MainData\n7," + label + ",fixture/hair.unity3d,Hair\n")},
                    {"abdata/list/characustom/paint_1.csv",
                     Data("313,1\nID,Name,MainAB,MainData\n1,Paint A,fixture/hair.unity3d,First\n")},
                    {"abdata/list/characustom/paint_2.csv",
                     Data("313,1\nID,Name,MainAB,MainData\n1,Paint B,fixture/hair.unity3d,Last\n"
                          "2,Paint C,fixture/hair.unity3d,Other\n")},
                    {"abdata/fixture/hair.unity3d", Data(label)}});
    }

    void ArchiveChecks(const fs::path &root, const fs::path &decoder, const fs::path &fixtures)
    {
        for (auto name : {L"plain.zip", L"plain.7z", L"plain-rar5.rar"})
        {
            auto storage = TemporaryPreviewStorage::Create(root / "ArchiveData");
            auto output = storage->Root() / "files";
            ExtractPackage(fixtures / name, output, decoder);
            Check(ReadFile(output / "fixture.txt") == Data("temporary preview archive fixture\n"),
                  "plain archive bytes");
        }
        for (auto name : {L"encrypted.zip", L"encrypted.7z", L"encrypted.rar"})
        {
            for (int attempt = 0; attempt < 3; ++attempt)
            {
                auto storage = TemporaryPreviewStorage::Create(root / "ArchiveData");
                auto output = storage->Root() / "files";
                std::optional<std::wstring> password;
                if (attempt)
                    password = attempt == 1                             ? L"wrong"
                               : std::wstring(name) == L"encrypted.rar" ? L"12345678"
                                                                        : L"preview-pass";
                bool required = false;
                try
                {
                    ExtractPackage(fixtures / name, output, decoder, password);
                }
                catch (ArchivePasswordRequired const &error)
                {
                    required = true;
                    Check(error.Retry == (attempt == 1), "password retry reason");
                }
                Check(required == (attempt < 2), "encrypted archive password flow");
                if (!required)
                    Check(fs::is_regular_file(output /
                                              (std::wstring(name) == L"encrypted.rar" ? L"foo.txt" : L"fixture.txt")),
                          "decrypted file exists");
            }
        }
        for (auto name : {L"../escape", L"/absolute", L"C:/absolute", L"a/../escape", L"a//b", L"a/stream:ads",
                          L"CON.txt", L"a./b", L"a /b", L"\\server\\share", L"a/./b", L"COM¹"})
            Reject(
                [&]
                {
                    ValidatePackagePath(name);
                },
                "unsafe archive path rejected");
        for (auto entries :
             {std::vector<std::pair<std::string, Bytes>>{{"valid", Data("ok")}, {"../escape", Data("bad")}},
              {{"same", Data("a")}, {"SAME", Data("b")}},
              {{"parent", Data("a")}, {"parent/child", Data("b")}}})
        {
            auto archive = root / "unsafe.zip";
            WriteAtomic(archive, Zip(entries));
            auto storage = TemporaryPreviewStorage::Create(root / "ArchiveData");
            Reject(
                [&]
                {
                    ExtractPackage(archive, storage->Root() / "files", decoder);
                },
                "unsafe archive preflight");
            Check(fs::is_empty(storage->Root() / "files"), "no writes before archive validation");
        }
        auto link = root / "link.zip";
        WriteAtomic(link, Zip({{"link", Data("../outside")}}, true));
        auto storage = TemporaryPreviewStorage::Create(root / "ArchiveData");
        Reject(
            [&]
            {
                ExtractPackage(link, storage->Root() / "link", decoder);
            },
            "archive symbolic link rejected");
        auto corrupt = Zip({{"file", Data("content")}});
        corrupt[34] ^= 1;
        WriteAtomic(root / "corrupt.zip", corrupt);
        Reject(
            [&]
            {
                ExtractPackage(root / "corrupt.zip", storage->Root() / "corrupt", decoder);
            },
            "CRC verified");
        PackageLimits small;
        small.TotalBytes = 2;
        Reject(
            [&]
            {
                ExtractPackage(fixtures / "plain.zip", storage->Root() / "limited", decoder, {}, {}, {}, small);
            },
            "size budget enforced");
        std::stop_source cancellation;
        cancellation.request_stop();
        Reject(
            [&]
            {
                ExtractPackage(fixtures / "plain.zip", storage->Root() / "cancelled", decoder, {}, {},
                               cancellation.get_token());
            },
            "cancel before archive open");
        Check(!fs::exists(root / "escape"), "archive cannot escape destination");
    }

    void SessionChecks(const fs::path &root, const fs::path &decoder, const fs::path &cover, const fs::path &tpk)
    {
        auto png = ReadFile(cover);
        png.resize(CardParser::FindPngEnd(png));
        auto game = root / "Game", data = root / "Data";
        fs::create_directories(game / "abdata/list/characustom");
        fs::create_directories(game / "BepInEx/plugins");
        WriteAtomic(game / "mods/local.zipmod", Mod("same.guid", "99", "Installed"));
        WriteAtomic(game / "mods/fallback.zipmod", Mod("fallback.guid", "1", "Fallback"));
        WriteAtomic(game / "UserData/fallback.txt", Data("installed fallback"));
        CardRepository repository(data);
        auto base = ModDependencyService(repository).Scan(game);
        auto before = repository.LoadMetadata("mods-v1")->dump();
        auto source = root / L"角色卡.png";
        WriteAtomic(source, Card(png, "独立角色"));
        auto sourceHash = HashFile(source), modHash = HashFile(game / "mods/local.zipmod");
        auto open = [&](const fs::path &path)
        {
            double last = -1;
            bool intermediate = false;
            auto session = TemporaryPreviewSession::Open(
                path, game, data, decoder, base, {},
                [&](const WorkProgress &value)
                {
                    Check(value.Total > 0 && value.Completed >= 0 && value.Completed <= value.Total,
                          "temporary preview progress is determinate and bounded");
                    double fraction = double(value.Completed) / value.Total;
                    Check(last < 0 ? fraction == 0 : fraction >= last, "temporary preview progress regressed");
                    intermediate |= fraction > 0 && fraction < 1;
                    last = fraction;
                });
            Check(intermediate && last == 1, "temporary preview progress must advance and finish");
            return session;
        };
        auto single = open(source);
        Check(single->Cards.size() == 1 && single->Cards.front().Card.Name == "独立角色", "single PNG preview");
        Check(HashFile(Path(single->Cards[0].Card.Path)) == sourceHash, "full character snapshot preserves bytes");
        auto singleRoot = single->Storage->Root();
        auto lease = single->Cards[0].Resources;
        TemporaryPreviewStorage::CleanAbandoned(data);
        Check(fs::exists(singleRoot), "active preview survives cleanup");
        single.reset();
        Check(fs::exists(singleRoot), "resource context retains directory lease");
        lease.reset();
        Check(!fs::exists(singleRoot), "last lease cleans directory");

        auto unpacked = root / L"已解压";
        auto folderA = unpacked / "A", folderB = unpacked / "B";
        auto a = folderA / "UserData/chara/female/same.png", b = folderB / "userdata/Chara/Male/same.png";
        WriteAtomic(a, Card(png, "甲"));
        WriteAtomic(b, Card(png, "乙", 0));
        WriteAtomic(folderA / "mods/path/a.zipmod", Mod("same.guid", "1", "A"));
        WriteAtomic(folderB / "Mods/b.zipmod", Mod("same.guid", "2", "B"));
        WriteAtomic(folderB / "Mods/only.zipmod", Mod("only.b", "2", "Exclusive"));
        WriteAtomic(unpacked / "mods/shared.zip", Mod("shared.guid", "2", "Shared"));
        WriteAtomic(unpacked / "image.png", png);
        WriteAtomic(folderA / "BepInEx/plugins/bad.dll", Data("not a plugin"));
        WriteAtomic(unpacked / "installation/HoneySelect2.exe", Data("not a game"));
        WriteAtomic(unpacked / "installation/UserData/chara/female/ignore.png", Card(png, "跳过"));
        auto bytes = HashFile(a);
        auto candidates = TemporaryPreviewSession::FolderCards(unpacked);
        Check(candidates.size() == 3 && std::find(candidates.begin(), candidates.end(), a) != candidates.end(),
              "drag import includes a game, ignores a character, or reads other file types");
        Reject(
            [&]
            {
                TemporaryPreviewSession::FolderCards(unpacked / "installation");
            },
            "import accepted game tree");
        {
            auto directory = open(unpacked);
            Check(directory->Cards.size() == 2 && directory->Warnings.size() == 1,
                  "folder finds cards and ignores plugin and game directories");
            for (auto &item : directory->Cards)
            {
                auto &index = item.Resources->Index;
                bool first = item.Card.Name == "甲";
                Check(index.Files.size() == (first ? 3 : 4), "no sibling MOD leakage");
                Check(index.Files.at(0).Name == (first ? "A" : "B") || (!first && index.Files.at(1).Name == "B"),
                      "expanded packages override installed GUID per card");
                Check(!Within(Path(index.Files.front().Path), directory->Storage->Root()),
                      "large expanded MODs should not be copied");
                Check(Within(Path(item.Card.Path), directory->Storage->Root()), "folder preview uses card snapshot");
            }
            auto direct = open(a);
            auto &item = direct->Cards.at(0);
            Check(item.Resources->Index.Files.size() == 2 && item.Resources->Index.Files.front().Name == "A",
                  "direct PNG discovers only its exported companion directory");
            Check(item.Resources->Index.PluginFiles.empty(), "no DLLs from unpacked package");
            for (auto &subdir : {a.parent_path(), folderA / "UserData/chara", folderA / "UserData"})
            {
                auto selected = open(subdir);
                auto &selection = selected->Cards.at(0);
                Check(selected->Cards.size() == 1 && selection.Resources->Index.Files.size() == 2 &&
                          selection.Resources->Index.Files.front().Name == "A",
                      "choosing an exported card subdirectory lost companion files");
            }
            WriteAtomic(a, Card(png, "替换"));
            Check(HashFile(Path(item.Card.Path)) == bytes && HashFile(a) != bytes,
                  "preview retains immutable snapshot");
            Reject(
                [&]
                {
                    open(unpacked / "installation");
                },
                "game root rejected as card package");
        }
        Check(fs::is_empty(data / "TemporaryPreview") && fs::exists(folderA / "mods/path/a.zipmod") && fs::exists(b),
              "folder cleanup leaves sources intact");
        auto library = root / "Standalone";
        WriteJson(library / ".hs2-library.json", {{"version", 1}});
        WriteAtomic(library / "mods/local.zipmod", Mod("same.guid", "99", "Installed"));
        WriteAtomic(library / "mods/extra.zipmod", Mod("fallback.guid", "1", "Fallback"));
        WriteAtomic(library / "UserData/fallback.txt", Data("standalone file"));
        WriteAtomic(library / "BepInEx/config/com.bepis.bepinex.sideloader.cfg",
                    Data("Additional mods directory = ../Elsewhere\n"));
        WriteAtomic(root / "Elsewhere/old.zipmod", Mod("old.guid", "1", "Legacy"));
        Check(ModDependencyService::AdditionalRoots(library).empty(), "old game search root in standalone library");
        WriteAtomic(library / "BepInEx/plugins/legacy/HS2_SliderUnlocker.dll", Data("invalid plugin"));
        auto clean = ModDependencyService::ScanTransient(library);
        Check(clean.Complete && clean.Files.size() == 2 && clean.PluginFiles.empty() && clean.Plugins.empty() &&
                  clean.Warnings.empty(),
              "standalone index must ignore legacy plugin folders and mod paths");
        {
            auto nested = folderA / "UserData/chara/female/category/other.png";
            WriteAtomic(nested, Card(png, "分类内"));
            auto direct = TemporaryPreviewSession::Open(nested, library, data, decoder);
            auto res = direct->Cards.at(0).Resources;
            Check(res->PackageOnly && res->Index.Files.size() == 1 && res->Index.Files.front().Name == "A",
                  "standalone package should not take other MODs from library");
            Check(!fs::exists(res->File("UserData/fallback.txt")) && res->Enumerate("UserData").empty(),
                  "standalone package should not take loose files from library");
            auto archive = Path(res->Index.Files.front().Path);
            fs::path previewPath, exportPath;
            {
                CharacterCatalog preview(library, res->Data, tpk, res);
                previewPath = preview.Bundle("fixture/hair.unity3d", archive);
                Check(ReadFile(previewPath) == Data("A") &&
                          preview.Bundle("fixture/hair.unity3d", archive) == previewPath,
                      "preview did not reuse its extracted bundle");
                {
                    CharacterCatalog exporter(library, res->Data, tpk, res);
                    exportPath = exporter.Bundle("fixture/hair.unity3d", archive);
                    Check(exportPath != previewPath && ReadFile(exportPath) == Data("A"),
                          "two live catalogs share a disposable bundle");
                }
                Check(!fs::exists(exportPath) && ReadFile(previewPath) == Data("A"),
                      "export kept its extraction or invalidated a preview");
            }
            Check(!fs::exists(previewPath) && fs::exists(archive) && fs::exists(Path(direct->Cards.at(0).Card.Path)),
                  "switching preview retained extracted bundles or deleted session inputs");
            auto external = CardParser().Parse(nested);
            auto directResources = TemporaryPreviewSession::CardResources(external, library, data);
            Check(directResources && directResources->PackageOnly && directResources->Index.Files.size() == 1 &&
                      directResources->Index.Files.front().Name == "A",
                  "model export differs from direct PNG preview");
            auto broken = root / "Broken/UserData/chara/female/only.png";
            WriteAtomic(broken, Card(png, "损坏的素材包"));
            WriteAtomic(root / "Broken/mods/bad.zipmod", Data("not a zipmod"));
            auto bad = TemporaryPreviewSession::Open(broken, library, data, decoder);
            Check(bad->Cards.front().Resources->PackageOnly && bad->Cards.front().Resources->Index.Files.empty() &&
                      !bad->Warnings.empty(),
                  "broken MOD leaked an unrelated installed asset");
            auto independentPng = TemporaryPreviewSession::Open(source, library, data, decoder);
            auto &bare = independentPng->Cards.at(0).Resources;
            Check(!bare->PackageOnly && bare->Index.Files.size() == 2 &&
                      bare->File("UserData/fallback.txt") == library / "UserData/fallback.txt",
                  "bare PNG retains independent library resources");
            auto mixed = root / "Mixed";
            WriteAtomic(mixed / "one/card.png", Card(png, "独立包"));
            WriteAtomic(mixed / "one/mods/one.zipmod", Mod("same.guid", "1", "A"));
            WriteAtomic(mixed / "two/card.png", Card(png, "单张卡"));
            auto batch = TemporaryPreviewSession::Open(mixed, library, data, decoder);
            Check(batch->Cards.size() == 2 && batch->Cards[0].Resources->PackageOnly &&
                      batch->Cards[0].Resources->Index.Files.size() == 1 && !batch->Cards[1].Resources->PackageOnly &&
                      batch->Cards[1].Resources->Index.Files.size() == 2,
                  "scope of companion files belongs to the individual card");
            auto individual = TemporaryPreviewSession::Open(mixed / "one/card.png", library, data, decoder);
            auto package = individual->Cards.front().Resources;
            Check(package->PackageOnly && package->Index.Files.size() == 1 && package->Index.Files.front().Name == "A",
                  "opening a flat package by PNG lost its adjacent mods");
            for (int pass = 0; pass < 2; ++pass)
            {
                CharacterCatalog catalog(library, package->Data, tpk, package);
                catalog.Load();
                Check(catalog.Resolve({"same.guid", 1, 313, "MakeupInfo.PaintID1"}).Get("MainData") == "First" &&
                          catalog.Resolve({"same.guid", 2, 313, "MakeupInfo.PaintID2"}).Get("MainData") == "Other",
                      "duplicate paint slots in one package should keep the first list, including cached loads");
            }
            auto adjacent = TemporaryPreviewSession::Open(mixed / "one", library, data, decoder);
            Check(adjacent->Cards.size() == 1 && adjacent->Cards.front().Resources->Index.Files.size() == 1,
                  "flat package duplicated its mods");
            Check(!TemporaryPreviewSession::CompanionRoot(mixed / "two/card.png") &&
                      !TemporaryPreviewSession::CompanionRoot(library / "card.png"),
                  "single PNG picked up sibling or installed library mods");
            auto importedData = root / "ImportedData";
            CardRepository imported(importedData);
            CardFileService service(imported);
            auto copied = service.Import({a, nested}, library, {}, {}, {}, true);
            Check(copied.size() == 2 && copied[0].Success && copied[1].Success && copied[0].CompanionCount == 1 &&
                      copied[1].CompanionCount == 1,
                  "copy expanded cards with MODs");
            auto blobs = library / "Assets/CardMods/files";
            Check(std::distance(fs::directory_iterator(blobs), fs::directory_iterator{}) == 1,
                  "identical MOD bytes were imported twice");
            auto card = imported.FindByPath(Path(copied.front().Destination)).value();
            service.Rename(card, "renamed.png");
            card = imported.FindById(card.Id).value();
            fs::rename(folderA / "mods", folderA / "removed");
            auto local = TemporaryPreviewSession::CardResources(card, library, importedData);
            Check(local && local->PackageOnly && local->Index.Files.size() == 1 &&
                      local->Index.Files.front().Name == "A" && Within(Path(local->Index.Files.front().Path), blobs),
                  "imported card depended on source after rename");
            auto reopen = TemporaryPreviewSession::Open(Path(card.Path), library, importedData, decoder);
            Check(reopen->Cards.at(0).Resources->PackageOnly && reopen->Cards.at(0).Resources->Index.Files.size() == 1,
                  "opening stored PNG should use its local package");
            auto directory = TemporaryPreviewSession::Open(library / "UserData/chara", library, importedData, decoder);
            Check(directory->Cards.size() == 2 &&
                      std::all_of(directory->Cards.begin(), directory->Cards.end(),
                                  [](auto &item)
                                  {
                                      return item.Resources->PackageOnly && item.Resources->Index.Files.size() == 1 &&
                                             item.Resources->Index.Files.front().Name == "A";
                                  }),
                  "opening a library subfolder lost imported packages");
            auto set = library / "Assets/CardMods/sets" / Path(card.Id + ".json");
            WriteAtomic(set, Data("{invalid"));
            auto corrupt = TemporaryPreviewSession::LibraryResources(card, library, importedData);
            Check(corrupt && corrupt->PackageOnly && !corrupt->Index.Complete && corrupt->Index.Files.empty() &&
                      !corrupt->Index.Warnings.empty(),
                  "corrupt companion index must not load a different package");
            Check(!ModDependencyService(imported).Diagnose(card, library, true).empty(),
                  "corrupt companion index should generate a diagnosis");
            std::stop_source cancelled;
            cancelled.request_stop();
            Reject(
                [&]
                {
                    TemporaryPreviewSession::LibraryResources(card, library, importedData, cancelled.get_token());
                },
                "cancelled package read continued");
            fs::rename(folderA / "removed", folderA / "mods");
        }

        auto package = root / L"多角色资源.zip";
        WriteAtomic(package,
                    Zip({{"包装/角色A/UserData/chara/female/a.png", Card(png, "角色A")},
                         {"包装/角色B/UserData/chara/female/b.png", Card(png, "角色B")},
                         {"包装/角色B/UserData/chara/male/c.png", Card(png, "角色C", 0)},
                         {"包装/角色A/mods/one.zipmod", Mod("same.guid", "1", "A")},
                         {"包装/角色B/mods/two.zipmod", Mod("same.guid", "2", "B")},
                         {"包装/mods/shared.zipmod", Mod("shared.guid", "1", "Shared")},
                         {"包装/abdata/fixture/hair.unity3d", Data("shared loose must not override character MOD")},
                         {"包装/角色A/UserData/texture.png", png},
                         {"包装/角色B/UserData/texture.png", png},
                         {"包装/角色A/abdata/fixture/loose.unity3d", Data("loose A")},
                         {"包装/角色B/abdata/fixture/loose.unity3d", Data("loose B")},
                         {"包装/角色A/abdata/fixture/texture/image.png", png},
                         {"包装/BepInEx/plugins/bad.dll", Data("invalid plugin metadata")},
                         {"包装/普通图片.png", png},
                         {"包装/损坏.png", Data("bad")}}));
        auto packageHash = HashFile(package);
        {
            auto isolated = TemporaryPreviewSession::Open(package, library, data, decoder);
            auto &res = isolated->Cards.front().Resources;
            Check(res->PackageOnly && res->Index.PluginFiles.empty() && !res->Loose("BepInEx/plugins/bad.dll") &&
                      !res->Loose("abdata/fixture/loose.unity3d"),
                  "standalone ZIP must skip game folders and DLLs");
        }
        auto session = open(package);
        auto sessionRoot = session->Storage->Root();
        Check(session->Cards.size() == 3, "multiple valid cards and ignored images");
        Check(session->Cards[0].Card.Name == "角色A" && session->Cards[2].Card.Name == "角色C",
              "relative-path card order");
        Check(!session->Warnings.empty(), "invalid resources reported without losing valid cards");
        for (size_t i = 0; i < session->Cards.size(); ++i)
        {
            auto &entry = session->Cards[i];
            auto resources = entry.Resources;
            auto find = [&](std::string guid) -> const ModFileInfo &
            {
                auto found = std::find_if(resources->Index.Files.begin(), resources->Index.Files.end(),
                                          [&](auto &mod)
                                          {
                                              return mod.Guid == guid;
                                          });
                if (found == resources->Index.Files.end())
                    throw std::runtime_error("expected mod missing");
                return *found;
            };
            Check(find("same.guid").Name == (i == 0 ? "A" : "B"),
                  "per-character package GUID overrides newer installed mod");
            Check(find("shared.guid").Name == "Shared" && find("fallback.guid").Name == "Fallback",
                  "shared then installed fallback");
            Check(ReadFile(resources->File("abdata/fixture/loose.unity3d")) == Data(i == 0 ? "loose A" : "loose B"),
                  "per-character loose resource scope");
            Check(resources->File("UserData/fallback.txt") == game / "UserData/fallback.txt",
                  "installed loose fallback");
            Check(resources->File("USERDATA\\texture.PNG") != game / "USERDATA\\texture.PNG",
                  "case and slash normalization");
            Reject(
                [&]
                {
                    resources->File("../escape");
                },
                "resource reference traversal rejected");
            CharacterCatalog catalog(game, resources->Data, tpk, resources);
            catalog.Load();
            for (auto &warning : catalog.Warnings())
                std::cerr << "Catalog: " << warning << '\n';
            auto selected = catalog.Resolve({"same.guid", 7, 300, "hair.parts[0].id"});
            Check(selected.Get("Name") == (i == 0 ? "A" : "B"), "catalog consumes scoped transient index");
            Check(ReadFile(catalog.Bundle("fixture/hair.unity3d", selected.Archive)) == Data(i == 0 ? "A" : "B"),
                  "catalog bundle comes from selected package");
            if (i == 0)
                Check(HashFile(catalog.Asset("fixture/texture.unity3d", "image").Bundle) == Sha256(png),
                      "loose PNG resource provider");
            Check(!fs::exists(resources->Data / "library.db"), "transient catalog does not open a database");
        }
        Check(repository.All().empty() && repository.LoadMetadata("mods-v1")->dump() == before,
              "no library or MOD index mutation");
        Check(HashFile(source) == sourceHash && HashFile(package) == packageHash &&
                  HashFile(game / "mods/local.zipmod") == modHash,
              "source card archive and installed resource unchanged");
        session.reset();
        Check(!fs::exists(sessionRoot), "multi-card session cleaned");
        auto image = root / "image.png";
        WriteAtomic(image, png);
        Reject(
            [&]
            {
                TemporaryPreviewSession::Open(image, game, data, decoder);
            },
            "ordinary PNG rejected");
        Check(fs::is_empty(data / "TemporaryPreview"), "failed preparation cleans session");
        std::stop_source cancellation;
        Reject(
            [&]
            {
                TemporaryPreviewSession::Open(
                    package, game, data, decoder, base, {},
                    [&](auto &progress)
                    {
                        if (progress.Message == "索引包内预览资源")
                            cancellation.request_stop();
                    },
                    cancellation.get_token());
            },
            "cancel during indexing");
        Check(fs::is_empty(data / "TemporaryPreview"), "cancel cleans extracted files");
        auto orphan = data / "TemporaryPreview" / Path(NewId());
        WriteAtomic(orphan / "session.lock", Data(std::string("HS2Manager temporary preview v1\n") + '\0'));
        WriteAtomic(orphan / "files/partial", Data("partial"));
        auto foreign = data / "TemporaryPreview" / Path(NewId());
        WriteAtomic(foreign / "session.lock", Data("another application's file"));
        TemporaryPreviewStorage::CleanAbandoned(data);
        Check(!fs::exists(orphan) && fs::exists(foreign), "startup only cleans stale owned sessions");
    }
}

int wmain(int argc, wchar_t **argv)
{
    auto root = fs::temp_directory_path() / Path("hs2-temporary-preview-checks-" + NewId());
    int result = 0;
    try
    {
        if (argc != 5)
            throw std::runtime_error("Usage: temporary_preview_checks decoder fixtures cover classdata.tpk");
        fs::create_directory(root);
        ArchiveChecks(root, argv[1], argv[2]);
        SessionChecks(root, argv[1], argv[3], argv[4]);
        std::cout << "PASS temporary preview: " << checks << " checks\n";
    }
    catch (std::exception const &e)
    {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << '\n';
        result = 1;
    }
    // 只清理本测试创建的唯一目录，不影响用户资料。
    if (root.parent_path() == fs::temp_directory_path() &&
        root.filename().wstring().starts_with(L"hs2-temporary-preview-checks-"))
    {
        std::error_code error;
        fs::remove_all(root, error);
        if (error)
        {
            std::cerr << "Test cleanup failed: " << error.message() << '\n';
            result = 1;
        }
    }
    return result;
}
