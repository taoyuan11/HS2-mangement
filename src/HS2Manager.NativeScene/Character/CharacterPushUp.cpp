#include "Character/IndependentCostume.h"
#include "Scene/SceneTypes.h"
#include "Character/CharacterExtensions.h"
#include "Animation/ShapeRig.h"
#include "Animation/Animation.h"
#include <algorithm>
#include <cmath>
#include <functional>

namespace hs2
{
    namespace
    {
        struct Garment
        {
            bool Enabled = false, Flatten = false, HideNipples = false, HideAccessories = false;
            float Lift = 0, Together = 0, Squeeze = 0, Center = 0, Corset = 0, Firmness = 0;
        };

        Garment Read(const Parameter &p)
        {
            return {p.Float("ENABLE_PUSHUP") != 0,
                    p.Float("FLATTEN_NIPPLES") != 0,
                    p.Float("HIDE_NIPPLES") != 0,
                    p.Float("HIDE_ACCESSORIES") != 0,
                    p.Float("LIFT"),
                    p.Float("PUSH_TOGETHER"),
                    p.Float("SQUEEZE"),
                    p.Float("CENTER_NIPPLES"),
                    p.Float("CORSET"),
                    p.Float("FIRMNESS")};
        }

        Quaternion Product(Quaternion a, Quaternion b)
        {
            return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                    a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
        }

        void Apply(std::vector<BoneDefinition> &bones, const std::vector<BoneAdjustment> &changes)
        {
            for (auto &change : changes)
                for (auto &bone : bones)
                    if (bone.Name == change.Name)
                    {
                        bone.Position = {bone.Position.x * change.Length + change.Position.x,
                                         bone.Position.y * change.Length + change.Position.y,
                                         bone.Position.z * change.Length + change.Position.z};
                        bone.Scale = {bone.Scale.x * change.Scale.x, bone.Scale.y * change.Scale.y,
                                      bone.Scale.z * change.Scale.z};
                        bone.Rotation = Product(bone.Rotation, EulerRotation(change.Rotation));
                        break;
                    }
        }
    }

    void PrepareCharacterClothingStates(CharacterDefinition &definition, const CharacterExtensionState &state,
                                        std::span<const std::uint8_t> animation, bool braWorn, bool topWorn,
                                        HeelDefinition heels)
    {
        auto rig = std::find_if(definition.Parts.begin(), definition.Parts.end(),
                                [](auto const &part)
                                {
                                    return part->Role == "rig";
                                });
        if (rig == definition.Parts.end())
            throw std::runtime_error("Character rig is missing.");
        definition.ClothingStates.clear();
        for (int clothing = 0; clothing < 3; ++clothing)
        {
            auto variant = definition;
            variant.ClothingStates.clear();
            auto shaped = std::make_shared<CharacterPart>(**rig);
            variant.Parts[rig - definition.Parts.begin()] = shaped;
            CharacterPreviewVisibility visibility{clothing};
            ApplyCharacterPushUp(variant, state, animation, braWorn && visibility.ClothesVisible(2),
                                 topWorn && visibility.ClothesVisible(0));
            CharacterClothingState cached;
            cached.Body = std::move(variant.Body);
            cached.Bones = std::move(shaped->Bones);
            cached.UnmodifiedBones = std::move(shaped->UnmodifiedBones);
            if (visibility.ClothesVisible(7))
                cached.Heels = heels;
            for (auto const &part : definition.Parts)
                if (part->Role == "accessory" &&
                    std::find(variant.Parts.begin(), variant.Parts.end(), part) == variant.Parts.end())
                    cached.HiddenAccessories.push_back(part->Slot);
            definition.ClothingStates.push_back(std::move(cached));
        }
        auto const &current = definition.ClothingStates.at(definition.Visibility.Clothing);
        definition.Body = current.Body;
        definition.Heels = current.Heels;
        (*rig)->Bones = current.Bones;
        (*rig)->UnmodifiedBones = current.UnmodifiedBones;
    }

