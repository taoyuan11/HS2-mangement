#pragma once
#include "Character/IndependentRig.h"
#include "Character/IndependentAppearance.h"
#include "Animation/Animation.h"

namespace hs2::independent
{
    // 部分作品使用扩展的身高范围。只对身高放宽限制，妆容、脸型和其他滑块沿用各自的范围。
    inline float HeightSlider(const Parameter &values)
    {
        if (values.Children.empty() || !std::isfinite(values.Children.front().Number))
            return 0.f;
        return static_cast<float>(std::clamp(values.Children.front().Number - .5, -1., 1.));
    }

    // 头部相对肩线的变化小于四肢。尺度作用于头骨及其全部子节点，
    // 使眼球、眉毛、两鬓和挂在头上的配饰在扩展身高范围内仍对齐。
    inline void FitHeadToStature(NativeSceneNode &head, float height)
    {
        using namespace sim;
        float delta = height - .14f;
        float low = std::min(0.f, delta);
        float high = std::max(0.f, delta);
        float compact = std::clamp(-low * 1.75f, 0.f, 1.f);
        float scale = 1 + low * (.078f + .063f * compact);
        float vertical = 1 + low * (.073f + .077f * compact);
        auto local = head.LocalScale();
        head.LocalScale({local.x * scale, local.y * vertical, local.z * scale});
        float drop = compact * compact * compact * .032f;
        auto shift = Vector3{.037f * delta, low * (.070f - .044f * compact) + .086f * high - drop,
                             .035f * low * (1 - compact) - .028f * high};
        head.LocalPosition(head.LocalPosition() + shift);
    }

    // 扩展耳形滑块允许耳尖超过头宽。只在已有耳形目标的影响区域内延长耳轮，
    // 让耳垂、耳道和鬓角保持原位。两个方向分别表示外展和向耳后伸长。
    struct EarShape
    {
        float Spread, Point, Tilt, Size;
        explicit EarShape(const Parameter &face)
        {
            auto extra = [&](size_t i)
            {
                if (i >= face.Children.size() || !std::isfinite(face.Children[i].Number))
                    return 0.f;
                return static_cast<float>(std::clamp(face.Children[i].Number - .94, 0., 1.5));
            };
            Spread = extra(56);
            Point = extra(57);
            Tilt = Slider(face, 55);
            Size = Slider(face, 54);
        }

        bool Extended() const
        {
            return Spread > 0 || Point > 0;
        }

        Vector3 Extend(Vector3 original, Vector3 delta, float scale) const
        {
            using namespace sim;
            float mask = std::clamp(std::abs(delta.x) * 10.9f, 0.f, 1.f);
            auto square = [](float a) { return a * a; };
            float back = std::abs(original.x) - .859f;
            float along = original.y - .237f;
            float radius = std::sqrt(square(4.3f * back) + square(3.9f * along) + square(4.1f * (original.z - .201f)));
            float taper = std::max(.0f, 1.f - radius);
            float amount = mask * mask * (3 - 2 * mask) * (.12f + .88f * taper * taper * taper);
            float shortPoint = std::clamp((.51f - Spread) * 3, 0.f, 1.f) * std::clamp(Point * 6, 0.f, 1.f);
            float length = .108f * Spread + .593f * Point + .082f * shortPoint;
            float influence = std::clamp((Point + Spread) * 4, 0.f, 1.f);
            float rise = .193f * Point - .075f * Spread - .161f * Tilt + .374f * Size + .031f + .215f * shortPoint;
            float y = ((rise + .086f * Spread) * amount - .19f * along * mask) * influence;
            float depth = std::clamp(-.619f + .823f * Tilt, -.84f, 0.f);
            return Vector3{std::copysign(length * amount, original.x), y, depth * length * amount} * scale;
        }
    };

