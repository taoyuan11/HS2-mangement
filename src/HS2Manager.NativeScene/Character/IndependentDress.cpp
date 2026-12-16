#include "Character/IndependentDress.h"
#include "Character/IndependentCostume.h"
#include "Character/IndependentAppearance.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace hs2::independent
{
    using namespace sim;

    namespace
    {
        constexpr int Size = 1024;

        float HemLift(float x)
        {
            float side = std::clamp((-x - .17f) / .83f, 0.f, 1.f);
            return 1.61f * side * side * (3 - 2 * side);
        }

        std::shared_ptr<GpuTextureData> Brocade(std::span<const uint8_t> pattern, const Parameter &clothes,
                                                float length, bool bodice, const CostumeHints *cut)
        {
            if (pattern.size() != Size * Size)
                throw std::runtime_error("立领裙纹样尺寸无效");
            auto result = std::make_shared<GpuTextureData>();
            result->Name = "brocade";
            result->Width = result->Height = Size;
            result->Format = 4;
            result->Bytes.resize(pattern.size() * 4);
            auto &colors = clothes.Get("colorInfo");
            auto fabric = Color(ItemAt(colors, 0).Get("baseColor"), {.46f, .07f, .12f, 1.f});
            auto thread = Color(ItemAt(colors, 2).Get("baseColor"), {1.f, .9f, .65f, 1.f});
            if (cut && cut->DyeWeight > 0 && std::min({fabric.x, fabric.y, fabric.z}) > .78f)
            {
                // 仅替换中性底色，保留各通道的原始明暗差和独立丝线图案。
                auto c = Product({fabric.x, fabric.y, fabric.z}, Lerp({1, 1, 1}, cut->Fabric, cut->DyeWeight));
                fabric = {c.x, c.y, c.z, 1};
            }
            if (bodice && std::max({fabric.x, fabric.y, fabric.z}) < .063f)
            {
                fabric = {.111f, .12f, .166f, 1};
                if (std::max({thread.x, thread.y, thread.z}) < .063f)
                    thread = {.33f, .33f, .39f, 1};
            }
            // 沿真实裁片边缘绘制双线滚边，内部纹样按布料的空间长度展开。
            std::array<float, Size> edge{};
            for (int x = 0; x < Size; ++x)
            {
                float a = ((x + .5f) / Size - .5f) * 2 * std::numbers::pi_v<float>;
                edge[x] = Size * (1 - HemLift(std::sin(a)) / length);
            }
            for (int y = 0; y < Size; ++y)
                for (int x = 0; x < Size; ++x)
                {
                    size_t i = size_t(y) * Size + x;
                    float f = float(pattern[i]) / 255;
                    float shadow = pattern[i > Size ? i - Size : i] / 255.f;
                    float weave = (.963f + .037f * std::cos(x * .061f + std::cos(y * .039f))) +
                                  .025f * std::cos(float((x + y) * 2)) + .018f * std::cos(float(y * 3 - x));
                    auto pixel = result->Bytes.data() + i * 4;
                    auto sample = [&](int dx, int dy)
                    {
                        auto row = std::clamp(y + dy, 0, Size - 1);
                        return pattern[row * Size + (x + dx + Size) % Size] / 255.f;
                    };
                    float under = std::max({sample(-2, -2), sample(-1, -2), sample(0, -2), sample(1, -2)});
                    float border = std::max({sample(-2, 0), sample(2, 0), sample(0, 2), under});
                    // 在锁骨处剪出弧底的对襟，并沿切口压入两道滚边。阴影与主画面共享裁片的透明度。
                    float dx = std::abs(float(x) - .5f * Size);
                    float opening =
                        std::min(.69f * (y - 130.f - 1.03f * std::sqrt(dx * dx + 9.f)), 246.f - y - .0044f * dx * dx);
                    if (opening > -8.f)
                    {
                        f = opening < -5.f || opening > -1.2f ? .13f : .99f;
                        shadow = under = f;
                        border = 1.f;
                    }
                    float seam = edge[x] - y - .5f;
                    if (seam < 24.f)
                    {
                        float outer = std::clamp(2.4f - std::abs(seam - 7.f), 0.f, 1.f);
                        float inner = std::clamp(1.4f - std::abs(seam - 18.f), 0.f, 1.f);
                        f = std::max(outer, inner);
                        shadow = under = f;
                        border = .23f + .58f * f;
                    }
                    float knot = (1.f - std::cos(x * 1.18f + y * 1.37f)) * .11f;
                    auto mix = [&](float base, float tint, float light)
                    {
                        float color = std::lerp(std::min(1.f, .069f + base * 1.22f), tint * (light - knot), f);
                        float relief = .29f * (f - shadow) + .11f * (f - under);
                        float bevel = 1.f - .75f * std::max(0.f, border - f);
                        return uint8_t(255.f * std::clamp((color + relief) * weave * bevel, 0.f, 1.f));
                    };
                    pixel[0] = mix(fabric.x, thread.x, 1.f);
                    pixel[1] = mix(fabric.y, thread.y, .96f);
                    pixel[2] = mix(fabric.z, thread.z, .92f);
                    pixel[3] = uint8_t(255 * std::clamp(.5f - opening, 0.f, 1.f));
                }
            return result;
        }

        struct Section
        {
            float Y, Width, Front, Back, Opening;
        };
    }

    void BuildDress(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &clothes,
                    std::span<const uint8_t> pattern, bool bodice, std::shared_ptr<const GpuTextureData> jersey,
                    const CostumeHints *cut)
    {
        auto &s = rig.Rest;
        float hem = s[0].y - 1.38f;
        float waist = s[1].y + .55f;
        float bust = s[5].y - 1.10f;
        float collar = s[3].y + .26f;
        // 衣片跟随当前角色的腰、胸和颈部高度，沿两侧留出袖笼。
        Section rows[] = {{hem, 1.85f, 1.28f, -1.12f, 1},
                          {s[0].y - .49f, 1.82f, 1.14f, -1.18f, 1},
                          {s[0].y + .32f, 1.70f, 1.10f, -1.17f, 1},
                          {s[0].y + .88f, 1.56f, 1.21f, -.93f, 1},
                          {waist - .51f, 1.28f, 1.26f, -.53f, 1},
                          {waist, 1.09f, 1.26f, -.33f, 1},
                          {waist + .51f, 1.16f, 1.31f, -.40f, 1},
                          {bust - .26f, 1.27f, 1.54f, -.54f, 1},
                          {bust, 1.33f, 1.63f, -.62f, 1},
                          {bust + .35f, 1.37f, 1.49f, -.68f, .97f},
                          {s[5].y - .27f, 1.39f, 1.05f, -.69f, .79f},
                          {s[5].y + .17f, 1.34f, .85f, -.63f, .57f},
                          {s[3].y - .28f, 1.05f, .63f, -.5f, .48f},
                          {s[3].y, .52f, .61f, -.34f, 1},
                          {collar, .465f, .60f, -.29f, 1}};
        if (bodice)
            hem = s[0].y + .9f;
        else if (cut && cut->Torso && !jersey)
        {
            // 裙长只能从下半身可见范围估计，腰臀控制点沿用角色的实际尺寸。
            float extension = std::clamp((cut->SkirtScale - .78f) * 3.3f, 0.f, 1.23f);
            rows[0].Y = hem -= extension;
            rows[0].Width += extension * .42f;
            rows[0].Front += extension * .18f;
            rows[0].Back -= extension * .21f;
        }
        float opening = cut ? cut->NeckOpening : 0.f;
        if (jersey)
        {
            hem = std::clamp(bust - .97f, waist - .35f, waist + 1.02f);
            collar = s[3].y + .02f;
            rows[6].Front = 1.12f;
            rows[7].Front = 1.43f;
            rows[8].Front = 1.65f;
            rows[8].Width = 1.41f;
            rows[9].Front = 1.49f;
            rows[9].Width = 1.43f;
            // 肩带与领口相连，保留袖笼。上缘贴近肩头，避免形成细颈的梯形前片。
            rows[10].Opening = .88f;
            rows[11].Opening = .82f;
            rows[12].Opening = .86f;
            rows[12].Width = 1.18f;
        }
        constexpr int rings = 100, sides = 64;
        std::vector<Vertex> vertices;
        std::vector<unsigned> triangles;
        for (int i = 0; i <= rings; ++i)
        {
            float v = float(i) / rings;
            float y = std::lerp(hem, collar, v);
            size_t idx = 1;
            while (idx + 1 < std::size(rows) && rows[idx].Y < y)
                ++idx;
            auto &a = rows[idx - 1], &b = rows[idx];
            float t = std::clamp((y - a.Y) / std::max(.001f, b.Y - a.Y), 0.f, 1.f);
            // 使用单调三次插值，让腰部和领口连续过渡，控制点附近不产生水平折线。
            auto curve = [&](float Section::*member)
            {
                float span = std::max(.01f, b.Y - a.Y);
                float diff = b.*member - a.*member;
                auto slope = [&](size_t k)
                {
                    if (k == 0 || k + 1 == std::size(rows))
                        return diff;
                    auto &p = rows[k - 1], &q = rows[k], &r = rows[k + 1];
                    float left = (q.*member - p.*member) / std::max(.01f, q.Y - p.Y);
                    float right = (r.*member - q.*member) / std::max(.01f, r.Y - q.Y);
                    return left * right <= 0 ? 0.f : 2 * span * left * right / (left + right);
                };
                return a.*member + diff * (3 - 2 * t) * t * t +
                       t * (1 - t) * ((1 - t) * slope(idx - 1) - t * slope(idx));
            };
            float width = curve(&Section::Width), front = curve(&Section::Front), back = curve(&Section::Back);
            float limit = std::asin(std::clamp(curve(&Section::Opening), .05f, 1.f));
            for (int panel = 0; panel < 2; ++panel)
                for (int j = 0; j <= sides; ++j)
                {
                    float angle = (float(j) / sides * 2 - 1) * limit + panel * std::numbers::pi_v<float>;
                    float u = .5f + angle / (2 * std::numbers::pi_v<float>);
                    float x = std::sin(angle), z = std::cos(angle);
                    auto &vert = vertices.emplace_back();
                    float slit = bodice || jersey ? 0 : HemLift(x) * std::pow(std::max(0.f, 1 - v * 2.42f), 1.25f);
                    float chest = std::exp(-3.4f * (y - bust) * (y - bust)) * std::max(z, 0.f) * x * x;
                    float fabric = std::sin(v * 64.f + z * 3.5f + x * 4.f) + .52f * std::sin(v * 90.f - x * 2.4f);
                    float gather = std::exp(-std::pow((v - .44f) * 6, 2.f));
                    float fold = (.020f + .013f * gather) * fabric * std::sin(v * std::numbers::pi_v<float>) *
                                 (.66f + x * x * .34f);
                    if (jersey)
                        fold *= .14f;
                    float rib = .005f * std::cos(angle * 8.f + v * 2);
                    float drop = std::max(0.f, .68f - v);
                    vert.Position = {(width + fold + rib - .084f * slit) * x, y + slit,
                                     std::lerp(back, front, .5f * (z + 1)) + .81f * chest + z * (fold + drop * rib)};
                    // 露颈的替代衣片在肩部展开成弧领，过渡止于胸线之上。
                    float rim = opening * std::pow(v, 6.f);
                    vert.Position.x *= 1 + .43f * rim;
                    float scoop = cut && cut->Torso ? .21f : 0.f;
                    vert.Position.y -= rim * (.32f + (.28f + scoop) * std::max(z, 0.f));
                    vert.UV = {u, 1 - v - slit / (collar - hem)};
                    if (jersey)
                    {
                        // 嵌入式运动上衣图集的前后衣片分列。中部的印花跟随胸前平面，不拉伸到袖笼外侧。
                        float across = 2.f * j / sides - 1;
                        float span = std::lerp(.218f, .148f, std::clamp((v - .25f) * 2.16f, 0.f, 1.f));
                        vert.UV = {panel ? .756f - .138f * across : .261f - span * across,
                                   .361f - .331f * std::pow(v, 1.40f)};
                        vert.Position.y += (.054f + .038f * v) * std::max(.0f, z) -
                                           .36f * std::pow(std::max(0.f, z), 8.f) * std::pow(v, 5.f);
                        // 收窄袖笼，胸前下摆按弧度轻微上提，给叠穿内层留出空间。
                        vert.Position.x *= .96f + .035f * v * v;
                        float inset = std::exp(-10.f * x * x) * std::max(z, 0.f);
                        vert.Position.y += (.25f + .10f * inset) * (1 - v) * (1 - v);
                        vert.Position.z -= .15f * inset * std::sin(v * std::numbers::pi_v<float>);
                    }

                    auto blend = [&](int p, int q, float k)
                    {
                        vert.Attach(p);
                        vert.Indices[1] = float(q);
                        vert.Weights[1] = std::clamp(k, 0.f, 1.f);
                        vert.Weights[0] = 1 - vert.Weights[1];
                    };
                    if (y < waist)
                        blend(0, 1, (y - s[0].y - .51f) / 1.42f);
                    else if (y < bust + .4f)
                        blend(1, 2, (y - waist) / 1.08f);
                    else
                        blend(2, 3, (y - s[5].y - .07f) / .85f);
                    if (i && j)
                    {
                        unsigned d = unsigned(vertices.size() - 1), c = d - 1, b0 = d - 2 * (sides + 1), a0 = b0 - 1;
                        triangles.insert(triangles.end(), {a0, b0, c, c, b0, d});
                    }
                }
        }
        for (size_t i = 0; i < triangles.size(); i += 3)
        {
            auto &a = vertices[triangles[i]], &b = vertices[triangles[i + 1]], &c = vertices[triangles[i + 2]];
            auto n = Cross(b.Position - a.Position, c.Position - a.Position);
            a.Normal += n;
            b.Normal += n;
            c.Normal += n;
        }
        for (auto &v : vertices)
        {
            v.Normal = Unit(v.Normal, {0, 0, 1});
            auto t = Unit(Cross({0, 1, 0}, v.Normal), {1, 0, 0});
            v.Tangent = {t.x, t.y, t.z, 1};
        }
        auto m = std::make_shared<GpuMeshData>();
        renderer.Mesh = m;
        m->Name = jersey ? "sports_jersey" : bodice ? "high_collar" : "mandarin";
        m->IndexSize = 4;
        m->IndexBytes.resize(triangles.size() * 4);
        std::memcpy(m->IndexBytes.data(), triangles.data(), m->IndexBytes.size());
        m->Submeshes = {{0, int(triangles.size())}};
        rig.SetMesh(renderer, vertices);
        m->Validate();
        renderer.Diffuse = jersey ? jersey : Brocade(pattern, clothes, collar - hem, bodice, cut);
        auto material = std::make_shared<GpuMaterialData>();
        material->Name = m->Name;
        if (jersey)
        {
            material->Floats["IndependentGloss"] = .38f;
            material->Floats["IndependentMetal"] = .04f;
        }
        else if (bodice)
        {
            material->Floats["IndependentGloss"] = .51f;
            material->Floats["IndependentMetal"] = .24f;
        }
        material->Colors["_Color"] = {1, 1, 1, 1};
        renderer.Materials.push_back(std::move(material));
    }
}
