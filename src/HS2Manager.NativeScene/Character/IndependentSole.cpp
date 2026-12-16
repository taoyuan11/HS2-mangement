#include "Character/IndependentCostume.h"
#include "Character/IndependentGarment.h"
#include <algorithm>
#include <cmath>

namespace hs2::independent
{
    using namespace sim;

    // 从各自鞋底的支撑点取水平外廓，单独生成底台。鞋面和鞋带沿用有限的足弓角度与原 UV。
    void AddPlatform(NativeCharacterScene &scene, const Rig &rig, const NativeSceneRenderer &shoe, float rise)
    {
        if (rise <= PlatformStart || !shoe.Mesh)
            return;
        Garment plate;
        const auto &m = *shoe.Mesh;
        constexpr int sides = 64;
        for (int foot : {10, 16})
        {
            std::vector<Vector3> base;
            float low = FLT_MAX;
            for (int i = 0; i < m.VertexCount; ++i)
            {
                Vector3 p{m.Read(0, i, 0), m.Read(0, i, 1), m.Read(0, i, 2)};
                if (p.x * rig.Rest[foot].x <= 0)
                    continue;
                low = std::min(low, p.y);
                base.push_back(p);
            }
            std::erase_if(base,
                          [&](Vector3 p)
                          {
                              return p.y > low + .23f;
                          });
            if (base.size() < 3)
                continue;
            std::array<Vector3, sides> outline{};
            Vector3 center{};
            for (int i = 0; i < sides; ++i)
            {
                float a = 2 * std::numbers::pi_v<float> * (float(i) / sides - .5f);
                Vector3 direction{std::sin(a), 0, std::cos(a)};
                float end = -FLT_MAX;
                for (auto p : base)
                    end = std::max(end, Dot(p, direction));
                // 宽度小的软最大值用于消除缝线处的离群点，前掌与后跟均取真实鞋楦尺寸。
                float sum = 0;
                for (auto p : base)
                {
                    float w = std::exp(62 * (Dot(p, direction) - end));
                    outline[i] += p * w;
                    sum += w;
                }
                outline[i] = outline[i] / sum;
                center += outline[i] / float(sides);
            }
            constexpr float levels[]{0, 0, .04f, .10f, .14f, .17f, .29f, .69f, .83f, .86f, .94f, 1, 1};
            constexpr float scale[]{0, .935f, .99f, 1, 1, .974f, .989f, .954f, .973f, .996f, 1, .974f, 0};
            plate.Tube(sides, int(std::size(levels)) - 1,
                       [&](Vertex &v, float, float u, int j)
                       {
                           auto edge = outline[int(u * sides + .5f) % sides];
                           auto p = center + (edge - center) * scale[j];
                           p.y = std::lerp(-rise + .027f, low + .125f, levels[j]);
                           v.Position = p;
                           v.UV = {u, levels[j]};
                           v.Attach(foot);
                       });
        }
        if (plate.Vertices.empty())
            return;
        auto part = std::make_shared<NativeSceneRenderer>();
        part->Node = shoe.Node;
        part->Part = shoe.Part;
        part->Role = shoe.Role;
        part->Slot = shoe.Slot;
        plate.Publish(*part, rig, "platform_sole", 256, 256,
                      [](float u, float v)
                      {
                          float trim = v > .82f && v < .88f ? .21f : .0f;
                          float ridges = .019f * std::cos(318 * v) + (v < .12f ? .025f * std::cos(176 * u) : 0);
                          return Vector3{.127f, .134f, .158f} + Vector3{1, 1, 1} * (trim + ridges);
                      });
        scene.Renderers.push_back(part);
    }
}
