// Developer-only parameter sweeps. Screenshots are read by the CPU scorer. The renderer
// receives the camera, the independent scene and shared candidate parameters, never reference pixels.
#include "MakerScore.h"
#include "TrialSamples.h"
#include <set>
#include "TrialSceneCache.h"
#include "TrialDrape.h"
#include "Animation/Animation.h"
#include "Animation/SimulationMath.h"
#include "Character/CharacterPreparation.h"
#include "Character/CharacterCatalog.h"
#include "Images/ImageFiles.h"
#include "Library/StandaloneLibrary.h"
#include "Pipeline/IndependentFrame.h"
#include "Preview/TemporaryPreviewSession.h"
#include "Runtime/CharacterRuntime.h"
#include <chrono>
#include <d3dcompiler.h>
#include <future>
#include <iostream>

using namespace hs2;
using namespace hs2::trial;

namespace
{
    using Clock = std::chrono::steady_clock;

    double Seconds(Clock::time_point since)
    {
        return std::chrono::duration<double>(Clock::now() - since).count();
    }

    void Require(bool value, const char *message)
    {
        if (!value)
            throw std::invalid_argument(message);
    }

    struct Programs
    {
        IndependentPrograms Override;
        ComPtr<ID3D11Buffer> Constants;

        // Optional input b3 for a shared calibration shader. Raw card sliders use a neutral 0.5
        // when omitted. The two position arrays follow the independent skinning palette, not the
        // alphabetical order of the diagnostic surface files. No per-card offsets from the plan.
        struct ShapeInput
        {
            std::array<float, 40> Body;
            std::array<float, 88> Face;
            std::array<Vector4, 128> World{}, Rest{};
        };
        ComPtr<ID3D11Buffer> Inputs;
        ShapeInput Shape;
        std::vector<const NativeSceneNode *> Palette;

        void PrepareInputs(GraphicsDevice &device, const fs::path &source, const NativeCharacterScene &scene,
                           bool sampling)
        {
            if (!Inputs && !sampling)
                return;
            auto card = CharacterDocument::Open(source);
            auto fill = [](auto &values, const Parameter &parameters)
            {
                values.fill(.5f);
                for (size_t i = 0; i < std::min(parameters.Children.size(), values.size()); ++i)
                {
                    float value = float(parameters.Children[i].Number);
                    if (std::isfinite(value))
                        values[i] = value;
                }
            };
            fill(Shape.Body, ParameterOf(card.Node("body")).Get("shapeValueBody"));
            fill(Shape.Face, ParameterOf(card.Node("face")).Get("shapeValueFace"));
            Palette.clear();
            Shape.World = Shape.Rest = {};
            for (auto &r : scene.Renderers)
            {
                if (!r->Mesh || r->Bones.empty() || !r->Source.Skinned)
                    continue;
                Require(r->Bones.size() <= Shape.World.size() && r->Bones.size() == r->Mesh->BindPoses.size(),
                        "Invalid trial palette");
                for (size_t i = 0; i < r->Bones.size(); ++i)
                {
                    // 每个网格可以在公用骨架后附加自己的发尾、裙摆和挂件骨骼。
                    // 它们的本地槽号不能作为跨网格共享的试验输入。
                    Require(r->Bones[i], "Missing trial bone");
                    if (r->Bones[i]->Name.starts_with("Secondary_"))
                        continue;
                    Require(i <= Palette.size(), "Secondary joints must follow the shared trial palette");
                    if (i < Palette.size())
                    {
                        Require(Palette[i] == r->Bones[i], "Trial inputs require a common independent rig");
                        continue;
                    }
                    Palette.push_back(r->Bones[i]);
                    auto p = TransformPoint({}, InverseMatrix(r->Mesh->BindPoses[i]));
                    Shape.Rest[i] = {p.x, p.y, p.z, 1};
                }
            }
            Require(!Palette.empty(), "Missing trial skeleton");
            if (!Inputs)
                return;
            auto *ctx = device.Context();
            ctx->VSSetConstantBuffers(3, 1, Inputs.GetAddressOf());
            ctx->PSSetConstantBuffers(3, 1, Inputs.GetAddressOf());
        }

