#include "Model/ModelExportInternal.h"
#include "Character/CharacterFraming.h"
#include "Common/RenderMath.h"
#include "Images/ImageFiles.h"
#include "Library/StandaloneLibrary.h"
#include "Pipeline/IndependentFrame.h"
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
        auto body = MeasureDrawnBounds(scene);
        auto face = MeasureDrawnBounds(scene, true);
        auto center = body.Center;
        float aspect = float(width) / height;
        float distance = CharacterDistance(body, aspect, false);
        std::swap(body.Extents.x, body.Extents.z);
        float side = CharacterDistance(body, aspect, false);
        auto view = [](const char *name, Vector3 target, Vector3 offset)
        {
            return Json{
                {"Name", name}, {"Target", Point(target)}, {"Position", Point(Add(target, offset))}, {"Fov", 35}};
        };
        return Json::array({view("front", center, {0, 0, distance}), view("side", center, {side, 0, 0}),
                            view("back", center, {0, 0, -distance}),
                            view("face", face.Center, {0, 0, CharacterDistance(face, aspect, true)})});
    }

    Vector3 Vector(const Json &v)
    {
        return {v.at("x"), v.at("y"), v.at("z")};
    }

    // 批量检查装配时也走真实的蒙皮和静止姿态。只统计实际绘制的索引，不让不可见的辅助点撑大包围盒。
    Json GeometryReport(NativeCharacterScene &scene)
    {
        if (!scene.Definition->Standalone)
            throw std::runtime_error("独立装配检查意外使用了外部基础场景");
        Json meshes = Json::array(), joints = Json::object(), edits = Json::object();
        for (auto &[name, bone] : scene.Bones)
            joints[name] = Point(bone->Position());
        for (auto &change : scene.Definition->BoneModifiers)
            edits[change.Name] = {
                {"scale", Point(change.Scale)}, {"length", change.Length}, {"offset", Point(change.Position)}};
        for (auto &r : scene.Renderers)
        {
            if (!r->Visible() || !r->Mesh)
                continue;
            auto &mesh = *r->Mesh;
            auto positions = r->BakeReferenceMesh().Positions;
            Vector3 lo{FLT_MAX, FLT_MAX, FLT_MAX}, hi{-FLT_MAX, -FLT_MAX, -FLT_MAX};
            std::vector<bool> used(positions.size());
            size_t count = 0;
            for (auto &sub : mesh.Submeshes)
                for (int j = 0; j < sub.IndexCount; ++j)
                {
                    size_t i = mesh.Index(size_t(sub.FirstIndex) + j) + sub.BaseVertex;
                    if (used.at(i))
                        continue;
                    used[i] = true;
                    ++count;
                    auto p = r->Node->TransformPoint(positions[i]);
                    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                        throw std::runtime_error("网格坐标无效 " + mesh.Name);
                    lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
                    hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
                }
            if (!count)
                continue;
            meshes.push_back({{"name", mesh.Name},
                              {"node", r->Node->Name},
                              {"role", r->Role},
                              {"slot", r->Slot},
                              {"builtin", r->Part->Prefab.Bundle == "builtin"},
                              {"vertices", count},
                              {"min", Point(lo)},
                              {"max", Point(hi)},
                              {"texture", r->Diffuse ? r->Diffuse->Name : ""},
                              {"material", r->Materials.empty() ? "" : r->Materials.front()->Name}});
        }
        auto [center, size] = MeasureReferenceBounds(scene);
        return {{"meshes", meshes},
                {"joints", joints},
                {"center", Point(center)},
                {"size", Point(size)},
                {"modifiers", edits}};
    }

    // 整批共用设备和驱动的着色器缓存。每张卡的目录、资源索引、GPU 网格和材质仍然单独持有。
    struct Devices
    {
        std::unique_ptr<GraphicsDevice> Hardware, Software;

        GraphicsDevice &Get(bool software = false)
        {
            auto &device = software ? Software : Hardware;
            if (!device)
                device = std::make_unique<GraphicsDevice>(software);
            else
                device->Context()->ClearState();
            return *device;
        }
    };

    void RenderCard(Devices &devices, const fs::path &library, const fs::path &runtime, const fs::path &output,
                    const std::wstring &option, const CardRecord &card, PreviewResources resources,
                    bool saveParts = false)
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
        else if (option == L"inspect" || option == L"inspect-gpu")
            height = 720;
        else if (option == L"720" || option == L"1080" || option == L"2160")
            height = std::stoi(option);
        else
            throw std::invalid_argument("支持 720、1080、2160、inspect、inspect-gpu 或相机配置 JSON");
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
        if (!d.Standalone)
            throw std::runtime_error("离线预览只接受独立场景");
        NativeCharacterRuntime player(prepared.Scene, prepared.Assets, runtime / "native/win-x64");
        float time = 0;
        if (supplied)
        {
            auto motion = fixture.value("Motion", d.MotionState);
            // 游戏中的默认静止待机与独立骨架的待机共用相机，保留原始对照记录中的动作名称。
            if (motion == "Idle_00")
                motion = "idle";
            if (motion != "idle" && motion != "mannequin" && motion != "wave" && motion != "look")
                throw std::invalid_argument("不支持的独立动作");
            player.Motion({"builtin", motion});
            time = fixture.value("Time", 0.f);
        }
        std::cout << "motion=" << d.MotionState << " renderers=" << scene.Renderers.size() << std::endl;
        player.Update(time);
        if (option == L"inspect" || option == L"inspect-gpu")
        {
            auto report = GeometryReport(scene);
            report["cardHash"] = hash;
            report["builtin"] = d.Standalone;
            report["diagnostics"] = scene.Diagnostics;
            if (option == L"inspect-gpu")
            {
                IndependentFrame frame(devices.Get(), scene, {});
                auto views = AutoViews(scene, width, height);
                Json counts = Json::object();
                for (const auto &view : views)
                {
                    NativeRenderCamera camera;
                    camera.Position = Vector(view.at("Position"));
                    camera.Target = Vector(view.at("Target"));
                    camera.FieldOfView = view.at("Fov").get<float>();
                    camera.Near = .08f;
                    camera.Far = 1000;
                    auto tally = frame.MeasureParts(camera, width, height);
                    if (tally.at("background") + tally.at("mixed") >= size_t(width) * height)
                        throw std::runtime_error("部件可见性检查出现空帧");
                    counts[view.at("Name").get<std::string>()] = tally;
                }
                report["coverage"] = {{"width", width}, {"height", height}, {"views", std::move(counts)}};
            }
            WriteJson(output / "geometry.json", report);
            return;
        }
        NativeRenderCamera camera;
        camera.Near = supplied ? fixture.at("Near").get<float>() : d.Environment.Camera.Float("near clip plane", .08f);
        camera.Far = supplied ? fixture.at("Far").get<float>() : d.Environment.Camera.Float("far clip plane", 1000);
        if (!supplied)
            fixture = {{"CardHash", hash},  {"Width", width},
                       {"Height", height},  {"Near", camera.Near},
                       {"Far", camera.Far}, {"Motion", d.MotionState},
                       {"Frames", 48},      {"Views", AutoViews(scene, width, height)}};
        auto &graphics = devices.Get(fixture.value("Software", false));
        IndependentFrame pipeline(graphics, scene, {});
        auto render = [&](const std::string &name, bool labels = false)
        {
            const auto &frame = labels ? pipeline.DrawParts(camera, width, height) : pipeline.Draw(camera, width, height);
            auto pixels = graphics.Readback(frame.Texture.Get());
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
            // 先以固定姿势初始化光晕缓冲与驱动状态。避免首个冷帧与同设备后续帧出现色阶舍入差异。
            if (index == 1)
                pipeline.Draw(camera, width, height);
            render(name);
            if (saveParts)
                render(name + "-parts", true);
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
                                          {"partMasks", saveParts},
                                          {"parts", parts},
                                          {"motion", d.MotionState},
                                          {"diagnostics", scene.Diagnostics},
                                          {"renderers", scene.Renderers.size()}});
    }

    void RenderBatch(Devices &devices, const fs::path &library, const fs::path &runtime, const fs::path &output,
                     const fs::path &plan)
    {
        auto config = Json::parse(ReadFile(plan, 8 << 20));
        const auto &cases = config.at("cases");
        if (!cases.is_array() || cases.empty() || !fs::create_directories(output))
            throw std::runtime_error("批量清单为空或输出目录已存在");
        Json cards = Json::array();
        for (const auto &entry : cases)
        {
            // 批量输入只传卡片和相机文件。绝不把参考图、上一个角色的素材或调用方给出的路径用于输出。
            auto input = fs::canonical(Path(entry.at("card").get<std::string>()));
            auto fixture = fs::canonical(Path(entry.at("fixture").get<std::string>()));
            if (_wcsicmp(input.extension().c_str(), L".png") || fixture.extension() != L".json")
                throw std::invalid_argument("需要 PNG 人物卡和相机 JSON");
            auto session = TemporaryPreviewSession::Open(input, library, runtime / "Data", runtime / "native/win-x64/7z.dll");
            auto &item = session->Cards.at(0);
            auto hash = HashFile(input);
            std::cout << cards.size() + 1 << "/" << cases.size() << " " << hash << std::endl;
            RenderCard(devices, library, runtime, output / hash, fixture.wstring(), item.Card, item.Resources,
                       config.value("parts", false));
            cards.push_back({{"directory", hash}, {"hash", hash}, {"mods", item.Resources->Index.Files.size()},
                             {"warnings", session->Warnings}});
        }
        WriteJson(output / "archive.json", {{"cards", cards}});
    }
}

