#include "Character/IndependentHair.h"
#include "Animation/Animation.h"
#include "Character/IndependentAppearance.h"
#include "Character/IndependentWearable.h"
#include "Common/Core.h"
#include <algorithm>
#include <bitset>
#include <cfloat>
#include <cmath>
#include <numbers>
#include <set>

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
        std::shared_ptr<GpuTextureData> Strands(const Parameter &parameters, const GpuTextureData *strands,
                                                bool layered)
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
            float lightness = std::min({base.x, base.y, base.z});
            float pale = strands ? 0.f : Smooth((lightness - .19f) / .45f);
            float lift = .254f - .113f * Smooth((lightness - .66f) / .16f);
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
                    float scale = .737f + lift * pale + .042f * broad + .064f * fine + .108f * filament -
                                  (.22f - .104f * pale) * tips;
                    if (strands)
                        scale += .215f;
                    if (layered)
                    {
                        float mid = Smooth(lightness * 8.f) * (1 - Smooth((lightness - .24f) * 2.f));
                        scale *= .974f - .057f * pale - .217f * mid + .059f * broad + .054f * fine;
                    }
                    auto pixel = result->Bytes.data() + 4 * (y * result->Width + x);
                    auto channel = [&](float Vector4::*field)
                    {
                        float c = std::lerp(base.*field, root.*field, dark);
                        c = std::lerp(c, end.*field, tips);
                        float maxColor = std::max({base.x, base.y, base.z});
                        float pigment = std::max(.0f, c - (.21f - .26f * pale) * std::max(.0f, maxColor - c));
                        float sheen = .07f * Smooth((.24f - maxColor) * 5.f);
                        return uint8_t(std::clamp((.014f + pigment + sheen) * scale, .0f, 1.f) * 255 + .5f);
                    };
                    pixel[0] = channel(&Vector4::x);
                    pixel[1] = channel(&Vector4::y);
                    pixel[2] = channel(&Vector4::z);
                    float coverage = layered ? Smooth((1.009f - t + .061f * fine + .077f * filament) * 3.02f)
                                             : Smooth((1.08f - t + .13f * filament) * 13);
                    pixel[3] = uint8_t(255 * coverage);
                }
            }
            return result;
        }

        struct HairMesh
        {
            std::vector<Vertex> Vertices;
            std::vector<unsigned> Triangles;
            std::vector<uint8_t> Fringe;
            Vector3 Center, Radius;
            std::array<float, 24> Scalp{};
            bool Layered = false;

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

            void Cap(bool rootsOnly, bool lining = false, bool tied = false, bool gathered = false,
                     bool cropped = false)
            {
                constexpr int Sides = 96, Rows = 23;
                for (int j = 0; j <= Rows; ++j)
                    for (int i = 0; i <= Sides; ++i)
                    {
                        float u = float(i) / Sides, v = float(j) / Rows, a = 2 * Pi * (u - .5f);
                        float end = .91f + 1.41f * Smooth((std::abs(a) - .42f) * .62f);
                        if (lining)
                            end = .51f + 1.22f * Smooth((std::abs(a) - .63f) * .56f);
                        else if (rootsOnly)
                        {
                            // 其他槽的随卡发束已经覆盖前额。发根从耳廓上方经过，在耳后降至枕骨下缘。
                            float side = Smooth((std::abs(a) - .54f) * 1.36f);
                            float nape = Smooth((std::abs(a) - 1.69f) * 3.32f);
                            end = .831f + .448f * side + .409f * nape;
                            end += .021f * std::sin(23.f * a) * side + .038f * Smooth((std::abs(a) - 2.f) * 2.f);
                        }
                        if (cropped)
                        {
                            // 短发的内衬只覆盖枕骨，发尾由独立曲线决定。
                            float nape = Smooth((std::abs(a) - 1.34f) * 1.08f);
                            end -= (.32f + .041f * std::sin(21 * a)) * nape;
                        }
                        if (tied)
                            end = .91f + .60f * Smooth((std::abs(a) - .46f) * .94f) +
                                  .43f * Smooth((std::abs(a) - 1.59f) * .77f);
                        if (gathered)
                        {
                            // 扎起的发根在耳上绕开耳廓。靠近颈后的部分下移，保持枕骨处的遮盖。
                            float side = Smooth((std::abs(a) - .64f) * 1.31f);
                            float nape = Smooth((std::abs(a) - 1.69f) * 1.42f);
                            end += side * (.19f * nape - .156f);
                        }
                        float t = std::lerp(.001f, end, v);
                        Vector3 n{std::sin(a) * std::sin(t), std::cos(t), std::cos(a) * std::sin(t)};
                        auto shape = rootsOnly ? Vector3{1.076f, 1.030f, 1.118f} : Vector3{1.098f, 1.055f, 1.095f};
                        if (lining)
                            shape = {.99f, .994f, 1.012f};
                        if (gathered)
                        {
                            shape.x += .053f;
                            shape.y += .094f;
                            shape.z += .042f;
                        }
                        auto p = Product(Radius, Product(n, shape) + Vector3{0, .025f, -.032f});
                        if (tied)
                        {
                            float taper = Smooth((.26f - n.y) * 1.58f);
                            p.x *= 1 - taper * .15f;
                            p.z *= 1 - taper * .19f;
                        }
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
                        if (lining)
                        {
                            // 内衬下缘向颈后收拢并逐渐隐入发束，不在辫子下方形成水平色带。
                            float fade = Smooth((v - .72f) * 3.58f) * Smooth((.27f - n.z) * 1.7f);
                            p.x *= 1 - .064f * fade;
                            p.z *= 1 - .157f * fade;
                        }
                        if (rootsOnly && !lining)
                        {
                            float bend = Smooth((v - .80f) * 5.f) * Smooth((std::abs(a) - .78f) * 1.9f);
                            p.x *= 1 - .158f * bend;
                            p.z *= 1 - .119f * bend;
                            p.y += .019f * bend;
                            // 扎起的发丝从后颈斜向发顶汇聚。将切向纹路和外轮廓分开计算。
                            u += .072f * std::sin(a) * Smooth(v) + .016f * std::sin(2.f * a) * v;
                        }
                        Add(Center + p, n, {u * 5, v * (lining ? 1.035f : .80f)}, Sides + 1, i && j);
                    }
            }

            // 由连续三次曲线扫掠出扁椭圆截面，发梢变细。法向跟随曲线，侧面与背面也有体积。
            template <size_t N>
            void Lock(const std::array<Vector3, N> &control, Vector3 facing, float width, float thickness, float phase,
                      int attachment = -1, bool followCurve = false, float endWidth = 0, float fringe = 0,
                      float textureLength = 1)
            {
                size_t first = Vertices.size();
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
                    if (followCurve)
                        across = tangent;
                    auto normal = Unit(Cross(direction, tangent), facing);
                    // 长发保留中段的束宽，最后一段才逐渐收尖。短刘海仍从眉弓前开始减薄。
                    float fall = N > 6 && attachment >= 0 ? t * t * t * t : t * t;
                    float scale =
                        (.31f + .69f * Smooth(t * 4.3f)) * (.009f + .991f * std::pow(std::max(.0f, 1 - fall), .91f));
                    scale = std::lerp(scale, 1.f, endWidth * Smooth((t - .36f) * 1.7f));
                    for (int j = 0; j <= Sides; ++j)
                    {
                        float a = 2 * Pi * j / Sides, x = std::cos(a), y = std::sin(a);
                        auto delta = tangent * (width * x) + normal * (thickness * y);
                        auto n = Unit(tangent * (.38f * x) + normal * y, normal);
                        Add(p + delta * (scale * Radius.x), n, {phase + x * .133f, t * textureLength}, Sides + 1, i && j, attachment);
                    }
                }
                if (fringe > 0)
                {
                    Fringe.resize(first);
                    Fringe.resize(Vertices.size(), uint8_t(std::clamp(fringe, 0.f, 1.f) * 255 + .5f));
                }
            }

            template <class Path> void Braid(Path path, float width, float turns)
            {
                // 三束的横向运动错开 120 度，深度每圈交替两次。每一处交叉都有一束在上，一束在下。
                constexpr int Steps = 120, Sides = 12;
                auto centerline = [&](float t)
                {
                    return Center + Product(path(std::clamp(t, 0.f, 1.f)), Radius);
                };
                for (int strand = 0; strand < 3; ++strand)
                {
                    for (int i = 0; i <= Steps; ++i)
                    {
                        float t = float(i) / Steps;
                        auto center = centerline(t);
                        auto direction = Unit(centerline(t + .002f) - centerline(t - .002f), {0, -1, 0});
                        auto side = Unit(Cross(center - Center, direction), {1, 0, 0});
                        auto facing = Unit(Cross(direction, side), {0, 0, 1});
                        float twist = 2 * Pi * (turns * t + strand / 3.f);
                        float radius =
                            width * Radius.x * (.38f + .62f * Smooth(t * 5)) * (.045f + .955f * Smooth((1 - t) * 3.7f));
                        auto p =
                            center + side * (radius * std::cos(twist)) + facing * (.47f * radius * std::sin(2 * twist));
                        float rate = 2 * Pi * turns * radius;
                        auto along =
                            Unit(centerline(t + .005f) - centerline(t - .005f) +
                                     (facing * (.94f * std::cos(2 * twist)) - side * std::sin(twist)) * (rate * .01f),
                                 direction);
                        auto axis = Unit(Cross(facing, along), side);
                        auto normal = Unit(Cross(along, axis), facing);
                        for (int j = 0; j <= Sides; ++j)
                        {
                            float a = 2 * Pi * j / Sides;
                            auto n = axis * std::cos(a) + normal * std::sin(a);
                            Add(p + n * (radius * .51f), n, {strand * .33f + .13f * std::cos(a), t}, Sides + 1, i && j);
                        }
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
                if (!Fringe.empty())
                {
                    // 第二个流只记录刘海的透光系数。保留主流的 UV、切线和骨骼，发根、后发为零。
                    Fringe.resize(Vertices.size());
                    mesh->StreamOffsets.push_back(int(mesh->VertexBytes.size()));
                    mesh->StreamStrides.push_back(1);
                    mesh->Channels.push_back({5, 1, 0, 2, 1});
                    mesh->VertexBytes.insert(mesh->VertexBytes.end(), Fringe.begin(), Fringe.end());
                }
                mesh->Validate();
                renderer.Diffuse = Strands(parameters, strands, Layered);
                auto material = std::make_shared<GpuMaterialData>();
                material->Name = name;
                material->Colors["_Color"] = {1, 1, 1, 1};
                SetHairFinish(*material, parameters);
                if (name == "layered_hair" || name == "independent_fringe" || name == "parted_fringe")
                    material->Floats["IndependentLocks"] = Fringe.empty() ? 1.f : 2.f;
                renderer.Materials.push_back(std::move(material));
            }
        };

        // 单束短发在颈后收窄。把下层鬓发和上层短发分别沿头围铺开，避免整圈垂到肩上。
        void SweptBob(HairMesh &hair, int attachment, const Parameter &bundle)
        {
            auto &move = bundle.Get("moveRate");
            auto &rotation = bundle.Get("rotRate");
            // 连在一处的短发只调整后颈处的分束，发根和刘海仍然贴合头围。
            float shift = .22f * Slider(move, 0) + .16f * Slider(rotation, 2);
            float drop = .27f * Slider(move, 1);
            float reach = .17f * Slider(move, 2) + .20f * Slider(rotation, 0);
            // 在头围坐标中调整曲线而非拉伸已生成的顶点，保留发束截面及其切线。
            auto frame = [](Vector3 p)
            {
                float side = Smooth((std::abs(p.x) - .49f) / .47f);
                float center = 1 - Smooth((std::abs(p.x) - .30f) / .32f);
                float crown = Smooth((p.y - .21f) / .49f);
                float end = 1 - Smooth((p.y + .96f) / .66f);
                float front = Smooth((p.z - .11f) / .56f);
                float behind = 1 - Smooth((p.z + .65f) / .59f);
                float cheek = side * front * Smooth((p.y + .82f) / .37f) * (1 - crown);
                float bang = center * front * (1 - crown);
                float nape = behind * (1 - crown);
                p.x *= 1.021f + .11f * bang - .153f * end * (1 - behind) + .108f * nape +
                       .081f * (1 - front - behind) * (1 - end);
                p.x += .027f * bang - .062f * cheek * std::copysign(1.f, p.x);
                p.y += .027f * p.y - .011f - .052f * bang - .082f * cheek + .15f * end * (1 - behind) - .049f * nape;
                p.z -= .041f * bang + .035f * cheek + .067f * end * (1 - behind) + .061f * nape;
                return p;
            };
            auto lock = [&](auto path, Vector3 normal, float width, float thickness, float phase,
                            int joint = -1, bool follow = false)
            {
                for (auto &p : path)
                    p = frame(p);
                hair.Lock(path, normal, width, thickness, phase, joint, follow);
            };
            for (float side : {-1.f, 1.f})
            {
                for (int layer = 0; layer < 2; ++layer)
                    for (int i = 0; i <= 11; ++i)
                    {
                        float t = (i + .31f * layer) / 11.f;
                        float phase = 2.38f * i + 4.61f * layer + side;
                        float q = std::cos(phase), wave = std::sin(phase);
                        float a = std::lerp(1.133f, Pi, t);
                        float curl = .32f * wave + .078f + .146f * layer;
                        auto polar = [side](float theta, float radius, float height)
                        {
                            return Vector3{side * std::sin(theta) * radius, height,
                                           std::cos(theta) * radius * .90f - .056f};
                        };
                        float front = Smooth((.32f - t) * 4.2f);
                        float nape = Smooth((t - .18f) * 2);
                        float lift = .068f * q + .116f * layer;
                        float end = -.61f - (.642f + drop) * nape - .115f * front + .34f * layer + .151f * wave;
                        float spread = 1.064f + .187f * layer - .434f * nape - .336f * front;
                        float bend = .486f * (1 - .49f * front) * q;
                        lock(std::array{polar(a - bend, .10f, 1.07f),
                                             polar(a - bend, .53f, 1.12f + lift * .47f),
                                             polar(a - .51f * bend, .974f, .808f + lift),
                                             polar(a - bend * .24f, 1.208f + lift, .49f),
                                             polar(a, 1.242f + lift, .15f),
                                             polar(a + curl * .42f, 1.138f + lift, end * .36f),
                                             polar(a + curl + .46f * shift * nape, spread + .069f * q, end * .84f),
                                             polar(a + curl + .091f * q + shift * nape, spread + .21f * wave + reach * nape, end)},
                                  {side * std::sin(a), 0, std::cos(a)}, .195f + .055f * q, .072f + .019f * wave,
                                  phase, attachment, true);
                    }
                // 颈侧的长发从耳朵后侧掠过，发尖在衣领上方翻向外侧。
                for (int i = 0; i < 5; ++i)
                {
                    float t = i / 4.f, q = std::cos(2.4f * i + side);
                    float z = .414f - .416f * t;
                    float end = -1.113f + .28f * t + .142f * q;
                    float spread = .96f - .32f * t;
                    lock(std::array{Vector3{side * .71f, .49f, z}, Vector3{side * 1.029f, .13f, z},
                                         Vector3{side * 1.098f, -.21f, z + .059f},
                                         Vector3{side * .788f, -.55f, z + .01f},
                                         Vector3{side * (.664f + .066f * q), end * .75f, z + .122f},
                                         Vector3{side * (spread - .062f), end * 1.13f, z + .147f},
                                         Vector3{side * (spread + .13f), end, z + .10f}},
                              {side, 0, .52f}, .103f - .036f * t, .051f, q, attachment, true);
                }
                // 耳后的次级发束与颈侧长发之间保留空隙，发尖弯向外侧。
                for (int i = 0; i < 4; ++i)
                {
                    float v = i / 3.f;
                    float k = i * 2.37f + side;
                    float z = -.49f + .54f * v, h = -.96f + .16f * std::sin(k);
                    auto at = [=](float x, float y, float dz)
                    {
                        return Vector3{side * x, y, z + dz};
                    };
                    lock(std::array{at(.59f, .79f, .11f), at(1.02f, .594f, .05f), at(1.28f, .22f, .03f),
                                    at(1.33f, -.218f, -.056f), at(1.26f - .168f * v, -.633f, .0f),
                                    at(1.086f - .17f * v, h, .08f), at(.879f - .14f * v, h + .03f, .14f)},
                         {side, 0, -.34f}, .06f + .057f * v, .042f, k, attachment, true);
                }
                // 太阳穴附近向外翘起一层，再用从分缝到面颊的内卷发束包住发际。
                for (int i = 0; i < 5; ++i)
                {
                    float t = i * .25f;
                    float x = side * (1.253f + .087f * t), z = .24f - .12f * t;
                    float end = -.06f + .035f * t + .013f * side;
                    lock(std::array{Vector3{.07f * side, 1.09f, .26f},
                                         Vector3{x * .39f, 1.059f, .51f}, Vector3{x * .74f, .79f, .533f},
                                         Vector3{x * .89f, .53f, .453f}, Vector3{x * .97f, .23f, z + .132f},
                                         Vector3{x * 1.08f, end, z}, Vector3{x * 1.311f, end - .021f, z - .233f}},
                              {side, 0, .38f}, .212f - .114f * t, .046f, .164f * i, -1, true);
                }
                for (int i = 0; i < 7; ++i)
                {
                    float t = i / 6.f, q = std::cos(2.36f * i + side);
                    float x = side * (.651f + .497f * t);
                    float z = .841f - .38f * t + .031f * q;
                    float end = -.123f - .081f * t + .023f * q;
                    lock(std::array{Vector3{.036f * side, 1.095f, .44f},
                                         Vector3{x * .47f, 1.14f - .036f * t, .61f},
                                         Vector3{x * .843f, .897f, .779f - .125f * t},
                                         Vector3{x, .514f, z + .118f}, Vector3{x * 1.111f, .181f, z + .03f},
                                         Vector3{x * .947f, -.039f, z - .036f},
                                         Vector3{x * (.785f + .066f * q), end, z - .028f}},
                              {side * .68f, 0, 1}, .19f - .076f * t, .062f, i * .287f, -1, true);
                }
            }

            for (int i = 0; i < 5; ++i)
            {
                float u = .25f * i;
                lock(std::array{Vector3{-.27f, 1.016f, -.52f}, Vector3{-.63f, .807f, -.936f},
                                     Vector3{-.79f, .464f, -1.072f},
                                     Vector3{-.535f - .266f * u, .113f, -1.242f + .119f * u},
                                     Vector3{-.263f - .417f * u, -.164f, -1.21f + .063f * u},
                                     Vector3{.064f - .534f * u, -.405f, -1.046f}},
                          {-.274f, 0, -1}, .157f, .046f, i * .173f, attachment, true);
            }

            // 两片交叠的斜刘海从中央向眉弓收拢。用额头的弧度控制厚度，侧看时露出鼻尖。
            lock(std::array{Vector3{0, 1.06f, .362f}, Vector3{0, .91f, .683f},
                                 Vector3{-.045f, .704f, .876f}, Vector3{-.068f, .426f, .953f},
                                 Vector3{-.093f, .175f, .951f}, Vector3{-.122f, -.003f, .932f}},
                      {0, 0, 1}, .302f, .069f, .09f);
            for (int i = 0; i <= 10; ++i)
            {
                float t = i * .1f, q = std::sin(2.1f * i);
                float x = .068f + .302f * t;
                float end = .084f - .366f * t + .027f * q;
                float z = 1.068f + .027f * q + .023f * t;
                float tip = -.021f + .047f * q + .129f * t * t * t;
                lock(std::array{Vector3{-.036f, 1.08f, .39f}, Vector3{x * .67f, 1.189f + .022f * q, .62f},
                                     Vector3{x, .904f, .834f}, Vector3{x * .862f, .614f, z},
                                     Vector3{x * .61f, .356f, z + .023f},
                                     Vector3{(.134f - .196f * t) + .021f * q, .122f + .122f * t * t, z - .052f},
                                     Vector3{end, tip, z - .146f}},
                          {0, 0, 1}, .158f - .026f * q, .054f, i * .373f, -1, true);
            }
            for (int i = 0; i < 7; ++i)
            {
                float t = i / 6.f, q = std::sin(2.1f * i);
                float x = -.109f - .449f * t, end = -.077f - .427f * t;
                float z = 1.038f + .032f * q - .128f * t;
                lock(std::array{Vector3{.03f, 1.134f, .32f}, Vector3{x * .544f, 1.162f, .61f},
                                     Vector3{x, .821f, .825f - .075f * t}, Vector3{x * 1.043f, .509f, z},
                                     Vector3{x * .992f, .248f + .118f * t, z - .011f},
                                     Vector3{end, -.022f + .349f * t + .032f * q, z - .095f}},
                          {-.27f, 0, 1}, .169f, .051f, i * .227f, -1, true);
            }
        }

        // 三组控制点分别调节发根与两边的发束。位移的零点取人物卡的编辑范围中对应的原位。
        struct HairAdjustment
        {
            float X, Y, Z, Swing, Pitch;
            explicit HairAdjustment(const Parameter &bundle)
            {
                auto &move = bundle.Get("moveRate");
                auto &rotation = bundle.Get("rotRate");
                X = move.Children.size() >= 1 ? .43f * (Slider(move, 0) + 1.f / 6) : 0.f;
                Y = move.Children.size() >= 2 ? .57f * (Slider(move, 1) + 7.f / 26) : 0.f;
                Z = move.Children.size() >= 3 ? .38f * (Slider(move, 2) + 1.f / 6) : 0.f;
                Swing = .78f * Slider(rotation, 2);
                Pitch = .89f * Slider(rotation, 0);
            }
        };

        void ChinLength(HairMesh &hair, float sign, float fullness, const HairAdjustment &move, int attachment,
                        bool fringe)
        {
            // 从中央分缝向耳后散开。前发单独成型时给刘海留出位置，整头短发则连续包过耳后。
            for (int i = 0; i < 39; ++i)
            {
                bool fine = i >= 21;
                float u = fine ? (i - 20.5f) / 18.f : i / 20.f;
                float phase = i * 2.3874f + sign * 1.17f;
                float angle = std::lerp(fringe ? .994f : 1.074f, Pi, u);
                float x = sign * std::sin(angle), z = std::cos(angle);
                float lift = .035f * std::sin(phase);
                float bulge = .052f * std::cos(phase) + .074f * fine;
                // 蓬松度主要分配在两侧的弧度。单独有刘海时，后发要包过发帽的下缘。
                float length = .426f + .025f * u - .051f * fullness + .099f * std::sin(phase) - move.Y;
                float width = 1.184f + .147f * fullness - .058f * u + bulge;
                float sweep = move.Swing + .095f * std::cos(phase * 1.37f);
                float tip = .732f + .067f * fullness + bulge;
                float crown = .025f, volume = 0;
                if (fringe)
                {
                    length = .794f - .392f * u - .311f * fullness + .074f * std::sin(phase) - move.Y +
                             (.14f * sign - .024f) * Smooth((.55f - u) * 2.3f);
                    width = 1.217f + .089f * fullness - .035f * u + bulge;
                    tip = .814f + .047f * fullness + bulge;
                    crown = (.091f + .039f * sign) * (1 - .55f * u);
                    volume = .158f;
                }
                hair.Lock(std::array{Vector3{.054f * x, 1.119f, .25f * z},
                                     Vector3{(.46f + .53f * volume) * x, 1.121f + crown + lift, .59f * z},
                                     Vector3{(.93f + volume) * x, .871f + crown + lift, .87f * z},
                                     Vector3{(1.13f + .1f * fullness + volume) * x, .40f + lift, 1.11f * z},
                                     Vector3{width * x + move.X, .035f, (1.178f + bulge - .67f * volume) * z + move.Z},
                                     Vector3{(width + .039f) * x + move.X, -.45f * length,
                                             (1.189f + bulge - .88f * volume) * z + move.Z},
                                     Vector3{(1.016f + .059f * fullness + .251f * volume) * x + .46f * sweep + move.X,
                                             -.79f * length, (1.009f - .72f * volume) * z + .34f * move.Pitch + move.Z},
                                     Vector3{tip * x + sweep + move.X, -length, .77f * z + move.Pitch + move.Z}},
                          {x, 0, z}, fine ? .023f : .186f, fine ? .011f : .065f, phase, attachment, false,
                          fringe && !fine ? .12f : 0.f, 0.f, fringe ? 1.f : .921f);
            }
        }

        void Ponytail(HairMesh &hair, const HairAdjustment &move, int attachment)
        {
            for (int i = 0; i < 38; ++i)
            {
                bool fine = i >= 23;
                float phase = i * 2.4f;
                float u = fine ? (i - 30) / 7.5f : (i - 11) / 11.f;
                float x = .521f * u + move.X - .636f;
                float thick = .19f * std::sin(phase) - .09f * fine;
                float z = -1.477f + move.Z + thick;
                float end = -1.40f + move.Y + .24f * std::sin(phase) + .11f * u;
                hair.Lock(std::array{Vector3{.13f * u, .72f, -.63f}, Vector3{.39f * x, 1.081f, -.822f},
                                     Vector3{.82f * x, 1.191f + move.Y + thick * .41f, -1.07f + thick * .38f},
                                     Vector3{x, .915f + move.Y, z + .062f},
                                     Vector3{x, .31f, z}, Vector3{x - .063f, -.41f, z - .039f + move.Pitch * .29f},
                                     Vector3{x - .15f, -1.17f, z - .06f + move.Pitch * .74f},
                                     Vector3{1.05f * x - .57f + move.Swing, end + .11f, z - .137f + move.Pitch}},
                          {0, 0, -1}, fine ? .028f : .155f, fine ? .012f : .081f, phase, attachment, true);
            }
        }

        void CurledTail(HairMesh &hair, float sign, const HairAdjustment &move, int attachment)
        {
            // 在扎点先绕出小卷。内外层错开转弯高度和前后深度，避免拐点叠成硬折线。
            for (int i = 0; i < 16; ++i)
            {
                float phi = i * 2.39996f + sign;
                float radius = .368f + .123f * std::cos(phi);
                float lift = .151f * std::sin(phi);
                std::array<Vector3, 9> loop;
                for (size_t j = 0; j < loop.size(); ++j)
                {
                    float t = float(j) / (loop.size() - 1);
                    float a = 2.f * Pi * (.86f * t - .22f);
                    float r = 1.337f + radius * std::sin(a) + .103f * t;
                    loop[j] = {sign * r + move.X, .887f + (.25f + .67f * lift) * std::cos(a) + move.Y,
                               -.527f - .361f * t + .26f * std::sin(a) + move.Z};
                }
                hair.Lock(loop, {sign * .45f, 0, -1}, i % 3 ? .037f : .012f, .016f, phi, attachment, true);
            }
            for (int i = 0; i < 44; ++i)
            {
                bool fine = i >= 26;
                float phase = 2.4f * i + sign;
                float u = fine ? (i - 25.5f) / 18.f : i / 25.f;
                float drift = .164f * std::sin(phase);
                float arc = .75f * Smooth((u - .22f) * 2.15f) + .25f * u + .059f * std::sin(phase * .5f);
                float x = sign * (1.341f + .345f * u + drift) + move.X;
                float y = .72f + move.Y + drift;
                float z = -.681f + move.Z + drift;
                float radius = 1.773f + 1.705f * arc + .122f * fine;
                float depth = -1.17f - .49f * arc + move.Z + drift;
                float drop = -1.99f + move.Y + drift - .28f * u;
                float bend = -.781f + move.Y + .9f * drift + .034f * arc;
                auto point = [&](float r, float height, float d)
                {
                    return Vector3{sign * r + move.X + move.Swing, height, d + move.Pitch};
                };
                hair.Lock(std::array{Vector3{.62f * sign, .52f, -.37f},
                                     Vector3{1.03f * sign, .78f, -.57f},
                                     Vector3{x, y + .05f, z}, Vector3{x - .06f * sign, y - .29f, z - .05f},
                                     Vector3{x + sign * (.16f * arc - .095f), y - .69f, z - .17f},
                                     point(1.435f + .407f * arc, bend + .425f, depth + .476f),
                                     point(radius - .57f, bend + .209f, depth + .073f),
                                     point(radius, bend, depth - .24f),
                                     point(radius - .35f, bend - .323f, depth + .099f),
                                     point(1.11f + .95f * arc, bend - .706f, depth + .422f),
                                     point(.51f + .67f * u, drop, depth + .44f),
                                     point(.86f + .69f * u, drop - .16f, depth + .03f),
                                     point(1.68f + .53f * u, drop + .18f, depth - .49f),
                                     point(2.08f + .39f * u, drop - .027f, depth - .57f),
                                     point(1.87f + .51f * u, drop - .44f, depth - .29f)},
                          {sign * .55f, 0, -1}, fine ? .013f : .081f, fine ? .007f : .039f, phase, attachment, true);
            }
        }

        // 扎发从颈后沿枕骨外侧梳到发结。用贴合头围的连续发束遮住发根，避免各束端点露出锯齿。
        void GatherNape(HairMesh &hair, float sign, const HairAdjustment &root)
        {
            for (int i = 0; i < 31; ++i)
            {
                float u = i / 30.f;
                float angle = 1.19f + 1.967f * u;
                float x = sign * std::sin(angle), z = std::cos(angle);
                float phase = i * 2.394f + sign;
                float flare = .031f * std::cos(phase);
                float temple = 1 - Smooth(u * 2.41f);
                float nape = Smooth((u - .255f) * 2.34f);
                float edge = .21f + .034f * temple - .483f * nape;
                float sweep = sign * (.62f + .26f * temple) + .23f * root.X;
                float width = 1.154f + .87f * flare;
                hair.Lock(std::array{Vector3{.641f * x, edge + .116f, .64f * z},
                                     Vector3{.954f * x, edge, .983f * z},
                                     Vector3{width * x, edge + .104f, (1.147f + flare) * z},
                                     Vector3{(width + .011f) * x, edge + .257f, 1.156f * z - .106f * temple},
                                     Vector3{.831f * x + .225f * sweep, .698f + flare - .21f * nape,
                                             .812f * z - .32f - .092f * temple},
                                     Vector3{.737f * sweep + .13f * x, .894f + flare - .1f * nape,
                                             -.728f - .153f * nape},
                                     Vector3{.37f * sweep + .61f * root.X, 1.01f + .38f * root.Y, -.738f}},
                          {x, .21f, z}, .13f, .046f, phase, -1, true, .245f);
            }
            // 外缘细束交织成辫，随分缝从颈后盘向扎点。
            hair.Braid(
                [=](float t)
                {
                    float a = std::lerp(1.972f, 2.367f, t);
                    float y = -.189f + t * 1.24f;
                    float radius = 1.299f * std::sqrt(std::max(.039f, 1 - y * y * .69f));
                    return Vector3{sign * radius * std::sin(a) + root.X * t * t, y + root.Y * (.29f * t * t),
                                   radius * std::cos(a) - .16f * t};
                },
                .079f, 5.7f);
        }

        void ShapeBundles(HairMesh &hair, const Parameter &bundles, HairShape shape, float fullness, bool fringe,
                          int attachment)
        {
            HairAdjustment root(ItemAt(bundles, 0));
            bool bob = shape == HairShape::Bob, curled = shape == HairShape::TwinCurls;
            if (shape == HairShape::Gathered)
                Ponytail(hair, root, attachment);
            for (int j = 0; j < 2; ++j)
            {
                float sign = j ? -1.f : 1.f;
                HairAdjustment side(ItemAt(bundles, j + 1));
                if (bob)
                    ChinLength(hair, sign, fullness, side, attachment, fringe);
                else if (shape == HairShape::Gathered)
                    GatherNape(hair, sign, root);
                else
                {
                    CurledTail(hair, sign, side, attachment);
                    // 从后颈和两鬓梳向发结，露出耳后。后发的轮廓由分束曲线决定。
                    for (int i = 0; i < 19; ++i)
                    {
                        float u = i / 18.f, a = 1.681f + 1.359f * u;
                        float x = sign * std::sin(a), z = std::cos(a);
                        float lift = .045f * std::sin(i * 3.85f);
                        hair.Lock(std::array{Vector3{.76f * x, .04f - .38f * u, .7f * z},
                                             Vector3{1.08f * x, .175f - .38f * u, 1.11f * z},
                                             Vector3{1.12f * x, .41f - .23f * u, 1.13f * z},
                                             Vector3{sign * (.66f + .31f * x * x), .69f + lift, -.68f + z * .32f},
                                             Vector3{sign * 1.12f, .77f, -.66f}},
                                  {x, 0, z}, .124f, .035f, i * .41f, -1, true);
                    }
                }
                // 鬓发收在下颌或耳垂附近，不让宽发片穿过眼球。
                for (int i = 0; i < 11; ++i)
                {
                    float u = i * .1f, angle = i * 2.36f, offset = .037f * std::cos(angle);
                    bool tied = shape == HairShape::Gathered;
                    float toward = bob ? (fringe ? .729f : .728f) : curled ? .83f : .925f;
                    float x = sign * (toward + (curled ? .21f : tied ? .183f : .248f) * u) + side.X;
                    float z = (bob ? (fringe ? .644f : .658f) : tied ? .649f : .79f) - .29f * u + side.Z;
                    float tip = (curled ? -.15f : bob ? (fringe ? -.81f : -.639f) + .263f * fullness : -.54f) + side.Y + offset;
                    if (bob)
                        tip += .091f * u - .074f * std::sin(angle * 1.58f);
                    else if (!curled)
                        tip += .067f * std::cos(angle * 2.4f) - .061f * u - .048f;
                    hair.Lock(std::array{Vector3{sign * .21f, 1.015f, .16f},
                                         Vector3{sign * .61f, .965f + offset, .48f - .18f * u},
                                         Vector3{.95f * x, .611f, z - .06f},
                                         Vector3{(tied ? 1.024f : 1.12f) * x, .23f, z + .036f},
                                         Vector3{x, .088f + .72f * tip, z + offset},
                                         Vector3{(bob ? (fringe ? .91f : .98f) : tied ? .879f : .79f) * x + side.Swing,
                                             tip, z + side.Pitch + offset}},
                              {sign * .66f, 0, 1}, i % 2 ? .024f : fringe && !curled ? .182f : .161f,
                              i % 2 ? .01f : .058f, angle, -1, false, fringe && !curled ? .13f : .0f);
                }
                // 薄鬓发从额角绕过面颊，主束收至耳前，细丝稍向外翻。
                if (fringe && !curled)
                    for (int i = 0; i < 14; ++i)
                    {
                        float u = i / 13.f, wave = std::sin(i * 2.39f + sign * 1.57f);
                        float y = (bob ? -.51f + .31f * u : -.45f - .16f * u) + .108f * wave + side.Y;
                        float x = sign * ((bob ? .749f : .776f) + .161f * u + .026f * wave) + side.X;
                        float z = (bob ? .688f : .758f) - .204f * u + .041f * wave + side.Z;
                        float tip = bob ? .949f + .17f * u : .984f;
                        hair.Lock(std::array{Vector3{.21f * sign, .991f, .38f},
                                             Vector3{.71f * x, .96f, z * .78f},
                                             Vector3{1.04f * x, .59f, z + .02f},
                                             Vector3{1.07f * x, .286f, z + .084f},
                                             Vector3{1.024f * x, .065f, z + .071f},
                                             Vector3{x * tip, y * .68f, z - .017f},
                                             Vector3{x * (tip + .054f * wave) + side.Swing, y, z - .153f + side.Pitch}},
                                  {sign * .66f, 0, 1}, i % 3 ? .012f : .049f, .009f, i * .426f, -1, true);
                    }
                if (!fringe && !curled)
                    continue;
                // 在向外扫的主束之间加细发。刘海与鬓发在额角交叠，已有独立前发时留出中央位置。
                for (int i = 0; i < 28; ++i)
                {
                    float u = i / 27.f, wave = std::sin(i * 2.39f + sign);
                    bool fine = i % 2;
                    float drift = .034f * wave + .018f * fine;
                    float sweep = curled ? .72f : bob ? -.428f : .242f;
                    float part = (bob || curled ? -.34f : -.12f) * sweep + root.X;
                    float x = sign * (.96f * u + .027f);
                    float z = (curled ? 1.215f : 1.079f) - .32f * u * u + drift + root.Z;
                    if (curled)
                    {
                        float tip = (j ? .521f - .25f * u : .28f + .156f * u) + .58f * drift + root.Y;
                        float reach = .14f * u * u;
                        float flow = j ? -.38f : .93f;
                        float center = part + .79f * x;
                        float end = .88f * x + flow * (1 - u) + root.X + root.Swing;
                        hair.Lock(std::array{Vector3{part, 1.02f, .16f},
                                             Vector3{part + .37f * x, 1.066f + drift, .48f - .13f * u},
                                             Vector3{part + .54f * x, .883f + drift, .873f - .197f * u},
                                             Vector3{center, .68f + drift, z - .183f},
                                             Vector3{std::lerp(center, end, .25f), tip + .166f, z - .051f},
                                             Vector3{std::lerp(center, end, .69f), tip + .004f, z + .018f - reach},
                                             Vector3{end, tip + .087f, z + root.Pitch - reach - .063f}},
                                  {sign * .41f, 0, 1}, fine ? .013f : .089f, fine ? .008f : .024f, i * .39f, -1, true);
                        continue;
                    }
                    // 额前的发丝围绕分缝向两侧梳开，外层弧线略高，避免所有发根在一处汇成尖顶。
                    float crown = bob ? .162f + .044f * sign : .07f;
                    // 同侧主束在根部分散，向分缝内收的细束保留较低弧线，避免发顶出现台阶。
                    crown *= .48f + .52f * Smooth(u * 3.27f);
                    float comb = std::sin(15.f * u + sign);
                    float power = 1 - Smooth((u - .14f) * 1.39f);
                    float openness = (.283f + .717f * power) * (.89f - .105f * comb);
                    if (bob)
                        openness = std::min(1.f, openness * (1.116f + .16f * sign));
                    float arc = sweep + .097f * std::sin(3.8f * u + sign);
                    part += bob ? -.006f : .056f;
                    float rise = std::sin(Pi * u);
                    float center = bob ? .189f + .048f * fullness + .03f * sign : .181f - .004f * sign;
                    bool outer = fine && (i % 3 == 1);
                    float tip = center + (bob ? .043f : .067f) * rise + root.Y +
                                (fine ? .053f : .029f) * wave - (outer ? .064f : .0f);
                    float turn = (bob ? -.072f : .026f) * (1 - u) + (.046f * sign + .031f * comb) * power;
                    float fringeX = x + arc * (1 - u) + turn + root.X + root.Swing;
                    float density = bob ? .112f + .016f * fullness : .102f;
                    z += (outer ? .052f : .005f) - (bob ? .064f : .009f);
                    hair.Lock(std::array{Vector3{part, 1.02f, .16f},
                                         Vector3{part + .37f * x, 1.148f + crown + drift, .48f - .13f * u},
                                         Vector3{part + .76f * x, .92f + .77f * crown + drift, .912f - .212f * u},
                                         Vector3{.86f * x - .199f * arc, .66f + drift, z - .039f},
                                         Vector3{.90f * x + .066f * arc * (1 - u), .401f + (tip - .25f) * .85f, z + .03f},
                                         Vector3{.93f * x + .53f * arc * (1 - u) + .5f * turn, tip + .053f, z + .017f},
                                         Vector3{fringeX + drift, tip - .042f, z - .073f + root.Pitch}},
                              {sign * .45f, 0, 1}, fine ? .014f : density, fine ? .008f : .025f, i * .529f, -1, true, 0, openness);
                    if (fine)
                        continue;
                    // 细束在主刘海前方稍微偏转，发尖的分叉随人物卡中前发弧度一起变化。
                    float fineX = fringeX + .044f * sign + .027f * std::sin(i * 1.58f);
                    hair.Lock(std::array{Vector3{part, 1.047f, .27f},
                                         Vector3{part + .42f * x, 1.161f + crown + drift, .515f - .13f * u},
                                         Vector3{part + .74f * x, .925f + .77f * crown + drift, .935f - .191f * u},
                                         Vector3{.87f * x - .209f * arc, .629f + drift, z + .042f},
                                         Vector3{.918f * x + .059f * arc * (1 - u), tip + .154f, z + .081f},
                                         Vector3{.96f * x + .51f * arc * (1 - u) + .5f * turn, tip + .013f, z + .069f},
                                         Vector3{fineX, tip - .097f + .053f * wave, z - .052f + root.Pitch}},
                              {sign * .46f, 0, 1}, .010f, .006f, .27f + i * .197f, -1, true, 0, .54f * openness);
                }
            }
        }
    }

    namespace
    {
        // 部分组合发型将鬓发和后髻放在同一槽位。仅对完全位于前半球、横跨两鬓的发片做贴合。
        void FitSplitFringe(NativeCharacterScene &scene, Vector3 center, float size, std::stop_token token)
        {
            std::set<GpuMeshData *> bangs;
            center.y += .49f * size;
            for (const auto &r : scene.Renderers)
            {
                if (r->Role != "hair" || r->Slot != 3 || !r->Mesh || !r->Part || r->Part->Prefab.Bundle == "builtin")
                    continue;
                auto &mesh = *r->Mesh;
                if (mesh.VertexCount <= 0 || mesh.VertexBytes.size() != size_t(mesh.VertexCount) * sizeof(Vertex))
                    continue;
                float left = 0, right = 0, low = 0, high = 0, depth = FLT_MAX;
                for (int i = 0; i < mesh.VertexCount; ++i)
                {
                    if ((i & 4095) == 0)
                        CheckCancelled(token);
                    float x = (mesh.Read(0, i, 0) - center.x) / size;
                    float y = (mesh.Read(0, i, 1) - center.y) / size;
                    left = std::min(left, x);
                    right = std::max(right, x);
                    low = std::min(low, y);
                    high = std::max(high, y);
                    depth = std::min(depth, mesh.Read(0, i, 2) - center.z);
                }
                if (depth > 0 && left < -.5f && right > .5f && low < -.46f && high > .44f)
                    bangs.insert(&mesh);
            }
            if (bangs.empty())
                return;

            std::set<GpuMeshData *> fitted;
            for (const auto &r : scene.Renderers)
            {
                if (!r->Mesh || !r->Part || r->Part->Prefab.Bundle == "builtin")
                    continue;
                bool fringe = bangs.contains(r->Mesh.get());
                bool crown = r->Role == "accessory" && r->Part->Parameters.String("parentKey") == "N_Head_top";
                if (!fringe && !crown && (r->Role != "hair" || r->Slot != 0))
                    continue;
                auto &mesh = *r->Mesh;
                if (!fitted.insert(&mesh).second || mesh.VertexBytes.size() != size_t(mesh.VertexCount) * sizeof(Vertex))
                    continue;
                for (int i = 0; i < mesh.VertexCount; ++i)
                {
                    if ((i & 4095) == 0)
                        CheckCancelled(token);
                    auto bytes = mesh.VertexBytes.data() + sizeof(Vertex) * i;
                    Vector3 p;
                    std::memcpy(&p, bytes, sizeof(p));
                    auto q = (p - center) * (1.f / size);
                    if (fringe)
                    {
                        float top = Smooth((q.y + .15f) / 1.34f);
                        float side = Smooth((std::abs(q.x) - .02f) / .5f);
                        float below = Smooth((.39f - q.y) / .53f);
                        p.x += size * q.x * std::lerp(-.018f, .076f, top);
                        p.y -= size * (.116f * Smooth((1.12f - q.y) / 1.01f) + .026f * side);
                        p.z += size * (.024f * (1 - top) + .089f * below);
                    }
                    else if (crown)
                    {
                        float front = size * Smooth((q.z - .53f) / .55f);
                        p.y -= .056f * front;
                        p.z += .018f * front;
                    }
                    else
                        p.z += .062f * size * Smooth((q.z - .02f) / .49f);
                    std::memcpy(bytes, &p, sizeof(p));
                }
            }
        }
    }

    // 同一后发预制件常拆成发丝、发根内衬和发饰。按主发束求一次形变，所有部件共享，
    // 否则短内衬会被当成独立短发抬高，穿出长发的分缝。
    void FitHairCrown(NativeCharacterScene &scene, const GpuMeshData &strands, Vector3 center, float size,
                      std::stop_token token)
    {
        if (strands.VertexCount <= 0 || !(size > 0) || !std::isfinite(size))
            return;
        FitSplitFringe(scene, center, size, token);
        float high = 0, low = FLT_MAX;
        for (int i = 0; i < strands.VertexCount; ++i)
        {
            float y = (strands.Read(0, i, 1) - center.y) / size;
            if (!std::isfinite(y))
                return;
            high = std::max(high, y);
            low = std::min(low, y);
        }
        if (high <= 0)
            return;
        float shortHair = Smooth((low + 1.58f) / .84f);
        float lift = std::clamp(std::lerp(1.69f, 1.77f, shortHair) - high, 0.f, .20f);
        if (lift == 0)
            return;
        for (auto &r : scene.Renderers)
        {
            if (r->Role != "hair" || r->Slot != 0 || !r->Part || r->Part->Prefab.Bundle == "builtin" || !r->Mesh)
                continue;
            auto &mesh = *r->Mesh;
            if (mesh.VertexBytes.size() != size_t(mesh.VertexCount) * sizeof(Vertex))
                continue;
            for (int i = 0; i < mesh.VertexCount; ++i)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                auto bytes = mesh.VertexBytes.data() + sizeof(Vertex) * i;
                Vector3 p;
                std::memcpy(&p, bytes, sizeof(p));
                float y = (p.y - center.y) / size;
                float temple = Smooth((y + .845f) / .89f) * Smooth((1.275f - y) / .48f);
                p.x -= (p.x - center.x) * .17f * lift * temple * shortHair;
                p.y += size * lift * Smooth((y - .354f) / .856f);
                std::memcpy(bytes, &p, sizeof(p));
            }
        }
    }

    // 整件式假发的前缘绕额头转向眉心。发梢越过颧骨后恢复原长，发冠和两鬓各自保留体积。
    // 拆分的发髻、已按多组滑杆调节的发型使用各自的装配逻辑。
    void FitStrandProfile(NativeCharacterScene &scene, Vector3 center, float size, std::stop_token token)
    {
        if (!(size > 0) || !std::isfinite(size))
            return;
        center.y += .49f * size;
        std::set<GpuMeshData *> fitted;
        const bool split = std::any_of(scene.Renderers.begin(), scene.Renderers.end(), [](auto &r)
                                       { return r->Role == "hair" && r->Slot == 3 && r->Mesh; });
        for (auto &r : scene.Renderers)
        {
            if (r->Role != "hair" || r->Slot > 1 || (split && r->Slot == 0) || !r->Part || !r->Mesh ||
                r->Part->Prefab.Bundle == "builtin" || r->Materials.empty() ||
                r->Part->Parameters.Get("dictBundle").Children.size() > 1)
                continue;
            auto &f = r->Materials.front()->Floats;
            auto &mesh = *r->Mesh;
            if (!f.contains("IndependentStrandMask") || f.contains("IndependentStrandFallback") ||
                mesh.VertexBytes.size() != size_t(mesh.VertexCount) * sizeof(Vertex) ||
                !fitted.insert(&mesh).second)
                continue;
            for (int i = 0; i < mesh.VertexCount; ++i)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                auto bytes = mesh.VertexBytes.data() + sizeof(Vertex) * i;
                Vector3 p;
                std::memcpy(&p, bytes, sizeof(p));
                auto q = (p - center) / size;
                float x = std::abs(q.x);
                float front = Smooth((q.z - .23f) / .58f);
                float top = Smooth((q.y - .18f) / .89f);
                float nearBrow = Smooth((q.y + .82f) / .53f);
                float keep = Smooth((q.y + .40f) / .33f);
                float outer = Smooth((x - .24f) / .33f);
                float fringe = front * Smooth((.96f - q.y) / .88f) * keep;
                float temple = outer * Smooth((1.20f - x) / .35f) * Smooth((q.z - .14f) / .34f) *
                               Smooth((.64f - q.y) / .75f) * Smooth((q.y + 1) / .59f);
                float weight = std::lerp(1.f, keep, Smooth((q.z - .03f) / .34f));
                float drop = .061f * q.z * Smooth((q.y + 1.32f) / 1.2f) + .025f * fringe;
                p.y += size * ((.032f * top - drop) * weight - .029f * nearBrow * outer * (1 - top));
                p.z += size * (.032f * temple + .012f * fringe) * weight;
                p.x -= size * q.x * .033f * (1 - nearBrow) * weight * Smooth((q.y + 3.1f) / 1.6f);
                std::memcpy(bytes, &p, sizeof(p));
            }
        }
    }

    // MOD 发片以发根轴为中心，独立发帽以头模本身为中心。将发根偏移和颅顶倾角
    // 按蒙皮权重烘入绑定姿势，保留刘海与后发的局部调整，导出与播放使用同一几何。
    void AlignHairline(NativeCharacterScene &scene, Vector3 pivot, float size, std::stop_token token)
    {
        if (!std::isfinite(size) || size <= 0.f)
            return;
        pivot.y += .49f * size;
        const auto origin = pivot + Vector3{-.014f, -.022f, -.004f} * size;
        const auto tilt = EulerRotation({.45f, .95f, .5f});
        const Vector3 scale{.998f, 1.005f, .987f};
        const Vector3 inverse{1 / scale.x, 1 / scale.y, 1 / scale.z};
        std::set<GpuMeshData *> fitted;
        for (auto &r : scene.Renderers)
        {
            if (r->Role != "hair" || !r->Mesh || r->Materials.empty() ||
                r->Materials.front()->Floats.contains("IndependentOrnament"))
                continue;
            auto &mesh = *r->Mesh;
            if (mesh.VertexBytes.size() < size_t(mesh.VertexCount) * sizeof(Vertex) ||
                mesh.StreamStrides.empty() || mesh.StreamStrides[0] != sizeof(Vertex) || !fitted.insert(&mesh).second)
                continue;
            for (int i = 0; i < mesh.VertexCount; ++i)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                auto data = mesh.VertexBytes.data() + sizeof(Vertex) * i;
                Vertex v;
                std::memcpy(&v, data, sizeof(v));
                float weight = 0;
                for (int j = 0; j < 4; ++j)
                    if (v.Weights[j] > 0 && v.Indices[j] >= 0 && v.Indices[j] < r->Bones.size())
                    {
                        const auto &joint = r->Bones[size_t(v.Indices[j])]->Name;
                        if (joint == "N_hair_Root" || joint == "ct_hairB")
                            weight += v.Weights[j];
                    }
                if (weight <= 0)
                    continue;
                auto blend = [weight](Vector3 from, Vector3 to) { return from + (to - from) * weight; };
                v.Position = blend(v.Position, origin + Rotate(tilt, Product(v.Position - pivot, scale)));
                v.Normal = Unit(blend(v.Normal, Rotate(tilt, Product(v.Normal, inverse))), v.Normal);
                Vector3 t{v.Tangent.x, v.Tangent.y, v.Tangent.z};
                t = Unit(blend(t, Rotate(tilt, Product(t, scale))), t);
                v.Tangent = {t.x, t.y, t.z, v.Tangent.w};
                std::memcpy(data, &v, sizeof(v));
            }
        }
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

    // 同时有前发和独立的长发配饰时，轻微放开外侧发束，将接缝藏到内层。
    void BlendFringe(NativeCharacterScene &scene, Vector3 center, float size, std::stop_token token)
    {
        if (!(size > 0) || !std::isfinite(size))
            return;
        center.y += .49f * size;
        std::set<GpuMeshData *> fitted;
        for (auto &r : scene.Renderers)
        {
            if (!r->Mesh || !r->Part || r->Materials.empty())
                continue;
            auto &m = *r->Mesh;
            auto &f = r->Materials.front()->Floats;
            bool locks = f.contains("IndependentStrandFallback") &&
                         ((r->Role == "hair" && r->Slot == 1) ||
                          (r->Role == "accessory" && m.Name.find("hairfront") != std::string::npos));
            bool painted = r->Role == "accessory" && r->Part->Parameters.String("parentKey") == "N_Head" &&
                           !f.contains("IndependentHair") && r->Diffuse &&
                           (m.Name.find("Hair") != std::string::npos || m.Name.find("hair") != std::string::npos);
            if ((!locks && !painted) || m.VertexBytes.size() != size_t(m.VertexCount) * sizeof(Vertex) ||
                !fitted.insert(&m).second)
                continue;
            if (painted)
                f["IndependentPaintedHair"] = 1;
            if (locks)
                f["IndependentFringeLock"] = 1;
            for (int i = 0; i < m.VertexCount; ++i)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                auto bytes = m.VertexBytes.data() + sizeof(Vertex) * i;
                Vertex v;
                std::memcpy(&v, bytes, sizeof(v));
                auto p = v.Position;
                auto q = (p - center) / size;
                if (locks)
                {
                    float front = Smooth((q.z - .23f) / .44f) * Smooth((q.y + .68f) / .57f);
                    float top = Smooth((q.y - .09f) / .48f) * front;
                    float jaw = front * Smooth((.64f - q.y) / .57f);
                    p.x += size * q.x * .061f * jaw;
                    p.y += size * (.021f + .018f * Smooth((std::abs(q.x) - .12f) / .46f)) * jaw;
                    p.z += size * (.014f * front + .029f * top);
                    float tip = Smooth((v.UV.y - .45f) * 2.f);
                    if (r->Role == "accessory")
                    {
                        p.x -= size * q.x * .04f * tip;
                        p.y += size * .041f * tip;
                        p.z -= size * .069f * tip;
                    }
                    else
                    {
                        p.x -= size * .057f * std::clamp(q.x * 2, -1.f, 1.f) * tip;
                        p.y -= size * .069f * tip;
                    }
                }
                else
                {
                    float crown = Smooth((q.y + .60f) / .66f);
                    p.y += size * .17f * (1 - crown);
                    p.z -= size * .108f * crown * Smooth((q.z + .082f) / .702f);
                }
                std::memcpy(bytes, &p, sizeof(p));
            }
        }
    }

    // 前发和后发放在不同槽位时，用一层随头围弯曲的短束衔接两者。
    void BuildFringeRoots(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                          const Parameter &parameters)
    {
        HairMesh hair(skull);
        for (float sign : {-1.f, 1.f})
            for (int i = 0; i < 47; ++i)
            {
                bool fine = i >= 21;
                float t = fine ? (i - 20.5f) / 26 : i / 20.f;
                float phase = i * 2.39996f + .72f * sign;
                float f = std::sin(phase);
                float h = .028f * f + .052f * fine;
                float x = sign * (.02f + .78f * t);
                float z = 1.095f + h - .29f * t * t;
                float part = sign * .093f * (1 - Smooth(t * 2.5f));
                float end = .50f + .085f * std::sin(phase * .73f) - .067f * t;
                hair.Lock(std::array{Vector3{.037f * x, 1.121f, .031f},
                                     Vector3{.28f * x, 1.11f + .41f * h, .48f - .09f * t},
                                     Vector3{.75f * x, 1.043f + h - .083f * t, z - .282f},
                                     Vector3{.91f * x, .899f + h - .054f * t, z - .067f},
                                     Vector3{.95f * x + .35f * part, .794f + h - .063f * t, z},
                                     Vector3{x + .74f * part, .686f + .31f * h - .069f * t, z - .024f},
                                     Vector3{x + part + .055f * f, end, z - .197f}},
                          {.55f * x, 0, 1}, fine ? .011f : .092f, fine ? .006f : .022f, phase, -1, true);
            }
        // 衔接层只有发根，不能把原发型沿全长的渐变缩到这一小段上。
        Parameter dye;
        for (auto key : {"baseColor", "metallic", "smoothness", "specular"})
            if (parameters.Has(key))
                dye.Children.push_back(parameters.Get(key));
        hair.Publish(renderer, rig, dye, "fringe_roots");
        renderer.Materials.front()->Floats["IndependentStrandFallback"] = 1;
        renderer.Materials.front()->Floats["IndependentFringeRoot"] = 1;
    }

    void BuildHairline(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                       const Parameter &parameters, const GpuTextureData &strands)
    {
        HairMesh hair(skull);
        hair.Cap(true, true);
        hair.Publish(renderer, rig, parameters, "hairline", &strands);
        renderer.Materials.front()->Floats["IndependentHairLining"] = 1;
    }

    void FitDenseHair(NativeCharacterScene &scene, Vector3 center, float scale, float thickness, std::stop_token token)
    {
        if (!(scale > 0) || !std::isfinite(scale) || !(thickness > 0) || !std::isfinite(thickness))
            return;
        thickness = std::min(thickness, 1.f);
        // 加厚发片需要把两鬓的附加束埋入发根，在发髻下方收起内衬，避免后颈露出一圈平直的发套。
        for (auto &r : scene.Renderers)
        {
            if (!r->Mesh || r->Materials.empty() || !r->Part)
                continue;
            auto &mesh = *r->Mesh;
            auto &mat = *r->Materials.front();
            if (!mat.Floats.contains("IndependentHair") || mesh.VertexBytes.size() != size_t(mesh.VertexCount) * sizeof(Vertex))
                continue;
            bool lining = r->Part->Prefab.Bundle == "builtin" && mesh.Name == "hairline";
            bool side = r->Role == "accessory" && mat.Floats.contains("IndependentStrandFallback") &&
                        mesh.Name.find("hairfront") != std::string::npos && r->Part->Parameters.String("parentKey") == "N_Head";
            bool main = r->Role == "hair" && r->Slot == 0 && mat.Floats.contains("_HairThickness") &&
                        mat.Floats.at("_HairThickness") > 0;
            if (!lining && !side && !main)
                continue;
            if (side)
                mat.Floats["IndependentStrandInset"] = thickness;
            for (int i = 0; i < mesh.VertexCount; ++i)
            {
                if ((i & 4095) == 0)
                    CheckCancelled(token);
                auto bytes = mesh.VertexBytes.data() + sizeof(Vertex) * i;
                Vector3 point;
                std::memcpy(&point, bytes, sizeof(point));
                auto q = (point - center) / scale;
                float h = q.y - .49f;
                Vector3 delta{};
                if (lining)
                    delta.y = .218f * Smooth((-.23f - h) / .57f);
                else if (side)
                {
                    delta.z = -.33f * Smooth((q.z - .17f) / .37f);
                    delta.y = .04f * Smooth((h + .62f) / 1.24f);
                }
                else
                {
                    float fringe = Smooth((q.z - .13f) * 2.f);
                    delta.y = -.094f * fringe * Smooth((.48f - h) / .57f)
                              - .057f * (1 - fringe) * Smooth((.15f - h) / .75f)
                              - .014f * Smooth((.83f - h) / .77f);
                }
                point += delta * (scale * thickness);
                std::memcpy(bytes, &point, sizeof(point));
            }
        }
    }

    bool HasFrontLocks(const NativeCharacterScene &scene, Vector3 center, float scale)
    {
        // 整套后发或附加发有时已经覆盖前额。检查两侧从鬓角延伸到眉弓的弧段，
        // 只在两边都被发束覆盖时才跳过缺失前发的替代网格。
        if (!(scale > 0) || !std::isfinite(scale))
            return false;
        std::bitset<3> sides[2]{};
        for (const auto &r : scene.Renderers)
        {
            if (r->Role != "hair" || !r->Mesh || !r->Part || r->Part->Prefab.Bundle == "builtin" ||
                r->Materials.empty() || !r->Materials.front()->Floats.contains("IndependentHair"))
                continue;
            const auto &mesh = *r->Mesh;
            for (int i = 0; i < mesh.VertexCount; ++i)
            {
                Vector3 p{mesh.Read(0, i, 0), mesh.Read(0, i, 1), mesh.Read(0, i, 2)};
                p = (p - center) / scale;
                float x = std::abs(p.x);
                float band = (x - .18f) * 12.f - 2.f;
                if (p.y > .34f && p.y < .88f && p.z > .78f && band >= 0 && band < 3)
                    sides[p.x > 0].set(size_t(band));
                if (sides[0].all() && sides[1].all())
                    return true;
            }
        }
        return false;
    }

    FrontStyle FrontShape(const Parameter &parameters)
    {
        switch (parameters.Int("id"))
        {
        case 4:
            return FrontStyle::Center;
        case 17:
            return FrontStyle::Straight;
        case 52:
            return FrontStyle::Swept;
        default:
            return FrontStyle::None;
        }
    }

    // 前发与后发分别着色、绑定。使用眉弓前方的独立曲线，保留卡中每束的分缝、长度和转角。
    void BuildFrontHair(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                        const Parameter &parameters, FrontStyle style)
    {
        HairMesh hair(skull);
        const auto &bundles = parameters.Get("dictBundle");
        const auto &root = ItemAt(bundles, 0);
        const auto &move = root.Get("moveRate");
        float part = .32f * Slider(move, 0);
        float tilt = .44f * Slider(root.Get("rotRate"), 2);
        float height = .11f * Slider(move, 1);
        bool straight = style == FrontStyle::Straight;
        bool swept = style == FrontStyle::Swept;
        if (!straight && !swept)
            hair.Layered = true;
        if (swept)
            part += .16f;
        for (int j = 0; j < 2; ++j)
        {
            float side = j ? -1.f : 1.f;
            const auto &edge = ItemAt(bundles, 1 + j);
            float outward = .18f * Slider(edge.Get("rotRate"), 2);
            float length = .117f * Slider(edge.Get("moveRate"), 1);
            for (int index = 0; index < 56; ++index)
            {
                bool fine = index >= 21;
                float t = fine ? (index - 20.5f) / 35 : index * .05f;
                float phase = index * 2.397f + 1.546f * side;
                float wave = std::sin(phase);
                float drift = .021f * wave + .032f * fine;
                float fringe = Smooth((.57f - t) / .34f);
                float x = side * t;
                float arc = 1.028f - .286f * t * t + drift + .055f * Slider(move, 2);
                float bend = tilt * fringe + outward * t;
                float tip = .24f + height - .067f * t * t + .011f * wave;
                float mid = x, curl = 0.f;
                if (swept)
                {
                    float sweep = 1 - Smooth((t - .15f) * 1.29f);
                    bend -= .467f * sweep;
                    mid = .94f * x + .08f;
                    curl = -.087f * sweep;
                    tip += .156f - .032f * x - .024f * t * t + .46f * length * t + .031f * sweep +
                           .027f * wave;
                    arc += .067f * sweep;
                }
                else if (straight)
                {
                    // 一侧的分缝由中束和侧束共同围成。侧发稍向内扣，止于眉尾。
                    float split = -.179f + .12f * Slider(ItemAt(bundles, 3).Get("moveRate"), 0);
                    bend += (x < split ? -.094f : .094f) * (1 - t) - .192f * x;
                    mid = .931f * x + .76f * bend;
                    arc -= .037f + .037f * t;
                    tip += .030f + .025f * t * length + .008f * wave;
                }
                else
                {
                    // 中央两束先合拢、再交叉，在鼻梁上方收尖。鬓发朝两侧梳开，露出瞳孔。
                    bool center = t < .405f;
                    float u = center ? t / .405f : (t - .405f) / .595f;
                    float spread = Slider(ItemAt(bundles, j + 3).Get("moveRate"), 1);
                    if (center)
                    {
                        // 中束下移时交叉的两侧逐渐平行，按每束的相位分散梢部。保持根部连续。
                        float loose = Smooth((-spread - .1f) * 1.64f);
                        mid = (.996f + .245f * spread) * x - .081f;
                        bend = tilt - .09f - x - side * (.138f + .107f * u + .25f * spread);
                        bend += loose * (.098f * wave + .19f * side * t);
                        tip = .106f + height + .021f * wave + .008f * t - .071f * spread +
                              .045f * loose * std::sin(phase * .64f);
                        arc += .206f - .165f * t + .128f * spread;
                    }
                    else
                    {
                        mid = side * (.38f + .61f * u) - .075f;
                        bend += side * (.316f - .21f * u);
                        tip = .221f + .4f * height - .279f * u + .058f * wave + length * u;
                        arc -= .063f * u;
                    }
                }
                float width = fine ? .009f : straight ? .058f : .081f;
                float final = x + bend;
                bool centerLock = !straight && !swept && t < .405f;
                hair.Lock(std::array{Vector3{part + .085f * x, 1.049f, .055f - .21f * t},
                                     Vector3{part + .42f * x, 1.096f + drift, .419f - .17f * t},
                                     Vector3{part * .64f + .77f * x, .899f + drift, arc - .216f},
                                     Vector3{mid, .661f + drift, arc - .048f},
                                     Vector3{std::lerp(mid, final, centerLock ? .205f : .23f) - curl, std::lerp(.62f, tip, .47f), arc + .013f},
                                     Vector3{std::lerp(mid, final, centerLock ? .733f : .66f), std::lerp(.62f, tip, .83f), arc + .022f},
                                     Vector3{final + .018f * wave, tip, arc - (centerLock ? .153f : straight ? .014f : .046f)}},
                          {.59f * x, 0, 1}, width, fine ? .005f : .022f, phase, -1, true,
                          straight ? .78f : swept ? .19f : .028f);
            }
        }
        hair.Publish(renderer, rig, parameters, "independent_fringe");
    }

    void BuildPartedFringe(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                           const Parameter &parameters, bool templesOnly)
    {
        HairMesh hair(skull);
        auto &bundles = parameters.Get("dictBundle");
        auto &bundle = ItemAt(bundles, 0);
        if (templesOnly)
        {
            HairAdjustment root(bundle);
            hair.Layered = true;
            for (int j = 0; j < 2; ++j)
            {
                HairAdjustment edge(ItemAt(bundles, j + 1));
                float side = j ? -1.f : 1.f;
                for (int i = 0; i < 44; ++i)
                {
                    bool fine = i >= 18;
                    float t = fine ? (i - 17.5f) / 26.f : i / 17.f;
                    float phase = i * 2.39996f + side;
                    float wave = .039f * std::cos(phase);
                    float rise = root.Y + wave + .107f * t;
                    float depth = root.Z + .029f * std::sin(phase) + .033f * fine;
                    float x = side * (.737f + .281f * t + wave) + edge.X;
                    float end = -.452f + .182f * t + .108f * std::sin(phase) + edge.Y;
                    float tip = x * (.778f + wave) + edge.Swing;
                    float d = .824f - .39f * t + depth + edge.Z;
                    hair.Lock(std::array{Vector3{root.X + .044f * side, 1.044f, .13f - .32f * t},
                                         Vector3{root.X + .12f * x, 1.035f + rise, .481f - .27f * t + depth},
                                         Vector3{root.X + .104f * x, .831f + rise, .87f - .26f * t + depth},
                                         Vector3{root.X + .375f * x, .613f + rise, 1.032f - .28f * t + depth},
                                         Vector3{root.X * .4f + .74f * x, .38f + rise, 1.02f - .28f * t + depth},
                                         Vector3{x, .173f + rise, .93f - .31f * t + depth + edge.Z},
                                         Vector3{x * .978f, .24f * end, d + .05f + .074f * t},
                                         Vector3{tip, end, d + edge.Pitch}},
                              {.66f * side, 0, 1}, fine ? .014f : .103f, fine ? .008f : .045f, phase, -1, true);
                }
            }
            hair.Publish(renderer, rig, parameters, "parted_fringe");
            return;
        }
        hair.Layered = true;
        HairAdjustment root(bundle);
        const float part = root.X + .033f;
        const float length = .38f * Slider(bundle.Get("moveRate"), 1);
        // 从分缝沿额角展开。前发单独归入自己的槽位，不替换已有的后发或侧发 MOD。
        for (float side : {-1.f, 1.f})
            for (int i = 0; i < 23; ++i)
            {
                bool fine = i >= 12;
                float t = fine ? (i - 11.5f) / 11.f : i / 11.f;
                float angle = i * 2.4f + side;
                float lift = .051f * std::sin(angle) + .10f * std::sin(t * Pi);
                float end = .211f - .782f * t + length * t + lift;
                float curl = .065f * std::cos(angle) + .146f * Smooth((t - .48f) * 2.1f);
                float x = side * (.447f + .754f * Smooth(std::min(1.f, t * 2.6f)));
                float depth = 1.026f - .91f * Smooth(t * 1.812f) + (fine ? .031f : 0.f) + root.Z;
                hair.Lock(std::array{Vector3{part, 1.031f, .29f - .82f * t},
                                     Vector3{part + x * .296f, 1.106f + lift, .65f - .77f * t},
                                     Vector3{part * .75f + x * (.31f + .49f * t), .90f + lift, .92f - .55f * t},
                                     Vector3{part * .36f + x * (.55f + .54f * t), .607f + lift - .23f * t, depth + .187f * t},
                                     Vector3{x * 1.052f, .43f + lift - .512f * t, depth - .039f * t},
                                     Vector3{x + side * (.03f - curl), end, depth - .223f * t + .36f * curl}},
                          {side * (.4f + t), 0, 1 - .7f * t}, fine ? .018f : .154f, fine ? .009f : .057f,
                          i * .617f, -1, false, 0, fine ? .71f : .187f);
            }
        // 有三组控制点时，左右鬓角各自使用对应的位移和旋转。后半圈沿耳后落下，
        // 前半圈贴近颊侧。细发与主束错开，避免侧面看到头套和发梢之间的间隙。
        if (bundles.Children.size() >= 3)
            for (int j = 0; j < 2; ++j)
            {
                float side = j ? -1.f : 1.f;
                auto &sideBundle = ItemAt(bundles, j + 1);
                const HairAdjustment edge(sideBundle);
                for (int i = 0; i < 28; ++i)
                {
                    float t = i / 27.f, phase = i * 2.39996f + side;
                    float bow = .075f * std::sin(phase);
                    float x = side * (1.068f + bow - .105f * t * t) + edge.X;
                    float z = .269f - 1.04f * t + .043f * std::cos(phase) + edge.Z;
                    hair.Lock(std::array{Vector3{part, 1.04f, z * .76f},
                                         Vector3{x * .668f, 1.008f + bow, z * .87f},
                                         Vector3{x * 1.064f, .59f, z + .22f}, Vector3{x * 1.215f, .13f, z + .161f},
                                         Vector3{x * 1.006f, -.247f + bow, z - .004f},
                                         Vector3{x * .864f, -.517f + edge.Y * .35f, z + .14f + edge.Pitch * .5f},
                                         Vector3{x * (1.178f + bow) + edge.Swing,
                                                 -.731f + edge.Y + bow + .03f * t - .198f * side, z - .036f + edge.Pitch}},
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
                float tip = .162f + length * .28f + .074f * std::cos(phase) - .111f * t;
                float x = side * (.072f + .978f * t);
                float depth = 1.035f - .457f * t * t + .045f * std::sin(phase) + root.Z;
                float curl = part * .54f - .014f + sweep * 1.968f;
                float fan = side * (.165f - .081f * t) + .068f * std::sin(phase);
                bool middle = t < .35f;
                hair.Lock(std::array{Vector3{part, .96f, .21f}, Vector3{part + x * .086f, 1.083f + sweep, .56f},
                                     Vector3{part + x * .23f, .846f, depth - .14f},
                                     Vector3{part + x * .396f + .34f * fan, .607f, depth + .008f},
                                     Vector3{part * .7f + x * .732f + sweep + .79f * fan, .355f + sweep, depth + .068f},
                                     Vector3{x + curl + fan, tip, depth + .015f}},
                          {side * t, 0, 1}, i % 3 == 0 ? (middle ? .069f : .105f) : .015f, i % 3 == 0 ? .019f : .008f,
                          phase, -1, false, 0, i % 3 == 0 ? .52f : .77f);
            }
        // 分缝前端保留疏密不等的细发。各层横向错开，发梢顺着前额弧度转向眉尾。
        for (int i = 0; i < 21; ++i)
        {
            float t = i / 20.f, phase = 2.39996f * i;
            float curl = .061f * std::sin(phase);
            float depth = root.Z + .055f * std::cos(phase);
            float begin = part + .061f * std::sin(phase * 2);
            float end = .081f - .617f * t + curl;
            float tip = .222f + length * .20f + .042f * std::cos(phase * .81f) - .090f * t;
            hair.Lock(std::array{Vector3{begin, 1.025f, .53f + depth}, Vector3{begin - .036f, .79f, .897f + depth},
                                 Vector3{begin + .16f * end, .597f, 1.074f + depth},
                                 Vector3{.88f * begin + .644f * end, .387f + curl, 1.039f + depth},
                                 Vector3{end, tip, 1.045f + depth - .187f * end * end}},
                      {0, 0, 1}, i % 4 == 2 ? .057f : .009f, .006f, phase, -1, true, 0, .87f);
        }
        hair.Publish(renderer, rig, parameters, "parted_fringe");
    }

    void BuildHairAccessory(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                            const Parameter &parameters)
    {
        HairMesh hair(skull);
        // 把配饰的两级局部变换分解成发根、切线和束宽。发根靠近额头，发梢沿重力落下。
        auto origin = AccessoryPosition({}, parameters);
        auto across = AccessoryPosition({1, 0, 0}, parameters) - origin;
        auto down = AccessoryPosition({0, -1, 0}, parameters) - origin;
        auto front = AccessoryPosition({0, 0, 1}, parameters) - origin;
        float length = std::clamp(Length(down), .35f, 2.4f);
        float width = std::clamp(Length(across), .24f, 1.9f);
        auto id = parameters.Int("id");
        bool sideLock = id == 47 || id == 48;
        bool lateral = sideLock && std::abs(origin.x) > .38f;
        float sign = origin.x < 0 ? -1.f : 1.f;
        float part = std::clamp(origin.x / hair.Radius.x, -1.07f, 1.07f);
        // 反向安装的鬓发用的是另一侧的分缝，在头围外侧折回，根部仍沿同一发际线。
        if (lateral && front.x < -.3f && id == 47)
        {
            part = -part;
            sign = -sign;
        }
        float rise = std::clamp(origin.y, -.55f, .56f);
        float sweep = std::clamp(down.x, -.94f, .94f);
        float pitch = std::clamp(down.z, -.46f, .46f);
        if (id == 43)
        {
            // 沿额角的发辫从分缝向外跨过太阳穴，发梢落在耳侧。
            hair.Braid(
                [&](float t)
                {
                    float a = std::min(1.5f, t * (1.04f + .45f * length));
                    float x = part * .33f + sign * 1.02f * std::sin(a);
                    float y = .74f + .38f * rise - t * (.51f + .25f * length) + .06f * sweep;
                    float z = .25f + 1.07f * std::cos(a * .84f) - .32f * y * y + .11f * pitch;
                    return Vector3{x, y, z};
                },
                .084f * width, 3.05f * length);
        }
        else if (id == 44)
        {
            hair.Braid(
                [&](float t)
                {
                    float a = (t - .5f) * 3.21f;
                    float z = .28f + .75f * origin.z + .33f * pitch * std::sin(a);
                    return Vector3{1.16f * std::sin(a) + .22f * part,
                                   .10f + 1.10f * std::cos(a) + .48f * rise + .26f * sweep * std::sin(a), z};
                },
                .143f * width, 5.6f * length);
        }
        else
            for (int i = 0; i < 12; ++i)
            {
                float u = (i - 5.5f) / 5.5f;
                float phase = i * 2.39996f + sign;
                float ripple = .049f * std::sin(phase);
                float fan = u * width;
                if (lateral)
                {
                    float bias = std::clamp((origin.z + .65f) * .6f, -.25f, .21f);
                    float tip = .42f + rise - (id == 48 ? 2.14f : 2.46f) * length + ripple + .17f * u * u;
                    float x = .95f * part + sign * (.059f * fan + ripple);
                    float end = x + .34f * sweep + .69f * sign * length + .21f * front.x;
                    float z = .53f + bias + .14f * fan;
                    hair.Lock(
                        std::array{Vector3{.12f * sign, 1.035f, .34f}, Vector3{.57f * x, .86f + .37f * rise, .72f},
                                   Vector3{.89f * x, .46f + .32f * rise, z + .16f}, Vector3{.99f * x, .037f, z + .11f},
                                   Vector3{x + .07f * sweep, -.49f, z + .20f * pitch},
                                   Vector3{.75f * x + .25f * end, -.74f + .18f * tip, z + .28f + .36f * pitch},
                                   Vector3{end + .09f * fan, tip, z + .82f + .55f * pitch}},
                        {sign * .67f, 0, 1}, width * (i < 3 ? .029f : .009f), .006f, phase);
                }
                else
                {
                    float x = .71f * part + .14f * fan;
                    if (rise > .26f && std::abs(sweep) > .56f)
                        x += .42f * sweep * Smooth((rise - .26f) * 6);
                    float end = std::clamp(x + .85f * sweep + .19f * front.x + ripple, -1.11f, 1.11f);
                    float tip = .72f + .41f * rise - .43f * length + ripple;
                    float z = 1.09f - .28f * end * end;
                    hair.Lock(std::array{Vector3{.41f * x, 1.04f, .21f}, Vector3{x, .93f + .18f * rise, .74f},
                                         Vector3{.82f * x + .18f * end, .71f + .19f * rise, .94f - .12f * x * x},
                                         Vector3{.34f * x + .66f * end, .32f + .49f * tip, z + .08f * pitch},
                                         Vector3{end, tip, z + .15f * pitch}},
                              {end * .5f, 0, 1}, width * (i < 3 ? .047f : .009f), .009f, phase);
                }
            }
        Parameter dye;
        for (auto [name, index] : {std::pair{"baseColor", 0}, {"topColor", 1}, {"underColor", 2}})
        {
            auto &color = ItemAt(parameters.Get("colorInfo"), index).Get("color");
            if (!color.Children.empty())
            {
                dye.Children.push_back(color);
                dye.Children.back().Name = name;
            }
        }
        hair.Publish(renderer, rig, dye, sideLock ? "hairfront_lock" : "hairfront_braid");
    }

    void BuildLayeredHair(NativeSceneRenderer &renderer, const Rig &rig, const GpuMeshData &skull,
                          const Parameter &parameters, bool fringe, bool rootsOnly, HairShape shape, float fullness)
    {
        HairMesh hair(skull);
        hair.Layered = !rootsOnly && shape != HairShape::Natural;
        hair.Cap(rootsOnly, false, hair.Layered && shape != HairShape::Bob, hair.Layered && shape == HairShape::Gathered,
                 hair.Layered && shape == HairShape::Bob);
        if (rootsOnly)
        {
            // 耳后留出短小且不等长的尾束，宽度按头围缩放。避免露出发帽整齐的下缘。
            for (float side : {-1.f, 1.f})
                for (int j = 0; j < 10; ++j)
                {
                    float u = j / 9.f, phase = 5.71f * j + side;
                    float a = 1.928f + .64f * u;
                    float x = side * std::sin(a), z = std::cos(a);
                    float spread = .045f * std::sin(phase * 2.5f);
                    auto at = [=](float height, float radius)
                    {
                        return Vector3{x * radius, height, z * radius - .031f};
                    };
                    hair.Lock(std::array{at(.50f, .84f), at(.20f, 1.10f), at(.054f, 1.041f + spread),
                                         at(-.091f + spread, .87f + spread),
                                         at(-.128f + spread * 1.34f, .811f + spread)},
                              {x, 0, z}, .034f - .018f * u, .014f, phase);
                }
            if (fringe)
            {
                // 缺少前后发、仅保留两侧随卡发束时，由分缝向颈后铺开短发层。
                // 不越过颊侧，前额交由独立的刘海槽位处理。
                for (int i = 0; i < 49; ++i)
                {
                    float u = (i - 24.f) / 24.f;
                    float phase = i * 2.39996f;
                    float wave = .056f * std::sin(phase);
                    float a = 1.25f * u;
                    float x = std::sin(a), z = -std::cos(a);
                    float tip = -.61f - .094f * std::cos(phase) - .14f * u * u;
                    hair.Lock(std::array{Vector3{.069f * x, 1.06f, .103f * z},
                                         Vector3{.54f * x, .995f + wave, .58f * z},
                                         Vector3{.971f * x, .78f + wave, .975f * z},
                                         Vector3{1.20f * x, .45f, 1.25f * z},
                                         Vector3{1.23f * x + wave, .048f, 1.28f * z},
                                         Vector3{1.11f * x + wave, -.30f, 1.12f * z - .056f},
                                         Vector3{.91f * x + wave, tip, z - .14f}},
                              {x, 0, z}, i % 3 == 1 ? .031f : .177f, .056f, phase);
                }
            }
        }
        auto &bundles = parameters.Get("dictBundle");
        auto &adjustment = ItemAt(bundles, 0);
        float length = bundles.Children.size() == 1 ? 1.25f : 2.71f;
        bool loose = bundles.Children.empty() && parameters.Int("id") > 0;
        if (loose)
            length = 3.00f;
        length *= 1 + .30f * Slider(adjustment.Get("moveRate"), 1);
        float turn = .26f * Slider(adjustment.Get("rotRate"), 0);
        int attachment = rig.BackHair >= 0 ? rig.BackHair : Rig::HairRoot;
        if (!rootsOnly && bundles.Children.size() == 3 && shape != HairShape::Natural)
        {
            ShapeBundles(hair, bundles, shape, fullness, fringe, attachment);
            hair.Publish(renderer, rig, parameters, "layered_hair");
            return;
        }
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
                for (int i = 0; i < 32; ++i)
                {
                    float u = (i - 15.5f) / 15.5f;
                    float phase = i * 2.4f + side;
                    float ripple = .16f * std::cos(phase);
                    float spread = side * (.81f * u + ripple);
                    float end = y - 8.05f + .46f * u * u + .86f * ripple;
                    hair.Lock(
                        std::array{Vector3{side * .54f, .53f, -.54f}, Vector3{x + .14f * spread, y, z},
                                   Vector3{x + .24f * spread + side * .43f, y + .18f + ripple, z - .64f},
                                   Vector3{x + .42f * spread + side * .68f, y - .71f, z - 1.f + ripple},
                                   Vector3{x + .69f * spread + side * .63f, y - 2.5f, z - 1.24f + pitch + ripple},
                                   Vector3{x + .88f * spread + side * 1.62f + swing, end + 3.f, z - 2.12f + pitch},
                                   Vector3{x + spread + side * 2.32f + swing, end + 1.49f, z - 2.48f + ripple},
                                   Vector3{x + spread * .86f + side * 1.93f + swing, end + .42f, z - 2.26f + pitch},
                                   Vector3{x + spread * .56f + side * 1.39f + swing, end, z - 1.75f + pitch}},
                        {side * .7f, 0, -1}, .214f - .056f * u * u, .094f, phase, attachment);
                }
            }
        }
        if (!rootsOnly && bundles.Children.size() == 1)
        {
            if (fringe)
            {
                SweptBob(hair, attachment, adjustment);
                hair.Publish(renderer, rig, parameters, "layered_hair");
                return;
            }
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
                    float start = loose ? 1.59f : 1.02f;
                    float a = start + t * (Pi - start), x = sign * std::sin(a), z = std::cos(a);
                    float phase = i * 2.39f + sign;
                    float lift = (outer ? .12f : .05f) + .052f * std::sin(phase);
                    float tip = length * (outer ? (loose ? .89f : .62f) : 1.f) + .21f * std::sin(phase);
                    if (z > 0)
                        tip *= 1.f - .24f * Smooth(z * 1.9f);
                    float sweep = .29f * std::cos(phase) + turn;
                    if (loose)
                    {
                        // 长发在耳后收束，越过肩线后再向背部铺开，外层发梢略短于中央发束。
                        float spread = std::abs(x);
                        float tail = tip * (1.014f - .14f * spread * spread);
                        hair.Lock(std::array{Vector3{.033f * x, 1.103f, .046f * z},
                                             Vector3{.53f * x, .99f + lift, .58f * z},
                                             Vector3{1.045f * x, .62f + lift, z * 1.14f},
                                             Vector3{(1.04f + lift) * x, .15f, 1.25f * z - .23f},
                                             Vector3{(.84f + lift) * x, -.44f, z * .91f - .58f},
                                             Vector3{(1.11f + sweep * .37f) * x, -.44f * tail, .63f * z - 1.11f},
                                             Vector3{(1.31f + sweep * .47f) * x, -.73f * tail, .47f * z - 1.48f},
                                             Vector3{(1.20f + sweep * .62f) * x, -.9f * tail, .37f * z - 1.58f},
                                             Vector3{(.88f + sweep) * x, -tail, .38f * z - 1.44f + sweep}},
                                  {x, 0, z}, outer ? .16f : .214f, outer ? .041f : .073f, phase, attachment);
                        continue;
                    }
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
                if (loose)
                {
                    // 缺少分束信息的披发保留耳前细发，让外层向耳后平滑过渡，避免鬓角形成实心发片。
                    for (int i = 0; i < 14; ++i)
                    {
                        float phase = i * 2.39996f + sign;
                        float u = i / 13.f;
                        float wisp = .061f * std::sin(phase);
                        float tip = -1.25f - u * 1.38f + .29f * std::cos(phase);
                        hair.Lock(std::array{Vector3{.17f * sign, 1.04f, .1f},
                                             Vector3{.69f * sign, .89f, .56f - u * .30f},
                                             Vector3{(.88f + .14f * u + wisp) * sign, .46f, .55f - u * .25f},
                                             Vector3{(.95f + wisp + u * .13f) * sign, -.03f, .56f - .32f * u},
                                             Vector3{(1.03f + wisp) * sign, -.68f, .57f - .48f * u},
                                             Vector3{(1.17f + .18f * u) * sign, tip, .15f - .56f * u + wisp}},
                                  {sign * .53f, 0, 1}, i % 4 == 0 ? .048f : .013f, .008f, phase, attachment);
                    }
                    continue;
                }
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