    void ApplyCharacterPushUp(CharacterDefinition &definition, const CharacterExtensionState &state,
                              std::span<const std::uint8_t> animation, bool braWorn, bool topWorn)
    {
        if (state.PushUp.Children.empty())
            return;
        auto bra = Read(state.PushUp.Get("Bra")), top = Read(state.PushUp.Get("Top"));
        float softness = definition.Body.Float("bustSoftness");
        if (braWorn && bra.Enabled)
            softness = (std::min)(softness, 1 - bra.Firmness);
        if (topWorn && top.Enabled)
            softness = (std::min)(softness, 1 - top.Firmness);
        Parameter p;
        p.Name = "effectiveBustSoftness";
        p.Number = softness;
        auto found = std::find_if(definition.Body.Children.begin(), definition.Body.Children.end(),
                                  [](auto &field)
                                  {
                                      return field.Name == "effectiveBustSoftness";
                                  });
        if (found == definition.Body.Children.end())
            definition.Body.Children.push_back(p);
        else
            *found = p;
        bra.Enabled &= braWorn;
        top.Enabled &= topWorn;
        if (!bra.Enabled && !top.Enabled)
            return;
        std::vector<float> body;
        std::function<void(const Parameter &)> flatten = [&](auto &value)
        {
            if (value.Children.empty())
                body.push_back(static_cast<float>(value.Number));
            else
                for (auto &child : value.Children)
                    flatten(child);
        };
        flatten(definition.Body.Get("shapeValueBody"));
        if (body.size() < 33)
            throw std::runtime_error("PushUp：身体参数不完整。");
        Garment c = !bra.Enabled   ? top
                    : !top.Enabled ? bra
                                   : Garment{true,
                                             top.Flatten,
                                             top.HideNipples,
                                             bra.HideAccessories || top.HideAccessories,
                                             (std::max)(bra.Lift, top.Lift),
                                             (std::max)(bra.Together, top.Together),
                                             (std::max)(bra.Squeeze, top.Squeeze),
                                             (std::max)(bra.Center, top.Center),
                                             (std::max)(bra.Corset, top.Corset),
                                             0};
        std::vector<BoneAdjustment> changes;
        auto change = [&](std::string name, float x = 0, float y = 0, float z = 0, float rx = 0, float ry = 0,
                          float sx = 1, float sy = 1, float sz = 1)
        {
            for (float value : {x, y, z, rx, ry, sx, sy, sz})
                if (!std::isfinite(value))
                    throw std::runtime_error("PushUp：塑形结果无效。");
            changes.push_back({std::move(name), {sx, sy, sz}, {x, y, z}, {rx, ry, 0}, 1});
        };
        auto length = [](float value, float factor)
        {
            return static_cast<float>((value - .5f) * (value < .5f ? .1f : factor));
        };
        for (auto side : {std::string("L"), std::string("R")})
        {
            float sign = side == "L" ? 1.f : -1.f;
            change("cf_J_Mune00_t_" + side, 0, static_cast<float>((std::max)(0.f, c.Lift - body[2]) * .3f));
            float together = (std::max)(0.f, c.Together - (1 - body[3])),
                  spacing = (std::max)(0.f, c.Together - (1 - body[4]));
            float angle = (body[5] - .5f) * c.Center;
            change(
                "cf_J_Mune00_d_" + side, static_cast<float>(sign * (together * .1f + spacing * .4f)), 0,
                static_cast<float>((together > 0 ? (std::abs(.5f - c.Together) - std::abs(.5f - body[3])) * .1f : 0) -
                                   std::abs(angle) * .03f),
                angle * 10, sign * together * 30);
            float squeeze = (std::min)(body[6], 1 - c.Squeeze);
            for (int segment : {1, 2})
                change("cf_J_Mune0" + std::to_string(segment) + "_t_" + side, 0, 0,
                       length(squeeze, segment == 1 ? .3f : .36f) - length(body[6], segment == 1 ? .3f : .36f),
                       angle * 30);
            float size = static_cast<float>(1 + (std::max)(0.f, body[6] - squeeze) * .2f);
            change("cf_J_Mune01_s_" + side, 0, 0, 0, 0, 0, size, size);
            if (c.Flatten || c.HideNipples)
            {
                float scale = static_cast<float>(.9f / (1 + body[7] / 10)), nipple = std::clamp(body[32], 0.f, 1.f),
                      nipScale = static_cast<float>(1 / (1 + nipple * .6f));
                change("cf_J_Mune04_s_" + side, 0, 0, static_cast<float>((-1 - body[7]) * .025f), 0, 0, scale, scale,
                       scale);
                float hidden = c.HideNipples ? .7f : 1.f;
                change("cf_J_Mune_Nip02_s_" + side, 0, 0,
                       static_cast<float>(-nipple * .08f - (c.HideNipples ? .03f : 0)), 0, 0, nipScale * hidden,
                       nipScale * hidden, nipScale * hidden);
                change("cf_J_Mune_Nipacs01_" + side, 0, 0, -nipple * .06f);
            }
        }
        if (c.Corset > 0)
        {
            auto keys = NativeShapeRig::ReadKeys(animation);
            auto sample = [&](const std::string &name, float value, int component)
            {
                auto found = keys.find(name);
                if (found == keys.end() || found->second.empty())
                    throw std::runtime_error("PushUp：缺少束腰形变数据。");
                auto &frames = found->second;
                float rate = std::clamp(value, 0.f, 1.f) * static_cast<float>(frames.size() - 1);
                auto a = static_cast<std::size_t>(rate), b = (std::min)(a + 1, frames.size() - 1);
                return static_cast<float>(frames[a][component] + (frames[b][component] - frames[a][component]) *
                                                                     (rate - static_cast<float>(a)));
            };
            float target = 1 - c.Corset,
                  width = target < body[16]
                              ? sample("cf_s_Spine01_s", target, 6) / sample("cf_s_Spine01_s", body[16], 6)
                              : 1,
                  depth = target < body[17]
                              ? sample("cf_s_Spine01_s_sz", target, 8) / sample("cf_s_Spine01_s_sz", body[17], 8)
                              : 1,
                  position = target < body[17]
                                 ? sample("cf_s_Spine01_s_sz", target, 2) - sample("cf_s_Spine01_s_sz", body[17], 2)
                                 : 0;
            change("cf_J_Spine01_s", 0, 0, position, 0, 0, width, 1, depth);
        }
        for (auto &part : definition.Parts)
            if (part->Role == "rig")
            {
                Apply(part->Bones, changes);
                Apply(part->UnmodifiedBones, changes);
                break;
            }
        if (c.HideAccessories)
            std::erase_if(definition.Parts,
                          [](auto &part)
                          {
                              return part->Role == "accessory" &&
                                     (part->Parent == "N_Tikubi_L" || part->Parent == "N_Tikubi_R");
                          });
    }

