#include "CreationService.h"
#include "SharedAssets.h"
#include "Character/CharacterAssembly.h"
#include "CreationRender.h"
#include "Library/StandaloneLibrary.h"
#include "Model/ModelExportInternal.h"
#include "Tools/MakerImport.h"
#include <iostream>

using namespace hs2;

namespace
{
    void Check(bool ok, std::string message)
    {
        if (!ok)
            throw std::runtime_error(message);
    }

    void CheckMakerUpgrade(const fs::path &source, const fs::path &lib)
    {
        auto assets = lib / "Assets";
        Check(!CanOfferMakerImport({}, lib) && !CanOfferMakerImport(source, lib), "offered missing maker files");
        for (auto file : {"abdata/abdata", "abdata/chara/oo_base.unity3d", "HoneySelect2_Data/globalgamemanagers",
                          "HoneySelect2_Data/globalgamemanagers.assets",
                          "HoneySelect2_Data/Managed/Assembly-CSharp.dll", "DHH_Data/ModData/dhpost"})
            WriteAtomic(source / file, Bytes{1});
        Check(!CanOfferMakerImport(source, lib), "offered unsupported lighting");
        std::string enabled = "?tag=GraphicEnable&=True&", sky = "?tag=SkyboxID&=5&";
        WriteAtomic(source / "DHH_Data/UserSetting.ini", Bytes(enabled.begin(), enabled.end()));
        WriteAtomic(source / "DHH_Data/GraphicSetting.dhs", Bytes(sky.begin(), sky.end()));
        Check(CanOfferMakerImport(source, lib) && fs::is_empty(assets), "upgrade skipped or silently imported maker");
        std::stop_source cancel;
        try
        {
            ImportMakerResources(
                source, lib,
                [&](const WorkProgress &)
                {
                    cancel.request_stop();
                },
                cancel.get_token());
            throw std::runtime_error("maker cancellation ignored");
        }
        catch (const Cancelled &)
        {
        }
        Check(fs::is_empty(assets) && CanOfferMakerImport(source, lib), "cancelled import left partial assets");
        auto existing = assets / "Maker/profile.json";
        WriteJson(existing, {{"format", "hs2manager-maker"}, {"version", 1}});
        auto hash = HashFile(existing);
        Check(!CanOfferMakerImport(source, lib), "existing maker prompted for replacement");
        bool blocked = false;
        try
        {
            ImportMakerResources(source, lib);
        }
        catch (const std::runtime_error &)
        {
            blocked = true;
        }
        Check(blocked && HashFile(existing) == hash, "existing maker was overwritten");
    }

