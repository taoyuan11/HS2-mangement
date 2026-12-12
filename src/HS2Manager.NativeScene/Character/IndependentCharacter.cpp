#include "Character/CharacterPreparation.h"
#include "Character/CharacterExtensions.h"
#include <wincodec.h>
#include <wrl/client.h>
#include "Animation/SimulationMath.h"
#include "Animation/Animation.h"
#include <array>
#include <cstring>
#include <map>
#include <set>

namespace hs2
{
    using namespace sim;

    namespace
    {
        // 资源编译器写入小端紧凑数组，读取时不假设字节流对齐。
        template <class T> std::vector<T> Decode(const Json &value)
        {
            auto &bytes = value.get_binary();
            if (bytes.size() % sizeof(T) || bytes.size() / sizeof(T) > 3000000)
                throw std::runtime_error("内置网格数据损坏");
            std::vector<T> rows(bytes.size() / sizeof(T));
            if (!bytes.empty())
                std::memcpy(rows.data(), bytes.data(), bytes.size());
            return rows;
        }

        struct Delta
        {
            unsigned Index;
            Vector3 Offset;
        };

        struct Link
        {
            unsigned Index[3];
            float Weight[3];
            Vector3 Offset;
        };

        struct Corner
        {
            unsigned Index;
            Vector2 UV;
        };

        struct Vertex
        {
            Vector3 Position{}, Normal{};
            Vector4 Tangent{};
            Vector2 UV{};
            float Weights[4]{}, Indices[4]{};
        };

        const Parameter &ItemAt(const Parameter &p, size_t i)
        {
            static const Parameter empty;
            return i < p.Children.size() ? p.Children[i] : empty;
        }

        Vector4 Color(const Parameter &p, Vector4 fallback = {1, 1, 1, 1})
        {
            if (p.Children.size() < 3)
                return fallback;
            auto read = [&](int i)
            {
                return std::clamp(static_cast<float>(p.Children[i].Number), 0.f, 1.f);
            };
            return {read(0), read(1), read(2), 1};
        }

        float Slider(const Parameter &p, size_t i)
        {
            return i < p.Children.size() ? std::clamp(static_cast<float>(p.Children[i].Number) - .5f, -1.f, 1.f) : 0.f;
        }