    bool independent::PrepareGarmentFit(NativeCharacterScene &scene, const Rig &rig, const Parameter &settings,
                                         std::stop_token token)
    {
        using namespace sim;
        if (settings.Children.empty() || !scene.Definition || scene.Sex == 0)
            return false;
        const auto &shape = scene.Definition->Body.Get("shapeValueBody");
        if (shape.Children.size() < 33)
            return false;
        auto value = [&](size_t i) { return float(shape.Children[i].Number); };
        auto inner = Read(settings.Get("Bra")), outer = Read(settings.Get("Top"));
        auto worn = [&](int slot)
        {
            return std::any_of(scene.Renderers.begin(), scene.Renderers.end(), [&](const auto &r)
            {
                return r->Role == "clothes" && r->Slot == slot && r->Mesh && r->Source.Enabled;
            });
        };
        inner.Enabled &= worn(2);
        outer.Enabled &= worn(0);
        if (!inner.Enabled && !outer.Enabled)
            return false;

        auto ramp = [](float t)
        {
            t = std::clamp(t, 0.f, 1.f);
            return t * t * (3 - 2 * t);
        };
        const float hip = rig.Rest.at(0).y;
        const float height = std::max(2.7f, rig.Rest.at(Rig::LeftArm).y - hip);
        const float plane = rig.Rest.at(Rig::LeftArm).z;
        bool any = false;
        for (int mode : {0, 1})
        {
            const bool top = outer.Enabled && mode == 0;
            if (!top && !inner.Enabled)
                continue;
            auto strongest = [&](auto field)
            {
                return std::clamp(std::max(inner.Enabled ? inner.*field : 0.f, top ? outer.*field : 0.f), 0.f, 1.f);
            };
            auto &layer = top ? outer : inner;
            float lift = std::max(0.f, strongest(&Garment::Lift) - value(2)) * .30f;
            float spacing = std::max(0.f, strongest(&Garment::Together) + value(4) - 1);
            float angle = std::max(0.f, strongest(&Garment::Together) + value(3) - 1);
            float inward = spacing * .4f + angle * .10f;
            float pressure = std::max(0.f, strongest(&Garment::Squeeze) + value(6) - 1);
            float turn = (value(5) - .5f) * std::clamp(layer.Center, 0.f, 1.f);
            float waist = strongest(&Garment::Corset);
            float width = .18f * std::max(0.f, value(16) + waist - 1);
            float depth = .16f * std::max(0.f, value(17) + waist - 1);
            float firmness = strongest(&Garment::Firmness);
            if (layer.HideAccessories || (inner.Enabled && inner.HideAccessories))
            {
                scene.Definition->ClothingStates.resize(3);
                auto &hidden = scene.Definition->ClothingStates[mode].HiddenAccessories;
                for (auto &part : scene.Definition->Parts)
                    if (part->Role == "accessory" && part->Parameters.String("parentKey").starts_with("N_Tikubi") &&
                        std::find(hidden.begin(), hidden.end(), part->Slot) == hidden.end())
                        hidden.push_back(part->Slot);
            }
            auto delta = [&](Vector3 p)
            {
                float h = (p.y - hip) / height, x = std::abs(p.x);
                if (x > 1.88f || h < .1f || h > 1.05f)
                    return Vector3{};
                float torso = ramp((1.88f - x) * 2);
                float mid = ramp(1 - std::abs(h - .39f) * 4.1f) * torso;
                float forward = ramp((p.z - plane - .32f) * 2.f);
                float zone = torso * forward * ramp((h - .39f) * 4.2f) * ramp((1.02f - h) * 4.9f);
                float side = std::copysign(ramp(x * 2.9f), p.x);
                float center = x - .82f, level = (h - .75f) * height;
                float edge = ramp(1 - (center * center + level * level) * 4.f);
                float smooth = (layer.HideNipples ? .067f : layer.Flatten ? .035f : 0.f) * edge;
                float dx = -inward + center * pressure * .18f - turn * (p.z - plane - .62f) * .32f;
                float dy = lift + pressure * level * .10f - firmness * std::min(level, 0.f) * .036f;
                float dz = -.32f * pressure + turn * center * .34f - smooth;
                return Vector3{side * dx * zone - p.x * width * mid, dy * zone, dz * zone - p.z * depth * mid};
            };
            // 人体及各件外装在同一绑定空间变形，不修改原始滑杆。使用稀疏形变帧，
            // 换装只切权重，切回时可精确恢复，鞋跟与眨眼等已有形变也能同时生效。
            auto name = mode ? "GarmentFitInner" : "GarmentFitFull";
            for (auto &renderer : scene.Renderers)
            {
                if (!renderer->Mesh || (renderer->Role != "body" && renderer->Role != "clothes" &&
                                        !(renderer->Role == "accessory" && renderer->Part &&
                                          renderer->Part->Parameters.String("parentKey").starts_with("N_Chest"))))
                    continue;
                auto &mesh = *renderer->Mesh;
                if (mesh.VertexBytes.size() != sizeof(Vertex) * size_t(mesh.VertexCount))
                    continue;
                auto existing = std::find_if(mesh.BlendShapes.begin(), mesh.BlendShapes.end(),
                                             [&](const auto &blend) { return blend.Name == name; });
                if (existing == mesh.BlendShapes.end())
                {
                    GpuBlendFrame frame;
                    frame.Weight = 100;
                    for (int i = 0; i < mesh.VertexCount; ++i)
                    {
                        if (!(i & 4095))
                            CheckCancelled(token);
                        Vertex v;
                        std::memcpy(&v, mesh.VertexBytes.data() + sizeof(Vertex) * i, sizeof(Vertex));
                        auto shift = delta(v.Position);
                        if (LengthSquared(shift) < 1.e-12f)
                            continue;
                        constexpr float step = .004f;
                        auto derivative = [&](Vector3 axis) { return Dot(delta(v.Position + axis) - shift, v.Normal) / step; };
                        Vector3 normal{derivative({step, 0, 0}), derivative({0, step, 0}), derivative({0, 0, step})};
                        frame.Indices.push_back(i);
                        frame.Positions.push_back(shift);
                        frame.Normals.push_back(Unit(v.Normal - normal, v.Normal) - v.Normal);
                        frame.Tangents.emplace_back();
                    }
                    if (frame.Indices.empty())
                        continue;
                    GpuBlendShape blend;
                    blend.Name = name;
                    blend.Frames.push_back(std::move(frame));
                    mesh.BlendShapes.push_back(std::move(blend));
                    any = true;
                }
                renderer->BlendWeights.resize(mesh.BlendShapes.size());
            }
        }
        if (any)
            scene.Definition->Diagnostics.push_back("PushUp 已按卡内数据启用独立衣物塑形，未执行游戏插件。");
        return any;
    }
}
