#include "CreationService.h"
#include "SharedAssets.h"
#include "Character/CharacterAssembly.h"
#include "Character/IndependentTexture.h"
#include "Character/IndependentFitting.h"
#include "Character/IndependentWearable.h"
#include "Runtime/CharacterRuntime.h"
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

    void CheckIndependentTextures()
    {
        GpuTextureData bc;
        bc.Width = 5;
        bc.Height = 3;
        bc.Format = 10;
        bc.Bytes = {0, 248, 0, 0, 0, 0, 0, 0, 224, 7, 0, 0, 0, 0, 0, 0};
        auto image = independent::Rgba(bc);
        Check(image.Format == 4 && image.Bytes.size() == 60 && image.Bytes[0] == 255 && image.Bytes[1] == 0 &&
                  image.Bytes[57] == 255 && image.Bytes[59] == 255,
              "BC1 edge blocks or RGB order");
        bc.Width = bc.Height = 4;
        bc.Format = 12;
        bc.Bytes = {220, 0, 1, 0, 0, 0, 0, 0, 31, 0, 0, 0, 0, 0, 0, 0};
        image = independent::Rgba(bc);
        Check(image.Bytes[2] == 255 && image.Bytes[3] == 0 && image.Bytes[7] == 220, "BC3 alpha index");
        bc.Bytes.pop_back();
        bool refused = false;
        try
        {
            independent::Rgba(bc);
        }
        catch (const std::runtime_error &)
        {
            refused = true;
        }
        Check(refused, "truncated BC3 block accepted");
        bc.Width = bc.Height = 1;
        bc.Format = 26;
        bc.Bytes = {32, 192, 7, 0, 0, 0, 0, 0};
        Check(independent::Rgba(bc).Bytes == Bytes{255, 0, 0, 255}, "BC4 upper endpoint");
        bc.Format = 27;
        bc.Bytes.insert(bc.Bytes.end(), {99, 47, 1, 0, 0, 0, 0, 0});
        Check(independent::Rgba(bc).Bytes == Bytes{255, 47, 0, 255}, "BC5 channel order");
        bc.Format = 5;
        bc.Bytes = {45, 30, 15, 85};
        Check(independent::Rgba(bc).Bytes == Bytes{30, 15, 85, 45}, "ARGB order");
    }

    void CheckSkinSurface(const independent::Rig &rig)
    {
        NativeSceneRenderer item;
        item.Mesh = std::make_shared<GpuMeshData>();
        std::array<independent::Vertex, 4> quad{};
        for (int i = 0; i < 4; ++i)
        {
            quad[i].Position = {float(i & 1), float(i >> 1), 0};
            quad[i].Normal = {0, 0, 1};
            quad[i].UV = {quad[i].Position.x, quad[i].Position.y};
            quad[i].Attach(i & 1);
        }
        rig.SetMesh(item, quad);
        auto &mesh = *item.Mesh;
        const unsigned ids[]{0, 1, 2, 2, 1, 3};
        mesh.IndexSize = 4;
        mesh.IndexBytes.resize(sizeof(ids));
        std::memcpy(mesh.IndexBytes.data(), ids, sizeof(ids));
        mesh.Submeshes = {{0, 6}};
        auto &frame = mesh.BlendShapes.emplace_back().Frames.emplace_back();
        frame.Weight = 100;
        frame.Indices = {1};
        frame.Positions = {{0, .4f, 0}};
        independent::RefineSkin(mesh, {});
        Check(mesh.VertexCount == 9 && mesh.Submeshes.front().IndexCount == 24, "subdivision duplicated shared edge");
        int center = 0;
        for (int i = 4; i < mesh.VertexCount; ++i)
        {
            if (mesh.Read(0, i, 0) != .5f || mesh.Read(0, i, 1) != .5f)
                continue;
            ++center;
            auto it = std::find(frame.Indices.begin(), frame.Indices.end(), unsigned(i));
            Check(it != frame.Indices.end() && frame.Positions.at(it - frame.Indices.begin()).y == .2f &&
                      mesh.Read(12, i, 0) == .5f && mesh.Read(12, i, 1) == .5f && mesh.Read(4, i, 0) == .5f &&
                      mesh.Read(4, i, 1) == .5f,
                  "subdivision lost skin, morph or UV interpolation");
        }
        Check(center == 1, "subdivision lost planar midpoint");
    }

    void CheckLayeredClothes(const independent::Rig &rig)
    {
        // 两层面料都比常用碰撞间隔更接近体表，拟合后仍应看得见外圈的腰带。
        NativeCharacterScene scene;
        auto r = std::make_shared<NativeSceneRenderer>();
        r->Mesh = std::make_shared<GpuMeshData>();
        r->Part = std::make_shared<CharacterPart>();
        r->Role = "clothes";
        r->Slot = 1;
        std::vector<Vector3> body{{0, 8, 1}, {.4f, 8, 1}, {0, 8.4f, 1}};
        std::array<independent::Vertex, 6> vertices{};
        for (int i = 0; i < 6; ++i)
        {
            vertices[i].Position = body[i % 3];
            vertices[i].Position.z += i < 3 ? -.01f : .04f;
            vertices[i].Normal = {0, 0, 1};
            vertices[i].Attach(0);
        }
        rig.SetMesh(*r, vertices);
        r->Mesh->IndexSize = 2;
        r->Mesh->IndexBytes = {0, 0, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0};
        r->Mesh->Submeshes = {{0, 6}};
        scene.Renderers.push_back(r);
        const independent::Corner corners[]{{0, {}}, {1, {}}, {2, {}}};
        const unsigned indices[]{0, 1, 2};
        std::vector<int> hidden(body.size(), -1);
        independent::FitClothes(rig, scene, body, corners, indices, hidden, {});
        for (int i = 0; i < 3; ++i)
        {
            float cloth = r->Mesh->Read(0, i, 2), belt = r->Mesh->Read(0, i + 3, 2);
            Check(cloth > 1.02f && belt > cloth + .012f, "fitting flattened overlapping layers");
        }
    }

    void CheckHeels(const independent::Rig &rig)
    {
        NativeCharacterScene scene;
        auto add = [&](int slot, float floor)
        {
            auto r = std::make_shared<NativeSceneRenderer>();
            r->Mesh = std::make_shared<GpuMeshData>();
            r->Part = std::make_shared<CharacterPart>();
            r->Role = "clothes";
            r->Slot = slot;
            std::array<independent::Vertex, 3> vertices{};
            vertices[0].Position = {rig.Rest[10].x, floor, 1.84f};
            vertices[1].Position = {rig.Rest[16].x, floor, 1.84f};
            vertices[2].Position = {1, slot == 7 ? .73f : 6.f, 1.06f};
            for (auto &v : vertices)
                v.Attach(0);
            rig.SetMesh(*r, vertices);
            r->Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
            r->Mesh->Submeshes = {{0, 3}};
            scene.Renderers.push_back(r);
            return r->Mesh;
        };
        auto shoes = add(7, -.51f), socks = add(6, .18f);
        std::vector<Vector3> body{{rig.Rest[10].x, .18f, 1.84f}, {rig.Rest[16].x, .18f, 1.84f}};
        std::vector<int> hidden(body.size(), -1);
        independent::FitClothes(rig, scene, body, {}, {}, hidden, {});
        Check(socks->Read(0, 2, 1) == 6.f && socks->Read(0, 2, 2) == 1.06f, "heel changed upper leg");
        for (int i = 0; i < 2; ++i)
            Check(socks->Read(0, i, 2) > body[i].z && socks->Read(0, i, 1) > shoes->Read(0, i, 1) &&
                      socks->Read(0, i, 0) * body[i].x > 0,
                  "hosiery lost heel alignment");
    }

    void CheckIndependentRig(const fs::path &runtime, const fs::path &data, const CharacterDocument &doc)
    {
        AppSettings settings;
        auto ctx = ResourceContext::Resolve(settings, data, runtime);
        ctx.Initialize(data);
        auto brokenProfile = ctx.Library / "Assets/Maker/profile.json";
        WriteJson(brokenProfile, {{"format", "hs2manager-maker"}, {"version", 1}});
        auto before = HashFile(brokenProfile);
        NativeCharacterService service(ctx.Library, data, runtime / "classdata.tpk");
        auto prepared = service.Prepare({}, &doc);
        auto &scene = *prepared.Scene;
        Check(scene.Definition->Standalone && service.Catalog().Builtin() && !scene.Diagnostics.empty() &&
                  HashFile(brokenProfile) == before,
              "incomplete optional resources should use builtin scene");
        Check(!fs::exists(ctx.Library / "abdata") && !fs::exists(ctx.Library / "HoneySelect2_Data"),
              "independent preview accessed game directory");
        auto find = [&](const std::string &role, int slot)
        {
            for (auto &r : scene.Renderers)
                if (r->Role == role && r->Slot == slot)
                    return r;
            throw std::runtime_error("missing independent renderer " + role);
        };
        auto model = find("body", 0);
        auto &mesh = *model->Mesh;
        int blended = 0;
        for (int i = 0; i < mesh.VertexCount; ++i)
        {
            float total = 0;
            for (int k = 0; k < 4; ++k)
            {
                auto weight = mesh.Read(12, i, k);
                auto index = mesh.Read(13, i, k);
                Check(weight >= 0 && index >= 0 && index < model->Bones.size(), "invalid builtin skin index");
                total += weight;
            }
            Check(std::abs(1 - total) < .0001f, "unnormalized builtin weights");
            if (mesh.Read(12, i, 1) > .05f)
                ++blended;
        }
        Check(blended > 100, "rigid skinning at joints");
        NativeCharacterRuntime player(prepared.Scene, prepared.Assets);
        player.Update(0);
        auto hand = scene.Bones.at("cf_J_Hand_L");
        auto y = hand->Position().y;
        player.Motion({"builtin", "wave"});
        player.Update(.7f);
        Check(hand->Position().y > y + 2, "wave did not move hand");
        player.Motion({"builtin", "idle"});
        player.Update(2.4f);
        auto blink = [&](auto renderer)
        {
            return !renderer->BlendWeights.empty() && renderer->Mesh->BlendShapes.back().Name == "Blink" &&
                   renderer->BlendWeights.back() > 95;
        };
        Check(blink(find("head", 0)) && blink(find("face", 2)), "blink detached from eyelashes");
        player.Update(0);
        Check(std::abs(hand->Position().y - y) < .001f, "wave pose persisted after reset");
        scene.Definition->EyeOpenMax = .6f;
        player.Update(.4f);
        Check(std::abs(find("head", 0)->BlendWeights.back() - 40) < .01f, "eye opening override ignored");
        scene.Definition->EyeOpenMax = 1;
        auto hosiery = doc.WithValue("clothes.parts[5].id", independent::Tights)
                           .WithValue("clothes.parts[3].id", independent::StrapShorts);
        auto layered = service.Prepare({}, &hosiery);
        bool toggled = false, shorts = false;
        for (auto &r : layered.Scene->Renderers)
            if (r->Mesh->Name == "strap_shorts")
            {
                auto &cloth = *r->Diffuse;
                shorts = cloth.Width == 256 && cloth.Height == 256 && cloth.Bytes[3] == 0 &&
                         cloth.Bytes[4 * 95 + 3] == 255 && cloth.Bytes[4 * (128 * 256 + 170) + 3] == 255;
            }
            else if (r->Mesh->Name == "tights")
            {
                Check(!r->Visible(), "tights overlap full length jeans");
                layered.Scene->Definition->Visibility = {1, true};
                ApplyCharacterVisibility(*layered.Scene);
                toggled = r->Visible() && r->Mesh->IndexBytes.size() > 8192;
            }
        Check(toggled && shorts, "layered legwear missing after clothing state change");
        auto skirt = hosiery.WithValue("clothes.parts[1].id", 3);
        auto skirted = service.Prepare({}, &skirt);
        auto innerVisible = [&](int slot)
        {
            return std::any_of(skirted.Scene->Renderers.begin(), skirted.Scene->Renderers.end(),
                               [&](const auto &r)
                               {
                                   return r->Role == "clothes" && r->Slot == slot && r->Visible();
                               });
        };
        Check(!innerVisible(3) && innerVisible(5), "wrong inner layer visible with builtin skirt");
        skirted.Scene->Definition->Visibility = {1, true};
        ApplyCharacterVisibility(*skirted.Scene);
        Check(innerVisible(3) && innerVisible(5), "skirt permanently removed the inner layer");
        independent::Surface surface;
        surface.Material = std::make_shared<GpuMaterialData>();
        surface.Material->Name = " coat (Instance)";
        CharacterDefinition edits;
        MaterialEdit edit;
        edit.Slot = 2;
        edit.ObjectType = 1;
        edit.Kind = "color";
        edit.Name = "coat";
        edit.Property = "_Color";
        edit.Values = {.7f, .3f, .1f, 1.f};
        edits.MaterialEdits.push_back(edit);
        edit.Kind = "float";
        edit.Property = "_Glossiness";
        edit.Number = .8f;
        edits.MaterialEdits.push_back(edit);
        edit.Kind = "texture";
        edit.Property = "_MainTex";
        edit.Texture = EmbeddedTextureReference{ctx.Builtin / "female.png", 0, 0};
        edits.MaterialEdits.push_back(edit);
        independent::ApplyMaterialEdits(surface, edits, "clothes", 0);
        Check(!surface.Texture && surface.Material->Colors.empty(), "wrong material edited");
        independent::ApplyMaterialEdits(surface, edits, "clothes", 2);
        Check(surface.Texture && surface.Texture->Width == 504 && surface.Texture->Height == 704 &&
                  surface.Material->Colors.at("_Color").x == .7f &&
                  surface.Material->Floats.at("IndependentGloss") == .8f,
              "embedded material overrides ignored");
        auto jewellery =
            doc.WithValue("accessory.parts[0].type", 361).WithValue("accessory.parts[0].id", independent::Bangle);
        auto accessorized = service.Prepare({}, &jewellery);
        NativeCharacterRuntime mounted(accessorized.Scene, accessorized.Assets);
        bool checked = false;
        for (auto &r : accessorized.Scene->Renderers)
            if (r->Mesh->Name == "bangle")
            {
                checked = true;
                int bone = int(r->Mesh->Read(13, 0, 0));
                Check(r->Visible() && r->Bones.at(bone) == accessorized.Scene->Bones.at("cf_J_ArmLow01_R"),
                      "accessory not attached to wrist");
                mounted.Visibility({0, false});
                Check(!r->Visible(), "accessory visibility off");
                mounted.Visibility({0, true});
                Check(r->Visible(), "accessory visibility on");
            }
        Check(checked, "missing independent wrist accessory");
        auto dress = doc.WithValue("clothes.parts[0].id", 202).WithValue("clothes.parts[1].id", 0);
        auto fitted = service.Prepare({}, &dress);
        bool found = false;
        for (auto &r : fitted.Scene->Renderers)
            if (r->Mesh->Name == "mandarin")
            {
                found = r->Visible() && r->Mesh->VertexCount > 1000 && r->Diffuse->Width == 1024;
                r->Mesh->Validate();
                size_t opening = 0;
                for (size_t i = 3; i < r->Diffuse->Bytes.size(); i += 4)
                    opening += r->Diffuse->Bytes[i] == 0;
                Check(opening > 5000 && opening < 20000, "invalid neckline coverage");
                for (int i = 0; i < r->Mesh->VertexCount; ++i)
                {
                    float v = r->Mesh->Read(4, i, 1);
                    Check(v >= 0 && v <= 1, "slanted hem UV outside pattern");
                }
            }
        Check(found && doc.ContentEquals(*prepared.Document), "independent dress or source preservation");
        independent::Rig rig;
        rig.Bones = model->Bones;
        for (auto b : rig.Bones)
            rig.Rest.push_back(b->Position());
        CheckSkinSurface(rig);
        CheckLayeredClothes(rig);
        CheckHeels(rig);
        GpuPrefabData prefab;
        prefab.RootId = 1;
        auto add = [&](int id, int parent, const std::string &name, bool active)
        {
            auto &n = prefab.Nodes.emplace_back();
            n.Id = id;
            n.ParentId = parent;
            n.Name = name;
            n.Active = active;
        };
        add(1, 0, "wearable", true);
        add(2, 1, "n_top_a", false);
        add(3, 1, "n_top_b", true);
        add(4, 1, "cf_J_Spine03_s", true);
        Parameter empty;
        independent::Wearable wearable(prefab, rig, "clothes", 0, empty, empty);
        NativeSceneRenderer shirt;
        shirt.Mesh = std::make_shared<GpuMeshData>();
        shirt.Source.NodeId = 3;
        shirt.Source.Mesh.PathId = 7;
        Check(!wearable.Visible(shirt.Source), "half and standard meshes drawn together");
        shirt.Source.NodeId = 2;
        Check(wearable.Visible(shirt.Source), "default clothing hidden by prefab selection");
        std::array<independent::Vertex, 3> tri{};
        tri[0].Position = {0, 12, 1};
        tri[1].Position = {1, 12, 1};
        tri[2].Position = {0, 13, 1};
        for (auto &v : tri)
        {
            v.Normal = {0, 0, 1};
            v.Attach(0);
        }
        rig.SetMesh(shirt, tri);
        shirt.Source.Bones.resize(1);
        shirt.Source.Bones[0].PathId = 4;
        shirt.Mesh->BindPoses = {IdentityMatrix()};
        shirt.Mesh->IndexSize = 2;
        shirt.Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
        shirt.Mesh->Submeshes = {{0, 3}};
        wearable.Fit(shirt);
        Check(shirt.Bones.size() == rig.Bones.size() && shirt.Mesh->Read(0, 0, 1) < 12 && shirt.Mesh->Read(0, 0, 1) > 8,
              "external clothing bone did not fit local rig");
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
            CheckIndependentTextures();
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
                if (argc == 2 && sex == 1)
                    CheckIndependentRig(runtime, temp / "IndependentFixture", doc);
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
                        auto baseline =
                            ExportNativeCharacter(graphics, *result.Scene, *result.Assets, argv[3], folder / "FBX", 0);
                        if (sex == 1)
                        {
                            auto extended = edited.WithValue("accessory.parts[0].type", 361)
                                                .WithValue("accessory.parts[0].id", independent::Bangle);
                            auto item = characters.Prepare(card, &extended);
                            auto save = [&](const std::string &name, bool visible)
                            {
                                item.Scene->Definition->Visibility.Accessories = visible;
                                ApplyCharacterVisibility(*item.Scene);
                                fs::create_directories(folder / name);
                                auto report = ExportNativeCharacter(graphics, *item.Scene, *item.Assets, argv[3],
                                                                    folder / name, 0);
                                Check(report.at("Meshes") == baseline.at("Meshes").get<int>() + int(visible),
                                      "FBX accessory visibility");
                            };
                            save("Wrist", true);
                            save("Hidden", false);
                        }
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
