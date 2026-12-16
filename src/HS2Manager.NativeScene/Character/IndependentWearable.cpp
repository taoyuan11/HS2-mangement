#include "Character/IndependentWearable.h"
#include "Character/IndependentAppearance.h"
#include "Character/IndependentHands.h"
#include "Animation/Animation.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <set>
#include <span>

namespace hs2::independent
{
    using namespace sim;

    namespace
    {
        float Ramp(float x, float a, float b)
        {
            float t = std::clamp((x - a) / (b - a), 0.f, 1.f);
            return t * t * (3 - 2 * t);
        }

        // 转换到独立头模后，长发随肩背下落。沿竖直方向对齐发根与肩线，前发避开脸部。
        // 发饰和发片在同一头部空间求值。对垂坠力较强的发型，束尾向中线收拢。
        struct HairDrape
        {
            float Pull = 0, Clearance = 0;

            Vector3 Offset(Vector3 p) const
            {
                float length = std::max(0.f, -p.y - .61f);
                float back = .17f + .83f * Ramp(-p.z, -.59f, .89f);
                float end = Ramp(length, .53f, 4.36f) * back;
                float behind = std::max(0.f, -p.z - 1.34f);
                float side = std::clamp(std::abs(p.x) - .97f, 0.f, 1.f);
                float span = length * back;
                float sway = .009f + .005f * Ramp(-p.z, .47f, 2.87f);
                Vector3 soft{-.003f * p.x * end - sway * span,
                             -.058f * span - end * (.041f - .057f * side - .087f * Ramp(behind, 2.11f, 4.51f)),
                             -.083f * span - end * (.068f - .046f * behind)};
                Vector3 gathered{-.113f * p.x * end, -.074f * std::max(0.f, -p.y - .27f),
                                 -.013f * length};
                auto offset = soft + (gathered - soft) * Pull;
                if (Clearance > 0)
                {
                    // 发根被压低且前移时，按离头皮的距离逐渐补回发冠厚度。
                    float crown = Ramp(p.y, -.81f, .88f);
                    float front = Ramp(p.z, .12f, .74f) * Ramp(std::abs(p.x), .66f, .22f);
                    offset.y += Clearance * (.092f * crown + .043f * std::max(0.f, p.y - .36f) + .029f * front);
                    offset.x += Clearance * p.x * (.008f * crown + .02f * front);
                    offset.z += Clearance * p.z * .014f * crown;
                }
                return offset;
            }

            void Apply(Vector3 &position, Vector3 &normal) const
            {
                if (position.y >= -.61f && Clearance == 0 && Pull == 0)
                    return;
                auto move = Offset(position);
                // 偏移场的三个偏导数给出局部形变矩阵。以其余子式变换法线，保留镜面反射方向。
                constexpr float step = .004f;
                auto tangent = [&](Vector3 d)
                {
                    return d + (Offset(position + d * step) - move) / step;
                };
                auto x = tangent({1, 0, 0}), y = tangent({0, 1, 0}), z = tangent({0, 0, 1});
                normal = Unit(Cross(y, z) * normal.x + Cross(z, x) * normal.y + Cross(x, y) * normal.z, normal);
                position += move;
            }
        };

        // 宽耳罩的中心在耳廓外侧，细长耳坠仍按卡片指定的耳垂挂点装配。
        // 双束发夹则绕发束轴略微外倾，防止底部穿进后发。缩放只参与位置与支点的计算。
        void FitHeadMount(std::span<Vertex> vertices, std::string_view parent, Vector3 head, float scale,
                          Vector3 mount)
        {
            if (vertices.empty() || !(scale > 0))
                return;
            bool clamp = parent.starts_with("N_Hair_twin");
            auto lo = vertices.front().Position, hi = lo;
            for (const auto &v : vertices)
            {
                const auto &p = v.Position;
                lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
                hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
            }
            auto span = (hi - lo) / scale;
            float weight = clamp ? Ramp(span.z, .9f, 1.75f)
                                 : Ramp(span.y, .63f, 1.f) * Ramp(std::min(span.x, span.z), .23f, .48f);
            if (weight <= 0)
                return;
            float side = parent.ends_with("_L") ? -1.f : 1.f;
            auto pivot = head + (clamp ? Vector3{.64f * side, 1.15f, -1.03f} : Vector3{.86f * side, .40f, .174f}) * scale;
            auto offset = clamp ? Vector3{-.067f * side, -.021f, -.038f} : Vector3{-.044f * side, -.031f, -.181f};
            // 耳罩的支承在耳道，移动耳垂不会改变耳罩中心。
            if (!clamp)
                offset += Vector3{.62f * side, .03f, .08f} - mount;
            auto yaw = AngleAxisDegrees((clamp ? 2.65f : 16.3f) * side * weight, {0, 1, 0});
            auto roll = AngleAxisDegrees((clamp ? 9.1f : -1.7f) * side * weight, {0, 0, 1});
            auto tilt = [&](Vector3 p) { return Rotate(roll, Rotate(yaw, p)); };
            for (auto &v : vertices)
            {
                v.Position = pivot + tilt(v.Position - pivot) + offset * (weight * scale);
                v.Normal = tilt(v.Normal);
            }
        }

        // 对装配后的头饰检查眉线上方的投影宽度。窄发卡、额饰和两侧分离的挂件不遮挡整张脸。
        bool FitBrim(std::span<Vertex> vertices, Vector3 head, float scale, bool requireCrown)
        {
            if (!(scale > 0))
                return false;
            float left = 0, right = 0, front = 0;
            std::array<bool, 5> roof{};
            for (const auto &v : vertices)
            {
                auto p = (v.Position - head) / scale;
                // 头部中心挂点还包括镂空额饰。帽冠须从左至右覆盖头顶中部。
                if (p.y > 1.17f && std::abs(p.x) < .5f && std::abs(p.z) < .61f)
                    roof[std::clamp(int((p.x + .5f) * 5), 0, 4)] = true;
                if (p.y > .18f && p.y < 1.32f && p.z > 1.20f)
                {
                    left = std::max(left, -p.x);
                    right = std::max(right, p.x);
                    if (std::abs(p.x) < .31f)
                        front = std::max(front, p.z);
                }
            }
            if (requireCrown && std::count(roof.begin(), roof.end(), true) < 4)
                return false;
            float weight = Ramp(std::min(left, right), .30f, .47f) * Ramp(front, 1.24f, 1.52f);
            if (weight <= 0)
                return false;
            auto pivot = head + Vector3{0, .67f, .31f} * scale;
            auto offset = Vector3{-.004f, .006f, -.043f} * (scale * weight);
            auto tilt = EulerRotation(Vector3{.98f, .23f, .12f} * weight);
            auto size = Vector3{1, 1, 1} + Vector3{-.003f, .014f, .01f} * weight;
            Vector3 inverse{1 / size.x, 1 / size.y, 1 / size.z};
            for (auto &v : vertices)
            {
                v.Position = pivot + Rotate(tilt, Product(v.Position - pivot, size)) + offset;
                v.Normal = Unit(Rotate(tilt, Product(v.Normal, inverse)), v.Normal);
            }
            return true;
        }

        Vector3 Mix(Vector3 a, Vector3 b, float t)
        {
            return a + (b - a) * t;
        }

        Vector3 ReadXYZ(const Parameter &p, Vector3 fallback = {})
        {
            if (p.Children.size() < 3)
                return fallback;
            return {float(p.Children[0].Number), float(p.Children[1].Number), float(p.Children[2].Number)};
        }

        // 配饰的两级偏移按子节点到父节点的次序合成，平移以 0.1 个场景单位保存。
        void Move(Vector3 &p, Vector3 &normal, const Parameter &parameters)
        {
            auto &move = parameters.Get("addMove");
            auto &rows = move.Children.size() == 3 && move.Children[2].Children.size() == 6 ? move.Children[2] : move;
            if (rows.Children.size() != 6)
                return;
            for (int i : {3, 0})
            {
                auto rot = EulerRotation(ReadXYZ(rows.Children[i + 1]));
                auto scale = ReadXYZ(rows.Children[i + 2], {1, 1, 1});
                p = Rotate(rot, Product(p, scale)) + ReadXYZ(rows.Children[i]) * .1f;
                auto inverse = [](float x) { return std::abs(x) < .00001f ? 0.f : 1.f / x; };
                normal = Rotate(rot, Product(normal, {inverse(scale.x), inverse(scale.y), inverse(scale.z)}));
            }
        }

        // 把压缩到独立骨架内的辅助骨缩放转给挂点。父空间在两级 N_move 和配饰槽之外，
        // 位置和网格共用缩放，法线用逆转置。只在装配时求一次，避免在每个顶点上查找修改器。
        struct MountSpace
        {
            Vector3 Scale{1, 1, 1};
            Vector3 Extra{};
            Quaternion Tilt{0, 0, 0, 1};

            static MountSpace Torso(bool back, const Parameter &body, std::span<const BoneAdjustment> modifiers,
                                    Vector3 origin, float shoulders)
            {
                MountSpace space;
                float height = Slider(body, 0);
                // 离开肩线的侧挂架会跟随背部旋转。围绕自身中心补偿姿势，避免过度牵拉支架。
                float reach = back ? Ramp(std::abs(origin.x), shoulders * .52f, shoulders * 1.5f) : 0;
                if (back)
                {
                    space.Tilt = EulerRotation({2.82f - .36f * reach, .31f * reach, -1.28f * reach});
                    space.Scale = {1 + .10f * height, 1.005f + .10f * height, 1 + .054f * height};
                }
                else
                    space.Scale = {.86f + .1f * height, .875f + .14f * height, .922f + .12f * height};
                for (const auto &mod : modifiers)
                {
                    std::string_view name = mod.Name;
                    if (!name.starts_with("cf_J_") && !name.starts_with("cm_J_"))
                        continue;
                    name.remove_prefix(5);
                    if (back ? (name != "Spine01_s" && name != "Spine02_s" && name != "Spine03_s")
                             : name != "Kosi02_s")
                        continue;
                    auto limit = [](float v) { return std::isfinite(v) ? std::clamp(v, .63f, 1.45f) : 1.f; };
                    space.Scale = Product(space.Scale, {limit(mod.Scale.x), limit(mod.Scale.y), limit(mod.Scale.z)});
                }
                auto limit = [](float v) { return std::clamp(v, .56f, 1.62f); };
                space.Scale = {limit(space.Scale.x), limit(space.Scale.y), limit(space.Scale.z)};
                if (reach > 0)
                {
                    auto reference = Product(origin, space.Scale);
                    auto outer = Rotate(EulerRotation({2.82f, 0, 0}), reference);
                    space.Scale = Product(space.Scale, {1 + .028f * reach, 1 + .014f * reach, 1 + .03f * reach});
                    auto fitted = Rotate(space.Tilt, Product(origin, space.Scale));
                    auto stretch = Product(origin, {1 - space.Scale.x, 1 - space.Scale.y, 1 - space.Scale.z});
                    space.Extra = outer - fitted + Product(stretch, {.292f, .16f, .15f}) * reach;
                }
                return space;
            }

            void Apply(Vector3 &point, Vector3 &normal) const
            {
                point = Rotate(Tilt, Product(point, Scale)) + Extra;
                normal = Rotate(Tilt, Product(normal, {1 / Scale.x, 1 / Scale.y, 1 / Scale.z}));
            }
        };

        void Blend(Vertex &v, int a, int b, float t)
        {
            v.Attach(a);
            v.Weights[0] = 1 - t;
            v.Indices[1] = float(b);
            v.Weights[1] = t;
        }

        // 肩饰挂在锁骨上。上臂从绑定姿势垂下时，肩头和披风不应随肱骨一起旋转。
        // 以肩关节定位，在胸椎空间保持方向。长披风沿重力收束，分片的纱、绣边和坠饰共用同一变换。
        void HangMantle(std::span<Vertex> vertices, const Rig &rig, int arm, bool articulated)
        {
            const auto shoulder = rig.Rest.at(arm);
            const float side = arm == Rig::LeftArm ? 1.f : -1.f;
            const float length = std::clamp((shoulder.y - rig.Rest[0].y) / 5.06f, .76f, 1.f);
            bool longDrop = articulated && std::any_of(vertices.begin(), vertices.end(), [&](const auto &v)
            { return v.Position.y < rig.Rest[0].y - 1 && v.Position.z < shoulder.z - 1; });
            for (auto &v : vertices)
            {
                v.Attach(2);
                if (!longDrop)
                    continue;
                auto q = v.Position - shoulder;
                const float drop = -q.y;
                const float trail = Ramp(drop, -.1f, 5.3f);
                const float width = .62f;
                const float height = std::lerp(1.f, length, Ramp(drop, 0.f, 5.f));
                const float depth = std::lerp(.91f, .78f, trail);
                float root = -.047f - .087f * q.z - .044f * drop;
                float hem = (width - 1) * std::abs(shoulder.x);
                v.Position = shoulder + Vector3{q.x * width + side * std::lerp(root, hem, trail),
                                                q.y * height + .14f, q.z * depth - .06f};
                // 法线用局部变换的逆转置，保留两侧缝线的方向和原有切线手性。
                auto slope = [](float x, float range)
                {
                    float t = std::clamp(x / range, 0.f, 1.f);
                    return 6 * t * (1 - t) / range;
                };
                float bend = slope(drop + .1f, 5.4f);
                float xy = side * (.044f * (1 - trail) + (root - hem) * bend);
                float xz = -.087f * side * (1 - trail);
                float yy = height - drop * (1 - length) * slope(drop, 5.f);
                float zy = .13f * q.z * bend;
                float nx = v.Normal.x / width;
                float nz = (v.Normal.z - xz * nx) / depth;
                v.Normal = Unit({nx, (v.Normal.y - xy * nx - zy * nz) / yy, nz}, v.Normal);
                auto t = v.Tangent;
                auto tangent = Unit({width * t.x + xy * t.y + xz * t.z, yy * t.y, zy * t.y + depth * t.z});
                v.Tangent = {tangent.x, tangent.y, tangent.z, t.w};
            }
        }

        // 以自然垂臂方向作为计算空间。实际写回的仍是绑定坐标，动作更新时跟随上臂。
        struct ArmDrape
        {
            Vector3 Origin;
            Quaternion Frame;
            float Side;

            ArmDrape(const Rig &rig, int anchor)
                : Origin(rig.Rest.at(anchor)), Side(anchor == Rig::LeftArm ? 1.f : -1.f)
            {
                Frame = FromTo(rig.Rest.at(anchor + 1) - Origin, {Side * .115f, -1.f, -.047f});
            }

            Vector3 Local(Vector3 point) const
            {
                return Rotate(Frame, point - Origin);
            }

            // 固定在第一节的上翘肩饰可能和长袖共用一张网格，也可能单独一个材质。
            // 将绕到肩后很远的部分向上折回，靠近挂点的部分保留卡片原有的角度。
            void Crest(Vector3 &p, Vector3 &n) const
            {
                float t = Ramp(-p.z, .8f, 3.8f) * Ramp(p.y, -1.2f, .6f);
                if (t <= 0)
                    return;
                auto lift = AngleAxisDegrees(4.f * t * Ramp(p.y, 3.82f, .92f), {1, 0, 0});
                p = Rotate(lift, p);
                n = Rotate(lift, n);
                p.z *= 1 + .075f * t;
                p.x = std::lerp(p.x, Side * .45f, .67f * t);
                p.y *= 1 - .245f * t;
                n = Unit(Product(n, {1 / (1 - .67f * t), 1 / (1 - .245f * t), 1 / (1 + .075f * t)}), n);
            }

            void Shape(Vertex &v, float train, float mantle, float fixed) const
            {
                auto p = Local(v.Position);
                auto n = Rotate(Frame, v.Normal);
                if (fixed > .001f)
                    Crest(p, n);
                float depth = -p.y;
                if (mantle > 0)
                {
                    // 同一披肩可能拆成若干材质段，使用骨链的展开方向使各段保持连续。
                    float high = Ramp(depth, .2f, 4.1f);
                    float low = Ramp(depth, 1.1f, 10.45f);
                    float arch = Ramp(depth, 1.43f, 8.5f) * Ramp(depth, 11.86f, 7.68f);
                    // 两侧的帛带从肩后向身侧回落，背部的外层披风应当盖住帛带中段。
                    p.z -= mantle * (1.24f * high - .42f * arch - 2.96f * low);
                    p.x -= Side * mantle * (.78f * high - .21f * low);
                    p.y += mantle * .53f * low;
                }
                if (train > 0)
                {
                    // 收拢过长的袖尾，在中段保留弧形截面，防止尾端被直线拉进地面。
                    auto delta = p - Vector3{Side * .65f, -1.18f, -.09f};
                    float bend = train * Ramp(Length(delta), 3.f, 14.5f);
                    auto shrink = Vector3{.28f, .185f, .14f} * bend;
                    p = p - Product(delta, shrink);
                    p.x -= Side * 1.034f * bend;
                    p.z -= 1.52f * bend + .85f * Ramp(depth, 1.f, 6.5f) * Ramp(depth, 12.6f, 8.f) * train;
                    n = Unit(Product(n, {1 / (1 - shrink.x), 1 / (1 - shrink.y), 1 / (1 - shrink.z)}), n);
                }
                v.Position = Origin + Rotate(Inverse(Frame), p);
                v.Normal = Rotate(Inverse(Frame), n);
            }
        };

        // 衣片的局部缩放由随卡网格的原始权重决定。只处理有绑定姿势的体型辅助骨，
        // 不移动其余关节。混合位移后再做独立骨架适配和体表碰撞。
        struct ClothAdjustment
        {
            Vector3 Center{}, X{}, Y{}, Z{}, Scale{};
            bool Active = false;

            void Bind(const Matrix4x4 &pose, float units, Vector3 scale)
            {
                Center = TransformPoint({}, pose) * units;
                if (!(LengthSquared(Center) < 25.f * 25.f && LengthSquared(scale) < 64.f))
                    return;
                auto axis = [&](Vector3 v) { return Unit(TransformVector(v, pose)); };
                X = axis({1, 0, 0});
                Y = axis({0, 1, 0});
                Z = axis({0, 0, 1});
                if (!(std::abs(Dot(Cross(X, Y), Z)) > .999f))
                    return;
                auto limit = [](float s) { return std::clamp(s, .68f, 1.50f); };
                Scale = {limit(scale.x), limit(scale.y), limit(scale.z)};
                Active = true;
            }

