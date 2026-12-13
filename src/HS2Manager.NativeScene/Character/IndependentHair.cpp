#include "Character/IndependentHair.h"
#include "Character/IndependentAppearance.h"
#include "Common/Core.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace hs2::independent
{
    using namespace sim;

    namespace
    {
        constexpr float Pi = std::numbers::pi_v<float>;

        float Smooth(float t)
        {
            t = std::clamp(t, 0.f, 1.f);
            return t * t * (3 - 2 * t);
        }

        // 每个发束沿长度方向共享色阶，但用不同的横向相位采样细发丝。
        std::shared_ptr<GpuTextureData> Strands(const Parameter &parameters, const GpuTextureData *strands)
        {
            auto base = Color(parameters.Get("baseColor"), {.25f, .19f, .15f, 1});
            auto root = Color(parameters.Get("topColor"), base);
            auto end = Color(parameters.Get("underColor"), base);
            // 贴近头骨的发根只取已染色发片的平均颜色，避免带入透明像素留下的黑色底图。
            if (strands && strands->Format == 4 && strands->Width > 0 && strands->Height > 0 &&
                strands->Bytes.size() >= size_t(strands->Width) * strands->Height * 4)
            {
                Vector3 sum{};
                float total = 0.f;
                for (int y = 0; y < 48; ++y)
                    for (int x = 0; x < 48; ++x)
                    {
                        size_t row = (2 * y + 1) * strands->Height / 96;
                        size_t col = (2 * x + 1) * strands->Width / 96;
                        auto p = strands->Bytes.data() + 4 * (row * strands->Width + col);
                        sum += Vector3{float(p[0]), float(p[1]), float(p[2])} * p[3];
                        total += p[3];
                    }
                if (total > 0)
                {
                    auto c = sum / (total * 255.f);
                    base = root = end = {c.x, c.y, c.z, 1};
                }
            }
            auto result = std::make_shared<GpuTextureData>();
            result->Name = "layered_hair";
            result->Width = strands ? 320 : 768;
            result->Height = strands ? 160 : 512;
            result->Format = 4;
            result->WrapV = 1;
            result->Bytes.resize(result->Width * result->Height * 4);
            for (int y = 0; y < result->Height; ++y)
            {
                float t = (y + .5f) / result->Height;
                float dark = .84f * Smooth((.47f - t) / .47f);
                float tips = .56f * Smooth((t - .53f) / .47f);
                float wave = .027f * std::sin(6.f * t);
                for (int x = 0; x < result->Width; ++x)
                {
                    float u = (x + .5f) / result->Width;
                    float a = Pi * 2 * (u + wave * std::sin(2 * Pi * u));
                    float broad = std::sin(a * 17 + .3f * std::sin(a * 7));
                    float fine = std::cos(a * 151 + 3.4f * std::sin(a * 23 + t));
                    float filament = .42f * std::sin(a * 311 + 7 * t) + .58f * std::sin(a * 79);
                    float scale = .737f + .042f * broad + .064f * fine + .108f * filament - .22f * tips;
                    if (strands)
                        scale += .215f;
                    auto pixel = result->Bytes.data() + 4 * (y * result->Width + x);
                    auto channel = [&](float Vector4::*field)
                    {
                        float c = std::lerp(base.*field, root.*field, dark);
                        c = std::lerp(c, end.*field, tips);
                        float maxColor = std::max({base.x, base.y, base.z});
                        float pigment = std::max(.0f, c - .21f * std::max(.0f, maxColor - c));
                        float sheen = .07f * Smooth((.24f - maxColor) * 5.f);
                        return uint8_t(std::clamp((.014f + pigment + sheen) * scale, .0f, 1.f) * 255 + .5f);
                    };
                    pixel[0] = channel(&Vector4::x);
                    pixel[1] = channel(&Vector4::y);
                    pixel[2] = channel(&Vector4::z);
                    pixel[3] = uint8_t(255 * Smooth((1.08f - t + .13f * filament) * 13));
                }
            }
            return result;
        }

        struct HairMesh
        {
            std::vector<Vertex> Vertices;
            std::vector<unsigned> Triangles;
            Vector3 Center, Radius;
            std::array<float, 24> Scalp{};

            explicit HairMesh(const GpuMeshData &skull)
            {
                Vector3 lo{}, hi{};
                for (int i = 0; i < skull.VertexCount; ++i)
                {
                    auto p = Vector3{skull.Read(0, i, 0), skull.Read(0, i, 1), skull.Read(0, i, 2)};
                    if (!i)
                        lo = hi = p;
                    lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
                    hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
                }
                Center = (lo + hi) * .5f;
                Radius = (hi - lo) * .5f;
                if (Radius.x < .2f || Radius.y < .2f || Radius.z < .2f)
                    throw std::runtime_error("独立头部尺寸异常");
                // 头围在枕骨上缘不一定是椭圆。分高度测量后半侧头围，给发根保留实际净空。
                for (int i = 0; i < skull.VertexCount; ++i)
                {
                    auto p = Vector3{skull.Read(0, i, 0), skull.Read(0, i, 1), skull.Read(0, i, 2)} - Center;
                    float h = p.y / Radius.y;
                    if (p.z > 0 || h < -.1f)
                        continue;
                    auto level = size_t(std::clamp((h + .1f) * 20.f, 0.f, 23.f));
                    Scalp[level] = std::max(Scalp[level], std::hypot(p.x / Radius.x, p.z / Radius.z));
                }
            }

            void Add(Vector3 p, Vector3 normal, Vector2 uv, unsigned step, bool quad, int attachment = -1)
            {
                Vertex v;
                v.Position = p;
                v.Normal = normal;
                auto tangent = Unit(Cross({0, 1, 0}, normal), {1, 0, 0});
                v.Tangent = {tangent.x, tangent.y, tangent.z, 1};
                v.UV = uv;
                v.Attach(Rig::Head);
                if (attachment >= 0)
                {
                    v.Indices[1] = float(attachment);
                    v.Weights[1] = Smooth((uv.y - .05f) * 1.8f);
                    v.Weights[0] = 1 - v.Weights[1];
                }
                auto k = unsigned(Vertices.size());
                Vertices.push_back(v);
                if (quad)
                {
                    auto a = k - step - 1, b = a + 1, c = k - 1;
                    if (Dot(Cross(Vertices[b].Position - Vertices[a].Position,
                                  Vertices[c].Position - Vertices[a].Position),
                            normal) < 0)
                        std::swap(b, c);
                    Triangles.insert(Triangles.end(), {a, b, c, b, k, c});
                }
            }

            void Cap(bool rootsOnly, bool lining = false)
            {
                constexpr int Sides = 96, Rows = 23;
                for (int j = 0; j <= Rows; ++j)
                    for (int i = 0; i <= Sides; ++i)
                    {
                        float u = float(i) / Sides, v = float(j) / Rows, a = 2 * Pi * (u - .5f);
                        float end = rootsOnly ? .86f + 1.22f * Smooth((std::abs(a) - .64f) * .62f)
                                              : .91f + 1.41f * Smooth((std::abs(a) - .42f) * .62f);
                        if (lining)
                            end = .51f + 1.30f * Smooth((std::abs(a) - .63f) * .56f);
                        float t = std::lerp(.001f, end, v);
                        Vector3 n{std::sin(a) * std::sin(t), std::cos(t), std::cos(a) * std::sin(t)};
                        auto shape = rootsOnly ? Vector3{1.076f, 1.030f, 1.118f} : Vector3{1.098f, 1.055f, 1.095f};
                        if (lining)
                            shape = {.99f, .994f, 1.012f};
                        auto p = Product(Radius, Product(n, shape) + Vector3{0, .025f, -.032f});
                        if (n.z < .3f && n.y > -.15f && n.y < .99f)
                        {
                            float row = std::clamp((p.y / Radius.y + .1f) * 20.f, 0.f, 22.f);
                            int k = int(row);
                            float bound = std::lerp(Scalp[k], Scalp[k + 1], row - k) + (lining ? .013f : .058f);
                            float extra = bound / std::max(.1f, std::hypot(p.x / Radius.x, p.z / Radius.z)) - 1;
                            float f = 1 + std::clamp(extra, 0.f, .23f) * Smooth((.30f - n.z) * 3.5f) *
                                              Smooth((n.y + .15f) * 7.f) * Smooth((.99f - n.y) * 10.f);
                            p.x *= f;
                            p.z *= f;
                        }
                        Add(Center + p, n, {u * 5, v * .80f}, Sides + 1, i && j);
                    }
            }

            // 由连续三次曲线扫掠出扁椭圆截面，发梢变细。法向跟随曲线，侧面与背面也有体积。
            template <size_t N>
            void Lock(const std::array<Vector3, N> &control, Vector3 facing, float width, float thickness, float phase,
                      int attachment = -1)
            {
                constexpr int Steps = int(N - 1) * 7, Sides = 10;
                auto sample = [&](float t)
                {
                    float a = std::clamp(t, 0.f, 1.f) * (N - 1);
                    size_t i = std::min(size_t(a), N - 2);
                    auto &b = control[i], &c = control[i + 1];
                    auto &prev = control[i ? i - 1 : 0], &next = control[std::min(i + 2, N - 1)];
                    float s = a - float(i);
                    auto p = b + (c - b) * Smooth(s) + ((c - prev) * (1 - s) - (next - b) * s) * (.5f * s * (1 - s));
                    return Center + Product(p, Radius);
                };
                auto across = Unit(Cross({0, 1, 0}, facing), {1, 0, 0});
                for (int i = 0; i <= Steps; ++i)
                {
                    float t = float(i) / Steps;
                    auto p = sample(t);
                    auto direction = Unit(sample(t + .002f) - sample(t - .002f), {0, -1, 0});
                    auto tangent = Unit(across - direction * Dot(across, direction), across);
                    auto normal = Unit(Cross(direction, tangent), facing);
                    float scale =
                        (.31f + .69f * Smooth(t * 4.3f)) * (.009f + .991f * std::pow(std::max(.0f, 1 - t * t), .91f));
                    for (int j = 0; j <= Sides; ++j)
                    {
                        float a = 2 * Pi * j / Sides, x = std::cos(a), y = std::sin(a);
                        auto delta = tangent * (width * x) + normal * (thickness * y);
                        auto n = Unit(tangent * (.38f * x) + normal * y, normal);
                        Add(p + delta * (scale * Radius.x), n, {phase + x * .133f, t}, Sides + 1, i && j, attachment);
                    }
                }
            }

            void Publish(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &parameters,
                         const std::string &name, const GpuTextureData *strands = nullptr)
            {
                auto mesh = renderer.Mesh = std::make_shared<GpuMeshData>();
                mesh->Name = name;
                mesh->IndexSize = 4;
                mesh->IndexBytes.resize(Triangles.size() * sizeof(unsigned));
                std::memcpy(mesh->IndexBytes.data(), Triangles.data(), mesh->IndexBytes.size());
                mesh->Submeshes = {{0, int(Triangles.size())}};
                rig.SetMesh(renderer, Vertices);
                mesh->Validate();
                renderer.Diffuse = Strands(parameters, strands);
                auto material = std::make_shared<GpuMaterialData>();
                material->Name = name;
                material->Colors["_Color"] = {1, 1, 1, 1};
                material->Floats["IndependentHair"] = 1;
                renderer.Materials.push_back(std::move(material));
            }
        };
    }

    void FitHairRoots(const GpuMeshData &skull, NativeSceneRenderer &hair, std::stop_token token)
    {
        auto &mesh = *hair.Mesh;
        if (mesh.VertexBytes.size() != size_t(mesh.VertexCount) * sizeof(Vertex) ||
            mesh.BindPoses.size() <= Rig::HairRoot || hair.Bones.size() <= Rig::HairRoot)
            return;
        auto pose = [&](int index)
        {
            return MultiplyMatrix(mesh.BindPoses[index], hair.Bones[index]->WorldMatrix());
        };
        // 头部和发根分别受卡内骨骼编辑影响。在头模坐标系里测量距离，再写回发片的绑定空间。
        auto toHead = MultiplyMatrix(pose(Rig::HairRoot), InverseMatrix(pose(Rig::Head)));
        auto toHair = InverseMatrix(toHead);
        HairMesh scalp(skull);
        for (int i = 0; i < mesh.VertexCount; ++i)
        {
            if ((i & 4095) == 0)
                CheckCancelled(token);
            Vertex v;
            auto bytes = mesh.VertexBytes.data() + sizeof(Vertex) * i;
            std::memcpy(&v, bytes, sizeof(v));
            if (v.Indices[0] != Rig::HairRoot || v.Weights[0] < .99f)
                continue;
            auto p = TransformPoint(v.Position, toHead) - scalp.Center;
            float h = p.y / scalp.Radius.y, z = p.z / scalp.Radius.z;
            if (h < -.40f || h >= .99f || z > -.12f)
                continue;
            float row = std::clamp((h + .1f) * 20, 0.f, 22.f);
            int k = int(row);
            float bound = std::lerp(scalp.Scalp[k], scalp.Scalp[k + 1], row - k) + .095f;
            float radius = std::hypot(p.x / scalp.Radius.x, z);
            float push = std::clamp(bound - radius, 0.f, .36f);
            if (push <= 0)
                continue;
            float amount = Smooth((-.12f - z) * 3.1f) * Smooth((h + .4f) * 3.4f) * Smooth((.99f - h) * 6.f);
            float factor = 1 + amount * push / radius;
            p.x *= factor;
            p.z *= factor;
            auto fitted = TransformPoint(p + scalp.Center, toHair);
            if (std::isfinite(LengthSquared(fitted)) && LengthSquared(fitted - v.Position) < 1.f)
                std::memcpy(bytes, &fitted, sizeof(fitted));
        }
    }

    void BuildHairline(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                       const Parameter &parameters, const GpuTextureData &strands)
    {
        HairMesh hair(skull);
        hair.Cap(true, true);
        hair.Publish(renderer, rig, parameters, "hairline", &strands);
    }

    void BuildPartedFringe(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                           const Parameter &parameters)
    {
        HairMesh hair(skull);
        auto &bundles = parameters.Get("dictBundle");
        auto &bundle = ItemAt(bundles, 0);
        const float part = .29f * Slider(bundle.Get("moveRate"), 0);
        const float length = .38f * Slider(bundle.Get("moveRate"), 1);
        // 从分缝沿额角展开。前发单独归入自己的槽位，不替换已有的后发或侧发 MOD。
        for (float side : {-1.f, 1.f})
            for (int i = 0; i < 23; ++i)
            {
                bool fine = i >= 12;
                float t = fine ? (i - 11.5f) / 11.f : i / 11.f;
                float angle = i * 2.4f + side;
                float lift = .04f * std::sin(angle) + .095f * std::sin(t * Pi);
                float end = .255f - 1.19f * t + length * t + lift;
                float curl = .063f * std::cos(angle) + .21f * Smooth((t - .53f) * 2.1f);
                float x = side * (.49f + .64f * Smooth(std::min(1.f, t * 2.2f)));
                float depth = 1.11f - .74f * t * t + (fine ? .047f : .0f);
                hair.Lock(std::array{Vector3{part, 1.005f, .29f - .82f * t},
                                     Vector3{part + x * .23f, 1.081f + lift, .69f - .77f * t},
                                     Vector3{part * .75f + x * (.28f + .52f * t), .89f + lift, .92f - .47f * t},
                                     Vector3{part * .36f + x * (.49f + .62f * t), .67f + lift - .31f * t, depth - .06f},
                                     Vector3{x * 1.03f, .44f + lift - .70f * t, depth},
                                     Vector3{x + side * (.09f - curl), end, depth - .18f * t + .6f * curl}},
                          {side * (.4f + t), 0, 1 - .7f * t}, fine ? .021f : .163f, fine ? .01f : .046f, i * .617f);
            }
        // 有三组控制点时，左右鬓角各自使用对应的位移和旋转。后半圈沿耳后落下，
        // 前半圈贴近颊侧。细发与主束错开，避免侧面看到头套和发梢之间的间隙。
        if (bundles.Children.size() >= 3)
            for (int j = 0; j < 2; ++j)
            {
                float side = j ? -1.f : 1.f;
                auto &sideBundle = ItemAt(bundles, j + 1);
                auto &move = sideBundle.Get("moveRate");
                float spread = .31f * Slider(move, 0);
                float drop = .47f * Slider(move, 1);
                float tilt = .48f * Slider(sideBundle.Get("rotRate"), 0);
                for (int i = 0; i < 28; ++i)
                {
                    float t = i / 27.f, phase = i * 2.39996f + side;
                    float bow = .065f * std::sin(phase);
                    float x = side * (1.14f + spread + bow - .21f * t * t);
                    float z = .67f - 1.34f * t + .047f * std::cos(phase);
                    hair.Lock(std::array{Vector3{part, 1.04f, z * .76f},
                                         Vector3{x * .59f, .95f + bow, z * .87f},
                                         Vector3{x, .46f, z}, Vector3{x * 1.14f, -.025f, z + .02f},
                                         Vector3{x * 1.06f, -.42f + bow, z - .05f},
                                         Vector3{x * .92f, -.75f + drop * .35f, z - .21f + tilt * .5f},
                                         Vector3{x * (.86f + bow), -.97f + drop + bow + .16f * t, z - .34f + tilt}},
                              {side, 0, z}, i % 2 ? .018f : .158f, i % 2 ? .007f : .047f, phase);
                }
            }
        // 分缝两侧的短束在额头前交错，从发帽内侧生长，发尾停在眼睑上方。
        // 厚度按束数递减，前后两层的间隙能露出眉毛和额头。
        for (float side : {-1.f, 1.f})
            for (int i = 0; i < 26; ++i)
            {
                float t = i / 25.f;
                float phase = i * 2.39996f + side;
                float sweep = .052f * std::sin(phase);
                float tip = .35f + length * .33f + .061f * std::cos(phase) - .068f * t;
                float x = side * (.09f + .86f * t);
                float depth = 1.019f - .31f * t * t + .046f * std::sin(phase);
                float curl = part * .41f - .144f + sweep;
                hair.Lock(std::array{Vector3{part, .96f, .21f}, Vector3{part + x * .14f, .96f + sweep, .56f},
                                     Vector3{part + x * .37f, .81f, depth - .14f},
                                     Vector3{part + x * .54f, .61f, depth + .008f},
                                     Vector3{part * .7f + x * .79f + sweep, .43f + sweep, depth + .036f},
                                     Vector3{x + curl, tip, depth + .025f}},
                          {side * t, 0, 1}, i % 3 == 0 ? .059f : .012f, i % 3 == 0 ? .015f : .006f, phase);
            }
        hair.Publish(renderer, rig, parameters, "parted_fringe");
    }

    void BuildLayeredHair(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                          const Parameter &parameters, bool fringe, bool rootsOnly)
    {
        HairMesh hair(skull);
        hair.Cap(rootsOnly);
        auto &bundles = parameters.Get("dictBundle");
        auto &adjustment = ItemAt(bundles, 0);
        float length = bundles.Children.size() == 1 ? 1.25f : 2.71f;
        length *= 1 + .30f * Slider(adjustment.Get("moveRate"), 1);
        float turn = .26f * Slider(adjustment.Get("rotRate"), 0);
        int attachment = rig.BackHair >= 0 ? rig.BackHair : Rig::HairRoot;
        if (!rootsOnly && bundles.Children.size() == 2)
        {
            // 双束后发的两侧允许独立移动。沿肩外侧垂落，发梢绕开后腰，分束的起点始终留在头骨上。
            for (int j = 0; j < 2; ++j)
            {
                auto &bundle = ItemAt(bundles, j);
                auto &move = bundle.Get("moveRate");
                auto &rot = bundle.Get("rotRate");
                float side = j ? -1.f : 1.f;
                float x = side * .84f + .39f * Slider(move, 0);
                float y = .58f + .62f * Slider(move, 1);
                float z = -.73f + .33f * Slider(move, 2);
                float swing = .77f * Slider(rot, 2), pitch = 1.1f * Slider(rot, 0);
                for (int i = 0; i < 23; ++i)
                {
                    float u = (i - 11) / 11.f;
                    float phase = i * 2.4f + side;
                    float ripple = .16f * std::cos(phase);
                    float spread = side * (.65f * u + ripple);
                    float end = y - 8.36f + .63f * u * u + .90f * ripple;
                    hair.Lock(
                        std::array{Vector3{side * .54f, .53f, -.54f}, Vector3{x + .14f * spread, y, z},
                                   Vector3{x + .24f * spread + side * .43f, y + .18f + ripple, z - .64f},
                                   Vector3{x + .42f * spread + side * .68f, y - .71f, z - 1.f + ripple},
                                   Vector3{x + .69f * spread + side * .76f, y - 2.5f, z - .91f + pitch + ripple},
                                   Vector3{x + .78f * spread + side * 1.28f + swing, end + 3.f, z - 1.2f + pitch},
                                   Vector3{x + spread + side * 1.96f + swing, end + 1.49f, z - 1.38f + ripple},
                                   Vector3{x + spread * .86f + side * 1.77f + swing, end + .42f, z - 1.28f + pitch},
                                   Vector3{x + spread * .56f + side * 1.25f + swing, end, z - 1.01f + pitch}},
                        {side * .7f, 0, -1}, .154f - .045f * u * u, .073f, phase, attachment);
                }
            }
        }
        if (!rootsOnly && bundles.Children.size() == 1)
        {
            // 单束式后发在颈后汇合。用分束的位移与转角控制收束位置和垂落方向，
            // 发尾沿背部外侧向后弯，避免与肩胛或衣领重叠。
            auto &move = adjustment.Get("moveRate");
            auto &rot = adjustment.Get("rotRate");
            float anchor = -.44f + .47f * Slider(move, 1);
            float depth = -1.16f + .31f * Slider(move, 2);
            float lateral = .37f * Slider(move, 0);
            float sweep = .75f * Slider(rot, 2);
            for (int i = 0; i < 13; ++i)
            {
                float u = (i - 6) / 6.f;
                float ripple = .065f * std::cos(4.3f * i);
                float x = lateral + .21f * u;
                float tail = anchor - 1.82f + .34f * std::abs(u) + ripple + .36f * turn;
                hair.Lock(std::array{Vector3{.47f * u, .29f, -.85f}, Vector3{x, anchor, depth + ripple},
                                     Vector3{x + .10f * sweep, anchor - .38f, depth - .19f + ripple},
                                     Vector3{x + .39f * sweep, anchor - .82f, depth - .26f + turn},
                                     Vector3{x + .68f * sweep + ripple, tail + .39f, depth - .50f + turn + ripple},
                                     Vector3{x * 1.46f + sweep + ripple, tail, depth - .42f + turn + ripple}},
                          {0, 0, -1}, .077f + .026f * (1 - std::abs(u)), .038f, i * .231f, attachment);
            }
        }
        if (!rootsOnly)
            for (float sign : {-1.f, 1.f})
            {
                for (int i = 0; i < 24; ++i)
                {
                    bool outer = i >= 13;
                    float t = (i - (outer ? 12.46f : .0f)) / (outer ? 11.f : 12.45f);
                    float a = 1.02f + t * (Pi - 1.02f), x = sign * std::sin(a), z = std::cos(a);
                    float phase = i * 2.39f + sign;
                    float lift = (outer ? .12f : .05f) + .052f * std::sin(phase);
                    float tip = length * (outer ? .62f : 1.f) + .21f * std::sin(phase);
                    if (z > 0)
                        tip *= 1.f - .24f * Smooth(z * 1.9f);
                    float sweep = .29f * std::cos(phase) + turn;
                    auto radial = [=](float radius, float y, float extra = 0.f)
                    {
                        return Vector3{x * radius, y, z * radius + extra};
                    };
                    hair.Lock(std::array{radial(.026f, 1.074f), radial(.53f, .91f + lift),
                                         radial(.98f + lift, .53f + lift), radial(1.17f + lift, .07f, -.03f),
                                         radial(1.17f + lift + .33f * sweep, -.39f, -.06f),
                                         radial(1.03f + lift + .51f * sweep, -.71f * tip, -.24f),
                                         radial(.78f + sweep, -tip, -.43f + sweep)},
                              {x, 0, z}, outer ? .193f : .222f, outer ? .046f : .079f, phase, attachment);
                }
                if (!fringe)
                    continue;
                for (int i = 0; i < 6; ++i)
                {
                    float t = i / 5.f, x = sign * (.71f + .285f * t);
                    float drift = .082f * std::cos(i * 2.8f + sign);
                    float curl = Smooth((t - .31f) * 1.73f);
                    hair.Lock(std::array{Vector3{.02f * sign, 1.02f, .10f},
                                         Vector3{.27f * sign, 1.08f + .065f * t, .54f - .17f * t},
                                         Vector3{.83f * x, .86f, .89f - .29f * t},
                                         Vector3{1.05f * x, .45f, .94f - .24f * t},
                                         Vector3{1.23f * x, .05f, .91f - .26f * t},
                                         Vector3{(1.14f + drift) * x, -.24f - .47f * t, .93f - .32f * t},
                                         Vector3{(.94f + .08f * t + drift) * x, -.335f - .60f * t, .96f - .20f * t},
                                         Vector3{(.79f + .19f * t + .39f * curl + drift) * x, -.36f - .76f * t + drift,
                                                 .96f - .19f * t - .13f * curl}},
                              {sign * .52f, 0, 1}, .205f - .064f * t, .072f, i * .317f);
                }
                if (bundles.Children.empty() && parameters.Int("id") > 0)
                    continue;
                // 由发际线向前分束。分缝附近顺着鼻梁落下，外侧发梢连续绕向鬓角。
                // 在两束之间增加少量细发丝，避免大截面突然转向并在额头出现平切面。
                for (int i = 0; i < 9; ++i)
                {
                    bool fine = i >= 5;
                    float t = (fine ? i - 4.5f : float(i)) * .25f;
                    float x = sign * (.034f + .74f * Smooth(t) + .245f * t);
                    float peak = .377f * std::sin(Pi * t);
                    float sway = .034f * std::cos(i * 5.1f + sign);
                    float sweep = -.135f * (1 - t) + sway + .027f * sign * t;
                    float tip = -.039f + peak - .36f * t * t + sway;
                    float depth = (fine ? 1.19f : 1.125f) - .32f * t * t;
                    hair.Lock(std::array{Vector3{sign * .023f, 1.035f, .18f},
                                         Vector3{.40f * x + .034f, 1.153f + .031f * t + sway, .57f - .12f * t},
                                         Vector3{.64f * x + .068f, .87f + .043f * t, .90f - .18f * t},
                                         Vector3{.81f * x + .105f, .55f + .27f * peak, depth - .052f},
                                         Vector3{.96f * x + .026f, .29f + .56f * peak, depth + .024f},
                                         Vector3{1.16f * x + sweep * .47f, .164f + .67f * tip, depth + .015f},
                                         Vector3{1.23f * x + sweep, tip - (fine ? .07f : 0.f), depth - .06f * t}},
                              {x * .52f, 0, 1}, fine ? .019f : .226f, fine ? .008f : .030f, .45f * i);
                }
                hair.Lock(std::array{Vector3{sign * .05f, 1.036f, .32f}, Vector3{sign * .48f, 1.115f, .53f},
                                     Vector3{sign * .85f, .79f, .65f}, Vector3{sign * 1.14f, .37f, .58f},
                                     Vector3{sign * 1.39f, .21f, .43f}},
                          {sign * .61f, 0, .6f}, .112f, .042f, .34f);
            }
        hair.Publish(renderer, rig, parameters, rootsOnly ? "hair_roots" : "layered_hair");
    }
}