    // 从蒙皮权重识别上臂和前臂。只调整到骨轴的距离，手腕、指尖、腋下和关节位置保持不变。
    inline void ShapeArms(std::span<Vector3> points, std::span<const Skin> weights, Vector3 shoulder, Vector3 elbow,
                          Vector3 wrist, const Parameter &body)
    {
        using namespace sim;
        auto taper = [](Vector3 &p, Vector3 a, Vector3 b, float amount)
        {
            Vector3 axis = b - a;
            float t = std::clamp(Dot(p - a, axis) / std::max(.01f, LengthSquared(axis)), 0.f, 1.f);
            p += (a + axis * t - p) * (amount * 4.f * t * (1.f - t));
        };
        for (size_t i = 0; i < points.size(); ++i)
        {
            auto &p = points[i];
            int arm = p.x < 0 ? Rig::RightArm : Rig::LeftArm;
            Vector3 side{arm == Rig::RightArm ? -1.f : 1.f, 1, 1};
            for (size_t j = 0; j < 4; ++j)
            {
                auto bone = weights[i].Bone[j];
                float influence = weights[i].Weight[j];
                if (bone == arm)
                    taper(p, Product(shoulder, side), Product(elbow, side), influence * (.14f - .08f * Slider(body, 30)));
                if (bone == arm + 1)
                    taper(p, Product(elbow, side), Product(wrist, side), influence * (.18f - .08f * Slider(body, 31)));
                // 沿前臂延伸到手腕，掌心和手指一起平移，避免拉长指节。
                if (bone == arm + 1 || bone == arm + 2)
                {
                    auto extension = Product(wrist - elbow, side);
                    float t = std::clamp(Dot(p - Product(elbow, side), extension) /
                                             std::max(.01f, LengthSquared(extension)), 0.f, 1.f);
                    p += extension * (t * influence * .067f);
                }
            }
        }
    }

    // 男头眼眶和嘴角与女头在不同高度。用同侧眼球作轴，眼睑、瞳孔与睫毛代理保持贴合。
    inline void ShapeMaleFace(std::span<Vector3> points, Vector3 eye, Vector3 head, const Parameter &face)
    {
        auto band = [](float t)
        {
            t = std::clamp(1 - std::abs(t), 0.f, 1.f);
            return t * t * (3 - 2 * t);
        };
        for (auto &v : points)
        {
            float y = v.y - eye.y;
            if (y < -1.26f || y > .54f || v.z < head.z)
                continue;
            float front = std::clamp((v.z - head.z) * 1.77f, 0.f, 1.f);
            float x = std::abs(v.x);
            float dx = x - std::abs(eye.x);
            float socket = band(dx * 2.92f) * band(y * 3.75f) * front;
            float lip = band((y + .721f) * 4.4f) * band(x * 2.62f) * front;
            float jaw = band((y + .89f) * 2.39f) * band((x - .32f) * 2.2f) * front;
            v.y += socket * (.012f + .19f * y + dx * (.24f * Slider(face, 24) - .195f)) - .012f * lip;
            v.x += std::copysign(1.f, v.x) * (socket * (.23f * dx + .018f) + x * (.147f * lip + .072f * jaw));
            v.z += .025f * jaw - .01f * socket;
        }
    }