            Vector3 Delta(Vector3 v, Vector3 scale) const
            {
                return X * (Dot(v, X) * (scale.x - 1)) + Y * (Dot(v, Y) * (scale.y - 1)) +
                       Z * (Dot(v, Z) * (scale.z - 1));
            }

            void Apply(Vector3 point, Vector3 normal, float weight, Vector3 &dp, Vector3 &dn) const
            {
                if (!Active)
                    return;
                dp += Delta(point - Center, Scale) * weight;
                dn += Delta(normal, {1.f / Scale.x, 1.f / Scale.y, 1.f / Scale.z}) * weight;
            }
        };

        // 将随卡脚踝、足弓和脚趾的局部角度与鞋模自身的绑定角相减。
        // 有的鞋子已经按高跟姿势建模，有的保持平足姿势，不能对二者重复应用同一转角。
        struct FootPose
        {
            struct Joint
            {
                int Index = -1;
                Vector3 Pivot{};
                float Angle = 0;
                Quaternion Delta{0, 0, 0, 1};
            };
            std::array<Joint, 3> Joints{};
            bool Active = false;

            void Bind(const HeelDefinition &heels, std::string_view name, int index, Vector3 pivot,
                      const Matrix4x4 &transform)
            {
                int j = name.starts_with("cf_J_Foot01_") ? 0
                        : name.starts_with("cf_J_Foot02_") ? 1
                        : name.starts_with("cf_J_Toes01_") ? 2
                                                          : -1;
                if (j < 0 || !std::isfinite(LengthSquared(pivot)) || std::abs(pivot.x) < .24f ||
                    std::abs(pivot.x) > 2.6f || std::abs(pivot.y) > 2.1f || std::abs(pivot.z) > 2.f)
                    return;
                auto axis = Unit(TransformVector({0, 1, 0}, transform));
                if (axis.y < .28f || std::abs(axis.x) > .24f)
                    return;
                for (auto &b : heels.Bones)
                    if (name == b.Name && std::isfinite(b.Roll.x) && std::abs(b.Roll.x) <= 75.f)
                    {
                        Joints[j] = {index, pivot, std::atan2(axis.z, axis.y) * 180.f / std::numbers::pi_v<float>,
                                     AngleAxisDegrees(b.Roll.x, {1, 0, 0})};
                        break;
                    }
            }

            void Prepare()
            {
                if (Joints[0].Index < 0 || Joints[1].Index < 0 || Joints[2].Index < 0)
                    return;
                float angle = 0;
                for (auto &joint : Joints)
                {
                    joint.Delta = Mul(joint.Delta, AngleAxisDegrees(angle - joint.Angle, {1, 0, 0}));
                    angle = joint.Angle;
                }
                Active = true;
            }

            void Apply(Vertex &v, const GpuMeshData &mesh, int index) const
            {
                if (!Active)
                    return;
                auto p = v.Position, normal = v.Normal;
                for (int k = 0; k < 4; ++k)
                {
                    float weight = mesh.Read(12, index, k);
                    if (weight <= 0 || !std::isfinite(weight))
                        continue;
                    float bone = mesh.Read(13, index, k);
                    for (int j = 0; j < 3; ++j)
                    {
                        if (bone != Joints[j].Index)
                            continue;
                        auto q = p, n = normal;
                        for (int a = j; a >= 0; --a)
                        {
                            auto &link = Joints[a];
                            q = link.Pivot + Rotate(link.Delta, q - link.Pivot);
                            n = Rotate(link.Delta, n);
                        }
                        v.Position += (q - p) * weight;
                        v.Normal += (n - normal) * weight;
                        break;
                    }
                }
            }
        };

        struct Anchor
        {
            float Height, Y, Width, Depth, Offset;
        };

        // 从服饰的参考姿势到内置网格的分段映射。Y 取角色实时关节位置，不按包围盒统一拉伸衣服。
        struct Tailor
        {
            struct Drop
            {
                Vector3 Start{}, End{}, Pivot{};
                float Scale = 0, Reach = 0;
                Quaternion Align{};
                bool Upper = false, Forearm = false, Paired = false;
            };

            std::array<Drop, 2> Drops{};
            PalmFrame Glove{};
            // 指套有时只包含一到两节骨骼，仍可依靠近端导向，不能把不存在的指节当作原点。
            struct Digit
            {
                int Finger = -1, Link = -1;
                Vector3 Pivot{};
            };
            std::vector<Digit> Digits;
            std::array<std::array<std::array<Vector3, 3>, 5>, 2> Knuckles{};

            void AddKnuckle(size_t index, std::string_view name, Vector3 pivot)
            {
                if (!name.starts_with("cf_J_Hand_") && !name.starts_with("cm_J_Hand_"))
                    return;
                name.remove_prefix(10);
                if (name.size() < 5 || name[name.size() - 4] != '0' || name[name.size() - 2] != '_')
                    return;
                int link = name[name.size() - 3] - '1';
                if (link < 0 || link > 2)
                    return;
                name.remove_suffix(4);
                for (int i = 0; i < 5; ++i)
                    if (name == HandJoints::Names[i])
                    {
                        Knuckles[pivot.x < 0][i][link] = pivot;
                        if (Digits.size() <= index)
                            Digits.resize(index + 1);
                        Digits[index] = {i, link, pivot};
                        return;
                    }
            }

            void Fingers(Vertex &v, const GpuMeshData &mesh, int vertex, Vector3 p, Vector3 normal, float units) const
            {
                if (Digits.empty() || std::abs(p.x) < Wrist.x + .08f)
                    return;
                int side = p.x < 0;
                const auto &palm = Palms[side];
                if (palm.Length <= 0)
                    return;
                int bone = (side ? Rig::RightArm : Rig::LeftArm) + 2;
                Vector3 origin = Rest[bone], sign{side ? -1.f : 1.f, 1, 1};
                Vector3 move{}, shade{};
                float influence = 0;
                for (int i = 0; i < 4; ++i)
                {
                    float weight = mesh.Read(12, vertex, i), index = mesh.Read(13, vertex, i);
                    if (!(weight > 0 && weight <= 1 && index >= 0 && index < Digits.size()))
                        continue;
                    const auto &d = Digits[size_t(index)];
                    if (d.Finger < 0 || (d.Pivot.x < 0) != bool(side))
                        continue;
                    const auto &bind = Knuckles[side][d.Finger];
                    const auto &target = palm.Guides[d.Finger];
                    auto a = d.Pivot * units, b = target[d.Link];
                    if (LengthSquared(b) < .01f)
                        continue;
                    int other = d.Link < 2 && bind[d.Link + 1].x != 0 ? d.Link + 1 : d.Link - 1;
                    auto from = a - Product(Wrist, sign), to = b;
                    if (other >= 0 && bind[other].x != 0)
                    {
                        from = a - bind[other] * units;
                        to = b - target[other];
                    }
                    float length = Length(from);
                    if (!(length > .035f && length < 1.5f && LengthSquared(to) > .001f))
                        continue;
                    // 只沿指节方向匹配长度。向外保留织物厚度，不让半指手套越过原来的截断位置。
                    auto axis = from / length;
                    auto local = p - a;
                    float scale = std::clamp(Length(to) / length, .69f, 1.42f);
                    auto turn = FromTo(from, to);
                    auto radial = local - axis * Dot(local, axis);
                    float volume = d.Finger == 0 ? 1.22f : 1.12f;
                    // 外部网格的第三指骨只给出近端。沿上一节的方向估算末节轴，
                    // 再用独立手模的真实指尖校正。根部渐入，避免半指开口被拉出一段尖角。
                    if (d.Link == 2 && Dot(local, axis) > 0)
                    {
                        auto tip = target[3] - target[2];
                        float end = Ramp(Dot(local, axis), 0.f, .085f);
                        if (LengthSquared(tip) > .003f && LengthSquared(tip) < .36f)
                        {
                            turn = FromTo(from, Mix(to, tip, end));
                            float reach = std::clamp(Length(tip) / length, .88f, 1.32f);
                            scale = std::lerp(scale, reach, end);
                        }
                    }
                    auto offset = Rotate(turn, radial * volume + axis * (scale * Dot(local, axis)));
                    auto n = Rotate(turn, normal + axis * ((volume / scale - 1) * Dot(normal, axis)));
                    auto goal = origin + b + offset;
                    if (LengthSquared(goal - v.Position) > .74f * .74f)
                        continue;
                    move += (goal - v.Position) * weight;
                    shade += (Unit(n, v.Normal) - v.Normal) * weight;
                    influence += weight;
                }
                if (influence <= 0)
                    return;
                float amount = 1 / std::max(1.f, influence);
                v.Position += move * amount;
                v.Normal = Unit(v.Normal + shade * amount, v.Normal);
            }
            std::array<bool, 2> Flared{};
            const std::array<PalmFrame, 2> &Palms;
            const std::vector<Vector3> &Rest;
            std::array<Anchor, 10> Profile;
            float Rise, Ease;
            Vector3 Arm{1.30f, 14.785f, -.32f}, Elbow{3.949f, 14.785f, -.389f}, Wrist{5.899f, 14.785f, -.345f};

            explicit Tailor(const Rig &rig, const Parameter &body) : Palms(rig.Palms), Rest(rig.Rest)
            {
                float shoulder = Rest[5].y;
                float bust = 1 + .23f * Slider(body, 1);
                Rise = .131f + .165f * Slider(body, 2);
                Ease = .12f + .17f * Slider(body, 1);
                float hips = 1 + .17f * Slider(body, 21);
                float depth = 1 + .15f * Slider(body, 22);
                float width = 1 + .16f * Slider(body, 16);
                Profile = {{
                    {0, .025f, 1.f, .93f, .58f},
                    {.96f, Rest[10].y, 1.03f, 1.f, Rest[10].z + .412f},
                    {5.64f, Rest[9].y, 1.02f, 1.f, Rest[9].z + .22f},
                    {9.835f, Rest[8].y + .065f, 1.05f * hips, 1.015f * depth, .39f},
                    {10.335f, Rest[0].y + .36f, 1.023f * hips, .98f * depth, .337f},
                    {11.535f, Rest[1].y - .10f, 1.02f * width, .95f, .353f},
                    {12.635f, Rest[2].y + .15f, 1.025f * width, .99f, .385f},
                    {13.735f, shoulder - .85f, .968f, .91f * bust, .329f},
                    {14.785f, shoulder, .99f, .87f, .421f},
                    {15.935f, Rest[4].y - .22f, .92f, .87f, .445f},
                }};
            }

            Vector3 Torso(Vector3 p, float split) const
            {
                size_t k = 1;
                while (k + 1 < Profile.size() && p.y > Profile[k].Height)
                    ++k;
                auto &a = Profile[k - 1], &b = Profile[k];
                float t = (p.y - a.Height) / (b.Height - a.Height);
                // 用相邻段的调和斜率插值，消除贴身布料在腰、胸、肩分段处的硬折线。
                // 极值处切线为零，不会将正常的身高曲线插值成反折的衣片。
                auto sample = [&](float Anchor::*field)
                {
                    auto slope = [&](size_t j)
                    {
                        auto &lo = Profile[j - 1], &hi = Profile[j];
                        return (hi.*field - lo.*field) / (hi.Height - lo.Height);
                    };
                    auto tangent = [](float left, float right)
                    {
                        return left * right > 0 ? 2 * left * right / (left + right) : 0.f;
                    };
                    if (k <= 3 || t >= 1)
                        return std::lerp(a.*field, b.*field, t);
                    float s = slope(k);
                    float left = tangent(slope(k - 1), s);
                    float right = k + 1 < Profile.size() ? tangent(s, slope(k + 1)) : s;
                    return std::lerp(a.*field, b.*field, t) +
                           t * (1 - t) * (b.Height - a.Height) * std::lerp(left - s, s - right, t);
                };
                float x = p.x * sample(&Anchor::Width);
                float z = p.z * sample(&Anchor::Depth) + sample(&Anchor::Offset);
                float y = sample(&Anchor::Y);
                if (p.y < 9.835f)
                {
                    float axis = p.y < 5.64f
                                     ? std::lerp(Rest[10].x, Rest[9].x, std::clamp((p.y - .96f) / 4.68f, 0.f, 1.f))
                                     : std::lerp(Rest[9].x, Rest[8].x, (p.y - 5.64f) / 4.195f);
                    float delta = axis - .88f * std::lerp(a.Width, b.Width, t);
                    x += std::copysign(1.f, p.x) * delta * Ramp(p.y, 9.835f, 7.f) *
                         std::lerp(std::clamp(std::abs(p.x), 0.f, 1.f), 1.f, split);
                }
                return {x, y, z};
            }

            void FindCuffs(std::span<const Vector3> points, const Matrix4x4 &matrix, float units)
            {
                // 只校正腕口半径明显大于手腕的宽袖。分开判断两侧，避免单边披挂影响另一只手。
                auto axis = Unit(Wrist - Elbow);
                std::array<int, 2> broad{};
                for (auto &point : points)
                {
                    auto p = TransformPoint(point, matrix) * units;
                    int side = p.x < 0;
                    p.x = std::abs(p.x);
                    auto local = p - Wrist;
                    float u = Dot(local, axis);
                    float radius = LengthSquared(local - axis * u);
                    if (u > -.42f && u < .52f && radius > .44f * .44f && radius < 1.32f * 1.32f)
                        Flared[side] = ++broad[side] >= 12;
                }
            }

            Vector3 Sleeve(Vector3 source, int arm, Vector3 &normal, float &elbow, float &wrist) const
            {
                float sign = arm == Rig::LeftArm ? 1.f : -1.f;
                const Vector3 reflect{sign, 1, 1};
                Vector3 p = Product(source, reflect);
                Vector3 shoulder = Product(Rest[arm], reflect), low = Product(Rest[arm + 1], reflect),
                        hand = Product(Rest[arm + 2], reflect);
                Vector3 upper = Elbow - Arm, lower = Wrist - Elbow;
                float t = Dot(p - Arm, upper) / std::max(.01f, LengthSquared(upper));
                float u = Dot(p - Elbow, lower) / std::max(.01f, LengthSquared(lower));
                elbow = Ramp(t, .80f, 1.14f);
                wrist = Ramp(u, .78f, 1.1f);
                auto q0 = FromTo(upper, low - shoulder), q1 = FromTo(lower, hand - low);
                auto a = Mix(shoulder, low, t) + Rotate(q0, p - Mix(Arm, Elbow, t));
                auto b = Mix(low, hand, u) + Rotate(q1, p - Mix(Elbow, Wrist, u));
                auto n = Product(normal, reflect);
                normal = Product(Mix(Rotate(q0, n), Rotate(q1, n), elbow), reflect);
                const auto &palm = Palms[arm == Rig::LeftArm ? 0 : 1];
                if (Glove.Length > 0 && palm.Length > 0 && u > .88f)
                {
                    // 原始手套通常按伸平的掌骨绑定。指套使用手模掌心的局部轴，腕口保留袖子的朝向。
                    auto local = Glove.Local(p - Wrist);
                    float grip = Ramp(local.x, -.15f, .38f);
                    float x = std::clamp(palm.Length / Glove.Length, .86f, 1.15f);
                    float z = std::clamp(palm.Width / Glove.Width, .85f, 1.22f);
                    auto offset = palm.Model({local.x * x, local.y * 1.09f, local.z * z});
                    auto dir = Glove.Local(n);
                    auto norm = palm.Model({dir.x / x, dir.y / 1.09f, dir.z / z});
                    b = Mix(b, hand + Product(offset, reflect), grip);
                    normal = Unit(Mix(normal, norm, grip), normal);
                }
                return Product(Mix(a, b, elbow), reflect);
            }

            void HangSleeve(int side)
            {
                auto &d = Drops[side];
                float length = Length(d.End - d.Start);
                if (length < 1.5f || length > 25 || std::abs(d.Start.x) < 1.5f || std::abs(d.End.x) < 1.5f)
                    return;
                int arm = side ? Rig::RightArm : Rig::LeftArm;
                float elbow = 0, wrist = 0;
                Vector3 normal{0, 1, 0};
                d.Pivot = Sleeve(d.Start, arm, normal, elbow, wrist);
                if (d.Paired)
                {
                    // 伞袖前后两串关节围住同一截面。以两端中心的连线为轴旋转，袖褶不再分向手腕两侧。
                    Vector3 down{side ? -.136f : .136f, -1, -.061f};
                    d.Align = FromTo(d.End - d.Start, down);
                    d.Scale = std::clamp(Length(Rest[arm + 2] - Rest[arm + 1]) /
                                             std::max(.2f, Length(Wrist - Elbow)), .73f, .88f);
                    return;
                }
                if (d.Forearm)
                {
                    // 前臂的软带从第一节带权重的骨骼垂下，保留根部相对袖口的偏移。
                    Vector3 down{side ? -.093f : .093f, -1, -.013f};
                    d.Align = FromTo(d.End - d.Start, down);
                    d.Scale = std::clamp(Length(Rest[arm + 2] - Rest[arm + 1]) /
                                             std::max(.2f, Length(Wrist - Elbow)), .79f, .86f);
                    return;
                }
                if (d.Upper)
                {
                    // 上臂的长飘带在绑定姿势里与手臂平行，应从上臂向下垂落，不能继续跟随手腕。
                    Vector3 down{side ? -.041f : .041f, -1, -.086f};
                    d.Align = FromTo(d.End - d.Start, down);
                    float reach = std::max(.2f, Wrist.x - Arm.x);
                    d.Scale = std::clamp((Rest[arm].y - Rest[arm + 2].y) / reach, .76f, .94f);
                    return;
                }
                // 参考姿势里向后展开的袖片垂到腿后，向两侧伸出的链坠保持在袖片外。
                float spread = Ramp(std::abs(d.End.x - d.Start.x) / length, .20f, .31f);
                float out = std::lerp(-.069f, .18f, spread);
                Vector3 down{side ? -out : out, -1, std::lerp(-.537f, -.164f, spread)};
                d.Align = FromTo(d.End - d.Start, down);
                d.Scale = std::clamp((d.Pivot.y + .66f + 1.93f * spread) / length, .42f, .98f);
            }