        Json SurfaceRig(const NativeCharacterScene &scene) const
        {
            // Linear maps are measured on the independent scene. They let the solver move
            // vertices in bind space and project that motion through the current animation.
            auto joints = Json::array(), secondary = Json::array();
            std::set<const NativeSceneNode *> seen;
            for (const auto &r : scene.Renderers)
            {
                if (!r->Source.Skinned || !r->Mesh || r->Bones.empty())
                    continue;
                for (size_t i = 0; i < r->Bones.size(); ++i)
                {
                    auto *bone = r->Bones[i];
                    if (!seen.insert(bone).second)
                        continue;
                    const auto &bind = r->Mesh->BindPoses.at(i);
                    auto p = TransformPoint({}, InverseMatrix(bind));
                    const auto matrix = MultiplyMatrix(bind, bone->WorldMatrix());
                    auto x = TransformVector({1, 0, 0}, matrix);
                    auto y = TransformVector({0, 1, 0}, matrix);
                    auto z = TransformVector({0, 0, 1}, matrix);
                    auto &target = bone->Name.starts_with("Secondary_") ? secondary : joints;
                    target.push_back({{"name", bone->Name}, {"rest", {p.x, p.y, p.z}},
                                      {"linear", {{x.x, y.x, z.x}, {x.y, y.y, z.y}, {x.z, y.z, z.z}}}});
                }
            }
            Require(joints.size() == Palette.size(), "Inconsistent shared trial palette");
            Require(!joints.empty(), "No common independent rig for surface samples");
            return {{"palette", joints}, {"secondary", secondary}, {"body", Shape.Body}, {"face", Shape.Face}};
        }

