#include "Character/CharacterPreparation.h"
#include "Character/CharacterExtensions.h"
#include "Character/IndependentRig.h"
#include "Character/IndependentAppearance.h"
#include "Character/IndependentAssets.h"
#include "Character/IndependentDress.h"
#include "Character/IndependentMorph.h"
#include "Character/IndependentTexture.h"
#include "Character/IndependentWearable.h"
#include "Character/IndependentFitting.h"
#include "ThirdParty/Miniz/miniz_tinfl.h"
#include "Animation/SimulationMath.h"
#include "Animation/Animation.h"
#include <array>
#include <cstring>
#include <map>
#include <set>

namespace hs2
{
    using namespace sim;
    using namespace independent;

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

        float FaceWeight(const Parameter &face, size_t index, bool female)
        {
            float value = Slider(face, index) * (index >= 32 ? .38f : index >= 19 ? .52f : .48f);
            // 两套形变的零位和方向并不完全一致。多个滑块共用同一局部形变时限制叠加幅度。
            switch (index)
            {
            case 2:
                return value * .65f;
            case 5:
                return value * .75f - (female ? .20f : 0.f);
            case 6:
                return -value * .5f;
            case 9:
            case 11:
                return -value * .44f - (female ? .13f : 0.f);
            case 19:
                return value * .9f;
            case 22:
                return value + (female ? .72f : .34f);
            case 23:
                return value + (female ? .22f : .08f);
            case 27:
                return value * .55f;
            case 33:
                return value - (female ? .45f : 0.f);
            case 35:
                return value - (female ? .35f : 0.f);
            case 53:
                return value + (female ? .36f : .24f);
            case 48:
            case 49:
            case 50:
                return value * .8f - (female ? .32f : .10f);
            default:
                return value;
            }
        }

