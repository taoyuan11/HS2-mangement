#include "Model/ModelExportInternal.h"
#include "Character/CharacterDefinition.h"
#include "Materials/IndependentMaterial.h"
#include "Baking/NativePbrBake.h"
#include "Baking/IndependentPbrBake.h"
#include "Images/ImageFiles.h"
#include <wincodec.h>
#include <cmath>
#include <cstring>
#include <iostream>
#include <set>
using namespace hs2;

namespace
{
    int checks = 0;

    void Check(bool value, const char *message)
    {
        if (!value)
            throw std::runtime_error(message);
        ++checks;
    }

    template <class F> void Reject(F action, const char *message)
    {
        bool failed = false;
        try
        {
            action();
        }
        catch (const std::exception &)
        {
            failed = true;
        }
        Check(failed, message);
    }

    Bytes DecodePng(const fs::path &path, UINT width, UINT height)
    {
        ComPtr<IWICImagingFactory> factory;
        CheckHResult(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)),
                     "Test PNG factory");
        ComPtr<IWICBitmapDecoder> decoder;
        CheckHResult(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                        WICDecodeMetadataCacheOnLoad, &decoder),
                     "Test PNG decoder");
        ComPtr<IWICBitmapFrameDecode> frame;
        CheckHResult(decoder->GetFrame(0, &frame), "Test PNG frame");
        UINT w = 0, h = 0;
        CheckHResult(frame->GetSize(&w, &h), "Test PNG size");
        Check(w == width && h == height, "PNG dimensions changed");
        ComPtr<IWICFormatConverter> converter;
        CheckHResult(factory->CreateFormatConverter(&converter), "Test PNG converter");
        CheckHResult(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr,
                                           0, WICBitmapPaletteTypeCustom),
                     "Test PNG conversion");
        Bytes pixels(static_cast<std::size_t>(w) * h * 4);
        CheckHResult(converter->CopyPixels(nullptr, w * 4, static_cast<UINT>(pixels.size()), pixels.data()),
                     "Test PNG readback");
        return pixels;
    }

    void Images(const fs::path &root)
    {
        Bytes pixels{0, 0, 255, 255, 0, 255, 0, 128, 255, 0, 0, 64, 255, 255, 255, 0};
        SavePng(root / "checker.png", 2, 2, pixels);
        Check(DecodePng(root / "checker.png", 2, 2) == pixels, "PNG BGRA or alpha roundtrip changed");
        std::vector<float> hdr(8 * 2 * 4);
        for (std::size_t i = 0; i < hdr.size(); i += 4)
        {
            hdr[i] = 2;
            hdr[i + 1] = 1;
            hdr[i + 2] = .5f;
            hdr[i + 3] = 1;
        }
        WriteRadiance(root / "hdr.hdr", 8, 2, hdr);
        auto radiance = ReadFile(root / "hdr.hdr");
        std::string header(radiance.begin(), radiance.end());
        auto start = header.find("-Y 2 +X 8\n");
        Check(start != std::string::npos, "Radiance orientation/dimensions");
        auto offset = start + std::strlen("-Y 2 +X 8\n");
        Check(radiance.size() == offset + 2 * (4 + 4 * 9), "Radiance scanline sizes");
        Check(radiance[offset] == 2 && radiance[offset + 2] == 0 && radiance[offset + 3] == 8 &&
                  radiance[offset + 4] == 8,
              "Radiance RLE row header");
        Check(radiance[offset + 5] == 128 && radiance[offset + 14] == 64 && radiance[offset + 23] == 32 &&
                  radiance[offset + 32] == 130,
              "Radiance independent RGBE values");
        WriteOpenExr(root / "hdr.exr", 8, 2, hdr);
        auto exr = ReadFile(root / "hdr.exr");
        std::uint32_t magic = 0;
        std::memcpy(&magic, exr.data(), 4);
        Check(magic == 20000630, "EXR file signature");
        std::size_t p = 8;
        while (exr.at(p))
        {
            while (exr.at(p++))
            {
            }
            while (exr.at(p++))
            {
            }
            std::uint32_t count = 0;
            std::memcpy(&count, exr.data() + p, 4);
            p += 4 + count;
        }
        ++p;
        std::uint64_t line = 0;
        std::memcpy(&line, exr.data() + p, 8);
        Check(line == p + 16, "EXR scanline offset table");
        std::uint16_t alpha = 0, blue = 0, green = 0, red = 0;
        std::memcpy(&alpha, exr.data() + line + 8, 2);
        std::memcpy(&blue, exr.data() + line + 8 + 16, 2);
        std::memcpy(&green, exr.data() + line + 8 + 32, 2);
        std::memcpy(&red, exr.data() + line + 8 + 48, 2);
        Check(alpha == 0x3c00 && blue == 0x3800 && green == 0x3c00 && red == 0x4000, "EXR HALF channels and values");
        hdr[0] = NAN;
        Reject(
            [&]
            {
                WriteRadiance(root / "invalid.hdr", 8, 2, hdr);
            },
            "Nonfinite HDR accepted");
    }

    void Pbr(const fs::path &root)
    {
        GraphicsDevice graphics(true);
        NativeGpuAssetStore assets({}, fs::path{}, {});
        CharacterDefinition definition;
        GpuMaterialComposer composer(graphics, assets, definition);
        auto shader = std::make_shared<NativeShaderAsset>();
        shader->Name = "Standard";
        GpuMaterialData source;
        source.Name = "Known constant";
        GpuMaterialInstance material(source, shader);
        material.Set("_Color", {.25f, .5f, 1, 1});
        material.Set("_Metallic", .25f);
        material.Set("_Glossiness", .75f);
        NativePbrMaterialExporter exporter(graphics, composer, root);
        auto record = exporter.Get(material, "clothes", "test", "slot");
        Check(record.at("Kind") == "Surface" && record.at("AlphaMode") == "Opaque", "Standard material mode");
        auto base = DecodePng(root / Path(record.at("BaseColor").get<std::string>()), 1, 1);
        Check(base[0] == 255 && std::abs(static_cast<int>(base[1]) - 188) <= 1 &&
                  std::abs(static_cast<int>(base[2]) - 137) <= 1 && base[3] == 255,
              "PBR linear base color to sRGB");
        auto normal = DecodePng(root / Path(record.at("Normal").get<std::string>()), 1, 1);
        Check(normal[0] == 255 && std::abs(static_cast<int>(normal[1]) - 128) <= 1 &&
                  std::abs(static_cast<int>(normal[2]) - 128) <= 1,
              "PBR default OpenGL normal");
        for (auto key : {"Metallic", "Roughness"})
        {
            auto data = DecodePng(root / Path(record.at(key).get<std::string>()), 1, 1);
            Check(std::abs(static_cast<int>(data[0]) - 64) <= 1 && data[0] == data[1] && data[1] == data[2],
                  "PBR scalar map erroneously gamma encoded");
        }
        auto ao = DecodePng(root / Path(record.at("Occlusion").get<std::string>()), 1, 1);
        Check(ao[0] == 255 && ao[1] == 255 && ao[2] == 255, "PBR default occlusion");
        Check(exporter.Get(material, "clothes", "test", "slot").at("Id") == record.at("Id") &&
                  exporter.Records().size() == 1,
              "PBR stable slot cache");
        exporter.Save();
        auto manifest = Json::parse(ReadFile(root / "materials.json"));
        Check(manifest.at("SchemaVersion") == 3 && manifest.at("Materials").size() == 1, "PBR material contract");
        std::stop_source cancel;
        cancel.request_stop();
        Reject(
            [&]
            {
                exporter.Get(material, "clothes", "test", "cancel", cancel.get_token());
            },
            "PBR cancellation ignored");
    }

    void IndependentMaps(const fs::path &root)
    {
        // 以 WARP 验证正式发布的离线字节码，不要求测试机配备独显。
        GraphicsDevice graphics(true);
        IndependentPbrBake bake(graphics, root, false);
        auto map = [](Bytes bytes, bool srgb = false)
        {
            auto result = std::make_shared<GpuTextureData>();
            result->Width = result->Height = 2;
            result->Format = 4;
            result->Bytes = std::move(bytes);
            result->Filter = 0;
            result->Srgb = srgb;
            return result;
        };
        NativeSceneRenderer r;
        r.Role = "clothes";
        r.Diffuse = map({255, 0, 0, 255,   0, 255, 0, 0,   0, 0, 255, 128,   255, 255, 255, 239}, true);
        auto mat = std::make_shared<GpuMaterialData>();
        r.Materials.push_back(mat);
        mat->Colors["_Color"] = {1, 1, 1, 1};
        mat->Floats["_Mode"] = 3;
        mat->Floats["IndependentSurfaceChannels"] = 5;
        mat->Floats["_OcclusionStrength"] = 1;
        mat->Floats["_Roughness"] = 1;
        r.SurfaceMap = map({255, 0, 50, 255, 0, 255, 100, 255, 80, 120, 160, 255, 240, 100, 135, 255});
        r.NormalMap = map({255, 120, 128, 80, 255, 128, 0, 179, 255, 205, 0, 192, 255, 99, 0, 64});
        mat->Textures["_BumpMap"].Scale = {-1, 1};
        mat->Textures["_BumpMap"].Offset = {1, 0};
        mat->Colors["_EmissionColor"] = {.5f, .5f, 1, 1};
        mat->Floats["_EmissionStrength"] = 2;
        r.EmissiveMap = map({0, 0, 255, 255, 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 0, 255});
        auto record = bake.Bake(r, "Independent_1");
        auto read = [&](const char *key, int w = 2, int h = 2)
        {
            return DecodePng(root / Path(record.at(key).get<std::string>()), w, h);
        };
        auto base = read("BaseColor");
        Check(base == Bytes({255, 0, 0, 128, 255, 255, 255, 239, 0, 0, 255, 255, 0, 255, 0, 0}),
              "FBX UV origin, sRGB tint, channel order or alpha changed");
        Check(record["AlphaMode"] == "Blend" && record["SourceShader"] == "Independent", "material mode");
        auto metal = read("Metallic"), rough = read("Roughness"), ao = read("Occlusion");
        Check(metal[0] == 120 && metal[4] == 100 && metal[8] == 0 && metal[12] == 255, "RMA metal");
        Check(rough[0] == 80 && rough[4] == 240 && rough[8] == 255 && rough[12] == 0, "RMA roughness");
        Check(ao[0] == 160 && ao[4] == 135 && ao[8] == 50 && ao[12] == 100, "RMA occlusion");
        auto normal = read("Normal");
        Check(normal[2] > 128 && normal[1] < 128 && normal[6] < 128 && normal[5] > 128 && normal[0] > 238,
              "mirrored DXT5nm axis or OpenGL green convention");
        auto light = read("Emission");
        Check(light[1] >= 186 && light[1] <= 189 && light[8] == 255 && record["EmissionStrength"] == 2,
              "emission color space or intensity");
        auto again = bake.Bake(r, "Independent_2");
        Check(record["Id"] != again["Id"] && record["Normal"] == again["Normal"] &&
                  record["BaseColor"] == again["BaseColor"] && bake.Issues.empty(),
              "slot identity or content deduplication");
        r.NormalMap.reset();
        r.SurfaceMap.reset();
        r.EmissiveMap.reset();
        mat->Floats.clear();
        mat->Floats["IndependentCutoff"] = .7f;
        mat->Floats["IndependentMetal"] = .6f;
        mat->Floats["IndependentGloss"] = .8f;
        mat->Floats["_Mode"] = 1;
        mat->Floats["_OcclusionStrength"] = 1;
        r.FinishMap = map({0,0,255,255, 0,0,87,255, 0,0,0,255, 0,0,128,255});
        record = bake.Bake(r, "Independent_3");
        Check(record["AlphaMode"] == "Mask" && record["AlphaCutoff"].get<float>() > .35f &&
                  record["AlphaCutoff"].get<float>() < .37f, "garment cutoff convention");
        Check(read("Metallic",1,1)[0] == 153 && read("Roughness",1,1)[0] == 51 &&
                  read("Occlusion")[4] == 127 && read("Normal",1,1) == Bytes({255,128,128,255}),
              "constant scalar override lost to finish map");
        {
            auto cloth = std::make_shared<NativeClothDetail>();
            auto &layer = cloth->Layers[1];
            auto tex = map({});
            tex->Width = tex->Height = 4;
            for (int i = 0; i < 16; ++i)
                tex->Bytes.insert(tex->Bytes.end(), {255, uint8_t(i % 4 * 64), 0, 255});
            layer.Map = tex;
            layer.UV = {1, 1, 0, 0};
            layer.Relief = {2, 1, 4, 0};
            layer.Response = {1, .5f, 0, 0};
            r.ClothDetail = cloth;
            r.FinishMap.reset();
            record = bake.Bake(r, "Textile");
            auto woven = read("Normal",4,4);
            auto shade = read("Occlusion",4,4);
            Check(read("Metallic",1,1)[0] == 255 && read("Roughness",1,1)[0] >= 177 &&
                      shade[0] <= 193 && shade[8] == 255 && woven[2] > 150 && woven[6] < 110,
                  "secondary packed textile channel order, height gradient or missing base normal");
            cloth->Mask = map({255,0,0,255, 255,0,0,255, 255,0,0,255, 255,0,0,255});
            record = bake.Bake(r, "TextileMasked");
            Check(read("Metallic",1,1)[0] == 153 && read("Roughness",1,1)[0] == 51 &&
                      read("Occlusion",1,1)[0] == 255 && read("Normal",1,1) == Bytes({255,128,128,255}),
                  "second textile layer ignored green mask");
            r.ClothDetail.reset();
        }
        {
            NativeSceneRenderer rma;
            rma.Role = "clothes";
            rma.Diffuse = r.Diffuse;
            auto material = std::make_shared<GpuMaterialData>();
            material->Colors["_Color"] = {1, 1, 1, 1};
            material->Floats = {{"IndependentSurfaceChannels", 4.f}, {"_Roughness", .8f}, {"_Roughness1", .5f},
                               {"_OcclusionStrength", 1.f}, {"_NormalStrength", 1.5f}};
            rma.Materials.push_back(material);
            rma.SurfaceMap = map({255, 0, 0, 255, 51, 102, 153, 100, 0, 204, 51, 0, 0, 204, 51, 255});
            auto resolved = independent::ResolveMaterial(rma, {true, true, false, false, false, false}, false);
            Check(resolved.Channels.x == 1.5f, "MetallicRoughMap normal strength lost");
            record = bake.Bake(rma, "Weave");
            auto m = read("Metallic"), g = read("Roughness"), o = read("Occlusion");
            Check(m[0] == 102 && m[4] == m[0] && g[0] == 51 && g[4] == g[0] && o[0] == 51 &&
                      m[8] == 0 && g[8] == 255 && o[8] == 0 && m[12] == 51 && g[12] == 92 && o[12] == 153,
                  "MetallicRoughMap R/G/B order, scalar weights or tearing leaked into PBR");
        }
        {
            NativeSceneRenderer strand;
            strand.Role = "accessory";
            strand.Diffuse = r.Diffuse;
            auto material = std::make_shared<GpuMaterialData>();
            strand.Materials.push_back(material);
            material->Floats = {{"_HighLight", 1.92f}, {"IndependentStrandRidges", 1.f}};
            auto state = independent::ResolveMaterial(strand, {}, true);
            Check(state.Category == 0 && !state.StrandRidges && state.StrandHighlight == 0,
                  "ordinary accessory entered the strand pass");
            material->Floats["IndependentOpenwork"] = 1;
            state = independent::ResolveMaterial(strand, {}, true);
            Check(state.Category == 0 && !state.Translucent && !state.StrandRidges,
                  "cutout accessory entered transparent or strand shading");
            material->Floats["IndependentCutoff"] = .37f;
            state = independent::ResolveMaterial(strand, {}, true);
            Check(!state.Translucent && state.FinishParams.y == .37f, "manual alpha cutoff was ignored");
            material->Floats.erase("IndependentOpenwork");
            material->Floats.erase("IndependentCutoff");
            material->Floats["IndependentHair"] = 1;
            state = independent::ResolveMaterial(strand, {}, true);
            Check(state.Category == 1 && state.StrandRidges && state.StrandHighlight == 1.92f,
                  "reconstructed accessory strand lost its highlight");
            material->Floats["IndependentOrnament"] = 1;
            state = independent::ResolveMaterial(strand, {}, true);
            Check(state.Category == 0 && !state.StrandRidges && state.StrandHighlight == 0,
                  "hair ornament inherited fiber highlights");
        }
        NativeSceneRenderer foil;
        foil.Role = "accessory";
        foil.Part = std::make_shared<CharacterPart>();
        auto &mount = foil.Part->Parameters.Children.emplace_back();
        mount.Name = "parentKey";
        mount.Text = "N_Head";
        auto trim = std::make_shared<GpuMaterialData>();
        foil.Materials.push_back(trim);
        trim->Floats = {{"IndependentVeil", 1.f}, {"IndependentDyeRegions", 1.f}, {"_Metallic", 1.f},
                        {"_Mode", 2.f}, {"_BumpScale", .95f}, {"_Translucency", 1.f}};
        independent::MaterialMaps channels{true, false, true, false, false, false};
        auto state = independent::ResolveMaterial(foil, channels, true);
        Check(state.Translucent && !state.ArmVeil && state.Style == 45 && state.Channels.x == .95f,
              "metallic transparent headwear lost its relief");
        trim->Floats["_Translucency"] = 0;
        trim->Floats["_TransmissionStrength"] = 5;
        state = independent::ResolveMaterial(foil, channels, true);
        Check(state.Style == 45 && state.FabricTint.z == 5 && state.Weave.z == 0,
              "edited metallic accessory lost transmission when translucency was disabled");
        channels.Normal = false;
        Check(independent::ResolveMaterial(foil, channels, true).Style != 45, "headwear has no normal map");
        channels.Normal = true;
        mount.Text = "N_Arm_L";
        state = independent::ResolveMaterial(foil, channels, true);
        Check(state.ArmVeil && state.Style == 6, "headwear affected fabric on upper arm");
        NativeSceneRenderer hair;
        hair.Role = "hair";
        hair.Diffuse = r.Diffuse;
        auto fiber = std::make_shared<GpuMaterialData>();
        hair.Materials.push_back(fiber);
        fiber->Colors["_Color"] = {1, 1, 1, 1};
        fiber->Floats["IndependentHair"] = 1;
        fiber->Floats["IndependentHairCoverage"] = 1;
        fiber->Floats["IndependentStrandMask"] = 1;
        fiber->Floats["_Cutoff"] = .68f;
        record = bake.Bake(hair, "FiberDither");
        auto alpha = read("BaseColor");
        Check(record["AlphaMode"] == "Blend" && alpha[3] == 128 && alpha[7] == 239 && alpha[11] == 255 && !alpha[15],
              "screen-space hair dither baked into exported alpha");
        fiber->Floats["IndependentHairCoverage"] = 2;
        record = bake.Bake(hair, "FiberCut");
        Check(record["AlphaMode"] == "Mask" && std::abs(record["AlphaCutoff"].get<float>() - .68f) < .001f,
              "fixed hair alpha threshold changed during export");
        std::stop_source stop;
        stop.request_stop();
        Reject([&] { bake.Bake(r, "Cancelled", stop.get_token()); }, "cancelled independent export");
        Reject([&] { bake.Bake(r, "../Unsafe"); }, "untrusted export path");
        mat->Colors["_Color"].x = NAN;
        Reject([&] { bake.Bake(r, "InvalidTint"); }, "nonfinite PBR tint");
        mat->Colors["_Color"].x = 1;
        r.NormalMap = map({1,2,3});
        bake.Bake(r, "Partial");
        Check(!bake.Issues.empty(), "missing optional channel silently marked complete");
        r.Diffuse = map({1,2,3});
        Reject([&] { bake.Bake(r, "Truncated"); }, "truncated base map");
    }

    void Options()
    {
        ModelExportView view;
        ModelExportService::ValidateView(view);
        view.Width = 0;
        Reject(
            [&]
            {
                ModelExportService::ValidateView(view);
            },
            "Zero view width accepted");
        view.Width = 64;
        view.HasCamera = true;
        Reject(
            [&]
            {
                ModelExportService::ValidateView(view);
            },
            "Coincident camera accepted");
        view.Position = {0, 1, 0};
        Reject(
            [&]
            {
                ModelExportService::ValidateView(view);
            },
            "Parallel camera up accepted");
        view.Position = {0, 0, 1};
        ModelExportService::ValidateView(view);
        Check(Json(view).at("Position") == Json({0, 0, 1}), "Camera JSON coordinate schema");
        ModelExportReport report;
        report.Requested = 2;
        report.Items.push_back({{}, {}, ModelExportStatus::Complete, {}});
        Check(report.Summary().find("未处理 1") != std::string::npos, "Model summary unprocessed count");
    }
}