    // 躯干与肢体共用按关节分段的纵向映射。腿长滑块仅移动髋部，不再压缩脊柱并带动眼睛上下漂移。
    // 在计算服饰、头发、眼球等绑定之前统一变形，避免角色换装时关节位置发生变化。
    inline void ShapeFigure(std::span<Vector3> points, const Parameter &body, const Parameter &face, Vector3 hip,
                            Vector3 knee, Vector3 shoulder, Vector3 head, Vector3 eye, float faceLength)
    {
        using namespace sim;
        const float height = 1.f + HeightSlider(body) * .215f;
        // 腰高只移动腰椎，髋部厚度只改变截面，两者都不应改变腿长和站立高度。
        const float hipY = 8.90f * height;
        const float kneeY = 4.83f * height;
        const float shoulderY = 13.12f * height;
        const float headY = 14.31f * height;
        auto ramp = [](float t)
        {
            t = std::clamp(t, 0.f, 1.f);
            return t * t * (3 - 2 * t);
        };
        auto level = [](float y, float a, float b, float u, float v)
        {
            return std::lerp(u, v, (y - a) / std::max(.05f, b - a));
        };
        const float calfTaper = .132f - .059f * ramp((Slider(body, 27) + .015f) * 9.5f);
        const float upperFaceDepth = .052f * (Slider(face, 1) + .19f);
        const float lowerFaceDepth = .034f * ramp((.03f - HeightSlider(body)) * 1.44f);
        for (auto &p : points)
        {
            auto old = p;
            float local = p.y - eye.y;
            float x = std::abs(p.x);
            float torso = ramp((2.24f - x) * 1.7f);
            float neck = ramp((p.y - shoulder.y - .16f) * 1.12f) * torso;
            float y = p.y < knee.y  ? p.y * kneeY / std::max(.01f, knee.y)
                      : p.y < hip.y ? level(p.y, knee.y, hip.y, kneeY, hipY)
                                    : level(p.y, hip.y, shoulder.y, hipY, shoulderY);
            // 头、肩的目标间距比基础网格短。若只在一小段颈骨上压缩，部分顶点会反向折回胸口。
            // 在躯干中央从锁骨下方开始过渡，肩峰与手臂仍沿用原映射。
            float central = ramp((1.52f - x) * 1.56f);
            float transition = std::lerp(neck, ramp((p.y - shoulder.y + .61f) / 1.67f), central);
            p.y = std::lerp(y, headY + (old.y - head.y) * 1.035f, transition);
            // 下颌后方到锁骨之间平滑收颈。基于同一组顶点调整，头部和躯干的接缝保持重合。
            float throat = ramp((p.y - shoulderY - .15f) * 2.4f) * ramp((headY - p.y - .12f) * 2.9f) *
                           ramp((.85f - x) * 3.3f) * ramp((.72f - old.z) * 4.f);
            p.x *= 1 - .113f * throat;
            p.z -= .056f * throat;
            // 使上下臂宽度与肩宽保持连续，足底和髋部在同一纵轴附近。
            float lower = ramp((hip.y - old.y + .55f) * .78f);
            float arm = ramp((x - .93f) * 1.38f) * ramp((old.y - hip.y + .2f) / 3.f);
            float trunk = ramp((old.y - hip.y + .35f) / 2.4f) * (1 - neck);
            float thigh = ramp((hip.y - old.y + .22f) * 1.8f) * ramp((old.y - knee.y - .51f) * .47f);
            p.x *= 1 - .027f * lower - .042f * trunk - .014f * arm + .031f * thigh;
            p.z += .046f * thigh;
            // 膝盖外缘沿小腿轴收拢，大腿根和踝关节处平滑归零。以关节为轴保留原有的站距。
            float shin = ramp((old.y - .9f) / 2.65f) * ramp((knee.y + 2.1f - old.y) / 1.98f);
            p.x -= calfTaper * shin * (p.x - std::copysign(std::abs(knee.x) * .973f, old.x));
            // 锁骨内侧略微隆起，向肩峰过渡。只在伸展方向上补足上臂的长度。
            float clavicle = ramp((x - .64f) * 1.3f) * ramp((old.y - hip.y - .35f) * .68f);
            p.x -= std::copysign(.070f * clavicle, old.x);
            // 肩峰内侧高于外侧，贴肩衣片与三角肌共同沿锁骨圆滑下降。
            float deltoid = ramp((x - 1.05f) * 1.48f) * ramp((2.75f - x) * 1.17f);
            p.y -= (.125f + .148f * deltoid) * clavicle;
            p.y += .086f * ramp((1.36f - x) * 1.9f) * ramp((x - .27f) * 2.9f) *
                   ramp((.75f - std::abs(old.y - shoulder.y - .36f)) * 2.f);
            p.z += .082f * clavicle;
            p.z -= .10f * lower + .13f * trunk;
            if (neck <= 0)
                continue;
            // 眼睛、嘴和颧骨采用平滑过渡的局部缩放，保持眼球和睑缘的共同中心。
            float front = ramp((old.z - head.z + .04f) * 1.9f) * neck;
            // 独立头模的五官按面部基骨长度 1.2 标定。额头和下颌平滑过渡到原有头骨。
            float coverage = ramp((old.z - head.z - .04f) * 2.15f) * ramp((1.1f - x) * 2.63f) *
                             ramp((.69f - local) * 2.12f) * ramp((local + 1.07f) * 4.54f);
            p.y += (faceLength - 1.2f) * (.215f + .21f * std::clamp(local, -.86f, .31f)) * coverage;
            // 眼球与前额跟随同一平面。矮身形缩短头部纵深时，为鼻尖至下颌保留余量。
            float upperFace = ramp((local + .39f) * 2.97f) * ramp((.65f - local) * 2.87f);
            p.z += (upperFaceDepth * upperFace + lowerFaceDepth * ramp((.17f - local) * 3.4f)) * coverage;
            float cheek = ramp((-local + .03f) * 3.8f) * ramp((local + .95f) * 2.8f);
            float eyeArea =
                ramp((.29f - std::abs(local)) * 5.5f) * ramp((x - .055f) * 8.f) * ramp((.65f - x) * 5.f) * front;
            float eyeCenter = std::abs(eye.x);
            float lid = .002f + .26f * Slider(face, 24);
            float lips = ramp((.20f - std::abs(local + .566f)) * 8) * ramp((.395f - x) * 6) * front;
            float jaw = ramp((-local - .18f) * 2.4f) * ramp((x - .13f) * 4.5f);
            p.x *= 1.f - (.068f + .024f * cheek + .058f * jaw) * front + .176f * lips;
            p.x += std::copysign(1.f, old.x) * ((x - eyeCenter) * .072f + .027f) * eyeArea;
            float middle = ramp((.17f - std::abs(x - eyeCenter)) * 7.5f);
            // 睑缘沿眼眶弧度上抬内眼角，保留眼球、睫毛和眼皮之间的接触。
            float inner = ramp((eyeCenter - x) * 6.f);
            // 保留眼睑高度滑块对眼裂的影响，内外眼角共用同一倾斜轴。
            float opening = .001f + .26f * Slider(face, 23);
            // 额面前后的调整也改变眼眶对眼球的包覆。上下睑一起移动，避免只移动睫毛。
            float eyeLevel = -.0008f + .016f * Slider(face, 1);
            p.y += ((x - eyeCenter) * lid - .003f * inner + opening * local - .012f * middle - .004f + eyeLevel) *
                   eyeArea;
            p.y += front * .055f * ramp((-local - .06f) * 2.4f);
            // 唇珠与嘴角处在不同高度。让唇缝随唇弓起伏，减少中央嘴唇内陷。
            float bow = ramp(1.f - std::abs(x - .065f) * 10.f);
            p.y += lips * (-.006f - .036f * x - (local + .51f) * .080f + .011f * bow);
            // 下半脸沿人中延伸到下巴，不单独把嘴唇推到牙床前方。
            // 缩短唇部的基础前突量，保留唇珠、两侧嘴角和滑块对唇形的相对调节。
            float muzzle = ramp((-.325f - local) * 5.2f) * ramp((local + .97f) * 5.1f) *
                           ramp((.54f - x) * 3.9f) * front;
            p.z += lips * (.021f + .014f * bow) - muzzle * (.021f + .30f * lowerFaceDepth);
            float nose = ramp((.24f - x) * 9.f) * ramp((.21f - std::abs(local + .30f)) * 7.f) * front;
            // 鼻翼到人中采用同一段连续位移，避免鼻尖在鼻唇沟处形成折痕。
            p.x *= 1 + .045f * nose;
            p.y -= .005f * nose;
            p.z += .044f * nose;
            // 颧骨至下颌要平滑收窄，避免眼角下方形成凹槽。
            float malar = ramp((.34f - std::abs(local + .26f)) * 3.8f) * ramp((x - .15f) * 4.5f) * front;
            p.z += .014f * malar;
            float ear = ramp((x - .54f) * 5) * ramp((.41f - std::abs(local + .13f)) * 6.f);
            float lobe = ramp((x - .44f) * 4.5f) * ramp((-.08f - local) * 4.1f) * ramp((.62f + local) * 4.6f) * neck;
            p.x *= 1 - .125f * ear - .094f * lobe;
            p.y += .084f * lobe;
            p.z -= .19f * neck + front * (.025f + .024f * ramp((.2f - x) * 6.f) * cheek);
        }
    }

