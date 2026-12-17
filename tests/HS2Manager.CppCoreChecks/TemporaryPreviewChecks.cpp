#include "Library/CardPackages.h"
#include "Export/CardExport.h"
#include "Mods/ModAssets.h"
#include "Preview/TemporaryPreviewSession.h"
#include "Archive/PackageArchive.h"
#include "Archive/ZipArchive.h"
#include "Character/CharacterCatalog.h"
#include "Character/IndependentTexture.h"
#include <windows.h>
#include <objbase.h>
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

    Bytes Card(Bytes png, std::string name, int sex = 1, bool accessories = false)
    {
        auto parameter = MessagePack::Map({{std::string("fullname"), S(name)}, {std::string("sex"), I(sex)}}).ToBytes();
        auto entry = MessagePack::Map({{std::string("name"), S("Parameter")},
                                       {std::string("version"), S("1.0.0")},
                                       {std::string("pos"), I(0)},
                                       {std::string("size"), I(parameter.size())}});
        std::vector<MessagePack> blocks{entry};
        auto add = [&](const std::string &kind, const Bytes &bytes)
        {
            blocks.push_back(MessagePack::Map({{std::string("name"), S(kind)},
                                               {std::string("version"), S("1.0.0")},
                                               {std::string("pos"), I(parameter.size())},
                                               {std::string("size"), I(bytes.size())}}));
            Append(parameter, bytes);
        };
        if (accessories)
        {
            auto part = [](int id)
            {
                return MessagePack::Map({{std::string("type"), I(351)}, {std::string("id"), I(id)}});
            };
            auto outfit = MessagePack::Map({{std::string("parts"),
                                              MessagePack::Array({part(99999999), part(7), part(99999999),
                                                                  part(99999999)})}}).ToBytes();
            Bytes sections;
            Number(sections, 1, 4);
            sections.push_back(0x80);
            Number(sections, outfit.size(), 4);
            Append(sections, outfit);
            add("Coordinate", sections);
            auto title = [](int slot, bool empty = false)
            {
                return MessagePack::Array({MessagePack::Scalar(empty), I(slot), I(-1), MessagePack::Scalar(false),
                                           S("饰件"), MessagePack::Scalar(false), MessagePack::Array({}), {}});
            };
            auto rows = MessagePack::Array({title(2, true), title(0), title(1), title(3), title(20)});
            auto names = MessagePack::Map({{std::string("accessoryData"), MessagePack::Binary(rows.ToBytes())}});
            auto linked = MessagePack::Map({{std::string("ModID"), S("id.first")}, {std::string("Slot"), I(15)},
                                             {std::string("CategoryNo"), I(351)},
                                             {std::string("Property"), S("outfit.accessory3.ChaFileAccessory.PartsInfo.id")}});
            auto extra = MessagePack::Map({{std::string("additionalAccessories"),
                S("<additionalAccessories><accessory type='351' id='99999999' /></additionalAccessories>")}});
            add("KKEx", MessagePack::Map({{std::string("orange.spork.additionalaccessorycontrolsplugin"),
                                            MessagePack::Array({I(0), names})},
                                           {std::string("moreAccessories"), MessagePack::Array({I(0), extra})},
                                           {std::string("com.bepis.sideloader.universalautoresolver"), linked}}).ToBytes());
        }
        auto table = MessagePack::Map({{std::string("lstInfo"), MessagePack::Array(std::move(blocks))}}).ToBytes();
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
                     Data("300,1\nID,Name,MainAB,MainData,TexAB,TexD\n7," + label + ",fixture/hair.unity3d,Hair,fixture/strand.unity3d,c_hair_t_D_test\n")},
                    {"abdata/list/characustom/paint_1.csv",
                     Data("313,1\nID,Name,MainAB,MainData\n1,Paint A,fixture/hair.unity3d,First\n")},
                    {"abdata/list/characustom/paint_2.csv",
                     Data("313,1\nID,Name,MainAB,MainData\n1,Paint B,fixture/hair.unity3d,Last\n"
                          "2,Paint C,fixture/hair.unity3d,Other\n")},
                    {"abdata/fixture/hair.unity3d", Data(label)}});
    }

    void AccessoryChecks(const fs::path &folder, const fs::path &library, const Bytes &png)
    {
        auto source = folder / "card.png";
        WriteAtomic(source, Card(png, "无 GUID 配饰", 1, true));
        auto card = CardParser().Parse(source);
        card.Hash = HashFile(source);
        Check(card.Status == CardStatus::Valid && card.DependenciesComplete && card.Dependencies.size() == 1 &&
                  card.AccessoryHintsIndexed && card.AccessoryHints == std::vector<AccessoryHint>{
                      {0, 351, "饰件"}, {2, 351, ""}, {20, 351, "饰件"}},
              "wrong indexed accessory hint, original GUID or extended slot");
        auto saved = Json(card).get<CardRecord>();
        Check(saved.AccessoryHintsIndexed && saved.AccessoryHints == card.AccessoryHints,
              "lost indexed accessory names");
        card.Dependencies.clear();
        auto mod = [&](std::string guid, std::string model, bool include)
        {
            auto path = folder / Path(guid + ".zipmod");
            std::vector<std::pair<std::string, Bytes>> files{
                {"manifest.xml", Data("<manifest schema-ver='1'><guid>" + guid +
                                      "</guid><version>1</version><game>HS2</game></manifest>")},
                {"abdata/list/characustom/351.csv",
                    Data("351,1\nID,Name,MainAB,MainData\n7,饰件,fixture/head.unity3d," + model + "\n")},
                {"abdata/list/characustom/358.csv",
                    Data("358,1\nID,Name,MainAB,MainData\n7,饰件,fixture/waist.unity3d,Other\n")}};
            if (include)
                files.emplace_back("abdata/fixture/head.unity3d", Data(model));
            WriteAtomic(path, Zip(files));
            return ModDependencyService::ReadManifest(path);
        };
        ModIndex index;
        index.Complete = true;
        auto a = mod("pack.a", "a", true);
        auto b = mod("pack.b", "b", true);
        auto c = mod("pack.c", "c", false);
        index.Files = {a, b};
        auto inspect = [&] { return InspectModReferences(card, index); };
        auto blocked = inspect();
        Check(blocked.size() == 3 && blocked[0].State == ResourceState::Unmatched &&
                  blocked[0].ResolvedGuid.empty() && blocked[1].SavedName.empty() &&
                  blocked[0].Reason != blocked[1].Reason && ReferencedModPaths(card, index).empty(),
              "guessed a shared MOD for a card without any GUID");
        index.Priorities[Path(a.Path)] = 1;
        auto found = inspect();
        Check(found.at(0).ResolvedGuid == "pack.a" && found[0].ResolvedId == 7 && found[0].Original.Guid.empty() &&
                  found[0].Original.Slot == 99999999 && found[0].State == ResourceState::Available &&
                  found[0].Model == "a" && found[2].Model == "a" && found[2].Slot == 20 &&
                  found[0].Detail().find("饰件") != std::string::npos &&
                  ReferencedModPaths(card, index) == std::unordered_set<std::string>{a.Path},
              "matched a different category, lost name or changed original sentinel");
        auto exported = CardExportDependencies(library, index).Collect(card, CardExportLevel::WithMods);
        Check(exported.Files.size() == 1 && exported.Files[0].Source == a.Path && !exported.Warnings.empty() &&
                  !exported.Issues.empty(), "card export ignored named accessory or lost unnamed slot diagnostics");
        index.Priorities[Path(b.Path)] = 1;
        auto ambiguous = inspect().at(0);
        Check(ambiguous.State == ResourceState::Unmatched && ambiguous.ResolvedId == -1 &&
                  ambiguous.ResolvedGuid.empty() && ambiguous.Reason != blocked[0].Reason &&
                  CardExportDependencies(library, index).Collect(card, CardExportLevel::WithMods).Files.empty(),
              "ambiguous same-name accessory exported from another character");
        index.Files.push_back(c);
        index.Priorities[Path(c.Path)] = 2;
        auto picked = inspect().at(0);
        Check(picked.State == ResourceState::MissingBundle && picked.ResolvedGuid == "pack.c",
              "named accessory with ambiguous split bundle advertised as present");
        index.Priorities[Path(a.Path)] = 0;
        auto dependencies = CardExportDependencies(library, index).Collect(card, CardExportLevel::WithMods);
        Check(inspect().at(0).Provider == b.Path && dependencies.Files.size() == 2 &&
                  std::none_of(dependencies.Files.begin(), dependencies.Files.end(),
                               [&](auto &entry) { return entry.Source == a.Path; }),
              "export failed to use the same split bundle provider as preview");
        index.Files = {a};
        index.Priorities.clear();
        Check(StoreCardPackage(library, card, index, {}) == 1, "cannot store shared-only resources");
        auto scoped = ReadCardPackage(library, card);
        Check(scoped && InspectModReferences(card, *scoped).at(0).State == ResourceState::Unmatched,
              "shared MOD became eligible for a name-only match on import");
        SupplementCardPackage(library, card, std::vector<fs::path>{Path(c.Path)});
        scoped = ReadCardPackage(library, card);
        Check(scoped && InspectModReferences(card, *scoped).at(0).ResolvedGuid == "pack.c" &&
                  HashFile(source) == card.Hash, "supplement did not persist independently of original card");
        // 第二项没有保存名称，不能依靠第一项的同类别配饰猜测对应关系。
        auto other = card;
        other.Id = NewId();
        other.Path = Utf8(folder / "other.png");
        WriteAtomic(Path(other.Path), ReadFile(source));
        StoreCardPackage(library, other, *scoped, {});
        OutfitPreferences outfit{3, 2, true, .85f};
        SaveOutfitPreferences(library, card, outfit);
        Check(ReadCardPackage(library, card)->Outfit == outfit &&
                  ReadOutfitPreferences(library, other) == OutfitPreferences{}, "same-hash outfit leakage");
        for (int style : {1, 2, 3, 0})
        {
            outfit.Bottom = style;
            SaveOutfitPreferences(library, card, outfit);
            Check(ReadCardPackage(library, card)->Outfit == outfit &&
                      ReadOutfitPreferences(library, other) == OutfitPreferences{}, "bottom copy isolation or reset");
        }
        Reject([&] { SaveOutfitPreferences(library, card, {0, 0, false, 0, 4}); }, "invalid bottom style");
        outfit.CorrectHeight = false;
        SaveOutfitPreferences(library, card, outfit);
        Check(ReadOutfitPreferences(library, card) == outfit, "lost disabled shoe correction");
        outfit.CorrectHeight = true;
        SaveOutfitPreferences(library, card, outfit);
        Reject([&] { SaveOutfitPreferences(library, card, {0, 0, true, 3.1f}); }, "out-of-range height");
        Reject([&] { SaveOutfitPreferences(library, card, {0, -1}); }, "invalid shoe style");
        Check(ReadOutfitPreferences(library, card) == outfit, "failed preference edit lost existing settings");
        SaveAccessoryChoice(library, card, 2, AccessoryChoice{351, 7, "pack.c"});
        SaveOutfitPreferences(library, card, {});
        Check(ReadOutfitPreferences(library, card) == OutfitPreferences{}, "outfit reset failed");
        auto reopened = ReadCardPackage(library, card).value();
        auto chosen = InspectModReferences(card, reopened).at(1);
        Check(chosen.ResolvedGuid == "pack.c" && chosen.ResolvedId == 7 && chosen.Original.Guid.empty() &&
                  chosen.Original.Slot == 99999999 && chosen.Slot == 2 && reopened.AccessoryChoices.size() == 1 &&
                  ReadCardPackage(library, other)->AccessoryChoices.empty(),
              "manual accessory choice lost on reload or leaked to a same-hash sibling");
        auto named = InspectModReferences(card, reopened).at(0);
        Check(chosen.Origin == ResourceOrigin::Manual && chosen.SavedName.empty() &&
                  Json(chosen).at("origin") == "manual" && chosen.Detail().find("手动指定") != std::string::npos &&
                  named.Origin == ResourceOrigin::SavedName && Json(named).at("origin") == "savedName",
              "manual and named accessory origins confused");
        auto manualExport = CardExportDependencies(library, reopened).Collect(card, CardExportLevel::WithMods);
        Check(std::any_of(manualExport.Warnings.begin(), manualExport.Warnings.end(), [](const auto &message) {
                  return message.find("配饰 3 · 手动指定 pack.c / 7") != std::string::npos &&
                         message.find("不写入") != std::string::npos;
              }), "missing manual PNG export disclosure");
        Reject([&] { SaveAccessoryChoice(library, card, 2, AccessoryChoice{358, 7, "pack.c"}); },
               "manual accessory choice changed category");
        Reject([&] { SaveAccessoryChoice(library, card, 2, AccessoryChoice{351, 7, "pack.a"}); },
               "shared-only accessory became a private replacement");
        reopened.AccessoryChoices[0] = {351, 7, "removed"};
        auto invalid = InspectModReferences(card, reopened).at(0);
        Check(invalid.State == ResourceState::Unmatched && invalid.Origin == ResourceOrigin::Manual &&
                  invalid.ResolvedId == -1 && invalid.ResolvedGuid.empty(),
              "missing manual target silently switched to same-name accessory");
        SaveAccessoryChoice(library, card, 2, std::nullopt);
        auto restored = ReadCardPackage(library, card).value();
        Check(restored.AccessoryChoices.empty() && InspectModReferences(card, restored).at(1).State == ResourceState::Unmatched &&
                  HashFile(source) == card.Hash && HashFile(Path(other.Path)) == card.Hash,
              "manual accessory undo changed a card or left a stale preference");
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
        PackageLimits limitedPackage;
        limitedPackage.TotalBytes = 2;
        Reject(
            [&]
            {
                ExtractPackage(fixtures / "plain.zip", storage->Root() / "limited", decoder, {}, {}, {}, limitedPackage);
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

    void CompanionBundleChecks(const fs::path &root, const fs::path &decoder, const Bytes &png)
    {
        auto library = root / "Library", data = root / "Data", folder = root / "Package";
        WriteJson(library / ".hs2-library.json", {{"version", 1}});
        auto source = folder / "card.png";
        auto card = Card(png, "单独配套模型", 1, true);
        auto mod = Zip({{"manifest.xml", Data("<manifest schema-ver='1'><guid>id.first</guid>"
                                             "<game>HS2</game></manifest>")},
                        {"abdata/list/characustom/351.csv",
                         Data("351,1\nID,Name,MainAB,MainData\n15,饰件,fixture/head.unity3d,Hat\n")}});
        auto model = Bytes{'U', 'n', 'i', 't', 'y', 'F', 'S', 0, 1};
        auto other = model;
        other.back() = 2;
        WriteAtomic(source, card);
        WriteAtomic(folder / "mods/part.zipmod", mod);
        WriteAtomic(folder / "mods/head.unity3d", model);
        WriteAtomic(folder / "mods/unrelated.unity3d", other);
        WriteAtomic(folder / "mods/ignored.dll", Data("not a plugin"));
        CardRepository repo(data);
        CardFileService service(repo, library);
        auto direct = service.Import({source}, library);
        Check(direct.size() == 1 && direct[0].Success && direct[0].Warning.empty(),
              "could not import a card with a loose model");
        auto archive = root / "cards.zip";
        WriteAtomic(archive, Zip({{"card.png", card}, {"mods/part.zipmod", mod}, {"mods/head.unity3d", model}}));
        auto session = TemporaryPreviewSession::Open(archive, library, data, decoder);
        auto copy = service.ImportPreview(session->Cards.front(), library);
        session.reset();
        Check(copy.Success, "could not persist the archive model");
        auto flat = root / "Flat";
        WriteAtomic(flat / "card.png", card);
        WriteAtomic(flat / "part.zipmod", mod);
        WriteAtomic(flat / "head.unity3d", model);
        auto adjacent = service.Import({flat}, library);
        Check(adjacent.size() == 1 && adjacent[0].Success && adjacent[0].CompanionCount == 1,
              "folder import ignored a loose zipmod next to its card");
        WriteAtomic(flat / "unrelated.zipmod", Mod("other.guid", "1", "Other"));
        auto single = service.Import({flat / "card.png"}, library);
        Check(single.size() == 1 && single[0].Success && single[0].CompanionCount == 1,
              "direct PNG import lost an adjacent zipmod or copied an unrelated one");
        auto localPreview = TemporaryPreviewSession::Open(flat / "card.png", library, data, decoder);
        auto assets = localPreview->Cards.front().Resources;
        Check(assets->PackageOnly && assets->Index.Files.size() == 1 && assets->Index.Files[0].Guid == "id.first",
              "direct preview did not match the card's own adjacent zipmod");
        auto plain = flat / "unrelated.png";
        WriteAtomic(plain, Card(png, "另一张人物卡"));
        auto unpaired = service.Import({plain}, library);
        Check(unpaired.size() == 1 && unpaired[0].Success && !unpaired[0].CompanionCount,
              "bare card imported unrelated loose zipmods");
        WriteAtomic(folder / "mods/other/head.unity3d", other);
        auto conflict = service.Import({folder}, library);
        Check(conflict.size() == 1 && conflict.front().Success && !conflict.front().Warning.empty(),
              "ambiguous loose models require a warning");
        auto stored = ReadCardPackage(library, repo.FindByPath(Path(conflict.front().Destination)).value());
        Check(stored && stored->Files.size() == 1 && stored->CardBundles.empty(),
              "ambiguous attachment replaced a MOD or was chosen arbitrarily");
        fs::rename(folder, root / "Moved");
        for (const auto &item : {direct.front(), copy, adjacent.front(), single.front()})
        {
            auto saved = repo.FindByPath(Path(item.Destination)).value();
            auto scope = TemporaryPreviewSession::CardResources(saved, library, data);
            auto name = "abdata/fixture/head.unity3d";
            Check(scope && scope->Index.CardBundles.size() == 1 && scope->Index.PluginFiles.empty() &&
                      ReadFile(scope->File(name)) == model && Within(scope->File(name), library / "Assets/CardMods"),
                  "loose model was not isolated and persisted with the card");
            auto row = InspectModReferences(saved, scope->Index, {}, scope.get()).at(0);
            Check(row.State == ResourceState::Available && row.Provider == Utf8(scope->File(name)),
                  "saved model was not used to resolve the card reference");
        }
    }

    void SessionChecks(const fs::path &root, const fs::path &decoder, const fs::path &cover, const fs::path &tpk)
    {
        auto png = ReadFile(cover);
        png.resize(CardParser::FindPngEnd(png));
        CompanionBundleChecks(root / "AutoBundles", decoder, png);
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
        {
            auto library = root / "FolderLibrary", records = root / "FolderData";
            WriteJson(library / ".hs2-library.json", {{"version", 1}});
            WriteAtomic(library / "mods/global.zipmod", Mod("same.guid", "99", "Installed"));
            WriteAtomic(unpacked / "mods/texture.png", png);
            WriteAtomic(unpacked / "mods/other.zipmod", Mod("same.guid", "88", "SharedOverride"));
            WriteAtomic(unpacked / "orphan/mods/other.zipmod", Mod("other.guid", "1", "Unrelated"));
            CardRepository repo(records);
            CardFileService service(repo, library);
            // 拖入上层目录时，包内同 GUID 的版本优先于共享版本和库内版本，普通 PNG 不绑定资源。
            auto copies = service.Import({unpacked, a}, library);
            Check(copies.size() == 3, "directory import lost a PNG, duplicated a card or imported a MOD texture");
            for (const auto &copy : copies)
            {
                Check(copy.Success && copy.Warning.empty() &&
                          HashFile(Path(copy.Destination)) == HashFile(Path(copy.Source)),
                      "folder import changed PNG bytes or reported a spurious warning");
                auto saved = repo.FindByPath(Path(copy.Destination)).value();
                auto stored = TemporaryPreviewSession::LibraryResources(saved, library, records);
                if (saved.Status == CardStatus::ImageOnly)
                {
                    Check(!stored && !copy.CompanionCount, "ordinary picture inherited a MOD");
                    continue;
                }
                bool first = SamePath(Path(copy.Source), a);
                Check(stored && stored->PackageOnly && copy.CompanionCount == (first ? 2 : 3) &&
                          stored->Index.Files.size() == copy.CompanionCount,
                      "folder import lost shared resources or used another card's resources");
                CharacterCatalog catalog(library, stored->Data, tpk, stored);
                catalog.Load();
                auto row = catalog.Resolve({"same.guid", 7, 300, "hair.parts[0].id"});
                Check(ReadFile(catalog.Bundle("fixture/hair.unity3d", row.Archive)) == Data(first ? "A" : "B"),
                      "catalog did not use the imported character's own model");
            }
            auto subfolder = service.Import({a.parent_path()}, library);
            Check(subfolder.size() == 1 && subfolder[0].Success && subfolder[0].CompanionCount == 1,
                  "importing a UserData subdirectory did not preserve its own MOD scope");
            fs::remove(unpacked / "mods/texture.png");
            fs::remove(unpacked / "mods/other.zipmod");
            auto bareFolder = root / "NoPackage";
            WriteAtomic(bareFolder / "picture.png", png);
            WriteAtomic(bareFolder / "simple.png", Card(png, "裸卡"));
            auto plain = service.Import({bareFolder}, library);
            Check(plain.size() == 2 && plain[0].Success && plain[1].Success &&
                      !plain[0].CompanionCount && !plain[1].CompanionCount,
                  "unaccompanied PNGs imported unrelated library MODs");
            WriteAtomic(bareFolder / "mods/broken.zipmod", Data("not a zipmod"));
            auto broken = service.Import({bareFolder / "simple.png"}, library);
            Check(broken.size() == 1 && broken[0].Success && !broken[0].Warning.empty(),
                  "broken MOD warning missing on automatic import");
            auto saved = repo.FindByPath(Path(broken[0].Destination)).value();
            auto isolated = TemporaryPreviewSession::CardResources(saved, library, records);
            Check(isolated && isolated->PackageOnly && isolated->Index.Files.empty(),
                  "broken private MOD silently replaced by library version on reopen");
        }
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
            auto copied = service.Import({a, nested}, library);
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
            auto unknown = card;
            unknown.Id.clear();
            Check(ReadCardPackage(library, unknown)->Files.at(0).Name == "A",
                  "renamed card did not retain its path binding without a repository ID");
            unknown.Path = copied.front().Destination;
            Check(!ReadCardPackage(library, unknown), "old path retained private association after rename");
            unknown.Path = Utf8(Path(card.Path).parent_path() / "unknown.png");
            Check(!ReadCardPackage(library, unknown), "a copy inherited private assets solely by matching PNG bytes");
            auto directory = TemporaryPreviewSession::Open(library / "UserData/chara", library, importedData, decoder);
            Check(directory->Cards.size() == 2 &&
                      std::all_of(directory->Cards.begin(), directory->Cards.end(),
                                  [](auto &item)
                                  {
                                      return item.Resources->PackageOnly && item.Resources->Index.Files.size() == 1 &&
                                             item.Resources->Index.Files.front().Name == "A";
                                  }),
                  "opening a library subfolder lost imported packages");
            // 同一 PNG 两个不同版本的配套包。分别从资料库、直接路径、独立进程的新数据目录重新解析。
            fs::rename(folderA / "removed", folderA / "mods");
            auto again = service.Import({nested}, library);
            fs::rename(folderA / "mods", folderA / "removed");
            auto original = imported.FindByPath(Path(copied.back().Destination)).value();
            auto second = imported.FindByPath(Path(again.at(0).Destination)).value();
            Check(original.Hash == second.Hash && original.Id != second.Id, "fixture requires two byte-identical cards");
            auto replacement = folderB / "Mods/b.zipmod";
            std::vector<fs::path> paths{replacement, replacement};
            Check(SupplementCardPackage(library, second, paths) == 1, "supplement did not deduplicate");
            auto pngBefore = HashFile(Path(second.Path));
            SaveHairSubstitute(library, second, "bob02");
            auto same = TemporaryPreviewSession::Open(Path(original.Path), library, root / "FreshData", decoder);
            auto different = TemporaryPreviewSession::Open(Path(second.Path), library, root / "FreshData", decoder);
            Check(same->Cards.front().Resources->Index.Files.at(0).Name == "A" &&
                      different->Cards.front().Resources->Index.Files.at(0).Name == "B" &&
                      different->Cards.front().Resources->Index.HairSubstitute == "bob02" &&
                      same->Cards.front().Resources->Index.HairSubstitute.empty() && HashFile(Path(second.Path)) == pngBefore,
                  "PNG with two MOD versions or two hairstyles lost its private binding");
            // 新进程导出只调用 Parse，既没有资料库 ID，也没有临时预览对象。
            auto exportCard = CardParser().Parse(Path(second.Path));
            Check(exportCard.Id != second.Id && exportCard.Hash == pngBefore, "direct parse lacks content identity");
            auto exportScope = TemporaryPreviewSession::CardResources(exportCard, library, root / "EmptyExportData");
            Check(exportScope && exportScope->Index.Files.at(0).Name == "B" &&
                      exportScope->Index.HairSubstitute == "bob02", "export lost path-scoped MOD or hairstyle");
            auto staleId = second;
            staleId.Id = original.Id;
            Check(ReadCardPackage(library, staleId)->Files.at(0).Name == "B", "stale ID replaced path selection");
            auto replaced = second;
            replaced.Hash = Sha256(Card(png, "外部换卡"));
            Check(!ReadCardPackage(library, replaced), "same path and database ID reused a different card's MOD");
            paths.push_back(library / "mods/local.zipmod");
            Reject([&] { SupplementCardPackage(library, second, paths); }, "accepted ambiguous supplemental versions");
            auto replacementFile = Path(ReadCardPackage(library, second)->Files.at(0).Path);
            Check(Within(replacementFile, blobs), "supplement used external version");
            auto savedBytes = ReadFile(replacementFile);
            WriteAtomic(replacementFile, Mod("same.guid", "2", "tamper"));
            auto damaged = ReadCardPackage(library, second);
            Check(damaged && !damaged->Complete && damaged->Files.empty() && !damaged->Warnings.empty(),
                  "damaged stored MOD accepted via a valid GUID");
            SupplementCardPackage(library, second, std::vector<fs::path>{replacement});
            Check(ReadFile(replacementFile) == savedBytes && fs::is_directory(blobs.parent_path() / "damaged"),
                  "explicit repair must preserve corrupt bytes separately");
            SaveHairSubstitute(library, second, "");
            Check(ReadCardPackage(library, second)->Files.at(0).Name == "B" &&
                      ReadHairSubstitute(library, second).empty(),
                  "repair or deleting an override lost the selected MOD");
            auto unmatched = root / "fake.unity3d";
            WriteAtomic(unmatched, Data("not a bundle"));
            Reject([&] { SupplementCardPackage(library, second, std::vector<fs::path>{unmatched}); },
                   "unrelated model attached by filename");
            auto forTexture = second;
            forTexture.Dependencies = {{"same.guid", 7, 300, "hair.parts[0].id"}};
            auto wrongMap = root / "variant/abdata/unknown/strand.unity3d";
            auto rightMap = root / "variant/abdata/fixture/strand.unity3d";
            const Bytes header{'U', 'n', 'i', 't', 'y', 'F', 'S', 0};
            WriteAtomic(wrongMap, header);
            WriteAtomic(rightMap, header);
            Reject([&] { SupplementCardPackage(library, forTexture, std::vector<fs::path>{wrongMap}); },
                   "material provider matched by basename against a different logical directory");
            Check(SupplementCardPackage(library, forTexture, std::vector<fs::path>{rightMap}) == 1,
                  "declared texture companion did not attach");
            auto localMaps = ReadCardPackage(library, second);
            Check(localMaps && localMaps->CardBundles.contains("abdata/fixture/strand.unity3d") &&
                      ReadCardPackage(library, original)->CardBundles.empty(),
                  "a texture companion escaped its private card");
            // 在新目录重建索引，路径绑定中的原 ID 与新数据库不同。移动必须延续已选版本。
            auto otherData = root / "Reindexed";
            CardRepository reindexed(otherData);
            CardFileService mutate(reindexed, library);
            auto entry = reindexed.SaveScan(CardParser().Parse(Path(second.Path)));
            auto assertVersion = [&](const char *message)
            {
                entry = reindexed.FindById(entry.Id).value();
                auto parsed = CardParser().Parse(Path(entry.Path));
                auto scope = ReadCardPackage(library, parsed);
                auto sibling = ReadCardPackage(library, original);
                Check(scope && scope->Files.at(0).Name == "B" && scope->CardBundles.size() == 1 &&
                          scope->HairSubstitute == "bob02" && sibling && sibling->Files.at(0).Name == "A" &&
                          sibling->HairSubstitute.empty() && sibling->CardBundles.empty(), message);
            };
            Check(entry.Id != second.Id, "reindex did not create another database identity");
            SaveHairSubstitute(library, entry, "bob02");
            mutate.Rename(entry, "reindexed.png");
            assertVersion("renamed package lost version from old path");
            Check(!ReadCardPackage(library, second), "moved PNG retained old private package");
            mutate.Quarantine(entry, library);
            assertVersion("quarantine lost package or hair");
            mutate.Restore(entry);
            assertVersion("restore lost package or hair");
            mutate.Move(entry, root / "ExtraScan");
            assertVersion("external scan folder did not preserve scoped data");
            mutate.Move(entry, Path(second.Path).parent_path());
            assertVersion("move back to library lost private resources");
            // 模拟刚写完 PNG 就退出，恢复只依赖内容仓库和操作日志。
            auto recovered = CardParser().Parse(Path(entry.Path));
            auto destination = Path(entry.Path).parent_path() / "recovered.png";
            recovered.Path = Utf8(destination);
            recovered.CoverFile = Utf8(fs::path("Covers") / Path(recovered.Id + ".png"));
            FileOperationRecord repair;
            repair.Kind = "EditSaveAs";
            repair.Phase = "Committed";
            repair.Source = entry.Path;
            repair.Destination = recovered.Path;
            repair.ExpectedSourceHash = entry.Hash;
            repair.Card = recovered;
            repair.Package = SnapshotCardPackage(library, entry);
            WriteAtomic(destination, Card(png, "编辑恢复"));
            repair.Hash = HashFile(destination);
            auto log = otherData / "Operations" / Path(repair.Id + ".json");
            WriteJson(log, repair);
            Check(!mutate.Recover().empty() && mutate.Recover().empty(), "edit companion recovery did not settle");
            auto repaired = ReadCardPackage(library, CardParser().Parse(destination));
            Check(repaired && repaired->Files.at(0).Name == "B" && repaired->HairSubstitute == "bob02" &&
                      !Json::parse(ReadFile(log)).contains("Package"), "edit recovery lost package or retained payload");
            auto duplicate = reindexed.FindByPath(destination).value();
            SaveHairSubstitute(library, duplicate, "long");
            assertVersion("independent edited copy changed source association");
            // 仅准备导入尚未提交时，不得把原版本关联到后来复用该路径的卡。
            auto candidate = duplicate;
            candidate.Id = NewId();
            candidate.Path = Utf8(destination.parent_path() / "cancelled.png");
            Json staged;
            StoreCardPackage(library, candidate, *repaired, {}, &staged);
            Check(staged.is_object() && !ReadCardPackage(library, candidate), "uncommitted import bound to target");
            auto cancelledFile = Path(candidate.Path);
            auto makeImportLog = [&](bool interrupted)
            {
                FileOperationRecord op;
                op.Kind = "Import";
                op.Source = duplicate.Path;
                op.Destination = candidate.Path;
                op.Staging = Utf8(cancelledFile.parent_path() / Path(".hs2manager-" + op.Id + ".tmp"));
                op.Card = candidate;
                op.Hash = candidate.Hash;
                op.Phase = interrupted ? "Copied" : "Committed";
                op.Package = staged;
                if (interrupted)
                    WriteAtomic(Path(op.Staging), ReadFile(destination));
                WriteJson(otherData / "Operations" / Path(op.Id + ".json"), op);
            };
            WriteAtomic(cancelledFile, ReadFile(destination));
            makeImportLog(true);
            Check(!mutate.Recover().empty() && !reindexed.FindByPath(cancelledFile) &&
                      !ReadCardPackage(library, candidate) && HashFile(cancelledFile) == candidate.Hash,
                  "rolled back import claimed another file at the destination");
            makeImportLog(false);
            Check(!mutate.Recover().empty() && mutate.Recover().empty() &&
                      ReadCardPackage(library, CardParser().Parse(cancelledFile))->HairSubstitute == "bob02" &&
                      fs::is_regular_file(otherData / Path(reindexed.FindByPath(cancelledFile)->CoverFile)),
                  "committed import did not recover scoped resources and cover");
            auto recoveredBytes = ReadFile(destination);
            auto removed = mutate.Delete({CardDeleteRequest::FromCard(duplicate)});
            Check(removed.size() == 1 && removed[0].Success, "cannot delete edited copy");
            WriteAtomic(destination, recoveredBytes);
            Check(!ReadCardPackage(library, CardParser().Parse(destination)), "deleted card leaked MOD to next file");
            WriteAtomic(Path(entry.Path), Card(png, "外部换卡"));
            auto replacedEntry = reindexed.SaveScan(CardParser().Parse(Path(entry.Path)));
            Check(replacedEntry.Id == entry.Id && !ReadCardPackage(library, replacedEntry),
                  "scan of replaced file resurrected old binding");
            mutate.Rename(replacedEntry, "replacement.png");
            replacedEntry = reindexed.FindById(entry.Id).value();
            Check(!ReadCardPackage(library, replacedEntry) &&
                      !ReadCardPackage(library, CardParser().Parse(Path(replacedEntry.Path))),
                  "renaming an unrelated replacement applied previous owner's MOD");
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
        {
            auto material = root / "materials.zip";
            auto bundle = Bytes{'U', 'n', 'i', 't', 'y', 'F', 'S', 0};
            auto expected = Mod("same.guid", "3", "Selected");
            WriteAtomic(material, Zip({{"parts/current.zipmod", expected}, {"parts/copy.zip", expected},
                                       {"abdata/fixture/strand.unity3d", bundle}, {"unused.dll", Data("ignored")}}));
            auto isolated = TemporaryPreviewSession::Open(package, library, data, decoder);
            auto item = isolated->Cards.front();
            item.Card.Dependencies = {{"same.guid", 7, 300, "hair.parts[0].id"}};
            auto unpack = [&](const fs::path &input, std::stop_token stop = {})
            {
                return TemporaryPreviewSession::UnpackAdditions(std::vector<fs::path>{input}, data, decoder, {}, stop);
            };
            Reject([&] { unpack(package); }, "multi-card archive accepted as a single supplement");
            auto changes = unpack(material);
            Check(changes.Paths.size() == 3 && changes.Storage, "supplement archive should only select MOD content");
            auto storage = changes.Storage->Root();
            auto updated = TemporaryPreviewSession::Supplement(item, changes);
            auto includes = [](const auto &index, const std::string &name)
            {
                return std::any_of(index.Files.begin(), index.Files.end(), [&](auto &file) { return file.Name == name; });
            };
            Check(updated->Id != item.Resources->Id && updated->PackageOnly && updated->Index.Files.size() == 2 &&
                      includes(updated->Index, "Selected") && includes(updated->Index, "Shared") &&
                      includes(item.Resources->Index, "A") && includes(isolated->Cards[1].Resources->Index, "B") &&
                      ReadFile(*updated->Loose("abdata/fixture/strand.unity3d")) == bundle,
                  "temporary resource overlay changed other cards or duplicated one version");
            auto ambiguous = changes;
            ambiguous.Paths.push_back(library / "mods/local.zipmod");
            Reject([&] { TemporaryPreviewSession::Supplement(item, ambiguous); },
                   "temporary supplement selected conflicting versions");
            std::stop_source stop;
            stop.request_stop();
            Reject([&] { unpack(material, stop.get_token()); }, "supplement unpack ignored cancellation");
            Reject([&] { TemporaryPreviewSession::Supplement(item, changes, stop.get_token()); },
                   "temporary supplement ignored cancellation");
            changes = {};
            ambiguous = {};
            isolated.reset();
            auto chosen = std::make_shared<PreviewResourceContext>(*updated);
            chosen->Index.HairSubstitute = "bob02";
            item.Resources = chosen;
            updated.reset();
            chosen.reset();
            Check(fs::exists(storage), "supplement storage lease ended before import");
            auto fresh = root / "FromPreview";
            CardRepository imported(fresh);
            CardFileService service(imported);
            Reject([&] { service.ImportPreview(item, library, {}, stop.get_token()); },
                   "preview import ignored cancellation");
            Check(imported.All().empty(), "cancelled preview import created an entry");
            auto result = service.ImportPreview(item, library);
            Check(result.Success && result.CompanionCount == 2, "preview import did not include active selections");
            item = {};
            Check(!fs::exists(storage), "temporary supplement folder survived last reference");
            auto saved = imported.FindByPath(Path(result.Destination)).value();
            auto persisted = ReadCardPackage(library, saved);
            Check(persisted && persisted->Complete && persisted->Files.size() == 2 &&
                      includes(*persisted, "Selected") && includes(*persisted, "Shared") &&
                      persisted->HairSubstitute == "bob02" &&
                      ReadFile(persisted->CardBundles.at("abdata/fixture/strand.unity3d")) == bundle &&
                      HashFile(package) == packageHash,
                  "saved preview resources depended on temporary files or modified source");
            auto shared = TemporaryPreviewSession::Open(source, library, data, decoder);
            auto only = shared->Cards.front();
            only.Card.Dependencies = {{"same.guid", 7, 300, "hair.parts[0].id"}};
            auto linked = TemporaryPreviewSession::Companions(only);
            Check(linked.Files.size() == 1 && includes(linked, "Installed"),
                  "single card import would copy unrelated shared assets");

            auto chain = std::make_shared<PreviewResourceContext>(*only.Resources);
            chain->Id = NewId();
            chain->Index.Files.clear();
            chain->Index.Priorities.clear();
            only.Resources = chain;
            auto add = [&](const std::string &name, const Bytes &bytes)
            {
                auto path = root / "chain" / Path(name + ".zipmod");
                WriteAtomic(path, bytes);
                chain->Index.Files.push_back(ModDependencyService::ReadManifest(path));
                return path;
            };
            auto manifest = [](std::string name, std::string rules = "")
            {
                return Data("<manifest schema-ver=\"1\"><guid>" + name + "</guid><name>" + name +
                            "</name><version>1</version><game>HS2</game>" + rules + "</manifest>");
            };
            auto bridge = [&](std::string name, std::string from, std::string to)
            {
                add(name, Zip({{"manifest.xml", manifest(name, "<migrationInfo><info migrationType=\"MigrateAll\" "
                    "guidOld=\"" + from + "\" guidNew=\"" + to + "\"/></migrationInfo>")}}));
            };
            bridge("First", "same.guid", "mid.guid");
            bridge("Second", "mid.guid", "target.guid");
            auto pending = TemporaryPreviewSession::Companions(only);
            auto missing = InspectModReferences(only.Card, pending).at(0);
            Check(pending.Files.size() == 2 && missing.State == ResourceState::MissingMod &&
                      missing.Reason.find("target.guid") != std::string::npos,
                  "lost migration links or reported a missing target as present");
            add("Model", Mod("target.guid", "1", "Target"));
            auto texture = add("Strands", Zip({{"manifest.xml", manifest("Strands")},
                                              {"abdata/fixture/strand.unity3d", Data("Strand pixels")}}));
            add("Unrelated", Zip({{"manifest.xml", manifest("Unrelated")},
                                  {"abdata/other/strand.unity3d", Data("Other pixels")}}));
            Reject([&] { TemporaryPreviewSession::Companions(only, stop.get_token()); },
                   "companion traversal ignored cancellation");
            chain->Index.MigrationEnabled = false;
            Check(TemporaryPreviewSession::Companions(only).Files.empty(),
                  "disabled migrations still imported unrelated bundles");
            chain->Index.MigrationEnabled = true;
            auto migrated = TemporaryPreviewSession::Companions(only);
            Check(migrated.Files.size() == 4 && includes(migrated, "First") && includes(migrated, "Second") &&
                      includes(migrated, "Target") && includes(migrated, "Strands"),
                  "lost a transitive migration or split texture provider during import");
            auto inspect = [&]
            {
                return InspectModReferences(only.Card, chain->Index, {}, chain.get()).at(0);
            };
            auto resolveTexture = [&](const PreviewResources &scope)
            {
                CharacterCatalog catalog(library, scope->Data, tpk, scope);
                catalog.Load();
                auto entry = catalog.Resolve(only.Card.Dependencies.front());
                std::uint64_t budget = 64;
                auto pixels = catalog.ArchivedBundle(entry, "fixture/strand.unity3d", budget);
                if (!pixels)
                    return Bytes{};
                Check(budget == 64 - fs::file_size(*pixels), "split texture exceeded extraction budget");
                return ReadFile(*pixels);
            };
            Check(inspect().TextureProvider == Utf8(texture) && resolveTexture(chain) == Data("Strand pixels"),
                  "catalog and diagnosis disagreed on separate texture provider");
            auto installed = service.ImportPreview(only, library);
            Check(installed.Success && installed.CompanionCount == 4, "linked resources did not persist together");
            auto again = imported.FindByPath(Path(installed.Destination)).value();
            again.Dependencies = only.Card.Dependencies;
            auto reopened = TemporaryPreviewSession::LibraryResources(again, library, fresh);
            Check(reopened && reopened->Index.Files.size() == 4 && resolveTexture(reopened) == Data("Strand pixels"),
                  "linked texture did not survive reopening imported card");
            add("Impostor", Zip({{"manifest.xml", manifest("Impostor")},
                                 {"abdata/fixture/strand.unity3d", Data("Wrong texture")}}));
            Check(inspect().TextureProvider.empty() && resolveTexture(chain).empty() &&
                      TemporaryPreviewSession::Companions(only).Files.size() == 3,
                  "ambiguous shared texture from another character was selected");
            chain->Index.Priorities[texture] = 1;
            Check(inspect().TextureProvider == Utf8(texture) && resolveTexture(chain) == Data("Strand pixels"),
                  "nearest scope did not resolve a texture conflict");
            chain->PackageOnly = true;
            auto ranked = TemporaryPreviewSession::Companions(only);
            auto privateCard = again;
            privateCard.Id = NewId();
            privateCard.Path = Utf8(root / "chain" / "rebinding.png");
            WriteAtomic(Path(privateCard.Path), ReadFile(Path(again.Path)));
            Check(StoreCardPackage(library, privateCard, ranked, {}) == 6, "private package lost unrelated version");
            auto after = TemporaryPreviewSession::LibraryResources(privateCard, library, fresh);
            Check(after && after->Index.Files.size() == 6 && resolveTexture(after) == Data("Strand pixels") &&
                      !InspectModReferences(only.Card, after->Index).at(0).TextureProvider.empty(),
                  "import erased priority between private and shared assets");

            // 64×64 的上半白、下半透明 PNG，验证纵轴、横跨包的素材归属及实际可解码性。
            Bytes alpha{
                137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 64,
                0, 0, 0, 64, 8, 6, 0, 0, 0, 170, 105, 113, 222, 0, 0, 0, 70, 73, 68, 65,
                84, 120, 218, 237, 208, 1, 1, 0, 0, 4, 3, 48, 244, 239, 124, 61, 216, 34, 172, 147,
                164, 30, 155, 122, 78, 128, 0, 1, 2, 4, 8, 16, 32, 64, 128, 0, 1, 2, 4, 8,
                16, 32, 64, 128, 0, 1, 2, 4, 8, 16, 32, 64, 128, 0, 1, 2, 4, 0, 0, 0,
                0, 0, 0, 0, 0, 92, 176, 48, 222, 4, 60, 66, 97, 15, 69, 0, 0, 0, 0, 73,
                69, 78, 68, 174, 66, 96, 130};
            chain->PackageOnly = false;
            chain->Index.Files.clear();
            chain->Index.Priorities.clear();
            only.Card.Dependencies = {{"short.hair", 12, 301, "hair.parts[1].id"}};
            add("Short", Zip({{"manifest.xml", manifest("short.hair")},
                {"abdata/list/characustom/short.csv",
                 Data("301,1\nID,Name,MainAB,MainData,TexAB,TexD\n12,Hair,fixture/hair.unity3d,Fringe,fixture/common.unity3d,T1\n")},
                {"abdata/fixture/hair.unity3d", Data("model")}}));
            auto image = add("Image", Zip({{"manifest.xml", manifest("split.image")},
                                            {"abdata/fixture/common/t1.png", alpha}}));
            add("OtherFolder", Zip({{"manifest.xml", manifest("other.image")},
                                    {"abdata/other/common/t1.png", Data("not a hair texture")}}));
            auto info = inspect();
            Check(info.TextureProvider == Utf8(image) && info.DeclaredTextures == std::vector<std::string>{"T1"} &&
                      info.Textures.empty() && TemporaryPreviewSession::Companions(only).Files.size() == 2 &&
                      CardExportDependencies(library, chain->Index).Collect(only.Card, CardExportLevel::WithMods).Files.size() == 2,
                  "split PNG missing from diagnostics, import or export");
            Check(AtlasPng("a/B.unity3d", "T1") == "a/b/t1.png" && AtlasPng("a/B.unity3d", "../T1").empty() &&
                      AtlasPng("a/../B.unity3d", "T1").empty(), "texture identity escaped declared atlas");
            auto loadStrands = [&](const PreviewResources &scope)
            {
                CharacterCatalog catalog(library, scope->Data, tpk, scope);
                catalog.Load();
                auto entry = catalog.Resolve(only.Card.Dependencies.front());
                independent::SharedMaterialMaps images(catalog, {});
                std::string origin;
                auto strand = images.Strands(entry, "TexD", {}, &origin);
                Check(strand && strand->Name == "T1" && strand->Width == 64 && strand->Height == 64 &&
                          strand->Bytes[3] == 0 && strand->Bytes.back() == 255 &&
                          origin == InspectModReferences(only.Card, scope->Index).at(0).TextureProvider,
                      "short-name PNG hair atlas not decoded with MOD coordinates or wrong provenance");
                Check(images.Strands(entry, "TexD", {}, nullptr, true, true).has_value(),
                      "exact PNG override ignored for an embedded named texture");
                entry.Category = 351;
                Check(!images.Strands(entry, "TexD", {}, nullptr) &&
                          images.Strands(entry, "TexD", {}, nullptr, true).has_value(),
                      "ordinary accessory was recolored or explicit hair accessory ignored");
            };
            loadStrands(chain);
            auto withAtlas = service.ImportPreview(only, library);
            Check(withAtlas.Success && withAtlas.CompanionCount == 2, "PNG provider was not imported");
            auto reopenedCard = imported.FindByPath(Path(withAtlas.Destination)).value();
            reopenedCard.Dependencies = only.Card.Dependencies;
            loadStrands(TemporaryPreviewSession::LibraryResources(reopenedCard, library, fresh));
            add("SamePath", Zip({{"manifest.xml", manifest("same.path")},
                                 {"abdata/fixture/common/t1.png", alpha}}));
            Check(inspect().TextureProvider.empty() && TemporaryPreviewSession::Companions(only).Files.size() == 1,
                  "single texture ambiguity ignored");
            chain->Index.Priorities[image] = 1;
            loadStrands(chain);
            auto atlas = add("Preferred", Zip({{"manifest.xml", manifest("preferred.atlas")},
                                               {"abdata/fixture/common.unity3d", Data("declared bundle")}}));
            chain->Index.Priorities[atlas] = 2;
            CharacterCatalog catalog(library, chain->Data, tpk, chain);
            catalog.Load();
            auto entry = catalog.Resolve(only.Card.Dependencies.front());
            independent::SharedMaterialMaps images(catalog, {});
            Check(!images.Strands(entry, "TexD", {}, nullptr, true, true) &&
                      inspect().TextureProvider == Utf8(atlas),
                  "lower-priority PNG replaced the selected atlas");
            auto atlasExport = CardExportDependencies(library, chain->Index).Collect(only.Card, CardExportLevel::WithMods);
            Check(atlasExport.Files.size() == 2 && std::any_of(atlasExport.Files.begin(), atlasExport.Files.end(), [&](auto &file)
                  { return file.Source == Utf8(atlas); }),
                  "export chose lower-priority PNG over selected atlas");
            chain->Index.Priorities[image] = 2;
            loadStrands(chain);
            entry.Bundle = entry.Get("TexAB");
            Check(catalog.AtlasSources(entry, "TexD") == std::vector<std::string>{"fixture/common/t1.png"},
                  "equivalent PNG override of embedded atlas was skipped");
            chain->Index.Priorities[image] = 1;
            Check(catalog.AtlasSources(entry, "TexD").empty(), "low-priority PNG shadowed embedded atlas");
            chain->Index.Priorities.clear();
            chain->Index.Files.clear();
            auto pattern = CharacterAssetReferences::DescribePath(1, "clothes.parts[4].colorInfo[1].pattern");
            Check(pattern && pattern->Category == 348 && pattern->Property == "outfit.ChaFileClothes.ClothesGlovesPattern1",
                  "pattern field did not preserve its zero-based zone");
            for (auto path : {"clothes.parts[0].colorInfo[3].pattern",
                              "clothes.parts[0].colorInfo[99999999999999999999].pattern",
                              "clothes.parts[99999999999999999999].colorInfo[0].pattern"})
                Check(!CharacterAssetReferences::DescribePath(1, path), "invalid pattern property accepted");
            only.Card.Dependencies = {{"textile.list", 4, 348, pattern->Property}};
            add("Pattern", Zip({{"manifest.xml", manifest("textile.list")},
                    {"abdata/list/characustom/pattern.csv",
                     Data("348,0\nID,Name,MainTexAB,MainTex\n4,Twill,fixture/woven.unity3d,stripe\n")}}));
            Check(inspect().State == ResourceState::MissingBundle, "textile list counted as texture data");
            auto cloth = add("Fabric", Zip({{"manifest.xml", manifest("textile.pixels")},
                                            {"abdata/fixture/woven/stripe.png", alpha}}));
            auto record = inspect();
            Check(record.Slot == 4 && record.Provider == Utf8(cloth) && record.State == ResourceState::Available &&
                      record.Textures.empty() && record.DeclaredTextures == std::vector<std::string>{"stripe"} &&
                      TemporaryPreviewSession::Companions(only).Files.size() == 2 &&
                      CardExportDependencies(library, chain->Index).Collect(only.Card, CardExportLevel::WithMods).Files.size() == 2,
                  "split MainTexAB was lost from diagnostics, import or export");
            CharacterCatalog fabric(library, chain->Data, tpk, chain);
            fabric.Load();
            auto row = fabric.Resolve(only.Card.Dependencies.front());
            auto tex = fabric.Asset(row.Get("MainTexAB"), row.Get("MainTex"), row.Archive);
            Check(tex.Bundle.extension() == L".png" && ReadFile(tex.Bundle) == alpha &&
                      Utf8(fabric.Provider(tex.Bundle)) == record.Provider,
                  "texture-only mod failed to match the exact PNG provider");
        }
        Check(fs::is_empty(data / "TemporaryPreview"), "supplement sessions cleaned");
        AccessoryChecks(root / "Hints", library, png);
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

    // 每阶段用独立进程打开同一份测试副本。故意提供异名清单项，不能靠名字自动匹配。
    // 仅供显式选定的独立测试库复测。计划由 --supplement 产生，原始包与对照数据只读。
    void CheckLocalChoices(const fs::path &root, const fs::path &file)
    {
        const auto library = fs::canonical(root);
        const auto plan = Json::parse(ReadFile(file));
        Check(fs::exists(library / ".choice-test"), "missing disposable library marker");
        for (const auto &row : plan.at("cases"))
        {
            auto png = fs::canonical(Path(row.at("card").get<std::string>()));
            const auto relative = png.lexically_relative(library / "UserData/chara");
            Check(!relative.empty() && !relative.generic_string().starts_with(".."), "expected an imported copy");
            auto card = CardParser().Parse(png);
            card.Hash = HashFile(png);
            if (row.contains("outfit"))
            {
                const auto &value = row.at("outfit");
                OutfitPreferences pref{value.at(0), value.at(1), value.at(2), value.at(3)};
                if (value.size() == 5)
                    pref.Bottom = value.at(4);
                SaveOutfitPreferences(library, card, pref);
                Check(ReadOutfitPreferences(library, card) == pref, "outfit did not round-trip");
            }
            if (row.contains("choices"))
            {
                auto action = plan.at("action").get<std::string>();
                Check(action == "apply" || action == "reopen" || action == "clear", "unknown test action");
                auto other = card;
                other.Id = NewId();
                other.Path = Utf8(png.parent_path() / Path("sibling-" + card.Hash + ".png"));
                if (action == "apply")
                {
                    fs::copy_file(png, Path(other.Path));
                    StoreCardPackage(library, other, ReadCardPackage(library, card).value(), {});
                }
                for (const auto &entry : row.at("choices"))
                {
                    const int slot = entry.at("slot");
                    const AccessoryChoice choice{entry.at("category"), entry.at("id"), entry.at("guid")};
                    if (action == "apply")
                        SaveAccessoryChoice(library, card, slot, choice);
                    if (action == "clear")
                        SaveAccessoryChoice(library, card, slot, std::nullopt);
                    auto index = ReadCardPackage(library, card).value();
                    if (action != "clear")
                    {
                        Check(index.AccessoryChoices.at(slot) == choice, "missing persisted target");
                        // 模拟移除所选包。即使另一包同名，也不能静默改成按名匹配。
                        std::erase_if(index.Files, [&](const auto &item) { return item.Guid == choice.Guid; });
                        auto records = InspectModReferences(card, index);
                        Check(std::any_of(records.begin(), records.end(), [&](const auto &item)
                        {
                            return item.Role == "accessory" && item.Slot == slot &&
                                   item.Origin == ResourceOrigin::Manual && item.State == ResourceState::Unmatched &&
                                   item.ResolvedId == -1;
                        }), "missing manual source accepted");
                    }
                    else
                        Check(!index.AccessoryChoices.contains(slot), "undo failed");
                }
                Check(HashFile(Path(other.Path)) == card.Hash && ReadCardPackage(library, other)->AccessoryChoices.empty(),
                      "sibling was modified");
                if (action == "reopen")
                {
                    auto index = ReadCardPackage(library, card).value();
                    auto result = CardExportDependencies(library, index).Collect(card, CardExportLevel::WithMods);
                    for (const auto &entry : row.at("choices"))
                    {
                        auto label = "配饰 " + std::to_string(entry.at("slot").get<int>() + 1) + " · 手动指定 ";
                        auto warning = std::find_if(result.Warnings.begin(), result.Warnings.end(),
                                                  [&](const auto &message) { return message.starts_with(label); });
                        Check(warning != result.Warnings.end(), "missing export warning");
                        std::cout << *warning << std::endl;
                    }
                }
            }
            Check(HashFile(png) == card.Hash, "PNG changed");
            std::cout << card.Hash << " verified" << std::endl;
        }
    }

    void CheckAccessoryRestart(const fs::path &folder, const fs::path &input, std::wstring_view phase)
    {
        const auto library = folder / "Library";
        const auto file = folder / "test.png";
        bool assign = phase == L"assign", undo = phase == L"undo";
        Check(assign || undo || phase == L"verify" || phase == L"reset", "invalid phase");
        if (assign)
        {
            Check(fs::create_directory(folder), "test output already exists");
            fs::copy_file(input, file);
            WriteJson(library / ".hs2-library.json", {{"version", 1}});
        }
        Check(HashFile(file) == HashFile(input), "source changed on restart");
        auto card = CardParser().Parse(file);
        card.Hash = HashFile(file);
        Check(card.Status == CardStatus::Valid && !card.AccessoryHints.empty(), "no accessory placeholders");
        const std::string guid = "test.explicit.accessory";
        if (assign)
        {
            auto pack = folder / "choice.zipmod";
            std::vector<std::pair<std::string, Bytes>> entries{
                {"manifest.xml", Data("<manifest schema-ver='1'><guid>" + guid +
                                      "</guid><version>1</version><game>HS2</game></manifest>")}};
            std::set<int> categories;
            for (const auto &hint : card.AccessoryHints)
                if (categories.insert(hint.Category).second)
                {
                    auto category = std::to_string(hint.Category);
                    entries.emplace_back("abdata/list/characustom/" + category + ".csv",
                        Data(category + ",1\nID,Name,MainAB,MainData\n7,Manual test,fixture/manual.unity3d,manual\n"));
                }
            WriteAtomic(pack, Zip(entries));
            SupplementCardPackage(library, card, std::vector<fs::path>{pack});
        }
        auto inspect = [&](bool expected)
        {
            auto package = ReadCardPackage(library, card).value();
            auto records = InspectModReferences(card, package);
            Check(package.AccessoryChoices.size() == (expected ? card.AccessoryHints.size() : 0), "wrong binding count");
            for (const auto &hint : card.AccessoryHints)
            {
                auto item = std::find_if(records.begin(), records.end(), [&](const ResourceResolution &r)
                {
                    return r.Role == "accessory" && r.Slot == hint.Slot && r.Original.Guid.empty() &&
                           r.Original.Slot == 99999999 && r.Original.Category == hint.Category;
                });
                Check(item != records.end() && (expected
                          ? item->ResolvedGuid == guid && item->ResolvedId == 7 && item->State == ResourceState::MissingBundle
                          : item->State == ResourceState::Unmatched), "manual choice did not survive a restart");
            }
        };
        inspect(undo || phase == L"verify");
        if (assign || undo)
        {
            for (const auto &hint : card.AccessoryHints)
            {
                std::optional<AccessoryChoice> target;
                if (assign)
                    target = AccessoryChoice{hint.Category, 7, guid};
                SaveAccessoryChoice(library, card, hint.Slot, target);
            }
            inspect(assign);
        }
        Check(HashFile(file) == card.Hash && HashFile(input) == card.Hash, "accessory choice changed a PNG");
        std::cout << "Verified slots: " << card.AccessoryHints.size() << '\n';
    }
}

int wmain(int argc, wchar_t **argv)
{
    auto root = fs::temp_directory_path() / Path("hs2-temporary-preview-checks-" + NewId());
    int result = 0;
    auto apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    try
    {
        if (argc == 4 && std::wstring_view(argv[1]) == L"--local-choices")
            CheckLocalChoices(argv[2], argv[3]);
        else if (argc == 5 && std::wstring_view(argv[1]) == L"--choices")
            CheckAccessoryRestart(argv[2], argv[3], argv[4]);
        else
        {
            if (argc != 5)
                throw std::runtime_error("Usage: temporary_preview_checks decoder fixtures cover classdata.tpk");
            fs::create_directory(root);
            ArchiveChecks(root, argv[1], argv[2]);
            SessionChecks(root, argv[1], argv[3], argv[4]);
        }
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
    if (SUCCEEDED(apartment))
        CoUninitialize();
    return result;
}
