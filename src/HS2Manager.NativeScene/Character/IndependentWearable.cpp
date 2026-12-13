#include "Character/IndependentWearable.h"
#include "Character/IndependentAppearance.h"
#include "Animation/Animation.h"
#include <algorithm>
#include <cmath>
#include <numbers>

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

        void Blend(Vertex &v, int a, int b, float t)
        {
            v.Attach(a);
            v.Weights[0] = 1 - t;
            v.Indices[1] = float(b);
            v.Weights[1] = t;
        }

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
            };

            std::array<Drop, 2> Drops{};
            const std::vector<Vector3> &Rest;
            std::array<Anchor, 10> Profile;
            Vector3 Arm{1.30f, 14.785f, -.32f}, Elbow{3.949f, 14.785f, -.389f}, Wrist{5.899f, 14.785f, -.345f};

            explicit Tailor(const Rig &rig, const Parameter &body) : Rest(rig.Rest)
            {
                float shoulder = Rest[5].y;
                float bust = 1 + .23f * Slider(body, 1);
                float hips = 1 + .18f * Slider(body, 22);
                float width = 1 + .16f * Slider(body, 16);
                Profile = {{
                    {0, .025f, 1.f, .93f, .58f},
                    {.96f, Rest[10].y, 1.03f, 1.f, Rest[10].z + .412f},
                    {5.64f, Rest[9].y, 1.02f, 1.f, Rest[9].z + .22f},
                    {9.835f, Rest[8].y + .065f, 1.075f * hips, 1.015f, .39f},
                    {10.335f, Rest[0].y + .36f, 1.045f * hips, .98f, .337f},
                    {11.535f, Rest[1].y - .10f, 1.02f * width, .95f, .353f},
                    {12.635f, Rest[2].y + .15f, 1.025f * width, .99f, .385f},
                    {13.735f, shoulder - .85f, .968f, .91f * bust, .329f},
                    {14.785f, shoulder, .99f, .87f, .421f},
                    {15.935f, Rest[4].y - .22f, .92f, .87f, .445f},
                }};
            }

            Vector3 Torso(Vector3 p, bool split) const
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
                         (split ? 1.f : std::clamp(std::abs(p.x), 0.f, 1.f));
                }
                return {x, y, z};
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
                Vector3 down{side ? -.170f : .170f, -1, -.132f};
                d.Align = FromTo(d.End - d.Start, down);
                d.Scale = std::clamp((d.Pivot.y + 1.10f) / length, .42f, .98f);
            }

            void Fit(Vertex &v, float armWeight, int slot) const
            {
                auto p = v.Position;
                float x = std::abs(p.x);
                int arm = p.x >= 0 ? Rig::LeftArm : Rig::RightArm;
                int leg = arm + 3;
                v.Position = Torso(p, slot >= 5);
                if (armWeight > .001f)
                {
                    float elbow = 0, wrist = 0;
                    Vector3 n = v.Normal;
                    auto sleeve = Sleeve(p, arm, n, elbow, wrist);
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
                    Blend(v, 0, leg, Ramp(p.y, 10.f, 8.2f) * (slot >= 5 ? 1.f : Ramp(x, 0.f, .9f)));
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
                      const GpuMeshData &head, float size)
    {
        // 先把人物卡的挂点投影到独立头模的耳廓。不同头宽及长耳上的多个位置仍要贴着各自一侧。
        const float side = parameters.String("parentKey").ends_with("_L") ? -1.f : 1.f;
        const auto center = rig.Rest.at(Rig::Head);
        Vector3 move{}, axis{0, 0, 1};
        Move(move, axis, parameters);
        if (!std::isfinite(LengthSquared(move)))
            throw std::runtime_error("耳饰偏移无效");
        auto target = center + Vector3{side * .828f, -.065f + std::clamp(move.y, -.16f, .39f),
                                       .047f + std::clamp(move.z, -.16f, .16f)} *
                                   size;
        float best = 4;
        auto pin = target;
        for (int i = 0; i < head.VertexCount; ++i)
        {
            Vector3 p{head.Read(0, i, 0), head.Read(0, i, 1), head.Read(0, i, 2)};
            if ((p.x - center.x) * side < .46f * size)
                continue;
            auto distance = LengthSquared(p - target);
            if (distance < best)
            {
                pin = p;
                best = distance;
            }
        }
        pin.x += std::clamp(move.x * .039f, -.046f, .046f);
        std::vector<Vertex> vertices;
        std::vector<unsigned> indices;
        constexpr unsigned rings = 36, sides = 10;
        const Vector3 lateral{.84f * side, 0, -.543f};
        const Vector3 normal{.543f * side, 0, .84f};
        for (unsigned i = 0; i <= rings; ++i)
            for (unsigned j = 0; j <= sides; ++j)
            {
                float a = 2 * std::numbers::pi_v<float> * i / rings;
                float b = 2 * std::numbers::pi_v<float> * j / sides;
                Vector3 spoke = lateral * std::sin(a) + Vector3{0, std::cos(a), 0};
                Vector3 n = spoke * std::cos(b) + normal * std::sin(b);
                float bead = .5f - .5f * std::cos(a);
                Vector3 p = spoke * .065f - Vector3{0, .065f, 0} + n * (.012f + .019f * std::pow(bead, 12.f));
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
        if (side > 0)
            for (size_t i = 0; i < indices.size(); i += 3)
                std::swap(indices[i + 1], indices[i + 2]);
        PublishJewelry(renderer, rig, parameters, "earring", vertices, indices);
    }

    Wearable::Wearable(const GpuPrefabData &prefab, const Rig &rig, std::string role, int slot,
                       const Parameter &parameters, const Parameter &body, std::string parent)
        : rig_(rig), role_(std::move(role)), parent_(parameters.String("parentKey")), slot_(slot),
          parameters_(parameters), body_(body), root_(prefab.RootId)
    {
        if (parent_.empty() || parent_ == "0")
            parent_ = std::move(parent);
        for (auto &n : prefab.Nodes)
            nodes_.emplace(n.Id, &n);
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

    Matrix4x4 Wearable::LocalToRoot(int64_t id) const
    {
        auto result = IdentityMatrix();
        NativeSceneNode local("", "local");
        for (int depth = 0; depth < 128 && nodes_.contains(id); ++depth)
        {
            auto &n = *nodes_.at(id);
            if (n.Id == root_)
                break;
            // 卡里的两级 addMove 替换 N_move 的局部姿势。叠加预制件编辑时的位置会使整组配饰错位。
            if (role_ == "accessory" && (n.Name == "N_move" || n.Name == "N_move2"))
            {
                id = n.ParentId;
                continue;
            }
            local.LocalPosition(n.Position);
            local.LocalRotation(n.Rotation);
            local.LocalScale(n.Scale);
            result = MultiplyMatrix(result, local.LocalMatrix());
            id = n.ParentId;
        }
        return result;
    }

    void Wearable::Fit(NativeSceneRenderer &renderer, const BoneAdjustment *mount) const
    {
        auto &m = *renderer.Mesh;
        auto &source = renderer.Source;
        auto local = LocalToRoot(source.NodeId);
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
        std::vector<int> hanging(source.Bones.size(), -1);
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
        if (suit)
        {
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
                pivot.x = std::abs(pivot.x);
                float scale = Length(TransformVector({1, 0, 0}, pose));
                if (scale > .5f && scale < 2.f && name.starts_with("cf_J_"))
                    units = 1.f / scale;
                if (name.starts_with("cf_J_ArmUp01"))
                    tailor.Arm = pivot;
                if (name.starts_with("cf_J_ArmLow01"))
                    tailor.Elbow = pivot;
                if (name.starts_with("cf_J_Hand_dam"))
                    tailor.Wrist = pivot;
            }
            tailor.Arm = tailor.Arm * units;
            tailor.Elbow = tailor.Elbow * units;
            tailor.Wrist = tailor.Wrist * units;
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
        bool upperArm = false;
        Quaternion armFrame{0, 0, 0, 1};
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
            if (target.starts_with("N_Wrist") || target.starts_with("N_Hand") || target.starts_with("N_Middle") ||
                target.starts_with("N_Index") || target.starts_with("N_Thumb") || target.starts_with("N_Ring") ||
                target.starts_with("N_Little"))
            {
                anchor = arm + 2;
                offset = (rest[anchor] - rest[anchor - 1]) * (target.starts_with("N_Wrist")  ? -.045f
                                                              : target.starts_with("N_Hand") ? .18f
                                                                                             : .37f);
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
                armFrame = EulerRotation({0, left ? 0.f : 180.f, tilt});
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
                offset = {0, .71f, .8f};
            else if (target == "N_Mouth")
                offset = {0, -.169f, .82f};
            else if (target == "N_Nose" || target == "N_Megane")
                offset = {0, target == "N_Nose" ? .03f : .24f, .9f};
            else if (target.starts_with("N_Earring"))
                offset = {.62f * side, .03f, .08f};
            else if (target == "N_Hair_pony")
                offset = {0, .65f, -.68f};
            else if (target.starts_with("N_Hair_twin") || target.starts_with("N_Hair_pin"))
                offset = {.72f * side, .6f, target.starts_with("N_Hair_pin") ? .39f : -.35f};
        }
        const bool frontHair = role_ == "accessory" && (boneName(0).find("hairfront") != std::string_view::npos ||
                                                        m.Name.find("hairfront") != std::string::npos);
        // 眼镜、面罩的高度以独立头模的鼻梁为基准，发束另按发根和发梢分别贴合。
        if (role_ == "accessory" && target == "N_Head" && !frontHair)
            offset.y += .092f;
        const float head = 1.f + .26f * Slider(body_, 9);
        const bool onBack = role_ == "accessory" && target.starts_with("N_Back");
        const auto backTilt = EulerRotation({3.5f, 0, 0});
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
        Vector3 accessoryRoot{};
        if (role_ == "accessory" && !m.BindPoses.empty() && boneName(0).find("hair") != std::string_view::npos)
            accessoryRoot = TransformPoint({}, InverseMatrix(m.BindPoses[0]));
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
                if (p.y >= d.Start.y || distance <= d.Reach)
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
                if (rig_.Sleeves[i] >= 0)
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
        float crownLift = 0;
        if (role_ == "hair" && slot_ == 0)
        {
            float top = 0, bottom = FLT_MAX;
            for (auto point : data.Positions)
            {
                auto height = (TransformPoint(point, matrix) * units).y - (headSpace ? 15.935f : 0.f);
                top = std::max(top, height);
                bottom = std::min(bottom, height);
            }
            // 短发的发顶可能低于头模。长发、发冠和已有足够高度的发束不需要再次抬高。
            float crownHeight = .93f * top - .092f;
            crownLift = Ramp(bottom, -1.6f, -.7f) * std::clamp(1.77f - crownHeight, 0.f, .20f);
        }
        std::vector<Vertex> vertices(m.VertexCount);
        for (int i = 0; i < m.VertexCount; ++i)
        {
            auto &v = vertices[i];
            auto p = TransformPoint(data.Positions.at(i), matrix) * units;
            v.Normal = Unit(TransformVector(data.Normals.at(i), matrix), {0, 1, 0});
            v.UV = {m.Read(4, i, 0), m.Read(4, i, 1)};
            v.Position = p;
            if (role_ == "hair" || role_ == "accessory")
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
                    // 背饰按肩到腰的实际比例适配，保留人物卡指定的附加平移、缩放与旋转。
                    if (onBack)
                    {
                        float lengthScale = std::clamp((rest[Rig::LeftArm].y - rest[0].y) / 5.53f, .78f, 1.f);
                        p = p * lengthScale;
                    }
                    Move(p, v.Normal, parameters_);
                    // ca_slot 位于两级 N_move 之外。镜像必须同时作用到模型和卡里写入的局部位移。
                    mountPoint();
                    if (upperArm)
                    {
                        p = Rotate(armFrame, p);
                        v.Normal = Rotate(armFrame, v.Normal);
                    }
                    if (reverse)
                    {
                        p = Product(p, {-1, 1, -1});
                        v.Normal = Product(v.Normal, {-1, 1, -1});
                    }
                    if (onBack)
                    {
                        p = Rotate(backTilt, p);
                        v.Normal = Rotate(backTilt, v.Normal);
                    }
                }
                if (role_ == "hair")
                {
                    // 固定额前发际和肩头的发梢，仅扩展头顶轮廓。按整束等比放大会让短发穿进面颊。
                    float crown = Ramp(p.y, .48f, 1.40f);
                    float temple = Ramp(p.y, -.81f, .15f) * Ramp(p.y, 1.47f, .95f);
                    auto shape = Product(p, {.925f - .16f * crownLift * temple, .93f, .96f});
                    v.Position = rest[4] + (shape + Vector3{0, -.092f + crownLift * crown, .03f}) * head;
                }
                else if (anchor == 18 || anchor == 19)
                    v.Position = rest[4] + (Product(p, {.95f, .99f, 1.02f}) + offset) * head;
                else
                    v.Position = rest.at(anchor) + p + offset;
                // 刘海按头部空间适配，轻微抬起挡在双眼前方的发梢，侧面的长发保持原长。
                if (role_ == "hair" || target == "N_Head" || target == "N_Head_top")
                {
                    auto q = (v.Position - rest[4]) * (1 / head);
                    float fringe = Ramp(q.z, .62f, .92f) * Ramp(std::abs(q.x), .64f, .21f) *
                                   Ramp(std::abs(q.y - .29f), .48f, .17f);
                    v.Position.y += head * fringe * (role_ == "hair" ? .068f : .059f);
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
                float arm = 0.f, drop = 0.f, skirt = 0.f;
                int side = p.x < 0 ? 1 : 0;
                for (int j = 0; j < 4; ++j)
                {
                    float weight = m.Read(12, i, j);
                    float index = m.Read(13, i, j);
                    if (weight <= 0 || !std::isfinite(weight) || !std::isfinite(index) || index < 0 ||
                        index >= source.Bones.size())
                        continue;
                    auto bone = boneName(size_t(index));
                    if (bone.find("_Legsk_") != std::string_view::npos)
                        skirt += weight;
                    if (hanging[size_t(index)] == side)
                        drop += weight;
                    if (bone.find("_Arm") != std::string_view::npos || bone.find("_Hand") != std::string_view::npos)
                        arm += weight;
                }
                if (p.y > 11.f && std::abs(p.x) > 2.6f)
                    arm = std::max(arm, Ramp(std::abs(p.x), 2.6f, 3.4f));
                auto originalNormal = v.Normal;
                if (tailor.Drops[side].Scale > 0 && slot_ == 4)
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
                tailor.Fit(v, std::clamp(arm, 0.f, 1.f), renderer.FrontDrape ? 1 : slot_);
                if (renderer.FrontDrape)
                    Blend(v, 0, 1, Ramp(p.y, 10.1f, 11.94f));
                else if (skirt > .001f && slot_ == 1)
                {
                    // 长裙的裙骨与膝、踝是不同的链。后摆跟随骨盆，只有贴腿区域继续随腿运动。
                    // 保留腰到裙边的长度，把参考姿态中向后展开的布料沿重力方向垂下。
                    auto &q = v.Position;
                    float fall = std::max(0.f, rest[0].y - q.y);
                    float drape = std::clamp(skirt, 0.f, 1.f) * Ramp(fall, .25f, 2.12f);
                    float behind = std::max(0.f, -.72f - q.z);
                    float depth = behind * (1 - (.19f + .10f * Ramp(behind, 1.f, 3.5f)) * drape);
                    float length = std::sqrt(std::max(0.f, fall * fall + behind * behind - depth * depth));
                    q.y = std::max(q.y - .75f * (length - fall), std::min(.18f, q.y));
                    q.z += behind - depth;
                    q.x *= 1 - drape * (.082f + .078f * Ramp(behind, .82f, 3.3f));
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
                    Blend(v, (side ? Rig::RightArm : Rig::LeftArm) + 1, rig_.Sleeves[side], w);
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
            if (!std::isfinite(LengthSquared(v.Position)) || LengthSquared(v.Position) > 40 * 40 ||
                !std::isfinite(LengthSquared(v.Normal)) || !std::isfinite(v.UV.x) || !std::isfinite(v.UV.y))
                throw std::runtime_error("服饰顶点超出有效范围");
            v.Normal = Unit(v.Normal, {0, 1, 0});
            auto t = Unit(Cross({0, 1, 0}, v.Normal), {1, 0, 0});
            v.Tangent = {t.x, t.y, t.z, 1};
        }
        if (upperArm && !suit && m.BindPoses.size() >= 5)
        {
            // 长飘带通常由单条骨链贯穿。用绑定位姿确定末端方向，绕固定在臂侧的根节点下垂。
            // 在臂饰自身空间中处理，这样即使抬起手臂也不会拉长飘带或撕裂贴图。
            Vector3 end{};
            float nearest = FLT_MAX, reach = 0;
            for (auto &bind : m.BindPoses)
            {
                auto q = TransformPoint(TransformPoint({}, InverseMatrix(bind)), matrix);
                float d = LengthSquared(q);
                nearest = std::min(nearest, d);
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
                    auto p = AccessoryPosition(point, parameters_);
                    if (mount)
                        p = Rotate(rotation, Product(p, scale)) + translation;
                    return Rotate(armFrame, p);
                };
                auto start = localPoint({});
                auto actual = localPoint(end) - start;
                float side = target.ends_with("_L") ? -1.f : 1.f;
                float trailing = Ramp(std::abs(end.z), 2.f, 8.f);
                auto along = Unit(rest.at(anchor + 1) - rest.at(anchor), {0, -1, 0});
                float crossBody = Ramp(std::abs(end.x), 2.f, 7.f);
                float spread = .015f - .14f * trailing - (.245f - .08f * trailing) * crossBody;
                auto desired = along + Vector3{side * spread, 0, -.21f - .34f * trailing};
                auto correction = FromTo(actual, desired);
                auto pivot = rest.at(anchor) + offset + start;
                for (auto &v : vertices)
                {
                    auto relative = v.Position - pivot;
                    v.Position = pivot + Rotate(correction, relative);
                    v.Normal = Rotate(correction, v.Normal);
                    auto tangent = Rotate(correction, Vector3{v.Tangent.x, v.Tangent.y, v.Tangent.z});
                    v.Tangent = {tangent.x, tangent.y, tangent.z, 1};
                }
            }
        }
        if (role_ == "accessory" && (onBack || target == "N_Chest") && !suit)
        {
            // 穿过膝线的长披风在静止时向下收拢，根部保留原有挂点。仅处理躯干后方，
            // 高于肩线的装饰和身前的链坠不参与。前挂点的披风还需适配人物躯干的实际长度。
            auto pivot = rest.at(anchor) + offset;
            float torso = std::clamp((rest[Rig::LeftArm].y - rest[0].y) / 5.53f, .81f, 1.f);
            for (auto &v : vertices)
            {
                auto q = v.Position - pivot;
                float trail = Ramp(-q.z, 1.3f, 4.2f) * Ramp(-q.y, 3.2f, 9.2f);
                if (trail <= 0)
                    continue;
                auto turn = AngleAxisDegrees((onBack ? -5.8f : -7.7f) * trail, {1, 0, 0});
                float width = 1 - (onBack ? .14f : .26f) * trail;
                q.x *= width;
                v.Position = pivot + Rotate(turn, q) * (onBack ? 1.f : std::lerp(1.f, torso, trail));
                v.Normal = Unit(Rotate(turn, Product(v.Normal, {1 / width, 1, 1})));
                auto tangent = Unit(Rotate(turn, Vector3{v.Tangent.x * width, v.Tangent.y, v.Tangent.z}));
                v.Tangent = {tangent.x, tangent.y, tangent.z, 1};
            }
        }
        if (frontHair && (target == "N_Head" || target == "N_Head_top"))
        {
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
                for (auto &v : vertices)
                {
                    auto q = (v.Position - rest[4]) * (1 / head);
                    float influence = Ramp(q.y, .85f, .33f) * Ramp(q.z, .40f, .73f);
                    if (std::abs(mid) < .093f)
                    {
                        v.Position.x += head * influence * (.072f * Ramp(q.y, .48f, -.18f) - .35f * mid - .34f * q.x);
                        v.Position.y += head * influence * .21f * Ramp(q.y, .37f, -.29f);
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
        if (role_ == "accessory" && (target == "N_Waist" || target == "N_Kosi") && !vertices.empty())
        {
            // 身材和腰围变化后，贴腰的小包应跟随腰带，避免在身后悬空。保留整件的尺度与旋转。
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
            // 只调整整个网格都悬在后脑外的接发，让发根落在头部表面并保留发梢与背部的距离。
            float inner = -FLT_MAX;
            for (auto &v : vertices)
                inner = std::max(inner, v.Position.z - rest[4].z);
            if (inner < -.77f * head && inner > -1.58f * head)
                for (auto &v : vertices)
                {
                    float root = Ramp((v.Position.y - rest[4].y) / head, -.54f, .35f);
                    v.Position.z += (-.65f * head - inner) * (.22f + .78f * root);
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
        rig_.SetMesh(renderer, vertices);
        m.Validate();
    }
}
