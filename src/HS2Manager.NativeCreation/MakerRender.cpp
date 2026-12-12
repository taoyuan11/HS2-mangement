#include "Model/ModelExportInternal.h"
#include "Common/RenderMath.h"
#include "Images/ImageFiles.h"
#include "Library/StandaloneLibrary.h"
#include "Pipeline/NativeFramePipeline.h"
#include "Runtime/CharacterRuntime.h"
#include "Preview/TemporaryPreviewSession.h"
#include <iostream>

using namespace hs2;

namespace
{
    Json Point(Vector3 v)
    {
        return {{"x", v.x}, {"y", v.y}, {"z", v.z}};
    }

    Json AutoViews(NativeCharacterScene &scene, int width, int height)
    {
        auto [center, size] = MeasureReferenceBounds(scene);
        float distance = std::max(size.y, std::max(size.x, size.z) * height / width) * 1.12f /
                         (2 * std::tan(17.5f * (DirectX::XM_PI / 180)));
        auto view = [](const char *name, Vector3 target, Vector3 offset)
        {
            return Json{
                {"Name", name}, {"Target", Point(target)}, {"Position", Point(Add(target, offset))}, {"Fov", 35}};
        };
        for (auto node : scene.Root->Traverse())
            if (node->Name == "cf_J_Head" || node->Name == "cm_J_Head")
            {
                auto head = Add(node->Position(), {0, scene.Definition->Standalone ? .12f : .65f, .05f});
                return Json::array({view("front", center, {0, 0, distance}), view("side", center, {distance, 0, 0}),
                                    view("back", center, {0, 0, -distance}), view("face", head, {0, 0, 5.94f})});
            }
        throw std::runtime_error("找不到角色头部骨骼");
    }

    Vector3 Vector(const Json &v)
    {
        return {v.at("x"), v.at("y"), v.at("z")};
    }

    void RenderCard(const fs::path &library, const fs::path &runtime, const fs::path &output,
                    const std::wstring &option, const CardRecord &card, PreviewResources resources)
    {
        const bool supplied = fs::path(option).extension() == L".json";
        auto input = Path(card.Path), data = runtime / "Data";
        auto hash = HashFile(input);
        int height = 2160;
        Json fixture;
        if (supplied)
        {
            fixture = Json::parse(ReadFile(fs::path(option), 65536));
            height = fixture.at("Height");
            if (hash != fixture.at("CardHash").get<std::string>() || fixture.at("Frames") != 48 ||
                fixture.at("Views").size() != 4)
                throw std::runtime_error("人物卡或相机配置不匹配");
        }
        else if (option == L"720" || option == L"1080" || option == L"2160")
            height = std::stoi(option);
        else
            throw std::invalid_argument("支持 720、1080、2160 或相机配置 JSON");
        if (height != 720 && height != 1080 && height != 2160)
            throw std::invalid_argument("无效的输出分辨率");
        int width = height * 16 / 9;
        if (supplied && fixture.at("Width") != width)
            throw std::invalid_argument("无效的输出宽高比");
        if (card.Status != CardStatus::Valid)
            throw std::runtime_error(card.Error);
        if (!fs::create_directories(output))
            throw std::runtime_error("无法创建新输出目录");
        NativeCharacterService service(library, data, runtime / "classdata.tpk", resources);
        auto prepared = service.Prepare(card);
        auto &scene = *prepared.Scene;
        auto &d = *scene.Definition;
        NativeCharacterRuntime player(prepared.Scene, prepared.Assets, runtime / "native/win-x64");
        float time = 0;
        if (d.Standalone && supplied)
        {
            auto motion = fixture.value("Motion", d.MotionState);
            if (motion != "idle" && motion != "mannequin" && motion != "wave" && motion != "look")
                throw std::invalid_argument("不支持的独立动作");
            player.Motion({"builtin", motion});
            time = fixture.value("Time", 0.f);
        }
        std::cout << "motion=" << d.MotionState << " renderers=" << scene.Renderers.size() << std::endl;
        player.Update(time);
        NativeRenderCamera camera;
        camera.Near = supplied ? fixture.at("Near").get<float>() : d.Environment.Camera.Float("near clip plane", .08f);
        camera.Far = supplied ? fixture.at("Far").get<float>() : d.Environment.Camera.Float("far clip plane", 1000);
        camera.FieldOfView = 35;
        camera.Position = {0, 15.9255455f, 5.721683f};
        camera.Target = {0, 15.9255455f, -.2183166f};
        auto step = [&]()
        {
            player.AdvanceFrame(1.f / 30, time);
            if (!d.Standalone)
                PoseCharacterFace(scene, 1);
        };
        if (!d.Standalone)
        {
            for (int i = 0; i < 184; ++i)
            {
                if (i == 4)
                    player.ResetFixturePhysics();
                step();
                NativeFramePipeline::CompleteVisibility(scene, camera, width, height);
            }
        }
        if (!supplied)
            fixture = {{"CardHash", hash},  {"Width", width},
                       {"Height", height},  {"Near", camera.Near},
                       {"Far", camera.Far}, {"Motion", d.MotionState},
                       {"Frames", 48},      {"Views", AutoViews(scene, width, height)}};
        GraphicsDevice graphics(fixture.value("Software", false));
        NativeFramePipeline pipeline(graphics, scene, *prepared.Assets);
        auto render = [&](const std::string &name)
        {
            for (int i = 0; i < (d.Standalone ? 1 : 48); ++i)
            {
                step();
                pipeline.Draw(camera, width, height, 0);
            }
            auto pixels = graphics.Readback(pipeline.LastFrame().Texture.Get());
            for (size_t i = 3; i < pixels.size(); i += 4)
                pixels[i] = 255;
            SavePng(output / Path(name + ".png"), width, height, pixels);
        };
        std::vector<std::string> expected{"front", "side", "back", "face"};
        size_t index = 0;
        for (auto &view : fixture.at("Views"))
        {
            auto name = view.at("Name").get<std::string>();
            if (name != expected.at(index++))
                throw std::invalid_argument("Unexpected view");
            camera.Position = Vector(view.at("Position"));
            camera.Target = Vector(view.at("Target"));
            camera.FieldOfView = view.at("Fov");
            pipeline.ResetHistory();
            render(name);
            std::vector<NativeSceneRenderer *> visible;
            for (auto &r : scene.Renderers)
                if (r->Enabled)
                {
                    visible.push_back(r.get());
                    r->Enabled = false;
                }
            render(name + "-background");
            for (auto r : visible)
                r->Enabled = true;
            std::cout << name << std::endl;
        }
        if (HashFile(input) != fixture.at("CardHash").get<std::string>())
            throw std::runtime_error("Card changed during rendering");
        WriteJson(output / "fixture.json", fixture);
        auto parts = Json::array();
        for (auto &p : d.Parts)
            if (p->Role == "hair" || p->Role == "clothes" || p->Role == "accessory")
                parts.push_back({{"role", p->Role},
                                 {"slot", p->Slot},
                                 {"asset", p->Prefab.Asset},
                                 {"builtin", p->Prefab.Bundle == "builtin"},
                                 {"coveredBy", p->CoveredBySlot},
                                 {"visible", std::any_of(scene.Renderers.begin(), scene.Renderers.end(),
                                                         [&](const auto &r)
                                                         {
                                                             return r->Part == p && r->Visible();
                                                         })}});
        WriteJson(output / "scope.json", {{"cameraSource", supplied ? "fixture" : "geometry"},
                                          {"builtin", d.Standalone},
                                          {"parts", parts},
                                          {"motion", d.MotionState},
                                          {"diagnostics", scene.Diagnostics},
                                          {"renderers", scene.Renderers.size()}});
    }
}

