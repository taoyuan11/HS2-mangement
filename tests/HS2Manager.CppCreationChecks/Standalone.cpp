#include "CreationService.h"
#include "SharedAssets.h"
#include "Character/CharacterAssembly.h"
#include "Character/IndependentTexture.h"
#include "Character/IndependentAppearance.h"
#include "Character/IndependentFitting.h"
#include "Character/IndependentMorph.h"
#include "Character/IndependentWearable.h"
#include "Character/IndependentHair.h"
#include "Character/IndependentCostume.h"
#include "Character/IndependentDress.h"
#include "Runtime/CharacterRuntime.h"
#include "Pipeline/IndependentFrame.h"
#include "CreationRender.h"
#include "Library/StandaloneLibrary.h"
#include "Model/ModelExportInternal.h"
#include "Tools/MakerImport.h"
#include <iostream>
#include <map>
#include <numbers>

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
        NativeAssetEntry entry;
        entry.Values = {{"MainTex", "C1"}, {"ColorMaskTex", "mask1"}, {"MainTex02", "c1"},
                        {"ColorMask02Tex", "mask2"}, {"MainTex03", "C3"}, {"ColorMask03Tex", "mask3"}};
        Check(independent::DyeMaskName(entry, "trim", "c1") == "mask1" &&
                  independent::DyeMaskName(entry, "M2_trim", "C1") == "mask2" &&
                  independent::DyeMaskName(entry, "trim", "c3") == "mask3" &&
                  independent::DyeMaskName(entry, "m2", "c11").empty(),
              "case-insensitive atlas matching mixed dye regions");
        GpuTextureData cloth, zones;
        cloth.Width = 4;
        cloth.Height = 1;
        cloth.Format = 4;
        cloth.Bytes.assign(16, 255);
        zones = cloth;
        zones.Bytes = {0, 0, 0, 255, 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255};
        CharacterDefinition def;
        MaterialEdit edit;
        edit.ObjectType = 1;
        edit.Slot = 2;
        edit.Kind = "color";
        edit.Name = "fabric";
        edit.Property = "_Color4";
        edit.Values = {1, .6f, .1f, 1};
        def.MaterialEdits.push_back(edit);
        edit.Kind = "float";
        edit.Property = "_Glossiness4";
        edit.Number = .5f;
        def.MaterialEdits.push_back(edit);
        edit.Property = "_Metallic";
        edit.Number = .75f;
        def.MaterialEdits.push_back(edit);
        edit.Slot = 1;
        edit.Number = .02f;
        def.MaterialEdits.push_back(edit);
        independent::Surface surface;
        surface.Material = std::make_shared<GpuMaterialData>();
        surface.Material->Name = "fabric (Instance)";
        surface.Finish = independent::ApplyDyeMask(cloth, zones, *surface.Material, {}, def, "clothes", 2);
        independent::ApplyMaterialEdits(surface, def, "clothes", 2);
        Check(cloth.Bytes[0] == 255 && cloth.Bytes[6] == 255 && cloth.Bytes[10] == 255 &&
                  cloth.Bytes[12] == 255 && cloth.Bytes[14] < 64 && cloth.Bytes[13] > cloth.Bytes[14],
              "fourth dye region lost its override or tinted the entire texture");
        Check(surface.Finish && surface.Finish->Bytes[0] == 191 && surface.Finish->Bytes[4] == 0 &&
                  surface.Finish->Bytes[13] == 128 && !surface.Material->Floats.contains("IndependentMetal"),
              "per-zone metallic and gloss edits were replaced by whole-material settings");
        edit.Slot = 2;
        edit.Property = "_Metallic2";
        edit.Number = 5.f;
        def.MaterialEdits.push_back(edit);
        auto metal = independent::ApplyDyeMask(cloth, zones, *surface.Material, {}, def, "clothes", 2);
        Check(metal && metal->Bytes[3] == 255 && metal->Bytes[4] == 255 && metal->Bytes[7] == 0 &&
                  metal->Bytes[11] == 255, "extended metallic setting affected a neighboring region");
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
        bc.Width = 3;
        bc.Height = 5;
        bc.Format = 25;
        bc.Bytes.assign(32, 255);
        bc.Bytes[0] = 0xc0; // BC7 模式 6，首块白色，末块透明。
        std::fill(bc.Bytes.begin() + 16, bc.Bytes.end(), uint8_t{0});
        bc.Bytes[16] = 0x40;
        image = independent::Rgba(bc);
        Check(image.Format == 4 && image.Bytes.size() == 60 && image.Bytes[0] == 255 && image.Bytes[47] == 255 &&
                  image.Bytes[48] == 0 && image.Bytes[59] == 0,
              "BC7 mode 6 partial blocks");
        bc.Bytes.pop_back();
        refused = false;
        try
        {
            independent::Rgba(bc);
        }
        catch (const std::runtime_error &)
        {
            refused = true;
        }
        Check(refused, "truncated BC7 block accepted");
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
        bc.Width = bc.Height = 8;
        bc.Format = 10;
        bc.MipCount = 2;
        bc.Bytes.assign(32, 0);
        bc.Bytes.insert(bc.Bytes.end(), {0, 248, 0, 0, 0, 0, 0, 0});
        auto mip = independent::Rgba(bc, 4);
        Check(mip.Width == 4 && mip.Height == 4 && mip.Bytes.size() == 64 && mip.Bytes[0] == 255,
              "compressed mip selection");
        bc.Bytes.pop_back();
        Check(independent::Rgba(bc, 4).Width == 8, "partial mip consumed as a complete image");
        independent::AppearanceMaps maps;
        GpuTextureData swatch;
        swatch.Width = swatch.Height = 1;
        swatch.Format = 4;
        swatch.Bytes = {158, 128, 108, 255};
        maps.Store("ChaFileBody.skinId", swatch);
        GpuTextureData skin;
        skin.Width = 2;
        skin.Height = 1;
        skin.Format = 4;
        skin.Bytes = {214, 171, 146, 255, 46, 51, 62, 255};
        const uint8_t coverage[]{0, 0, 255, 0};
        maps.Body(skin, {}, coverage, {});
        Check(skin.Bytes[0] < 200 && skin.Bytes[1] < 160 && skin.Bytes[4] == 46 && skin.Bytes[5] == 51,
              "body palette lost or bled into clothing");
        swatch.Bytes = {128, 128, 255, 255};
        maps.Store("ChaFileBody.detailId", swatch);
        auto detail = maps.Body(skin, {}, coverage, {});
        Check(detail && !detail->Srgb && detail->Bytes == Bytes{128, 128, 255, 255, 128, 128, 255, 255},
              "flat body detail changed tangent-space normals");
        Parameter face;
        for (auto name : {"eyebrowColor", "eyelashesColor"})
        {
            auto &tint = face.Children.emplace_back();
            tint.Name = name;
            tint.Children.resize(4);
            tint.Children[3].Number = .5;
        }
        auto brow = swatch;
        maps.BrowsAndLashes(brow, face, true);
        Check(brow.Bytes[3] == 128, "independent brow ignored tint alpha");
        maps.Store("ChaFileFace.eyelashesId", swatch);
        swatch.Bytes[3] = 255;
        face.Children.back().Children[3].Number = 0;
        maps.BrowsAndLashes(swatch, face, false);
        Check(!swatch.Bytes[3], "MOD lashes remained opaque at zero alpha");
        auto &pupils = face.Children.emplace_back();
        pupils.Name = "pupil";
        auto &black = pupils.Children.emplace_back().Children.emplace_back();
        black.Name = "blackColor";
        black.Children.resize(4);
        auto eyes = [&](float opacity)
        {
            black.Children[3].Number = opacity;
            GpuTextureData texture;
            texture.Width = texture.Height = 128;
            texture.Format = 4;
            texture.Bytes.assign(128 * 128 * 4, 255);
            maps.Eyes(texture, face);
            return texture.Bytes;
        };
        auto clear = eyes(0), dark = eyes(1);
        for (int i : {4 * (36 * 128 + 90), 4 * (89 * 128 + 37)})
            Check(clear[i] > dark[i] + 4 && clear[i + 3] == 255 && dark[i + 3] == 255,
                  "black pupil opacity failed to reveal the iris or changed corneal coverage");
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

    void CheckHairCoverage(const independent::Rig &rig)
    {
        using independent::HairCoverage;
        NativeCharacterScene scene;
        auto skull = std::make_shared<NativeSceneRenderer>();
        skull->Mesh = std::make_shared<GpuMeshData>();
        skull->Role = "head";
        std::array<independent::Vertex, 2> bounds{};
        bounds[0].Position = {-1, -1, -1};
        bounds[1].Position = {1, 1, 1};
        for (auto &v : bounds)
            v.Attach(independent::Rig::Head);
        rig.SetMesh(*skull, bounds);
        scene.Renderers.push_back(skull);
        Check(independent::CheckHairCoverage(scene, {}) == HairCoverage::None, "empty scalp was classified as hair");

        auto strands = std::make_shared<NativeSceneRenderer>();
        strands->Mesh = std::make_shared<GpuMeshData>();
        strands->Part = std::make_shared<CharacterPart>();
        strands->Role = "hair";
        strands->Slot = 1;
        std::vector<independent::Vertex> vertices;
        for (int i = 0; i <= 6; ++i)
            for (auto point : {Vector3{0, 1, 0}, Vector3{0, .50f, -1}, Vector3{0, -.35f, -1}})
            {
                auto &v = vertices.emplace_back();
                point.x = (i - 3) * .25f;
                v.Position = point;
                v.Normal = {0, 0, -1};
                v.Attach(independent::Rig::Head);
            }
        rig.SetMesh(*strands, vertices);
        auto &mesh = *strands->Mesh;
        const unsigned ids[]{1, 2, 19, 19, 2, 20};
        mesh.IndexSize = 4;
        mesh.IndexBytes.resize(sizeof(ids));
        std::memcpy(mesh.IndexBytes.data(), ids, sizeof(ids));
        mesh.Submeshes = {{0, 6}};
        auto texture = std::make_shared<GpuTextureData>();
        texture->Format = 4;
        texture->Width = texture->Height = 1;
        texture->Bytes = {255, 255, 255, 21};
        strands->Diffuse = texture;
        scene.Renderers.push_back(strands);
        Check(independent::CheckHairCoverage(scene, {}) == HairCoverage::Sparse, "transparent fringe hid the scalp");
        texture->Bytes[3] = 255;
        Check(independent::CheckHairCoverage(scene, {}) == HairCoverage::Full, "complete hair gained a second wig");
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

    void CheckGarmentSeam(const independent::Rig &rig)
    {
        NativeCharacterScene scene;
        auto r = std::make_shared<NativeSceneRenderer>();
        r->Mesh = std::make_shared<GpuMeshData>();
        r->Part = std::make_shared<CharacterPart>();
        r->Role = "clothes";
        r->Slot = 1;
        std::vector<Vector3> body{{0, 8, 1}, {.8f, 8, 1}, {0, 8.8f, 1}};
        const independent::Corner corners[]{{0, {}}, {1, {}}, {2, {}}};
        const unsigned indices[]{0, 1, 2};
        std::vector<int> hidden(body.size(), -1);
        std::array<independent::Vertex, 6> fabric{};
        fabric[0].Position = fabric[3].Position = {.20f, 8.25f, 1.f};
        fabric[1].Position = {.12f, 8.25f, .89f};
        fabric[2].Position = {.12f, 8.19f, .89f};
        fabric[4].Position = {.28f, 8.25f, 1.16f};
        fabric[5].Position = {.28f, 8.31f, 1.16f};
        fabric[3].UV.x = 1.f;
        rig.SetMesh(*r, fabric);
        r->Mesh->IndexSize = 2;
        r->Mesh->IndexBytes = {0, 0, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0};
        r->Mesh->Submeshes = {{0, 3}, {3, 3}};
        scene.Renderers.push_back(r);
        independent::FitClothes(rig, scene, body, corners, indices, hidden, {});
        Check(r->Mesh->Read(0, 0, 2) > 1.f && r->Mesh->Read(0, 0, 2) == r->Mesh->Read(0, 3, 2) &&
                  r->Mesh->Read(4, 0, 0) == 0.f && r->Mesh->Read(4, 3, 0) == 1.f,
              "garment projection opened a UV seam or welded its texture coordinates");
    }

    void CheckBackPanel(const independent::Rig &rig)
    {
        // 腰封两端都离身体很远，只有长边中点穿进背部。
        NativeCharacterScene scene;
        auto panel = std::make_shared<NativeSceneRenderer>();
        panel->Mesh = std::make_shared<GpuMeshData>();
        panel->Part = std::make_shared<CharacterPart>();
        panel->Role = "clothes";
        panel->Slot = 1;
        const float y = rig.Rest[0].y + 1.7f;
        std::vector<Vector3> body{{-.1f, y - .1f, -.5f}, {0, y + .11f, -.5f}, {.1f, y - .1f, -.5f}};
        const independent::Corner corners[]{{0, {}}, {1, {}}, {2, {}}};
        const unsigned indices[]{0, 1, 2};
        std::vector<int> hidden(body.size(), -1);
        std::array<independent::Vertex, 3> vertices{};
        vertices[0].Position = {-.53f, y, -.47f};
        vertices[1].Position = {.53f, y, -.47f};
        vertices[2].Position = {0, y + .62f, -.47f};
        for (auto &v : vertices)
        {
            v.Normal = {0, 0, -1};
            v.Attach(0);
        }
        rig.SetMesh(*panel, vertices);
        panel->Mesh->IndexSize = 2;
        panel->Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
        panel->Mesh->Submeshes = {{0, 3}};
        scene.Renderers.push_back(panel);
        independent::FitClothes(rig, scene, body, corners, indices, hidden, {});
        Check(panel->Mesh->Read(0, 0, 2) < -.51f && panel->Mesh->Read(0, 1, 2) < -.51f,
              "sparse waistband edge cuts through the back");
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
        // 高于靴口的三角形裁到同一平面。关闭鞋子后可以用内层补全原来的三角形。
        bool full = false;
        auto lining = independent::SeparateBootLining(*socks, 2.055f, full);
        Check(lining && !full && socks->VertexCount == 5 && socks->Submeshes[0].IndexCount == 3 &&
                  lining->Submeshes[0].IndexCount == 6,
              "incorrect split at boot cuff");
        for (int j = 0; j < 2; ++j)
        {
            auto &piece = j ? *socks : *lining;
            for (int k = 0; k < piece.Submeshes[0].IndexCount; ++k)
            {
                auto idx = piece.Index(k);
                Check((piece.Read(0, idx, 1) - 2.f) * (j ? 1 : -1) >= -.0001f, "boot lining crosses the cuff");
                Check(piece.Read(12, idx, 0) == 1, "boot boundary lost skin weights");
            }
        }
    }

    void CheckGloveCoverage(independent::Rig rig)
    {
        using namespace sim;
        NativeCharacterScene scene;
        auto glove = std::make_shared<NativeSceneRenderer>();
        glove->Part = std::make_shared<CharacterPart>();
        glove->Role = "clothes";
        glove->Slot = 4;
        glove->Mesh = std::make_shared<GpuMeshData>();
        scene.Renderers.push_back(glove);
        const auto axis = Unit({.38f, -.71f, .61f});
        const auto across = Unit(Cross(axis, {0, 0, 1}));
        const auto up = Unit(Cross(axis, across));
        auto tip = rig.Rest[7] + axis * 1.35f;
        std::vector<Vector3> points{tip, rig.Rest[13] + Vector3{-.5f, -1, .8f}};
        rig.Weights.assign(2, {});
        for (int i = 0; i < 2; ++i)
        {
            rig.Weights[i].Bone[0] = i ? 13 : 7;
            rig.Weights[i].Weight[0] = 1;
        }
        std::vector<independent::Vertex> verts;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 12; ++j)
            {
                auto &vertex = verts.emplace_back();
                auto a = j * std::numbers::pi_v<float> / 6;
                vertex.Position = tip - axis * (.05f + i * .27f) + across * (.31f * std::cos(a)) +
                                  up * (.14f * std::sin(a));
                vertex.Attach(7);
                if (i)
                    for (int delta : {-12, 0, -11, -11, 0, 1})
                    {
                        int index = 12 * (delta < 0 ? i - 1 : i) + (j + 12 + delta) % 12;
                        glove->Mesh->IndexBytes.push_back(uint8_t(index));
                        glove->Mesh->IndexBytes.push_back(0);
                    }
            }
        rig.SetMesh(*glove, verts);
        glove->Mesh->IndexSize = 2;
        glove->Mesh->Submeshes = {{0, 216}};
        auto fit = [&]()
        {
            std::vector<int> hidden(2, -1);
            independent::FitClothes(rig, scene, points, {}, {}, hidden, {});
            return hidden;
        };
        Check(fit() == std::vector<int>{4, -1}, "full glove coverage did not respect hand side");
        points[0] = tip + across * .57f;
        Check(fit()[0] == -1, "wide glove with an exposed fingertip hid the hand");
        points[0] = tip;
        auto mask = std::make_shared<GpuTextureData>();
        mask->Width = mask->Height = 1;
        mask->Bytes = {255, 255, 255, 0};
        glove->Diffuse = mask;
        Check(fit()[0] == -1, "transparent glove hides fingers");
        mask->Bytes.back() = 255;
        glove->Mesh->Submeshes = {{72, 144}};
        Check(fit()[0] == -1, "unreferenced fingertips covered the hand inside a fingerless glove");
    }

    void CheckSeparateGaiters(const independent::Rig &rig)
    {
        // 双腿独立的靴筒被导出到下装槽。单腿、透明材质和鞋底均不能把双腿的织物隐藏。
        NativeCharacterScene scene;
        std::vector<Vector3> body;
        std::vector<int> hidden;
        auto fit = [&]()
        {
            return independent::FitClothes(rig, scene, body, {}, {}, hidden, {});
        };
        auto tube = [&](int ankle)
        {
            auto r = std::make_shared<NativeSceneRenderer>();
            r->Role = "clothes";
            r->Slot = 3;
            r->Part = std::make_shared<CharacterPart>();
            r->Mesh = std::make_shared<GpuMeshData>();
            std::vector<independent::Vertex> vertices;
            for (int i = 0; i <= 16; ++i)
            {
                float angle = (i + .25f) * std::numbers::pi_v<float> / 8;
                for (float y : {1.55f, 4.7f})
                {
                    auto &v = vertices.emplace_back();
                    auto a = rig.Rest[ankle], b = rig.Rest[ankle - 1];
                    float t = std::clamp((y - a.y) / (b.y - a.y), 0.f, 1.f);
                    v.Position = {std::lerp(a.x, b.x, t) + .51f * std::cos(angle), y,
                                  std::lerp(a.z, b.z, t) + .51f * std::sin(angle)};
                    v.Attach(ankle - 1);
                }
                if (i)
                    for (int offset : {0, 1, 2, 2, 1, 3})
                    {
                        r->Mesh->IndexBytes.push_back(uint8_t(2 * i - 2 + offset));
                        r->Mesh->IndexBytes.push_back(0);
                    }
            }
            rig.SetMesh(*r, vertices);
            r->Mesh->Submeshes = {{0, 16 * 6}};
            scene.Renderers.push_back(r);
            return r;
        };
        tube(10);
        Check(fit().Slot == -1, "single gaiter covers both legs");
        auto second = tube(16);
        auto mask = std::make_shared<GpuTextureData>();
        mask->Width = mask->Height = 1;
        mask->Bytes = {255, 255, 255, 0};
        second->Diffuse = mask;
        Check(fit().Slot == -1, "transparent gaiter covers legwear");
        mask->Bytes[3] = 255;
        auto span = fit();
        Check(span.Slot == 3 && span.Bottom > 1.3f && span.Bottom < 1.9f && span.Top > 4.4f && span.Top < 5,
              "separate gaiter span incorrect");
        for (auto &part : scene.Renderers)
            part->Slot = 2;
        Check(fit().Slot == 2, "inner body suit not considered for leg coverage");
        mask->Bytes[3] = 0;
        Check(fit().Slot == -1, "sheer body suit hides the lining");
        auto &boot = *scene.Renderers.front();
        boot.Slot = 7;
        second->Slot = 6;
        boot.Mesh->Name = second->Mesh->Name = "shoe";
        boot.Part->Prefab.Bundle = second->Part->Prefab.Bundle = "outfit";
        boot.Source.Mesh.PathId = 17;
        second->Source.Mesh.PathId = 18;
        Check(independent::IsBootTrim(*second, scene), "matching trim was cut off at boot cuff");
        second->Part->Prefab.Bundle = "socks";
        Check(!independent::IsBootTrim(*second, scene), "matching names in different bundles joined");
        second->Part->Prefab.Bundle = "outfit";
        second->Mesh->Name = "socks";
        Check(!independent::IsBootTrim(*second, scene), "regular socks joined with boots");
    }

    void CheckGeneratedParts(independent::Rig rig, const GpuMeshData &head)
    {
        using namespace independent;
        auto empty = ReadCostumeHints(Bytes{1, 2, 3});
        Check(!empty.CroppedCrown && empty.Hem == 0 && empty.Shoulders == 0, "invalid portrait created an outfit");
        CostumeHints hints{{.82f, .33f, .09f}, {.22f, .15f, .36f}, 1.f, 1.f, true};
        NativeSceneRenderer skirt, cuffs, crest, hair, cap, fringe, jersey, pleats, sneakers;
        BuildSkirt(skirt, rig, {}, {}, hints);
        BuildSleeves(cuffs, rig, hints);
        BuildCrest(crest, rig, hints, .97f);
        BuildVisor(cap, rig, {}, 1.f);
        BuildPartedFringe(fringe, rig, head, {});
        BuildDress(jersey, rig, {}, {}, false, skirt.Diffuse);
        BuildPleatedSkirt(pleats, rig, skirt.Diffuse);
        BuildBoots(sneakers, rig, {}, 0, {}, {}, true);
        Check(jersey.Diffuse == skirt.Diffuse && pleats.Diffuse == skirt.Diffuse, "embedded sportswear atlas lost");
        NativeSceneNode anchor("ct_hairB", "ct_hairB");
        rig.BackHair = int(rig.Bones.size());
        rig.Bones.push_back(&anchor);
        rig.Rest.push_back(rig.Rest.at(Rig::Head));
        BuildLayeredHair(hair, rig, head, {}, true, false);
        GpuTextureData strands;
        strands.Format = 4;
        strands.Width = 2;
        strands.Height = 1;
        strands.Bytes = {255, 0, 0, 0, 45, 112, 195, 255};
        NativeSceneRenderer roots;
        BuildHairline(roots, rig, head, {}, strands);
        Check(roots.Diffuse && roots.Diffuse->Bytes[2] > roots.Diffuse->Bytes[1] &&
                  roots.Diffuse->Bytes[1] > roots.Diffuse->Bytes[0],
              "hairline inherited the color of transparent pixels");
        Parameter hairData;
        auto &bundles = hairData.Children.emplace_back();
        bundles.Name = "dictBundle";
        auto &move = bundles.Children.emplace_back().Children.emplace_back();
        move.Name = "moveRate";
        move.Children.resize(3);
        auto tied = [&](float lateral)
        {
            NativeSceneRenderer tiedHair;
            move.Children.front().Number = lateral;
            BuildLayeredHair(tiedHair, rig, head, hairData, true, false);
            return tiedHair.Mesh;
        };
        auto leftBundle = tied(.16f), rightBundle = tied(.84f);
        Check(leftBundle->VertexCount == rightBundle->VertexCount && leftBundle->VertexCount > hair.Mesh->VertexCount,
              "missing gathered rear hair");
        int moved = 0;
        for (int i = 0; i < leftBundle->VertexCount; ++i)
            if (rightBundle->Read(0, i, 0) - leftBundle->Read(0, i, 0) > .02f)
                ++moved;
        Check(moved > 100 && moved < hair.Mesh->VertexCount,
              "single bundle ignored its card offset or moved the fringe");
        NativeSceneRenderer twin;
        auto pair = hairData;
        pair.Children.front().Children.resize(2);
        BuildLayeredHair(twin, rig, head, pair, false, false);
        bool leftTip = false, rightTip = false;
        for (int i = 0; i < twin.Mesh->VertexCount; ++i)
            if (twin.Mesh->Read(0, i, 1) < rig.Rest[Rig::Head].y - 4.f)
            {
                leftTip |= twin.Mesh->Read(0, i, 0) < -.45f;
                rightTip |= twin.Mesh->Read(0, i, 0) > .45f;
            }
        Check(leftTip && rightTip, "one side of the twin tails is missing");
        NativeSceneRenderer sideLocks, adjusted;
        auto split = hairData;
        auto &locks = split.Children.front().Children;
        locks.resize(3);
        locks[1] = locks[0];
        locks[2] = locks[0];
        BuildPartedFringe(sideLocks, rig, head, split);
        locks[1].Children.front().Children.front().Number = .15f;
        BuildPartedFringe(adjusted, rig, head, split);
        Check(sideLocks.Mesh->VertexCount > fringe.Mesh->VertexCount &&
                  sideLocks.Mesh->VertexCount == adjusted.Mesh->VertexCount, "missing side hair");
        int changed = 0;
        for (int i = 0; i < sideLocks.Mesh->VertexCount; ++i)
            if (std::abs(sideLocks.Mesh->Read(0, i, 0) - adjusted.Mesh->Read(0, i, 0)) > .001f)
            {
                Check(sideLocks.Mesh->Read(0, i, 0) > 0.f, "left lock affected the opposite side");
                ++changed;
            }
        Check(changed > 100, "side lock did not follow its own control point");
        for (auto part : {&skirt, &cuffs, &crest, &hair, &cap, &fringe, &jersey, &pleats, &sneakers, &twin, &roots})
        {
            auto &m = *part->Mesh;
            m.Validate();
            Check(m.VertexCount > 500 && part->Diffuse && !part->Diffuse->Bytes.empty(), "empty generated part");
            bool left = false, right = false, root = false, back = false;
            for (int i = 0; i < m.VertexCount; ++i)
            {
                float total = 0;
                for (int j = 0; j < 3; ++j)
                    Check(std::isfinite(m.Read(0, i, j)) && std::isfinite(m.Read(1, i, j)),
                          "invalid generated shape or normals");
                for (int j = 0; j < 4; ++j)
                {
                    auto weight = m.Read(12, i, j);
                    auto index = m.Read(13, i, j);
                    Check(weight >= 0 && index >= 0 && index < part->Bones.size(), "invalid attachment");
                    if (weight > .01f)
                    {
                        left |= index == Rig::LeftArm;
                        right |= index == Rig::RightArm;
                        root |= index == Rig::Head;
                        back |= index == rig.BackHair;
                        if (part == &crest || part == &cap || part == &fringe || part == &roots)
                            Check(index == Rig::Head, "ornament not attached to the head");
                    }
                    total += weight;
                }
                Check(std::abs(1 - total) < .0001f, "generated geometry has unnormalized weights");
            }
            if (part == &cuffs)
                Check(left && right, "cuffs do not follow both arms");
            if (part == &hair)
                Check(root && back, "scalp and back hair are not independently attached");
        }
    }

    void CheckIndependentRig(const fs::path &runtime, const fs::path &data, const CharacterDocument &doc)
    {
        AppSettings settings;
        auto ctx = ResourceContext::Resolve(settings, data, runtime);
        ctx.Initialize(data);
        auto brokenProfile = ctx.Library / "Assets/Maker/profile.json";
        WriteJson(brokenProfile, {{"format", "hs2manager-maker"}, {"version", 1}});
        auto before = HashFile(brokenProfile);
        auto maker = brokenProfile.parent_path();
        fs::create_directories(maker / "Bundles/list/characustom");
        for (auto name :
             {"Bundles/chara/oo_base.unity3d", "Scene/globalgamemanagers", "Types/Assembly-CSharp.types", "rig.shapes"})
            WriteAtomic(maker / name, Bytes{1, 2, 3});
        NativeCharacterService service(ctx.Library, data, runtime / "classdata.tpk");
        auto prepared = service.Prepare({}, &doc);
        auto &scene = *prepared.Scene;
        Check(scene.Definition->Standalone && service.Catalog().Builtin() && !scene.Diagnostics.empty() &&
                  HashFile(brokenProfile) == before,
              "even a complete legacy manifest should not replace the standalone scene");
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
        auto browHeight = [&](float thickness)
        {
            auto edit = doc.WithValue("face.eyebrowLayout[3]", thickness);
            auto adjusted = service.Prepare({}, &edit);
            for (auto &r : adjusted.Scene->Renderers)
                if (r->Role == "face" && r->Slot == 1)
                {
                    auto &brow = *r->Mesh;
                    float low = brow.Read(0, 0, 1), high = low;
                    for (int i = 1; i < brow.VertexCount; ++i)
                    {
                        low = std::min(low, brow.Read(0, i, 1));
                        high = std::max(high, brow.Read(0, i, 1));
                    }
                    return high - low;
                }
            throw std::runtime_error("missing brow mesh");
        };
        Check(browHeight(.9f) > browHeight(.1f) * 1.1f, "brow thickness edit lost in preview");
        // 细分后的共享边既要重合，也要有连续的表面法线。
        auto vectorAt = [](const GpuMeshData &m, int channel, int index)
        {
            return std::array{m.Read(channel, index, 0), m.Read(channel, index, 1), m.Read(channel, index, 2)};
        };
        auto &head = *find("head", 0)->Mesh;
        std::map<std::array<float, 3>, std::array<float, 3>> seam;
        for (int i = 0; i < head.VertexCount; ++i)
            seam.emplace(vectorAt(head, 0, i), vectorAt(head, 1, i));
        int shared = 0;
        for (int i = 0; i < mesh.VertexCount; ++i)
            if (auto it = seam.find(vectorAt(mesh, 0, i)); it != seam.end())
            {
                auto normal = vectorAt(mesh, 1, i);
                for (int axis = 0; axis < 3; ++axis)
                    Check(std::abs(it->second[axis] - normal[axis]) < .0001f, "neck normal discontinuity");
                ++shared;
            }
        Check(shared > 60, "subdivided neck edges do not coincide");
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
        auto patterned = skirt.WithValue("clothes.parts[5].id", independent::MeshTights)
                             .WithValue("clothes.parts[5].colorInfo[0].baseColor[0]", 0.f)
                             .WithValue("clothes.parts[5].colorInfo[0].baseColor[3]", 1.f);
        auto woven = service.Prepare({}, &patterned);
        Check(std::any_of(woven.Scene->Renderers.begin(), woven.Scene->Renderers.end(),
                          [](const auto &r)
                          {
                              if (r->Role != "clothes" || r->Slot != 5 || !r->Visible() || !r->Diffuse)
                                  return false;
                              auto &t = *r->Diffuse;
                              return t.Width == 1024 && t.Height == 1024 && t.Bytes.size() == 4 * 1024 * 1024 &&
                                     t.Bytes[0] < t.Bytes[32] && t.Bytes[3] == 255 && t.Bytes[35] == 255;
                          }),
              "independent patterned tights lack threads or lining");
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
        edit.Property = "_Cutoff";
        edit.Number = .013f;
        edits.MaterialEdits.push_back(edit);
        edit.Property = "_ExGloss";
        edit.Number = .56f;
        edits.MaterialEdits.push_back(edit);
        edit.Property = "_EmissionStrength";
        edit.Number = 7.f;
        edits.MaterialEdits.push_back(edit);
        edit.Property = "_Mode";
        edit.Number = 1;
        edits.MaterialEdits.push_back(edit);
        edit.Kind = "texture";
        edit.Property = "_MainTex";
        edit.Texture = EmbeddedTextureReference{ctx.Builtin / "female.png", 0, 0};
        edits.MaterialEdits.push_back(edit);
        independent::ApplyMaterialEdits(surface, edits, "clothes", 0);
        Check(!surface.Texture && surface.Material->Colors.empty(), "wrong material edited");
        independent::ApplyMaterialEdits(surface, edits, "clothes", 2);
        Check(surface.Material->Floats.at("IndependentCutoff") == .013f &&
                  surface.Material->Floats.at("IndependentExtraGloss") == .56f &&
                  surface.Material->Floats.at("IndependentEmission") == 4.f &&
                  surface.Material->Floats.at("_Mode") == 1,
              "per-slot material settings were lost or unclamped");
        Check(surface.Texture && surface.Texture->Width == 504 && surface.Texture->Height == 704 &&
                  surface.Material->Colors.at("_Color").x == .7f &&
                  surface.Material->Floats.at("IndependentGloss") == .8f,
              "embedded material overrides ignored");
        edit.Property = "_OcclusionMap";
        edits.MaterialEdits = {edit};
        edit.Kind = "float";
        edit.Property = "_OcclusionStrength";
        edit.Number = 3;
        edits.MaterialEdits.push_back(edit);
        independent::ApplyMaterialEdits(surface, edits, "clothes", 2);
        Check(surface.Finish && surface.Finish->Width == 504 && surface.Finish->Height == 512 &&
                  !surface.Finish->Srgb && surface.Finish->Bytes[2] == 255 - surface.Texture->Bytes[1] &&
                  surface.Material->Floats.at("_OcclusionStrength") == 1.f &&
                  surface.Material->Floats.contains("IndependentOcclusionOnly"),
              "occlusion did not preserve independent color and material controls");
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
        auto pair = doc.WithValue("accessory.parts[0].type", 352)
                        .WithValue("accessory.parts[0].id", 3)
                        .WithValue("accessory.parts[0].parentKey", std::string("N_Earring_L"))
                        .WithValue("accessory.parts[1].type", 352)
                        .WithValue("accessory.parts[1].id", 3)
                        .WithValue("accessory.parts[1].parentKey", std::string("N_Earring_R"));
        auto rings = service.Prepare({}, &pair);
        int earCount = 0;
        for (auto &r : rings.Scene->Renderers)
            if (r->Mesh->Name == "earring")
            {
                ++earCount;
                auto &m = *r->Mesh;
                m.Validate();
                Check(m.VertexCount > 100 && r->Bones.at(int(m.Read(13, 0, 0))) == rings.Scene->Bones.at("cf_J_Head"),
                      "earring is detached from head");
                Check(m.Read(0, 0, 0) * (r->Slot ? 1.f : -1.f) > .4f, "earring on the wrong side");
            }
        Check(earCount == 2, "paired earring preview missing");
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
        for (const auto &r : fitted.Scene->Renderers)
            if (r->Role == "body")
                for (const auto &shape : r->Mesh->BlendShapes)
                    if (shape.Name == "Barefoot")
                        for (const auto &frame : shape.Frames)
                            for (size_t i = 0; i < frame.Indices.size(); ++i)
                                Check(r->Mesh->Read(0, frame.Indices[i], 1) + frame.Positions[i].y <
                                          independent::HeelBlendTop + .0001f,
                                      "removing footwear undid upper body fitting");
        independent::Rig rig;
        rig.Bones = model->Bones;
        for (auto b : rig.Bones)
            rig.Rest.push_back(b->Position());
        CheckSkinSurface(rig);
        CheckHairCoverage(rig);
        CheckGeneratedParts(rig, head);
        CheckLayeredClothes(rig);
        CheckGarmentSeam(rig);
        CheckBackPanel(rig);
        CheckHeels(rig);
        CheckSeparateGaiters(rig);
        CheckGloveCoverage(rig);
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
        {
            auto variants = prefab;
            // 组件用 GameObject 编号声明默认状态，与 Transform 编号、名称或打包时激活状态无关。
            variants.Nodes[1].GameObjectId = 120;
            variants.Nodes[1].Name = "B";
            variants.Nodes[2].GameObjectId = 130;
            variants.Nodes[2].Name = "A";
            variants.Nodes[3].GameObjectId = 140;
            variants.Nodes[3].ParentId = 2;
            variants.Nodes[3].Name = "A";
            variants.Nodes.push_back(variants.Nodes[3]);
            variants.Nodes.back().Id = 5;
            variants.Nodes.back().GameObjectId = 150;
            variants.Nodes.back().Name = "panel_a";
            variants.Nodes.push_back(variants.Nodes[3]);
            variants.Nodes.back().Id = 6;
            variants.Nodes.back().GameObjectId = 160;
            variants.Nodes.back().Name = "panel_b";
            auto &component = variants.Components.emplace_back();
            component.ClassId = 114;
            auto pointer = [](std::string key, int id)
            {
                Parameter field;
                field.Name = std::move(key);
                auto &p = field.Children.emplace_back();
                p.Name = "m_PathID";
                p.Number = id;
                return field;
            };
            component.Data.Children.push_back(pointer("objTopDef", 120));
            component.Data.Children.push_back(pointer("objTopHalf", 130));
            auto &option = component.Data.Children.emplace_back();
            option.Name = "objOpt01";
            option.Children.push_back(pointer("data", 140));
            Parameter params;
            auto &hidden = params.Children.emplace_back();
            hidden.Name = "hideOpt";
            hidden.Children.emplace_back().Number = 1;
            auto source = shirt.Source;
            independent::Wearable full(variants, rig, "clothes", 0, params, empty);
            Check(full.Visible(source), "inactive default outfit was skipped");
            source.NodeId = 3;
            Check(!full.Visible(source), "alternate outfit still visible");
            source.NodeId = 4;
            Check(!full.Visible(source), "hidden optional detail still visible");
            hidden.Children.front().Number = 0;
            independent::Wearable detailed(variants, rig, "clothes", 0, params, empty);
            Check(detailed.Visible(source), "detail on inactive default outfit was skipped");
            source.NodeId = 6;
            Check(detailed.Visible(source), "second panel in the default group was mistaken for an alternate outfit");
        }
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
        std::array<Vector3, 4> brows{{{.15f, .21f, .83f}, {.31f, .24f, .8f}, {.47f, .18f, .75f}, {-.31f, .24f, .8f}}};
        BoneAdjustment change;
        change.Name = "cf_J_MayuMid_s_R";
        change.Scale = {1.7f, 1.7f, 1.7f};
        Check(independent::AdjustBrow(change, brows) && brows[1].y > .24f && brows[3].y == .24f &&
                  std::abs(brows[0].x - .15f) < .001f,
              "brow adjustment leaked to other side or deformed endpoints");
        independent::Wearable earring(prefab, rig, "accessory", 3, empty, empty, "N_Head");
        NativeSceneRenderer ornament;
        ornament.Source.NodeId = 2;
        ornament.Mesh = std::make_shared<GpuMeshData>();
        tri[0].Position = {0, 0, 0};
        tri[1].Position = {.7f, 0, 0};
        tri[2].Position = {0, .7f, 0};
        rig.SetMesh(ornament, tri);
        ornament.Mesh->IndexSize = 2;
        ornament.Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
        ornament.Mesh->Submeshes = {{0, 3}};
        change.Name = "ca_slot03";
        change.Scale = {-1, 1, 1};
        earring.Fit(ornament, &change);
        Check(ornament.Mesh->Read(0, 1, 0) < ornament.Mesh->Read(0, 0, 0) && ornament.Mesh->Index(1) == 2 &&
                  ornament.Mesh->Index(2) == 1,
              "mirrored accessory had the wrong position or face orientation");
        auto shifted = ornament;
        shifted.Mesh = std::make_shared<GpuMeshData>();
        rig.SetMesh(shifted, tri);
        shifted.Mesh->IndexSize = 2;
        shifted.Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
        shifted.Mesh->Submeshes = {{0, 3}};
        Parameter moved;
        auto &rows = moved.Children.emplace_back();
        rows.Name = "addMove";
        rows.Children.resize(6);
        for (int row : {0, 3})
        {
            rows.Children[row].Children.resize(3);
            rows.Children[row].Children[0].Number = 1;
        }
        independent::Wearable(prefab, rig, "accessory", 3, moved, empty, "N_Head").Fit(shifted, &change);
        Check(std::abs(shifted.Mesh->Read(0, 0, 0) - ornament.Mesh->Read(0, 0, 0) + .19f) < .001f,
              "mirrored slot did not reflect both levels of local accessory translation");
        auto accessoryMesh = [&](std::string parent, const std::string &mesh)
        {
            independent::Wearable item(prefab, rig, "accessory", 1, empty, empty, std::move(parent));
            NativeSceneRenderer r;
            r.Source.NodeId = 2;
            r.Mesh = std::make_shared<GpuMeshData>();
            r.Mesh->Name = mesh;
            rig.SetMesh(r, tri);
            r.Mesh->IndexSize = 2;
            r.Mesh->IndexBytes = {0, 0, 1, 0, 2, 0};
            r.Mesh->Submeshes = {{0, 3}};
            item.Fit(r);
            return r.Mesh;
        };
        tri[0].Position = {};
        tri[1].Position = {-3, 0, 0};
        tri[2].Position = {0, .7f, 0};
        auto chain = accessoryMesh("N_Chest", "chain");
        const float shoulder = .5f * (rig.Rest[independent::Rig::LeftArm].y + rig.Rest[independent::Rig::RightArm].y);
        Check(std::abs(chain->Read(0, 0, 1) - shoulder) < .26f, "pendant was mounted at the waist");
        for (bool left : {true, false})
        {
            auto ribbon = accessoryMesh(left ? "N_Arm_L" : "N_Arm_R", "ribbon");
            Check(ribbon->Read(0, 1, 1) < ribbon->Read(0, 0, 1) - 2.5f &&
                      (ribbon->Read(0, 2, 0) - ribbon->Read(0, 0, 0)) * (left ? -1.f : 1.f) > .5f,
                  "arm ribbon did not follow the lowered arm and point outwards");
        }
        tri[0].Position = {-.25f, .95f, .61f};
        tri[1].Position = {-.26f, -.4f, .67f};
        tri[2].Position = {-.31f, .04f, .72f};
        auto bangs = accessoryMesh("N_Head", "hairfront");
        auto veil = accessoryMesh("N_Head", "veil");
        Check(bangs->Read(0, 2, 0) < veil->Read(0, 2, 0) - .1f &&
                  std::abs(bangs->Read(0, 0, 0) - veil->Read(0, 0, 0)) < .001f,
              "long side bangs obscured eyes, moved their roots or moved an unrelated face accessory");
    }

    void CheckApplicationLibrary(const fs::path &data, const fs::path &runtime)
    {
        auto game = data / "Game", external = data / "CardFolder";
        auto source = game / "UserData/chara/female/old.png";
        WriteAtomic(source, ReadFile(runtime / "Resources/Standalone/female.png"));
        WriteAtomic(game / "mods/legacy.zipmod", Bytes{1});
        WriteAtomic(game / "HoneySelect2.exe", Bytes{2});
        auto record = CardParser().Parse(source);
        record.Favorite = true;
        CardRepository repo(data);
        repo.Save(record);
        repo.StoreMetadata("pending-migration", {{"cards", Json::object()}, {"mods", {Utf8(game / "mods")}}});
        AppSettings s;
        s.GamePath = Utf8(game);
        s.ExtraRoots = {Utf8(source.parent_path()), Utf8(external)};
        ResourceContext::PrepareApplication(s, repo, data, runtime);
        auto context = ResourceContext::Resolve(s, data, runtime);
        context.Initialize(data);
        auto saved = repo.FindById(record.Id).value();
        Check(s.Standalone && s.MigrationSource.empty() && s.ExtraRoots == std::vector<std::string>{Utf8(external)} &&
                  ResourceContext::PendingSummary(repo).empty() && repo.LoadMetadata("legacy-pending-migration") &&
                  saved.Favorite && saved.Availability == FileAvailability::Offline && fs::exists(source) &&
                  fs::is_empty(context.Library / "mods"),
              "startup attempted legacy imports or lost unrelated roots");
        s.MigrationSource = Utf8(game);
        ResourceContext::PrepareApplication(s, repo, data, runtime);
        Check(s.MigrationSource.empty(), "resumed unmarked game migration");
        auto disconnected = data / "Detached";
        s.MigrationSource = Utf8(disconnected);
        s.ExtraRoots.push_back(Utf8(disconnected / "UserData/chara"));
        repo.StoreMetadata("pending-migration", {{"cards", Json::object()}, {"mods", {Utf8(disconnected / "mods")}}});
        ResourceContext::PrepareApplication(s, repo, data, runtime);
        Check(s.MigrationSource.empty() && s.ExtraRoots == std::vector<std::string>{Utf8(external)} &&
                  ResourceContext::PendingSummary(repo).empty() && !fs::exists(disconnected),
              "old pending game migration blocked startup with the game drive disconnected");
        s.MigrationSource = Utf8(disconnected);
        ResourceContext::PrepareApplication(s, repo, data, runtime);
        Check(s.MigrationSource == Utf8(disconnected), "lost the source of an offline standalone move");
        auto first = context.Library;
        auto stored = first / "UserData/chara/female/original.png";
        WriteAtomic(stored, ReadFile(runtime / "Resources/Standalone/female.png"));
        auto original = CardParser().Parse(stored);
        original.Hash = HashFile(stored);
        repo.Save(original);
        auto manifest = first / "Assets/CardMods/sets" / Path(original.Id + ".json");
        WriteJson(manifest, {{"version", 1}, {"mods", {std::string(64, 'a')}}});
        CardEditService editor(repo, first);
        auto copy =
            editor.Save(CharacterDocument::Open(stored).WithValue("face.shapeValueFace[0]", .846f), original, false);
        auto verifyIndex = [&](auto &edit)
        {
            Check(edit.PackageWarning.empty() && edit.Card.Id != original.Id &&
                      ReadFile(first / "Assets/CardMods/sets" / Path(edit.Card.Id + ".json")) == ReadFile(manifest) &&
                      ReadFile(first / "Assets/CardMods/cards" / Path(edit.Card.Hash + ".json")) == ReadFile(manifest),
                  "lost companion after editing a standalone card");
        };
        verifyIndex(copy);
        auto replaced = editor.Save(copy.Document.WithValue("face.shapeValueFace[0]", .286f), copy.Card, true);
        verifyIndex(replaced);
        Check(replaced.Card.Hash != copy.Card.Hash && replaced.Card.Id == copy.Card.Id &&
                  HashFile(stored) == original.Hash,
              "overwrite changed the wrong imported card");
        WriteAtomic(first / "Assets/CardMods/sets/test.json", Bytes{1});
        WriteAtomic(first / "Assets/Maker/profile.json", Bytes{2});
        WriteAtomic(first / "BepInEx/plugins/unused.dll", Bytes{3});
        s.MigrationSource = Utf8(first);
        s.GamePath = Utf8(data / "Moved");
        ResourceContext::PrepareApplication(s, repo, data, runtime);
        Check(s.MigrationSource == Utf8(first), "interrupted a normal independent library move");
        auto moved = ResourceContext::Resolve(s, data, runtime);
        moved.Initialize(data, first);
        moved.Migrate(repo, first);
        Check(fs::exists(moved.Library / "Assets/CardMods/sets/test.json") &&
                  !fs::exists(moved.Library / "Assets/Maker") && !fs::exists(moved.Library / "BepInEx") &&
                  fs::is_regular_file(moved.Library / "UserData/chara/female/original.png") &&
                  !fs::exists(moved.Library / "UserData/chara/female/old.png") &&
                  repo.FindById(record.Id)->Path == saved.Path,
              "moving a standalone library should leave legacy assets, plugins and external cards alone");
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
            CheckApplicationLibrary(temp / "ApplicationData", runtime);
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
                        {
                            auto &scene = *result.Scene;
                            IndependentFrame frame(graphics, scene, {});
                            NativeRenderCamera camera;
                            camera.Near = .08f;
                            camera.Far = 1000;
                            camera.FieldOfView = 35;
                            camera.Position = {0, 8, 32};
                            camera.Target = {0, 8, 0};
                            auto render = [&]()
                            {
                                return graphics.Readback(frame.Draw(camera, 320, 360).Texture.Get());
                            };
                            auto before = render();
                            auto counts = frame.MeasureParts(camera, 320, 360);
                            size_t total = 0;
                            for (auto &[name, count] : counts)
                                total += count;
                            Check(total == 320 * 360 && counts.at("clothes") > 800 && counts.at("head") > 50 &&
                                      counts.at("background") > 1000,
                                  "standalone D3D coverage failed");
                            Check(before == render(), "part coverage altered the regular preview");
                        }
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