int wmain(int argc, wchar_t **argv)
{
    fs::path root;
    auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    try
    {
        if (argc >= 7 && std::wstring(argv[1]) == L"--real")
        {
            if (SUCCEEDED(com))
            {
                CoUninitialize();
                com = E_FAIL;
            }
            auto runtime = fs::path(argv[2]), game = fs::path(argv[3]), data = fs::path(argv[4]),
                 card = fs::path(argv[5]), output = fs::path(argv[6]);
            ModelExportOptions options;
            options.View.Width = 256;
            options.View.Height = 256;
            if (argc > 7 && std::wstring(argv[7]) == L"Blender")
            {
                options.Target = ModelExportTarget::Blender;
                if (argc > 8)
                    options.BlenderPath = Utf8(argv[8]);
                options.View.Width = options.View.Height = 512;
            }
            if (argc > 7 && std::wstring(argv[7]) == L"Unreal")
                options.Target = ModelExportTarget::Unreal;
            auto report =
                ModelExportService(runtime).Export({{CardParser().Parse(card), {}, 0}}, game, data, output, options,
                                                   [](const WorkProgress &p)
                                                   {
                                                       std::cout << p.Message << std::endl;
                                                   });
            for (auto &item : report.Items)
                std::cout << item.Message << "\n" << item.Directory << "\n";
            Check(report.Items.size() == 1 && (report.Items[0].Status == ModelExportStatus::Complete ||
                                               report.Items[0].Status == ModelExportStatus::Incomplete),
                  "Real model export failed");
            if (argc > 8 && std::wstring(argv[7]) == L"--compare-scope")
            {
                auto folder = Path(report.Items[0].Directory);
                auto loaded = Json::parse(ReadFile(folder / "resources.json"));
                auto reference = Json::parse(ReadFile(argv[8])).at("resources");
                auto signature = [](const Json &items)
                {
                    std::multiset<std::string> keys;
                    for (const auto &entry : items)
                    {
                        Json record;
                        for (auto field : {"guid", "id", "category", "property", "version", "model", "role", "slot",
                                           "materials", "textures", "state", "display", "substitute", "bundle"})
                            record[field] = entry.at(field);
                        keys.insert(record.dump());
                    }
                    return keys;
                };
                Check(!loaded.empty() && signature(loaded) == signature(reference), "export changed preview resources");
                auto structural = Json::parse(ReadFile(folder / "geometry-validation.json"));
                Check(structural.at("GeometryReopened").get<bool>(), "export FBX was not reopened");
                for (const auto &entry : Json::parse(ReadFile(folder / "files.json")))
                {
                    auto relative = Path(entry.at("Path").get<std::string>());
                    Check(!relative.is_absolute() && Within(folder / relative, folder) &&
                              HashFile(folder / relative) == entry.at("Sha256").get<std::string>(), "export manifest hash mismatch");
                }
            }
            std::cout << report.Summary() << std::endl;
        }
        else
        {
            wchar_t temporary[MAX_PATH];
            GetTempPathW(MAX_PATH, temporary);
            root = fs::path(temporary) / Path("HS2Manager-ModelExportChecks-" + NewId());
            fs::create_directory(root);
            Images(root);
            Pbr(root);
            IndependentMaps(root);
            Options();
            fs::remove_all(root);
        }
        if (SUCCEEDED(com))
            CoUninitialize();
        std::cout << "PASS " << checks << " native model export checks\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL " << checks << ": " << error.what() << "\n" << Utf8(root) << "\n";
        if (!root.empty())
        {
            std::error_code ignored;
            fs::remove_all(root, ignored);
        }
        if (SUCCEEDED(com))
            CoUninitialize();
        return 1;
    }
}