    void CheckUpgrade(const fs::path &sandbox, const fs::path &runtime)
    {
        auto source = sandbox / "OldGame";
        auto data = sandbox / "Data";
        auto embedded = source / "Manager/Data";
        auto folder = source / "UserData/chara/female";
        auto external = sandbox / "External";
        fs::create_directories(folder);
        fs::create_directories(external);
        AppSettings legacy;
        legacy.GamePath = Utf8(source);
        legacy.ExtraRoots = {Utf8(external)};
        legacy.Save(data);
        auto nested = legacy;
        auto outside = ResourceContext::Resolve(nested, embedded, runtime).Library;
        Check(!Within(outside, source) && !fs::exists(embedded / "Library"), "nested default library");
        nested.GamePath = Utf8(embedded / "Library");
        Check(SamePath(ResourceContext::Resolve(nested, embedded, runtime).Library, outside),
              "retry of previously failed nested upgrade");

        auto settings = AppSettings::Load(data);
        auto context = ResourceContext::Resolve(settings, data, runtime);
        auto lib = context.Library;
        context.Initialize(data, source);
        auto good = folder / "test.png", lost = folder / "stale.png", extra = external / "test.png";
        for (auto &path : {good, lost, extra})
            fs::copy_file(context.Builtin / "female.png", path);
        auto cfg = source / "BepInEx/config/com.bepis.bepinex.sideloader.cfg";
        std::string config = "Additional mods directory = ../OfflineMods\n";
        WriteAtomic(cfg, Bytes(config.begin(), config.end()));
        std::string extraId, lostId;
        {
            CardRepository repo(data);
            auto scan = CardLibraryService(repo).Scan(legacy.ScanRoots());
            Check(scan.Valid == 3, "legacy scan");
            extraId = repo.FindByPath(extra)->Id;
            lostId = repo.FindByPath(lost)->Id;
            repo.UpdateMetadata({extraId, lostId},
                                [](auto &card)
                                {
                                    card.Favorite = true;
                                    card.Notes = "升级前";
                                    card.Collection = "旧收藏";
                                    card.Tags = {"标签"};
                                });
            fs::rename(lost, sandbox / "disconnected.png");
            context.Migrate(repo, sandbox / "OLDGAME");
            Check(fs::exists(lib / "UserData/chara/female/test.png") &&
                      repo.FindById(lostId)->Availability == FileAvailability::Missing,
                  "a missing card blocked the migration");
            CheckMakerUpgrade(Path(settings.MigrationSource), lib);
            settings.MigrationSource.clear();
            settings.ExtraRoots.clear();
            settings.Save(data);
            auto first = CardLibraryService(repo).Scan(settings.ScanRoots());
            Check(first.Valid == 2 && repo.All().size() == 3, "external card duplicated");
            auto migrated = repo.FindById(extraId).value();
            Check(migrated.Path.find('/') == std::string::npos && repo.FindByPath(Path(migrated.Path))->Id == extraId &&
                      migrated.Favorite && migrated.Notes == "升级前" &&
                      migrated.Tags == std::vector<std::string>{"标签"} && migrated.Collection == "旧收藏",
                  "external card identity or metadata changed");
            Check(!ResourceContext::PendingSummary(repo).empty(), "offline items forgotten");
        }
        {
            CardRepository repo(data);
            Check(!ResourceContext::PendingSummary(repo).empty(), "retry state not persisted");
            auto modified = lib / "UserData/chara/female/test.png";
            fs::copy_file(context.Builtin / "male.png", modified, fs::copy_options::overwrite_existing);
            auto updated = HashFile(modified);
            fs::rename(sandbox / "disconnected.png", lost);
            context.Migrate(repo, {});
            auto back = repo.FindById(lostId).value();
            Check(back.Availability == FileAvailability::Available && back.Favorite && back.Notes == "升级前" &&
                      HashFile(Path(back.Path)) == HashFile(lost) && HashFile(modified) == updated,
                  "retry did not preserve edits or card metadata");
            Check(!ResourceContext::PendingSummary(repo).empty(), "pending MOD directory lost");
            auto mod = sandbox / "OfflineMods/demo.zipmod";
            WriteAtomic(mod, Bytes{1, 2, 3});
            fs::rename(source, sandbox / "DisconnectedGame");
            context.Migrate(repo, {});
            Check(HashFile(lib / "mods/Additional/demo.zipmod") == HashFile(mod) &&
                      ResourceContext::PendingSummary(repo).empty(),
                  "MOD retry required original game");
            context.Migrate(repo, {});
            Check(CardLibraryService(repo).Scan(settings.ScanRoots()).Valid == 3 && repo.All().size() == 3,
                  "retry created duplicates");
        }
    }
}