int wmain(int argc, wchar_t **argv)
{
    try
    {
        if (argc < 4 || argc > 5)
            throw std::invalid_argument(
                "Usage: HS2MakerRender <library> <card.png|archive> <new-output> [720|1080|2160|fixture.json]");
        CheckHResult(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "COM");

        struct Apartment
        {
            ~Apartment()
            {
                CoUninitialize();
            }
        } apartment;

        fs::path library = fs::canonical(argv[1]), input = fs::canonical(argv[2]), output = fs::absolute(argv[3]);
        wchar_t executable[32768]{};
        auto length = GetModuleFileNameW(nullptr, executable, 32768);
        if (!length || length == 32768)
            throw std::runtime_error("无法定位渲染程序");
        fs::path runtime = fs::path(executable).parent_path(), data = runtime / "Data";
        if (!ResourceContext::Initialized(library))
            throw std::invalid_argument("请指定已初始化的独立库");
        if (fs::exists(output))
            throw std::invalid_argument("请指定尚不存在的新输出目录");
        const std::wstring option = argc == 5 ? argv[4] : L"2160";
        const bool supplied = fs::path(option).extension() == L".json";
        if (_wcsicmp(input.extension().c_str(), L".png") == 0)
            RenderCard(library, runtime, output, option, CardParser().Parse(input), {});
        else
        {
            if (supplied)
                throw std::invalid_argument("压缩包验证需指定输出分辨率");
            auto session = TemporaryPreviewSession::Open(input, library, data, runtime / "native/win-x64/7z.dll");
            if (!fs::create_directories(output))
                throw std::runtime_error("无法创建新输出目录");
            Json cards = Json::array();
            for (auto &item : session->Cards)
            {
                auto folder = "card-" + std::to_string(cards.size() + 1);
                std::cout << folder << std::endl;
                RenderCard(library, runtime, output / folder, option, item.Card, item.Resources);
                cards.push_back({{"directory", folder},
                                 {"path", Utf8(item.Relative)},
                                 {"hash", HashFile(Path(item.Card.Path))},
                                 {"mods", item.Resources->Index.Files.size()}});
            }
            WriteJson(output / "archive.json", {{"cards", cards}, {"warnings", session->Warnings}});
        }
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}