        Programs(GraphicsDevice &device, const Json &plan)
        {
            Constants = device.CreateBuffer(128 * sizeof(float), D3D11_BIND_CONSTANT_BUFFER);
            if (!plan.contains("source"))
                return;
            Inputs = device.CreateBuffer(sizeof(ShapeInput), D3D11_BIND_CONSTANT_BUFFER);
            auto source = ReadFile(Path(plan.at("source").get<std::string>()), 2 << 20);
            auto compile = [&](const char *name, const char *profile)
            {
                ComPtr<ID3DBlob> code, errors;
                if (FAILED(D3DCompile(source.data(), source.size(), "Trial", nullptr, nullptr, name, profile,
                                      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors)))
                    throw std::runtime_error(errors ? static_cast<char *>(errors->GetBufferPointer())
                                                    : "Trial shader compilation failed");
                return code;
            };
            for (auto &entry : plan.at("entries"))
            {
                std::string name = entry;
                if (name == "VS")
                {
                    auto code = compile("VS", "vs_5_0");
                    CheckHResult(device.Device()->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(),
                                                                     nullptr, Override.VS.ReleaseAndGetAddressOf()),
                                 "Trial VS");
                    continue;
                }
                auto *dst = name == "PS"        ? std::addressof(Override.PS)
                          : name == "BackPS"    ? std::addressof(Override.BackPS)
                          : name == "BrightPS"  ? std::addressof(Override.BrightPS)
                          : name == "SoftPS"    ? std::addressof(Override.SoftPS)
                          : name == "LensPS"    ? std::addressof(Override.LensPS)
                          : name == "DepthPS"   ? std::addressof(Override.DepthPS)
                          : name == "FiberFrontPS" ? std::addressof(Override.FiberFrontPS)
                          : name == "FiberDensityPS" ? std::addressof(Override.FiberDensityPS)
                          : name == "ContactPS" ? std::addressof(Override.ContactPS)
                                                : nullptr;
                Require(dst != nullptr, "Unsupported trial shader stage");
                auto code = compile(name.c_str(), "ps_5_0");
                CheckHResult(device.Device()->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(),
                                                                nullptr, dst->ReleaseAndGetAddressOf()),
                             name.c_str());
            }
        }

        void Bind(GraphicsDevice &device, IndependentFrame &frame, const IndependentPrograms &original,
                  const Json &variant)
        {
            auto &shaders = frame.Programs();
            shaders = original;
            if (variant.value("useShader", true))
            {
                if (Override.VS)
                    shaders.VS = Override.VS;
                if (Override.PS)
                    shaders.PS = Override.PS;
                if (Override.DepthPS)
                    shaders.DepthPS = Override.DepthPS;
                if (Override.FiberFrontPS)
                    shaders.FiberFrontPS = Override.FiberFrontPS;
                if (Override.FiberDensityPS)
                    shaders.FiberDensityPS = Override.FiberDensityPS;
                if (Override.ContactPS)
                    shaders.ContactPS = Override.ContactPS;
                if (Override.BackPS)
                    shaders.BackPS = Override.BackPS;
                if (Override.BrightPS)
                    shaders.BrightPS = Override.BrightPS;
                if (Override.SoftPS)
                    shaders.SoftPS = Override.SoftPS;
                if (Override.LensPS)
                    shaders.LensPS = Override.LensPS;
            }
            std::array<float, 128> values{};
            if (variant.contains("parameters"))
            {
                auto &data = variant.at("parameters");
                Require(data.is_array() && data.size() <= values.size(), "Too many trial parameters");
                size_t i = 0;
                for (float v : data)
                {
                    Require(std::isfinite(v), "Non-finite trial parameter");
                    values[i++] = v;
                }
            }
            auto *context = device.Context();
            if (Inputs)
            {
                for (size_t i = 0; i < Palette.size(); ++i)
                {
                    auto p = Palette[i]->Position();
                    Shape.World[i] = {p.x, p.y, p.z, 1};
                }
                context->UpdateSubresource(Inputs.Get(), 0, nullptr, &Shape, 0, 0);
            }
            context->UpdateSubresource(Constants.Get(), 0, nullptr, values.data(), 0, 0);
            context->VSSetConstantBuffers(2, 1, Constants.GetAddressOf());
            context->PSSetConstantBuffers(2, 1, Constants.GetAddressOf());
            auto light = variant.value("light", 1.f);
            Require(std::isfinite(light) && light >= 0, "Invalid key light");
            frame.Options.KeyLightMultiplier = light;
        }
    };

    struct Pose
    {
        NativeSceneNode *Bone;
        Vector3 Position, Scale;
        Quaternion Rotation;
    };

    void UpdatePose(NativeCharacterScene &scene, std::vector<Pose> &undo, const Json &variant)
    {
        using namespace sim;
        for (auto &p : undo)
            p.Bone->RestoreLocalTransform(p.Position, p.Rotation, p.Scale);
        undo.clear();
        if (!variant.contains("bones"))
            return;
        Require(variant.at("bones").is_object(), "Expected a bone name to transform mapping");
        for (auto &[name, values] : variant.at("bones").items())
        {
            auto bone = scene.Bones.at(name);
            Require(values.is_array() && values.size() == 9, "Bone trial expects position, Euler angles and scale deltas");
            auto v = values.get<std::array<float, 9>>();
            for (float value : v)
                Require(std::isfinite(value), "Non-finite bone trial");
            undo.push_back({bone, bone->LocalPosition(), bone->LocalScale(), bone->LocalRotation()});
            bone->LocalPosition(bone->LocalPosition() + Vector3{v[0], v[1], v[2]});
            if (v[3] || v[4] || v[5])
                bone->LocalRotation(Mul(bone->LocalRotation(), EulerRotation({v[3], v[4], v[5]})));
            bone->LocalScale(Product(bone->LocalScale(), {1 + v[6], 1 + v[7], 1 + v[8]}));
        }
    }

    NativeRenderCamera Camera(const Json &fixture, const Json &view)
    {
        auto vec = [](const Json &v) -> Vector3 { return {v.at("x"), v.at("y"), v.at("z")}; };
        NativeRenderCamera camera;
        camera.Position = vec(view.at("Position"));
        camera.Target = vec(view.at("Target"));
        camera.FieldOfView = view.at("Fov");
        camera.Near = fixture.at("Near");
        camera.Far = fixture.at("Far");
        return camera;
    }

    Bytes Background(IndependentFrame &frame, GraphicsDevice &device, const NativeRenderCamera &camera,
                     const PixelRegion &rect, NativeCharacterScene &scene)
    {
        std::vector<NativeSceneRenderer *> visible;
        for (auto &r : scene.Renderers)
            if (r->Enabled)
            {
                visible.push_back(r.get());
                r->Enabled = false;
            }
        auto &target = frame.Draw(camera, rect.Width, rect.Height);
        auto bytes = device.Readback(target.Texture.Get(), rect.Box());
        for (auto *r : visible)
            r->Enabled = true;
        return bytes;
    }

    struct Trial
    {
        fs::path Runtime, Library, Output;
        const Json &Plan;
        GraphicsDevice Device;
        Programs Shaders;
        TrialCache Cache;

        Trial(const fs::path &runtime, const fs::path &library, const fs::path &output, const Json &plan)
            : Runtime(runtime), Library(library), Output(output), Plan(plan), Device(false), Shaders(Device, Plan),
              Cache(Path(plan.value("cache", "")), runtime)
        {
        }

        void Run(const Json &row)
        {
            auto started = Clock::now();
            auto source = fs::canonical(Path(row.at("card").get<std::string>()));
            auto ref = fs::canonical(Path(row.at("reference").get<std::string>()));
            auto hash = HashFile(source);
            auto fixture = Json::parse(ReadFile(ref / "fixture.json", 65536));
            Require(hash == fixture.at("CardHash").get<std::string>() && hash == row.at("hash").get<std::string>() &&
                        fixture.at("Frames") == 48 && fixture.at("Views").size() == 4 &&
                        fixture.at("Motion") == "Idle_00" && !fixture.value("Software", false),
                    "Trial requires matching card, hardware and idle fixture");
            int scale = Plan.value("divide", 1);
            int w = fixture.at("Width"), h = fixture.at("Height");
            Require((scale == 1 || scale == 2 || scale == 4) && (h == 720 || h == 1080 || h == 2160) &&
                        w == h * 16 / 9, "Unsupported dimensions");
            auto rect = PixelRegion::Region(w / scale, h / scale, Plan.value("roi", std::array<double, 4>{0, 0, 1, 1}));
            auto session = TemporaryPreviewSession::Open(source, Library, Runtime / "Data", Runtime / "native/win-x64/7z.dll");
            auto &item = session->Cards.at(0);
            Require(item.Card.Status == CardStatus::Valid, "Invalid card");
            auto indexed = Seconds(started);
            auto time = fixture.value("Time", 0.f);
            auto cacheFile = Cache.Lookup(*item.Resources, hash, time);
            bool drape = Plan.value("drape", false);
            if (drape && !cacheFile.empty())
                cacheFile += L"-drape";
            auto posed = Cache.Load(cacheFile);
            bool hit = bool(posed);
            if (!hit)
            {
                NativeCharacterService service(Library, Runtime / "Data", Runtime / "classdata.tpk", item.Resources);
                service.KeepDrapeShapes = drape;
                auto prepared = service.Prepare(item.Card);
                posed = prepared.Scene;
                Require(posed->Definition->Standalone, "Only independent scenes may be calibrated");
                NativeCharacterRuntime player(posed, prepared.Assets, Runtime / "native/win-x64");
                player.Motion({"builtin", "idle"});
                player.Update(time);
                Cache.Save(cacheFile, *posed);
            }
            auto assembled = Seconds(started);
            auto &scene = *posed;
            std::optional<TrialDrape> chains;
            if (drape)
                chains.emplace(scene);
            IndependentFrame frame(Device, scene, {});
            Shaders.PrepareInputs(Device, source, scene, Plan.contains("sampleStep"));
            std::optional<independent::SlotEnvelopes> envelopes;
            if (Plan.contains("sampleStep") || Plan.value("slotBounds", false))
            {
                envelopes.emplace(scene);
                frame.SetSlotEnvelopes(*envelopes);
            }
            auto original = frame.Programs();
            std::vector<Pose> undo;
            auto load = Seconds(started);
            Json out = {{"hash", hash}, {"loadSeconds", load}, {"cacheHit", hit}, {"divide", scale},
                        {"indexSeconds", indexed}, {"assemblySeconds", assembled - indexed},
                        {"mods", item.Resources->Index.Files.size()}, {"views", Json::object()}};
            if (chains)
                out["drape"] = chains->Stats;
            auto &variants = Plan.at("variants");
            auto &views = row.contains("views") ? row.at("views") : Plan.at("views");
            if (Plan.contains("sampleStep"))
                Require(variants.size() == 1 && variants[0] == Json{{"save", true}} && !Plan.contains("source") &&
                            !Plan.contains("roi") && scale == 1, "Surface sampling requires a clean full-size baseline");
            Require(!variants.empty() && variants.is_array() && views.is_array() && !views.empty(), "Empty trial");
            auto step = Plan.value("sampleStep", 0);
            auto probe = Plan.value("probeStep", 0);
            if (Plan.contains("probeStep"))
            {
                Require(probe >= 2 && probe <= 32 && !Plan.contains("sampleStep") && !Plan.contains("roi") &&
                            scale == 1 && variants.size() <= 64,
                        "Material probes require a full-size render, 2..32 pixel spacing and at most 64 layers");
                for (const auto &variant : variants)
                    Require(!variant.contains("bones") && !variant.value("save", false),
                            "A material probe must keep the baseline geometry and cannot export PNGs");
                out["probes"] = Json::object();
            }
            if (step)
                out["rig"] = Shaders.SurfaceRig(scene);
            bool warm = false;
            std::array<const char *, 4> names{"front", "side", "back", "face"};
            size_t viewIndex = 0;
            for (auto &view : fixture.at("Views"))
            {
                std::string name = view.at("Name");
                Require(name == names.at(viewIndex++), "Unexpected camera name");
                if (std::find(views.begin(), views.end(), name) == views.end())
                    continue;
                UpdatePose(scene, undo, Json::object());
                if (chains)
                    chains->Apply(Json::object());
                Shaders.Bind(Device, frame, original, Json{{"useShader", false}});
                auto camera = Camera(fixture, view);
                if (!warm)
                {
                    frame.Draw(camera, rect.Width, rect.Height);
                    warm = true;
                }
                if (probe)
                {
                    // Use the same pixel centres as SurfaceSamples. A probe is a readback of the independent
                    // renderer only. Do not decode a reference PNG or emit scores for these diagnostic layers.
                    auto folder = Output / hash;
                    fs::create_directories(folder);
                    int cols = (rect.Width + probe - 1) / probe, rows = (rect.Height + probe - 1) / probe;
                    Bytes rgb(size_t(rows) * cols * 3);
                    size_t index = 0;
                    for (const auto &variant : variants)
                    {
                        Shaders.Bind(Device, frame, original, variant);
                        // Keep the final display response on the control image only. Diagnostic layers
                        // represent linear quantities, including normals, depth and coverage.
                        if (variant.value("useShader", true))
                            frame.Programs().LensPS.Reset();
                        auto &image = frame.Draw(camera, rect.Width, rect.Height);
                        auto bgra = Device.Readback(image.Texture.Get(), rect.Box());
                        Require(bgra.size() == size_t(rect.Width) * rect.Height * 4, "Incomplete diagnostic readback");
                        size_t pos = 0;
                        for (int y = 0; y < rect.Height; y += probe)
                            for (int x = 0; x < rect.Width; x += probe)
                            {
                                const auto *p = bgra.data() + 4 * (size_t(y) * rect.Width + x);
                                rgb[pos++] = p[2];
                                rgb[pos++] = p[1];
                                rgb[pos++] = p[0];
                            }
                        WriteAtomic(folder / (name + "-" + std::to_string(index++) + ".rgb"), rgb);
                    }
                    out["probes"][name] = {{"width", cols}, {"height", rows}, {"step", probe}, {"layers", index}};
                    continue;
                }
                auto &seg = frame.DrawParts(camera, rect.Width, rect.Height);
                auto labels = Device.Readback(seg.Texture.Get(), rect.Box());
                Target target(rect, rect.Load(ref / (name + ".png"), scale),
                              rect.Load(ref / (name + "-background.png"), scale),
                              Background(frame, Device, camera, rect, scene), labels);
                if (step)
                {
                    SurfaceSamples samples(camera, rect, step, target.Parts, scene);
                    fs::create_directories(Output / hash);
                    out["surfaces"][name] = samples.Save(Output / hash / (name + ".f32"), scene, *envelopes);
                }
                auto &result = out["views"][name] = Json::array();
                std::array<std::future<Json>, 3> pending;
                size_t ordinal = 0;
                for (const auto &variant : variants)
                {
                    UpdatePose(scene, undo, variant);
                    if (chains)
                        chains->Apply(variant);
                    Shaders.Bind(Device, frame, original, variant);
                    auto &image = frame.Draw(camera, rect.Width, rect.Height);
                    auto pixels = Device.Readback(image.Texture.Get(), rect.Box());
                    auto box = rect.Box();
                    if (variant.value("save", false))
                    {
                        auto folder = Output / hash / std::to_string(ordinal);
                        fs::create_directories(folder);
                        for (size_t i = 3; i < pixels.size(); i += 4)
                            pixels[i] = 255;
                        SavePng(folder / (name + ".png"), box.right - box.left, box.bottom - box.top, pixels);
                    }
                    Bytes blank;
                    if (Shaders.Override.BackPS || Shaders.Override.BrightPS || Shaders.Override.SoftPS ||
                        Shaders.Override.LensPS)
                        blank = Background(frame, Device, camera, rect, scene);
                    auto &job = pending[ordinal++ % pending.size()];
                    if (job.valid())
                        result.push_back(job.get());
                    job = std::async(std::launch::async,
                                     [&target, rgb = std::move(pixels), bg = std::move(blank)]
                                     { return target.Score(rgb, bg); });
                }
                for (size_t i = 0; i < pending.size(); ++i)
                    if (auto &job = pending[(i + ordinal) % pending.size()]; job.valid())
                        result.push_back(job.get());
                Require(result.size() == variants.size(), "Incomplete scoring");
            }
            Require(out.at(probe ? "probes" : "views").size() == views.size() && HashFile(source) == hash,
                    "Incomplete case");
            out["seconds"] = Seconds(started);
            WriteJson(Output / (hash + ".json"), out);
            std::cout << hash << " load=" << load << " total=" << Seconds(started) << std::endl;
        }
    };
}

