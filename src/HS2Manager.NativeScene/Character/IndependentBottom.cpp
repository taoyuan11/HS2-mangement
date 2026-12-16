#include "Character/IndependentCostume.h"
#include "Character/IndependentAppearance.h"
#include "Character/IndependentGarment.h"
#include <cmath>

namespace hs2::independent
{
    using namespace sim;

    namespace
    {
        float Ease(float t)
        {
            t = std::clamp(t, 0.f, 1.f);
            return t * t * (3 - 2 * t);
        }

        void BindBelt(Vertex &v, float hip)
        {
            v.Attach(0);
            v.Indices[1] = 1;
            v.Weights[1] = Ease((v.Position.y - hip - .35f) / 1.6f);
            v.Weights[0] = 1 - v.Weights[1];
        }

        void TrouserLeg(Garment &cloth, const Rig &rig, int foot, std::span<const Vector3> points,
                        std::span<const Corner> body)
        {
            const auto ankle = rig.Rest[foot], knee = rig.Rest[foot - 1], hip = rig.Rest[foot - 2];
            constexpr int rings = 54;

            struct Slice
            {
                float X, Y, Z, HalfWidth, Depth;
            };

            std::array<Slice, rings + 1> rows;
            // 逐截面量左右裤筒，裆部并入同一腰片。限定采样半径，避免把手指和另一条腿算进来。
            for (int i = 0; i <= rings; ++i)
            {
                float t = float(i) / rings;
                float y = std::lerp(ankle.y + .22f, hip.y + .32f, t);
                auto a = y < knee.y ? ankle : knee;
                auto b = y < knee.y ? knee : hip;
                auto p = Lerp(a, b, std::clamp((y - a.y) / std::max(.1f, b.y - a.y), 0.f, 1.f));
                float radius = .34f + .17f * std::sin(t * 3.14f) + .34f * Ease((t - .48f) * 2.f);
                float lo = p.x - radius, hi = p.x + radius, front = p.z + radius, back = p.z - radius;
                for (const auto &c : body)
                {
                    auto q = points[c.Index];
                    if (ankle.x * q.x <= 0 || std::abs(q.y - y) > .16f || std::abs(q.x - p.x) > 1.02f)
                        continue;
                    lo = std::min(lo, q.x);
                    hi = std::max(hi, q.x);
                    front = std::max(front, q.z);
                    back = std::min(back, q.z);
                }
                rows[i] = {.5f * (lo + hi), y, .5f * (front + back), .5f * (hi - lo) + .065f,
                           .5f * (front - back) + .08f};
            }
            cloth.Tube(64, rings,
                       [&](Vertex &v, float a, float u, int i)
                       {
                           auto &r = rows[i];
                           float t = float(i) / rings;
                           float kneeFold = std::exp(-68 * (t - .48f) * (t - .48f));
                           float fold = .015f * std::sin(117 * t + 2.7f * std::sin(a)) * (kneeFold + .3f);
                           float cuff = .035f * Ease((.072f - t) * 42);
                           v.Position = {r.X + (r.HalfWidth + fold + cuff) * std::sin(a), r.Y,
                                         r.Z + (r.Depth + fold + cuff) * std::cos(a)};
                           v.UV = {u, t * .80f};
                           v.Attach(foot - 1);
                           v.Indices[1] = float(foot - 2);
                           v.Weights[1] = Ease(.5f + (r.Y - knee.y) / 1.32f);
                           v.Weights[0] = 1 - v.Weights[1];
                           v.Weights[2] = Ease((t - .82f) / .17f);
                           v.Weights[1] *= 1 - v.Weights[2];
                       });
        }
    }

    void BuildBottom(NativeSceneRenderer &renderer, const Rig &rig, const Parameter &garment, const CostumeHints &hints,
                     std::span<const Vector3> points, std::span<const Corner> body, bool pants)
    {
        Garment cloth;
        float hip = rig.Rest[0].y, belt = rig.Rest[1].y + .25f;
        auto dye = Color(ItemAt(garment.Get("colorInfo"), 0).Get("baseColor"));
        Vector3 color{dye.x, dye.y, dye.z};
        if (std::min({dye.x, dye.y, dye.z}) > .78f)
        {
            if (pants && hints.BeltSeam)
                color = {.19f, .19f, .23f};
            else
                color = Lerp(color, hints.LowerFabric, hints.LowerDyeWeight);
        }
        if (pants)
            for (int foot : {10, 16})
                TrouserLeg(cloth, rig, foot, points, body);
        // 裤腰向下盖住裤裆的接缝。长裙在臀围以下放量，沿及踝下摆逐渐加深纵向褶裥。
        int rings = pants ? 26 : 74;
        float hem = pants ? rig.Rest[8].y - .65f : std::max(.34f, rig.Rest[10].y - .21f);
        cloth.Tube(128, rings,
                   [&](Vertex &v, float a, float u, int i)
                   {
                       float t = 1 - float(i) / rings;
                       float y = std::lerp(belt, hem, t);
                       float seat = Ease((belt - y) / std::max(1.f, belt - hip + .07f));
                       float flare = pants ? 0.f : Ease((hip - y) / std::max(1.f, hip - hem));
                       float ripple = std::cos(14 * a + t * .8f) + .29f * std::cos(28 * a - t * .45f);
                       float pleat = flare * (.17f * ripple + .91f);
                       float depth = .904f + .31f * seat + .78f * pleat;
                       float width = 1.25f + .61f * seat + pleat;
                       if (pants)
                           y += .32f * Ease((t - .77f) * 4.35f) * std::abs(std::sin(a));
                       else
                           y += .094f * ripple * flare;
                       v.Position = {width * std::sin(a), y, .31f * (1 - seat) + depth * std::cos(a)};
                       v.UV = {u, 1 - t * (pants ? .20f : 1.f)};
                       BindBelt(v, hip);
                   });
        cloth.Publish(renderer, rig, pants ? "tailored_trousers" : "long_skirt", 512, 1024,
                      [&](float u, float v)
                      {
                          float stripe = std::abs(std::abs(u - .5f) - .25f);
                          float weave = .014f * std::cos(1100 * u + 243 * v) + .017f * std::sin(1850 * v);
                          float welt = Ease(1 - 236 * stripe);
                          float band = v > .943f ? .55f : v < .032f ? .68f : .94f;
                          float thread = std::abs(v - .04f) < .002f || std::abs(v - .94f) < .002f ? .16f : 0;
                          if (!pants)
                              band *= .94f + .06f * std::cos(87.96f * u + .8f * (1 - v));
                          return color * (band + weave - .23f * welt) + Vector3{.92f, .84f, .68f} * thread;
                      });
        renderer.Materials.front()->Floats["IndependentGloss"] = pants ? .34f : .19f;
    }
}
