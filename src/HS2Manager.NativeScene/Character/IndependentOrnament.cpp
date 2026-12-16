#include "Character/IndependentCostume.h"
#include "Character/IndependentAppearance.h"
#include "Character/IndependentAssets.h"
#include "Character/IndependentHands.h"
#include "Character/IndependentGarment.h"
#include "Character/IndependentWearable.h"
#include <cmath>
#include <numbers>

namespace hs2::independent
{
    using namespace sim;
    namespace
    {
        constexpr float Tau = 2 * std::numbers::pi_v<float>;

        struct Frame
        {
            int Bone;
            Vector3 Origin;
            Vector3 X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1};
            float Scale = 1;

            Vector3 Point(Vector3 local) const
            {
                return Origin + (X * local.x + Y * local.y + Z * local.z) * Scale;
            }
        };

        // 配饰类别只定义局部几何。骨骼、轴向及左右位置全部以卡内实际 parentKey 为准。
        Frame Anchor(const Rig &rig, std::string_view key, float headScale)
        {
            const auto &rest = rig.Rest;
            const bool left = key.ends_with("_L");
            const int arm = left ? Rig::RightArm : Rig::LeftArm, thigh = arm + 3;
            const float side = left ? -1.f : 1.f;
            bool finger = HandJoints::Mount(key) >= 0;
            if (key.starts_with("N_Wrist") || finger || key.starts_with("N_Hand"))
            {
                auto axis = Unit(rest.at(arm + 1) - rest.at(arm + 2), {-side, 0, 0});
                auto back = rig.Palms[arm == Rig::LeftArm ? 0 : 1].Back;
                auto forward = Unit(Cross(axis, back), {0, 0, -side});
                auto wrist = rest[arm + 2];
                if (key.starts_with("N_Wrist"))
                    return {arm + 1, wrist + axis * .16f, axis, Cross(forward, axis), forward};
                return {arm + 2, wrist - axis * (finger ? .81f : .41f),
                        axis, Cross(forward, axis), forward};
            }
            if (key.starts_with("N_Leg"))
                return {thigh, rest.at(thigh) * .39f + rest.at(thigh + 1) * .61f};
            if (key == "N_Neck")
                return {3, rest.at(3) + Vector3{0, .19f, .115f}};
            if (key.starts_with("N_Waist"))
            {
                if (key.ends_with("_b"))
                    return {rig.RearWaist >= 0 ? rig.RearWaist : 0, rig.WaistMount(),
                            {-1, 0, 0}, {0, 1, 0}, {0, 0, -1}};
                if (left || key.ends_with("_R"))
                    return {0, rest.at(0) + Vector3{side * 1.14f, .82f, .12f},
                            {0, 0, -side}, {0, 1, 0}, {side, 0, 0}};
                return {0, rest.at(0) + Vector3{0, .82f, key.ends_with("_f") ? .62f : .12f}};
            }
            if (key.starts_with("N_Chest") || key.starts_with("N_Tikubi"))
            {
                float shoulder = (rest.at(Rig::LeftArm).y + rest.at(Rig::RightArm).y) * .5f;
                float dy = (shoulder - rest.at(2).y) * .67f;
                return {2, rest[2] + Vector3{key.starts_with("N_Tikubi") ? side * .66f : 0, dy, 1.06f}};
            }
            Frame frame{Rig::Head, rest.at(Rig::Head)};
            frame.Scale = headScale;
            Vector3 offset{};
            if (key.starts_with("N_Hair_pin"))
            {
                offset = {side * .716f, .57f, .464f};
                frame.X = {.62f, 0, -side * .785f};
                frame.Z = {side * .785f, 0, .62f};
            }
            else if (key == "N_Head_top")
                offset = {0, 1.39f, .1f};
            else if (key == "N_Hitai")
                offset = {0, .57f, .88f};
            else if (key == "N_Face")
                offset = {0, .13f, .90f};
            else
                offset = {0, .32f, .23f};
            frame.Origin += offset * headScale;
            return frame;
        }

