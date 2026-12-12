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
                normal = Rotate(rot, normal);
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
                    {9.835f, Rest[8].y, 1.075f * hips, 1.015f, .39f},
                    {10.335f, Rest[0].y + .4f, 1.07f * hips, 1.f, .37f},
                    {11.535f, Rest[1].y, 1.06f * width, .97f, .41f},
                    {12.635f, Rest[2].y, 1.025f * width, .99f, .385f},
                    {13.735f, shoulder - 1.04f, 1.09f, 1.04f * bust, .36f},
                    {14.785f, shoulder, 1.085f, .96f, .475f},
                    {15.935f, Rest[4].y - .22f, .95f, .9f, .47f},
                }};
            }

            Vector3 Torso(Vector3 p, bool split) const
            {
                size_t k = 1;
                while (k + 1 < Profile.size() && p.y > Profile[k].Height)
                    ++k;
                auto &a = Profile[k - 1], &b = Profile[k];
                float t = (p.y - a.Height) / (b.Height - a.Height);
                float x = p.x * std::lerp(a.Width, b.Width, t);
                float z = p.z * std::lerp(a.Depth, b.Depth, t) + std::lerp(a.Offset, b.Offset, t);
                float y = std::lerp(a.Y, b.Y, t);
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
                auto a = Mix(shoulder, low, t) + Rotate(q0, p - Mix(Arm, Elbow, t)) * 1.08f;
                auto b = Mix(low, hand, u) + Rotate(q1, p - Mix(Elbow, Wrist, u)) * 1.08f;
                auto n = Product(normal, reflect);
                normal = Product(Mix(Rotate(q0, n), Rotate(q1, n), elbow), reflect);
                return Product(Mix(a, b, elbow), reflect);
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
            }
        };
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
        auto mesh = std::make_shared<GpuMeshData>();
        renderer.Mesh = mesh;
        mesh->Name = "bangle";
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

    Wearable::Wearable(const GpuPrefabData &prefab, const Rig &rig, std::string role, int slot,
                       const Parameter &parameters, const Parameter &body)
        : rig_(rig), role_(std::move(role)), slot_(slot), parameters_(parameters), body_(body), root_(prefab.RootId)
    {
        for (auto &n : prefab.Nodes)
            nodes_.emplace(n.Id, &n);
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
                if (name == "n_top_b" || name == "n_bot_b" || name == "n_clothes_half" || name == "n_bra_b" ||
                    name == "n_panst_b")
                    return nullptr;
                if (name == "n_top_a" || name == "n_bot_a" || name == "n_clothes_def" || name == "n_bra_a" ||
                    name == "n_panst_a")
                    continue;
                // 没有独立状态父节点时，只有同级存在配对网格才排除备选状态。
                if (name.ends_with("_b") && p == source)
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
            local.LocalPosition(n.Position);
            local.LocalRotation(n.Rotation);
            local.LocalScale(n.Scale);
            result = MultiplyMatrix(result, local.LocalMatrix());
            id = n.ParentId;
        }
        return result;
    }

    void Wearable::Fit(NativeSceneRenderer &renderer) const
    {
        auto &m = *renderer.Mesh;
        auto &source = renderer.Source;
        auto local = LocalToRoot(source.NodeId);
        auto matrix = role_ == "accessory" && source.Skinned && m.BindPoses.empty() ? IdentityMatrix() : local;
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
        }
        auto target = parameters_.String("parentKey");
        int anchor = role_ == "hair" ? 17 : target == "N_Neck" ? 20 : target == "N_Face" ? 19 : 18;
        if (role_ == "accessory")
        {
            bool left = target.ends_with("_L");
            if (target.starts_with("N_Wrist") || target.starts_with("N_Hand"))
                anchor = left ? 13 : 7;
            else if (target.starts_with("N_Arm"))
                anchor = left ? 11 : 5;
            else if (target.starts_with("N_Ankle") || target.starts_with("N_Foot"))
                anchor = left ? 16 : 10;
            else if (target.starts_with("N_Kosi") || target.starts_with("N_Waist"))
                anchor = 0;
            else if (target.starts_with("N_Chest") || target.starts_with("N_Back"))
                anchor = 2;
        }
        const float head = 1.f + .26f * Slider(body_, 9);
        Vector3 accessoryRoot{};
        if (role_ == "accessory" && !m.BindPoses.empty() && boneName(0).find("hair") != std::string_view::npos)
            accessoryRoot = TransformPoint({}, InverseMatrix(m.BindPoses[0]));
        auto data = DeformMesh(m, source.BlendWeights);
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
                if (headSpace && p.y > 7.f)
                    p = p - Vector3{0, 15.935f, -.23f};
                if (role_ == "accessory")
                {
                    p = p - accessoryRoot;
                    Move(p, v.Normal, parameters_);
                }
                if (role_ == "hair")
                    v.Position = rest[4] + (Product(p, {.88f, .85f, .92f}) + Vector3{0, -.12f, .015f}) * head;
                else if (anchor == 18 || anchor == 19)
                    v.Position = rest[4] + (Product(p, {.91f, .96f, 1.04f}) + Vector3{0, .055f, .255f}) * head;
                else
                    v.Position = rest.at(anchor) + p;
                v.Attach(anchor);
            }
            else if (suit)
            {
                float arm = 0.f;
                for (int j = 0; j < 4; ++j)
                {
                    float weight = m.Read(12, i, j);
                    float index = m.Read(13, i, j);
                    if (weight <= 0 || !std::isfinite(weight) || !std::isfinite(index) || index < 0 ||
                        index >= source.Bones.size())
                        continue;
                    auto bone = boneName(size_t(index));
                    if (bone.find("_Arm") != std::string_view::npos || bone.find("_Hand") != std::string_view::npos)
                        arm += weight;
                }
                if (p.y > 11.f && std::abs(p.x) > 2.6f)
                    arm = std::max(arm, Ramp(std::abs(p.x), 2.6f, 3.4f));
                tailor.Fit(v, std::clamp(arm, 0.f, 1.f), slot_);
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
        m.BlendShapes.clear();
        renderer.BlendWeights.clear();
        rig_.SetMesh(renderer, vertices);
        m.Validate();
    }
}