        void ApplyLayers(GpuTextureData &texture, CharacterDefinition &definition, const std::string &role, int slot,
                         std::stop_token token)
        {
            constexpr const char *names[]{"ct_clothesTop", "ct_clothesBot", "ct_bra",   "ct_shorts",
                                          "ct_gloves",     "ct_panst",      "ct_socks", "ct_shoes"};
            for (auto &overlay : definition.Overlays)
            {
                if (!overlay.Texture)
                    continue;
                if (!(role == "head" && (overlay.Type == 2 || overlay.Type == 4)) &&
                    !(role == "body" && (overlay.Type == 1 || overlay.Type == 3)) &&
                    !(role == "clothes" && slot >= 0 && slot < 8 && overlay.Name == names[slot]))
                    continue;
                CheckCancelled(token);
                try
                {
                    using Microsoft::WRL::ComPtr;
                    auto check = [](HRESULT hr)
                    {
                        if (FAILED(hr))
                            throw std::runtime_error("无法解码覆盖图");
                    };
                    ComPtr<IWICImagingFactory> factory;
                    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(&factory)));
                    ComPtr<IWICBitmapDecoder> decoder;
                    check(factory->CreateDecoderFromFilename(overlay.Texture->Path.c_str(), nullptr, GENERIC_READ,
                                                             WICDecodeMetadataCacheOnDemand, &decoder));
                    ComPtr<IWICBitmapFrameDecode> frame;
                    check(decoder->GetFrame(0, &frame));
                    UINT w = 0, h = 0;
                    check(frame->GetSize(&w, &h));
                    if (!w || !h || w > 8192 || h > 8192)
                        throw std::runtime_error("覆盖图尺寸无效");
                    ComPtr<IWICBitmapScaler> scaler;
                    check(factory->CreateBitmapScaler(&scaler));
                    check(
                        scaler->Initialize(frame.Get(), texture.Width, texture.Height, WICBitmapInterpolationModeFant));
                    ComPtr<IWICFormatConverter> converted;
                    check(factory->CreateFormatConverter(&converted));
                    check(converted->Initialize(scaler.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                                nullptr, 0, WICBitmapPaletteTypeCustom));
                    Bytes pixels(texture.Bytes.size());
                    check(converted->CopyPixels(nullptr, texture.Width * 4, static_cast<UINT>(pixels.size()),
                                                pixels.data()));
                    if (overlay.Replace && role == "clothes")
                        texture.Bytes = std::move(pixels);
                    else
                        for (size_t i = 0; i < pixels.size(); i += 4)
                        {
                            int a = pixels[i + 3];
                            for (size_t c = i; c < i + 3; ++c)
                                texture.Bytes[c] =
                                    static_cast<uint8_t>((texture.Bytes[c] * (255 - a) + pixels[c] * a + 127) / 255);
                        }
                }
                catch (const std::exception &e)
                {
                    definition.Diagnostics.push_back("覆盖图未应用 " + overlay.Name + " " + e.what());
                }
            }
        }

        struct Rig
        {
            std::vector<NativeSceneNode *> Bones;
            std::vector<Vector3> Rest;
            std::vector<int> Parent;

            // 最近的两段骨骼按距离加权，保持弯曲位置连续。
            void Bind(Vertex &v, bool head) const
            {
                if (head)
                {
                    v.Weights[0] = 1;
                    v.Indices[0] = 4;
                    return;
                }
                float a = 1e10f, b = a;
                for (size_t i = 0; i < Bones.size(); ++i)
                {
                    Vector3 from = Rest[i], to = from + Vector3{0, .5f, 0};
                    for (size_t j = i + 1; j < Parent.size(); ++j)
                        if (Parent[j] == static_cast<int>(i))
                        {
                            to = Rest[j];
                            break;
                        }
                    auto axis = to - from;
                    float t =
                        std::clamp(Dot(v.Position - from, axis) / std::max(.0001f, LengthSquared(axis)), 0.f, 1.f);
                    float dist = LengthSquared(v.Position - (from + axis * t)) + .04f;
                    if (dist < a)
                    {
                        b = a;
                        v.Indices[1] = v.Indices[0];
                        a = dist;
                        v.Indices[0] = float(i);
                    }
                    else if (dist < b)
                    {
                        b = dist;
                        v.Indices[1] = float(i);
                    }
                }
                v.Weights[0] = b * b / (a * a + b * b);
                v.Weights[1] = 1 - v.Weights[0];
            }
        };
    }

    PreparedCharacter NativeCharacterService::Independent(const CardRecord &card, CharacterDocument document,
                                                          CharacterPreviewVisibility visibility, Progress progress,
                                                          std::stop_token token)
    {
        if (!standaloneModel_)
        {
            auto manifest = Json::parse(ReadFile(builtin_ / "manifest.json", 4096, token));
            auto bytes = ReadFile(builtin_ / "character.hsm", 64 * 1024 * 1024, token);
            if (manifest.at("version") != 1 || manifest.at("files").at("character.hsm") != Sha256(bytes))
                throw std::runtime_error("内置资源校验失败，请重新解压完整程序包");
            auto model = std::make_shared<Json>(Json::from_msgpack(bytes));
            if (model->at("version") != 1 || model->at("shapes").size() != 95)
                throw std::runtime_error("模型版本不兼容");
            standaloneModel_ = model;
        }
        const auto &pack = *standaloneModel_;
        auto scene = std::make_shared<NativeCharacterScene>();
        auto d = std::make_shared<CharacterDefinition>();
        scene->Definition = d;
        d->Standalone = true;
        d->Sex = scene->Sex = document.Sex();
        d->Visibility = visibility;
        d->Name = scene->Name = card.Name;
        d->CardHash = document.SourceHash();
        d->MotionState = "idle";
        d->Selections.push_back({"motion.controller", {"builtin", "idle"}});
        d->Face = ParameterOf(document.Node("face"));
        d->Body = ParameterOf(document.Node("body"));
        d->Hair = ParameterOf(document.Node("hair"));
        d->Clothes = ParameterOf(document.Node("clothes"));
        d->Diagnostics = catalog_.Warnings();
        if (document.Extensions())
            ReadCharacterExtensions(document, *d, data_, game_, token, resources_);
        auto accessories = ParameterOf(document.Node("accessory"));
        auto points = Decode<Vector3>(pack.at("base"));
        auto &body = d->Body.Get("shapeValueBody");
        auto &face = d->Face.Get("shapeValueFace");
        if (progress)
            progress({350, 1000, "应用独立角色形变"});
        for (size_t i = 0; i < 94; ++i)
        {
            CheckCancelled(token);
            float weight = i < 2    ? float(i == static_cast<size_t>(d->Sex))
                           : i < 61 ? Slider(face, i - 2)
                                    : Slider(body, i - 61);
            if (i == 61 || i == 70)
                continue;
            if (i >= 62 && i <= 69 && !d->Sex)
                continue;
            if (i >= 63 && i <= 68)
                weight *= .25f;
            if (weight != 0)
                for (auto &edit : Decode<Delta>(pack.at("shapes").at(i)))
                    points.at(edit.Index) += edit.Offset * weight;
        }
        auto joint = [&](std::string name)
        {
            Vector3 pos{};
            auto &group = pack.at("joints").at(name);
            for (auto &idx : group)
                pos += points.at(idx.get<unsigned>());
            return pos / float(group.size());
        };
        auto center = joint("head");
        float floor = joint("ground").y;
        for (auto &v : points)
        {
            float head = std::clamp((v.y - 5.45f) * 1.8f, 0.f, 1.f);
            v += (v - center) * (.26f * Slider(body, 9) * head);
            v.y = (v.y - floor) * (1 + .25f * Slider(body, 0));
        }
        auto node = [&](std::string name, NativeSceneNode *parent)
        {
            auto item = std::make_unique<NativeSceneNode>(name, name);
            item->SetParent(parent);
            auto ptr = item.get();
            scene->Nodes.push_back(std::move(item));
            return ptr;
        };
        auto part = [&](std::string role, int slot, NativeSceneNode *root)
        {
            auto p = std::make_shared<NativeScenePart>();
            p->Definition = std::make_shared<CharacterPart>();
            p->Definition->Role = role;
            p->Definition->Slot = slot;
            p->Root = root;
            p->Definition->RuntimeName = root->Name;
            d->Parts.push_back(p->Definition);
            scene->Parts.push_back(p);
            return p;
        };
        Rig rig;
        auto skeleton = part("rig", 0, scene->Root.get());
        auto add = [&](std::string name, std::string group, int parent)
        {
            auto n = node(name, parent < 0 ? scene->Root.get() : rig.Bones.at(parent));
            auto pos = joint(group);
            n->Position(pos);
            scene->Bones[name] = n;
            skeleton->Nodes.push_back(n);
            skeleton->ByName[name] = n;
            rig.Bones.push_back(n);
            rig.Rest.push_back(pos);
            rig.Parent.push_back(parent);
        };
        add("cf_J_Hips", "pelvis", -1);
        add("cf_J_Spine01", "spine-3", 0);
        add("cf_J_Spine02", "spine-2", 1);
        add("cf_J_Neck", "neck", 2);
        add("cf_J_Head", "head", 3);
        for (std::string side : {"l-", "r-"})
        {
            auto suffix = side == "l-" ? "_L" : "_R";
            int idx = int(rig.Bones.size());
            add(std::string("cf_J_ArmUp00") + suffix, side + "shoulder", 2);
            add(std::string("cf_J_ArmLow01") + suffix, side + "elbow", idx);
            add(std::string("cf_J_Hand") + suffix, side + "hand", idx + 1);
            add(std::string("cf_J_LegUp00") + suffix, side + "upper-leg", 0);
            add(std::string("cf_J_LegLow01") + suffix, side + "knee", idx + 3);
            add(std::string("cf_J_Foot01") + suffix, side + "ankle", idx + 4);
        }
        add("N_hair_Root", "head", 4);
        add("N_Head", "head", 4);
        add("N_Face", "mouth", 4);
        add("N_Neck", "neck", 3);
        if (progress)
            progress({550, 1000, "装配网格、纹理和蒙皮"});
        auto &parts = pack.at("parts");
        std::string sex = d->Sex ? "female" : "male";
        std::vector<int> hidden(points.size(), -1);
        auto mesh = [&](std::string name, std::string role, int slot, Vector4 tint)
        {
            CheckCancelled(token);
            auto &source = parts.at(name);
            auto &raw = source.contains("texture") ? source.at("texture") : pack.at(sex);
            auto texture = std::make_shared<GpuTextureData>();
            texture->Name = name;
            texture->Width = texture->Height = source.contains("texture") ? 256 : 1024;
            texture->Format = 4;
            texture->Bytes = raw.get_binary();
            if (texture->Bytes.size() != size_t(texture->Width) * texture->Height * 4)
                throw std::runtime_error("内置贴图大小不符");
            ApplyLayers(*texture, *d, role, slot, token);
            std::vector<Vector3> fitted;
            if (source.contains("links"))
            {
                for (auto &link : Decode<Link>(source.at("links")))
                {
                    auto pos = link.Offset;
                    for (int i = 0; i < 3; ++i)
                        pos += points.at(link.Index[i]) * link.Weight[i];
                    fitted.push_back(pos);
                }
                if (role == "clothes")
                    for (auto &i : source.at("hide"))
                        hidden.at(i.get<size_t>()) = slot;
            }
            auto corners = Decode<Corner>(source.at("vertices"));
            auto indices = Decode<unsigned>(source.at("indices"));
            auto &coordinates = fitted.empty() ? points : fitted;
            std::vector<Vector3> normals(coordinates.size());
            std::vector<unsigned> triangles;
            std::map<int, std::vector<unsigned>> covered;
            for (size_t i = 0; i < indices.size(); i += 3)
            {
                auto a = corners.at(indices[i]).Index, b = corners.at(indices.at(i + 1)).Index,
                     c = corners.at(indices.at(i + 2)).Index;
                auto normal = Cross(coordinates.at(b) - coordinates.at(a), coordinates.at(c) - coordinates.at(a));
                normals[a] += normal;
                normals[b] += normal;
                normals[c] += normal;
                bool mask = role == "body" && hidden.at(a) >= 0 && hidden.at(b) >= 0 && hidden.at(c) >= 0;
                auto &out = mask ? covered[hidden[a]] : triangles;
                out.insert(out.end(), indices.begin() + i, indices.begin() + i + 3);
            }
            auto renderer = std::make_shared<NativeSceneRenderer>();
            renderer->Node = node(role == "head" ? "o_head" : name, scene->Root.get());
            renderer->Role = role;
            renderer->Slot = slot;
            auto group = part(role, slot, renderer->Node);
            group->Nodes.push_back(renderer->Node);
            renderer->Part = group->Definition;
            renderer->Part->Prefab = {"builtin", name};
            auto material = std::make_shared<GpuMaterialData>();
            material->Name = name;
            material->Colors["_Color"] = tint;
            renderer->Materials.push_back(material);
            renderer->Diffuse = texture;
            auto m = std::make_shared<GpuMeshData>();
            renderer->Mesh = m;
            m->Name = name;
            renderer->Source.Skinned = true;
            Parameter update;
            update.Name = "m_UpdateWhenOffscreen";
            update.Number = 1;
            renderer->Source.Settings.Children.push_back(update);
            renderer->Bones = rig.Bones;
            for (auto b : renderer->Bones)
                m->BindPoses.push_back(b->InverseWorldMatrix());
            m->Channels = {{0, 0, 0, 0, 3},  {1, 0, 12, 0, 3},  {2, 0, 24, 0, 4},
                           {4, 0, 40, 0, 2}, {12, 0, 48, 0, 4}, {13, 0, 64, 0, 4}};
            m->StreamOffsets = {0};
            m->StreamStrides = {sizeof(Vertex)};
            m->VertexCount = int(corners.size());
            m->VertexBytes.resize(sizeof(Vertex) * corners.size());
            size_t offset = 0;
            for (auto &c : corners)
            {
                Vertex v;
                v.Position = coordinates.at(c.Index);
                v.Normal = Unit(normals.at(c.Index), {0, 1, 0});
                auto tangent = Unit(Cross({0, 1, 0}, v.Normal), {1, 0, 0});
                v.Tangent = {tangent.x, tangent.y, tangent.z, 1};
                v.UV = c.UV;
                rig.Bind(v, role == "head" || role == "face" || role == "hair" || role == "accessory");
                std::memcpy(m->VertexBytes.data() + offset, &v, sizeof(v));
                offset += sizeof(v);
            }
            if (role == "head")
            {
                // 将形变映射到拆分过 UV 接缝的顶点，导出也保留这些通道。
                std::vector<std::vector<unsigned>> remap(points.size());
                for (unsigned i = 0; i < corners.size(); ++i)
                    remap.at(corners[i].Index).push_back(i);
                for (size_t i = 2; i < pack.at("shapes").size(); ++i)
                {
                    if (i >= 61 && i != 94)
                        continue;
                    GpuBlendFrame frame;
                    frame.Weight = 100;
                    for (auto &edit : Decode<Delta>(pack.at("shapes").at(i)))
                        for (auto idx : remap.at(edit.Index))
                        {
                            frame.Indices.push_back(idx);
                            frame.Positions.push_back(edit.Offset);
                        }
                    if (frame.Indices.empty())
                        continue;
                    frame.Normals.resize(frame.Indices.size());
                    frame.Tangents.resize(frame.Indices.size());
                    GpuBlendShape blend;
                    blend.Name = i == 94 ? "Blink" : "Face_" + std::to_string(i - 2);
                    blend.Frames.push_back(std::move(frame));
                    m->BlendShapes.push_back(std::move(blend));
                    renderer->BlendWeights.push_back(0);
                }
            }
            auto publish = [&](auto &r, const std::vector<unsigned> &faces)
            {
                auto &geometry = *r->Mesh;
                geometry.IndexSize = 4;
                geometry.IndexBytes.resize(faces.size() * 4);
                std::memcpy(geometry.IndexBytes.data(), faces.data(), geometry.IndexBytes.size());
                geometry.Submeshes = {{0, int(faces.size())}};
                geometry.Validate();
                scene->Renderers.push_back(r);
            };
            publish(renderer, triangles);
            for (auto &[layer, faces] : covered)
            {
                auto inner = std::make_shared<NativeSceneRenderer>(*renderer);
                inner->Mesh = std::make_shared<GpuMeshData>(*m);
                inner->Mesh->Name = "base_layer_" + std::to_string(layer);
                inner->Node = node(inner->Mesh->Name, scene->Root.get());
                inner->Slot = 1 + layer;
                group->Nodes.push_back(inner->Node);
                publish(inner, faces);
            }
        };
        // 包内素材优先。模型无法独立解析时，仅替代此槽，不回写原始引用。
        std::set<std::string> resolved;
        auto mod = [&](std::string role, int slot)
        {
            if (!document.Extensions())
                return false;
            auto field = role + ".parts[" + std::to_string(slot) + "].id";
            if (!document.Contains(field))
                return false;
            auto reference = CharacterAssetReferences::Find(document, field);
            if (!reference)
                return false;
            auto previous = scene->Renderers.size();
            try
            {
                auto entry = catalog_.Resolve(*reference);
                auto path = catalog_.Bundle(entry.Bundle, entry.Archive);
                NativeGpuAssetReader reader(path, catalog_.Database().get(), blockCache_, token);
                auto prefab = reader.Prefab(
                    d->Sex == 0 && !entry.MaleAsset.empty() && entry.MaleAsset != "0" ? entry.MaleAsset : entry.Asset);
                std::map<int64_t, const GpuNodeData *> nodes;
                for (auto &source : prefab.Nodes)
                    nodes.emplace(source.Id, &source);
                auto parent = scene->Root.get();
                if (role == "accessory")
                {
                    auto key = ItemAt(accessories.Get("parts"), slot).String("parentKey");
                    parent = scene->Bones.contains(key) ? scene->Bones.at(key) : scene->Bones.at("N_Head");
                }
                for (auto &r : prefab.Renderers)
                {
                    CheckCancelled(token);
                    if (!r.Enabled || r.Mesh.FileId || !r.Mesh.PathId)
                        continue;
                    auto source = nodes.at(r.NodeId);
                    bool active = true;
                    size_t depth = 0;
                    for (auto p = source; p && depth++ < 128;
                         p = nodes.contains(p->ParentId) ? nodes.at(p->ParentId) : nullptr)
                        active &= p->Active;
                    if (!active || depth >= 128)
                        continue;
                    auto m = std::make_shared<GpuMeshData>(reader.Mesh(r.Mesh.PathId));
                    m->Validate();
                    if (!m->VertexCount || m->IndexBytes.empty())
                        continue;
                    auto renderer = std::make_shared<NativeSceneRenderer>();
                    renderer->Mesh = m;
                    renderer->Source = r;
                    renderer->Role = role;
                    renderer->Slot = slot;
                    if (r.Skinned && !m->BindPoses.empty())
                    {
                        for (auto &b : r.Bones)
                        {
                            if (!nodes.contains(b.PathId) || !scene->Bones.contains(nodes.at(b.PathId)->Name))
                                throw std::runtime_error("缺少匹配骨骼");
                            renderer->Bones.push_back(scene->Bones.at(nodes.at(b.PathId)->Name));
                        }
                        if (renderer->Bones.size() != m->BindPoses.size())
                            throw std::runtime_error("蒙皮绑定数不一致");
                        Parameter update;
                        update.Name = "m_UpdateWhenOffscreen";
                        update.Number = 1;
                        renderer->Source.Settings.Children.insert(renderer->Source.Settings.Children.begin(), update);
                    }
                    auto tex = std::make_shared<GpuTextureData>();
                    tex->Width = tex->Height = 1;
                    tex->Name = source->Name;
                    tex->Format = 4;
                    tex->Bytes = {255, 255, 255, 255};
                    auto mat = std::make_shared<GpuMaterialData>();
                    if (!r.Materials.empty() && r.Materials.front().PathId && !r.Materials.front().FileId)
                    {
                        *mat = reader.Material(r.Materials.front().PathId);
                        if (auto it = mat->Textures.find("_MainTex");
                            it != mat->Textures.end() && it->second.Texture.PathId)
                        {
                            auto ptr = it->second.Texture;
                            if (ptr.FileId)
                                throw std::runtime_error("需要外部材质贴图");
                            *tex = reader.Texture(ptr.PathId);
                            if (tex->Format != 4 || tex->Width <= 0 || tex->Height <= 0 || tex->Width > 8192 ||
                                tex->Height > 8192 || tex->Bytes.size() < size_t(tex->Width) * tex->Height * 4)
                                throw std::runtime_error("贴图需要格式转换");
                            tex->MipCount = 1;
                            tex->Bytes.resize(size_t(tex->Width) * tex->Height * 4);
                        }
                    }
                    mat->Colors.try_emplace("_Color", Vector4{1, 1, 1, 1});
                    ApplyLayers(*tex, *d, role, slot, token);
                    renderer->Diffuse = tex;
                    renderer->Materials.push_back(mat);
                    renderer->Node = node(source->Name, parent);
                    renderer->Node->LocalPosition(source->Position);
                    renderer->Node->LocalRotation(source->Rotation);
                    renderer->Node->LocalScale(source->Scale);
                    renderer->Part = part(role, slot, renderer->Node)->Definition;
                    renderer->Part->Prefab = {path, entry.Asset};
                    renderer->BlendWeights = r.BlendWeights;
                    scene->Renderers.push_back(renderer);
                }
                if (previous == scene->Renderers.size())
                    throw std::runtime_error("未找到可显示的网格");
                resolved.insert(reference->Property);
                return true;
            }
            catch (Cancelled const &)
            {
                throw;
            }
            catch (std::exception const &error)
            {
                scene->Renderers.resize(previous);
                d->Diagnostics.push_back(field + " 采用内置替代：" + error.what());
                return false;
            }
        };
        auto &hair = ItemAt(d->Hair.Get("parts"), 0);
        auto &shoes = ItemAt(d->Clothes.Get("parts"), 7);
        auto white = Vector4{1, 1, 1, 1};
        for (int slot = 0; slot < 7; ++slot)
        {
            auto &garment = ItemAt(d->Clothes.Get("parts"), slot);
            if (mod("clothes", slot) || slot > 1 || !garment.Int("id", 1))
                continue;
            auto variant = garment.Int("id") == 2 ? "2" : (d->Sex ? "1" : "3");
            mesh(sex + "_casualsuit0" + variant + "_" + std::to_string(slot), "clothes", slot,
                 Color(ItemAt(garment.Get("colorInfo"), 0).Get("baseColor")));
        }
        if (!mod("clothes", 7) && shoes.Int("id", 1) != 0)
            mesh("shoes04", "clothes", 7, Color(ItemAt(shoes.Get("colorInfo"), 0).Get("baseColor")));
        auto skin = Color(d->Body.Get("skinColor"));
        mesh("body", "body", 0, skin);
        mesh("head", "head", 0, skin);
        mesh("low-poly", "face", 0, Color(ItemAt(d->Face.Get("pupil"), 0).Get("pupilColor")));
        mesh("eyebrow001", "face", 1, Color(d->Face.Get("eyebrowColor")));
        mesh("eyelashes01", "face", 2, white);
        static const char *styles[] = {"short01", "bob02", "long01", "ponytail01"};
        auto style = hair.Int("id");
        if (!mod("hair", 0))
            mesh(styles[style >= 0 && style < 4 ? style : d->Sex], "hair", 0, Color(hair.Get("baseColor")));
        for (int i = 1; i < 4; ++i)
            mod("hair", i);
        bool hat = false;
        for (int i = 0; i < 20; ++i)
        {
            auto &a = ItemAt(accessories.Get("parts"), i);
            if (a.Int("type") > 350 && !mod("accessory", i) && !hat)
            {
                mesh("fedora01", "accessory", i, Color(ItemAt(a.Get("colorInfo"), 0).Get("color")));
                hat = true;
            }
        }
        for (auto &ref : CharacterAssetReferences::All(document))
            if (!resolved.contains(ref.Property))
                d->Diagnostics.push_back("未还原外部素材：" + ref.Property + " · " + ref.Guid);
        for (const auto &change : d->BoneModifiers)
        {
            auto match = scene->Bones.find(change.Name);
            if (match == scene->Bones.end())
            {
                d->Diagnostics.push_back("独立骨架没有对应骨骼 " + change.Name);
                continue;
            }
            auto bone = match->second;
            bone->LocalScale(change.Scale);
            bone->LocalPosition(bone->LocalPosition() * change.Length + change.Position);
            bone->LocalRotation(EulerRotation(change.Rotation));
        }
        scene->Diagnostics = d->Diagnostics;
        ApplyCharacterVisibility(*scene);
        auto store = std::make_shared<NativeGpuAssetStore>(std::vector<fs::path>{}, game_, catalog_.Database(), token,
                                                           blockCache_);
        return {scene, store, std::move(document)};
    }
}