            void Fit(Vertex &v, float armWeight, float forearm, float bodice, float legWeight, int slot) const
            {
                auto p = v.Position;
                float x = std::abs(p.x);
                int arm = p.x >= 0 ? Rig::LeftArm : Rig::RightArm;
                int leg = arm + 3;
                // 连体服的裤腿可能在上衣或内搭槽。已明确绑到腿骨的顶点与护膝、靴筒使用同一腿轴。
                float split = slot >= 5 ? 1.f : Ramp(legWeight, .15f, .84f);
                v.Position = Torso(p, split);
                // 带分区蒙皮的上衣在参考姿势里有自己的省道。围绕衣片的胸线展开上下缘，
                // 让前襟与饰边沿同一曲面过渡到肩带和腰封，再进行体表碰撞。
                if (bodice > 0)
                {
                    float weight = Ramp(bodice, 0.f, .71f) * Ramp(p.z, -.04f, .74f) *
                                   Ramp(p.y, 12.13f, 13.05f) * Ramp(p.y, 14.86f, 14.05f);
                    float h = p.y - 13.54f;
                    float outside = Ramp(x, .70f, 1.41f);
                    v.Position.y += weight * (Rise + .277f * h);
                    v.Position.x += weight * p.x * (.029f + .024f * outside);
                    v.Position.z += weight * (.050f + .060f * outside - Ease * Ramp(p.z, .85f, 1.21f));
                }
                if (armWeight > .001f)
                {
                    float elbow = 0, wrist = 0;
                    Vector3 n = v.Normal;
                    auto cloth = p;
                    if (Flared[arm == Rig::LeftArm ? 0 : 1] && forearm > 0)
                    {
                        // 宽袖套在前臂上，开衩向掌侧转，袖缘向肘部收拢。掌骨绑定的手套不参与。
                        Vector3 mirror{p.x < 0 ? -1.f : 1.f, 1, 1};
                        auto axis = Unit(Wrist - Elbow);
                        auto local = Product(p, mirror) - Wrist;
                        float w = Ramp(Dot(local, axis), -1.91f, -.38f) * std::min(1.f, forearm);
                        auto turn = AngleAxisDegrees(17.f * w, {-13, 8, -9});
                        cloth = Product(Wrist + Rotate(turn, local) - axis * (.17f * w), mirror);
                        n = Product(Rotate(turn, Product(n, mirror)), mirror);
                    }
                    auto sleeve = Sleeve(cloth, arm, n, elbow, wrist);
                    // 喇叭袖的外沿会越过腕线，仍由前臂带动。保留原始前臂权重，避免随手掌翻折。
                    wrist = std::min(wrist, 1 - std::clamp(forearm, 0.f, 1.f));
                    v.Position = Mix(v.Position, sleeve, armWeight);
                    v.Normal = Mix(v.Normal, n, armWeight);
                    if (wrist > 0)
                        Blend(v, arm + 1, arm + 2, wrist);
                    else if (elbow > 0)
                        Blend(v, arm, arm + 1, elbow);
                    else
                        Blend(v, 2, arm, armWeight);
                }
                else if (p.y > 14.90f)
                    Blend(v, 2, 3, Ramp(p.y, 14.90f, 15.6f));
                else if (p.y > 12.0f)
                    Blend(v, 1, 2, Ramp(p.y, 12.f, 13.1f));
                else if (p.y > 10.1f)
                    Blend(v, 0, 1, Ramp(p.y, 10.1f, 11.94f));
                else if (p.y > 6.24f)
                    Blend(v, 0, leg, Ramp(p.y, 10.f, 8.2f) * std::lerp(Ramp(x, 0.f, .9f), 1.f, split));
                else if (p.y > 1.4f)
                    Blend(v, leg + 1, leg, Ramp(p.y, 5.05f, 6.24f));
                else
                    Blend(v, leg + 2, leg + 1, Ramp(p.y, .70f, 1.40f));
                // 在肩胛与后领之间留出厚度后再做碰撞拟合，避免内、外层同时被压到同一平面。
                if (slot == 0 || slot == 2 || slot == 4)
                {
                    auto &q = v.Position;
                    float shoulder = q.y - Rest[arm].y;
                    float band =
                        Ramp(shoulder, -1.35f, -.25f) * Ramp(shoulder, .95f, .39f) * Ramp(std::abs(q.x), 2.10f, 1.21f);
                    float back = Ramp(q.z, .17f, -.36f) * Ramp(q.z, -1.58f, -.93f);
                    float outer = Ramp(std::abs(q.x), .36f, .96f);
                    q.z -= std::lerp(.084f, .193f, outer) * band * back;
                    q.y -= .022f * band * Ramp(shoulder, -.12f, .40f) * outer;
                }
            }
        };

        // 以独立头骨下方的颈根为中心收拢领口。抬高前襟时外肩逐渐回到原位，
        // 不改变衣领与肩袖的蒙皮归属。所有层共用同一条过渡曲线。
        void ShapeNeckline(Vertex &v, Vector3 head)
        {
            auto d = v.Position - head;
            if (d.y <= -2.02f || d.y >= .09f)
                return;
            float x = std::abs(d.x);
            float radius = std::sqrt(.6241f * x * x + d.z * d.z);
            float band = Ramp(d.y, -2.02f, -.89f) * Ramp(d.y, .09f, -.37f);
            float collar = band * Ramp(radius, 1.47f, .88f);
            float outer = Ramp(x, .49f, .98f);
            float narrow = 1 - .138f * collar;
            v.Position.x = head.x + d.x * narrow;
            v.Position.y += collar * (.114f - .074f * outer);
            v.Normal.x /= narrow;
        }

        void PublishJewelry(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &parameters,
                            const char *name, std::vector<Vertex> &vertices, const std::vector<unsigned> &indices)
        {
            auto mesh = std::make_shared<GpuMeshData>();
            renderer.Mesh = mesh;
            mesh->Name = name;
            mesh->IndexSize = 4;
            mesh->IndexBytes.resize(indices.size() * 4);
            std::memcpy(mesh->IndexBytes.data(), indices.data(), mesh->IndexBytes.size());
            mesh->Submeshes = {{0, int(indices.size())}};
            rig.SetMesh(renderer, vertices);
            mesh->Validate();
            auto image = std::make_shared<GpuTextureData>();
            image->Width = 1;
            image->Height = 3;
            image->Format = 4;
            image->Name = "silver";
            image->Bytes = {215, 212, 209, 255, 106, 103, 111, 255, 215, 212, 209, 255};
            renderer.Diffuse = image;
            auto material = std::make_shared<GpuMaterialData>();
            material->Name = mesh->Name;
            material->Colors["_Color"] = Color(ItemAt(parameters.Get("colorInfo"), 0).Get("color"));
            renderer.Materials.push_back(std::move(material));
        }
    }

    Vector3 AccessoryPosition(Vector3 point, const Parameter &parameters)
    {
        Vector3 axis{0, 0, 1};
        Move(point, axis, parameters);
        auto distance = LengthSquared(point);
        if (!std::isfinite(distance) || distance > 400)
            throw std::runtime_error("配饰偏移无效");
        return point;
    }

    void BuildBangle(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &parameters)
    {
        // 配饰左右方向按人物卡的挂点约定。以静止前臂构造正交坐标系，抬手时跟随小臂。
        int arm = parameters.String("parentKey").ends_with("_R") ? Rig::LeftArm : Rig::RightArm;
        auto hand = rig.Rest.at(arm + 2);
        auto delta = hand - rig.Rest.at(arm + 1);
        auto y = Unit(delta), x = Unit(Cross({0, 0, 1}, y), {1, 0, 0}), z = Cross(x, y);
        auto orient = [&](Vector3 p)
        {
            return x * p.x + y * p.y + z * p.z;
        };
        float size = std::clamp(Length(delta) / 2.1f, .80f, 1.25f);
        std::vector<Vertex> vertices;
        std::vector<unsigned> indices;
        constexpr int rings = 52, sides = 12;
        for (int k = -1; k <= 1; ++k)
            for (int i = 0; i <= rings; ++i)
                for (int j = 0; j <= sides; ++j)
                {
                    float a = 2 * std::numbers::pi_v<float> * i / rings, b = 2 * std::numbers::pi_v<float> * j / sides;
                    Vector3 ray{std::cos(a), 0, std::sin(a)};
                    Vector3 n = ray * std::cos(b) + Vector3{0, std::sin(b), 0};
                    Vector3 p = ray * (k ? .262f : .27f) + Vector3{0, .044f * k, 0} + n * (k ? .015f : .037f);
                    Move(p, n, parameters);
                    auto &v = vertices.emplace_back();
                    v.Position = hand + (orient(p) - y * .23f) * size;
                    v.Normal = Unit(orient(n), {0, 1, 0});
                    auto tangent = orient({-std::sin(a), 0, std::cos(a)});
                    v.Tangent = {tangent.x, tangent.y, tangent.z, 1};
                    v.UV = {float(i) / rings, (k + 1.5f) / 3};
                    v.Attach(arm + 1);
                    if (i && j)
                    {
                        unsigned d = unsigned(vertices.size() - 1), c = d - 1, u = c - sides - 1;
                        indices.insert(indices.end(), {u, c, d, d, u + 1, u});
                    }
                }
        PublishJewelry(renderer, rig, parameters, "bangle", vertices, indices);
    }

    void BuildEarring(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &parameters,
                      const GpuMeshData &head, float size, bool longDrop)
    {
        if (!(size > 0) || !std::isfinite(size))
            throw std::runtime_error("耳饰头部比例无效");
        // 先把人物卡的挂点投影到独立头模的耳廓。不同头宽及长耳上的多个位置仍要贴着各自一侧。
        const float side = parameters.String("parentKey").ends_with("_L") ? -1.f : 1.f;
        const auto center = rig.Rest.at(Rig::Head);
        Vector3 move{}, axis{0, 0, 1};
        Move(move, axis, parameters);
        if (!std::isfinite(LengthSquared(move)))
            throw std::runtime_error("耳饰偏移无效");
        const auto lobe = rig.Earlobes[side < 0 ? 0 : 1];
        auto target = center + (lobe + Vector3{side * .047f, std::clamp(move.y, -.16f, .39f),
                                                std::clamp(move.z, -.16f, .16f)}) * size;
        float outside = 0;
        for (int i = 0; i < head.VertexCount; ++i)
            outside = std::max(outside, (head.Read(0, i, 0) - center.x) * side / size);
        bool pendant = !longDrop && parameters.Int("id") == 3 && outside > 1.02f;
        if (pendant)
        {
            float distance = std::clamp(.618f + .429f * side * move.x, .67f, outside - .058f);
            target = center + Vector3{side * distance, -.072f + .87f * move.y, .074f - .20f * (distance - .65f)} * size;
        }
        float best = 4;
        auto pin = target;
        for (int i = 0; i < head.VertexCount; ++i)
        {
            Vector3 p{head.Read(0, i, 0), head.Read(0, i, 1), head.Read(0, i, 2)};
            if ((p.x - center.x) * side < .46f * size)
                continue;
            auto distance = LengthSquared(p - target);
            if (pendant)
                distance += 4.f * (p.x - target.x) * (p.x - target.x);
            if (distance < best)
            {
                pin = p;
                best = distance;
            }
        }
        if (!pendant)
            pin.x += std::clamp(move.x * .039f, -.046f, .046f);
        std::vector<Vertex> vertices;
        std::vector<unsigned> indices;
        constexpr unsigned rings = 36, sides = 10;
        const Vector3 lateral{.84f * side, 0, -.543f};
        const Vector3 normal{.543f * side, 0, .84f};
        const bool flower = !longDrop && parameters.Int("id") == 5;
        for (unsigned i = 0; i <= rings; ++i)
            for (unsigned j = 0; j <= sides; ++j)
            {
                float a = 2 * std::numbers::pi_v<float> * i / rings;
                float b = 2 * std::numbers::pi_v<float> * j / sides;
                Vector3 spoke = lateral * std::sin(a) + Vector3{0, std::cos(a), 0};
                Vector3 n = spoke * std::cos(b) + normal * std::sin(b);
                float bead = .5f - .5f * std::cos(a);
                Vector3 p = spoke * .065f - Vector3{0, .065f, 0} + n * (.012f + .019f * std::pow(bead, 12.f));
                if (pendant || longDrop)
                    p = (spoke - Vector3{0, 1, 0}) * (longDrop ? .052f : .021f) + n * .005f;
                if (flower)
                {
                    float petal = .5f + .5f * std::cos(6 * a);
                    float width = .022f + .021f * petal;
                    p = spoke * (.035f + .041f * petal) + n * width + normal * (.037f + .016f * petal);
                    bead = petal;
                }
                Move(p, n, parameters);
                if (!std::isfinite(LengthSquared(p - move)) || !std::isfinite(LengthSquared(n)) ||
                    LengthSquared(p - move) > 4)
                    throw std::runtime_error("耳饰缩放或旋转无效");
                auto &v = vertices.emplace_back();
                v.Position = pin + (p - move) * size;
                v.Normal = Unit(n, normal);
                auto tangent = Unit(Cross({0, 1, 0}, v.Normal), {1, 0, 0});
                v.Tangent = {tangent.x, tangent.y, tangent.z, 1};
                v.UV = {float(i) / rings, .2f + .6f * bead};
                v.Attach(Rig::Head);
                if (i && j)
                {
                    unsigned d = unsigned(vertices.size() - 1), c = d - 1, u = c - sides - 1;
                    indices.insert(indices.end(), {u, c, d, d, u + 1, u});
                }
            }
        if (flower || pendant || longDrop)
        {
            const int steps = longDrop ? 112 : 36;
            for (int i = 0; i <= steps; ++i)
                for (int j = 0; j <= 10; ++j)
                {
                    float t = float(i) / steps, angle = j * .2f * std::numbers::pi_v<float>;
                    auto n = lateral * std::sin(angle) + normal * std::cos(angle);
                    float gem = std::max(0.f, 1 - std::abs(t - .84f) * 6.2f);
                    auto p = normal * .049f - Vector3{0, .43f * t, 0} + n * (.009f + .026f * gem);
                    if (pendant)
                    {
                        gem = Ramp(t, .27f, .33f);
                        float width = .005f + .011f * Ramp(t, .19f, .12f) * Ramp(t, .054f, .12f) +
                                      .022f * gem * t * Ramp(t, 1.f, .94f);
                        p = normal * .018f - Vector3{0, .027f + .309f * t, 0} + n * width;
                    }
                    if (longDrop)
                    {
                        // 左、右独立保存的长坠。细链与多面珠石共用纵轴，缩放和旋转围绕耳垂。
                        float bead = std::max(0.f, 1 - std::abs(t - .245f) * 9.f);
                        float pearl = std::max(0.f, 1 - std::pow((t - .626f) * 14.f, 2.f));
                        float clasp = std::max(0.f, 1 - std::pow((t - .961f) * 25.f, 2.f));
                        gem = std::max({pearl, clasp, Ramp(bead, .13f, .21f)});
                        float knots = Ramp(t, .82f, .85f) * Ramp(t, .93f, .91f);
                        float width = .0047f + .042f * bead + .031f * std::sqrt(pearl) +
                                      .021f * std::sqrt(clasp) + .009f * knots * (1 + std::cos(t * 154));
                        gem = std::max(gem, knots);
                        p = normal * (.032f + .027f * t) - Vector3{0, .077f + .886f * t, 0} + n * width;
                        n.y = .54f * ((.245f - t) * 9.f * bead + (.626f - t) * 14.f * pearl +
                                      (.961f - t) * 25.f * clasp);
                    }
                    Move(p, n, parameters);
                    if (!std::isfinite(LengthSquared(p - move)) || !std::isfinite(LengthSquared(n)) ||
                        LengthSquared(p - move) > 16)
                        throw std::runtime_error("耳坠缩放或旋转无效");
                    auto &v = vertices.emplace_back();
                    v.Position = pin + (p - move) * size;
                    v.Normal = Unit(n, normal);
                    auto tangent = Unit(Cross({0, 1, 0}, v.Normal), {1, 0, 0});
                    v.Tangent = {tangent.x, tangent.y, tangent.z, 1};
                    v.UV = {t, .25f + .50f * gem};
                    v.Attach(Rig::Head);
                    if (i && j)
                    {
                        auto d = unsigned(vertices.size() - 1), c = d - 1, u = c - 11;
                        indices.insert(indices.end(), {u, c, d, d, u + 1, u});
                    }
                }
        }
        if (side > 0)
            for (size_t i = 0; i < indices.size(); i += 3)
                std::swap(indices[i + 1], indices[i + 2]);
        PublishJewelry(renderer, rig, parameters, longDrop ? "chain_drop" : flower ? "flower_drop" : "earring",
                       vertices, indices);
        if (pendant || longDrop)
        {
            auto &colors = parameters.Get("colorInfo");
            auto metal = Color(ItemAt(colors, 0).Get("color"));
            auto stone = Color(ItemAt(colors, 1).Get("color"), metal);
            if (longDrop)
            {
                metal = {metal.x * .91f, metal.y * .73f, metal.z * .39f, 1};
                stone = {stone.x * .77f, stone.y * .93f, stone.z * .96f, 1};
            }
            auto texture = std::make_shared<GpuTextureData>();
            texture->Name = "ear_drop";
            texture->Width = 1;
            texture->Height = 2;
            texture->Format = 4;
            texture->WrapV = 1;
            for (auto color : {metal, stone})
                for (auto channel : {color.x, color.y, color.z, 1.f})
                    texture->Bytes.push_back(uint8_t(channel * 255 + .5f));
            renderer.Diffuse = texture;
            auto finish = std::make_shared<GpuMaterialData>(*renderer.Materials.front());
            finish->Colors["_Color"] = {1, 1, 1, 1};
            finish->Floats["IndependentGloss"] = .83f;
            finish->Floats["IndependentMetal"] = .53f;
            renderer.Materials.front() = std::move(finish);
        }
    }

