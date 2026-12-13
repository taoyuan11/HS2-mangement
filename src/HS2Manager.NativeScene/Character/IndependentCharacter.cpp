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
#include "Character/IndependentHair.h"
#include "Character/IndependentCostume.h"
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
        AppearanceMaps maps;
        for (auto &[property, reference] : references)
        {
            if (!AppearanceMaps::Supports(reference.Category))
                continue;
            CheckCancelled(token);
            try
            {
                auto entry = catalog_.Resolve(reference);
                auto name = entry.Get(reference.Category == 232 ? "NormalMapTex" : "AddTex");
                if (name.empty() || name == "0")
                    name = entry.Get("MainTex");
                if (name.empty() || name == "0" || name == "-")
                    continue;
                auto asset = catalog_.Asset(entry.Bundle, name, entry.Archive);
                std::optional<GpuTextureData> texture;
                if (asset.Bundle.extension() == L".png")
                {
                    // Sideloader 用同名 PNG 代替逻辑贴图包。WIC 自上向下输出，与素材包的 UV 原点相反。
                    texture = ImageLayer({asset.Bundle});
                    auto stride = size_t(texture->Width) * 4;
                    for (int y = 0; y < texture->Height / 2; ++y)
                    {
                        auto first = texture->Bytes.begin() + y * stride;
                        auto last = texture->Bytes.begin() + (texture->Height - 1 - y) * stride;
                        std::swap_ranges(first, first + stride, last);
                    }
                }
                else
                {
                    NativeGpuAssetReader reader(asset.Bundle, catalog_.Database().get(), blockCache_, token);
                    texture = NamedTexture(reader, name, 1024);
                }
                if (texture)
                {
                    maps.Store(property, std::move(*texture));
                    handled.insert(property);
                }
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &error)
            {
                CheckCancelled(token);
                d->Diagnostics.push_back("贴图未加载 " + property + " · " + error.what());
                handled.insert(property);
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
                v.x *= 1 - .043f * hip - .067f * waist * torso - .06f * upper + .095f * faceRegion - .029f * chin;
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
        if (d->Sex)
        {
            ShapeFigure(points, body, face, joint("pelvis"), joint("l-knee"), joint("l-shoulder"), joint("head"),
                        joint("l-eye"));
            auto &head = pack.at("parts").at("head");
            SmoothFace(points, joint("l-eye"), Decode<Corner>(head.at("vertices")),
                       Decode<unsigned>(head.at("indices")));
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
        rig.Weights = Decode<Skin>(pack.at("weights"));
        if (rig.Weights.size() != points.size())
            throw std::runtime_error("内置蒙皮权重数量无效");
        if (d->Sex)
            ShapeArms(points, rig.Weights, joint("l-shoulder"), joint("l-elbow"), joint("l-hand"), body);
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
        // 垂挂部件跟随小臂的位置，朝向在动作更新时独立求解。
        for (int i = 0; i < 2; ++i)
        {
            int arm = i ? Rig::RightArm : Rig::LeftArm;
            std::string name = i ? "N_Sleeve_R" : "N_Sleeve_L";
            auto n = node(name, rig.Bones.at(arm + 1));
            auto pos = rig.Rest[arm + 1] * .33f + rig.Rest[arm + 2] * .67f;
            n->Position(pos);
            scene->Bones[name] = n;
            skeleton->Nodes.push_back(n);
            skeleton->ByName[name] = n;
            rig.Sleeves[i] = int(rig.Rest.size());
            rig.Bones.push_back(n);
            rig.Rest.push_back(pos);
        }
        if (progress)
            progress({550, 1000, "装配网格、纹理和蒙皮"});
        auto &parts = pack.at("parts");
        std::string sex = d->Sex ? "female" : "male";
        std::vector<int> hidden(points.size(), -1);
        LegCover legCover;
        bool builtinBottom = false, longPants = false;
        std::vector<Vector3> skinNormals;
        auto mesh = [&](std::string name, std::string role, int slot, Vector4 tint)
        {
            CheckCancelled(token);
            auto &source = parts.at(name);
            auto &raw = pack.at("textures").at(source.value("texture", sex)).get_binary();
            auto texture = std::make_shared<GpuTextureData>();
            std::shared_ptr<const GpuTextureData> skinDetail;
            std::shared_ptr<GpuTextureData> lining;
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
            {
                auto &mask = pack.at("textures").at("lining").get_binary();
                PaintLining(*texture, *scene, mask);
                skinDetail = maps.Body(*texture, d->Body, mask, token);
                // 只需一个覆盖通道。内搭的表面与皮肤共用顶点和 UV，但不应继承皮肤高光。
                lining = std::make_shared<GpuTextureData>();
                lining->Width = texture->Width;
                lining->Height = texture->Height;
                lining->Name = "lining";
                lining->Srgb = false;
                lining->Format = 1;
                lining->Bytes.resize(mask.size() / 2);
                for (size_t i = 0; i < lining->Bytes.size(); ++i)
                    lining->Bytes[i] = std::max(mask[2 * i], mask[2 * i + 1]);
            }
            else if (role == "face")
                maps.BrowsAndLashes(*texture, d->Face, slot == 1);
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
                        float arch = band(local - .054f, .213f);
                        pos.y += .024f + .072f * Slider(brow, 1) + .027f * arch +
                                 local * (.64f * (d->Face.Float("eyebrowTilt", .5f) - .5f) - .241f);
                        pos.z += d->Sex ? .029f : .035f;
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
                if (role == "face" && slot == 1)
                {
                    // 布局的第四项控制眉毛厚度。先围绕眉毛自身缩放，再叠加 ABMX 的左右眉调整。
                    if (!fitted.empty())
                    {
                        auto [low, high] = std::minmax_element(fitted.begin(), fitted.end(),
                                                               [](auto &a, auto &b)
                                                               {
                                                                   return a.y < b.y;
                                                               });
                        float center = (low->y + high->y) * .5f;
                        for (auto &v : fitted)
                            v.y += (v.y - center) * (.60f * Slider(brow, 3) - .04f);
                    }
                    for (auto &change : d->BoneModifiers)
                        if (AdjustBrow(change, fitted))
                            adapted.insert(change.Name);
                }
                if (role == "clothes")
                    for (auto &i : source.at("hide"))
                        hidden.at(i.get<size_t>()) = slot;
            }
            auto corners = Decode<Corner>(source.at("vertices"));
            auto indices = Decode<unsigned>(source.at("indices"));
            std::vector<Vector3> barefoot;
            if (role == "body")
            {
                RelaxHands(rig, *scene, points);
                barefoot = points;
                legCover = FitClothes(rig, *scene, points, corners, indices, hidden, token);
            }
            auto &coordinates = fitted.empty() ? points : fitted;
            // 头和躯干沿颈根共用点号。先合并接缝两侧的面法线，细分时两块表面的边中点才能重合。
            auto normals = role == "head" ? std::move(skinNormals) : std::vector<Vector3>(coordinates.size());
            auto accumulate = [&](const auto &verts, const auto &triangles)
            {
                for (size_t i = 0; i < triangles.size(); i += 3)
                {
                    auto a = verts.at(triangles[i]).Index, b = verts.at(triangles.at(i + 1)).Index,
                         c = verts.at(triangles.at(i + 2)).Index;
                    auto normal = Cross(coordinates.at(b) - coordinates.at(a), coordinates.at(c) - coordinates.at(a));
                    normals[a] += normal;
                    normals[b] += normal;
                    normals[c] += normal;
                }
            };
            if (role != "head")
                accumulate(corners, indices);
            if (role == "body")
            {
                auto &head = parts.at("head");
                accumulate(Decode<Corner>(head.at("vertices")), Decode<unsigned>(head.at("indices")));
                skinNormals = normals;
            }
            std::vector<unsigned> triangles;
            std::map<int, std::vector<unsigned>> covered;
            for (size_t i = 0; i < indices.size(); i += 3)
            {
                auto a = corners.at(indices[i]).Index, b = corners.at(indices.at(i + 1)).Index,
                     c = corners.at(indices.at(i + 2)).Index;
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
            if (role == "body" || role == "head")
            {
                auto gloss = d->Body.Float("skinGlossPower", .6f), metal = d->Body.Float("skinMetallicPower");
                material->Floats["IndependentGloss"] = std::isfinite(gloss) ? std::clamp(gloss * .5f, 0.f, 1.f) : .3f;
                material->Floats["IndependentMetal"] = std::isfinite(metal) ? std::clamp(metal, 0.f, 1.f) : 0.f;
            }
            renderer->Materials.push_back(material);
            renderer->Diffuse = texture;
            renderer->NormalMap = std::move(skinDetail);
            renderer->FinishMap = std::move(lining);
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
            if (role == "body")
            {
                // 抬跟及鞋楦修正只在穿鞋时生效。还原形态沿用同一组接缝顶点，切换鞋履时无需重建人物。
                GpuBlendFrame frame;
                frame.Weight = 100;
                for (unsigned i = 0; i < corners.size(); ++i)
                {
                    // 腰背贴合也会修改身体顶点。脱鞋只还原脚踝以下和小腿的抬跟过渡区。
                    if (barefoot.at(corners[i].Index).y >= HeelBlendTop)
                        continue;
                    auto delta = barefoot.at(corners[i].Index) - vertices[i].Position;
                    if (LengthSquared(delta) <= 1.e-12f)
                        continue;
                    frame.Indices.push_back(i);
                    frame.Positions.push_back(delta);
                }
                if (!frame.Indices.empty())
                {
                    frame.Normals.resize(frame.Indices.size());
                    frame.Tangents.resize(frame.Indices.size());
                    GpuBlendShape blend;
                    blend.Name = "Barefoot";
                    blend.Frames.push_back(std::move(frame));
                    m->BlendShapes.push_back(std::move(blend));
                    renderer->BlendWeights.push_back(0);
                }
            }
            else if (role == "head")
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
                if (role == "clothes" && slot == 7)
                {
                    auto heels = ReadCharacterHeels(&entry, d->Diagnostics);
                    if (std::isfinite(heels.Height) && std::abs(heels.Height) <= 3.f)
                        d->Heels = std::move(heels);
                    else
                        d->Diagnostics.push_back("鞋跟高度超出范围，已按平底鞋处理");
                }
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
                Wearable wearable(prefab, rig, role, slot, parameters, body, entry.Get("Parent"));
                const BoneAdjustment *mount = nullptr;
                std::string mountName;
                if (role == "accessory")
                    mountName = std::string(slot < 10 ? "ca_slot0" : "ca_slot") + std::to_string(slot);
                else if (role == "hair" && slot >= 0 && slot < 4)
                    mountName = std::array{"ct_hairB", "ct_hairF", "ct_hairS", "ct_hairO"}.at(slot);
                for (const auto &change : d->BoneModifiers)
                    if (!mountName.empty() && change.Name == mountName)
                        mount = &change;
                const int type = role == "hair" ? 3 : role == "clothes" ? 1 : 2;
                // 发饰可能和主发束共用同一份材质。通过预制件本身记录的渲染器引用区分染色用途。
                std::map<int64_t, int> ornaments;
                if (role == "hair")
                {
                    std::map<int64_t, int64_t> nodes;
                    for (auto &c : prefab.Components)
                        if (c.ClassId == 137 || c.ClassId == 23)
                            nodes[c.PathId] = c.NodeId;
                    for (auto &c : prefab.Components)
                    {
                        if (c.ClassId != 114 || !c.Data.Has("rendAccessory"))
                            continue;
                        int dye = -1;
                        for (int i = 0; i < 3; ++i)
                            if (c.Data.Float("useAcsColor0" + std::to_string(i + 1)) != 0 &&
                                ItemAt(parameters.Get("acsColorInfo"), i).Has("color"))
                            {
                                dye = i;
                                break;
                            }
                        if (dye < 0)
                            continue;
                        for (auto &p : c.Data.Get("rendAccessory").Array())
                            if (auto it = nodes.find(p.Int("m_PathID")); p.Int("m_FileID") == 0 && it != nodes.end())
                                ornaments[it->second] = dye;
                    }
                }
                std::map<std::pair<int64_t, int>, Surface> surfaces;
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
                    wearable.Fit(*base, mount);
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
                        int dye = ornaments.contains(r.NodeId) ? ornaments.at(r.NodeId) : -1;
                        auto [surface, inserted] = surfaces.try_emplace(std::pair{ptr.PathId, dye});
                        if (inserted)
                            surface->second = LoadSurface(reader, ptr, entry, *d, parameters, role, slot, dye, token);
                        renderer->Diffuse = surface->second.Texture;
                        renderer->NormalMap = surface->second.Normal;
                        renderer->SurfaceMap = surface->second.Properties;
                        renderer->FinishMap = surface->second.Finish;
                        renderer->Materials.push_back(surface->second.Material);
                        scene->Renderers.push_back(renderer);
                    }
                }
                if (previous == scene->Renderers.size() && suppressed)
                    return true;
                if (previous == scene->Renderers.size())
                    throw std::runtime_error("未找到可显示的网格");
                if (mount)
                    adapted.insert(mountName);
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
        auto generated = [&](std::string name, std::string role, int slot, const Parameter &parameters)
        {
            auto r = std::make_shared<NativeSceneRenderer>();
            r->Role = role;
            r->Slot = slot;
            r->Node = node(name, scene->Root.get());
            auto group = part(role, slot, r->Node);
            group->Nodes.push_back(r->Node);
            r->Part = group->Definition;
            r->Part->Prefab = {"builtin", name};
            r->Part->Parameters = parameters;
            return r;
        };
        // 外部服饰可以使用局部编号 0。没有外部引用时，未分配和导出器的空白占位都不应套上默认服饰。
        auto assigned = [&](int slot)
        {
            auto id = ItemAt(d->Clothes.Get("parts"), slot).Int("id", 1);
            return (id != 0 && id != 99999999) ||
                   referenceFor("clothes.parts[" + std::to_string(slot) + "].id") != nullptr;
        };
        std::vector<int> layers;
        // 上下装都无法读取，且原本使用同一个套装包时，给两个槽位各自保留独立的替代网格。
        bool topLoaded = mod("clothes", 0), bottomLoaded = mod("clothes", 1);
        auto top = referenceFor("clothes.parts[0].id"), bottom = referenceFor("clothes.parts[1].id");
        bool outfit =
            d->Sex && !topLoaded && !bottomLoaded && top && bottom && !top->Guid.empty() && top->Guid == bottom->Guid;
        auto hints = outfit ? ReadCostumeHints(document.Cover()) : CostumeHints{};
        // 某些卡只保存原版衣片的替换贴图。独立版型用自己的网格和匹配的 UV 分区承载它，
        // 不把无关槽位的贴图或别套卡的图案当作本件衣服的底图。
        auto patternFor = [&](int slot, std::string_view name) -> std::shared_ptr<const GpuTextureData>
        {
            for (auto &edit : d->MaterialEdits)
                if (edit.ObjectType == 1 && edit.Slot == slot && edit.Name == name && edit.Kind == "texture" &&
                    edit.Property == "_MainTex" && edit.Texture)
                {
                    CheckCancelled(token);
                    try
                    {
                        auto pattern = std::make_shared<GpuTextureData>(ImageLayer(*edit.Texture));
                        pattern->Name = name;
                        pattern->WrapU = pattern->WrapV = 1;
                        pattern->Srgb = true;
                        return pattern;
                    }
                    catch (const std::exception &e)
                    {
                        d->Diagnostics.push_back(std::string("未能解码卡片服饰图案 ") + edit.Name + " · " + e.what());
                    }
                }
            return {};
        };
        std::shared_ptr<const GpuTextureData> socks;
        for (int slot = 0; slot < 7; ++slot)
        {
            auto &garment = ItemAt(d->Clothes.Get("parts"), slot);
            bool loaded = slot == 0 ? topLoaded : slot == 1 ? bottomLoaded : mod("clothes", slot);
            if (loaded || !assigned(slot) || coveredBy.at(slot) >= 0)
                continue;
            if (outfit && slot <= 1)
            {
                if (!slot)
                {
                    auto shirt = generated("high_collar", "clothes", 0, garment);
                    BuildDress(*shirt, rig, garment, pack.at("textures").at("brocade").get_binary(), true);
                    scene->Renderers.push_back(shirt);
                }
                else
                {
                    auto skirt = generated("layered_skirt", "clothes", 1, garment);
                    BuildSkirt(*skirt, rig, ItemAt(d->Clothes.Get("parts"), 0), garment, hints);
                    scene->Renderers.push_back(skirt);
                    builtinBottom = true;
                    d->Diagnostics.push_back(hints.Hem > 0 ? "套装模型缺失，按卡片封面估算裙摆宽度和配色"
                                                           : "套装模型缺失，使用独立立领上衣和分层裙");
                }
                continue;
            }
            auto id = garment.Int("id");
            if (d->Sex && !referenceFor("clothes.parts[" + std::to_string(slot) + "].id"))
            {
                if (slot == 0)
                    if (auto jersey = patternFor(slot, "m_cf_top_volley00"))
                    {
                        auto shirt = generated("sports_jersey", "clothes", slot, garment);
                        BuildDress(*shirt, rig, garment, {}, false, jersey);
                        scene->Renderers.push_back(shirt);
                        d->Diagnostics.push_back("使用卡片自带图案与独立运动上衣版型");
                        continue;
                    }
                if (slot == 1)
                    if (auto pleats = patternFor(slot, "cf_m_bot_sailormini"))
                    {
                        auto skirt = generated("pleated_skirt", "clothes", slot, garment);
                        BuildPleatedSkirt(*skirt, rig, pleats);
                        scene->Renderers.push_back(skirt);
                        builtinBottom = true;
                        d->Diagnostics.push_back("使用卡片自带图案与独立百褶裙版型");
                        continue;
                    }
                if (slot == 6 && (socks = patternFor(slot, "cf_m_socks_normal")))
                {
                    layers.push_back(slot);
                    d->Diagnostics.push_back("使用卡片自带图案与独立短袜版型");
                    continue;
                }
            }
            if ((slot == 5 && (id == Tights || id == MeshTights)) || (slot == 3 && id == StrapShorts) ||
                (slot == 4 && outfit))
            {
                layers.push_back(slot);
                if (slot == 5 && id == MeshTights)
                    d->Diagnostics.push_back("连裤袜采用独立菱格织纹和卡片配色");
                if (slot == 4)
                {
                    d->Diagnostics.push_back("手套模型缺失，使用贴合手臂与手指的独立手套");
                    if (hints.Shoulders > 0)
                    {
                        auto sleeves = generated("flared_sleeves", "clothes", slot, garment);
                        BuildSleeves(*sleeves, rig, hints);
                        scene->Renderers.push_back(sleeves);
                        d->Diagnostics.push_back("袖口按卡片封面的肩部轮廓和颜色近似生成");
                    }
                }
            }
            else if (slot > 1 && !referenceFor("clothes.parts[" + std::to_string(slot) + "].id"))
                d->Diagnostics.push_back("服饰槽 " + std::to_string(slot + 1) + " 的编号 " + std::to_string(id) +
                                         " 没有对应的内置模型，已保留原卡引用");
            if (slot > 1)
                continue;
            bool missing = referenceFor("clothes.parts[" + std::to_string(slot) + "].id") != nullptr;
            if (slot == 0 && d->Sex && ((!missing && id == MandarinDress) || (missing && !assigned(1))))
            {
                auto dress = generated("mandarin", "clothes", 0, garment);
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
        {
            if (shoes.Int("id") == 10 && !referenceFor("clothes.parts[7].id"))
            {
                auto trainers = generated("high_tops", "clothes", 7, shoes);
                BuildBoots(*trainers, rig, shoes, 0, points, Decode<Corner>(parts.at("body").at("vertices")), true);
                scene->Renderers.push_back(trainers);
                for (size_t i = 0; i < points.size(); ++i)
                    if (points[i].y < 1.04f)
                        hidden[i] = 7;
                d->Diagnostics.push_back("鞋履按卡片配色生成独立高帮运动鞋");
            }
            else if (d->Heels.Height > .05f)
            {
                auto boots = generated("heeled_boots", "clothes", 7, shoes);
                BuildBoots(*boots, rig, shoes, d->Heels.Height, points,
                           Decode<Corner>(parts.at("body").at("vertices")));
                scene->Renderers.push_back(boots);
                for (size_t i = 0; i < points.size(); ++i)
                    if (points[i].y < 3.34f + (rig.Rest[9].y - 4.76f) * .65f)
                        hidden[i] = 7;
                d->Diagnostics.push_back("鞋履模型缺失，按 MOD 清单的鞋跟高度生成独立靴型");
            }
            else
                mesh(independent::Shoes[shoes.Int("id") == 2].Mesh, "clothes", 7,
                     Color(ItemAt(shoes.Get("colorInfo"), 0).Get("baseColor")));
        }
        auto skin = Color(d->Body.Get("skinColor"));
        mesh("body", "body", 0, skin);
        for (int slot : layers)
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
            auto name = slot == 4 ? "gloves" : slot == 3 ? "strap_shorts" : slot == 6 ? "socks" : "tights";
            garment->Node = node(name, scene->Root.get());
            garment->Role = "clothes";
            garment->Slot = slot;
            auto group = part(garment->Role, slot, garment->Node);
            group->Nodes.push_back(garment->Node);
            garment->Part = group->Definition;
            garment->Part->Prefab = {"builtin", name};
            garment->Part->Parameters = info;
            // 内置半身裙和短裤覆盖打底裤，长裤还要覆盖连裤袜。外部开衩下装保留露出的内层。
            if ((slot != 4 && longPants) || (slot == 3 && builtinBottom))
                garment->Part->CoveredBySlot = 1;
            auto indices = Decode<unsigned>(parts.at("body").at("indices"));
            BuildBodyLayer(*garment, rig, **model, info, skin, indices);
            if (slot == 6 && garment->Diffuse)
                garment->Diffuse = socks;
            if (garment->Diffuse)
                scene->Renderers.push_back(garment);
        }
        mesh("head", "head", 0, skin);
        // 贴体衣物已沿用原始下肢索引，此时才可细分，避免把体表三角形错配到服装上。
        for (auto &r : scene->Renderers)
            if (r->Part->Prefab.Bundle == "builtin" &&
                (r->Role == "body" || r->Role == "head" || r->Mesh->Name == "tights" ||
                 r->Mesh->Name == "strap_shorts" || r->Mesh->Name == "gloves" || r->Mesh->Name == "socks"))
                RefineSkin(*r->Mesh, token);
        // 长靴仅遮住靴筒以内的袜子。内层保留完整网格，去掉靴子时恢复显示。
        float cuff = 0;
        for (auto &r : scene->Renderers)
            if (r->Role == "clothes" && r->Slot == 7 &&
                (r->Part->Prefab.Bundle != "builtin" || r->Part->Prefab.Asset == "heeled_boots"))
                cuff = std::max(cuff, BootCuff(*r->Mesh, rig));
        auto splitLining = [&](LegCover cover)
        {
            if (cover.Top <= 0)
                return;
            for (size_t i = 0, total = scene->Renderers.size(); i < total; ++i)
            {
                auto r = scene->Renderers[i];
                if (r->Role != "clothes" || (r->Slot != 5 && r->Slot != 6) || r->Part->CoveredBySlot >= 0)
                    continue;
                if ((cover.Slot != 7 && r->Part->Prefab.Bundle != "builtin") || IsBootTrim(*r, *scene))
                    continue;
                bool full = false;
                // 下装槽里的靴筒不一定包住脚掌。脚踝以下仍受鞋槽独立控制。
                if (cover.Bottom > 1.15f)
                {
                    auto foot = SeparateBootLining(*r->Mesh, cover.Bottom, full);
                    if (full)
                        continue;
                    if (foot)
                    {
                        auto piece = std::make_shared<NativeSceneRenderer>(*r);
                        piece->Mesh = std::move(foot);
                        scene->Renderers.push_back(piece);
                    }
                }
                auto layer = SeparateBootLining(*r->Mesh, cover.Top, full);
                if (!layer && !full)
                    continue;
                auto inner = std::make_shared<NativeSceneRenderer>(*r);
                if (layer)
                    inner->Mesh = std::move(layer);
                inner->Node = node(r->Node->Name + "_lining", scene->Root.get());
                auto group = part("clothes", r->Slot, inner->Node);
                group->Nodes.push_back(inner->Node);
                inner->Part = group->Definition;
                inner->Part->Prefab = r->Part->Prefab;
                inner->Part->Parameters = r->Part->Parameters;
                inner->Part->CoveredBySlot = cover.Slot;
                if (full)
                    scene->Renderers[i] = inner;
                else
                    scene->Renderers.push_back(inner);
            }
        };
        splitLining({7, 0, cuff});
        splitLining(legCover);
        mesh("high-poly", "face", 0, white);
        auto brow = d->Face.Int("eyebrowId"), lash = d->Face.Int("eyelashesId");
        mesh(Brow(brow >= 0 && brow < Brows ? int(brow) : 0), "face", 1, Color(d->Face.Get("eyebrowColor")));
        int lashBase = maps.Get("ChaFileFace.eyelashesId") ? 1 : 0;
        mesh(Lash(lash >= 0 && lash < Lashes ? int(lash) : lashBase), "face", 2, Color(d->Face.Get("eyelashesColor")));
        auto style = hair.Int("id");
        bool backHair = mod("hair", 0);
        bool frontHair = mod("hair", 1);
        for (int i = 2; i < 4; ++i)
            mod("hair", i);
        bool hat = false;
        // 后续会往场景中追加配饰、发片和发根。只保留网格，避免持有失效的渲染器列表迭代器。
        auto headEntry = std::find_if(scene->Renderers.begin(), scene->Renderers.end(),
                                      [](const auto &r) { return r->Role == "head" && r->Mesh; });
        if (headEntry == scene->Renderers.end())
            throw std::runtime_error("缺少独立头部网格");
        auto headMesh = (*headEntry)->Mesh;
        std::shared_ptr<NativeSceneRenderer> fittedCap;
        auto accessory = [&](int i, const Parameter &a, const ExtraCharacterAccessory *extra = nullptr)
        {
            if (a.Int("type") <= 350 || mod("accessory", i, extra))
                return;
            auto key = "outfit.accessory" + std::to_string(i) + ".ChaFileAccessory.PartsInfo.id";
            if (!hat && hints.CroppedCrown && hints.Shoulders > 0 && a.Int("type") == 351 &&
                a.String("parentKey") == "N_Head_top" && handled.contains(key))
            {
                auto pins = generated("paired_crest", "accessory", i, a);
                BuildCrest(*pins, rig, hints, 1 + headSize);
                scene->Renderers.push_back(pins);
                hat = true;
                d->Diagnostics.push_back("头顶发饰模型缺失，卡面未显示完整轮廓，使用独立双弧发簪近似显示");
                return;
            }
            if (handled.contains(key) || (extra && extra->Reference))
                return;
            if (!hat && a.Int("type") == 351 && a.Int("id") == 6 && a.String("parentKey") == "N_Head")
            {
                auto cap = generated("sports_visor", "accessory", i, a);
                BuildVisor(*cap, rig, a, 1 + headSize);
                scene->Renderers.push_back(cap);
                fittedCap = cap;
                hat = true;
                d->Diagnostics.push_back("帽子使用独立遮阳帽版型，按卡片颜色和挂点近似显示");
            }
            else if (!hat && a.Int("type") == 351 && a.Int("id") == 1)
            {
                mesh("fedora01", "accessory", i, Color(ItemAt(a.Get("colorInfo"), 0).Get("color")));
                scene->Parts.back()->Definition->Parameters = a;
                hat = true;
            }
            else if (a.Int("type") == 361 && a.Int("id") == Bangle)
            {
                auto r = generated("bangle", "accessory", i, a);
                BuildBangle(*r, rig, a);
                scene->Renderers.push_back(r);
            }
            else if (a.Int("type") == 352 && a.Int("id") == 3 &&
                     (a.String("parentKey") == "N_Earring_L" || a.String("parentKey") == "N_Earring_R"))
            {
                auto ring = generated("earring", "accessory", i, a);
                BuildEarring(*ring, rig, a, *headMesh, 1 + headSize);
                scene->Renderers.push_back(ring);
                d->Diagnostics.push_back("配饰 " + std::to_string(i + 1) + " 按耳部挂点使用独立耳环近似显示");
            }
            else
                d->Diagnostics.push_back("配饰 " + std::to_string(i + 1) + " 没有匹配模型，已保留原卡引用");
        };
        for (int i = 0; i < 20; ++i)
            accessory(i, ItemAt(accessories.Get("parts"), i));
        for (auto &extra : extensions.Accessories)
            accessory(extra.Slot, extra.Parameters, &extra);
        if (backHair)
        {
            const NativeSceneRenderer *strands = nullptr;
            for (const auto &r : scene->Renderers)
            {
                if (r->Role == "hair" && r->Slot == 0 && r->Mesh && r->Diffuse && !r->Materials.empty() &&
                    r->Materials.front()->Floats.contains("IndependentHair") &&
                    (!strands || strands->Mesh->VertexCount < r->Mesh->VertexCount))
                    strands = r.get();
            }
            if (strands)
            {
                auto roots = generated("hairline", "hair", 0, hair);
                BuildHairline(*roots, rig, *headMesh, hair, *strands->Diffuse);
                auto &colors = strands->Materials.front()->Colors;
                if (colors.contains("_Color"))
                    roots->Materials.front()->Colors["_Color"] = colors.at("_Color");
                scene->Renderers.push_back(roots);
            }
        }
        else
        {
            bool builtin = !referenceFor("hair.parts[0].id") && style >= 0 && style < std::size(independent::Hair);
            auto coverage = builtin ? HairCoverage::None : CheckHairCoverage(*scene, token);
            if (coverage == HairCoverage::Full)
                d->Diagnostics.push_back("已使用其他槽位的完整发型");
            else if (!builtin && (d->Sex || coverage == HairCoverage::Sparse))
            {
                bool rootsOnly = coverage == HairCoverage::Sparse;
                // 后发挂在发根下方。发帽仍贴合头骨，以免卡片只有大幅后发缩放时露出头皮。
                if (!rootsOnly && std::any_of(d->BoneModifiers.begin(), d->BoneModifiers.end(),
                                              [](const auto &change)
                                              {
                                                  return change.Name == "ct_hairB";
                                              }))
                {
                    rig.BackHair = int(rig.Bones.size());
                    add("ct_hairB", "head", Rig::HairRoot);
                }
                auto r = generated(rootsOnly ? "hair_roots" : "layered_hair", "hair", 0, hair);
                bool fringe = !frontHair &&
                              std::none_of(scene->Renderers.begin(), scene->Renderers.end(),
                                           [](const auto &other)
                                           {
                                               return other->Role == "accessory" && other->Mesh &&
                                                      other->Mesh->Name.find("hairfront") != std::string::npos;
                                           });
                BuildLayeredHair(*r, rig, *headMesh, hair, fringe, rootsOnly);
                scene->Renderers.push_back(r);
                d->Diagnostics.push_back(rootsOnly ? "配套发束后部覆盖不完整，已按发色补齐发根"
                                                   : "发型模型缺失，按卡片发色与分束设置生成独立分层发型");
            }
            else
            {
                auto &variant = independent::Hair[builtin ? style : 5];
                if (!builtin)
                    d->Diagnostics.push_back(std::string("发型使用内置") + variant.Name + "预览");
                mesh(variant.Mesh, "hair", 0, Color(hair.Get("baseColor"), {.22f, .17f, .15f, 1}));
            }
        }
        // 前发引用可以单独缺失，即使后发 MOD 已经完整加载也需要处理。
        if (!frontHair && referenceFor("hair.parts[1].id") &&
            std::none_of(scene->Renderers.begin(), scene->Renderers.end(), [](const auto &r)
                         {
                             return (r->Role == "hair" && r->Part->Prefab.Asset == "layered_hair") ||
                                    (r->Role == "accessory" && r->Mesh &&
                                     r->Mesh->Name.find("hairfront") != std::string::npos);
                         }))
        {
            auto &bangs = ItemAt(d->Hair.Get("parts"), 1);
            auto front = generated("parted_fringe", "hair", 1, bangs);
            BuildPartedFringe(*front, rig, *headMesh, bangs);
            scene->Renderers.push_back(front);
            d->Diagnostics.push_back("前发模型缺失，按发色与分缝位置生成独立刘海");
        }
        if (fittedCap)
            TuckHairUnderCap(rig, *scene, fittedCap->Part->Parameters, 1 + headSize, token);
        for (auto &[property, ref] : references)
            if (!handled.contains(property))
                d->Diagnostics.push_back("未还原外部素材：" + ref.Property + " · " + ref.Guid);
        if (!adapted.empty())
            d->Diagnostics.push_back("已按内置模型的对应部位适配 " + std::to_string(adapted.size()) +
                                     " 项局部骨骼调整");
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
        if (backHair)
            for (auto &r : scene->Renderers)
                if (r->Role == "hair" && r->Slot == 0 && r->Mesh && r->Part->Prefab.Bundle != "builtin")
                    FitHairRoots(*headMesh, *r, token);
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