    // 眉毛和眼皮是独立的网格。以每侧眉毛自身的中点为缩放中心，眉峰的变化向两端平滑衰减。
    inline bool AdjustBrow(const BoneAdjustment &change, std::span<Vector3> vertices)
    {
        using namespace sim;
        std::string_view name = change.Name;
        if (!name.starts_with("cf_J_Mayu") && !name.starts_with("cm_J_Mayu"))
            return false;
        name.remove_prefix(9);
        if (name != "_L" && name != "_R" && name != "Mid_s_L" && name != "Mid_s_R")
            return false;
        float side = name.ends_with("_R") ? 1.f : -1.f;
        bool middle = name.starts_with("Mid");
        Vector3 center{};
        int count = 0;
        for (auto p : vertices)
            if (p.x * side > 0)
            {
                center += p;
                ++count;
            }
        if (!count)
            return false;
        center = center / float(count);
        float halfWidth = .02f;
        for (auto p : vertices)
            if (p.x * side > 0)
                halfWidth = std::max(halfWidth, std::abs(p.x - center.x));
        auto scale = [](float x)
        {
            return std::clamp(x, .5f, 2.f) - 1.f;
        };
        // 眉中骨骼的转轴靠近眉弓上缘。放大时保留上缘位置，让毛束向眼睑方向生长。
        float thickness = scale(change.Scale.y);
        Vector3 growth{.60f * scale(change.Scale.x), (middle ? .66f : 1.f) * thickness,
                       .14f * scale(change.Scale.z)};
        auto offset = change.Position;
        if (LengthSquared(offset) > .01f)
            offset = Unit(offset) * .1f;
        auto rotation = EulerRotation(change.Rotation);
        for (auto &p : vertices)
            if (p.x * side > 0)
            {
                auto delta = p - center;
                float u = delta.x / halfWidth;
                float blend = middle ? (1 - u * u) * (1 - u * u) : 1.f;
                auto shifted = Rotate(rotation, delta + Product(delta, growth)) + offset - delta;
                // 眉尾贴合额头曲率。避免横向延长时两端浮空或眉峰完全埋入面部。
                if (middle)
                    shifted.y -= .015f * thickness;
                shifted.z -= side * shifted.x * .33f;
                p += shifted * blend;
            }
        return true;
    }