        Vector3 OffsetScale(const Json &source, const std::vector<Vector3> &points)
        {
            auto axis = [&](size_t i, float Vector3::*coordinate)
            {
                auto &row = source.at("scale").at(i);
                float a = points.at(row.at(0).get<size_t>()).*coordinate;
                float b = points.at(row.at(1).get<size_t>()).*coordinate;
                return std::clamp(std::abs(b - a) / row.at(2).get<float>(), .5f, 1.5f);
            };
            return {axis(0, &Vector3::x), axis(1, &Vector3::y), axis(2, &Vector3::z)};
        }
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
            if (bytes.size() < 9 || std::memcmp(bytes.data(), "HSM2", 4))
                throw std::runtime_error("请使用与程序配套的内置模型包");
            uint32_t length = 0;
            std::memcpy(&length, bytes.data() + 4, sizeof(length));
            if (!length || length > 64 * 1024 * 1024)
                throw std::runtime_error("内置模型包长度无效");
            Bytes decoded(length);
            if (tinfl_decompress_mem_to_mem(decoded.data(), length, bytes.data() + 8, bytes.size() - 8, 0) != length)
                throw std::runtime_error("内置模型包解压失败");
            CheckCancelled(token);
            auto model = std::make_shared<Json>(Json::from_msgpack(decoded));
            if (model->at("version") != 2 || model->at("shapes").size() != 95)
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
        CharacterExtensionState extensions;
        std::map<std::string, ModReference> references;
        if (document.Extensions())
        {
            try
            {
                extensions = ReadCharacterExtensions(document, *d, data_, game_, token, resources_);
                for (auto &ref : CharacterAssetReferences::All(document))
                    references.emplace(ref.Property, ref);
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &e)
            {
                d->Diagnostics.push_back(std::string("部分扩展无法读取，已保留原始数据。") + e.what());
            }
        }
        std::set<std::string> handled;
        FaceMaps maps;
        for (auto &[property, reference] : references)
        {
            if (!FaceMaps::Supports(reference.Category))
                continue;
            CheckCancelled(token);
            try
            {
                auto entry = catalog_.Resolve(reference);
                auto name = entry.Get("AddTex");
                if (name.empty() || name == "0")
                    name = entry.Get("MainTex");
                auto path = catalog_.Bundle(entry.Bundle, entry.Archive);
                NativeGpuAssetReader reader(path, catalog_.Database().get(), blockCache_, token);
                if (auto texture = NamedTexture(reader, name))
                {
                    maps.Store(property, std::move(*texture));
                    handled.insert(property);
                }
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &)
            {
                // 由最后的引用清单统一报告未能应用的素材。
                CheckCancelled(token);
            }
        }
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
                           : i < 61 ? FaceWeight(face, i - 2, d->Sex != 0)
                                    : Slider(body, i - 61);
            if (i == 61 || i == 70)
                continue;
            if (i >= 62 && i <= 69 && !d->Sex)
                continue;
            if (i >= 63 && i <= 68)
                weight *= .25f;
            if (i >= 71)
                weight *= .53f;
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
        float neck = joint("neck").y;
        float headSize = .26f * Slider(body, 9);
        // 身高从足底向上累积到颈根，避免高个角色的脸、眼球和发饰随身高一起拉长。
        for (auto &v : points)
        {
            float head = std::clamp((v.y - neck + .40f) * 1.7f, 0.f, 1.f);
            v += (v - center) * (headSize * head);
            v.y += (std::min(v.y, neck) - floor) * .24f * Slider(body, 0) - floor;
        }
        auto yHip = joint("pelvis").y, yShoulder = joint("l-shoulder").y;
        auto yEye = joint("l-eye").y;
        auto band = [](float x, float width)
        {
            float t = std::max(0.f, 1 - std::abs(x) / width);
            return t * t * (3 - 2 * t);
        };
        for (auto &v : points)
        {
            float torso = std::clamp(2.35f - std::abs(v.x), 0.f, 1.f);
            float hip = band(v.y - yHip, 3.85f);
            float waist = band(v.y - yHip - 1.84f, 1.8f);
            float upper = band(v.y - yShoulder, 1.65f);
            float leg = band(v.y - yHip + 2.2f, 4.5f);
            float faceRegion = band(v.y - yEye, 1.45f);
            float chin = band(v.y - yEye + .53f, .50f);
            if (d->Sex)
            {
                v.x *= 1 - .043f * hip - .067f * waist * torso - .06f * upper + .095f * faceRegion - .06f * chin;
                v.z -= .092f * hip + .102f * leg + .081f * waist * torso + .095f * upper;
                v.z += .035f * faceRegion;
            }
        }
        Regions regions{joint("head"),       joint("l-eye"),  joint("neck"),
                        joint("l-shoulder"), joint("pelvis"), joint("l-knee")};
        std::set<std::string> adapted;
        for (auto &change : d->BoneModifiers)
        {
            CheckCancelled(token);
            if (regions.Apply(change, points))
                adapted.insert(change.Name);
        }
        if (!adapted.empty())
            d->Diagnostics.push_back("已按内置模型的对应部位适配 " + std::to_string(adapted.size()) +
                                     " 项局部骨骼调整");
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
        rig.Weights = Decode<Skin>(pack.at("weights"));
        if (rig.Weights.size() != points.size())
            throw std::runtime_error("内置蒙皮权重数量无效");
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
        bool builtinBottom = false, longPants = false;
        auto mesh = [&](std::string name, std::string role, int slot, Vector4 tint)
        {
            CheckCancelled(token);
            auto &source = parts.at(name);
            auto &raw = pack.at("textures").at(source.value("texture", sex)).get_binary();
            auto texture = std::make_shared<GpuTextureData>();
            texture->Name = name;
            texture->Width = texture->Height = int(std::sqrt(double(raw.size()) / 4));
            texture->Format = 4;
            texture->Bytes = raw;
            if (texture->Bytes.size() != size_t(texture->Width) * texture->Height * 4 || !texture->Width)
                throw std::runtime_error("内置贴图大小不符");
            if (name == "high-poly")
                maps.Eyes(*texture, d->Face);
            else if (role == "head")
                maps.Skin(*texture, d->Face);
            else if (role == "body" && pack.at("textures").contains("lining"))
                PaintLining(*texture, *scene, pack.at("textures").at("lining").get_binary());
            else if (role == "face")
                maps.BrowsAndLashes(*texture, slot == 1);
            ApplyLayers(*texture, *d, role, slot, token);
            std::vector<Vector3> fitted;
            std::vector<Link> links;
            if (source.contains("links"))
            {
                links = Decode<Link>(source.at("links"));
                auto scale = OffsetScale(source, points);
                auto &brow = d->Face.Get("eyebrowLayout");
                for (auto &link : links)
                {
                    auto pos = Product(link.Offset, scale);
                    for (int i = 0; i < 3; ++i)
                        pos += points.at(link.Index[i]) * link.Weight[i];
                    if (role == "face" && slot == 1)
                    {
                        float side = pos.x > 0 ? 1.f : -1.f;
                        float local = std::abs(pos.x) - .30f;
                        pos.x += side * (.12f * Slider(brow, 0) + local * .55f * Slider(brow, 2));
                        pos.y +=
                            .091f + .075f * Slider(brow, 1) + local * .4f * (d->Face.Float("eyebrowTilt", .5f) - .5f);
                        pos.z += d->Sex ? .011f : .027f;
                    }
                    if (role == "clothes" && slot == 7 && longPants)
                    {
                        // 高鞋帮缩入长裤，防止鞋帮的袜口穿出裤筒。
                        auto ankle = rig.Rest[pos.x > 0 ? 10 : 16];
                        float shrink = .52f * std::clamp((pos.y - ankle.y) * 1.7f, 0.f, 1.f);
                        pos.x = std::lerp(pos.x, ankle.x, shrink);
                        pos.z = std::lerp(pos.z, ankle.z, shrink);
                    }
                    fitted.push_back(pos);
                }
                if (role == "clothes")
                    for (auto &i : source.at("hide"))
                        hidden.at(i.get<size_t>()) = slot;
            }
            auto corners = Decode<Corner>(source.at("vertices"));
            auto indices = Decode<unsigned>(source.at("indices"));
            if (role == "body")
                FitClothes(rig, *scene, points, corners, indices, hidden, token);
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
            if (role == "clothes")
                group->Definition->Parameters = ItemAt(d->Clothes.Get("parts"), slot);
            auto material = std::make_shared<GpuMaterialData>();
            material->Name = name;
            material->Colors["_Color"] = tint;
            renderer->Materials.push_back(material);
            renderer->Diffuse = texture;
            auto m = std::make_shared<GpuMeshData>();
            renderer->Mesh = m;
            m->Name = name;
            std::vector<Vertex> vertices;
            vertices.reserve(corners.size());
            for (auto &c : corners)
            {
                auto &v = vertices.emplace_back();
                v.Position = coordinates.at(c.Index);
                v.Normal = Unit(normals.at(c.Index), {0, 1, 0});
                auto tangent = Unit(Cross({0, 1, 0}, v.Normal), {1, 0, 0});
                v.Tangent = {tangent.x, tangent.y, tangent.z, 1};
                v.UV = c.UV;
                if (role == "face" || role == "hair" || role == "accessory")
                    v.Attach(Rig::Head);
                else
                    rig.Bind(v, c.Index, links);
                if (role == "clothes" && slot == 1 && v.Position.y < 2.f)
                    longPants = true;
            }
            rig.SetMesh(*renderer, vertices);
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
            else if (role == "face" && slot == 2 && !links.empty())
            {
                // 睫毛的代理网格与眼皮共享基础顶点，眨眼时按代理权重跟随。
                std::vector<Vector3> offsets(points.size());
                for (auto &edit : Decode<Delta>(pack.at("shapes").at(94)))
                    offsets.at(edit.Index) = edit.Offset;
                GpuBlendFrame frame;
                frame.Weight = 100;
                for (unsigned i = 0; i < corners.size(); ++i)
                {
                    auto &link = links.at(corners[i].Index);
                    Vector3 offset{};
                    for (int j = 0; j < 3; ++j)
                        offset += offsets.at(link.Index[j]) * link.Weight[j];
                    if (LengthSquared(offset) < 1.e-12f)
                        continue;
                    frame.Indices.push_back(i);
                    frame.Positions.push_back(offset);
                }
                if (!frame.Indices.empty())
                {
                    frame.Normals.resize(frame.Indices.size());
                    frame.Tangents.resize(frame.Indices.size());
                    GpuBlendShape blink;
                    blink.Name = "Blink";
                    blink.Frames.push_back(std::move(frame));
                    m->BlendShapes.push_back(std::move(blink));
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
        std::array<int, 8> coveredBy{};
        coveredBy.fill(-1);
        auto referenceFor = [&](const std::string &field) -> const ModReference *
        {
            if (!references.empty() && document.Contains(field))
                if (auto binding = CharacterAssetReferences::Describe(document, field))
                    if (auto it = references.find(binding->Property); it != references.end())
                        return &it->second;
            return nullptr;
        };
        auto mod = [&](std::string role, int slot, const ExtraCharacterAccessory *extra = nullptr)
        {
            if (references.empty())
                return false;
            auto field = role + ".parts[" + std::to_string(slot) + "].id";
            auto ref = extra ? (extra->Reference ? &*extra->Reference : nullptr) : referenceFor(field);
            if (!ref)
                return false;
            auto &reference = *ref;
            handled.insert(reference.Property);
            auto previous = scene->Renderers.size();
            auto previousParts = scene->Parts.size(), previousNodes = scene->Nodes.size();
            try
            {
                auto entry = catalog_.Resolve(reference);
                auto path = catalog_.Bundle(entry.Bundle, entry.Archive);
                NativeGpuAssetReader reader(path, catalog_.Database().get(), blockCache_, token);
                auto prefab = reader.Prefab(
                    d->Sex == 0 && !entry.MaleAsset.empty() && entry.MaleAsset != "0" ? entry.MaleAsset : entry.Asset);
                auto &parameters = extra ? extra->Parameters
                                         : ItemAt((role == "hair"      ? d->Hair
                                                   : role == "clothes" ? d->Clothes
                                                                       : accessories)
                                                      .Get("parts"),
                                                  slot);
                Wearable wearable(prefab, rig, role, slot, parameters, body);
                const int type = role == "hair" ? 3 : role == "clothes" ? 1 : 2;
                std::map<int64_t, Surface> surfaces;
                bool suppressed = false;
                for (auto &r : prefab.Renderers)
                {
                    CheckCancelled(token);
                    auto source = wearable.Visible(r);
                    if (!source)
                        continue;
                    bool visible = true, receive = true;
                    int casting = 1;
                    for (auto &edit : d->MaterialEdits)
                        if (edit.Kind == "renderer" && edit.ObjectType == type && edit.Slot == slot &&
                            edit.Name == source->Name)
                        {
                            if (edit.Property == "shadowCasting")
                                casting = int(edit.Number);
                            else if (edit.Property == "receiveShadows")
                                receive = edit.Number != 0;
                            else if (edit.Property.empty())
                                visible = edit.Number != 0;
                        }
                    if (!visible)
                    {
                        suppressed = true;
                        continue;
                    }
                    auto m = std::make_shared<GpuMeshData>(reader.Mesh(r.Mesh.PathId));
                    m->Validate();
                    if (!m->VertexCount || m->IndexBytes.empty())
                        continue;
                    auto base = std::make_shared<NativeSceneRenderer>();
                    base->Mesh = m;
                    base->Source = r;
                    base->ShadowCasting = casting;
                    base->ReceiveShadows = receive;
                    base->Role = role;
                    base->Slot = slot;
                    wearable.Fit(*base);
                    base->Node = node(source->Name, scene->Root.get());
                    auto group = part(role, slot, base->Node);
                    group->Nodes.push_back(base->Node);
                    base->Part = group->Definition;
                    base->Part->Prefab = {path, entry.Asset};
                    base->Part->Parameters = parameters;
                    if (role == "clothes")
                        base->Part->CoveredBySlot = coveredBy.at(slot);
                    // 支持同一个网格的多个材质，保留每段索引和对应贴图。
                    auto count = std::min(m->Submeshes.size(), std::max<size_t>(1, r.Materials.size()));
                    for (size_t j = 0; j < count; ++j)
                    {
                        auto renderer = base;
                        if (count > 1)
                        {
                            renderer = std::make_shared<NativeSceneRenderer>(*base);
                            renderer->Mesh = std::make_shared<GpuMeshData>(*m);
                            auto end = j + 1 == count ? m->Submeshes.size() : j + 1;
                            renderer->Mesh->Submeshes.assign(m->Submeshes.begin() + j, m->Submeshes.begin() + end);
                        }
                        auto ptr = r.Materials.empty() ? GpuAssetPointer{} : r.Materials[j];
                        auto [surface, inserted] = surfaces.try_emplace(ptr.PathId);
                        if (inserted)
                            surface->second = LoadSurface(reader, ptr, entry, *d, parameters, role, slot, token);
                        renderer->Diffuse = surface->second.Texture;
                        renderer->NormalMap = surface->second.Normal;
                        renderer->SurfaceMap = surface->second.Properties;
                        renderer->Materials.push_back(surface->second.Material);
                        scene->Renderers.push_back(renderer);
                    }
                }
                if (previous == scene->Renderers.size() && suppressed)
                    return true;
                if (previous == scene->Renderers.size())
                    throw std::runtime_error("未找到可显示的网格");
                if (role == "clothes")
                {
                    if ((slot == 0 || slot == 2) && entry.Get("Coordinate") == "1")
                        coveredBy[slot + 1] = slot;
                    if (slot == 0 && entry.Get("NotBra") == "1")
                        coveredBy[2] = slot;
                }
                return true;
            }
            catch (Cancelled const &)
            {
                throw;
            }
            catch (std::exception const &error)
            {
                scene->Renderers.resize(previous);
                scene->Parts.resize(previousParts);
                d->Parts.resize(previousParts);
                scene->Nodes.resize(previousNodes);
                CheckCancelled(token);
                bool missing = std::string_view(error.what()).starts_with("Missing MOD asset:");
                d->Diagnostics.push_back(
                    field + (missing ? " 缺少 MOD · " + reference.Guid : " 未能加载 · " + std::string(error.what())));
                return false;
            }
        };
        auto &hair = ItemAt(d->Hair.Get("parts"), 0);
        auto &shoes = ItemAt(d->Clothes.Get("parts"), 7);
        auto white = Vector4{1, 1, 1, 1};
        // 解析器可以把外部服饰写成局部编号 0。只有既无外部引用、又无编号的槽位才表示空。
        auto assigned = [&](int slot)
        {
            return ItemAt(d->Clothes.Get("parts"), slot).Int("id", 1) != 0 ||
                   referenceFor("clothes.parts[" + std::to_string(slot) + "].id") != nullptr;
        };
        std::vector<int> legwear;
        for (int slot = 0; slot < 7; ++slot)
        {
            auto &garment = ItemAt(d->Clothes.Get("parts"), slot);
            if (mod("clothes", slot) || !assigned(slot) || coveredBy.at(slot) >= 0)
                continue;
            auto id = garment.Int("id");
            if ((slot == 5 && id == Tights) || (slot == 3 && id == StrapShorts))
                legwear.push_back(slot);
            else if (slot > 1 && !referenceFor("clothes.parts[" + std::to_string(slot) + "].id"))
                d->Diagnostics.push_back("服饰槽 " + std::to_string(slot + 1) + " 的编号 " + std::to_string(id) +
                                         " 没有对应的内置模型，已保留原卡引用");
            if (slot > 1)
                continue;
            bool missing = referenceFor("clothes.parts[" + std::to_string(slot) + "].id") != nullptr;
            if (slot == 0 && d->Sex && ((!missing && id == MandarinDress) || (missing && !assigned(1))))
            {
                auto dress = std::make_shared<NativeSceneRenderer>();
                dress->Role = "clothes";
                dress->Node = node("mandarin", scene->Root.get());
                auto group = part("clothes", 0, dress->Node);
                group->Nodes.push_back(dress->Node);
                dress->Part = group->Definition;
                dress->Part->Prefab = {"builtin", "mandarin"};
                dress->Part->Parameters = garment;
                BuildDress(*dress, rig, garment, pack.at("textures").at("brocade").get_binary());
                scene->Renderers.push_back(dress);
                coveredBy[1] = 0;
                d->Diagnostics.push_back(missing ? "连衣裙素材缺失，使用内置立领裙预览"
                                                 : "立领绣花裙采用独立版型和纹样");
                continue;
            }
            auto &variants = d->Sex ? independent::Female : independent::Male;
            bool builtin = !missing && id > 0 && id <= std::size(variants);
            auto &variant = variants[builtin ? id - 1 : 2];
            if (!builtin)
                d->Diagnostics.push_back(std::string(slot ? "下装" : "上衣") + "使用内置" + variant.Name + "版型预览");
            mesh(variant.Mesh + ("_" + std::to_string(slot)), "clothes", slot,
                 Color(ItemAt(garment.Get("colorInfo"), 0).Get("baseColor")));
            if (slot == 1)
                builtinBottom = true;
        }
        if (!mod("clothes", 7) && assigned(7))
            mesh(independent::Shoes[shoes.Int("id") == 2].Mesh, "clothes", 7,
                 Color(ItemAt(shoes.Get("colorInfo"), 0).Get("baseColor")));
        auto skin = Color(d->Body.Get("skinColor"));
        mesh("body", "body", 0, skin);
        for (int slot : legwear)
        {
            auto &info = ItemAt(d->Clothes.Get("parts"), slot);
            auto model = std::find_if(scene->Renderers.begin(), scene->Renderers.end(),
                                      [](const auto &r)
                                      {
                                          return r->Role == "body" && !r->Slot;
                                      });
            if (model == scene->Renderers.end())
                continue;
            auto garment = std::make_shared<NativeSceneRenderer>();
            auto name = slot == 3 ? "strap_shorts" : "tights";
            garment->Node = node(name, scene->Root.get());
            garment->Role = "clothes";
            garment->Slot = slot;
            auto group = part(garment->Role, slot, garment->Node);
            group->Nodes.push_back(garment->Node);
            garment->Part = group->Definition;
            garment->Part->Prefab = {"builtin", name};
            garment->Part->Parameters = info;
            // 内置半身裙和短裤覆盖打底裤，长裤还要覆盖连裤袜。外部开衩下装保留露出的内层。
            if (longPants || (slot == 3 && builtinBottom))
                garment->Part->CoveredBySlot = 1;
            auto lowerBody = Decode<unsigned>(parts.at("body").at("indices"));
            BuildLegwear(*garment, rig, **model, info, skin, lowerBody);
            if (garment->Diffuse)
                scene->Renderers.push_back(garment);
        }
        mesh("head", "head", 0, skin);
        // 贴体衣物已沿用原始下肢索引，此时才可细分，避免把体表三角形错配到服装上。
        for (auto &r : scene->Renderers)
            if (r->Part->Prefab.Bundle == "builtin" && (r->Role == "body" || r->Role == "head" ||
                                                        r->Mesh->Name == "tights" || r->Mesh->Name == "strap_shorts"))
                RefineSkin(*r->Mesh, token);
        mesh("high-poly", "face", 0, white);
        auto brow = d->Face.Int("eyebrowId"), lash = d->Face.Int("eyelashesId");
        mesh(Brow(brow >= 0 && brow < Brows ? int(brow) : 0), "face", 1, Color(d->Face.Get("eyebrowColor")));
        mesh(Lash(lash >= 0 && lash < Lashes ? int(lash) : 0), "face", 2, Color(d->Face.Get("eyelashesColor")));
        auto style = hair.Int("id");
        if (!mod("hair", 0))
        {
            bool builtin = !referenceFor("hair.parts[0].id") && style >= 0 && style < std::size(independent::Hair);
            auto &variant = independent::Hair[builtin ? style : (d->Sex ? 2 : 5)];
            if (!builtin)
                d->Diagnostics.push_back(std::string("发型使用内置") + variant.Name + "预览");
            mesh(variant.Mesh, "hair", 0, Color(hair.Get("baseColor"), {.22f, .17f, .15f, 1}));
        }
        for (int i = 1; i < 4; ++i)
            mod("hair", i);
        bool hat = false;
        auto accessory = [&](int i, const Parameter &a, const ExtraCharacterAccessory *extra = nullptr)
        {
            if (a.Int("type") <= 350 || mod("accessory", i, extra))
                return;
            auto key = "outfit.accessory" + std::to_string(i) + ".ChaFileAccessory.PartsInfo.id";
            if (handled.contains(key) || (extra && extra->Reference))
                return;
            if (!hat && a.Int("type") == 351 && a.Int("id") == 1)
            {
                mesh("fedora01", "accessory", i, Color(ItemAt(a.Get("colorInfo"), 0).Get("color")));
                scene->Parts.back()->Definition->Parameters = a;
                hat = true;
            }
            else if (a.Int("type") == 361 && a.Int("id") == Bangle)
            {
                auto r = std::make_shared<NativeSceneRenderer>();
                r->Role = "accessory";
                r->Slot = i;
                r->Node = node("bangle", scene->Root.get());
                auto group = part(r->Role, i, r->Node);
                group->Nodes.push_back(r->Node);
                r->Part = group->Definition;
                r->Part->Prefab = {"builtin", "bangle"};
                r->Part->Parameters = a;
                BuildBangle(*r, rig, a);
                scene->Renderers.push_back(r);
            }
            else
                d->Diagnostics.push_back("配饰 " + std::to_string(i + 1) + " 没有匹配模型，已保留原卡引用");
        };
        for (int i = 0; i < 20; ++i)
            accessory(i, ItemAt(accessories.Get("parts"), i));
        for (auto &extra : extensions.Accessories)
            accessory(extra.Slot, extra.Parameters, &extra);
        for (auto &[property, ref] : references)
            if (!handled.contains(property))
                d->Diagnostics.push_back("未还原外部素材：" + ref.Property + " · " + ref.Guid);
        for (const auto &change : d->BoneModifiers)
        {
            if (adapted.contains(change.Name))
                continue;
            auto match = scene->Bones.find(change.Name);
            if (match == scene->Bones.end())
            {
                d->Diagnostics.push_back("独立骨架没有对应骨骼 " + change.Name);
                continue;
            }
            auto bone = match->second;
            auto limit = [](float f)
            {
                return std::clamp(f, .35f, 2.5f);
            };
            bone->LocalScale({limit(change.Scale.x), limit(change.Scale.y), limit(change.Scale.z)});
            auto offset = change.Position;
            if (LengthSquared(offset) > 4.f)
                offset = Unit(offset) * 2.f;
            bone->LocalPosition(bone->LocalPosition() * limit(change.Length) + offset);
            bone->LocalRotation(EulerRotation(change.Rotation));
        }
        scene->Diagnostics = d->Diagnostics;
        ApplyCharacterVisibility(*scene);
        auto store = std::make_shared<NativeGpuAssetStore>(std::vector<fs::path>{}, fs::path{}, catalog_.Database(),
                                                           token, blockCache_);
        store->ReleaseLoadingCache();
        if (progress)
            progress({1000, 1000, "独立人物场景已就绪"});
        return {scene, store, std::move(document)};
    }
}