        bool KnownMount(std::string_view key)
        {
            for (auto base : {"N_Head", "N_Head_top", "N_Hitai", "N_Face", "N_Waist", "N_Waist_b", "N_Waist_f",
                              "N_Chest", "N_Chest_f", "N_Neck"})
                if (key == base)
                    return true;
            if (HandJoints::Mount(key) >= 0)
                return true;
            if (!key.ends_with("_R") && !key.ends_with("_L"))
                return false;
            key.remove_suffix(2);
            return key == "N_Wrist" || key == "N_Hand" || key == "N_Waist" ||
                   key == "N_Leg" || key == "N_Hair_pin" || key == "N_Tikubi";
        }
    }

    const Ornament *MatchOrnament(const Parameter &accessory)
    {
        auto parent = accessory.String("parentKey");
        if (!KnownMount(parent))
            return nullptr;
        auto type = accessory.Int("type"), id = accessory.Int("id", -1);
        if (type == 351 && id == 17 && parent != "N_Head_top" && parent != "N_Hitai" && parent != "N_Nose")
        {
            static constexpr Ornament sphere{351, 17, "球形饰珠", "pearl", "N_Head_top"};
            return &sphere;
        }
        for (const auto &model : Ornaments)
            if (type == model.Category && id == model.Id)
                return &model;
        return nullptr;
    }

    void BuildOrnament(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &accessory, const Ornament &style,
                       float headScale)
    {
        Garment item;
        auto key = accessory.String("parentKey");
        auto anchor = Anchor(rig, key, headScale);
        auto &colors = accessory.Get("colorInfo");
        std::array<Vector3, 3> dyes{};
        for (int i = 0; i < 3; ++i)
        {
            auto color = Color(ItemAt(colors, i).Get("color"), {.76f, .79f, .84f, 1});
            dyes[i] = {color.x, color.y, color.z};
        }
        // 指环只校正独立环面的轴向。卡内旋转经常用于补偿缺失原件的建模坐标系，
        // 不校正时环会沿指骨竖起。保留双层偏移、缩放及绕轴旋转。
        bool onFinger = style.Category == 361 && HandJoints::Mount(key) >= 0;
        Vector3 pivot{};
        Quaternion align{0, 0, 0, 1};
        if (onFinger)
        {
            pivot = AccessoryPosition({}, accessory);
            auto axis = Unit(AccessoryPosition({.2f, 0, 0}, accessory) - pivot, {1, 0, 0});
            align = FromTo(axis, {std::copysign(1.f, axis.x), 0, 0});
        }
        auto emit = [&](Vertex &v, Vector3 p, float u, float t, int zone = 0)
        {
            auto moved = AccessoryPosition(p, accessory);
            if (onFinger)
                moved = pivot + Rotate(align, moved - pivot);
            v.Position = anchor.Point(moved);
            v.Attach(anchor.Bone);
            v.UV = {u, (zone + .05f + .9f * t) / 3};
        };
        auto ellipsoid = [&](Vector3 center, Vector3 size, int zone, float nap = 0)
        {
            item.Tube(48, 24, [&](Vertex &v, float a, float u, int i)
            {
                float t = i / 24.f;
                float y = -std::cos(t * Tau * .5f), r = std::sin(t * Tau * .5f);
                float pile = 1 + nap * r * std::cos(13 * a + i * 1.64f) * std::sin(9 * a - i * 3.14f);
                Vector3 p{r * std::sin(a) * size.x, y * size.y, r * std::cos(a) * size.z};
                emit(v, center + p * pile, u, t, zone);
            });
        };
        auto id = style.Id;
        float gloss = .58f, metal = .27f;
        if (style.Category == 351 && id == 0)
        {
            // 两片热弯夹簧，共用弧形尾部的焊点。
            for (float side : {-1.f, 1.f})
                item.Tube(12, 32, [&](Vertex &v, float a, float u, int i)
                {
                    float t = i / 32.f, x = (t - .5f) * .49f;
                    float y = side * (.013f + .029f * std::sin(t * Tau * .5f)) - x * .33f;
                    emit(v, {x, y + .016f * std::cos(a), .016f * std::sin(a) - .55f * x * x}, u, t);
                });
            ellipsoid({-.23f, .071f, -.022f}, {.046f, .044f, .026f}, 1);
            metal = .84f;
        }
        else if (style.Category == 351 && id == 17)
            ellipsoid({}, {.5f, .5f, .5f}, 0);
        else if (style.Category == 351 && id == 19)
        {
            item.Tube(48, 33, [&](Vertex &v, float a, float u, int i)
            {
                float t = i / 33.f, phase = (i > 16 ? i - 1 : i) * (Tau / 64.f);
                float r = .5f * std::sin(phase);
                emit(v, {r * std::sin(a), .5f * ((i > 16 ? 1.f : -1.f) - std::cos(phase)), r * std::cos(a)}, u, t);
            });
        }
        else if (style.Category == 358 && id == 9)
        {
            ellipsoid({0, -.17f, .56f}, {.383f, .37f, .375f}, 0, .05f);
            metal = 0;
            gloss = .19f;
        }
        else if (style.Category == 355 && id != 217)
        {
            const bool guard = id == 203;
            // 下口沿斜方肌外扩，前端的 V 口在抬头和低头时留出下颌活动空间。
            auto band = [&](float a, float t)
            {
                float x = std::sin(a), z = std::cos(a);
                float trumpet = (1 - t) * (1 - t);
                float fold = guard ? .047f * std::cos(12 * a) * trumpet : .006f * std::cos(64 * a);
                float width = (guard ? .57f + .28f * trumpet : .475f) + fold;
                float depth = (guard ? .56f + .19f * trumpet : .491f) + fold;
                float h = guard ? -.27f + t * .57f - .21f * std::exp(-std::abs(a) * 6) * t
                                : .047f + .162f * t + .025f * std::cos(32 * a);
                return Vector3{x * width, h, z * depth};
            };
            item.Tube(144, 18, [&](Vertex &v, float a, float u, int i)
            {
                float t = i / 18.f;
                auto p = band(a, t);
                if (i == 0 || i == 18)
                {
                    p.x *= .91f;
                    p.z *= .91f;
                }
                emit(v, p, u, t);
            });
            for (int rim : {0, 1})
                item.Tube(144, 8, [&](Vertex &v, float a, float u, int i)
                {
                    float angle = Tau * i / 8;
                    auto p = band(a, rim ? .94f : .06f);
                    float r = guard ? .022f : .011f;
                    auto s = r * std::cos(angle);
                    p += Vector3{s * std::sin(a), r * std::sin(angle), s * std::cos(a)};
                    emit(v, p, u, i / 8.f, 1);
                });
            if (!guard)
                ellipsoid({0, -.078f, .502f}, {.062f, .082f, .035f}, 2);
            metal = guard ? .74f : .13f;
        }
        else if (style.Category == 355)
        {
            // 双层飘带沿重力下垂，两片有独立的边长、褶皱和卷边。
            for (float side : {-1.f, 1.f})
                item.Tube(16, 38, [&](Vertex &v, float a, float u, int i)
                {
                    float t = i / 38.f;
                    float edge = std::sin(a);
                    float w = (.12f + .063f * t) * edge;
                    float wave = .092f * std::sin(7.2f * t + side * .4f) * t;
                    float y = -(2.48f + side * .26f) * t + std::abs(w) * std::pow(t, 8.f);
                    emit(v, {w + side * (.27f * t + .08f), y,
                             .12f + wave + .03f * std::cos(a) + .077f * edge * edge + t * .38f}, u, t);
                });
            ellipsoid({0, 0, .11f}, {.197f, .173f, .146f}, 1);
            gloss = .33f;
            metal = .05f;
        }
        else if (style.Category == 361 && (id == 21 || id == 22))
        {
            // 袖口沿前臂的纵轴佩戴。对原始两级变换后的环面轴做最短弧校正，
            // 避免不同手掌静止角让袖口横穿手腕。中心偏移和绕轴扭转保持不变。
            auto origin = AccessoryPosition({}, accessory);
            auto axis = Unit(AccessoryPosition({1, 0, 0}, accessory) - origin, {1, 0, 0});
            auto desired = Vector3{std::copysign(1.f, axis.x), 0, 0};
            auto k = Cross(axis, desired);
            auto place = [&](Vertex &v, Vector3 local, float u, float t, int zone)
            {
                auto p = AccessoryPosition(local, accessory) - origin;
                auto cross = Cross(k, p);
                p += cross + Cross(k, cross) / (1 + std::abs(axis.x));
                v.Position = anchor.Point(origin + p);
                v.UV = {u, (zone + .05f + .9f * t) / 3};
                v.Attach(anchor.Bone);
            };
            item.Tube(64, 18, [&](Vertex &v, float a, float u, int i)
            {
                float t = i / 18.f;
                float size = .303f + .038f * t + .014f * std::cos(t * Tau);
                if (i == 0 || i == 18)
                    size -= .063f;
                place(v, {(t - .5f) * .49f, size * std::sin(a), size * std::cos(a)}, u, t, 0);
            });
            item.Tube(24, 14, [&](Vertex &v, float a, float u, int i)
            {
                float t = i / 14.f, r = .066f * std::sin(t * Tau * .5f);
                place(v, {r * std::cos(a), r * std::sin(a), .32f - .047f * std::cos(t * Tau * .5f)}, u, t, 1);
            });
            metal = .08f;
        }
        else if (style.Category == 361 && id == 2)
        {
            item.Tube(40, 14, [&](Vertex &v, float a, float u, int i)
            {
                float t = i / 14.f, edge = Tau * t;
                float radius = .088f + .013f * std::cos(edge);
                emit(v, {.024f * std::sin(edge), radius * std::sin(a), radius * std::cos(a)}, u, t);
            });
            ellipsoid({0, .098f, 0}, {.047f, .031f, .044f}, 1);
            gloss = .83f;
            metal = .94f;
        }
        else if (style.Category == 361)
        {
            for (float side : {-1.f, 1.f})
                item.Tube(32, 12, [&](Vertex &v, float a, float u, int i)
                {
                    float t = i / 12.f;
                    float r = .105f + .012f * std::cos(Tau * t);
                    emit(v, {side * .034f + .015f * std::sin(Tau * t), r * std::sin(a), r * std::cos(a)}, u, t);
                });
            metal = .92f;
        }
        else
        {
            // 各层面板由倒角截面放样。副色分别分配给包边、内嵌面和连接铆钉。
            const bool waist = style.Category == 358;
            float width = waist ? 1.61f : id == 65 ? .37f : id == 81 ? .16f : id == 83 ? .83f : .46f;
            float length = waist ? 1.22f : id == 65 ? .83f : id == 81 ? 1.42f : id == 83 ? .28f : .56f;
            float bend = waist ? .62f : id == 83 ? .33f : .13f;
            for (int layer = 0; layer < 2; ++layer)
                item.Tube(24, 24, [&](Vertex &v, float a, float u, int i)
                {
                    float t = i / 24.f;
                    auto bevel = [](float x) { return std::copysign(std::pow(std::abs(x), .28f), x); };
                    float across = bevel(std::sin(a)), depth = bevel(std::cos(a));
                    float taper = id == 81 ? 1.02f - .94f * t
                                          : std::min(1.f, .29f + t * 2.46f) * std::min(1.f, 1.48f - t * .59f);
                    float x = width * across * taper * (1 - .156f * layer);
                    float y = length * (2 * t - 1 + .21f * std::abs(across)) * (.86f - layer * .12f);
                    float z = .04f + .09f * layer - bend * across * across * taper;
                    if (i == 0 || i == 24)
                        depth *= .07f;
                    z += depth * (layer ? .034f : .087f);
                    if (id == 62)
                        y += .36f * std::abs(x);
                    if (id == 65)
                        x += .28f * (t - .5f);
                    emit(v, {x, y, z}, u, t, layer ? 0 : 1);
                });
            ellipsoid({0, length * .29f, .177f}, {.064f, .064f, .029f}, 2);
            metal = .73f;
            gloss = .75f;
        }
        item.Publish(renderer, rig, style.Mesh, 256, 192, [&](float u, float v)
        {
            auto zone = std::clamp(int(v * 3), 0, 2);
            float weave = .018f * std::sin(61 * Tau * u) * std::sin(55 * Tau * v);
            return dyes[zone] * (.97f + weave);
        });
        auto &params = renderer.Materials.front()->Floats;
        params["IndependentGloss"] = gloss;
        params["IndependentMetal"] = metal;
    }
}