    // ABMX 包含大量局部缩放辅助骨。把局部变化施加到基础网格，再由眼睛和服饰的绑定关系传递。
    struct Regions
    {
        Vector3 Head, Eye, Neck, Shoulder, Hip, Knee;

        bool Apply(const BoneAdjustment &change, std::span<Vector3> vertices) const
        {
            using namespace sim;
            std::string_view name = change.Name;
            if (!name.starts_with("cf_J_") && !name.starts_with("cm_J_"))
                return false;
            name.remove_prefix(5);
            float side = name.ends_with("_R") ? 1.f : name.ends_with("_L") ? -1.f : 0.f;
            if (side)
                name.remove_suffix(2);
            Vector3 origin{}, radius{};
            float power = .55f;
            float face = Eye.y;
            if (name == "Head_s")
            {
                origin = Head;
                radius = {1.95f, 1.70f, 2.05f};
                power = .82f;
            }
            else if (name == "FaceUp_ty" || name == "FaceLow_s")
            {
                origin = {0, face + (name == "FaceUp_ty" ? .22f : -.42f), Eye.z - .25f};
                radius = {1.25f, .65f, 1.08f};
                power = .79f;
            }
            else if (name == "FaceBase")
            {
                origin = Head;
                radius = {1.10f, 1.22f, 1.40f};
            }
            else if (name.starts_with("Eye") && side)
            {
                origin = {side * std::abs(Eye.x), face, Eye.z};
                if (name.starts_with("Eye01_"))
                    origin.x -= side * .10f;
                if (name.starts_with("Eye03_"))
                    origin.x += side * .10f;
                if (name.starts_with("Eye02_"))
                    origin.y += .06f;
                if (name.starts_with("Eye04_"))
                    origin.y -= .06f;
                radius = {.26f, .20f, .28f};
                power = name.starts_with("EyePos") ? .6f : .28f;
            }
            else if (name.starts_with("Ear") && side)
            {
                origin = {side * .69f, face - (name.starts_with("EarUp") ? .02f : .20f), Head.z + .15f};
                radius = {.21f, .30f, .35f};
                power = .4f;
            }
            else if (name.starts_with("Cheek"))
            {
                origin = {side * .38f, face - (name.starts_with("CheekUp") ? .16f : .37f), Eye.z - .11f};
                radius = {.32f, .26f, .34f};
                power = .40f;
            }
            else if (name.starts_with("Chin"))
            {
                origin = {0, face - .70f, Eye.z - .08f};
                radius = {.48f, .36f, .48f};
            }
            else if (name.starts_with("Nose"))
            {
                float drop = name.starts_with("NoseBridge") ? .13f : .30f;
                origin = {0, face - drop, Eye.z + .10f};
                radius = {.22f, .22f, .24f};
            }
            else if (name.starts_with("Mouth"))
            {
                origin = {side * .148f, face - .54f, Eye.z + .055f};
                if (name == "MouthLow")
                    origin.y -= .023f;
                if (name == "Mouthup")
                    origin.y += .026f;
                radius = {side ? .19f : .32f, .152f, .24f};
                power = .39f;
            }
            else if (name == "Neck_s")
            {
                origin = Neck;
                radius = {.87f, 1.06f, .94f};
            }
            else if (name.starts_with("Shoulder") && side)
            {
                origin = {side * std::abs(Shoulder.x), Shoulder.y, Shoulder.z};
                radius = {1.25f, 1.33f, 1.32f};
            }
            else if (name == "Spine01_s" || name == "Spine02_s" || name == "Spine03_s")
            {
                float t = name == "Spine01_s" ? .35f : name == "Spine02_s" ? .56f : .81f;
                origin = {0, std::lerp(Hip.y, Shoulder.y, t), .23f};
                radius = {2.45f, 1.71f, 2.20f};
                power = .68f;
            }
            else if (name.starts_with("Mune") && side)
            {
                origin = {side * .60f, Shoulder.y - 1.23f, .80f};
                radius = {.95f, 1.12f, 1.45f};
            }
            else if (name.starts_with("Kosi"))
            {
                origin = Hip;
                radius = {2.55f, 1.82f, 1.95f};
            }
            else if (name.starts_with("Siri") && side)
            {
                origin = {side * .76f, Hip.y - .06f, Hip.z - .55f};
                radius = {1.15f, 1.1f, .95f};
            }
            else if (name == "LegUpDam_s" && side)
            {
                origin = {side * .9f, Hip.y - .5f, Hip.z};
                radius = {1.36f, (Hip.y - Knee.y) * .80f, 1.37f};
                power = .42f;
            }
            else
                return false;
            auto clamp = [](Vector3 value, float lo, float hi)
            {
                return Vector3{std::clamp(value.x, lo, hi), std::clamp(value.y, lo, hi), std::clamp(value.z, lo, hi)};
            };
            auto scale = clamp(change.Scale, .47f, 1.63f);
            auto rot = EulerRotation(clamp(change.Rotation, -30.f, 30.f));
            auto offset = clamp(change.Position, -.24f, .24f);
            float length = std::clamp(change.Length - 1.f, -.3f, .3f);
            if (name == "FaceBase" || name.starts_with("Nose"))
                offset.z += length * .11f;
            else
                offset.x += length * .35f * side;
            for (auto &v : vertices)
            {
                auto local = v - origin;
                auto q = Vector3{local.x / radius.x, local.y / radius.y, local.z / radius.z};
                auto t = 1.f - LengthSquared(q);
                if (t <= 0)
                    continue;
                auto weight = power * t * t * (3 - 2 * t);
                v += (Rotate(rot, Product(local, scale)) + offset - local) * weight;
            }
            return true;
        }
    };
}