    Wearable::Wearable(const GpuPrefabData &prefab, const Rig &rig, std::string role, int slot,
                       const Parameter &parameters, const Parameter &body, std::string parent, bool unlockedHair)
        : rig_(rig), role_(std::move(role)), parent_(parameters.String("parentKey")), slot_(slot),
          parameters_(parameters), body_(body), root_(prefab.RootId)
    {
        if (parent_.empty() || parent_ == "0")
            parent_ = std::move(parent);
        for (auto &n : prefab.Nodes)
            nodes_.emplace(n.Id, &n);
        if (role_ == "hair")
            ReadHairAdjustments(prefab, unlockedHair);
        if (role_ == "hair" || role_ == "accessory" || role_ == "clothes")
        {
            // 卡片可按组关闭摆动。只读取本预制件中启用的发束，外部引用的同号节点不能参与计算。
            const auto &saved = parameters.Get("dictBundle");
            spring_.Fixed = parameters.Int("noShake") != 0;
            if (role_ == "hair" && !saved.Children.empty())
            {
                auto disabled = [](const auto &group) { return group.Int("noShake") != 0; };
                spring_.Fixed |= std::all_of(saved.Children.begin(), saved.Children.end(), disabled);
                partialMotion_ = !spring_.Fixed && std::any_of(saved.Children.begin(), saved.Children.end(), disabled);
            }
            std::set<std::int64_t> fixed;
            for (const auto &component : prefab.Components)
            {
                auto groups = component.Data.Get("boneInfo").Array();
                for (size_t i = 0; i < groups.size(); ++i)
                    if (saved.Get(std::to_string(i)).Int("noShake"))
                        for (auto &bone : groups[i].Get("dynamicBone").Array())
                            if (!bone.Int("m_FileID") && bone.Int("m_PathID"))
                                fixed.insert(bone.Int("m_PathID"));
            }
            for (const auto &component : prefab.Components)
            {
                auto &data = component.Data;
                auto &root = data.Get("m_Root");
                if (component.ClassId != 114 || !data.Has("m_Elasticity") || !data.Has("m_Stiffness") ||
                    root.Int("m_FileID") || !root.Int("m_PathID") || !nodes_.contains(root.Int("m_PathID")))
                    continue;
                bool enabled = data.Int("m_Enabled", 1) && !fixed.contains(component.PathId);
                // 保留预制件内部的单独禁用项。整束退回分区摆动时也要尊重禁用的子树。
                if (role_ == "hair")
                {
                    for (auto &child : data.Get("m_Exclusions").Array())
                        if (!child.Int("m_FileID") && nodes_.contains(child.Int("m_PathID")))
                            movingRoots_[child.Int("m_PathID")] = false;
                    auto entry = movingRoots_.try_emplace(root.Int("m_PathID"), enabled).first;
                    entry->second &= enabled;
                }
                if (!enabled || spring_.Fixed)
                    continue;
                float damping = data.Float("m_Damping", spring_.Damping);
                float elasticity = data.Float("m_Elasticity"), stiffness = data.Float("m_Stiffness");
                if (std::isfinite(damping) && std::isfinite(elasticity) && std::isfinite(stiffness))
                {
                    ++spring_.Samples;
                    auto mean = [&](float current, float value)
                    {
                        return std::lerp(current, std::clamp(value, 0.f, 1.f), 1.f / spring_.Samples);
                    };
                    spring_.Damping = mean(spring_.Damping, damping);
                    spring_.Elasticity = mean(spring_.Elasticity, elasticity);
                    spring_.Stiffness = mean(spring_.Stiffness, stiffness);
                }
                float gravity = -data.Get("m_Force").Float("y");
                if (std::isfinite(gravity))
                    hairPull_ = std::max(hairPull_, Ramp(gravity, .001f, .01f));
            }
            if (role_ == "hair" && !movingRoots_.empty())
            {
                auto active = [](const auto &entry) { return entry.second; };
                spring_.Fixed |= std::none_of(movingRoots_.begin(), movingRoots_.end(), active);
                partialMotion_ |= !spring_.Fixed && !std::all_of(movingRoots_.begin(), movingRoots_.end(), active);
            }
        }
        if (role_ != "clothes")
            return;
        // 完整版、替换版与可选配件可以同时处于激活状态，节点名也可能完全相同。
        // 先用预制件的本地 GameObject 引用判定，不把另一个资源包的同号对象当成本包节点。
        auto select = [&](const Parameter &reference, bool visible)
        {
            auto id = reference.Int("m_PathID");
            if (id && !reference.Int("m_FileID"))
                clothingStates_[id] = visible;
        };
        for (auto &c : prefab.Components)
        {
            if (c.ClassId != 114)
                continue;
            for (auto key : {"objTopHalf", "objBotHalf", "objTopDef", "objBotDef"})
                select(c.Data.Get(key), std::string_view(key).ends_with("Def"));
            auto hidden = parameters.Get("hideOpt").Array();
            for (size_t i = 0; i < std::min<size_t>(hidden.size(), 2); ++i)
                for (auto &p : c.Data.Get(i ? "objOpt02" : "objOpt01").Array())
                    select(p, hidden[i].Number == 0);
        }
    }

    void Wearable::ReadHairAdjustments(const GpuPrefabData &prefab, bool unlocked)
    {
        const auto &saved = parameters_.Get("dictBundle");
        if (saved.Children.empty())
            return;
        for (auto &component : prefab.Components)
        {
            if (component.ClassId != 114)
                continue;
            auto groups = component.Data.Get("boneInfo").Array();
            for (size_t i = 0; i < groups.size(); ++i)
            {
                auto &group = groups[i];
                auto &ref = group.Get("trfCorrect");
                auto id = ref.Int("m_PathID");
                if (!id || ref.Int("m_FileID") || !nodes_.contains(id))
                    continue;
                const auto &entry = saved.Get(std::to_string(i));
                auto move = entry.Get("moveRate").Array(), turn = entry.Get("rotRate").Array();
                if (move.size() != 3 || turn.size() != 3)
                    continue;
                auto pose = [&](const char *low, const char *high, std::span<const Parameter> values)
                {
                    auto axis = [&](const char *name, size_t j)
                    {
                        float t = float(values[j].Number);
                        if (!unlocked)
                            t = std::clamp(t, 0.f, 1.f);
                        return std::lerp(group.Get(low).Float(name), group.Get(high).Float(name), t);
                    };
                    return Vector3{axis("x", 0), axis("y", 1), axis("z", 2)};
                };
                if (!group.Has("posMin") || !group.Has("posMax") || !group.Has("rotMin") || !group.Has("rotMax"))
                    continue;
                auto position = pose("posMin", "posMax", move);
                auto rotation = pose("rotMin", "rotMax", turn);
                if (!std::isfinite(LengthSquared(position)) || !std::isfinite(LengthSquared(rotation)))
                    continue;
                NativeSceneNode local("", "hair");
                local.LocalPosition(position);
                local.LocalRotation(EulerRotation(rotation));
                local.LocalScale(nodes_.at(id)->Scale);
                adjustedHair_[id] = local.LocalMatrix();
            }
        }
    }

    // 同一发束下可以有多个被蒙皮引用的子骨。以预制件原姿势为基准，只传递卡内调节造成的差值。
    std::vector<float> Wearable::SpringWeights(const GpuRendererData &source, const GpuMeshData &mesh) const
    {
        if (!partialMotion_ || mesh.VertexCount <= 0 || mesh.VertexCount > 1250000 || source.Bones.size() > 8192)
            return {};
        // 重新蒙皮会合并原来的发束骨骼，先从原网格把各顶点的活动权重取出。
        std::vector<float> mask(size_t(mesh.VertexCount), 0.f);
        if (!source.Skinned || movingRoots_.empty())
            return mask;
        std::vector<bool> moving(source.Bones.size(), false);
        for (size_t j = 0; j < source.Bones.size(); ++j)
        {
            if (source.Bones[j].FileId)
                continue;
            auto id = source.Bones[j].PathId;
            for (int depth = 0; depth < 128 && nodes_.contains(id); ++depth)
            {
                auto group = movingRoots_.find(id);
                if (group != movingRoots_.end())
                {
                    moving[j] = group->second;
                    break;
                }
                if (id == root_)
                    break;
                id = nodes_.at(id)->ParentId;
            }
        }
        for (int i = 0; i < mesh.VertexCount; ++i)
        {
            for (int k = 0; k < 4; ++k)
            {
                auto weight = mesh.Read(12, i, k), index = mesh.Read(13, i, k);
                if (weight > 0 && weight <= 1 && index >= 0 && index < moving.size() &&
                    index == std::floor(index) && moving[size_t(index)])
                    mask[i] += weight;
            }
            mask[i] = std::min(1.f, mask[i]);
        }
        return mask;
    }

    std::vector<Matrix4x4> Wearable::HairTransforms(const GpuRendererData &renderer) const
    {
        if (adjustedHair_.empty() || !renderer.Skinned)
            return {};
        std::vector<Matrix4x4> changes(renderer.Bones.size(), IdentityMatrix());
        NativeSceneNode local("", "hair");
        for (size_t j = 0; j < renderer.Bones.size(); ++j)
        {
            if (renderer.Bones[j].FileId)
                continue;
            auto id = renderer.Bones[j].PathId;
            auto before = IdentityMatrix(), after = before;
            bool changed = false;
            for (int depth = 0; depth < 128 && id != root_ && nodes_.contains(id); ++depth)
            {
                auto &n = *nodes_.at(id);
                local.LocalPosition(n.Position);
                local.LocalRotation(n.Rotation);
                local.LocalScale(n.Scale);
                auto pose = local.LocalMatrix();
                auto replacement = adjustedHair_.find(id);
                before = MultiplyMatrix(before, pose);
                after = MultiplyMatrix(after, replacement != adjustedHair_.end() ? replacement->second : pose);
                changed |= replacement != adjustedHair_.end();
                id = n.ParentId;
            }
            if (changed && id == root_)
                changes[j] = MultiplyMatrix(InverseMatrix(before), after);
        }
        return changes;
    }

    const GpuNodeData *Wearable::Visible(const GpuRendererData &renderer) const
    {
        if (!renderer.Enabled || renderer.Mesh.FileId || !renderer.Mesh.PathId)
            return nullptr;
        auto source = nodes_.at(renderer.NodeId);
        size_t depth = 0;
        for (auto p = source; p; p = nodes_.contains(p->ParentId) ? nodes_.at(p->ParentId) : nullptr)
        {
            if (++depth > 128)
                throw std::runtime_error("服饰节点层级异常");
            auto &name = p->Name;
            // 预制件中完整与半穿状态可能都为激活，也可能默认激活了后者。
            if (role_ == "clothes")
            {
                if (auto state = clothingStates_.find(p->GameObjectId); state != clothingStates_.end())
                {
                    if (!state->second)
                        return nullptr;
                    continue;
                }
                if (name == "n_top_b" || name == "n_bot_b" || name == "n_clothes_half" || name == "n_bra_b" ||
                    name == "n_panst_b")
                    return nullptr;
                if (name == "n_top_a" || name == "n_bot_a" || name == "n_clothes_def" || name == "n_bra_a" ||
                    name == "n_panst_a")
                    continue;
                // 只有完全没有状态引用的旧包才需要按后缀推测。默认分组下面的 _a 和 _b
                // 也可能是同一件衣服的不同衣片，例如衬衫与肩章。
                if (clothingStates_.empty() && name.ends_with("_b") && p == source)
                {
                    auto primary = name.substr(0, name.size() - 1) + "a";
                    for (auto &[id, n] : nodes_)
                        if (n->ParentId == p->ParentId && n->Name == primary)
                            return nullptr;
                }
            }
            if (!p->Active && p->Id != root_)
                return nullptr;
        }
        return source;
    }

    Matrix4x4 Wearable::LocalToRoot(int64_t id, Matrix4x4 &afterMove) const
    {
        auto result = IdentityMatrix();
        bool outer = false;
        NativeSceneNode local("", "local");
        for (int depth = 0; depth < 128 && nodes_.contains(id); ++depth)
        {
            auto &n = *nodes_.at(id);
            if (n.Id == root_)
                break;
            // 卡里的两级 addMove 替换 N_move 的局部姿势。叠加预制件编辑时的位置会使整组配饰错位。
            if (role_ == "accessory" && (n.Name == "N_move" || n.Name == "N_move2"))
            {
                outer = true;
                id = n.ParentId;
                continue;
            }
            // nc 是背饰编辑用的挂点校正节点。选用人物自己的肩胛挂点后只保留校正轴，
            // 其他持有节点的相对位置仍属于配饰本身。
            const bool alignBack = outer && n.Name == "nc" && parent_ == "N_Back";
            local.LocalPosition(alignBack ? Vector3{} : n.Position);
            local.LocalRotation(n.Rotation);
            local.LocalScale(n.Scale);
            // N_move 之外的预制件偏移不随卡片里的配饰缩放。即使是空骨骼的 SkinnedMesh，
            // 外层节点仍可能用于把同一套头饰切换到额头、发顶等不同挂点。
            auto &destination = outer ? afterMove : result;
            destination = MultiplyMatrix(destination, local.LocalMatrix());
            id = n.ParentId;
        }
        return result;
    }

    // 服装已从预制件空间变换到独立骨架。沿实际 UV 重新求每个顶点的切线，
    // 使不同大小的三角形、非等比缩放和镜像的左右衣片在弯曲时保持一致的法线方向。
    void RebuildWearableTangents(const GpuMeshData &mesh, std::span<Vertex> vertices)
    {
        struct Frame
        {
            Vector3 Tangent{}, Bitangent{};
            float Sign = 0;
        };
        if ((mesh.IndexSize != 2 && mesh.IndexSize != 4) || vertices.size() != size_t(mesh.VertexCount))
            throw std::runtime_error("服饰切线的网格格式不完整");
        std::vector<Frame> frames(vertices.size());
        for (const auto &sub : mesh.Submeshes)
        {
            if (sub.Topology != 0)
                continue;
            if (sub.FirstIndex < 0 || sub.IndexCount < 0 ||
                size_t(sub.FirstIndex) + sub.IndexCount > mesh.IndexBytes.size() / mesh.IndexSize)
                throw std::runtime_error("服饰切线的子网格范围无效");
            for (int k = 0; k + 2 < sub.IndexCount; k += 3)
            {
                size_t tri[3];
                for (int j = 0; j < 3; ++j)
                {
                    auto index = int64_t(mesh.Index(size_t(sub.FirstIndex) + k + j)) + sub.BaseVertex;
                    if (index < 0 || index >= mesh.VertexCount)
                        throw std::runtime_error("服饰切线的顶点索引无效");
                    tri[j] = size_t(index);
                }
                auto &a = vertices[tri[0]], &b = vertices[tri[1]], &c = vertices[tri[2]];
                float u = b.UV.x - a.UV.x, v = b.UV.y - a.UV.y;
                float x = c.UV.x - a.UV.x, y = c.UV.y - a.UV.y;
                float det = u * y - v * x;
                auto ab = b.Position - a.Position, ac = c.Position - a.Position;
                if (!std::isfinite(det) || std::abs(det) < 1.e-12f ||
                    LengthSquared(Cross(ab, ac)) < 1.e-18f)
                    continue;
                auto tangent = Unit((ab * y - ac * v) / det);
                auto bitangent = Unit((ac * u - ab * x) / det);
                if (!std::isfinite(LengthSquared(tangent) + LengthSquared(bitangent)))
                    continue;
                for (int j = 0; j < 3; ++j)
                {
                    auto &frame = frames[tri[j]];
                    const auto &point = vertices[tri[j]];
                    float handed = Dot(Cross(point.Normal, tangent), bitangent);
                    if (std::abs(handed) < .00001f)
                        continue;
                    float sign = std::copysign(1.f, handed);
                    // 跨越镜像接缝的共用顶点没有唯一切线，保留几何法线并由像素着色器逐面重建。
                    if (frame.Sign && sign != frame.Sign)
                    {
                        frame.Sign = 2;
                        continue;
                    }
                    frame.Sign = sign;
                    auto left = vertices[tri[(j + 1) % 3]].Position - point.Position;
                    auto right = vertices[tri[(j + 2) % 3]].Position - point.Position;
                    float angle = std::atan2(Length(Cross(left, right)), Dot(left, right));
                    frame.Tangent += tangent * angle;
                    frame.Bitangent += bitangent * angle;
                }
            }
        }
        for (size_t i = 0; i < vertices.size(); ++i)
        {
            const auto &frame = frames[i];
            auto &v = vertices[i];
            auto t = Unit(frame.Tangent - v.Normal * Dot(v.Normal, frame.Tangent));
            if (std::abs(frame.Sign) != 1 || LengthSquared(t) < .5f ||
                Dot(Cross(v.Normal, t), frame.Bitangent) * frame.Sign <= 0)
            {
                v.Tangent.w = 0;
                continue;
            }
            v.Tangent = {t.x, t.y, t.z, frame.Sign};
        }
    }

