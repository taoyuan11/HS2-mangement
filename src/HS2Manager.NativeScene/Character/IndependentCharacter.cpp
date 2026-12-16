#include "Character/CharacterPreparation.h"
#include "Character/CharacterExtensions.h"
#include "Character/IndependentRig.h"
#include "Character/IndependentAppearance.h"
#include "Character/IndependentAssets.h"
#include "Character/IndependentDress.h"
#include "Character/IndependentDrapeBatch.h"
#include "Character/IndependentMorph.h"
#include "Character/IndependentChannels.h"
#include "Character/IndependentTexture.h"
#include "Character/IndependentWearable.h"
#include "Character/IndependentFitting.h"
#include "Character/IndependentHands.h"
#include "Character/IndependentHair.h"
#include "Character/IndependentDynamics.h"
#include "Character/IndependentCostume.h"
#include "ThirdParty/Miniz/miniz_tinfl.h"
#include "Animation/SimulationMath.h"
#include "Animation/Animation.h"
#include <array>
#include <cstring>
#include <map>
#include <mutex>
#include <set>

namespace hs2
{
    using namespace sim;
    using namespace independent;

    namespace
    {
        // 每个临时角色包都有自己的服务和 MOD 目录。这里只共享校验过的只读基础模型，
        // 不把卡片参数、MOD 或生成的网格留给下一个角色。缓存最多持有一个版本。
        std::shared_ptr<const Json> BaseModel(const fs::path &root, std::stop_token token)
        {
            auto manifest = Json::parse(ReadFile(root / "manifest.json", 4096, token));
            auto bytes = ReadFile(root / "character.hsm", 64 * 1024 * 1024, token);
            const auto hash = Sha256(bytes);
            if (manifest.at("version") != 1 || manifest.at("files").at("character.hsm") != hash)
                throw std::runtime_error("内置资源校验失败，请重新解压完整程序包");
            static std::mutex mutex;
            static std::string version;
            static std::shared_ptr<const Json> current;
            {
                std::lock_guard lock(mutex);
                if (current && version == hash)
                    return current;
            }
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
            CheckCancelled(token);
            std::lock_guard lock(mutex);
            if (!current || version != hash)
            {
                version = hash;
                current = std::move(model);
            }
            return current;
        }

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
            // 局部方向由 ShapeChannels 控制，这里保留男女网格的中性表情和幅度差异。
            switch (index)
            {
            case 1:
                // 内置的头部前移会牵动颈部和发根。女头保留小幅整体跟随，主要位移交给上半脸。
                return female ? -.074f + .31f * value : value;
            case 2:
                return value * .65f;
            case 5:
                return value * .75f - (female ? .20f : 0.f);
            case 6:
                return value * .73f + (female ? .102f : 0.f);
            case 9:
                // 下颌底缘的独立方向向上。女性中性头模从较低的下颌转折开始。
                return value * .44f - (female ? .35f : 0.f);
            case 11:
                return value * .68f;
            case 19:
                return value * .9f;
            case 22:
                return value * 2.2f + (female ? .72f : .34f);
            case 23:
                return value + (female ? .22f : .08f);
            case 27:
                return value * .65f + (female ? .29f : .06f);
            case 28:
                return value - .22f;
            case 29:
                return value + .10f;
            case 32:
                return value * 2.35f + (female ? .09f : 0.f);
            case 33:
                return value * 2.6f - (female ? .45f : 0.f);
            case 35:
                return value - (female ? .35f : 0.f);
            case 53:
                return value + (female ? .36f : .24f);
            case 48:
                return value * 1.75f - (female ? .26f : .10f);
            case 49:
                return value * 1.50f - (female ? .39f : .10f);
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

    void PreparedCharacter::RefreshResourceVisibility()
    {
        auto &visibility = Scene->Definition->Visibility;
        for (auto &r : Resources)
        {
            if (r.Original.Category == 348)
            {
                auto pattern = ClothingPattern::Parse(r.Original.Property);
                if (!pattern || (r.State == ResourceState::Decoded && r.Display == ResourceDisplay::Inactive))
                    continue;
                bool worn = false, applied = false, bound = false;
                for (const auto &item : Scene->Renderers)
                    if (item->Role == "clothes" && item->Slot == pattern->Slot)
                    {
                        worn |= item->Visible();
                        for (auto &material : item->Materials)
                        {
                            if (!material || !material->Floats.contains("IndependentPatternMask"))
                                continue;
                            int mask = int(material->Floats.at("IndependentPatternMask"));
                            if (!(mask & (1 << pattern->Zone)))
                                continue;
                            bound = true;
                            r.Material(material->Name);
                            applied |= item->Visible();
                        }
                    }
                if (r.State == ResourceState::Available || r.State == ResourceState::Loaded ||
                    r.State == ResourceState::Builtin)
                {
                    bool builtin = r.State == ResourceState::Builtin;
                    if (!builtin && bound)
                        r.State = ResourceState::Loaded;
                    if (!worn || (bound && !applied))
                        r.Display = visibility.ClothesVisible(pattern->Slot) ? ResourceDisplay::Covered
                                                                           : ResourceDisplay::Hidden;
                    else if (applied)
                        r.Display = builtin ? ResourceDisplay::Substitute : ResourceDisplay::Applied;
                    else
                    {
                        r.Display = ResourceDisplay::Inactive;
                        if (r.Reason.empty())
                            r.Reason = "衣片没有对应的可见染色区，或贴图已由其他图层替换。";
                    }
                }
                else if (!visibility.ClothesVisible(pattern->Slot))
                    r.Display = ResourceDisplay::Hidden;
                else
                    r.Display = ResourceDisplay::NotShown;
                continue;
            }
            if (r.Role == "texture" || r.Role == "plugin")
                continue;
            bool hidden = (r.Role == "clothes" && !visibility.ClothesVisible(r.Slot)) ||
                          (r.Role == "accessory" && !visibility.Accessories);
            bool attached = false, visible = false, original = false;
            for (auto &item : Scene->Renderers)
            {
                if (!item->Part || item->Role != r.Role || item->Slot != r.Slot)
                    continue;
                attached = true;
                if (item->Role == "accessory" && item->Part->Parameters.Has("show") &&
                    !item->Part->Parameters.Float("show"))
                    hidden = true;
                auto &prefab = item->Part->Prefab;
                if (prefab.Bundle == "builtin" && r.Substitute.empty() && r.Role != "body" &&
                    r.State != ResourceState::Loaded && r.State != ResourceState::IncompleteMaterial)
                    r.Substitute = prefab.Asset;
                if (item->Visible())
                {
                    visible = true;
                    original |= prefab.Bundle != "builtin";
                }
            }
            if (hidden)
                r.Display = ResourceDisplay::Hidden;
            else if (!visible)
                r.Display = attached || r.State == ResourceState::Available ? ResourceDisplay::Covered
                                                                          : ResourceDisplay::NotShown;
            else if (original)
                r.Display = r.Origin == ResourceOrigin::Manual ? ResourceDisplay::Manual
                          : r.Origin == ResourceOrigin::SavedName ? ResourceDisplay::Named
                                                                 : ResourceDisplay::Original;
            else
            {
                r.Source = "builtin";
                r.Display = r.Role == "body" ? ResourceDisplay::Applied : ResourceDisplay::Substitute;
            }
            if (r.Role == "accessory" && !attached && r.State == ResourceState::Builtin)
                r.Fail(ResourceState::Unmatched, "没有匹配部件的独立模型。");
        }
    }

    PreparedCharacter NativeCharacterService::Independent(const CardRecord &card, CharacterDocument document,
                                                          CharacterPreviewVisibility visibility, Progress progress,
                                                          std::stop_token token)
    {
        if (!standaloneModel_)
            standaloneModel_ = BaseModel(builtin_, token);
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
                for (auto &ref : CharacterAssetReferences::All(document))
                    references.emplace(ref.Property, ref);
                extensions = ReadCharacterExtensions(document, *d, data_, game_, token, resources_);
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
        if (OmitMaterialEdit)
        {
            if (*OmitMaterialEdit >= d->MaterialEdits.size())
                throw std::invalid_argument("材质对照项越界");
            d->MaterialEdits.erase(d->MaterialEdits.begin() + *OmitMaterialEdit);
        }
        std::map<std::string, ResourceResolution> resolved;
        for (auto &[property, reference] : references)
            resolved.emplace(property, ResourceResolution::For(reference));
        std::set<std::string> handled;
        auto referenceFor = [&](const std::string &field) -> const ModReference *
        {
            if (!references.empty() && document.Contains(field))
                if (auto binding = CharacterAssetReferences::Describe(document, field))
                    if (auto it = references.find(binding->Property); it != references.end())
                        return &it->second;
            return nullptr;
        };
        // 外部服饰可以使用局部编号 0。没有外部引用时，未分配和导出器的空白占位都不应套上默认服饰。
        auto assigned = [&](int slot)
        {
            auto id = ItemAt(d->Clothes.Get("parts"), slot).Int("id", 1);
            return (id != 0 && id != 99999999) ||
                   referenceFor("clothes.parts[" + std::to_string(slot) + "].id") != nullptr;
        };
        auto inactivePattern = [&](ClothingPattern pattern, ResourceResolution &record)
        {
            auto &garment = ItemAt(d->Clothes.Get("parts"), pattern.Slot);
            if (assigned(pattern.Slot) && ItemAt(garment.Get("colorInfo"), pattern.Zone).Has("pattern"))
                return false;
            record.State = ResourceState::Decoded;
            record.Display = ResourceDisplay::Inactive;
            record.Reason = "服装槽或花纹区未启用，已保留原卡参数。";
            return true;
        };
        // 读取器仅在这一次装配中复用。不同角色、目录和解压会话不会共享同名资源。
        auto store = std::make_shared<NativeGpuAssetStore>(std::vector<fs::path>{}, fs::path{}, catalog_.Database(),
                                                           token, blockCache_);
        if (progress)
            progress({320, 1000, "读取外观纹理和扩展数据"});
        AppearanceMaps maps;
        for (auto &[property, reference] : references)
        {
            if (!AppearanceMaps::Supports(reference.Category))
                continue;
            CheckCancelled(token);
            auto &record = resolved.at(property);
            auto pattern = ClothingPattern::Parse(property);
            if (reference.Category == 348 || pattern)
            {
                if (!pattern || reference.Category != 348)
                {
                    record.Fail(ResourceState::Unsupported, "花纹引用与染色区类别不匹配。");
                    record.Display = ResourceDisplay::NotShown;
                    handled.insert(property);
                    continue;
                }
                if (inactivePattern(*pattern, record))
                {
                    handled.insert(property);
                    continue;
                }
            }
            std::string paintMask;
            auto useIndependentPaint = [&]
            {
                if (maps.UsePointPaint(property, paintMask))
                {
                    handled.insert(property);
                    record.Substitute = "point_paint";
                    record.Display = ResourceDisplay::Substitute;
                    d->Diagnostics.push_back(property + " 使用独立圆点彩绘，保留原卡的颜色和布局");
                }
            };
            try
            {
                auto entry = catalog_.Resolve(reference, &record);
                std::string field = reference.Category == 232 ? "NormalMapTex" :
                                    reference.Category == 348 ? "MainTex" : "AddTex";
                auto name = entry.Get(field);
                if (name.empty() || name == "0" || name == "-")
                {
                    field = "MainTex";
                    name = entry.Get(field);
                }
                auto textureBundle = [&](const std::string &key)
                {
                    auto path = entry.Get(key + "AB");
                    return path.empty() || path == "0" || path == "-" ? entry.Bundle : path;
                };
                record.Bundle = textureBundle(field);
                if (name.empty() || name == "0" || name == "-")
                {
                    record.Fail(ResourceState::IncompleteMaterial, "清单中没有可用的贴图名称。");
                    continue;
                }
                record.DeclareTexture(name);
                if (reference.Category == 313)
                    paintMask = name;
                record.State = ResourceState::MissingBundle;
                auto asset = catalog_.Asset(record.Bundle, name, entry.Archive);
                record.Provider = Utf8(catalog_.Provider(asset.Bundle));
                record.Source = "MOD";
                record.State = ResourceState::Unsupported;
                std::optional<GpuTextureData> texture;
                if (asset.Bundle.extension() == L".png")
                    texture = ImageLayer({asset.Bundle}, TextureLayout::Mod);
                else
                {
                    auto sourceReader = store->Reader(asset.Bundle);
                    auto &reader = *sourceReader;
                    texture = NamedTexture(reader, name, 1024);
                    // 皮肤条目还可指定法线及遮蔽图。只查同一个随卡包内的明确引用，辅图失败不丢弃底色。
                    if (reference.Category == 211 && texture)
                    {
                        for (auto key : {"NormalMapTex", "OcclusionMapTex"})
                        {
                            CheckCancelled(token);
                            auto extra = entry.Get(key);
                            if (extra.empty() || extra == "0" || extra == "-" || extra == name)
                                continue;
                            record.DeclareTexture(extra);
                            try
                            {
                                std::optional<GpuTextureData> image;
                                auto bundle = textureBundle(key);
                                if (bundle == record.Bundle)
                                    image = NamedTexture(reader, extra, 1024);
                                else
                                {
                                    auto aux = catalog_.Asset(bundle, extra, entry.Archive);
                                    if (aux.Bundle.extension() == L".png")
                                        image = ImageLayer({aux.Bundle}, TextureLayout::Mod);
                                    else
                                    {
                                        auto auxReader = store->Reader(aux.Bundle);
                                        image = NamedTexture(*auxReader, extra, 1024);
                                    }
                                }
                                if (image)
                                {
                                    record.Texture(extra);
                                    maps.Store(property + "." + key, std::move(*image));
                                }
                                else
                                    record.Fail(ResourceState::IncompleteMaterial, "缺少面部辅助贴图 " + extra);
                            }
                            catch (const Cancelled &)
                            {
                                throw;
                            }
                            catch (const std::exception &error)
                            {
                                CheckCancelled(token);
                                record.Fail(ResourceState::IncompleteMaterial, error.what());
                                d->Diagnostics.push_back("面部辅助贴图未加载 " + extra + " · " + error.what());
                            }
                        }
                    }
                }
                if (texture)
                {
                    record.Texture(name);
                    maps.Store(property, std::move(*texture));
                    handled.insert(property);
                    if (reference.Category == 348)
                    {
                        record.State = ResourceState::Available;
                        record.Display = ResourceDisplay::Inactive;
                        record.TextureBundle = record.Bundle;
                        record.TextureProvider = record.Provider;
                    }
                    else
                    {
                        if (record.State != ResourceState::IncompleteMaterial)
                            record.State = ResourceState::Loaded;
                        record.Display = ResourceDisplay::Applied;
                    }
                }
                else
                {
                    record.Fail(ResourceState::IncompleteMaterial, "包中缺少贴图 " + name);
                    useIndependentPaint();
                }
            }
            catch (const Cancelled &)
            {
                throw;
            }
            catch (const std::exception &error)
            {
                CheckCancelled(token);
                if (record.Display == ResourceDisplay::Covered)
                {
                    handled.insert(property);
                    continue;
                }
                record.Reason = error.what();
                d->Diagnostics.push_back("贴图未加载 " + property + " · " + error.what());
                handled.insert(property);
                useIndependentPaint();
            }
        }
        maps.DescribeEyes(d->Face, resolved);
        std::array<FabricPatterns, 8> patterns;
        for (int slot = 0; slot < int(patterns.size()); ++slot)
        {
            const auto &colors = ItemAt(d->Clothes.Get("parts"), slot).Get("colorInfo");
            for (int zone = 0; zone < 3; ++zone)
            {
                CheckCancelled(token);
                auto property = ClothingPattern{slot, zone}.Property();
                // 外部清单即使缺包，也不能与相同编号的内置图案混用。
                if (!references.contains(property))
                {
                    auto id = ItemAt(colors, zone).Int("pattern");
                    if (id <= 0 || id > INT_MAX)
                        continue;
                    auto &record = resolved[property] = ResourceResolution::For({"", int(id), 348, property});
                    if (inactivePattern({slot, zone}, record))
                        continue;
                    if (auto mask = IndependentPattern(int(id)))
                    {
                        record.State = ResourceState::Builtin;
                        record.Source = "builtin";
                        record.Substitute = mask->Name;
                        record.Texture(mask->Name);
                        maps.Store(property, std::move(*mask));
                    }
                    else
                    {
                        record.Fail(ResourceState::Unsupported, "没有对应的独立纹样，保留原卡选择和底色。");
                        continue;
                    }
                }
                patterns[slot].Masks[zone] = maps.Get(property);
            }
        }
        auto accessories = ParameterOf(document.Node("accessory"));
        auto points = Decode<Vector3>(pack.at("base"));
        auto &body = d->Body.Get("shapeValueBody");
        auto &face = d->Face.Get("shapeValueFace");
        if (progress)
            progress({350, 1000, "应用独立角色形变"});
        auto joint = [&](std::string name)
        {
            Vector3 pos{};
            auto &group = pack.at("joints").at(name);
            for (auto &idx : group)
                pos += points.at(idx.get<unsigned>());
            return pos / float(group.size());
        };
        const auto &shapes = pack.at("shapes");
        for (const auto &edit : Decode<Delta>(shapes.at(size_t(d->Sex))))
            points.at(edit.Index) += edit.Offset;
        auto &parts = pack.at("parts");
        auto headCorners = Decode<Corner>(parts.at("head").at("vertices"));
        auto headIndices = Decode<unsigned>(parts.at("head").at("indices"));
        const auto neutral = points;
        std::vector<Corner> lowerFace;
        std::vector<bool> included(points.size());
        for (auto &c : headCorners)
        {
            float u = c.UV.x * 1024, side = std::abs(c.UV.y * 1024 - 529.24f);
            if (u > 917 && side < 151 && !included.at(c.Index))
            {
                included[c.Index] = true;
                lowerFace.push_back(c);
            }
        }
        const ShapeChannels channels{joint("l-eye"), joint("l-shoulder"), joint("pelvis"), joint("l-knee"),
                                     joint("l-ankle"), d->Sex != 0};
        auto faceDeltas = [&](size_t i)
        {
            if (ShapeChannels::ControlsJaw(i))
            {
                std::vector<Delta> result;
                result.reserve(lowerFace.size());
                for (auto &c : lowerFace)
                {
                    auto offset = channels.Jaw(i, neutral[c.Index], c.UV);
                    if (LengthSquared(offset) > 1.e-15f)
                        result.push_back({c.Index, offset});
                }
                return result;
            }
            auto edits = Decode<Delta>(shapes.at(2 + ShapeChannels::FaceSource(i)));
            for (auto &edit : edits)
                edit.Offset = channels.Face(i, neutral.at(edit.Index), edit.Offset);
            return edits;
        };
        for (size_t i = 0; i < 59; ++i)
        {
            CheckCancelled(token);
            float weight = FaceWeight(face, i, d->Sex != 0);
            if (i == 57)
                weight = std::min(weight, .38f * .45f);
            if (weight != 0)
                for (const auto &edit : faceDeltas(i))
                    points.at(edit.Index) += edit.Offset * weight;
        }
        for (size_t i = 1; i < 33; ++i)
        {
            CheckCancelled(token);
            if (i == 9 || (!d->Sex && (i <= 8 || i == 32)))
                continue;
            float weight = Slider(body, i);
            if (i >= 2 && i <= 7)
                weight *= .25f;
            if (i >= 10)
                weight *= .53f;
            if (weight != 0)
                for (const auto &edit : Decode<Delta>(shapes.at(61 + ShapeChannels::BodySource(i))))
                    points.at(edit.Index) += channels.Body(i, neutral.at(edit.Index), edit.Offset) * weight;
        }
        auto center = joint("head");
        float floor = joint("ground").y;
        float neck = joint("neck").y;
        float headSize = .26f * Slider(body, 9);
        float height = HeightSlider(body);
        // 身高从足底向上累积到颈根，避免高个角色的脸、眼球和发饰随身高一起拉长。
        for (auto &v : points)
        {
            float head = std::clamp((v.y - neck + .40f) * 1.7f, 0.f, 1.f);
            v += (v - center) * (headSize * head);
            v.y += (std::min(v.y, neck) - floor) * .24f * height - floor;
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
        float faceLength = 1.f;
        for (auto &change : d->BoneModifiers)
        {
            CheckCancelled(token);
            if ((change.Name == "cf_J_FaceBase" || change.Name == "cm_J_FaceBase") && std::isfinite(change.Length))
                faceLength = std::clamp(change.Length, .72f, 1.33f);
            if (regions.Apply(change, points))
                adapted.insert(change.Name);
        }
        if (d->Sex)
        {
            ShapeFigure(points, body, face, joint("pelvis"), joint("l-knee"), joint("l-shoulder"), joint("head"),
                        joint("l-eye"), faceLength);
            SmoothFace(points, joint("l-eye"), joint("head"), headCorners, headIndices);
        }
        else
            ShapeMaleFace(points, joint("l-eye"), joint("head"), face);
        std::vector<Vector3> blink(points.size());
        auto closure = Decode<Delta>(shapes.at(94));
        for (auto &edit : closure)
            blink.at(edit.Index) = edit.Offset;
        FitEyelids(points, headCorners, blink, d->Sex != 0);
        for (auto &edit : closure)
            edit.Offset = blink[edit.Index];
        EarShape ears(face);
        // 使用未经扩展的头围贴合帽子和发束。耳廓从头侧过渡到耳轮逐渐向外，
        // 让收紧的发髻保持在耳后，避免下半耳被下颌和耳后头发吞没。
        auto scalpPoints = points;
        const auto earCenter = joint("head");
        for (const auto &edit : Decode<Delta>(shapes.at(2 + 56)))
        {
            auto &p = points.at(edit.Index);
            float amount = ShapeChannels::Ramp(Length(edit.Offset) / .072f) * (1 + headSize);
            float low = ShapeChannels::Ramp((.21f - (p.y - earCenter.y) / (1 + headSize)) * 3.6f);
            float width = (d->Sex ? .098f : .016f) + .027f * low;
            float raised = .022f * (1 - low);
            p += Vector3{std::copysign(width, p.x - earCenter.x), raised - .046f * low, -.027f} * amount;
        }
        if (ears.Extended())
        {
            auto base = Decode<Vector3>(pack.at("base"));
            Vector3 head{};
            const auto &joints = pack.at("joints").at("head");
            for (auto &idx : joints)
                head += base.at(idx.get<unsigned>());
            head = head / float(joints.size());
            for (const auto &edit : Decode<Delta>(pack.at("shapes").at(2 + 57)))
                points.at(edit.Index) += ears.Extend(base.at(edit.Index) - head, edit.Offset, 1 + headSize);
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
        // 耳垂中心由局部形变权重确定，不使用耳尖或整张头模的极值。外部耳饰仍然保留
        // 卡片中的两级局部变换，挂点只跟随本侧耳垂。
        std::array<Vector3, 2> lobes{};
        std::array<float, 2> influence{};
        for (const auto &edit : Decode<Delta>(shapes.at(2 + 58)))
        {
            auto p = (points.at(edit.Index) - earCenter) / (1 + headSize);
            auto side = p.x < 0 ? 0 : 1;
            float weight = LengthSquared(edit.Offset);
            lobes[side] += p * weight;
            influence[side] += weight;
        }
        for (int side : {0, 1})
            if (influence[side] > .00001f)
                rig.Earlobes[side] = lobes[side] / influence[side] + Vector3{side ? .009f : -.009f, .016f, .011f};
        HandJoints hands;
        rig.Weights = Decode<Skin>(pack.at("weights"));
        if (rig.Weights.size() != points.size())
            throw std::runtime_error("内置蒙皮权重数量无效");
        if (d->Sex)
            ShapeArms(points, rig.Weights, joint("l-shoulder"), joint("l-elbow"), joint("l-hand"), body);
        auto skeleton = part("rig", 0, scene->Root.get());
        auto attach = [&](const std::string &name, Vector3 pos, int parent)
        {
            auto n = node(name, parent < 0 ? scene->Root.get() : rig.Bones.at(parent));
            n->Position(pos);
            scene->Bones[name] = n;
            skeleton->Nodes.push_back(n);
            skeleton->ByName[name] = n;
            rig.Bones.push_back(n);
            rig.Rest.push_back(pos);
            return int(rig.Rest.size()) - 1;
        };
        auto add = [&](const std::string &name, const std::string &group, int parent)
        {
            attach(name, joint(group), parent);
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
            auto index = side + "finger-2-1", little = side + "finger-5-1";
            auto &joints = pack.at("joints");
            if (joints.contains(index) && joints.contains(little))
            {
                auto wrist = rig.Rest[idx + 2];
                bool left = idx == Rig::LeftArm;
                auto &palm = rig.Palms[left ? 0 : 1];
                palm = PalmFrame::FromKnuckles(joint(index) - wrist, joint(little) - wrist, left ? 1.f : -1.f);
                for (int digit = 0; digit < 5; ++digit)
                    for (int link = 0; link < 4; ++link)
                    {
                        auto guide = side + "finger-" + std::to_string(digit + 1) + "-" + std::to_string(link + 1);
                        if (joints.contains(guide))
                            palm.Guides[digit][link] = joint(guide) - wrist;
                    }
            }
            add(std::string("cf_J_LegUp00") + suffix, side + "upper-leg", 0);
            add(std::string("cf_J_LegLow01") + suffix, side + "knee", idx + 3);
            add(std::string("cf_J_Foot01") + suffix, side + "ankle", idx + 4);
        }
        add("N_hair_Root", "head", 4);
        add("N_Head", "head", 4);
        add("N_Face", "mouth", 4);
        add("N_Neck", "neck", 3);
        // 袖口和上臂的垂挂物分别跟随小臂和上臂的位置，朝向在动作更新时独立求解。
        for (int i = 0; i < 2; ++i)
        {
            int arm = i ? Rig::RightArm : Rig::LeftArm;
            auto drape = [&](std::string name, int parent, float t)
            {
                name += i ? "_R" : "_L";
                auto pos = rig.Rest[parent] * (1 - t) + rig.Rest[parent + 1] * t;
                return attach(name, pos, parent);
            };
            rig.Sleeves[i] = drape("N_Sleeve", arm + 1, .67f);
            rig.UpperDrapes[i] = drape("N_UpperDrape", arm, .29f);
        }
        // 挂点分别继承胸廓和骨盆。站姿的倾斜只作用于挂点，不会把肩部服装和下肢一起转动。
        rig.Back = attach("N_Back", rig.BackMount(), 2);
        rig.RearWaist = attach("N_Waist_b", rig.WaistMount(), 0);
        // 以两侧眼窝随滑杆形变后的位置为球心。眉毛、睫毛和眼睑继续由头骨及眨眼形变控制。
        const int leftEye = attach("EyeAim_L", joint("l-eye"), Rig::Head);
        const int rightEye = attach("EyeAim_R", joint("r-eye"), Rig::Head);
        if (progress)
            progress({550, 1000, "装配网格、纹理和蒙皮"});
        std::string sex = d->Sex ? "female" : "male";
        std::vector<int> hidden(points.size(), -1);
        LegCover legCover;
        bool coveredTorso = false;
        bool builtinBottom = false, longPants = false;
        std::vector<Vector3> skinNormals;
        std::shared_ptr<GpuMeshData> scalpMesh;
        auto mesh = [&](std::string name, std::string role, int slot, Vector4 tint)
        {
            CheckCancelled(token);
            auto &source = parts.at(name);
            auto &raw = pack.at("textures").at(source.value("texture", sex)).get_binary();
            auto texture = std::make_shared<GpuTextureData>();
            std::shared_ptr<const GpuTextureData> skinDetail;
            std::shared_ptr<GpuTextureData> lining;
            FaceDecalLayer decals;
            texture->Name = name;
            texture->Width = texture->Height = int(std::sqrt(double(raw.size()) / 4));
            texture->Format = 4;
            texture->Bytes = raw;
            if (texture->Bytes.size() != size_t(texture->Width) * texture->Height * 4 || !texture->Width)
                throw std::runtime_error("内置贴图大小不符");
            if (name == "high-poly")
                maps.Eyes(*texture, d->Face, OmitEyeLayer == "cornea" ? nullptr : &lining, token,
                          OmitEyeLayer, EyeTrace);
            else if (role == "head")
                skinDetail = maps.Skin(*texture, d->Face, token, &decals);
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
                        float tail = std::clamp((local + .003f) / .253f, 0.f, 1.f);
                        tail *= tail * (3 - 2 * tail);
                        pos.x += side * (.12f * Slider(brow, 0) + local * (.55f * Slider(brow, 2) - .119f) +
                                         .011f - .021f * tail);
                        float arch = band(local - .054f, .213f);
                        pos.y += .042f + .072f * Slider(brow, 1) + .030f * arch + .013f * tail +
                                 local * (.64f * (d->Face.Float("eyebrowTilt", .5f) - .5f) - .208f);
                        if (!d->Sex)
                        {
                            pos.y -= .024f + .020f * arch - .097f * local;
                            pos.x += side * local * .093f;
                            pos.z += .02f * tail;
                        }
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
                    if (role == "clothes" && slot == 7)
                        pos = FitPlatform(pos, std::min(PlatformStart, d->Heels.Height), name == "shoes04");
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
                            v.y += (v.y - center) * (.54f * Slider(brow, 3) + (d->Sex ? .019f : .132f));
                    }
                    for (auto &change : d->BoneModifiers)
                        if (AdjustBrow(change, fitted))
                            adapted.insert(change.Name);
                }
                if (role == "clothes")
                    for (auto &i : source.at("hide"))
                        hidden.at(i.get<size_t>()) = slot;
            }
            auto corners = role == "head" ? std::move(headCorners) : Decode<Corner>(source.at("vertices"));
            auto indices = role == "head" ? std::move(headIndices) : Decode<unsigned>(source.at("indices"));
            auto lashMap = name == "eyelashes02" ? maps.LashMask() : nullptr;
            std::vector<Vector3> lashBlink;
            if (role == "face" && slot == 2)
            {
                lashBlink.resize(links.size());
                for (size_t i = 0; i < links.size(); ++i)
                    for (int j = 0; j < 3; ++j)
                        lashBlink[i] += blink.at(links[i].Index[j]) * links[i].Weight[j];
            }
            bool strips = lashMap && FitLashStrips(corners, indices, fitted, lashBlink);
            if (strips)
                AppearanceMaps::PaintLashStrips(*texture, d->Face, *lashMap);
            else if (role == "face" && slot > 0)
                maps.BrowsAndLashes(*texture, d->Face, slot == 1);
            ApplyLayers(*texture, *d, role, slot, TextureLayout::Builtin, token, role == "head" ? &lining : nullptr);
            if (name == "eyelashes02" && !strips)
            {
                // 从毛根到毛尖逐渐向外眼角偏转。先按原始点号变形再计算法线，UV 缝处不会开裂。
                auto original = fitted;
                for (const auto &corner : corners)
                {
                    auto lash = LashLayout(corner.UV.x, corner.UV.y);
                    auto pos = original.at(corner.Index);
                    float bend = lash.Height * lash.Height;
                    pos.x += std::copysign(bend * (.009f + .020f * lash.Along), pos.x);
                    pos.y += bend * (lash.Upper ? -.014f : .011f);
                    fitted[corner.Index] = pos;
                }
            }
            std::vector<Vector3> barefoot;
            if (role == "body")
            {
                RelaxHands(rig, *scene, points);
                for (int side : {0, 1})
                    for (int finger = 0; finger < 5; ++finger)
                        for (int j = 0; j < 4; ++j)
                        {
                            auto guide = (side ? "r-finger-" : "l-finger-") + std::to_string(finger + 1) +
                                        "-" + std::to_string(j + 1);
                            if (pack.at("joints").contains(guide))
                                hands.Points[side][finger][j] = joint(guide);
                        }
                barefoot = points;
                legCover = FitClothes(rig, *scene, points, corners, indices, hidden, token, {headCorners, headIndices});
                if (coveredTorso)
                    CoverSuitTorso(rig, *scene, points, hidden, token);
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
                accumulate(headCorners, headIndices);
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
            if (role == "face" && slot == 0 && lining)
            {
                auto highlight = Color(d->Face.Get("hlColor"));
                highlight.w = maps.Get("ChaFileFace.hlId") ? 2.f : 1.f;
                material->Colors["IndependentCornea"] = highlight;
            }
            if (role == "body")
                SetNailPolish(*material, d->Body);
            if (role == "head")
                maps.SetLipFinish(*material, d->Face);
            if (role == "body" || role == "head")
            {
                auto gloss = d->Body.Float("skinGlossPower", .6f), metal = d->Body.Float("skinMetallicPower");
                material->Floats["IndependentGloss"] = std::isfinite(gloss) ? std::clamp(gloss * .5f, 0.f, 1.f) : .3f;
                material->Floats["IndependentMetal"] = std::isfinite(metal) ? std::clamp(metal, 0.f, 1.f) : 0.f;
            }
            renderer->Materials.push_back(material);
            renderer->Diffuse = texture;
            renderer->NormalMap = std::move(skinDetail);
            if (decals.Image)
            {
                material->Floats["IndependentDecalSpecular"] = decals.Specular;
                renderer->SurfaceMap = std::move(decals.Image);
            }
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
                if (role == "face" && slot == 0)
                    v.Attach(v.Position.x > 0 ? leftEye : rightEye);
                else if (role == "face" || role == "hair" || role == "accessory")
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
                    // 即使原鞋没有挪动这个点，抬跟对脚踝的二次收束也要能随脱鞋撤回。
                    if (LengthSquared(delta) <= 1.e-12f && d->Heels.Height <= .32f)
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
                    for (const auto &edit : i == 94 ? closure : faceDeltas(i - 2))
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
                GpuBlendFrame frame;
                frame.Weight = 100;
                for (unsigned i = 0; i < corners.size(); ++i)
                {
                    auto offset = lashBlink.at(corners[i].Index);
                    if (name == "eyelashes02" && !strips)
                    {
                        auto lash = LashLayout(corners[i].UV.x, corners[i].UV.y);
                        if (lash.Upper)
                        {
                            float closed = std::clamp(-offset.y * 12.f, 0.f, 1.f);
                            offset.y -= .018f * closed * lash.Height;
                            offset.z -= .022f * closed * lash.Height;
                        }
                    }
                    if (LengthSquared(offset) < 1.e-12f)
                        continue;
                    frame.Indices.push_back(i);
                    frame.Positions.push_back(offset);
                }
                if (!frame.Indices.empty())
                {
                    frame.Normals.resize(frame.Indices.size());
                    frame.Tangents.resize(frame.Indices.size());
                    GpuBlendShape lashShape;
                    lashShape.Name = "Blink";
                    lashShape.Frames.push_back(std::move(frame));
                    m->BlendShapes.push_back(std::move(lashShape));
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
            if (role == "head" && !scalpPoints.empty())
            {
                // 发根、帽子和刘海只需要原始头围。独立保留未延伸耳尖的表面，避免把发型同步横向拉宽。
                scalpMesh = std::make_shared<GpuMeshData>(*m);
                for (size_t i = 0; i < corners.size(); ++i)
                {
                    auto &position = scalpPoints.at(corners[i].Index);
                    std::memcpy(scalpMesh->VertexBytes.data() + i * sizeof(Vertex), &position, sizeof(position));
                }
                RefineSkin(*scalpMesh, token);
            }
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
        if (progress)
            progress({610, 1000, "装配服装和鞋履"});
        MissingSetBundles missingSet;
        SharedMaterialMaps materialMaps(catalog_, blockCache_);
        MeshOcclusion meshOcclusion;
        std::vector<DrapeBatch> drapes;
        auto mod = [&](std::string role, int slot, const ExtraCharacterAccessory *extra = nullptr)
        {
            auto field = role + ".parts[" + std::to_string(slot) + "].id";
            auto ref = extra ? (extra->Reference ? &*extra->Reference : nullptr) : referenceFor(field);
            const NativeAssetEntry *named = nullptr;
            // 原始 GUID 优先。没有 GUID 时，与详情页及导出共用相同的角色归属和匹配逻辑。
            if (!ref && role == "accessory")
            {
                auto &a = extra ? extra->Parameters : ItemAt(accessories.Get("parts"), slot);
                if (a.Int("id") != 99999999)
                    return false;
                const auto control = extensions.AccessoryControls.find(slot);
                AccessoryLookup lookup({slot, int(a.Int("type")),
                                        control == extensions.AccessoryControls.end() ? "" : control->second.Name},
                                       resources_ ? &resources_->Index : nullptr);
                if (resources_ && resources_->PackageOnly && lookup.HasTarget())
                    for (const auto &candidate : catalog_.Entries())
                        if (candidate.Category == lookup.Record.Original.Category && !candidate.Archive.empty() &&
                            lookup.Consider(candidate.Category, candidate.Id, candidate.Get("Name"), candidate.Guid,
                                            resources_->Index.Priority(candidate.Archive)))
                            named = &candidate;
                bool found = lookup.Finish();
                auto property = lookup.Record.Original.Property;
                resolved.insert_or_assign(property, std::move(lookup.Record));
                if (!found)
                    return false;
            }
            if (!ref && !named)
                return false;
            auto property = ref ? ref->Property
                                : "outfit.accessory" + std::to_string(slot) + ".ChaFileAccessory.PartsInfo.id";
            auto &record = ref ? resolved.try_emplace(property, ResourceResolution::For(*ref)).first->second
                               : resolved.at(property);
            record.Role = role;
            record.Slot = slot;
            if (ref)
                handled.insert(ref->Property);
            auto previous = scene->Renderers.size();
            auto previousParts = scene->Parts.size(), previousNodes = scene->Nodes.size();
            try
            {
                auto entry = ref ? catalog_.Resolve(*ref, &record) : *named;
                if (named)
                {
                    for (auto &provider : catalog_.SelectedMods())
                        if (Path(provider.Path) == named->Archive)
                            record.Identify(provider);
                }
                record.ResolvedId = entry.Id;
                record.Bundle = entry.Bundle;
                if (auto name = entry.Get("TexAB"); name.ends_with(".unity3d"))
                    record.TextureBundle = name;
                record.Model = d->Sex == 0 && !entry.MaleAsset.empty() && entry.MaleAsset != "0"
                               ? entry.MaleAsset : entry.Asset;
                record.State = ResourceState::MissingBundle;
                if (role == "clothes" && slot == 7)
                {
                    auto heels = ReadCharacterHeels(&entry, d->Diagnostics);
                    if (std::isfinite(heels.Height) && std::abs(heels.Height) <= 3.f)
                        d->Heels = std::move(heels);
                    else
                        d->Diagnostics.push_back("清单鞋跟高度超出范围，已忽略无效值");
                }
                auto *bundle = role == "clothes" && slot == 0 ? &missingSet.Top
                             : role == "clothes" && slot == 1 ? &missingSet.Bottom
                             : role == "hair" && slot == 0    ? &missingSet.BackHair
                                                              : nullptr;
                if (bundle)
                    *bundle = {entry.Archive, entry.Bundle};
                auto path = catalog_.Bundle(entry.Bundle, entry.Archive);
                record.Provider = Utf8(catalog_.Provider(path));
                record.State = ResourceState::Unsupported;
                if (bundle)
                    *bundle = {};
                auto sourceReader = store->Reader(path);
                auto &reader = *sourceReader;
                record.State = ResourceState::MissingModel;
                auto prefab = reader.Prefab(record.Model);
                record.State = ResourceState::Unsupported;
                auto &parameters = extra ? extra->Parameters
                                         : ItemAt((role == "hair"      ? d->Hair
                                                   : role == "clothes" ? d->Clothes
                                                                       : accessories)
                                                      .Get("parts"),
                                                  slot);
                Wearable wearable(prefab, rig, role, slot, parameters, body, entry.Get("Parent"),
                                  d->Hair.Float("unlockedSliders") != 0);
                auto parent = parameters.String("parentKey");
                if (parent.empty() || parent == "0")
                    parent = entry.Get("Parent");
                auto strength = DrapeBatch::Strength(role, slot, parent);
                std::optional<DrapeBatch> drape;
                if (KeepDrapeShapes || strength > 0 || (role == "hair" && !wearable.Spring().Fixed))
                    drape.emplace(prefab, parameters.Get("dictBundle"), strength, role == "hair");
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
                std::map<int64_t, StrandSettings> strandNodes;
                bool accessoryHair = role == "accessory" &&
                    std::any_of(prefab.Components.begin(), prefab.Components.end(), [](const auto &component)
                    {
                        return component.ClassId == 114 && component.Data.Float("typeHair") != 0;
                    });
                if (role == "hair")
                {
                    std::map<int64_t, int64_t> nodes;
                    for (auto &c : prefab.Components)
                        if (c.ClassId == 137 || c.ClassId == 23)
                            nodes[c.PathId] = c.NodeId;
                    for (auto &c : prefab.Components)
                    {
                        if (c.ClassId != 114)
                            continue;
                        if (c.Data.Has("rendHair"))
                            for (const auto &p : c.Data.Get("rendHair").Array())
                                if (auto it = nodes.find(p.Int("m_PathID")); p.Int("m_FileID") == 0 && it != nodes.end())
                                    strandNodes[it->second] = {true, c.Data.Float("useTopColor", 1) != 0,
                                                               c.Data.Float("useUnderColor", 1) != 0};
                        if (!c.Data.Has("rendAccessory"))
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
                const FabricPatterns *print = nullptr;
                if (role == "clothes" && slot >= 0 && slot < int(patterns.size()) && patterns[slot].Active())
                {
                    auto &pattern = patterns[slot];
                    for (auto &c : prefab.Components)
                        if (c.ClassId == 114 && c.Data.Has("uvScalePattern"))
                        {
                            auto &uv = c.Data.Get("uvScalePattern");
                            pattern.Scale = {uv.Float("x", 1), uv.Float("y", 1)};
                            break;
                        }
                    print = &pattern;
                }
                std::map<std::tuple<int, int64_t, int, StrandSettings>, Surface> surfaces;
                bool suppressed = false, bodySpace = false;
                for (auto &r : prefab.Renderers)
                {
                    CheckCancelled(token);
                    auto source = wearable.Visible(r);
                    if (!source)
                        continue;
                    // 部分整套发型把同一预制件同时登记在后发及附加发槽。按真实节点和网格去重，
                    // 附加槽独有的刘海、发髻依然参与装配。
                    if (role == "hair" && slot == 3 &&
                        std::any_of(scene->Renderers.begin(), scene->Renderers.end(), [&](auto &loaded)
                                    {
                                        return loaded->Role == "hair" && loaded->Slot == 0 && loaded->Part &&
                                               loaded->Part->Prefab.Bundle == path && loaded->Part->Prefab.Asset == entry.Asset &&
                                               loaded->Source.NodeId == r.NodeId && loaded->Source.Mesh.PathId == r.Mesh.PathId;
                                    }))
                    {
                        suppressed = true;
                        continue;
                    }
                    bool visible = true, receive = true;
                    int casting = 1;
                    for (auto &edit : d->MaterialEdits)
                        if (edit.Kind == "renderer" && edit.ObjectType == type && edit.Slot == slot &&
                            edit.Name == source->Name)
                        {
                            d->UsedMaterialEdits.insert(size_t(&edit - d->MaterialEdits.data()));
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
                    if (drape)
                        drape->Capture(r, *m);
                    auto springWeights = wearable.SpringWeights(r, *m);
                    std::vector<Vector3> pivots;
                    if (wearable.Fit(*base, mount, role == "clothes" && slot == 7 ? &d->Heels : nullptr,
                                     d->BoneModifiers, drape && role == "hair" && !drape->Empty() ? &pivots : nullptr))
                        bodySpace = true;
                    if (drape)
                        drape->CapturePivots(r, pivots);
                    base->Node = node(source->Name, scene->Root.get());
                    auto group = part(role, slot, base->Node);
                    group->Nodes.push_back(base->Node);
                    base->Part = group->Definition;
                    base->Part->Prefab = {path, record.Model};
                    base->Part->Parameters = parameters;
                    base->Part->Spring = wearable.Spring();
                    base->Part->SpringWeights = std::move(springWeights);
                    if (role == "clothes")
                        base->Part->CoveredBySlot = coveredBy.at(slot);
                    // 支持同一个网格的多个材质，保留每段索引和对应贴图。
                    auto count = std::min(m->Submeshes.size(), std::max<size_t>(1, r.Materials.size()));
                    auto first = scene->Renderers.size();
                    bool collar = false;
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
                        StrandSettings strands{accessoryHair};
                        if (auto binding = strandNodes.find(r.NodeId); dye < 0 && binding != strandNodes.end())
                            strands = binding->second;
                        auto [surface, inserted] = surfaces.try_emplace(std::tuple{ptr.FileId, ptr.PathId, dye, strands});
                        if (inserted)
                            surface->second = LoadSurface(reader, ptr, entry, *d, parameters, role, slot, dye,
                                                          materialMaps, path, token, &record, strands, print);
                        for (auto &image : {surface->second.Normal, surface->second.Properties, surface->second.Finish,
                                            surface->second.Emissive})
                            if (image)
                                record.Texture(image->Name);
                        renderer->Diffuse = surface->second.Texture;
                        renderer->NormalMap = surface->second.Normal;
                        renderer->SurfaceMap = surface->second.Properties;
                        renderer->FinishMap = surface->second.Finish;
                        renderer->GlowLayer = surface->second.GlowLayer;
                        renderer->ClothDetail = surface->second.ClothDetail;
                        renderer->EmissiveMap = surface->second.Emissive;
                        renderer->Materials.push_back(surface->second.Material);
                        if (surface->second.MissingOcclusion && !meshOcclusion.Apply(*renderer, record, token))
                            record.FallbackTexture(surface->second.Material->Name + " · 缺少遮蔽图，沿用默认环境光");
                        materialMaps.Bind(*renderer, reader, path, token, &record);
                        for (const auto &map : {renderer->StrandDetail, renderer->ReflectionCube, renderer->RefractionCube})
                            if (map)
                                record.Texture(map->Name);
                        if (drape)
                            drape->Track(renderer);
                        collar |= surface->second.Material->Floats.contains("IndependentPile");
                        scene->Renderers.push_back(renderer);
                    }
                    if (collar && parameters.String("parentKey") == "N_Back")
                        for (size_t i = first; i < scene->Renderers.size(); ++i)
                            FitCollar(rig, *scene->Renderers[i]->Mesh, token);
                }
                if (previous == scene->Renderers.size() && suppressed)
                {
                    record.State = ResourceState::Available;
                    record.Display = ResourceDisplay::Covered;
                    record.Reason = "重复网格或卡内材质可见性设置已隐藏此部件。";
                    return true;
                }
                if (previous == scene->Renderers.size())
                {
                    record.State = ResourceState::MissingModel;
                    throw std::runtime_error("未找到可显示的网格");
                }
                if (!named)
                    record.Source = "MOD";
                if (record.State != ResourceState::IncompleteMaterial)
                    record.State = ResourceState::Loaded;
                if (mount)
                    adapted.insert(mountName);
                if (bodySpace)
                    d->Diagnostics.push_back("配饰 " + std::to_string(slot + 1) +
                                             " 已按随卡网格的全身绑定位置贴合，避免重复叠加挂点偏移");
                if (named)
                    d->Diagnostics.push_back("配饰 " + std::to_string(slot + 1) +
                        (record.Origin == ResourceOrigin::Manual ? " 已手动指定 MOD " : " 已按卡内名称匹配随卡 MOD ") +
                        entry.Get("Name") + "，原 PNG 不含此映射");
                if (role == "clothes")
                {
                    if ((slot == 0 || slot == 2) && entry.Get("Coordinate") == "1")
                        coveredBy[slot + 1] = slot;
                    if (slot == 0 && entry.Get("NotBra") == "1")
                        coveredBy[2] = slot;
                    if (slot == 0 && !entry.Get("OverBodyMask").empty() && entry.Get("OverBodyMaskAB") == entry.Bundle)
                    {
                        try
                        {
                            if (auto image = NamedTexture(reader, entry.Get("OverBodyMask"), 128))
                                coveredTorso = MasksWholeBody(*image);
                        }
                        catch (const Cancelled &)
                        {
                            throw;
                        }
                        catch (const std::exception &)
                        {
                            d->Diagnostics.push_back("无法解码上衣遮挡图，保留按衣片计算的遮挡");
                        }
                    }
                }
                if (drape && !drape->Empty())
                    drapes.push_back(std::move(*drape));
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
                if (record.Display == ResourceDisplay::Covered)
                    return true;
                record.Reason = error.what();
                record.Source.clear();
                // 同一 GUID 下可能只有鞋履而没有上衣。保留目录解析器的类别和条目号，避免误报整包缺失。
                d->Diagnostics.push_back(field + " 未能加载 · " + error.what());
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
        std::vector<int> layers;
        // 上下装都无法读取，且原本使用同一个套装包时，给两个槽位各自保留独立的替代网格。
        bool topLoaded = mod("clothes", 0), bottomLoaded = mod("clothes", 1);
        auto top = referenceFor("clothes.parts[0].id"), bottom = referenceFor("clothes.parts[1].id");
        bool outfit =
            d->Sex && !topLoaded && !bottomLoaded && top && bottom && !top->Guid.empty() && top->Guid == bottom->Guid;
        // 同套的袖口与上衣可以搭配其它包的裙子。不要因为已读取下装而放弃上身的套装信息。
        auto gloves = referenceFor("clothes.parts[4].id");
        bool matchingSleeves = d->Sex && !topLoaded && top && gloves && !top->Guid.empty() && top->Guid == gloves->Guid;
        auto hints = ReadCostumeHints(document.Cover());
        const auto preferences = resources_ ? resources_->Index.Outfit : OutfitPreferences{};
        auto &styles = d->Sex ? independent::Female : independent::Male;
        // 外部编号只用于查原清单，不拿它作独立服装编号。替代偏好仅作用于没有加载的衣片。
        bool manualStyle = preferences.Style > 0 && preferences.Style <= int(std::size(styles));
        if (!assigned(1) && !bottomLoaded && top && !topLoaded && manualStyle && d->Sex)
            d->Diagnostics.push_back("单件连衣裙缺失，所选上、下装将一同替代连衣裙。");
        bool sleeveSet = matchingSleeves && hints.Shoulders > 0;
        // 对独立下装的选择只影响缺件，完整的单件连衣裙及其覆盖的下层优先。
        int lower = preferences.Bottom;
        if (!lower && !manualStyle && bottom && !bottomLoaded && coveredBy[1] < 0 && assigned(0))
        {
            if ((hints.DividedLegs || hints.BeltSeam) && !assigned(5) && !assigned(6))
                lower = 1;
            else if (hints.LongHem)
                lower = 2;
        }
        auto makeLower = [&](int slot, const Parameter &garment)
        {
            auto name = lower == 1 ? "tailored_trousers" : lower == 2 ? "long_skirt" : "a_line_skirt";
            auto piece = generated(name, "clothes", slot, garment);
            if (lower == 3)
            {
                auto cut = hints;
                cut.CompactSkirt = true;
                BuildSkirt(*piece, rig, ItemAt(d->Clothes.Get("parts"), 0), garment, cut);
            }
            else
                BuildBottom(*piece, rig, garment, hints, points, Decode<Corner>(parts.at("body").at("vertices")),
                            lower == 1);
            scene->Renderers.push_back(piece);
            longPants = lower == 1;
            builtinBottom = true;
            auto reason = preferences.Bottom ? "本卡手选" : lower == 2 ? "腰下连续宽摆" :
                          hints.DividedLegs ? "双腿持续分离" : "腰线与双侧裤缝，裁切估计";
            d->Diagnostics.push_back(std::string("独立下装 · ") + (longPants ? "长裤" : lower == 2 ? "长裙" : "A 字短裙") +
                                     " · " + reason);
        };
        bool separates = d->Sex && top && bottom && !topLoaded && !bottomLoaded && !outfit && hints.Torso;
        bool roundNeck = hints.Torso && hints.NeckOpening >= .38f && !sleeveSet;
        // 某些卡只保存原版衣片的替换贴图。独立版型用自己的网格和匹配的 UV 分区承载它，
        // 不把无关槽位的贴图或别套卡的图案当作本件衣服的底图。
        auto patternFor = [&](int slot, std::string_view name, int type = 1) -> std::shared_ptr<const GpuTextureData>
        {
            for (auto &edit : d->MaterialEdits)
                if (edit.ObjectType == type && edit.Slot == slot && edit.Name == name && edit.Kind == "texture" &&
                    edit.Property == "_MainTex" && edit.Texture)
                {
                    CheckCancelled(token);
                    try
                    {
                        auto pattern = std::make_shared<GpuTextureData>(ImageLayer(*edit.Texture, TextureLayout::Builtin));
                        if (edit.Scale.empty() && edit.Offset.empty())
                            d->UsedMaterialEdits.insert(size_t(&edit - d->MaterialEdits.data()));
                        if (type == 2)
                            return CutPatch(*pattern);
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
            if (slot == 1 && lower)
            {
                makeLower(slot, garment);
                continue;
            }
            if (!slot && lower && !assigned(1) && top && !bottomLoaded)
            {
                auto shirt = generated("high_collar", "clothes", 0, garment);
                BuildDress(*shirt, rig, garment, pack.at("textures").at("brocade").get_binary(), true, {}, &hints);
                scene->Renderers.push_back(shirt);
                makeLower(slot, garment);
                continue;
            }
            if (slot <= 1 && manualStyle)
            {
                const auto &variant = styles[preferences.Style - 1];
                auto tint = Color(ItemAt(garment.Get("colorInfo"), 0).Get("baseColor"));
                mesh(variant.Mesh + ("_" + std::to_string(slot)), "clothes", slot, tint);
                if (slot == 0 && top && d->Sex && !assigned(1) && !bottomLoaded)
                {
                    mesh(std::string(variant.Mesh) + "_1", "clothes", slot, tint);
                    builtinBottom = true;
                }
                builtinBottom |= slot == 1;
                d->Diagnostics.push_back(std::string(slot ? "下装" : "上衣") + " · 手动选择独立" + variant.Name);
                continue;
            }
            if (slot == 1 && bottom && !manualStyle && !hints.CompactSkirt)
                d->Diagnostics.push_back("下装长度证据不足，采用默认版型。可在替代服装中单独选择下装。");
            if ((outfit && slot <= 1) || (sleeveSet && slot == 0) ||
                (separates && ((slot == 0 && (roundNeck || hints.TaperedCuff)) ||
                               (slot == 1 && hints.CompactSkirt))))
            {
                if (!slot)
                {
                    auto shirt = generated(roundNeck ? "scoop_neck" : "high_collar", "clothes", 0, garment);
                    if (sleeveSet)
                        BuildBodice(*shirt, rig, garment, hints);
                    else
                        BuildDress(*shirt, rig, garment, pack.at("textures").at("brocade").get_binary(), true,
                                   {}, &hints);
                    scene->Renderers.push_back(shirt);
                    d->Diagnostics.push_back(roundNeck ? "上衣缺失，按领口轮廓生成独立圆领上衣" : "上衣缺失，使用独立立领版型");
                }
                else
                {
                    auto skirt = generated(hints.CompactSkirt ? "a_line_skirt" : "layered_skirt", "clothes", 1, garment);
                    BuildSkirt(*skirt, rig, ItemAt(d->Clothes.Get("parts"), 0), garment, hints);
                    scene->Renderers.push_back(skirt);
                    builtinBottom = true;
                    d->Diagnostics.push_back(hints.CompactSkirt ? "下装缺失，按窄下摆生成双层 A 字裙"
                                                               : "下装缺失，使用独立分层裙，按封面估算裙摆与配色");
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
                {
                    if (id == PleatedSkirt && PleatedSkirtHidden(d->MaterialEdits))
                    {
                        d->Diagnostics.push_back("卡片已隐藏两种百褶裙状态，保留下层服饰");
                        continue;
                    }
                    auto pleats = patternFor(slot, "cf_m_bot_sailormini");
                    if (id == PleatedSkirt || pleats)
                    {
                        auto skirt = generated("pleated_skirt", "clothes", slot, garment);
                        BuildPleatedSkirt(*skirt, rig, pleats, garment);
                        scene->Renderers.push_back(skirt);
                        builtinBottom = true;
                        d->Diagnostics.push_back(pleats ? "使用卡片自带图案与独立百褶裙版型"
                                                       : "使用卡片配色与独立百褶裙版型");
                        continue;
                    }
                }
                if (slot == 6 && (socks = patternFor(slot, "cf_m_socks_normal")))
                {
                    layers.push_back(slot);
                    d->Diagnostics.push_back("使用卡片自带图案与独立短袜版型");
                    continue;
                }
                if ((slot == 2 && (id == 1 || id == 4 || id == 10 || id == 19 || id == 211)) ||
                    (slot == 3 && (id == 1 || id == 2 || id == 5 || id == 8)) || (slot == 6 && id == LongSocks))
                {
                    layers.push_back(slot);
                    d->Diagnostics.push_back("服饰槽 " + std::to_string(slot + 1) + " 的编号 " + std::to_string(id) +
                                             (slot == 6 ? " 使用独立长袜版型和卡片配色" : " 使用独立内搭版型和卡片配色"));
                    continue;
                }
            }
            if ((slot == 5 && (id == Tights || id == MeshTights)) || (slot == 3 && id == StrapShorts) ||
                (slot == 4 && (outfit || sleeveSet)))
            {
                layers.push_back(slot);
                if (slot == 5 && id == MeshTights)
                    d->Diagnostics.push_back("连裤袜采用独立菱格织纹和卡片配色");
                if (slot == 4)
                {
                    d->Diagnostics.push_back("手套模型缺失，使用贴合手臂与手指的独立手套");
                    if (!manualStyle && (hints.Shoulders > 0 || hints.ShortSleeves))
                    {
                        if (hints.Shoulders == 0)
                        {
                            auto dye = Color(ItemAt(garment.Get("colorInfo"), 0).Get("baseColor"));
                            hints.SleeveColor = {dye.x, dye.y, dye.z};
                        }
                        auto sleeves = generated(hints.Shoulders > 0 ? "flared_sleeves" : "short_sleeves", "clothes", slot, garment);
                        BuildSleeves(*sleeves, rig, hints);
                        scene->Renderers.push_back(sleeves);
                        d->Diagnostics.push_back("袖口按卡片封面轮廓与服装配色近似生成");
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
                BuildDress(*dress, rig, garment, pack.at("textures").at("brocade").get_binary(), false, {},
                           missing ? &hints : nullptr);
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
        const bool shoeLoaded = mod("clothes", 7);
        if (assigned(7))
        {
            // 先解析清单和原鞋，再决定缺件时的高度。显式零不能被旧的校正值覆盖。
            std::string origin;
            if (d->Heels.HasRoot)
                origin = "MOD 清单（优先）";
            else if (shoeLoaded)
                origin = "原鞋模型（未提供根偏移）";
            else if (preferences.CorrectHeight)
            {
                d->Heels.Height = preferences.Height;
                origin = "此卡手动校正";
            }
            else
                origin = "默认平底（无可靠高度）";
            d->Diagnostics.push_back("鞋跟高度 " + std::to_string(d->Heels.Height) + " · " + origin +
                (preferences.CorrectHeight && (shoeLoaded || d->Heels.HasRoot) ? "，未使用手动值 " +
                    std::to_string(preferences.Height) : ""));
        }
        std::string shoeReason = "原鞋可用，替代选项保留";
        if (!shoeLoaded && assigned(7))
        {
            int shoeStyle = preferences.Shoes;
            shoeReason = "按本卡手选";
            if (!shoeStyle)
            {
                if (!referenceFor("clothes.parts[7].id"))
                {
                    shoeStyle = shoes.Int("id") == 10 ? 3 : shoes.Int("id") == 2 ? 2 : 1;
                    shoeReason = "独立编号映射";
                }
                else
                {
                    // 长筒轮廓、配套袜靴与鞋面分区着色优先。鞋型线索不能推断根高度。
                    auto socksRef = referenceFor("clothes.parts[6].id");
                    auto shoeRef = referenceFor("clothes.parts[7].id");
                    auto dye = Color(ItemAt(shoes.Get("colorInfo"), 0).Get("baseColor"));
                    auto trim = Color(ItemAt(shoes.Get("colorInfo"), 1).Get("baseColor"));
                    float contrast = std::abs(dye.x - trim.x) + std::abs(dye.y - trim.y) + std::abs(dye.z - trim.z);
                    bool coordinated = socksRef && !shoeRef->Guid.empty() && socksRef->Guid == shoeRef->Guid;
                    shoeStyle = ChooseFootwear(hints, longPants, assigned(5) || assigned(6), coordinated, contrast);
                    shoeReason = longPants ? "长裤遮挡鞋帮" : shoeStyle == 4 ? "双侧靴口与连续靴筒"
                               : hints.LowerLegs ? "踝部或袜筒分界，靴筒证据不足"
                               : "足部轮廓不足，按鞋袜及鞋面配色低置信度估计";
                    if (coordinated)
                        shoeReason += "，鞋袜同包";
                }
            }
            const float pitch = std::min(PlatformStart, d->Heels.Height);
            if (shoeStyle == 3)
            {
                auto trainers = generated("high_tops", "clothes", 7, shoes);
                BuildBoots(*trainers, rig, shoes, pitch, points, Decode<Corner>(parts.at("body").at("vertices")), true);
                scene->Renderers.push_back(trainers);
                for (size_t i = 0; i < points.size(); ++i)
                    if (points[i].y < 1.04f)
                        hidden[i] = 7;
                d->Diagnostics.push_back("鞋履按卡片配色生成独立高帮运动鞋");
            }
            else if (shoeStyle == 4)
            {
                auto boots = generated("heeled_boots", "clothes", 7, shoes);
                BuildBoots(*boots, rig, shoes, pitch, points,
                           Decode<Corner>(parts.at("body").at("vertices")));
                scene->Renderers.push_back(boots);
                for (size_t i = 0; i < points.size(); ++i)
                    if (points[i].y < 3.34f + (rig.Rest[9].y - 4.76f) * .65f - BootHeightOffset(pitch))
                        hidden[i] = 7;
                d->Diagnostics.push_back("鞋履模型缺失，已按当前鞋跟高度生成独立靴型");
            }
            else
                mesh(independent::Shoes[shoeStyle == 2].Mesh, "clothes", 7,
                     Color(ItemAt(shoes.Get("colorInfo"), 0).Get("baseColor")));
            AddPlatform(*scene, rig, *scene->Renderers.back(), d->Heels.Height);
        }
        if (assigned(7) || preferences.Shoes)
        {
            constexpr const char *names[]{"自动", "皮鞋", "运动鞋", "高帮鞋", "长靴"};
            auto found = std::find_if(scene->Renderers.begin(), scene->Renderers.end(), [](const auto &r)
            {
                return r->Role == "clothes" && r->Slot == 7 && r->Part && r->Mesh;
            });
            auto actual = found == scene->Renderers.end() ? std::string("无鞋履") : (*found)->Part->Prefab.Asset;
            d->Diagnostics.push_back(std::string("替代鞋型选择 · ") + names[std::clamp(preferences.Shoes, 0, 4)] +
                "，实际 · " + actual + " · " + (!assigned(7) ? "未设置鞋履" : shoeReason) +
                (assigned(7) && !shoeLoaded && d->Heels.Height > PlatformStart ? "，超出足弓范围部分使用独立底台" : ""));
        }
        auto skin = Color(d->Body.Get("skinColor"));
        mesh("body", "body", 0, skin);
        std::vector<Vector3> pattern;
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
            bool fitted = slot == 2 || (slot == 3 && info.Int("id") != StrapShorts);
            auto name = slot == 2   ? "camisole"
                        : slot == 3 ? (fitted ? "under_shorts" : "strap_shorts")
                        : slot == 4 ? "gloves"
                        : slot == 6 ? (socks ? "socks" : "long_socks")
                                    : "tights";
            garment->Node = node(name, scene->Root.get());
            garment->Role = "clothes";
            garment->Slot = slot;
            auto group = part(garment->Role, slot, garment->Node);
            group->Nodes.push_back(garment->Node);
            garment->Part = group->Definition;
            garment->Part->Prefab = {"builtin", name};
            garment->Part->Parameters = info;
            // 内置半身裙和短裤覆盖打底裤，长裤还要覆盖连裤袜。外部开衩下装保留露出的内层。
            if (((slot == 3 || slot >= 5) && longPants) || (slot == 3 && builtinBottom))
                garment->Part->CoveredBySlot = 1;
            if (slot == 2 && !topLoaded && assigned(0))
                garment->Part->CoveredBySlot = 0;
            if (fitted && pattern.empty())
            {
                // 用形变前的体表坐标裁版。身高和围度滑块只改变衣片网格，不改变缝边位置。
                auto base = Decode<Vector3>(pack.at("base"));
                auto corners = Decode<Corner>(parts.at("body").at("vertices"));
                pattern.reserve(corners.size());
                for (auto &corner : corners)
                    pattern.push_back(base.at(corner.Index));
            }
            auto indices = Decode<unsigned>(parts.at("body").at("indices"));
            BuildBodyLayer(*garment, rig, **model, info, skin, indices, pattern);
            if (slot == 6 && socks && garment->Diffuse)
                garment->Diffuse = socks;
            if (garment->Diffuse)
                scene->Renderers.push_back(garment);
        }
        mesh("head", "head", 0, skin);
        // 贴体衣物已沿用原始下肢索引，此时才可细分，避免把体表三角形错配到服装上。
        for (auto &r : scene->Renderers)
            if (r->Part->Prefab.Bundle == "builtin" &&
                (r->Role == "body" || r->Role == "head" || r->Mesh->Name == "tights" ||
                 r->Mesh->Name == "strap_shorts" || r->Mesh->Name == "gloves" || r->Mesh->Name == "socks" ||
                 r->Mesh->Name == "camisole" || r->Mesh->Name == "under_shorts" || r->Mesh->Name == "long_socks"))
                RefineSkin(*r->Mesh, token);
        // 长靴仅遮住靴筒以内的袜子。内层保留完整网格，去掉靴子时恢复显示。
        auto cuffs = BootCuffs(*scene, rig, token);
        float cuff = std::min(cuffs[0], cuffs[1]);
        auto splitLining = [&](LegCover cover)
        {
            if (cover.Top <= 0)
                return;
            for (size_t i = 0, total = scene->Renderers.size(); i < total; ++i)
            {
                auto r = scene->Renderers[i];
                if (r->Role != "clothes" || (r->Slot != 5 && r->Slot != 6) || r->Part->CoveredBySlot >= 0)
                    continue;
                if (IsBootTrim(*r, *scene))
                    continue;
                if (cover.Slot != 7 && r->Part->Prefab.Bundle != "builtin")
                {
                    // 外裤遮住整段贴身连裤袜，脚踝以下及腰带上方仍由袜槽单独控制。
                    if (!cover.Trousers || r->Slot != 5 || !r->Mesh)
                        continue;
                    auto &m = *r->Mesh;
                    float high = -100, low = 100;
                    for (int j = 0; j < m.VertexCount; ++j)
                    {
                        float y = m.Read(0, j, 1);
                        high = std::max(high, y);
                        low = std::min(low, y);
                    }
                    if (high < rig.Rest[8].y || high > rig.Rest[2].y || low > 1.25f)
                        continue;
                }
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
        if (progress)
            progress({730, 1000, "装配发型和发饰"});
        bool backHair = mod("hair", 0);
        bool frontHair = mod("hair", 1);
        const auto &front = ItemAt(d->Hair.Get("parts"), 1);
        auto fringeStyle = !frontHair && !referenceFor("hair.parts[1].id") ? FrontShape(front) : FrontStyle::None;
        for (int i = 2; i < 4; ++i)
            mod("hair", i);
        bool hat = false;
        // 后续会往场景中追加配饰、发片和发根。只保留网格，避免持有失效的渲染器列表迭代器。
        auto headEntry = std::find_if(scene->Renderers.begin(), scene->Renderers.end(),
                                      [](const auto &r) { return r->Role == "head" && r->Mesh; });
        if (headEntry == scene->Renderers.end())
            throw std::runtime_error("缺少独立头部网格");
        auto headMesh = scalpMesh ? scalpMesh : (*headEntry)->Mesh;
        auto headRenderer = *headEntry;
        auto earMesh = headRenderer->Mesh;
        std::shared_ptr<NativeSceneRenderer> fittedCap;
        if (progress)
            progress({810, 1000, "装配挂件和扩展配饰"});
        auto accessory = [&](int i, const Parameter &a, const ExtraCharacterAccessory *extra = nullptr)
        {
            if (a.Int("type") <= 350 || mod("accessory", i, extra))
                return;
            auto key = "outfit.accessory" + std::to_string(i) + ".ChaFileAccessory.PartsInfo.id";
            if (!resolved.contains(key) && !(extra && extra->Reference))
            {
                auto &missing = resolved[key];
                missing = ResourceResolution::For({"", int(a.Int("id")), int(a.Int("type")), key});
                missing.Slot = i;
                missing.State = ResourceState::Builtin;
            }
            bool matchingCrest = sleeveSet && references.contains(key) && references.at(key).Guid == top->Guid;
            if (!hat && outfit && references.contains(key) && references.at(key).Guid == top->Guid &&
                handled.contains(key) && a.Int("type") == 351 && a.String("parentKey") == "N_Head_top" &&
                LengthSquared(hints.Ribbon) > .01f)
            {
                auto pins = generated("ribbon_pins", "accessory", i, a);
                BuildHairPins(*pins, rig, a, hints, 1 + headSize);
                scene->Renderers.push_back(pins);
                hat = true;
                d->Diagnostics.push_back("套装头饰缺失，按卡片封面两侧的点缀色生成独立缎带发簪近似显示");
                return;
            }
            if (!hat && (hints.CroppedCrown || matchingCrest) && hints.Shoulders > 0 && a.Int("type") == 351 &&
                a.String("parentKey") == "N_Head_top" && handled.contains(key))
            {
                auto pins = generated("paired_crest", "accessory", i, a);
                BuildCrest(*pins, rig, hints, 1 + headSize);
                scene->Renderers.push_back(pins);
                hat = true;
                d->Diagnostics.push_back("头顶发饰模型缺失，使用与套装配色一致的独立双弧发簪近似显示");
                return;
            }
            if (handled.contains(key) || (extra && extra->Reference))
            {
                // 缺失的手饰仅在明确指定某根手指时提供近节指环，手背和手腕挂点仍保留诊断。
                if (a.Int("type") == 361 && HandJoints::Mount(a.String("parentKey")) >= 0)
                {
                    constexpr Ornament substitute{361, 2, "镶珠指环", "bead_ring", "N_Middle_R"};
                    auto ring = generated(substitute.Mesh, "accessory", i, a);
                    BuildOrnament(*ring, rig, a, substitute, 1 + headSize);
                    scene->Renderers.push_back(ring);
                    d->Diagnostics.push_back("配饰 " + std::to_string(i + 1) + " 缺失，按指节挂点使用独立镶珠指环");
                    return;
                }
                // 有的包只保留左右耳饰的两个清单项。挂到其他部位的同类配件不能作为耳坠。
                auto parent = a.String("parentKey");
                if (a.Int("type") == 352 && (parent == "N_Earring_L" || parent == "N_Earring_R"))
                {
                    auto ref = extra && extra->Reference ? &*extra->Reference
                                                        : (references.contains(key) ? &references.at(key) : nullptr);
                    bool pair = ref && std::any_of(references.begin(), references.end(), [&](auto &entry)
                    {
                        auto &other = entry.second;
                        return other.Category == 352 && other.Guid == ref->Guid && other.Slot != ref->Slot;
                    });
                    auto ring = generated(pair ? "chain_drop" : "earring", "accessory", i, a);
                    BuildEarring(*ring, rig, a, *earMesh, 1 + headSize, pair);
                    ring->Part->Prefab.Asset = ring->Mesh->Name;
                    scene->Renderers.push_back(ring);
                    d->Diagnostics.push_back("配饰 " + std::to_string(i + 1) + " 缺少耳饰模型，按挂点使用独立耳饰");
                }
                return;
            }
            auto parent = a.String("parentKey");
            auto id = a.Int("id");
            if (auto model = MatchOrnament(a))
            {
                auto ornament = generated(model->Mesh, "accessory", i, a);
                BuildOrnament(*ornament, rig, a, *model, 1 + headSize);
                scene->Renderers.push_back(ornament);
                d->Diagnostics.push_back("配饰 " + std::to_string(i + 1) + " 使用独立" + model->Name + "近似显示");
                return;
            }
            if (a.Int("type") == 351 &&
                ((parent == "N_Head" && id == 4) || (parent == "N_Head_top" && (id == 17 || id == 39)) ||
                 (parent == "N_Hitai" && (id == 17 || id == 106)) || (parent == "N_Nose" && (id == 17 || id == 20)) ||
                 (parent == "N_Hair_pony" && id == 7)))
            {
                auto piece = generated("headpiece", "accessory", i, a);
                BuildHeadpiece(*piece, rig, a, 1 + headSize);
                piece->Part->Prefab.Asset = piece->Mesh->Name;
                scene->Renderers.push_back(piece);
                d->Diagnostics.push_back("配饰 " + std::to_string(i + 1) + " 按卡片配色和挂点生成独立头饰");
                return;
            }
            if (a.Int("type") == 351 && ((parent == "N_Hitai" && (a.Int("id") == 43 || a.Int("id") == 47 ||
                                                                   a.Int("id") == 48)) ||
                                         (parent == "N_Head" && a.Int("id") == 44)))
            {
                auto locks = generated("hairfront_lock", "accessory", i, a);
                BuildHairAccessory(*locks, rig, *headMesh, a);
                locks->Part->Prefab.Asset = locks->Mesh->Name;
                scene->Renderers.push_back(locks);
                d->Diagnostics.push_back("配饰 " + std::to_string(i + 1) + " 按挂点、旋转和配色生成独立发束");
                return;
            }
            if (a.Int("type") == 351 &&
                ((a.Int("id") == 16 && (parent == "N_Head_top" || parent == "N_Waist")) ||
                 (a.Int("id") == 18 && (parent == "N_Knee_L" || parent == "N_Knee_R"))))
                if (auto patch = patternFor(i, "Default-Material", 2))
                {
                    auto badge = generated("card_patch", "accessory", i, a);
                    if (BuildPatch(*badge, rig, a, 1 + headSize, std::move(patch)))
                    {
                        scene->Renderers.push_back(badge);
                        d->Diagnostics.push_back("配饰 " + std::to_string(i + 1) + " 使用卡片内嵌图案与独立弧面贴片");
                        return;
                    }
                    d->Diagnostics.push_back("配饰 " + std::to_string(i + 1) + " 的贴片宽高比不适用，跳过贴片");
                }
            if (!hat && a.Int("type") == 351 && a.Int("id") == 6 && a.String("parentKey") == "N_Head")
            {
                auto cap = generated("sports_visor", "accessory", i, a);
                BuildVisor(*cap, rig, a, 1 + headSize);
                cap->Brim = true;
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
            else if (a.Int("type") == 360 && a.Int("id", -1) == 0 && (parent == "N_Arm_R" || parent == "N_Arm_L"))
            {
                auto band = generated("armband", "accessory", i, a);
                BuildArmband(*band, rig, a);
                scene->Renderers.push_back(band);
                d->Diagnostics.push_back("配饰 " + std::to_string(i + 1) + " 按上臂挂点使用独立臂带");
            }
            else if (a.Int("type") == 356 && a.Int("id") == 1 &&
                     (parent == "N_Shoulder_L" || parent == "N_Shoulder_R"))
            {
                auto bag = generated("shoulder_bag", "accessory", i, a);
                BuildShoulderBag(*bag, rig, a);
                scene->Renderers.push_back(bag);
                d->Diagnostics.push_back("配饰 " + std::to_string(i + 1) + " 按肩部挂点使用独立单肩包");
            }
            else if (a.Int("type") == 361 && a.Int("id") == Bangle)
            {
                auto r = generated("bangle", "accessory", i, a);
                BuildBangle(*r, rig, a);
                scene->Renderers.push_back(r);
            }
            else if (a.Int("type") == 352 && (id == 3 || id == 5) &&
                     (a.String("parentKey") == "N_Earring_L" || a.String("parentKey") == "N_Earring_R"))
            {
                auto ring = generated(id == 5 ? "flower_drop" : "earring", "accessory", i, a);
                BuildEarring(*ring, rig, a, *earMesh, 1 + headSize);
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
        std::set<GpuMeshData *> fitted;
        for (auto &r : scene->Renderers)
            if (r->Role == "accessory" && r->Part && r->Mesh &&
                r->Part->Parameters.String("parentKey") == "N_Hitai" && fitted.insert(r->Mesh.get()).second)
                FitForeheadOrnament(*r->Mesh, *headMesh, rig.Rest.at(Rig::Head), 1 + headSize);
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
                FitHairCrown(*scene, *strands->Mesh, rig.Rest[Rig::Head], 1 + headSize, token,
                             fringeStyle == FrontStyle::None ? nullptr : headMesh.get());
                auto roots = generated("hairline", "hair", 0, hair);
                BuildHairline(*roots, rig, *headMesh, hair, *strands->Diffuse);
                auto &colors = strands->Materials.front()->Colors;
                if (colors.contains("_Color"))
                    roots->Materials.front()->Colors["_Color"] = colors.at("_Color");
                scene->Renderers.push_back(roots);
                auto &floats = strands->Materials.front()->Floats;
                if (auto it = floats.find("_HairThickness"); it != floats.end())
                    FitDenseHair(*scene, rig.Rest[Rig::Head], 1 + headSize, it->second, token);
            }
        }
        else
        {
            bool builtin = !referenceFor("hair.parts[0].id") && style >= 0 && style < std::size(independent::Hair);
            auto coverage = builtin ? HairCoverage::None : CheckHairCoverage(*scene, token, scalpMesh.get());
            const auto &variants = independent::Hair;
            auto preferred = std::find_if(std::begin(variants), std::end(variants), [&](auto &variant)
            {
                return resources_ && resources_->Index.HairSubstitute == variant.Mesh;
            });
            auto alternative = resources_ ? AlternativeHairShape(resources_->Index.HairSubstitute) : HairShape::Natural;
            bool manualShape = alternative != HairShape::Natural;
            if (coverage == HairCoverage::Full)
            {
                d->Diagnostics.push_back("已使用其他槽位的完整发型");
                bool exposed = false;
                size_t extraLocks = 0;
                for (auto &r : scene->Renderers)
                {
                    if (r->Materials.empty() || !r->Materials.front()->Floats.contains("IndependentStrandFallback"))
                        continue;
                    if (r->Role == "hair" && r->Slot == 1)
                        exposed = true;
                    if (r->Role == "accessory" && r->Mesh && r->Mesh->Name.find("hairfront") != std::string::npos)
                        ++extraLocks;
                }
                if (exposed && extraLocks >= 2)
                {
                    BlendFringe(*scene, rig.Rest[Rig::Head], 1 + headSize, token);
                    auto roots = generated("fringe_roots", "hair", 1, front);
                    BuildFringeRoots(*roots, rig, *headMesh, front);
                    scene->Renderers.push_back(roots);
                    d->Diagnostics.push_back("配饰与前发共用发顶，已用独立发束衔接发根");
                }
            }
            else if (preferred != std::end(variants))
            {
                mesh(preferred->Mesh, "hair", 0, Color(hair.Get("baseColor"), {.22f, .17f, .15f, 1}));
                d->Diagnostics.push_back(std::string("原始后发不可用，使用已选的独立替代发型 · ") + preferred->Name);
            }
            else if (manualShape || (!builtin && (d->Sex || coverage == HairCoverage::Sparse)))
            {
                bool rootsOnly = coverage == HairCoverage::Sparse && !manualShape;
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
                // 前发另有独立引用时，保留中央的开口给分缝刘海，不叠加一层通用长发。
                bool fringe = !frontHair && !referenceFor("hair.parts[1].id") && fringeStyle == FrontStyle::None &&
                              std::none_of(scene->Renderers.begin(), scene->Renderers.end(),
                                           [](const auto &other)
                                           {
                                               return other->Role == "accessory" && other->Mesh &&
                                                      other->Mesh->Name.find("hairfront") != std::string::npos;
                                           });
                auto shape = alternative;
                const size_t groups = hair.Get("dictBundle").Children.size();
                // 仅在前后发合用一束且确实缺件时，按封面上部的前景占比调整刘海弧度。
                float fullness = !manualShape && groups == 1 && fringe && hints.PortraitFill >= 0
                                     ? std::clamp((hints.PortraitFill - .23f) * 1.8f, 0.f, 1.f)
                                     : 0.f;
                if (!rootsOnly && !manualShape && (groups == 3 || missingSet.MissingIntegratedHair()))
                {
                    const auto &framing = hints;
                    if ((frontHair || referenceFor("hair.parts[1].id")) && framing.SeparateLocks)
                        shape = HairShape::TwinCurls;
                    else if (framing.PortraitFill >= 0)
                    {
                        shape = framing.PortraitFill < .33f ? HairShape::Gathered : HairShape::Bob;
                        fullness = std::clamp((framing.PortraitFill - .33f) * 1.76f, 0.f, 1.f);
                    }
                }
                // 单束后发与三束分缝前发通常是梳起的组合。仅缺少两者时使用盘发补齐轮廓。
                if (!manualShape && !rootsOnly && groups == 1 && !frontHair &&
                    front.Get("dictBundle").Children.size() == 3 && referenceFor("hair.parts[1].id"))
                    shape = HairShape::Bun;
                if (!manualShape && !rootsOnly && groups >= 4 && shape == HairShape::Natural)
                    shape = HairShape::Waves;
                if (!manualShape && !rootsOnly && shape == HairShape::Natural && !frontHair &&
                    hints.Torso && hints.SideLocks > 0 && groups <= 2)
                {
                    // 有左右对称分缝时沿两侧展开，保留双束各自的位移和旋转。
                    if (groups == 2 && hints.SideLocks > .65f)
                        shape = HairShape::TwinCurls;
                    else
                        fullness = std::max(fullness, hints.SideLocks);
                }
                BuildLayeredHair(*r, rig, *headMesh, hair, fringe, rootsOnly, shape, fullness);
                scene->Renderers.push_back(r);
                if (manualShape)
                    d->Diagnostics.push_back("原始后发不可用，已采用所选的独立分束发型。");
                else
                    d->Diagnostics.push_back(rootsOnly ? "配套发束后部覆盖不完整，已按发色补齐发根"
                                                       : "发型模型缺失，按卡片发色与分束设置生成独立分层发型");
                if (const auto *back = referenceFor("hair.parts[0].id"); back && !rootsOnly)
                    for (const auto &variant : ProceduralHair)
                        if (AlternativeHairShape(variant.Mesh) == shape)
                            resolved.at(back->Property).Substitute = variant.Name;
            }
            else
            {
                // 独立库的发型编号代表整套网格。原版男卡将后发和前发分开编号，
                // 直接套入独立表会将短后发匹配到遮住眼睛的齐颌长发。
                bool separateMale = !d->Sex && builtin && !frontHair && front.Int("id") > 0 &&
                                    !front.Get("dictBundle").Children.empty();
                auto &variant = independent::Hair[separateMale ? 7 : builtin ? style : 5];
                if (!builtin || separateMale)
                    d->Diagnostics.push_back(std::string("发型使用内置") + variant.Name + "预览");
                mesh(variant.Mesh, "hair", 0, Color(hair.Get("baseColor"), {.22f, .17f, .15f, 1}));
            }
        }
        if (fringeStyle != FrontStyle::None)
        {
            auto locks = generated("independent_fringe", "hair", 1, front);
            BuildFrontHair(*locks, rig, *headMesh, front, fringeStyle);
            scene->Renderers.push_back(locks);
        }
        // 前发引用可以单独缺失，即使后发 MOD 已经完整加载也需要处理。
        if (!frontHair && referenceFor("hair.parts[1].id") &&
            std::none_of(scene->Renderers.begin(), scene->Renderers.end(), [](const auto &r)
                         {
                             return r->Role == "accessory" && r->Mesh &&
                                    r->Mesh->Name.find("hairfront") != std::string::npos;
                         }))
        {
            bool covered = HasFrontLocks(*scene, rig.Rest[Rig::Head], 1 + headSize);
            // 向后梳的整套发髻也有贴面的细发。卡片还指定了独立的左右鬓角时，
            // 只填补额角的弧线，不在眉眼上重复添加短刘海。
            bool temples = backHair && front.Get("dictBundle").Children.size() == 3 &&
                           std::none_of(scene->Renderers.begin(), scene->Renderers.end(), [](const auto &r)
                                        { return r->Role == "hair" && r->Slot >= 2 && r->Mesh; });
            if (!covered || temples)
            {
                auto locks = generated("parted_fringe", "hair", 1, front);
                BuildPartedFringe(*locks, rig, *headMesh, front, covered);
                scene->Renderers.push_back(locks);
                d->Diagnostics.push_back(covered ? "前发模型缺失，保留已有发束并按分缝补齐两鬓"
                                                 : "前发模型缺失，按发色与分缝位置生成独立刘海");
            }
        }
        if (progress)
            progress({910, 1000, "校正服装、头发和动作骨骼"});
        FitStrandProfile(*scene, rig.Rest[Rig::Head], 1 + headSize, token);
        if (fittedCap)
            TuckHairUnderCap(rig, *scene, fittedCap->Part->Parameters, 1 + headSize, token);
        for (auto &[property, ref] : references)
            if (!handled.contains(property))
                d->Diagnostics.push_back("未还原外部素材：" + ref.Property + " · " + ref.Guid);
        if (!adapted.empty())
            d->Diagnostics.push_back("已按内置模型的对应部位适配 " + std::to_string(adapted.size()) +
                                     " 项局部骨骼调整");
        size_t missingBones = 0;
        auto applyBone = [&](const BoneAdjustment &change)
        {
            if (adapted.contains(change.Name))
                return;
            auto key = change.Name;
            if (key.starts_with("cm_J_Hand_"))
                key[1] = 'f';
            auto match = scene->Bones.find(key);
            if (match == scene->Bones.end())
            {
                ++missingBones;
                d->Diagnostics.push_back("独立骨架没有对应骨骼 " + change.Name);
                return;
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
        };
        auto digit = [](std::string_view name)
        {
            return name.starts_with("cf_J_Hand_") || name.starts_with("cm_J_Hand_");
        };
        for (const auto &change : d->BoneModifiers)
            if (!digit(change.Name))
                applyBone(change);
        if (backHair)
            for (auto &r : scene->Renderers)
                if (r->Role == "hair" && r->Slot == 0 && r->Mesh && r->Part->Prefab.Bundle != "builtin")
                    FitHairRoots(*headMesh, *r, token);
        if (d->Sex)
        {
            AlignHairline(*scene, rig.Rest[Rig::Head], 1 + headSize, token);
            FitTempleLocks(*scene, rig.Rest[leftEye], rig.Rest[rightEye], 1 + headSize, token);
            FitLowerLegs(rig, *scene, d->Heels.Height, token);
            FitBodyProportions(rig, *scene, token, &hands);
            SeatHeadbands(*scene, rig.Rest.at(Rig::Head), 1 + headSize, token);
            FitShortDress(rig, *scene, token);
            FitLongSkirt(rig, *scene, token);
            FitHeadToStature(*rig.Bones[Rig::Head], height);
        }
        PrepareIndependentAccessoryVisibility(*d, extensions);
        bool fittedGarments = PrepareGarmentFit(*scene, rig, extensions.PushUp, token);
        scene->Diagnostics = d->Diagnostics;
        ApplyCharacterVisibility(*scene);
        for (auto &drape : drapes)
            drape.Apply(KeepDrapeShapes, token);
        if (backHair)
            FitCombinedFringe(*scene, rig.Rest[leftEye], rig.Rest[rightEye], 1 + headSize, token);
        BindHands(rig, hands, *scene, *skeleton, token);
        for (const auto &change : d->BoneModifiers)
            if (digit(change.Name))
                applyBone(change);
        PrepareIndependentDynamics(*scene, rig, *skeleton, token, drapes);
        for (auto &springPart : scene->Parts)
            if (springPart->Definition && !springPart->Definition->SpringWeights.empty())
                std::vector<float>().swap(springPart->Definition->SpringWeights);
        store->ReleaseLoadingCache();
        if (progress)
            progress({1000, 1000, "独立人物场景已就绪"});
        // 替代模型只有实际进入场景后才计入显示状态。没有外部 GUID 的原版槽位也逐一记录。
        for (auto &renderer : scene->Renderers)
        {
            auto &role = renderer->Role;
            auto slot = renderer->Slot;
            if (!renderer->Part || renderer->Part->Prefab.Bundle != "builtin" ||
                (role != "hair" && role != "clothes" && role != "body" && role != "head") ||
                (role == "body" && slot != 0))
                continue;
            if (std::any_of(resolved.begin(), resolved.end(), [&](auto &pair)
                { return pair.second.Role == role && (pair.second.Slot == slot || role == "head"); }))
                continue;
            auto property = role == "body" || role == "head" ? role : role + ".parts[" + std::to_string(slot) + "].id";
            auto &r = resolved[property];
            r.Original.Property = property;
            r.Role = role;
            r.Slot = slot;
            r.State = ResourceState::Builtin;
            if (role == "hair" || role == "clothes")
            {
                if (auto binding = CharacterAssetReferences::Describe(document, property))
                    r.Original.Category = binding->Category;
                r.Original.Slot = int(ItemAt((role == "hair" ? d->Hair : d->Clothes).Get("parts"), slot).Int("id"));
            }
            else
                r.Model = renderer->Part->Prefab.Asset;
        }
        PreparedCharacter prepared{scene, store, std::move(document), {}};
        for (auto &[property, r] : resolved)
        {
            if (r.Role == "head")
                r.Slot = 0;
            if (r.State == ResourceState::Unchecked)
            {
                // 尚不支持的类别仍核对原始清单，不能当成已经渲染。
                try
                {
                    auto entry = catalog_.Resolve(r.Original, &r);
                    r.Bundle = entry.Bundle;
                    r.Model = entry.Asset;
                    r.Fail(ResourceState::Unsupported, "此类外部素材暂未适配独立装配。");
                }
                catch (const Cancelled &)
                {
                    throw;
                }
                catch (const std::exception &error)
                {
                    if (r.Reason.empty())
                        r.Reason = error.what();
                }
            }
            if (r.Display == ResourceDisplay::Pending)
                r.Display = ResourceDisplay::NotShown;
            prepared.Resources.push_back(std::move(r));
        }
        DescribeIndependentEffects(*d, extensions, missingBones, fittedGarments, references.size());
        for (auto &record : extensions.PluginRecords)
            prepared.Resources.push_back(std::move(record));
        prepared.RefreshResourceVisibility();
        return prepared;
    }
}