int wmain(int argc, wchar_t **argv)
{
    try
    {
        Require(argc == 4, "Usage: hs2_maker_trials <independent-library> <trials.json> <new-output>");
        CheckHResult(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "COM");
        struct Apartment
        {
            ~Apartment() { CoUninitialize(); }
        } com;
        std::wstring path(32768, L'\0');
        auto len = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
        Require(len > 0 && len < path.size(), "Trial runtime path unavailable");
        auto runtime = fs::path(path.substr(0, len)).parent_path();
        auto library = fs::absolute(argv[1]).lexically_normal(), output = fs::absolute(argv[3]);
        ResourceContext context{library, runtime / "Resources/Standalone"};
        context.VerifyResources();
        context.Initialize(runtime / "Data");
        auto plan = Json::parse(ReadFile(fs::path(argv[2]), 32 << 20));
        Require(plan.at("cases").is_array() && !plan.at("cases").empty(), "Missing cases");
        TrialDrape::Validate(plan);
        std::set<std::string> hashes;
        for (auto &row : plan.at("cases"))
            Require(hashes.insert(row.at("hash").get<std::string>()).second, "Duplicate trial case");
        Require(fs::create_directories(output), "Output already exists");
        Trial run(runtime, library, output, plan);
        for (auto &row : plan.at("cases"))
            run.Run(row);
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
