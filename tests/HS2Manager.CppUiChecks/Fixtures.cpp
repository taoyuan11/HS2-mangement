#include "Common/Core.h"
#include "Library/CardPackages.h"
#include "Library/StandaloneLibrary.h"
#include <algorithm>
#include <iostream>
using namespace hs2;

namespace
{
    void Append(Bytes &a, std::span<const uint8_t> b)
    {
        a.insert(a.end(), b.begin(), b.end());
    }

    void Number(Bytes &a, uint64_t n, int count)
    {
        for (int i = 0; i < count; ++i)
            a.push_back(static_cast<uint8_t>(n >> (8 * i)));
    }

    void Text(Bytes &a, std::string const &text)
    {
        auto n = text.size();
        while (n >= 128)
        {
            a.push_back(static_cast<uint8_t>(n) | 128);
            n >>= 7;
        }
        a.push_back(static_cast<uint8_t>(n));
        Append(a, {reinterpret_cast<uint8_t const *>(text.data()), text.size()});
    }

    MessagePack S(std::string value)
    {
        return MessagePack::Scalar(std::move(value));
    }

    MessagePack I(int64_t value)
    {
        return MessagePack::Scalar(value);
    }

    Bytes Parts(std::vector<MessagePack> parts)
    {
        Bytes result;
        for (auto const &part : parts)
        {
            auto bytes = part.ToBytes();
            Number(result, bytes.size(), 4);
            Append(result, bytes);
        }
        return result;
    }

    Bytes Card(std::span<const uint8_t> png, int index)
    {
        auto parameter = MessagePack::Map({{std::string("fullname"), S("界面测试人物 " + std::to_string(index))},
                                           {std::string("sex"), I(index % 2)}})
                             .ToBytes();
        auto empty = MessagePack::Map();
        auto face = MessagePack::Map({{std::string("shapeValueFace"),
                                       MessagePack::Array({MessagePack::Scalar(.25f), MessagePack::Scalar(.75f)})}});
        auto body = MessagePack::Map({{std::string("shapeValueBody"),
                                       MessagePack::Array({MessagePack::Scalar(.5f), MessagePack::Scalar(.6f)})}});
        std::vector<std::pair<std::string, Bytes>> blocks{
            {"Parameter", parameter}, {"Custom", Parts({face, body, empty})}, {"Coordinate", Parts({empty, empty})}};
        Bytes data;
        std::vector<MessagePack> rows;
        for (auto const &[name, bytes] : blocks)
        {
            rows.push_back(MessagePack::Map({{std::string("name"), S(name)},
                                             {std::string("version"), S("1.0.0")},
                                             {std::string("pos"), I(data.size())},
                                             {std::string("size"), I(bytes.size())}}));
            Append(data, bytes);
        }
        auto table = MessagePack::Map({{std::string("lstInfo"), MessagePack::Array(rows)}}).ToBytes();
        Bytes output(png.begin(), png.end());
        Number(output, 100, 4);
        Text(output, "【AIS_Chara】");
        Text(output, "1.0.0");
        Number(output, 0, 4);
        Text(output, "native-ui-checks");
        Text(output, "fixture");
        Number(output, table.size(), 4);
        Append(output, table);
        Number(output, data.size(), 8);
        Append(output, data);
        return output;
    }
}