    bool Wearable::Fit(NativeSceneRenderer &renderer, const BoneAdjustment *mount, const HeelDefinition *heels,
                       std::span<const BoneAdjustment> modifiers, std::vector<Vector3> *hairPivots) const
    {
        auto &m = *renderer.Mesh;
        auto &source = renderer.Source;
        auto afterMove = IdentityMatrix();
        auto local = LocalToRoot(source.NodeId, afterMove);
        auto matrix = local;
        if (role_ == "accessory" && source.Skinned)
        {
            auto &node = *nodes_.at(source.NodeId);
            auto parent = nodes_.find(node.ParentId);
            // 一些导出器已将 Z 向上的 Armature 轴转换烘入绑定空间，不能对蒙皮再转 90 度。
            if (m.BindPoses.empty() || (parent != nodes_.end() && parent->second->Name == "Armature" &&
                                        std::abs(TransformVector({0, 1, 0}, local).z) > .99f))
                matrix = IdentityMatrix();
        }
        auto &rest = rig_.Rest;
        if (m.VertexCount > 1250000 || source.Bones.size() > 8192)
            throw std::runtime_error("服饰网格超出独立预览限制");
        auto boneName = [&](size_t idx) -> std::string_view
        {
            if (idx >= source.Bones.size())
                return {};
            auto id = source.Bones[idx].PathId;
            return nodes_.contains(id) ? nodes_.at(id)->Name : std::string_view{};
        };
        Tailor tailor(rig_, body_);
        std::array<FootPose, 2> feet;
        std::vector<int> hanging(source.Bones.size(), -1);
        std::vector<bool> drapeChain, frontChain;
        bool suit = false, headSpace = false;
        float units = 1.f;
        // 同一服饰可能按厘米建模或带有旋转的根节点。先消掉网格到身高基准骨的绑定变换。
        for (size_t i = 0; i < m.BindPoses.size(); ++i)
        {
            auto name = boneName(i);
            if (name == "cf_N_height" || name == "cm_N_height")
            {
                matrix = m.BindPoses[i];
                suit = true;
                break;
            }
            if (name.starts_with("cf_J_") || name.starts_with("cm_J_"))
            {
                matrix = IdentityMatrix();
                suit = true;
                if (name.starts_with("cf_J_Head"))
                    headSpace = true;
            }
        }
        // 披肩可以拆成多个子网格。末端的网格有时只引用自定义骨链，绑定列表里没有人体骨。
        // 沿实际层级寻找肩部挂点，使末端与领口共用一套坐标和垂坠方向。
        // 裙前的饰带也常由腰骨下的自定义关节驱动，跨过中线的连续衣片共用同一挂点。
        if (role_ == "clothes" && (slot_ == 0 || slot_ == 1))
        {
            drapeChain.resize(source.Bones.size());
            for (size_t j = 0; j < std::min(source.Bones.size(), m.BindPoses.size()); ++j)
            {
                auto node = nodes_.find(source.Bones[j].PathId);
                if (source.Bones[j].FileId)
                    continue;
                for (int depth = 0; depth < 48 && node != nodes_.end(); ++depth)
                {
                    const auto &name = node->second->Name;
                    if (name.starts_with("cf_") || name.starts_with("cm_"))
                    {
                        bool anchor = slot_ == 0
                                          ? name.starts_with("cf_J_Shoulder") || name.starts_with("cm_J_Shoulder")
                                          : name.starts_with("cf_J_Kosi") || name.starts_with("cm_J_Kosi") ||
                                                name == "cf_J_Hips" || name == "cm_J_Hips";
                        if (depth && anchor)
                        {
                            drapeChain[j] = true;
                            if (!suit)
                            {
                                auto unused = IdentityMatrix();
                                auto bone = LocalToRoot(source.Bones[j].PathId, unused);
                                matrix = MultiplyMatrix(m.BindPoses[j], bone);
                                suit = true;
                            }
                        }
                        break;
                    }
                    node = nodes_.find(node->second->ParentId);
                }
            }
        }
        if (suit)
        {
            Vector3 indexKnuckle{}, littleKnuckle{};
            for (size_t i = 0; i < m.BindPoses.size(); ++i)
            {
                auto name = boneName(i);
                auto pose = MultiplyMatrix(InverseMatrix(m.BindPoses[i]), matrix);
                auto pivot = TransformPoint({}, pose);
                // 长袖挂件有独立于手臂的连续骨链。用 MOD 的首尾绑定点确定原始方向和长度。
                if (name.starts_with("cf_J_ArmXG_") || name.starts_with("cm_J_ArmXG_"))
                {
                    const int side = pivot.x < 0 ? 1 : 0;
                    auto &d = tailor.Drops[side];
                    if (i < hanging.size())
                        hanging[i] = side;
                    if (name.ends_with("_00"))
                        d.Start = pivot;
                    if (d.End.x == 0 || pivot.y < d.End.y)
                        d.End = pivot;
                }
                if (role_ == "clothes" && (slot_ == 4 || slot_ == 0 || slot_ == 2))
                    tailor.AddKnuckle(i, name, pivot);
                pivot.x = std::abs(pivot.x);
                float scale = Length(TransformVector({1, 0, 0}, pose));
                if (scale > .5f && scale < 2.f && name.starts_with("cf_J_"))
                    units = 1.f / scale;
                if (name.starts_with("cf_J_ArmUp01"))
                    tailor.Arm = pivot;
                if (name.starts_with("cf_J_ArmLow01"))
                    tailor.Elbow = pivot;
                if (name.starts_with("cf_J_Hand_dam") || name.starts_with("cm_J_Hand_dam"))
                    tailor.Wrist = pivot;
                if (name.starts_with("cf_J_Hand_Index01") || name.starts_with("cm_J_Hand_Index01"))
                    indexKnuckle = pivot;
                if (name.starts_with("cf_J_Hand_Little01") || name.starts_with("cm_J_Hand_Little01"))
                    littleKnuckle = pivot;
            }
            tailor.Arm = tailor.Arm * units;
            tailor.Elbow = tailor.Elbow * units;
            tailor.Wrist = tailor.Wrist * units;
            if (heels && std::any_of(heels->Bones.begin(), heels->Bones.end(), [](const HeelBone &bone)
                                     { return std::abs(bone.Roll.x) > 7.f; }))
            {
                for (size_t j = 0; j < std::min(source.Bones.size(), m.BindPoses.size()); ++j)
                {
                    auto name = boneName(j);
                    if (!name.starts_with("cf_J_Foot") && !name.starts_with("cf_J_Toes"))
                        continue;
                    auto pose = MultiplyMatrix(InverseMatrix(m.BindPoses[j]), matrix);
                    auto pivot = TransformPoint({}, pose) * units;
                    auto &foot = feet[pivot.x < 0];
                    foot.Bind(*heels, name, int(j), pivot, pose);
                    // 鞋面饰物可能只绑到脚趾。用子骨的局部变换反求未列入蒙皮表的父骨绑定姿势，
                    // 保证独立子网格与鞋面绕同一足弓转动。父骨有直接绑定时优先使用原矩阵。
                    auto it = nodes_.find(source.Bones[j].PathId);
                    for (int depth = 0; depth < 2 && it != nodes_.end(); ++depth)
                    {
                        const auto &child = *it->second;
                        auto parent = nodes_.find(child.ParentId);
                        if (parent == nodes_.end())
                            break;
                        const auto &parentName = parent->second->Name;
                        int joint = child.Name.starts_with("cf_J_Toes01_") && parentName.starts_with("cf_J_Foot02_")
                                        ? 1
                                    : child.Name.starts_with("cf_J_Foot02_") && parentName.starts_with("cf_J_Foot01_")
                                        ? 0
                                        : -1;
                        if (joint < 0 || foot.Joints[joint].Index >= 0 || std::abs(child.Scale.x) < .0001f ||
                            std::abs(child.Scale.y) < .0001f || std::abs(child.Scale.z) < .0001f)
                            break;
                        NativeSceneNode transform("", "local");
                        transform.LocalPosition(child.Position);
                        transform.LocalRotation(child.Rotation);
                        transform.LocalScale(child.Scale);
                        pose = MultiplyMatrix(InverseMatrix(transform.LocalMatrix()), pose);
                        foot.Bind(*heels, parentName, int(source.Bones.size()) + joint, TransformPoint({}, pose) * units,
                                  pose);
                        it = parent;
                    }
                }
                for (auto &foot : feet)
                    foot.Prepare();
                renderer.FittedSole = feet[0].Active || feet[1].Active;
            }
            if (indexKnuckle.x > 0 && littleKnuckle.x > 0)
                tailor.Glove = PalmFrame::FromKnuckles(indexKnuckle * units - tailor.Wrist,
                                                       littleKnuckle * units - tailor.Wrist, 1.f);
            if (role_ == "clothes" && (slot_ == 4 || slot_ == 0))
            {
                // 有些袖片自带多条分叉骨链。沿非人体骨骼向上找到上臂或前臂挂点，
                // 不按顶点离手腕的距离猜测。分开的飘带与袖口网格共用同一个绑定方向。
                std::array<int64_t, 2> roots{};
                std::array<Vector3, 2> start{}, end{};
                std::vector<int64_t> chain(source.Bones.size());
                struct Pendant
                {
                    int First = 32, Last = -1;
                    Vector3 Start{}, End{};
                };
                std::map<int64_t, Pendant> pendants, upperChains;
                std::vector<Vector3> pivots(source.Bones.size());
                for (size_t j = 0; j < std::min(source.Bones.size(), m.BindPoses.size()); ++j)
                {
                    auto it = nodes_.find(source.Bones[j].PathId);
                    if (it == nodes_.end() || source.Bones[j].FileId)
                        continue;
                    auto pivot = TransformPoint({}, MultiplyMatrix(InverseMatrix(m.BindPoses[j]), matrix));
                    pivots[j] = pivot;
                    auto member = it->second;
                    for (int depth = 0; depth < 32; ++depth)
                    {
                        if (member->Name.starts_with("cf_") || member->Name.starts_with("cm_"))
                            break;
                        auto parent = nodes_.find(member->ParentId);
                        if (parent == nodes_.end())
                            break;
                        auto &name = parent->second->Name;
                        if (name.starts_with("cf_J_ArmLow") || name.starts_with("cm_J_ArmLow"))
                        {
                            // 挂点与空的导向节点不一定出现在绑定表中，按层级深度取首尾。
                            auto &ribbon = pendants[member->Id];
                            chain[j] = member->Id;
                            if (depth < ribbon.First)
                            {
                                ribbon.First = depth;
                                ribbon.Start = pivot;
                            }
                            if (depth > ribbon.Last)
                            {
                                ribbon.Last = depth;
                                ribbon.End = pivot;
                            }
                            break;
                        }
                        if (slot_ == 4 && (name.starts_with("cf_J_ArmUp") || name.starts_with("cm_J_ArmUp")))
                        {
                            int side = pivot.x < 0 ? 1 : 0;
                            chain[j] = member->Id;
                            auto &upper = upperChains[member->Id];
                            if (depth < upper.First)
                            {
                                upper.First = depth;
                                upper.Start = pivot;
                            }
                            if (depth > upper.Last)
                            {
                                upper.Last = depth;
                                upper.End = pivot;
                            }
                            if (depth == 0 && std::abs(pivot.x * units) > 1.5f &&
                                std::abs(pivot.x * units) < tailor.Elbow.x &&
                                std::abs(pivot.y * units - tailor.Arm.y) < 1.f)
                            {
                                roots[side] = member->Id;
                                start[side] = pivot;
                            }
                            break;
                        }
                        member = parent->second;
                    }
                }
                for (int side = 0; side < 2; ++side)
                {
                    auto &drop = tailor.Drops[side];
                    if (drop.Start.x)
                        continue;
                    if (rig_.Sleeves[side] >= 0)
                    {
                        // 宽袖可能在肘关节附近分为上下两条短链，两条都挂在上臂的末端。
                        std::array<int64_t, 2> fork{};
                        int count = 0;
                        for (const auto &[id, chainInfo] : upperChains)
                        {
                            auto pivot = chainInfo.Start * units;
                            auto span = (chainInfo.End - chainInfo.Start) * units;
                            if ((pivot.x < 0 ? 1 : 0) != side || chainInfo.Last - chainInfo.First < 2 ||
                                std::abs(std::abs(pivot.x) - tailor.Elbow.x) > .68f ||
                                std::abs(pivot.y - tailor.Elbow.y) > 1.08f ||
                                std::abs(span.x) < 1.65f || std::abs(span.x) > 4.6f ||
                                std::abs(span.z) > 1.67f || span.x * pivot.x < 0)
                                continue;
                            if (count < 2)
                                fork[count] = id;
                            ++count;
                        }
                        if (count == 2)
                        {
                            auto &a = upperChains.at(fork[0]), &b = upperChains.at(fork[1]);
                            auto delta = (a.Start - b.Start) * units;
                            if (std::abs(delta.y) > .31f && std::abs(delta.x) < .57f)
                            {
                                drop.Start = (a.Start + b.Start) * .5f;
                                drop.End = (a.End + b.End) * .5f;
                                drop.Paired = true;
                                for (size_t j = 0; j < chain.size(); ++j)
                                    if (chain[j] == fork[0] || chain[j] == fork[1])
                                        hanging[j] = side;
                                continue;
                            }
                        }
                    }
                    if (!roots[side] && rig_.Sleeves[side] >= 0)
                    {
                        // 忽略袖口、硬护腕的短骨链和远离前臂的配件。
                        for (auto &[id, ribbon] : pendants)
                        {
                            const auto root = ribbon.Start * units;
                            const auto span = (ribbon.End - ribbon.Start) * units;
                            const auto length = Length(span);
                            // 绑在上衣上的短纱从袖口向斜后方伸出，松弛时也应向下垂。
                            // 普通手套飘带的骨链更长，末端通常已低于肘关节。
                            bool veil = slot_ == 0 && ribbon.Last - ribbon.First >= 2 &&
                                        length >= 1.7f && length < 3.5f && span.y > .25f &&
                                        span.z < -.62f && span.x * root.x > 0 && std::abs(span.x) > 1.2f;
                            bool strap = slot_ == 4 && ribbon.Last - ribbon.First >= 3 &&
                                         length >= 2.5f && length <= 8.f && span.y <= -.7f &&
                                         std::abs(span.x) >= .22f;
                            if ((root.x < 0 ? 1 : 0) != side || (!veil && !strap) ||
                                std::abs(root.x) < tailor.Elbow.x - .3f || std::abs(root.x) > tailor.Wrist.x ||
                                std::abs(root.y - tailor.Elbow.y) > 1.2f ||
                                length <= Length((end[side] - start[side]) * units))
                                continue;
                            roots[side] = id;
                            start[side] = ribbon.Start;
                            end[side] = ribbon.End;
                            drop.Forearm = true;
                        }
                    }
                    if (!roots[side] || (!drop.Forearm && rig_.UpperDrapes[side] < 0))
                        continue;
                    if (!drop.Forearm)
                    {
                        for (size_t j = 0; j < chain.size(); ++j)
                            if (chain[j] == roots[side] && std::abs(pivots[j].x) > std::abs(end[side].x))
                                end[side] = pivots[j];
                        auto span = (end[side] - start[side]) * units;
                        if (std::abs(span.x) < 4.6f || std::abs(span.y) > .33f * std::abs(span.x) ||
                            std::abs(span.z) > .67f * std::abs(span.x))
                            continue;
                        drop.Upper = true;
                    }
                    drop.Start = start[side];
                    drop.End = end[side];
                    for (size_t j = 0; j < chain.size(); ++j)
                        if (chain[j] == roots[side])
                            hanging[j] = side;
                }
            }
            for (int i = 0; i < 2; ++i)
            {
                auto &d = tailor.Drops[i];
                d.Start = d.Start * units;
                d.End = d.End * units;
            }
        }
        auto &target = parent_;
        int anchor = role_ == "hair" ? 17 : target == "N_Neck" ? 20 : target == "N_Face" ? 19 : 18;
        Vector3 offset{0, .038f, .204f};
        bool reverse = false;
        bool upperArm = false, wristBand = false;
        const bool twinHair = role_ == "accessory" && target.starts_with("N_Hair_twin");
        Quaternion mountFrame{0, 0, 0, 1};
        if (role_ == "accessory")
        {
            bool left = target.ends_with("_L");
            const int arm = left ? Rig::RightArm : Rig::LeftArm, leg = arm + 3;
            const float side = left ? -1.f : 1.f;
            auto between = [&](int joint, float t)
            {
                anchor = joint;
                offset = (rest.at(anchor + 1) - rest.at(anchor)) * t;
            };
            if (target.starts_with("N_Wrist"))
            {
                // 腕饰沿局部 X 轴向肘部滑动。随前臂转动，手掌弯曲时保持环面垂直于前臂。
                anchor = arm + 1;
                offset = rest[anchor + 1] - rest[anchor];
                const auto axis = Unit(offset * -1.f, {-side, 0, 0});
                const auto &palm = rig_.Palms[arm == Rig::LeftArm ? 0 : 1];
                auto forward = Unit(Cross(axis, palm.Back), {0, 0, -side});
                mountFrame = LookRotation(forward, Cross(forward, axis));
                wristBand = true;
            }
            else if (target.starts_with("N_Hand") || target.starts_with("N_Middle") || target.starts_with("N_Index") ||
                     target.starts_with("N_Thumb") || target.starts_with("N_Ring") || target.starts_with("N_Little"))
            {
                anchor = arm + 2;
                offset = (rest[anchor] - rest[anchor - 1]) * (target.starts_with("N_Hand") ? .18f : .37f);
            }
            else if (target.starts_with("N_Shoulder"))
                between(arm, 0);
            else if (target.starts_with("N_Arm"))
            {
                between(arm, .45f);
                // 臂饰沿局部 X 轴朝向肩膀。让两侧的局部 Y 轴朝外，随静止姿势的上臂倾角旋转。
                // 省略这个父空间会使卡片里绕 Z 轴补偿的长飘带横穿面部。
                const auto up = rest[arm] - rest[arm + 1];
                const float tilt = std::atan2(up.y, -side * up.x) * (180.f / std::numbers::pi_v<float>);
                mountFrame = EulerRotation({0, left ? 0.f : 180.f, tilt});
                upperArm = true;
            }
            else if (target.starts_with("N_Elbow"))
                between(arm + 1, 0);
            else if (target.starts_with("N_Leg"))
                between(leg, .61f);
            else if (target.starts_with("N_Knee"))
                between(leg + 1, 0);
            else if (target.starts_with("N_Ankle") || target.starts_with("N_Foot"))
            {
                anchor = leg + 2;
                offset = target.starts_with("N_Ankle") ? Vector3{0, .12f, 0} : Vector3{0, -.25f, .42f};
            }
            else if (target.starts_with("N_Kosi") || target.starts_with("N_Waist"))
            {
                anchor = 0;
                reverse = target.ends_with("_b");
                const bool flank = left || target.ends_with("_R");
                offset = {flank ? side * 1.12f : 0, .8f, reverse ? -.63f : target.ends_with("_f") ? .67f : .14f};
            }
            else if (target.starts_with("N_Chest") || target.starts_with("N_Back") || target.starts_with("N_Tikubi"))
            {
                anchor = 2;
                reverse = target.starts_with("N_Back");
                const bool lateral = target.starts_with("N_Tikubi");
                // 胸饰的原点在锁骨附近，背饰则靠近肩胛。统一从人物自身的肩线推算，
                // 保留中段脊柱的旋转，避免低头时项链一起翻起。
                float shoulder = (rest[Rig::LeftArm].y + rest[Rig::RightArm].y) * .5f - rest[2].y;
                float height = reverse ? shoulder * .55f : target == "N_Chest" ? shoulder + .19f : shoulder * .67f;
                offset = {lateral ? side * .66f : 0, height,
                          reverse                             ? -.54f
                          : target.ends_with("_f") || lateral ? 1.06f
                                                              : .13f};
            }
            else if (target == "N_Neck")
                offset = {0, .17f, .13f};
            else if (target == "N_Head_top")
                offset = {0, 1.466f, .1f};
            else if (target == "N_Hitai")
                offset = {0, .54f, .87f};
            else if (target == "N_Mouth")
                offset = {0, -.169f, .82f};
            else if (target == "N_Nose" || target == "N_Megane")
                offset = {0, target == "N_Nose" ? .03f : .24f, .9f};
            else if (target.starts_with("N_Earring"))
                offset = rig_.Earlobes[left ? 0 : 1];
            else if (target == "N_Hair_pony")
                offset = {0, .65f, -.68f};
            else if (target.starts_with("N_Hair_pin"))
                offset = {.72f * side, .6f, .39f};
            else if (twinHair)
            {
                // 双束发根的局部 Z 轴指向头外侧，局部 X 轴沿头围朝向枕部。
                offset = {.72f * side, .908f, .115f};
                mountFrame = EulerRotation({12, 87.f * side, 0});
            }
        }
        const bool frontHair = role_ == "accessory" && (boneName(0).find("hairfront") != std::string_view::npos ||
                                                        m.Name.find("hairfront") != std::string::npos);
        // 眼镜、面罩的高度以独立头模的鼻梁为基准，发束另按发根和发梢分别贴合。
        if (role_ == "accessory" && target == "N_Head" && !frontHair)
            offset.y += .092f;
        if (role_ == "accessory" && target == "N_Head_top")
        {
            // 悬挂在头后远处的大型头饰仍跟随头部旋转。补偿独立头模从头顶到头轴的间距，
            // 靠近发根的头饰和帽子仍使用各自的贴合位置。
            auto center = AccessoryPosition({}, parameters_);
            float back = Ramp(center.z, -1.21f, -2.34f);
            offset.x -= .18f * back * center.x;
            offset.y += .187f * back;
            offset.z += .023f * back;
            // 贴近头顶中心的硬质发冠要留出发帽的厚度。按挂点整体平移，
            // 使同一件饰品的托架、内层和透明外壳保持对齐。
            if (!frontHair && boneName(0).find("hair") == std::string_view::npos && m.Name.find("hair") == std::string::npos)
            {
                float crown = Ramp(Length(center), .45f, .18f);
                offset.y += .035f * crown;
                offset.z -= .029f * crown;
            }
        }
        const float head = 1.f + .26f * Slider(body_, 9);
        const bool onBack = role_ == "accessory" && target.starts_with("N_Back");
        const bool rearWaist = role_ == "accessory" && (target == "N_Waist_b" || target == "N_Kosi_b");
        MountSpace parentSpace;
        if (onBack || rearWaist)
        {
            const auto point = onBack ? rig_.BackMount() : rig_.WaistMount();
            int joint = onBack ? rig_.Back : rig_.RearWaist;
            if (joint >= 0)
                anchor = joint;
            offset = point - rest.at(anchor);
            Vector3 origin = TransformPoint(AccessoryPosition({}, parameters_), afterMove);
            float shoulders = std::max(.5f, std::abs(rest[Rig::LeftArm].x - rest[Rig::RightArm].x));
            parentSpace = MountSpace::Torso(onBack, body_, modifiers, Product(origin, {-1, 1, -1}), shoulders);
        }
        // 配饰槽允许负缩放镜像。位置使用正向变换，法线使用逆转置，三角面绕序在最后统一修正。
        auto axis = [](float scale)
        {
            return std::copysign(std::clamp(std::abs(scale), .1f, 4.f), scale);
        };
        Vector3 scale{1, 1, 1}, translation{};
        Quaternion rotation{0, 0, 0, 1};
        if (mount)
        {
            scale = {axis(mount->Scale.x), axis(mount->Scale.y), axis(mount->Scale.z)};
            translation = mount->Position;
            if (LengthSquared(translation) > 16)
                translation = Unit(translation) * 4.f;
            rotation = EulerRotation(mount->Rotation);
        }
        if (target == "N_Megane")
        {
            // 沿面部高度下移到颈部的整件饰品，挂点也应随轮廓退回到颈轴。
            Vector3 center{}, upDirection{0, 1, 0};
            Move(center, upDirection, parameters_);
            float neck = Ramp(center.y + translation.y, -.49f, -1.12f);
            offset.z -= 1.14f * neck;
            offset.y += .052f * neck;
        }
        const bool hairCap = role_ == "accessory" && target == "N_Head" &&
                             m.Name.find("hairback") != std::string::npos;
        Vector3 accessoryRoot{};
        if (role_ == "accessory" && !m.BindPoses.empty() && boneName(0).find("hair") != std::string_view::npos)
        {
            accessoryRoot = TransformPoint({}, InverseMatrix(m.BindPoses[0]));
            // 后发可以整件作为配饰挂到头部。第一根蒙皮骨常是末梢，各子网格的顺序也不同。
            // 发根仍在原绑定位置时，所有网格共用预制件原点。已重设发根的接发继续使用局部挂点。
            if (hairCap)
                for (size_t j = 0; j < std::min(source.Bones.size(), m.BindPoses.size()); ++j)
                    if (boneName(j) == "c_J_hairB_top")
                    {
                        auto outer = IdentityMatrix();
                        auto bone = LocalToRoot(source.Bones[j].PathId, outer);
                        auto bind = TransformPoint({}, InverseMatrix(m.BindPoses[j]));
                        auto delta = TransformPoint(bind, matrix) - TransformPoint({}, bone);
                        if (LengthSquared(delta) < .001f)
                            accessoryRoot = {};
                        break;
                    }
        }
        auto data = DeformMesh(m, source.BlendWeights);
        if (suit && (tailor.Drops[0].Start.x != 0 || tailor.Drops[1].Start.x != 0))
        {
            // 网格可能沿骨链侧向偏出很远。以蒙皮覆盖的实际末端校准下垂轴，保持吊坠的横截面。
            for (int i = 0; i < m.VertexCount; ++i)
            {
                auto p = TransformPoint(data.Positions.at(i), matrix) * units;
                int side = p.x < 0 ? 1 : 0;
                auto &d = tailor.Drops[side];
                auto distance = LengthSquared(p - d.Start);
                if (d.Upper || d.Forearm || d.Paired || p.y >= d.Start.y || distance <= d.Reach)
                    continue;
                for (int j = 0; j < 4; ++j)
                {
                    float index = m.Read(13, i, j);
                    if (index >= 0 && index < hanging.size() && hanging[size_t(index)] == side &&
                        m.Read(12, i, j) > .2f)
                    {
                        d.End = p;
                        d.Reach = distance;
                        break;
                    }
                }
            }
            for (int i = 0; i < 2; ++i)
                if ((tailor.Drops[i].Upper ? rig_.UpperDrapes[i] : rig_.Sleeves[i]) >= 0)
                    tailor.HangSleeve(i);
        }
        if (headSpace)
        {
            // 整个网格共用坐标系，不能在阈值处把长发切成两半。
            headSpace = std::any_of(data.Positions.begin(), data.Positions.end(),
                                    [&](Vector3 p)
                                    {
                                        return (TransformPoint(p, matrix) * units).y > 10.f;
                                    });
        }
        // 少量配饰使用从服装拆出的带权重网格。骨名也可能出现在挂件自己的局部骨架里，
        // 只有多个绑定点都与全身坐标相符、顶点又在对应区域，才省去重复的挂点偏移。
        bool bodySpace = false;
        if (suit && role_ == "accessory" && source.Skinned &&
            (target.starts_with("N_Leg") || target == "N_Waist" || target == "N_Kosi" || target == "N_Neck" ||
             target == "N_Chest"))
        {
            int valid = 0;
            float low = FLT_MAX, high = -FLT_MAX;
            for (size_t j = 0; j < std::min(m.BindPoses.size(), source.Bones.size()); ++j)
            {
                auto name = boneName(j);
                if (!name.starts_with("cf_J_") && !name.starts_with("cm_J_"))
                    continue;
                name.remove_prefix(5);
                float height = name.starts_with("LegUp01") ? 9.84f
                               : name.starts_with("Kosi02") ? 10.34f
                               : name.starts_with("Spine01") ? 11.54f
                               : name.starts_with("Spine02") ? 12.64f
                               : name.starts_with("Spine03") ? 13.74f
                               : name.starts_with("Shoulder") ? 14.78f
                               : name.starts_with("Neck") ? 15.12f
                               : name.starts_with("Head") ? 15.94f
                                                         : 0;
                if (height == 0)
                    continue;
                auto p = TransformPoint({}, MultiplyMatrix(InverseMatrix(m.BindPoses[j]), matrix)) * units;
                if (std::abs(p.y - height) < .55f && std::abs(p.x) < 2.4f && std::abs(p.z) < 2.f)
                {
                    low = std::min(low, p.y);
                    high = std::max(high, p.y);
                    ++valid;
                }
            }
            if (valid >= 2 && high - low > .2f)
            {
                size_t nearby = 0;
                for (auto point : data.Positions)
                {
                    auto p = TransformPoint(point, matrix) * units;
                    if (p.y >= low - 3 && p.y <= high + 2 && std::abs(p.x) < 3.5f)
                        ++nearby;
                }
                bodySpace = nearby > data.Positions.size() / 2;
            }
        }
        if (suit && role_ == "clothes" && (slot_ == 5 || slot_ == 6))
        {
            // 横跨左右腿且整片都位于身前的衣片随腰部移动，不能从中线拆开绑到两条小腿。
            float lo = FLT_MAX, hi = -FLT_MAX, bottom = FLT_MAX, top = -FLT_MAX, back = FLT_MAX;
            for (auto point : data.Positions)
            {
                auto p = TransformPoint(point, matrix) * units;
                lo = std::min(lo, p.x);
                hi = std::max(hi, p.x);
                bottom = std::min(bottom, p.y);
                top = std::max(top, p.y);
                back = std::min(back, p.z);
            }
            renderer.FrontDrape = lo < -.07f && hi > .07f && back > .22f && bottom > 1.52f && top > 8.5f;
        }
        if (suit && role_ == "clothes" && slot_ <= 4 && tailor.Glove.Length <= 0)
            tailor.FindCuffs(data.Positions, matrix, units);
        // 高领有的随颈部转动，有的固定在胸甲上。汇总领缘的原始权重，
        // 避免只按高度把一整圈刚性衣片改绑到颈部。
        bool fixedCollar = false;
        if (suit && role_ == "clothes" && slot_ <= 4 && source.Skinned)
        {
            float chest = 0, total = 0, top = 0, left = 0, right = 0;
            for (int i = 0; i < m.VertexCount; ++i)
            {
                auto p = TransformPoint(data.Positions.at(i), matrix) * units;
                if (p.y < 15.32f || p.y > 16.49f || std::abs(p.x) > 1.45f || std::abs(p.z) > 1.61f)
                    continue;
                left = std::min(left, p.x);
                right = std::max(right, p.x);
                top = std::max(top, p.y);
                for (int j = 0; j < 4; ++j)
                {
                    auto w = m.Read(12, i, j), bone = m.Read(13, i, j);
                    if (!(w > 0 && w <= 1 && bone >= 0 && bone < source.Bones.size()))
                        continue;
                    total += w;
                    if (boneName(size_t(bone)).starts_with("cf_J_Spine03"))
                        chest += w;
                }
            }
            fixedCollar = top > 15.79f && left < -.6f && right > .6f && total >= 4 && chest > .81f * total;
        }
        // 只对腰部中央向下垂的骨链做前襟收束。左右分开的裙摆、绑腿保留各自宽度。
        if (suit && role_ == "clothes" && slot_ == 1)
        {
            frontChain.resize(drapeChain.size());
            for (size_t j = 0; j < std::min(frontChain.size(), m.BindPoses.size()); ++j)
            {
                if (!drapeChain[j])
                    continue;
                auto restPose = MultiplyMatrix(InverseMatrix(m.BindPoses[j]), matrix);
                auto pivot = TransformPoint({}, restPose) * units;
                frontChain[j] = std::abs(pivot.x) < .29f && pivot.z > .53f && pivot.y < 10.8f;
            }
        }
        // 只收拢独立的长裙片。围住双腿的筒裙需要保留整圈净空，连到上身的飘带沿用各自的长度。
        float panel = 0;
        bool stole = false;
        if (suit && role_ == "clothes" && slot_ == 1)
        {
            float lo = FLT_MAX, hi = -FLT_MAX, bottom = FLT_MAX, top = -FLT_MAX;
            float front = -FLT_MAX, back = FLT_MAX;
            for (auto point : data.Positions)
            {
                const auto p = TransformPoint(point, matrix) * units;
                bottom = std::min(bottom, p.y);
                top = std::max(top, p.y);
                lo = std::min(lo, p.x);
                hi = std::max(hi, p.x);
                if (p.y < 3.38f)
                {
                    front = std::max(front, p.z);
                    back = std::min(back, p.z);
                }
            }
            if (front > back)
                panel = Ramp(front - back, 6.f, 4.91f) * std::max(Ramp(top, 13.8f, 12.f), Ramp(hi - lo, 8.f, 10.f));
            stole = top > 15.15f && bottom > 3.38f && bottom < 8.63f && lo < -.67f && hi > .67f;
        }
        std::vector<ClothAdjustment> adjustments;
        if (suit && role_ == "clothes" && slot_ <= 6 && source.Skinned && !modifiers.empty())
        {
            std::map<std::string_view, Vector3> scales;
            for (const auto &change : modifiers)
            {
                std::string_view name = change.Name;
                if (!(name.starts_with("cf_J_") || name.starts_with("cm_J_")))
                    continue;
                auto joint = name.substr(5);
                // 体表适配已经处理胸围和胯宽，此处只转移腰背、肩颈辅助骨的局部缩放。
                if (joint == "Spine01_s" || joint == "Spine02_s" || joint == "Neck_s" ||
                    joint.starts_with("Shoulder02_s_"))
                    scales[name] = change.Scale;
            }
            auto count = std::min(source.Bones.size(), m.BindPoses.size());
            for (size_t j = 0; j < count; ++j)
            {
                auto it = scales.find(boneName(j));
                if (it == scales.end())
                    continue;
                if (adjustments.empty())
                    adjustments.resize(count);
                auto pose = MultiplyMatrix(InverseMatrix(m.BindPoses[j]), matrix);
                adjustments[j].Bind(pose, units, it->second);
            }
        }
        HairDrape hairDrape;
        if (role_ == "hair")
        {
            hairDrape.Pull = hairPull_;
            for (const auto &change : modifiers)
                if (change.Name == "N_hair_Root" && std::isfinite(change.Position.y) &&
                    std::isfinite(change.Position.z))
                    hairDrape.Clearance = Ramp(-change.Position.y, .036f, .11f) * Ramp(change.Position.z, .04f, .17f);
        }
        auto hairTransforms = HairTransforms(source);
        if (hairPivots && role_ == "hair" && source.Skinned)
        {
            // 绑定点与顶点共用根变换、发束控制器和缩放。无效绑定只让该骨链回退，保留可见发片。
            hairPivots->assign(std::min(m.BindPoses.size(), source.Bones.size()), Vector3{0, 100, 0});
            for (size_t j = 0; j < hairPivots->size(); ++j)
            {
                if (source.Bones[j].FileId)
                    continue;
                Matrix4x4 inverse;
                try
                {
                    inverse = InverseMatrix(m.BindPoses[j]);
                }
                catch (const std::runtime_error &)
                {
                    continue;
                }
                auto p = TransformPoint({}, MultiplyMatrix(inverse, matrix)) * units;
                if (j < hairTransforms.size())
                    p = TransformPoint(p, hairTransforms[j]);
                if (headSpace)
                    p -= Vector3{0, 15.935f, -.23f};
                if (mount)
                    p = Rotate(rotation, Product(p, scale)) + translation;
                auto shape = Product(p, {.925f, .93f, .96f}) + Vector3{0, -.092f, .03f};
                if (LengthSquared(shape) <= 24.f * 24.f)
                    (*hairPivots)[j] = rest[Rig::Head] + (shape + hairDrape.Offset(shape)) * head;
            }
        }
        std::vector<Vertex> vertices(m.VertexCount);
        for (int i = 0; i < m.VertexCount; ++i)
        {
            auto &v = vertices[i];
            auto p = TransformPoint(data.Positions.at(i), matrix) * units;
            v.Normal = Unit(TransformVector(data.Normals.at(i), matrix), {0, 1, 0});
            v.UV = {m.Read(4, i, 0), m.Read(4, i, 1)};
            if (!adjustments.empty())
            {
                Vector3 dp{}, dn{};
                for (int k = 0; k < 4; ++k)
                {
                    float w = m.Read(12, i, k), index = m.Read(13, i, k);
                    if (w > 0 && w <= 1 && index >= 0 && index < float(adjustments.size()) && index == std::floor(index))
                        adjustments[size_t(index)].Apply(p, v.Normal, w, dp, dn);
                }
                p += dp;
                v.Normal = Unit(v.Normal + dn, v.Normal);
            }
            if (!hairTransforms.empty())
            {
                Vector3 dp{}, dn{};
                for (int k = 0; k < 4; ++k)
                {
                    float w = m.Read(12, i, k), index = m.Read(13, i, k);
                    if (!(w > 0 && w <= 1 && index >= 0 && index < hairTransforms.size()))
                        continue;
                    auto &transform = hairTransforms[size_t(index)];
                    dp += (TransformPoint(p, transform) - p) * w;
                    dn += (TransformVector(v.Normal, transform) - v.Normal) * w;
                }
                p += dp;
                v.Normal = Unit(v.Normal + dn, v.Normal);
            }
            v.Position = p;
            if (role_ == "hair" || (role_ == "accessory" && !bodySpace))
            {
                // 有的发型以头骨为原点，有的保留了整个人形的参考姿势。
                if (headSpace)
                    p = p - Vector3{0, 15.935f, -.23f};
                if (role_ == "accessory")
                    p = p - accessoryRoot;
                auto mountPoint = [&]
                {
                    if (!mount)
                        return;
                    p = Rotate(rotation, Product(p, scale)) + translation;
                    v.Normal = Rotate(rotation, Product(v.Normal, {1.f / scale.x, 1.f / scale.y, 1.f / scale.z}));
                };
                if (role_ != "accessory")
                    mountPoint();
                if (role_ == "accessory")
                {
                    Move(p, v.Normal, parameters_);
                    p = TransformPoint(p, afterMove);
                    v.Normal = TransformVector(v.Normal, afterMove);
                    // ca_slot 位于两级 N_move 之外。镜像必须同时作用到模型和卡里写入的局部位移。
                    mountPoint();
                    if (upperArm || wristBand || twinHair)
                    {
                        p = Rotate(mountFrame, p);
                        v.Normal = Rotate(mountFrame, v.Normal);
                    }
                    if (reverse)
                    {
                        p = Product(p, {-1, 1, -1});
                        v.Normal = Product(v.Normal, {-1, 1, -1});
                    }
                    if (onBack || rearWaist)
                        parentSpace.Apply(p, v.Normal);
                }
                if (role_ == "hair")
                {
                    auto shape = Product(p, {.925f, .93f, .96f});
                    shape += Vector3{0, -.092f, .03f};
                    hairDrape.Apply(shape, v.Normal);
                    v.Position = rest[4] + shape * head;
                }
                else if (anchor == 18 || anchor == 19)
                    v.Position = rest[4] + (Product(p, {.95f, .99f, 1.02f}) + offset) * head;
                else
                    v.Position = rest.at(anchor) + p + offset;
                // 在头部空间让刘海顺额头下垂，额前的配件留出净空，侧面的长发保持原长。
                if (role_ == "hair" || target == "N_Head" || target == "N_Head_top")
                {
                    auto q = (v.Position - rest[4]) * (1 / head);
                    float fringe = Ramp(q.z, .62f, .92f) * Ramp(std::abs(q.x), .64f, .21f) *
                                   Ramp(std::abs(q.y - .29f), .48f, .17f);
                    v.Position.y += head * fringe * (role_ == "hair" ? .009f : .059f);
                    if (hairCap)
                    {
                        // 作为配饰装入的后发内衬靠近头皮，额前位置留给实际的前发。
                        v.Position.z -= .154f * head * Ramp(q.z, .15f, .74f) * Ramp(q.y, -.25f, .42f);
                    }
                    // 发饰中的刘海常以头顶为原点。只抬起眼前一小片，保留下颌两侧的长发和真正的眼镜。
                    if (frontHair)
                    {
                        // 侧发沿耳前的弧度向外撇，超过颧骨以后逐渐恢复原本的长度。
                        float side = Ramp(std::abs(q.x), .32f, .61f) * Ramp(q.z, .23f, .65f) *
                                     Ramp(q.y, -.54f, .13f) * Ramp(q.y, .90f, .42f);
                        v.Position.x += std::copysign(.061f * head * side, q.x);
                        v.Position.y += .069f * head * side;
                        // 发根埋入前发内侧，消除附加发束与分缝之间的断层，不改变两鬓的长度。
                        float root = Ramp(q.y, .46f, .90f) * Ramp(q.z, .26f, .63f);
                        v.Position.y += head * root * .135f;
                        v.Position.z -= head * root * .086f;
                        float central = Ramp(std::abs(q.x), .65f, .38f) * Ramp(q.z, .48f, .83f);
                        float falloff = Ramp(q.y, -.37f, .03f) * Ramp(q.y, .9f, .35f);
                        float lift = .448f - .069f * std::abs(q.x) + .031f * std::sin(8.f * q.x);
                        v.Position.y += head * central * falloff * std::clamp(.76f * (lift - q.y), .0f, .30f);
                    }
                }
                v.Attach(anchor);
            }
            else if (suit)
            {
                float arm = 0.f, forearm = 0.f, drop = 0.f, skirt = 0.f, bodice = 0.f, legWeight = 0.f;
                float drapeWeight = 0.f, placket = 0.f, sash = 0.f;
                int side = p.x < 0 ? 1 : 0;
                if (feet[side].Active && p.y < 2.4f)
                {
                    feet[side].Apply(v, m, i);
                    p = v.Position;
                }
                for (int j = 0; j < 4; ++j)
                {
                    float weight = m.Read(12, i, j);
                    float index = m.Read(13, i, j);
                    if (weight <= 0 || !std::isfinite(weight) || !std::isfinite(index) || index < 0 ||
                        index >= source.Bones.size())
                        continue;
                    auto bone = boneName(size_t(index));
                    if (bone.starts_with("cf_J_Mune"))
                        bodice += weight;
                    if (bone.starts_with("cf_J_sk_00_") || bone.starts_with("cm_J_sk_00_"))
                        sash += weight;
                    if (bone.find("_Legsk_") != std::string_view::npos)
                        skirt += weight;
                    else if (bone.find("_LegUp") != std::string_view::npos ||
                             bone.find("_LegLow") != std::string_view::npos ||
                             bone.find("_LegKnee") != std::string_view::npos)
                        legWeight += weight;
                    if (hanging[size_t(index)] == side)
                        drop += weight;
                    if (!drapeChain.empty() && drapeChain[size_t(index)])
                        drapeWeight += weight;
                    if (!frontChain.empty() && frontChain[size_t(index)])
                        placket += weight;
                    if (bone.find("_ArmLow") != std::string_view::npos)
                        forearm += weight;
                    if (bone.find("_Arm") != std::string_view::npos || bone.find("_Hand") != std::string_view::npos)
                        arm += weight;
                }
                if (p.y > 11.f && std::abs(p.x) > 2.6f)
                    arm = std::max(arm, Ramp(std::abs(p.x), 2.6f, 3.4f) * (1 - drapeWeight));
                auto originalNormal = v.Normal;
                if (tailor.Drops[side].Scale > 0 && !tailor.Drops[side].Upper &&
                    !tailor.Drops[side].Forearm && !tailor.Drops[side].Paired && slot_ == 4)
                {
                    // 带垂袖的外翻袖口在 T 姿势中向上张开。手臂放下时，布料绕前臂向后下方折回。
                    float loose = Ramp(std::abs(p.x), 3.13f, 3.91f) * Ramp(p.y - tailor.Elbow.y, .15f, .98f);
                    if (loose > 0)
                    {
                        auto fold = AngleAxisDegrees(-59.f * loose, {1, 0, 0});
                        auto hinge = Vector3{p.x, tailor.Elbow.y + .10f, tailor.Elbow.z};
                        v.Position = hinge + Rotate(fold, p - hinge);
                        v.Position.x += std::copysign(.32f * loose, p.x);
                        v.Position.y -= .15f * loose;
                        v.Normal = Rotate(fold, v.Normal);
                    }
                }
                int layer = bodySpace ? (target.starts_with("N_Leg") ? 6 : 0) : renderer.FrontDrape ? 1 : slot_;
                tailor.Fit(v, std::clamp(arm, 0.f, 1.f), forearm, bodice, legWeight, layer);
                if (arm > .5f)
                    tailor.Fingers(v, m, i, p, originalNormal, units);
                if (stole)
                {
                    // 从肩颈垂到膝上的双层披巾挂在身前，里布与发光印花保持同一长度。
                    auto &q = v.Position;
                    q.y -= .91f * Ramp(q.z, .76f, 1.59f) * std::clamp((12.28f - q.y) / 6.f, 0.f, 1.f);
                }
                if (fixedCollar && p.y > 14.90f && arm < .001f && drapeWeight < .001f)
                {
                    auto &q = v.Position;
                    float collar = Ramp(p.y, 14.90f, 15.88f) * Ramp(std::abs(p.x), 1.68f, .97f) *
                                   Ramp(std::abs(p.z), 1.6f, 1.03f);
                    q.y -= (.162f + .045f * Ramp(p.z, -.67f, .19f)) * collar;
                    q.x *= 1 - .063f * collar;
                    q.z -= .041f * collar;
                    // 只减小原有的颈部权重。衣领外侧与肩带沿用前面的绑定。
                    if (collar > 0 && v.Indices[0] == 2 && v.Indices[1] == 3)
                        Blend(v, 2, 3, v.Weights[1] * (1 - Ramp(collar, .02f, .55f)));
                }
                if (slot_ == 0 && drapeWeight > .001f)
                {
                    // 肩后的布条向下垂落，不随 T 姿势中的前臂翻转。连续转动保留布条的长度和法线。
                    float sign = side ? -1.f : 1.f;
                    Vector3 start{sign * 1.12f, tailor.Arm.y - .22f, tailor.Arm.z - .76f};
                    auto fold = FromTo({sign * .65f, -.72f, -.42f}, {sign * .15f, -1.f, .025f});
                    float w = std::clamp(drapeWeight, 0.f, 1.f) * Ramp(start.y - p.y, -.08f, 1.55f);
                    auto q = tailor.Torso(start, 0) + Rotate(fold, p - start) * .94f;
                    v.Position = Mix(v.Position, q, w);
                    v.Normal = Mix(v.Normal, Rotate(fold, originalNormal), w);
                    if (w > .5f)
                        v.Attach(2);
                }
                if (bodySpace)
                {
                    // 位移、缩放仍以挂点为中心，保留原有蒙皮，不把两条腿的饰品都固定在单侧。
                    auto pivot = rest.at(anchor) + offset;
                    auto relative = v.Position - pivot;
                    Move(relative, v.Normal, parameters_);
                    v.Position = pivot + Rotate(rotation, Product(relative, scale)) + translation;
                    v.Normal = Rotate(rotation, Product(v.Normal, {1.f / scale.x, 1.f / scale.y, 1.f / scale.z}));
                }
                if (feet[side].Active && p.y < 1.62f)
                {
                    // 以足弓为基准保留鞋底厚度和鞋跟长度，向上平滑过渡到腿长映射。
                    float weight = Ramp(p.y, 1.62f, .31f);
                    v.Position.y = std::lerp(v.Position.y, p.y, weight);
                    v.Position.z = std::lerp(v.Position.z, p.z + .54f, weight);
                }
                if (sash > .001f && role_ == "clothes" && slot_ == 0 && p.z > .35f)
                {
                    // 连衣裙前方的双飘带由裙骨的中线链悬挂，尾端保留两片之间的空隙。
                    float w = std::min(1.f, sash) * Ramp(p.y, 10.9f, 9.53f) * Ramp(p.z, .35f, .81f);
                    auto &q = v.Position;
                    float distance = std::max(0.f, rest[0].y - q.y);
                    q.x *= 1 - .16f * w;
                    q.y += .064f * distance * w;
                    q.z += w * (.18f + .086f * distance);
                    if (w > .001f)
                    {
                        std::array<float, Rig::Joints> weights{};
                        weights[0] = w;
                        for (int j = 0; j < 4; ++j)
                        {
                            weights.at(size_t(v.Indices[j])) += (1 - w) * v.Weights[j];
                            v.Weights[j] = 0;
                        }
                        Rig::SetWeights(v, weights);
                    }
                }
                else if (renderer.FrontDrape)
                    Blend(v, 0, 1, Ramp(p.y, 10.1f, 11.94f));
                else if (role_ == "clothes" && slot_ == 1 && (skirt > .001f || drapeWeight > .001f))
                {
                    // 长裙的裙骨与膝、踝是不同的链。后摆跟随骨盆，只有贴腿区域继续随腿运动。
                    // 保留腰到裙边的长度，把参考姿态中向后展开的布料沿重力方向垂下。
                    auto &q = v.Position;
                    float fall = std::max(0.f, rest[0].y - q.y);
                    float hangingWeight = std::clamp(drapeWeight, 0.f, 1.f) * Ramp(fall, 0.f, 1.46f);
                    float drape = std::min(1.f, hangingWeight + std::clamp(skirt, 0.f, 1.f) * Ramp(fall, .25f, 2.12f));
                    if (placket > 0)
                    {
                        // 前襟从腰带平滑过渡到悬空状态，下面的布料脱离双腿张角，沿腰前的斜线下垂。
                        float t = std::max(0.f, fall - .25f);
                        float pull = std::min(1.f, placket) * Ramp(t, .2f, 1.46f) * Ramp(q.z, .69f, 1.37f);
                        q.x += pull * (.079f * t + .06f * std::sin(.61f * t) - (.22f + .012f * t) * q.x);
                        q.y += pull * (.034f * t + .05f * Ramp(q.y, 7.35f, 0.f));
                        q.z += pull * (.13f + .044f * t);
                    }
                    float behind = std::max(0.f, -.72f - q.z);
                    float depth = behind * (1 - (.19f + .10f * Ramp(behind, 1.f, 3.5f)) * drape);
                    float length = std::sqrt(std::max(0.f, fall * fall + behind * behind - depth * depth));
                    q.y = std::max(q.y - .75f * (length - fall), std::min(.18f, q.y));
                    q.z += behind - depth;
                    // 及踝的裙幅随重力往内收，向后张开的长拖尾保留展开幅度。
                    float gather = Ramp(fall, 1.44f, 6.97f) * Ramp(behind, 3.18f, 1.7f);
                    q.x *= 1 - (drape - hangingWeight) * (.082f + .078f * Ramp(behind, .82f, 3.3f) + .073f * gather * panel);
                    if (drape > 0)
                    {
                        std::array<float, Rig::Joints> weights{};
                        weights[0] = drape;
                        for (int j = 0; j < 4; ++j)
                        {
                            weights.at(size_t(v.Indices[j])) += (1 - drape) * v.Weights[j];
                            v.Weights[j] = 0;
                        }
                        Rig::SetWeights(v, weights);
                    }
                }
                const auto &d = tailor.Drops[side];
                if (drop > .001f && d.Scale > 0)
                {
                    float w = std::clamp(drop, 0.f, 1.f);
                    v.Position = Mix(v.Position, d.Pivot + Rotate(d.Align, p - d.Start) * d.Scale, w);
                    v.Normal = Mix(v.Normal, Rotate(d.Align, originalNormal), w);
                    int shoulder = side ? Rig::RightArm : Rig::LeftArm;
                    if (d.Upper)
                        Blend(v, shoulder, rig_.UpperDrapes[side], w);
                    else
                        Blend(v, shoulder + 1, rig_.Sleeves[side], w);
                }
            }
            else
            {
                // 没有外部骨架的工作台模型本身就在独立坐标系中。
                int nearest = 0;
                for (int j = 1; j < Rig::Joints; ++j)
                    if (LengthSquared(p - rest[j]) < LengthSquared(p - rest[nearest]))
                        nearest = j;
                v.Attach(nearest);
            }
            if (suit && role_ == "clothes" && slot_ <= 4)
                ShapeNeckline(v, rest[Rig::Head]);
            if (!std::isfinite(LengthSquared(v.Position)) || LengthSquared(v.Position) > 40 * 40 ||
                !std::isfinite(LengthSquared(v.Normal)) || !std::isfinite(v.UV.x) || !std::isfinite(v.UV.y))
                throw std::runtime_error("服饰顶点超出有效范围");
            v.Normal = Unit(v.Normal, {0, 1, 0});
            auto t = Unit(Cross({0, 1, 0}, v.Normal), {1, 0, 0});
            v.Tangent = {t.x, t.y, t.z, 1};
        }
        if (upperArm && !suit && m.BindPoses.size() == 1)
        {
            ArmDrape drape(rig_, anchor);
            float rear = 0, high = 0, low = 0;
            for (auto &v : vertices)
            {
                auto p = drape.Local(v.Position);
                rear = std::max(rear, -p.z);
                high = std::max(high, p.y);
                low = std::min(low, p.y);
            }
            if (rear > 3.6f && high > 1.8f && low > -2.2f)
                for (auto &v : vertices)
                    drape.Shape(v, 0, 0, 1);
        }
        if (role_ == "accessory" && !suit && (twinHair || target.starts_with("N_Earring")))
            FitHeadMount(vertices, target, rest[Rig::Head], head, offset);
        if (role_ == "accessory" && (target == "N_Head_top" || target == "N_Head") && !suit && !frontHair && !bodySpace &&
            boneName(0).find("hair") == std::string_view::npos && m.Name.find("hair") == std::string::npos)
            renderer.Brim = FitBrim(vertices, rest[Rig::Head], head, target == "N_Head");
        if (upperArm && !suit && m.BindPoses.size() >= 5)
        {
            // 长飘带通常由单条骨链贯穿。用绑定位姿确定末端方向，绕固定在臂侧的根节点下垂。
            // 在臂饰自身空间中处理，这样即使抬起手臂也不会拉长飘带或撕裂贴图。
            Vector3 end{};
            float nearest = FLT_MAX, reach = 0;
            size_t first = 0;
            for (size_t i = 0; i < m.BindPoses.size(); ++i)
            {
                auto &bind = m.BindPoses[i];
                auto q = TransformPoint(TransformPoint({}, InverseMatrix(bind)), matrix);
                float d = LengthSquared(q);
                if (d < nearest)
                {
                    nearest = d;
                    first = i;
                }
                if (d > reach)
                {
                    reach = d;
                    end = q;
                }
            }
            if (nearest < .1f && reach > 25.f && reach < 324.f)
            {
                auto localPoint = [&](Vector3 point)
                {
                    auto p = TransformPoint(AccessoryPosition(point, parameters_), afterMove);
                    if (mount)
                        p = Rotate(rotation, Product(p, scale)) + translation;
                    return Rotate(mountFrame, p);
                };
                auto start = localPoint({});
                auto actual = localPoint(end) - start;
                float side = target.ends_with("_L") ? -1.f : 1.f;
                float trailing = Ramp(std::abs(end.z), 2.f, 8.f);
                auto along = Unit(rest.at(anchor + 1) - rest.at(anchor), {0, -1, 0});
                float crossBody = Ramp(std::abs(end.x), 2.f, 7.f);
                float spread = -.087f - .035f * trailing - .153f * crossBody;
                auto desired = along + Vector3{side * spread, 0, -.152f - .23f * trailing};
                auto correction = FromTo(actual, desired);
                auto pivot = rest.at(anchor) + offset + start;
                ArmDrape drape(rig_, anchor);
                float length = std::sqrt(reach);
                float mantle = crossBody * trailing * Ramp(length, 8.4f, 10.7f);
                float train = (1 - crossBody) * trailing * Ramp(length, 10.8f, 14.1f);
                renderer.Mantle = mantle > .45f;
                for (size_t i = 0; i < vertices.size(); ++i)
                {
                    auto &v = vertices[i];
                    float fixed = 0;
                    if (train > 0)
                        for (int k = 0; k < 4; ++k)
                            if (m.Read(13, int(i), k) == float(first))
                                fixed += m.Read(12, int(i), k);
                    fixed = Ramp(fixed, .21f, .98f) * train;
                    auto relative = v.Position - pivot;
                    float fall = Ramp(Length(relative), 2.f, 8.f);
                    v.Position = Mix(pivot + Rotate(correction, relative) * (1 - .034f * fall), v.Position, fixed);
                    v.Normal = Unit(Mix(Rotate(correction, v.Normal), v.Normal, fixed), v.Normal);
                    if (train > 0 || mantle > 0)
                        drape.Shape(v, train * (1 - fixed), mantle, fixed);
                    auto tangent = Rotate(correction, Vector3{v.Tangent.x, v.Tangent.y, v.Tangent.z});
                    v.Tangent = {tangent.x, tangent.y, tangent.z, 1};
                }
            }
        }
        if (role_ == "accessory" && target.starts_with("N_Shoulder") && !suit)
            HangMantle(vertices, rig_, anchor, m.BindPoses.size() >= 3);
        bool waistTrail = false;
        if (role_ == "accessory" && target == "N_Waist" && !suit && m.BindPoses.size() >= 5)
        {
            // 腰后长缎带的挂点在腰封外侧。用整条骨链识别，短腰包和前方吊坠不参与。
            Vector3 end{};
            for (const auto &bind : m.BindPoses)
            {
                auto q = TransformPoint(TransformPoint({}, InverseMatrix(bind)), matrix);
                if (q.y < end.y)
                    end = q;
            }
            float drop = Ramp(-end.y, 5.f, 8.f) * Ramp(-end.z, .3f, 1.3f);
            waistTrail = drop > 0;
            if (waistTrail)
                for (auto &v : vertices)
                {
                    float fall = Ramp(rest[0].y - v.Position.y, .0f, 7.5f);
                    v.Position.y += drop * (1.32f + 1.16f * fall);
                    v.Position.z -= drop * (.32f + .24f * fall);
                }
        }
        if (role_ == "accessory" && (onBack || target == "N_Chest") && !suit)
        {
            // 穿过膝线的长披风在静止时向下收拢，根部保留原有挂点。仅处理躯干后方，
            // 高于肩线的装饰和身前的链坠不参与。前挂点的披风还需适配人物躯干的实际长度。
            auto pivot = rest.at(anchor) + offset;
            float torso = std::clamp((rest[Rig::LeftArm].y - rest[0].y) / 5.53f, .81f, 1.f);
            renderer.Mantle = onBack && m.BindPoses.size() >= 5 &&
                              std::any_of(vertices.begin(), vertices.end(), [&](const auto &v) {
                                  auto q = v.Position - pivot;
                                  return q.y < -8.f && q.z < -4.35f;
                              });
            // 一对平行的长披片在肩部共用挂点，末端沿两条独立的骨链下垂。
            // 识别依据是绑定空间的两条竖线，排除整幅披风、平铺的裙带和只有一个挂点的装饰。
            bool tails = false;
            if (!onBack && m.BindPoses.size() >= 9)
            {
                std::array<int, 2> links{};
                float low = 0, high = 0;
                for (auto &pose : m.BindPoses)
                {
                    auto p = TransformPoint({}, InverseMatrix(pose)) * units;
                    low = std::min(low, p.y);
                    high = std::max(high, p.y);
                    if (p.y < -1.f && std::abs(p.x) > 1.12f && std::abs(p.x) < 3.8f && std::abs(p.z) < .36f)
                        ++links[p.x < 0];
                }
                tails = low < -8.f && high < 1.f && links[0] >= 4 && links[1] >= 4;
            }
            // 反向制作的披风由外层节点翻转到背部，多层网格共用这组轴与披挂点。
            bool reverseCape = onBack && !renderer.Mantle && m.BindPoses.size() > 4 &&
                               TransformVector({0, 0, 1}, afterMove).z < -.75f;
            for (auto &v : vertices)
            {
                auto q = v.Position - pivot;
                float trail = Ramp(-q.z, 1.3f, 4.2f) * Ramp(-q.y, 3.2f, 9.2f);
                float depth = -q.y;
                if (tails && depth > 0 && q.z < 0)
                {
                    // 倾斜的绑点和后摆之间逐渐收拢，前后方向在腰线保留一段间隙。
                    float hang = Ramp(depth, .61f, 3.4f) * Ramp(-q.z, .27f, 1.76f);
                    float low = Ramp(depth, 4.9f, 11.8f);
                    float bow = hang * Ramp(depth, 10.8f, 5.2f);
                    float width = 1 - hang * (.261f - .043f * low);
                    float ratio = std::lerp(1.f, torso * .963f, hang);
                    auto turn = AngleAxisDegrees(-9.6f * hang - 1.36f * bow, {1, 0, 0});
                    q = Rotate(turn, Product(q, {width / ratio, 1, 1})) * ratio;
                    q.y += (.035f * low - .21f * bow) * hang;
                    q.z += .06f * low * hang;
                    v.Position = pivot + q;
                    v.Normal = Unit(Rotate(turn, Product(v.Normal, {ratio / width, 1, 1})));
                    auto t = Unit(Rotate(turn, Vector3{v.Tangent.x * width / ratio, v.Tangent.y, v.Tangent.z}));
                    v.Tangent = {t.x, t.y, t.z, 1};
                    continue;
                }
                float drape = reverseCape ? Ramp(depth, -.26f, 2.5f) : 0;
                if (trail <= 0 && drape <= 0)
                    continue;
                auto turn = AngleAxisDegrees((onBack ? -2.8f : -7.7f) * trail + 1.24f * drape, {1, 0, 0});
                float width = (1 - (onBack ? .071f : .26f) * trail) * (1 + .086f * drape);
                q.x *= width;
                v.Position = pivot + Rotate(turn, q) * (onBack ? 1 + .022f * trail : std::lerp(1.f, torso, trail));
                auto &p = v.Position;
                if (renderer.Mantle)
                {
                    // 肩部固定，膝下收窄。中段落回脊柱，下摆卷起并向后展开。
                    float low = Ramp(depth, .7f, 10.6f);
                    float arch = Ramp(depth, 1.44f, 6.2f) * Ramp(depth, 10.88f, 7.18f);
                    float fold = Ramp(depth, 6.f, 10.4f);
                    float widen = 1 + .046f * low + .023f * arch;
                    p.x = (p.x - pivot.x) * widen + pivot.x - .076f * low;
                    p.y += .16f * low - .084f * arch + .21f * fold;
                    p.z += .119f * low - .057f * arch - .47f * fold;
                    width *= widen;
                }
                else if (reverseCape)
                {
                    float arch = Ramp(depth, 1.3f, 5.7f) * Ramp(depth, 10.3f, 6.7f);
                    p.z += .124f * arch - .111f * Ramp(depth, 1.7f, 9.7f);
                    p.y -= .064f * drape;
                }
                v.Normal = Unit(Rotate(turn, Product(v.Normal, {1 / width, 1, 1})));
                auto tangent = Unit(Rotate(turn, Vector3{v.Tangent.x * width, v.Tangent.y, v.Tangent.z}));
                v.Tangent = {tangent.x, tangent.y, tangent.z, 1};
            }
        }
        if (role_ == "accessory" && target == "N_Chest" && !suit && !vertices.empty())
        {
            // 长项链/挂绳围绕颈根收拢，只调整窄小且完全位于上身区域的网格。
            float low = FLT_MAX, high = -FLT_MAX, span = 0.f, front = -FLT_MAX;
            for (auto &v : vertices)
            {
                low = std::min(low, v.Position.y);
                high = std::max(high, v.Position.y);
                span = std::max(span, std::abs(v.Position.x));
                front = std::max(front, v.Position.z);
            }
            float neck = rest[Rig::LeftArm].y;
            if (span < .94f && low > neck - 3.f && low < neck - 1.64f && high > neck && front > 1.48f)
                for (auto &v : vertices)
                {
                    float fall = Ramp(neck - v.Position.y, -.06f, 1.97f);
                    v.Position.y += (neck - 1.59f - low) * fall;
                    v.Position.z -= std::max(.0f, front - 1.89f) * fall;
                }
        }
        if (frontHair && (target == "N_Head" || target == "N_Head_top"))
        {
            // 短发束绕额角向下弯。若整个发片都在耳朵上方而自由端伸出发帽，
            // 沿原本的发束方向转向头侧，发根、长鬓发和额前的发束不参与这次变形。
            float lowest = FLT_MAX, widest = 0.f;
            for (const auto &v : vertices)
            {
                auto q = (v.Position - rest[Rig::Head]) / head;
                lowest = std::min(lowest, q.y);
                widest = std::max(widest, std::abs(q.x));
            }
            float fold = Ramp(lowest, .24f, .47f) * Ramp(widest, .93f, 1.14f);
            if (fold > 0)
                for (auto &v : vertices)
                {
                    auto q = (v.Position - rest[Rig::Head]) / head;
                    float x = std::abs(q.x);
                    float bend = Ramp(x, .22f, 1.1f);
                    float inset = Ramp(x, .64f, 1.2f) + .21f * bend;
                    float fall = .405f * bend * (.47f + 1.07f * Ramp(q.y, .39f, 1.05f));
                    v.Position.x -= std::copysign(.262f * head * fold * inset, q.x);
                    v.Position.y -= head * fold * fall;
                    float tilt = -std::copysign(39.f * fold * bend, q.x);
                    v.Normal = Rotate(EulerRotation({0, 0, tilt}), v.Normal);
                }
            // 附加鬓发的根部可能已由人物卡旋转到耳侧。下垂部分顺着太阳穴收拢，
            // 不影响额前的刘海、远离脸部的长发和独立头饰。
            for (auto &v : vertices)
            {
                auto q = (v.Position - rest[4]) * (1 / head);
                float outside = std::abs(q.x) - .69f;
                if (outside <= 0)
                    continue;
                float weight = Ramp(q.y, 1.38f, .79f) * Ramp(q.y, -1.16f, -.52f) *
                               Ramp(q.z, -.15f, .24f) * Ramp(q.z, 1.11f, .75f);
                float shift = weight * outside * outside / (.27f + outside);
                v.Position.x -= head * std::copysign(shift, q.x);
                v.Position.z -= head * shift * .23f;
            }
            // 多个长发片叠加时，按整束下端的重心决定分缝方向，避免逐点翻向造成裂口。
            // 短刘海和头顶发根保持原位。细中缝顺着鼻梁落下，两侧发梢向太阳穴弯曲。
            float sum = 0, weight = 0;
            for (const auto &v : vertices)
            {
                auto q = (v.Position - rest[4]) * (1 / head);
                float t = Ramp(q.y, .24f, -.02f) * Ramp(q.z, .47f, .68f);
                sum += q.x * t;
                weight += t;
            }
            if (weight > .01f * vertices.size())
            {
                float mid = sum / weight;
                float side = std::copysign(1.f, mid);
                auto base = AccessoryPosition({}, parameters_);
                // 附加的短侧发如果已在卡片里被压得很扁，发根需随分缝向上弯，不能在额头留下平切面。
                bool pressed = Length(AccessoryPosition({0, 0, 1}, parameters_) - base) < .41f &&
                               std::abs(mid) > .44f && base.y > .56f && base.z > .63f;
                for (auto &v : vertices)
                {
                    auto q = (v.Position - rest[4]) * (1 / head);
                    if (pressed)
                    {
                        float root = Ramp(q.y, .17f, .70f);
                        v.Position.y += .136f * head * root * Ramp(std::abs(q.x), .62f, .12f);
                        v.Position.z -= .103f * head * (.42f + .58f * root);
                        v.Position.x += .018f * side * head * root;
                    }
                    float influence = Ramp(q.y, .85f, .33f) * Ramp(q.z, .40f, .73f);
                    if (std::abs(mid) < .093f)
                    {
                        v.Position.x -= head * influence * (.093f * Ramp(q.y, .48f, -.18f) + .58f * mid + .10f * q.x);
                        v.Position.y += head * influence * .165f * Ramp(q.y, .37f, -.29f);
                    }
                    else
                    {
                        float sweep = .50f + .07f * Ramp(q.y, -.37f, .32f);
                        float shift = std::clamp(sweep - side * q.x, .0f, .61f);
                        v.Position.x += side * head * influence * shift * .92f;
                        v.Position.z -= head * influence * shift * .22f;
                    }
                }
            }
        }
        if (role_ == "accessory" && target == "N_Head" && !frontHair && !vertices.empty())
        {
            // 成对的长头饰若以双耳中点为原点，直接套在独立颈骨上会穿过脸颊。
            // 仅移动中线完全留空、两端伸出头顶的整件，保留头箍、面罩和单侧发饰的位置。
            float low = FLT_MAX, high = -FLT_MAX, gap = FLT_MAX, left = FLT_MAX, right = -FLT_MAX;
            for (const auto &v : vertices)
            {
                auto q = (v.Position - rest[4]) * (1 / head);
                low = std::min(low, q.y);
                high = std::max(high, q.y);
                gap = std::min(gap, std::abs(q.x));
                left = std::min(left, q.x);
                right = std::max(right, q.x);
            }
            // 以头为共同挂点的整对耳环。分别绕耳垂旋转，单侧耳饰、头箍和面罩保持原挂点。
            if (gap > .35f && left < -.49f && right > .49f && std::max(-left, right) < .89f && low < -.31f &&
                high > -.22f && high < .17f && !bodySpace)
            {
                auto tilt = EulerRotation({4.f, 5.1f, -2.f});
                for (auto &v : vertices)
                {
                    float side = v.Position.x > rest[Rig::Head].x ? 1.f : -1.f;
                    auto pivot = rest[Rig::Head] + Vector3{.55f * side, -.12f, .16f} * head;
                    auto rotate = [&](Vector3 p)
                    {
                        p.x *= side;
                        p = Rotate(tilt, p);
                        p.x *= side;
                        return p;
                    };
                    v.Position = pivot + rotate(v.Position - pivot) + Vector3{.039f * side, .047f, -.135f} * head;
                    v.Normal = rotate(v.Normal);
                }
            }
            if (gap > .18f && left < -.49f && right > .49f && low > -.22f && low < .63f && high > 1.74f)
                for (auto &v : vertices)
                {
                    float lift = .63f - low;
                    v.Position.y += lift * head;
                    v.Position.z -= .25f * lift * head;
                    v.Position.x -= std::copysign(.10f * lift * head, v.Position.x - rest[4].x);
                }
        }
        if (role_ == "accessory" && !waistTrail && !bodySpace &&
            (target == "N_Waist" || target == "N_Kosi") && !vertices.empty())
        {
            // 身材和腰围变化后，贴腰的小包应跟随腰带，避免在身后悬空。保留整件的尺度与旋转。
            // 由腰带长骨链控制的独立挂坠要跟随缎带末端，不能单独拉回腰背平面。
            float nearest = -FLT_MAX, farthest = FLT_MAX;
            for (const auto &v : vertices)
            {
                nearest = std::max(nearest, v.Position.z - rest[0].z);
                farthest = std::min(farthest, v.Position.z - rest[0].z);
            }
            if (nearest < -1.23f && farthest > -3.6f)
                for (auto &v : vertices)
                    v.Position.z += -1.09f - nearest;
        }
        if (role_ == "accessory" && (target == "N_Head_top" || target == "N_Hair_pony") &&
            (m.Name.find("hair") != std::string::npos || boneName(0).find("hair") != std::string_view::npos))
        {
            // 挂在头顶的接发有时原点远高于发帽。沿整束平移，令发根回到椭球发帽上，保留原有曲率。
            if (target == "N_Head_top" && !m.BindPoses.empty() && !vertices.empty())
            {
                auto root = TransformPoint(AccessoryPosition({}, parameters_), afterMove);
                if (mount)
                    root = Rotate(rotation, Product(root, scale)) + translation;
                root = Product(root, {.95f, .99f, 1.02f}) + offset;
                auto radial = root - Vector3{0, .31f, -.03f};
                float radius = Length(Product(radial, {1.19f, .90f, .98f}));
                if (root.y > 1.66f && radius > 1.17f)
                {
                    auto shift = radial * ((1.01f / radius - 1) * head);
                    for (auto &v : vertices)
                        v.Position += shift;
                    // 短发片的自由端也可能因局部旋转远离后脑。沿头围曲面回落，长接发保留自然下垂的长度。
                    if (boneName(0) == "hair_base" && std::all_of(vertices.begin(), vertices.end(),
                                                                  [&](const auto &v)
                                                                  {
                                                                      return v.Position.y > rest[4].y - 1.31f * head;
                                                                  }))
                    {
                        for (auto &v : vertices)
                        {
                            auto q = (v.Position - rest[4]) / head;
                            float r = std::hypot(q.x, (q.z - .19f) * .93f);
                            float k = Ramp(q.z, .06f, -.46f) * (1 - .92f / std::max(.92f, r));
                            v.Position.x -= k * head * q.x;
                            v.Position.z -= k * head * (q.z - .19f);
                        }
                    }
                }
            }
            // 只调整整个网格都悬在后脑外的接发，让发根落在头部表面并保留发梢与背部的距离。
            float inner = -FLT_MAX, low = FLT_MAX, high = -FLT_MAX;
            for (auto &v : vertices)
            {
                inner = std::max(inner, v.Position.z - rest[4].z);
                low = std::min(low, v.Position.y - rest[4].y);
                high = std::max(high, v.Position.y - rest[4].y);
            }
            // 纵向拉长的接发常有一段隆起的根部。仅让头顶部分靠回枕骨，保留背部的弧线。
            if (target == "N_Head_top" && inner < -.18f * head && low < -5.f * head && high > 1.27f * head)
                for (auto &v : vertices)
                {
                    float root = Ramp((v.Position.y - rest[4].y) / head, .31f, 1.51f);
                    v.Position.z += .44f * head * root;
                    v.Position.y -= .236f * head * root;
                }
            if (inner < -.77f * head && inner > -1.58f * head)
                for (auto &v : vertices)
                {
                    float root = Ramp((v.Position.y - rest[4].y) / head, -.54f, .35f);
                    v.Position.z += (-.65f * head - inner) * (.22f + .78f * root);
                }
        }
        if (role_ == "accessory" && target == "N_Head" && !bodySpace)
        {
            // 独立头模的颅心在头部转轴上方。把同一挂点的所有部件变换到略向前倾的颅骨坐标系，
            // 保留配饰槽的相对位置和镜像。头顶、双马尾、耳垂等挂点有自己的局部坐标系。
            const auto center = rest[Rig::Head] + Vector3{0, .49f, 0} * head;
            const auto origin = center + Vector3{-.019f, .061f, -.102f} * head;
            const auto tilt = EulerRotation({2.6f, 1.13f, .17f});
            const Vector3 size{1, 1.013f, .985f};
            const Vector3 inverseSize{1 / size.x, 1 / size.y, 1 / size.z};
            for (auto &v : vertices)
            {
                v.Position = origin + Rotate(tilt, Product(v.Position - center, size));
                v.Normal = Unit(Rotate(tilt, Product(v.Normal, inverseSize)), v.Normal);
            }
        }
        if (role_ == "accessory")
            for (const auto &v : vertices)
                if (!std::isfinite(LengthSquared(v.Position)) || LengthSquared(v.Position) > 40 * 40 ||
                    !std::isfinite(LengthSquared(v.Normal)))
                    throw std::runtime_error("配饰调整后的顶点超出有效范围");
        if (scale.x * scale.y * scale.z < 0)
            for (auto &submesh : m.Submeshes)
                if (submesh.Topology == 0)
                    for (int i = 0; i + 2 < submesh.IndexCount; i += 3)
                    {
                        auto start = (size_t(submesh.FirstIndex) + i + 1) * m.IndexSize;
                        for (int j = 0; j < m.IndexSize; ++j)
                            std::swap(m.IndexBytes.at(start + j), m.IndexBytes.at(start + m.IndexSize + j));
                    }
        m.BlendShapes.clear();
        renderer.BlendWeights.clear();
        if (role_ == "clothes" || role_ == "accessory")
            RebuildWearableTangents(m, vertices);
        rig_.SetMesh(renderer, vertices);
        m.Validate();
        return bodySpace;
    }
}