int wmain(int argc, wchar_t **argv)
{
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    try
    {
        Check(argc >= 2, "Missing runtime");
        fs::path runtime = argv[1];
        auto temp = fs::temp_directory_path() / Path("Standalone-" + NewId());
        auto data = argc > 2 ? fs::absolute(argv[2]) : temp;
        if (argc == 2)
        {
            fs::create_directories(temp / "Runtime/Resources");
            fs::copy(runtime / "Standalone", temp / "Runtime/Resources/Standalone", fs::copy_options::recursive);
            fs::copy_file(runtime / "classdata.tpk", temp / "Runtime/classdata.tpk");
            runtime = temp / "Runtime";
            CheckUpgrade(temp / "Upgrade", runtime);
        }
        {
            AppSettings s;
            auto context = ResourceContext::Resolve(s, data, runtime);
            auto lib = context.Library;
            context.Initialize(data);
            context.VerifyResources();
            Check(!fs::exists(lib / "abdata") && !fs::exists(lib / "HoneySelect2_Data"), "game files");
            CardRepository repo(data);
            creation::CreationService service(lib, data, runtime);
            auto old = data / "Old";
            fs::create_directories(old / "UserData/chara/female");
            auto path = old / "UserData/chara/female/test.png";
            fs::copy_file(context.Builtin / "female.png", path);
            for (auto name : {"mods/sample/readme.txt", "BepInEx/plugins/sample/data.bin", "UserData/Overlays/mask.png",
                              "abdata/stock.bin", "HoneySelect2_Data/Managed/stock.dll"})
            {
                fs::create_directories((old / name).parent_path());
                WriteAtomic(old / name, Bytes{1, 2, 3});
            }
            auto legacy = AppSettings{};
            legacy.GamePath = Utf8(old);
            auto upgrade = ResourceContext::Resolve(legacy, data, runtime);
            Check(legacy.Standalone && legacy.MigrationSource == Utf8(old) && upgrade.Library == lib,
                  "legacy configuration");
            bool blocked = false;
            try
            {
                ResourceContext{old / "Inside", context.Builtin}.Initialize(data, old);
            }
            catch (const std::invalid_argument &)
            {
                blocked = true;
            }
            Check(blocked && !fs::exists(old / "Inside"), "migration created a directory under source");
            auto card = CardParser().Parse(path);
            Check(card.Status == CardStatus::Valid, card.Error);
            card.Favorite = true;
            card.Notes = "迁移";
            repo.Save(card);
            std::stop_source cancel;
            cancel.request_stop();
            try
            {
                context.Migrate(repo, old, {}, cancel.get_token());
                throw std::runtime_error("cancel ignored");
            }
            catch (Cancelled const &)
            {
            }
            Check(repo.FindById(card.Id)->Path == card.Path, "cancel changed source");
            context.Migrate(repo, old);
            for (auto name :
                 {"mods/sample/readme.txt", "BepInEx/plugins/sample/data.bin", "UserData/Overlays/mask.png"})
                Check(HashFile(old / name) == HashFile(lib / name), "missing migrated resource");
            Check(!fs::exists(lib / "abdata") && !fs::exists(lib / "HoneySelect2_Data"), "copied stock data");
            auto moved = repo.FindById(card.Id).value();
            Check(moved.Favorite && moved.Notes == card.Notes && Within(Path(moved.Path), lib) &&
                      HashFile(Path(moved.Path)) == HashFile(path),
                  "incomplete copy");
            context.Migrate(repo, old);
            Check(repo.All().size() == 1, "duplicate card on retry");
            fs::rename(old, data / "Disconnected");
            s.Save(data);
            Check(AppSettings::Load(data).ScanRoots().size() == 2, "library roots");
            Check(CardLibraryService(repo).Scan(s.ScanRoots()).Valid == 1, "scan");
            for (int sex : {0, 1})
            {
                auto doc = service.DefaultCharacter(sex);
                Check(doc.Sex() == sex && doc.Contains("body.shapeValueBody[32]"), "default card invalid");
                auto project = service.Create("角色", "character", sex);
                auto geometry = service.Reference(project->State());
                Check(!geometry.Bones.empty() && !geometry.Meshes.empty(), "missing reference");
                auto edited = doc.WithValue("face.shapeValueFace[0]", .95f);
                Check(!edited.ContentEquals(doc), "draft");
                if (argc > 2)
                {
                    auto folder = data / (sex ? "Female" : "Male");
                    creation::CharacterRenderBatch batch(lib, data, runtime, {});
                    Json args = {{"views", {"front", "face"}}, {"width", 480}, {"height", 640}};
                    auto images = batch.Render(doc, args, folder, {});
                    auto changed = batch.Render(edited, args, folder / "Edit", {});
                    Check(HashFile(Path(images["images"][1]["path"])) != HashFile(Path(changed["images"][1]["path"])),
                          "unchanged face");
                    std::cout << images.dump() << std::endl;
                    if (argc > 3)
                    {
                        NativeCharacterService characters(lib, data, runtime / "classdata.tpk");
                        auto result = characters.Prepare(card, &edited);
                        auto head = std::find_if(result.Scene->Renderers.begin(), result.Scene->Renderers.end(),
                                                 [](auto &r)
                                                 {
                                                     return r->Role == "head";
                                                 });
                        Check(head != result.Scene->Renderers.end() && (*head)->Mesh->BlendShapes.size() > 50,
                              "missing face shapes");
                        auto overlay = creation::ApplyOverlay(edited, {{"target", "face"}},
                                                              ReadFile(folder / "face.png", 4096 * 4096));
                        auto layered = characters.Prepare(card, &overlay);
                        auto applied = std::find_if(layered.Scene->Renderers.begin(), layered.Scene->Renderers.end(),
                                                    [](auto &r)
                                                    {
                                                        return r->Role == "head";
                                                    });
                        Check(applied != layered.Scene->Renderers.end() &&
                                  (*applied)->Diffuse->Bytes != (*head)->Diffuse->Bytes,
                              "embedded overlay not applied");
                        auto covered = [&]()
                        {
                            int count = 0;
                            for (auto &r : result.Scene->Renderers)
                                if (r->Role == "body" && r->Slot > 0 && r->Visible())
                                    ++count;
                            return count;
                        };
                        Check(covered() == 0, "base layer not hidden");
                        result.Scene->Definition->Visibility.Clothing = 2;
                        ApplyCharacterVisibility(*result.Scene);
                        Check(covered() > 0, "missing base layer after clothing change");
                        result.Scene->Definition->Visibility.Clothing = 0;
                        ApplyCharacterVisibility(*result.Scene);
                        GraphicsDevice graphics;
                        ExportNativeCharacter(graphics, *result.Scene, *result.Assets, argv[3], folder / "FBX", 0);
                        ExportNativeScene(graphics, *result.Scene, *result.Assets, folder / "FBX", {}, true);
                        if (sex == 1)
                        {
                            project->Edit("选择挂点",
                                          [](auto &state)
                                          {
                                              state.Character = state.Character->WithValue("accessory.parts[0].type",
                                                                                           std::int64_t(351));
                                          });
                            auto item = service.NewAsset(project->State(), "accessory", "accessory.parts[0].id",
                                                         "测试配饰", "351::1");
                            auto part =
                                asset::BuildRecipe({{"operations", Json::array({{{"op", "primitive"},
                                                                                 {"primitive", "sphere"},
                                                                                 {"name", "testAccessory"},
                                                                                 {"radius", .35},
                                                                                 {"rings", 8},
                                                                                 {"segments", 12},
                                                                                 {"position", {1.2, 14.8, .8}}}})}},
                                                   geometry);
                            item.Bones = part.Bones;
                            creation::CreationObject object;
                            object.Mesh = creation::MeshDocument::FromMesh(part.Meshes.at(0));
                            item.Objects.push_back(object);
                            project->Edit("添加配饰",
                                          [&](auto &state)
                                          {
                                              state.Assets.push_back(item);
                                          });
                            auto hair =
                                service.NewAsset(project->State(), "hair", "hair.parts[0].id", "测试发型", "300::1");
                            hair.Bones = part.Bones;
                            object.Id = NewId();
                            hair.Objects.push_back(object);
                            project->Edit("添加素材",
                                          [&](auto &state)
                                          {
                                              state.Assets.push_back(hair);
                                          });
                            auto clothes = service.NewAsset(project->State(), "clothes", "clothes.parts[7].id",
                                                            "测试鞋子", "247::1");
                            clothes.Bones = part.Bones;
                            object.Id = NewId();
                            clothes.Objects.push_back(object);
                            project->Edit("添加服装",
                                          [&](auto &state)
                                          {
                                              state.Assets.push_back(clothes);
                                          });
                            auto build = service.Build(
                                {project->Snapshot(), project->Directory(), project->Guid(), project->Revision()});
                            Check(!build.Mod.empty() && build.Character.has_value(), "missing zipmod/card");
                            project->AcceptBuild(build.Report, *build.Character, project->Revision());
                            auto plan = service.PlanInstall(project->State(), project->Id());
                            Check(plan.Conflicts.empty(), plan.Summary());
                            auto installed = service.Install(plan);
                            Check(installed.Status == "installed", "installation failed");
                            service.Rollback(installed.Id);
                            Check(!fs::exists(lib / "mods/HS2Manager" / Path(project->Id() + ".zipmod")),
                                  "rollback failed");
                        }
                    }
                }
            }
        }
        if (argc == 2)
            fs::remove_all(temp);
        std::cout << "PASS independent library" << std::endl;
        return 0;
    }
    catch (std::exception const &e)
    {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}