int wmain(int argc, wchar_t **argv)
{
    try
    {
        if (argc == 4 && std::wstring_view(argv[1]) == L"--scan")
        {
            // 仅在新数据库中重新索引测试库，不读取用户的启动配置或额外扫描路径。
            auto data = fs::absolute(argv[2]), library = fs::absolute(argv[3]);
            if (!ResourceContext::Initialized(library) || !fs::create_directory(data))
                throw std::runtime_error("First scan requires a standalone library and a new data directory");
            AppSettings settings;
            settings.Standalone = true;
            settings.GamePath = Utf8(library);
            settings.AutoCheckUpdates = false;
            settings.Save(data);
            CardRepository repository(data);
            if (!repository.All().empty())
                throw std::runtime_error("Expected an empty library before first scan");
            CardLibraryService(repository).Scan(settings.ScanRoots());
            std::cout << "PASS first scan in a fresh database\n";
            return 0;
        }
        if (argc == 4 && std::wstring_view(argv[1]) == L"--import-picture")
        {
            auto root = fs::absolute(argv[2]);
            auto source = fs::absolute(argv[3]);
            auto config = AppSettings::Load(root / "Data");
            auto library = root / "Library";
            if (!config.Standalone || !SamePath(Path(config.GamePath), library) ||
                CardParser().Parse(source).Status != CardStatus::ImageOnly)
                throw std::runtime_error("Requires a plain PNG and a standalone test library");
            auto original = HashFile(source);
            CardRepository repo(root / "Data");
            auto imported = CardFileService(repo, library).Import({source}, library);
            if (imported.size() != 1 || !imported[0].Success || imported[0].CompanionCount)
                throw std::runtime_error("Picture import failed");
            auto path = Path(imported[0].Destination);
            CardLibraryService(repo).Scan(config.ScanRoots());
            auto photo = repo.FindByPath(path).value();
            if (photo.Status != CardStatus::ImageOnly || photo.Sex != -1 || original != HashFile(source) ||
                HashFile(path) != original || photo.Availability != FileAvailability::Available ||
                !Within(path, library / "UserData/chara/pictures"))
                throw std::runtime_error("Picture became a character or changed on rescan");
            std::cout << "PASS image only, no companions, hash and rescan\n";
            return 0;
        }
        if (argc == 4 && std::wstring_view(argv[1]) == L"--edit-copy")
        {
            auto root = fs::absolute(argv[2]);
            auto library = root / "Library", data = root / "Data";
            if (!fs::create_directory(root))
                throw std::runtime_error("Edit test requires a new directory");
            WriteJson(library / ".hs2-library.json", {{"format", "hs2manager-library"}, {"version", 1}});
            AppSettings settings;
            settings.Standalone = true;
            settings.GamePath = Utf8(library);
            settings.AutoCheckUpdates = false;
            settings.Save(data);
            CardRepository repo(data);
            auto source = fs::absolute(argv[3]);
            auto original = HashFile(source);
            auto result = CardFileService(repo, library).Import({source}, library);
            if (result.size() != 1 || !result.front().Success)
                throw std::runtime_error("Standalone import failed");
            auto file = Path(result.front().Destination);
            auto card = repo.FindByPath(file).value();
            auto doc = CharacterDocument::Open(file);
            const char *field = "face.shapeValueFace[0]";
            auto changed = doc.WithValue(field, .8125f);
            if (changed.ContentEquals(doc))
                changed = doc.WithValue(field, .3125f);
            auto saved = CardEditService(repo, library).Save(changed, card, false);
            if (saved.Card.Id == card.Id || HashFile(source) != original || HashFile(file) != original ||
                HashFile(Path(saved.Card.Path)) == original || !saved.Document.Node(field).ContentEquals(changed.Node(field)))
                throw std::runtime_error("Save as changed the original or lost edits");
            WriteJson(root / "roundtrip.json", {{"source", Utf8(source)}, {"original", original},
                      {"imported", card.Path}, {"edited", saved.Card.Path}, {"saved", HashFile(Path(saved.Card.Path))}});
            std::cout << "PASS imported, edited face slider and saved a new PNG\n";
            return 0;
        }
        if ((argc == 3 || argc == 4) && std::wstring_view(argv[1]) == L"--reopen-copy")
        {
            auto root = fs::absolute(argv[2]);
            auto files = Json::parse(ReadFile(root / "roundtrip.json"));
            CardRepository repo(root / "Data");
            auto imported = Path(files.at("imported").get<std::string>());
            auto edited = Path(files.at("edited").get<std::string>());
            if (!repo.FindByPath(imported) || !repo.FindByPath(edited) ||
                HashFile(imported) != files.at("original").get<std::string>() ||
                HashFile(edited) != files.at("saved").get<std::string>() ||
                CharacterDocument::Open(imported).Node("face.shapeValueFace[0]").ScalarValue ==
                    CharacterDocument::Open(edited).Node("face.shapeValueFace[0]").ScalarValue)
                throw std::runtime_error("Saved face slider failed after restart");
            if (argc == 4)
            {
                auto library = root / "Library";
                auto expected = Utf8(fs::path(argv[3]));
                for (const auto &path : {imported, edited})
                {
                    auto assets = ReadCardPackage(library, repo.FindByPath(path).value());
                    if (!assets || !assets->Complete || assets->Files.size() != 1 ||
                        !Within(Path(assets->Files.front().Path), library / "Assets/CardMods") ||
                        HashFile(Path(assets->Files.front().Path)) != expected)
                        throw std::runtime_error("Lost the original companion MOD after save as or restart");
                }
            }
            std::cout << "PASS both library cards and edited slider survived restart\n";
            return 0;
        }
        if (argc == 3 && std::wstring_view(argv[1]) == L"--verify")
        {
            CardRepository repository(argv[2]);
            auto all = repository.All();
            if (all.size() != 81 || std::ranges::count(all, CardStatus::Valid, &CardRecord::Status) != 80 ||
                std::ranges::count(all, CardStatus::ImageOnly, &CardRecord::Status) != 1)
                throw std::runtime_error("Stored library does not match the populated fixture");
            std::cout << "PASS reopened library: 80 characters, 1 image-only\n";
            return 0;
        }
        if (argc != 3)
            throw std::runtime_error("Usage: hs2_ui_fixtures <new local test directory> <cover PNG>");
        fs::path root = fs::absolute(argv[1]);
        if (fs::exists(root))
            throw std::runtime_error("Fixture destination must not exist");
        auto png = ReadFile(argv[2]);
        png.resize(CardParser::FindPngEnd(png));
        auto standalone = root / L"Library", cards = standalone / L"UserData" / L"chara" / L"female";
        fs::create_directories(cards);
        WriteJson(standalone / ".hs2-library.json", {{"format", "hs2manager-library"}, {"version", 1}});
        for (int i = 0; i < 80; ++i)
            WriteAtomic(cards / Path("sample-" + std::to_string(i) + ".png"), Card(png, i));
        WriteAtomic(cards / L"image-only.png", png);
        auto directory = root / L"Data";
        AppSettings settings;
        settings.Standalone = true;
        settings.GamePath = Utf8(standalone);
        settings.Theme = "Light";
        settings.AutoCheckUpdates = false;
        settings.Save(directory);
        CardRepository repository(directory);
        CardLibraryService library(repository);
        auto report = library.Scan({cards});
        if (report.Valid != 80 || report.Invalid != 1)
            throw std::runtime_error("UI fixture scan mismatch");
        auto all = repository.All();
        for (auto &card : all)
            if (card.Name == "界面测试人物 0")
            {
                card.Favorite = true;
                card.Tags = {"测试标签"};
                card.Notes = "独立 UI 验证副本";
                repository.Save(card);
            }
        std::cout << "PASS fixture: 80 characters, 1 image-only, standalone library " << Utf8(directory) << '\n';
        return 0;
    }
    catch (std::exception const &e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