int wmain(int argc, wchar_t **argv)
{
    try
    {
        if (argc < 4 || argc > 5)
            throw std::invalid_argument("Usage: HS2MakerRender <library> <card.png|folder|archive> <new-output> "
                                        "[720|1080|2160|inspect|inspect-gpu|fixture.json] or "
                                        "HS2MakerRender <library> --batch <new-output> <plan.json>");
        CheckHResult(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "COM");

        struct Apartment
        {
            ~Apartment()
            {
                CoUninitialize();
            }
        } apartment;

        auto library = fs::absolute(argv[1]).lexically_normal();
        fs::path output = fs::absolute(argv[3]);
        wchar_t executable[32768]{};
        auto length = GetModuleFileNameW(nullptr, executable, 32768);
        if (!length || length == 32768)
            throw std::runtime_error("无法定位渲染程序");
        fs::path runtime = fs::path(executable).parent_path(), data = runtime / "Data";
        if (fs::exists(output))
            throw std::invalid_argument("请指定尚不存在的新输出目录");
        // 与桌面端执行相同的资源校验和目录检查。首次运行无需先启动界面，
        // 已有标记也不能跳过对安装目录、链接和库版本的检查。
        ResourceContext context{library, runtime / "Resources/Standalone"};
        context.VerifyResources();
        context.Initialize(data);
        const std::wstring option = argc == 5 ? argv[4] : L"2160";
        const bool supplied = fs::path(option).extension() == L".json";
        Devices devices;
        if (std::wstring_view(argv[2]) == L"--batch")
        {
            if (!supplied)
                throw std::invalid_argument("批量渲染需要清单 JSON");
            RenderBatch(devices, library, runtime, output, option);
            return 0;
        }
        auto input = fs::canonical(argv[2]);
        if (fs::is_regular_file(input) && _wcsicmp(input.extension().c_str(), L".png") == 0)
        {
            auto session = TemporaryPreviewSession::Open(input, library, data, runtime / "native/win-x64/7z.dll");
            auto &item = session->Cards.at(0);
            RenderCard(devices, library, runtime, output, option, item.Card, item.Resources);
        }
        else
        {
            auto session = TemporaryPreviewSession::Open(input, library, data, runtime / "native/win-x64/7z.dll");
            if (supplied && session->Cards.size() != 1)
                throw std::invalid_argument("多角色验证需指定输出分辨率，单张卡可复用相机配置");
            if (!fs::create_directories(output))
                throw std::runtime_error("无法创建新输出目录");
            Json cards = Json::array();
            for (auto &item : session->Cards)
            {
                auto folder = "card-" + std::to_string(cards.size() + 1);
                std::cout << folder << std::endl;
                RenderCard(devices, library, runtime, output / folder, option, item.Card, item.Resources);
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
