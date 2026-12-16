#include "Model/ModelExportInternal.h"
#include "MakerMotionChecks.h"
#include "Animation/SimulationMath.h"
#include "Assets/AssetStore.h"
#include "Character/CharacterFraming.h"
#include "Character/IndependentTexture.h"
#include "Common/RenderMath.h"
#include "Images/ImageFiles.h"
#include "Library/StandaloneLibrary.h"
#include "Library/CardPackages.h"
#include "Pipeline/IndependentFrame.h"
#include "Materials/IndependentMaterial.h"
#include "Runtime/CharacterRuntime.h"
#include "Preview/TemporaryPreviewSession.h"
#include <iostream>
#include <chrono>
#include <dxgi1_4.h>
#include <psapi.h>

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

    // 只记录可见发束的覆盖分布与材质参数，便于区分缺图、材质过透及几何缺失。
    Json FiberReport(const NativeCharacterScene &scene)
    {
        Json rows = Json::array();
        for (auto &r : scene.Renderers)
        {
            if (!r->Visible() || !r->Diffuse || r->Materials.empty() || !r->Mesh)
                continue;
            const auto &params = r->Materials.front()->Floats;
            if (!params.contains("IndependentHair"))
                continue;
            auto &t = *r->Diffuse;
            Json meta = {{"role", r->Role}, {"slot", r->Slot}, {"mesh", r->Mesh->Name},
                         {"texture", t.Name}, {"size", {t.Width, t.Height}}, {"format", t.Format},
                         {"sampling", {t.Filter, t.Anisotropy, t.WrapU, t.WrapV, t.MipBias}}};
            for (auto key : {"IndependentStrandFallback", "IndependentStrandRidges", "IndependentStrandIds",
                             "IndependentStrandVariation", "IndependentStrandMask", "IndependentSharedStrands",
                             "_HairThickness", "_Cutoff", "_HighLight", "_BumpScale"})
                if (auto it = params.find(key); it != params.end())
                    meta[key] = it->second;
            if (t.Format == 4 && t.Width > 0 && t.Height > 0 && size_t(t.Width) * t.Height * 4 <= t.Bytes.size())
            {
                // 等距取样，透明度十分位直方图与纵向四段的平均覆盖率。
                std::array<unsigned, 11> hist{};
                std::array<double, 4> mean{};
                for (int y = 0; y < 128; ++y)
                    for (int x = 0; x < 128; ++x)
                    {
                        auto col = (2 * x + 1) * t.Width / 256, row = (2 * y + 1) * t.Height / 256;
                        auto a = t.Bytes[(size_t(row) * t.Width + col) * 4 + 3];
                        ++hist[a * 10 / 255];
                        mean[y / 32] += double(a) / (255 * 4096);
                    }
                meta["alpha"] = hist;
                meta["bands"] = mean;
            }
            rows.push_back(std::move(meta));
        }
        return rows;
    }

    // 只输出经过颜色、遮罩及扩展参数处理的统计，避免从文件名推测贴图是否真正绑定。
    Json MaterialReport(const NativeCharacterScene &scene)
    {
        Json rows = Json::array();
        std::map<const GpuTextureData *, Json> maps;
        auto describe = [&](const GpuTextureData &source)
        {
            if (auto it = maps.find(&source); it != maps.end())
                return it->second;
            Json meta = {{"name", source.Name}, {"size", {source.Width, source.Height}}, {"format", source.Format}};
            GpuTextureData unpacked;
            if (source.Format != 4 && source.Dimension == 2 && source.ImageCount == 1)
                try
                {
                    unpacked = independent::Rgba(source, 512);
                }
                catch (const std::exception &e)
                {
                    meta["unpackError"] = e.what();
                }
            const auto &t = source.Format == 4 ? source : unpacked;
            if (t.Format == 4 && t.Width > 0 && t.Height > 0 && size_t(t.Width) * t.Height * 4 <= t.Bytes.size())
            {
                std::array<unsigned, 4> low{255, 255, 255, 255}, high{}, total{};
                for (int y = 0; y < 64; ++y)
                    for (int x = 0; x < 64; ++x)
                    {
                        auto col = (2 * x + 1) * t.Width / 128, row = (2 * y + 1) * t.Height / 128;
                        for (int c = 0; c < 4; ++c)
                        {
                            unsigned sample = t.Bytes[(size_t(row) * t.Width + col) * 4 + c];
                            low[c] = std::min(sample, low[c]);
                            high[c] = std::max(sample, high[c]);
                            total[c] += sample;
                        }
                    }
                for (auto &n : total)
                    n = (n + 2048) / 4096;
                meta["min"] = low;
                meta["mean"] = total;
                meta["max"] = high;
            }
            maps.emplace(&source, meta);
            return meta;
        };
        for (const auto &r : scene.Renderers)
        {
            if (!r->Visible() || !r->Mesh || r->Materials.empty())
                continue;
            const auto &m = *r->Materials.front();
            Json record = {{"role", r->Role}, {"slot", r->Slot}, {"mesh", r->Mesh->Name}, {"material", m.Name},
                           {"floats", m.Floats}, {"keywords", m.Keywords}, {"queue", m.Queue}, {"brim", r->Brim}};
            for (const auto &[key, color] : m.Colors)
                record["colors"][key] = {color.x, color.y, color.z, color.w};
            for (const auto &[key, binding] : m.Textures)
            {
                record["declared"].push_back(key);
                if (binding.Texture.PathId)
                    record["bindings"][key] = {{"file", binding.Texture.FileId}, {"path", binding.Texture.PathId},
                                               {"uv", {binding.Scale.x, binding.Scale.y, binding.Offset.x, binding.Offset.y}}};
            }
            auto add = [&](const char *name, const auto &texture)
            {
                if (texture)
                    record[name] = describe(*texture);
            };
            add("diffuse", r->Diffuse);
            add("normal", r->NormalMap);
            add("surface", r->SurfaceMap);
            add("finish", r->FinishMap);
            add("detail", r->StrandDetail);
            add("strandOcclusion", r->StrandOcclusion);
            if (auto &detail = r->ClothDetail)
            {
                add("clothMask", detail->Mask);
                for (size_t i = 0; i < 2; ++i)
                {
                    auto &layer = detail->Layers[i];
                    if (layer.Map)
                    {
                        auto key = i == 0 ? "clothDetail" : "clothDetail2";
                        add(key, layer.Map);
                        record[key]["uv"] = {layer.UV.x, layer.UV.y, layer.UV.z, layer.UV.w};
                        record[key]["relief"] = {layer.Relief.x, layer.Relief.y, layer.Relief.z, layer.Relief.w};
                        auto v = layer.Response;
                        record[key]["response"] = {v.x, v.y, v.z, v.w};
                        record[key]["mips"] = layer.Map->MipCount;
                    }
                }
            }
            add("emissive", r->EmissiveMap);
            add("reflection", r->ReflectionCube);
            add("refraction", r->RefractionCube);
            const auto state = independent::ResolveMaterial(
                *r, {bool(r->NormalMap), bool(r->SurfaceMap), bool(r->FinishMap), bool(r->ReflectionCube),
                     bool(r->RefractionCube), bool(r->EmissiveMap) && !r->GlowLayer}, scene.Bones.contains("cf_J_Head"));
            auto vector = [](Vector4 v) { return Json::array({v.x, v.y, v.z, v.w}); };
            record["resolved"] = {{"category", state.Category}, {"style", state.Style},
                                  {"translucent", state.Translucent}, {"glow", state.Glow},
                                  {"weave", vector(state.Weave)}, {"fabricTint", vector(state.FabricTint)},
                                  {"finish", vector(state.FinishParams)}, {"emissiveColor", vector(state.EmissiveColor)},
                                  {"strandHighlight", state.StrandHighlight}, {"strandRidges", state.StrandRidges}};
            rows.push_back(std::move(record));
        }
        return rows;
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

    using Clock = std::chrono::steady_clock;
    double Milliseconds(Clock::time_point start)
    {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }

    // 只收集当前验证进程的分配量。部分驱动和 WARP 不提供本地显存计数，缺少时不记作零。
    Json AllocationSnapshot(GraphicsDevice *device = nullptr)
    {
        Json values = Json::object();
        PROCESS_MEMORY_COUNTERS_EX memory{};
        if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&memory),
                                    sizeof(memory)))
        {
            values["privateBytes"] = memory.PrivateUsage;
            values["workingSetBytes"] = memory.WorkingSetSize;
        }
        ComPtr<IDXGIDevice> graphics;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIAdapter3> counters;
        DXGI_QUERY_VIDEO_MEMORY_INFO local{};
        if (device && SUCCEEDED(device->Device()->QueryInterface(IID_PPV_ARGS(&graphics))) &&
            SUCCEEDED(graphics->GetAdapter(&adapter)) && SUCCEEDED(adapter.As(&counters)) &&
            SUCCEEDED(counters->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local)))
            values["localBytes"] = local.CurrentUsage;
        return values;
    }

    // 单独记录鞋口与可见踝部的交线。三角形跨越表面才计数，共边、共点与共面接触不计。
    struct AnkleTriangle
    {
        Vector3 P[3], Low, High;

        bool Crosses(const AnkleTriangle &other) const
        {
            using namespace hs2::sim;
            auto a = P[1] - P[0], b = P[2] - P[0];
            constexpr float eps = .0001f;
            for (int j = 0; j < 3; ++j)
            {
                auto start = other.P[j];
                auto edge = other.P[(j + 1) % 3] - start;
                auto h = sim::Cross(edge, b);
                float det = sim::Dot(a, h);
                if (std::abs(det) < 1.e-9f)
                    continue;
                auto d = start - P[0], q = sim::Cross(d, a);
                float u = sim::Dot(d, h) / det, v = sim::Dot(edge, q) / det, t = sim::Dot(b, q) / det;
                if (u > eps && v > eps && u + v < 1 - eps && t > eps && t < 1 - eps)
                    return true;
            }
            return false;
        }
    };

    Json MeasureAnkles(const NativeCharacterScene &scene, float rise)
    {
        struct Foot
        {
            float Low = FLT_MAX;
            std::vector<AnkleTriangle> Skin, Upper;
        } feet[2];
        for (auto &r : scene.Renderers)
        {
            bool shoe = r->Role == "clothes" && r->Slot == 7;
            if ((!shoe && r->Role != "body") || !r->Visible() || !r->HasGeometry())
                continue;
            auto points = r->BakeReferenceMesh().Positions;
            for (auto &p : points)
                p = r->Node->TransformPoint(p);
            for (auto &sub : r->Mesh->Submeshes)
            {
                if (sub.Topology != 0)
                    continue;
                for (int j = 0; j + 2 < sub.IndexCount; j += 3)
                {
                    AnkleTriangle tri{};
                    for (int k = 0; k < 3; ++k)
                    {
                        auto idx = r->Mesh->Index(size_t(sub.FirstIndex) + j + k) + sub.BaseVertex;
                        auto p = tri.P[k] = points.at(idx);
                        if (shoe)
                            feet[p.x < 0].Low = std::min(feet[p.x < 0].Low, p.y);
                        if (!k)
                            tri.Low = tri.High = p;
                        tri.Low = {std::min(tri.Low.x, p.x), std::min(tri.Low.y, p.y), std::min(tri.Low.z, p.z)};
                        tri.High = {std::max(tri.High.x, p.x), std::max(tri.High.y, p.y), std::max(tri.High.z, p.z)};
                    }
                    if (tri.High.y < rise + .52f || tri.Low.y > rise + 1.48f)
                        continue;
                    auto &foot = feet[tri.P[0].x < 0];
                    (shoe ? foot.Upper : foot.Skin).push_back(tri);
                }
            }
        }
        Json result;
        for (int side : {0, 1})
        {
            auto &f = feet[side];
            int hits = 0;
            for (auto &a : f.Skin)
                for (auto &b : f.Upper)
                {
                    if (a.High.x < b.Low.x || a.Low.x > b.High.x || a.High.z < b.Low.z || a.Low.z > b.High.z ||
                        a.High.y < b.Low.y || a.Low.y > b.High.y)
                        continue;
                    if (a.Crosses(b) || b.Crosses(a))
                    {
                        ++hits;
                        break;
                    }
                }
            result[side ? "right" : "left"] = {{"sole", f.Low == FLT_MAX ? Json(nullptr) : Json(f.Low)},
                                                {"skin", f.Skin.size()}, {"upper", f.Upper.size()}, {"crossed", hits}};
        }
        return result;
    }

    // 只在开发验证清单中运行。测量可见蒙皮端点，隐藏鞋履后先检查暂停帧，再换动作。
    Json CheckFraming(NativeCharacterScene &scene, NativeCharacterRuntime &player, int width, int height)
    {
        Json samples = Json::array();
        auto sample = [&](const char *step, bool wearing)
        {
            auto views = AutoViews(scene, width, height);
            auto full = MeasureDrawnBounds(scene);
            auto face = MeasureDrawnBounds(scene, true);
            float rise = scene.Root->LocalPosition().y;
            float expected = wearing ? scene.Definition->Heels.Height : 0.f;
            if (std::abs(rise - expected) > .00001f)
                throw std::runtime_error("鞋履切换后根高度异常");
            auto front = views.at(0), close = views.at(3);
            float sole = FLT_MAX;
            for (auto &r : scene.Renderers)
                if (r->Role == "clothes" && r->Slot == 7 && r->Visible() && r->HasGeometry())
                {
                    auto points = r->BakeReferenceMesh().Positions;
                    for (auto &sub : r->Mesh->Submeshes)
                        for (int j = 0; j < sub.IndexCount; ++j)
                        {
                            auto i = r->Mesh->Index(size_t(sub.FirstIndex) + j) + sub.BaseVertex;
                            auto p = r->Node->TransformPoint(points.at(i));
                            if (std::isfinite(p.y))
                                sole = std::min(sole, p.y);
                        }
                }
            float distance = Vector(close.at("Position")).z - face.Center.z;
            // 与预览滚轮一次放大的距离倍率相同。缩放不改变相机中心。
            auto zoom = close;
            auto position = face.Center;
            position.z += distance * std::exp(-.12f);
            zoom["Position"] = Point(position);
            samples.push_back({{"step", step}, {"root", rise}, {"low", full.Center.y - full.Extents.y},
                               {"shoeLow", sole == FLT_MAX ? Json(nullptr) : Json(sole)},
                               {"ankles", MeasureAnkles(scene, rise)},
                               {"high", full.Center.y + full.Extents.y}, {"front", front},
                               {"face", close}, {"zoom", zoom}});
        };
        sample("open", true);
        player.Visibility({1, true});
        sample("pausedOff", false);
        player.Motion({"builtin", "look"});
        player.Update(1.08f);
        sample("lookOff", false);
        player.Visibility({0, true});
        sample("pausedOn", true);
        player.Motion({"builtin", "wave"});
        player.Update(.74f);
        sample("wave", true);
        player.Motion({"builtin", "idle"});
        player.Update(0);
        sample("reset", true);
        return samples;
    }

    void RenderCard(Devices &devices, const fs::path &library, const fs::path &runtime, const fs::path &output,
                    const std::wstring &option, const CardRecord &card, PreviewResources resources,
                    bool saveParts = false, bool exercise = false, Json *timing = nullptr, bool framing = false,
                    const Json &experiment = Json::object())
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
        auto preparing = Clock::now();
        NativeCharacterService service(library, data, runtime / "classdata.tpk", resources);
        Json eyes = Json::array();
        service.EyeTrace = &eyes;
        service.OmitEyeLayer = experiment.value("omitEyeLayer", "");
        if (experiment.contains("omitMaterialEdit"))
            service.OmitMaterialEdit = experiment.at("omitMaterialEdit").get<size_t>();
        auto prepared = service.Prepare(card, nullptr, {}, [&](const WorkProgress &progress)
        {
            if (timing)
                (*timing)["stages"].push_back({{"atMs", Milliseconds(preparing)},
                                                {"message", progress.Message}});
        });
        if (timing)
        {
            const auto &readers = prepared.Assets->ReaderStats();
            const auto &blocks = prepared.Assets->BlockStats();
            (*timing)["readers"] = {{"hits", readers.Hits}, {"loads", readers.Loads},
                                     {"openMs", readers.LoadSeconds * 1000.},
                                     {"remaining", prepared.Assets->ReaderResidentBytes()},
                                     {"decodes", blocks.Decodes}, {"memoryHits", blocks.MemoryHits},
                                     {"diskHits", blocks.DiskHits}};
        }
        if (timing)
            (*timing)["prepareMs"] = Milliseconds(preparing);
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
        // 仅供固定机位可见性对照。保留装配、蒙皮与遮挡关系，只关闭指定槽的绘制。
        if (experiment.contains("omitDraw"))
        {
            const auto &target = experiment.at("omitDraw");
            for (auto &r : scene.Renderers)
                if (r->Role == target.at("role").get<std::string>() && r->Slot == target.at("slot").get<int>())
                    r->Enabled = false;
        }
        if (option == L"inspect" || option == L"inspect-gpu")
        {
            auto report = GeometryReport(scene);
            report["cardHash"] = hash;
            report["rootHeight"] = scene.Root->LocalPosition().y;
            report["manifestHeight"] = d.Heels.HasRoot;
            report["builtin"] = d.Standalone;
            report["diagnostics"] = scene.Diagnostics;
            report["resources"] = prepared.Resources;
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
        auto uploading = Clock::now();
        auto &graphics = devices.Get(fixture.value("Software", false));
        IndependentFrame pipeline(graphics, scene, {});
        if (timing)
            (*timing)["uploadMs"] = Milliseconds(uploading);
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
            player.FollowCamera(camera.Position);
            // 先以固定姿势初始化光晕缓冲与驱动状态。避免首个冷帧与同设备后续帧出现色阶舍入差异。
            if (index == 1)
            {
                pipeline.Draw(camera, width, height);
                if (timing)
                    (*timing)["firstSubmissionMs"] = Milliseconds(preparing);
            }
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
        // 同名材质可能跨服装、配饰和多个槽。记录编辑的原始目标和接收状态，
        // 不将一次接收计成多个网格，也不把接收当成最终画面可见。
        auto edits = Json::array();
        for (size_t i = 0; i < d.MaterialEdits.size(); ++i)
        {
            const auto &e = d.MaterialEdits[i];
            edits.push_back({{"objectType", e.ObjectType}, {"slot", e.Slot}, {"material", e.Name},
                             {"property", e.Property}, {"kind", e.Kind}, {"number", e.Number},
                             {"values", e.Values}, {"offset", e.Offset}, {"scale", e.Scale},
                             {"hasTexture", e.Texture.has_value()}, {"accepted", d.UsedMaterialEdits.contains(i)}});
        }
        WriteJson(output / "scope.json", {{"cameraSource", supplied ? "fixture" : "geometry"},
                                          {"rootHeight", scene.Root->LocalPosition().y},
                                          {"manifestHeight", d.Heels.HasRoot},
                                          {"eyeStages", eyes},
                                          {"omitEyeLayer", service.OmitEyeLayer},
                                          {"omitDraw", experiment.value("omitDraw", Json{})},
                                          {"omitMaterialEdit", experiment.value("omitMaterialEdit", -1)},
                                          {"materialEdits", edits},
                                          {"builtin", d.Standalone},
                                          {"partMasks", saveParts},
                                          {"parts", parts},
                                          {"motion", d.MotionState},
                                          {"diagnostics", scene.Diagnostics},
                                          {"resources", prepared.Resources},
                                          {"fibers", FiberReport(scene)},
                                          {"materials", MaterialReport(scene)},
                                          {"renderers", scene.Renderers.size()}});
        if (timing)
            (*timing)["loaded"] = AllocationSnapshot(&graphics);
        if (framing)
            WriteJson(output / "framing.json", CheckFraming(scene, player, width, height));
        if (exercise)
            WriteJson(output / "motion.json", checks::MotionReport(scene, player));
    }

    // 独立的开发验证入口。正常 --batch 不读取补充计划，原始集与手动补充集永远分开。
    void ImportSupplements(const fs::path &library, const fs::path &data, const fs::path &output, const fs::path &plan)
    {
        auto config = Json::parse(ReadFile(plan, 8 << 20));
        if (!fs::create_directories(output))
            throw std::runtime_error("请使用新输出目录");
        CardRepository repository(data);
        CardFileService importer(repository);
        Json result{{"parts", true}, {"cases", Json::array()}};
        for (const auto &item : config.at("cases"))
        {
            auto input = fs::canonical(Path(item.at("card").get<std::string>()));
            auto imported = importer.Import({input}, library, {}, {}, {}, true);
            if (imported.empty() || !imported[0].Success)
                throw std::runtime_error(imported.empty() ? "未导入人物卡" : imported[0].Message);
            auto card = repository.FindByPath(Path(imported[0].Destination)).value();
            std::vector<fs::path> paths;
            for (const auto &file : item.at("supplements"))
                paths.push_back(fs::canonical(Path(file.get<std::string>())));
            auto count = paths.empty() ? 0 : SupplementCardPackage(library, card, paths);
            if (item.contains("hair"))
                SaveHairSubstitute(library, card, item.at("hair").get<std::string>());
            if (HashFile(input) != HashFile(Path(card.Path)))
                throw std::runtime_error("人物卡导入校验失败");
            result["cases"].push_back({{"card", card.Path}, {"fixture", item.at("fixture")},
                                       {"added", count}, {"imported", imported[0].CompanionCount}});
            std::cout << result["cases"].size() << " " << card.Hash << " " << count << std::endl;
            WriteJson(output / "plan.json", result);
        }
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
            bool automatic = config.value("automatic", false);
            auto fixture = automatic ? fs::path{} : fs::canonical(Path(entry.at("fixture").get<std::string>()));
            if (_wcsicmp(input.extension().c_str(), L".png") || (!automatic && fixture.extension() != L".json"))
                throw std::invalid_argument("需要 PNG 人物卡和相机 JSON");
            auto opening = Clock::now();
            auto session = TemporaryPreviewSession::Open(input, library, runtime / "Data", runtime / "native/win-x64/7z.dll");
            Json timing{{"sessionMs", Milliseconds(opening)}};
            auto &item = session->Cards.at(0);
            auto hash = HashFile(input);
            std::cout << cards.size() + 1 << "/" << cases.size() << " " << hash << std::endl;
            auto option = automatic ? std::to_wstring(config.value("height", 720)) : fixture.wstring();
            RenderCard(devices, library, runtime, output / hash, option, item.Card, item.Resources,
                       config.value("parts", false), config.value("exercise", false), &timing,
                       config.value("framing", false), config);
            cards.push_back({{"directory", hash}, {"hash", hash}, {"mods", item.Resources->Index.Files.size()},
                             {"warnings", session->Warnings}});
            session.reset();
            timing["totalMs"] = Milliseconds(opening);
            timing["betweenCards"] = AllocationSnapshot(devices.Hardware ? devices.Hardware.get() : devices.Software.get());
            WriteJson(output / hash / "performance.json", timing);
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
        if (std::wstring_view(argv[2]) == L"--supplement")
        {
            if (!supplied)
                throw std::invalid_argument("补充资源需要独立的 JSON 计划");
            ImportSupplements(library, data, output, option);
            return 0;
        }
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
