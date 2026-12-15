#pragma once
#include "Character/IndependentContours.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>

namespace hs2::independent
{
    // 发片、头饰、背饰和臂饰的独立挂点形变。以绑定骨骼为原点，滑杆只在装配时求值。
    // 二次项保持近端曲率，较长的背饰另用三次交叉项。饱和坐标限制远端外推。
    struct AttachmentFit
    {
        enum Group : uint8_t { Fringe, Crown, Mantle, Ribbon, Count };
        using Field = std::array<Vector3, 17>;
        std::array<Field, Count> Fields{};
        bool Active = false;

        void Configure(const Parameter &body)
        {
            using namespace sim;
            Active = false;
            Fields = {};
            struct Range
            {
                uint8_t Index;
                float Center, Spread;
            };
            static constexpr Range ranges[]{
                {0, .64f, .22f}, {9, .16f, .12f}, {10, .70f, .21f}, {11, .32f, .14f}, {18, .20f, .58f}};
            if (body.Children.size() <= ranges[std::size(ranges) - 1].Index)
                return;
            std::array<float, std::size(ranges) + 1> factors{1};
            for (size_t i = 0; i < std::size(ranges); ++i)
            {
                auto r = ranges[i];
                float v = float(body.Children[r.Index].Number);
                factors[i + 1] = std::clamp(((std::isfinite(v) ? v : .5f) - r.Center) / r.Spread, -1.55f, 1.55f);
            }
            struct Term
            {
                Group Target;
                uint8_t Factor;
                int16_t Coefficients[17][3];
            };
            // 从多视角轮廓和局部位移误差联合求解。行序为 1,x,y,z,xy,xz,yz,x²,y²,z²,
            // xyz,xy²,xz²,yx²,yz²,zx²,zy²。单位为 1e-5。第 0 个因子是常量。
            static constexpr Term terms[]{
                // 发片挂点
                {Fringe, 0, {
                     {-403, -1452, 3237}, {1033, 923, -2075}, {1078, -974, 3337}, {426, -1949, -1025},
                     {135, 163, 2635}, {816, -832, 1058}, {547, -352, -1142}, {-285, 739, 1360},
                     {292, -304, -264}, {-110, 2125, 156}}},
                {Fringe, 1, {
                     {-378, -463, -35}, {1165, 446, -406}, {-487, -1878, 3198}, {1249, 669, 1655},
                     {-675, -15, 301}, {64, 593, 325}, {278, -294, -658}, {457, 1227, -514},
                     {757, 513, -492}, {-530, -565, -144}}},
                {Fringe, 2, {
                     {136, -3544, 954}, {-1784, -1536, 163}, {79, -445, 1351}, {1048, 1149, -1517},
                     {-320, -836, 65}, {710, 504, -419}, {-412, -1480, 32}, {380, 256, -142},
                     {425, 844, 79}, {-448, -733, 703}}},
                {Fringe, 3, {
                     {-507, 2188, 4282}, {491, 110, 0}, {983, 2421, -802}, {26, -549, 3412},
                     {741, 985, 465}, {-258, -575, 2276}, {-69, 622, -529}, {-180, 9, -600},
                     {33, 434, -2417}, {116, 1523, -2054}}},
                {Fringe, 4, {
                     {6, 58, -8}, {5, -25, 16}, {6, -13, -29}, {-3, -33, -19},
                     {-5, 12, -15}, {-6, 12, -11}, {-4, 0, 19}, {0, -5, 0},
                     {-4, -6, 16}, {0, -4, 10}}},
                {Fringe, 5, {
                     {-69, -1135, 4121}, {365, -1679, 848}, {-1120, -3669, -68}, {1766, -2485, -3354},
                     {136, 623, 222}, {-470, 2266, -215}, {697, -74, 352}, {136, -2, 322},
                     {-150, 422, 178}, {-51, -664, 212}}},
                // 随头部蒙皮的附件
                {Crown, 0, {
                     {948, -1088, -237}, {608, 222, -1231}, {1625, 3638, -2612}, {-2282, 514, 1751},
                     {-2063, -2595, 584}, {-880, -1116, 549}, {-4090, 2222, 1016}, {-1766, 1733, -1834},
                     {1563, 627, -3048}, {-1543, 1496, 1458}}},
                {Crown, 1, {
                     {-676, 781, -686}, {639, 2390, 181}, {896, 1218, 140}, {-262, -14, -4},
                     {333, 1310, -792}, {202, 54, -80}, {60, 118, -73}, {192, 279, 1320},
                     {-343, -392, -328}, {33, -28, 72}}},
                {Crown, 2, {
                     {-3282, 719, 999}, {-1832, 428, 3807}, {684, 2099, 1969}, {879, -1050, -954},
                     {-3, -396, 1513}, {-470, -1044, 165}, {-540, -343, 77}, {-503, -1205, -891},
                     {851, 647, 533}, {487, 117, -87}}},
                {Crown, 3, {
                     {-1349, -337, -70}, {-736, 291, -1111}, {-107, 3698, 1024}, {-318, -4211, -718},
                     {-142, -380, -149}, {338, -4423, -1110}, {919, 393, -697}, {-419, -148, -360},
                     {146, 2821, 489}, {-420, -90, 271}}},
                {Crown, 4, {
                     {-100, -7, 2}, {10, -46, -13}, {76, 8, 25}, {-4, -8, -10},
                     {1, 27, 8}, {-1, 2, 0}, {16, 2, -10}, {4, 1, 4},
                     {-10, -9, 1}, {9, -12, -5}}},
                {Crown, 5, {
                     {-501, 2304, -6250}, {-2999, -2002, -1588}, {1201, 1620, -2659}, {-1641, -1118, -1636},
                     {-380, 229, 254}, {-181, 1165, -169}, {132, -1245, -272}, {1089, 337, -299},
                     {597, -723, 1049}, {209, -796, 286}}},
                // 背部挂点
                {Mantle, 0, {
                     {1320, 372, 1381}, {-1312, -551, -2337}, {-927, 2055, 2524}, {2516, 237, -4940},
                     {1236, 705, 477}, {-913, -986, 2233}, {1677, 5636, -2603}, {-1378, 245, -1741},
                     {247, -1534, -919}, {412, 3355, -232}, {268, 49, 940}, {144, -857, -647},
                     {907, 963, 1748}, {1454, 4669, -881}, {-387, -3413, -789}, {-1426, 1595, -1028},
                     {-1580, -2977, -291}}},
                {Mantle, 1, {
                     {3848, 1848, -362}, {4693, 2607, -17}, {-1035, 6932, 330}, {144, -405, -1378},
                     {1321, 569, -401}, {-112, 460, 695}, {-29, -780, -163}, {-1165, -871, 1114},
                     {-964, 1686, 107}, {-423, -175, -204}, {71, 66, 7}, {75, -136, -305},
                     {-279, -199, -3}, {-363, 277, 342}, {34, -362, -45}, {-44, -178, -180},
                     {-54, -217, 110}}},
                {Mantle, 2, {
                     {-2415, -2262, 2689}, {860, -3820, -1856}, {673, 9123, 1983}, {428, 6788, 5683},
                     {494, -1190, 694}, {256, -1335, -596}, {592, -1496, -569}, {1148, 3685, -258},
                     {982, 614, -1538}, {-82, -1909, -712}, {-446, -90, -119}, {-627, 260, 376},
                     {-226, 560, -66}, {310, 943, -348}, {-94, -126, 174}, {247, 205, -79},
                     {67, -30, -139}}},
                // 左右上臂的悬挂饰物
                {Ribbon, 0, {
                     {3206, 4239, -16667}, {-5335, -11377, 2916}, {-1761, 2951, -12346}, {5103, 8057, 9085},
                     {-5107, -10235, -6297}, {908, -2994, 3009}, {-645, -380, 4621}, {760, 3521, -1733},
                     {-4776, -3103, -3484}, {5728, 5016, 5507}}},
            };
            for (auto &term : terms)
            {
                auto &field = Fields[term.Target];
                const float factor = factors.at(term.Factor) * .00001f;
                for (size_t i = 0; i < field.size(); ++i)
                {
                    const auto &c = term.Coefficients[i];
                    field[i] += Vector3{float(c[0]), float(c[1]), float(c[2])} * factor;
                }
            }
            Active = true;
        }

        // 输出的三个偏导以实际绑定空间为自变量，包含镜像、软限幅和远端衰减的导数。
        LocalDeformation Evaluate(Group group, Vector3 p, float side = 1) const
        {
            using namespace sim;
            const bool head = group == Fringe || group == Crown;
            const Vector3 scale = head ? Vector3{1, 1, 1} : Vector3{side / 3, 1.f / 6, .25f};
            float fade = 1;
            Vector3 gradient{};
            if (head)
            {
                p.y -= .49f;
                const auto radial = Vector3{p.x, .68f * p.y, p.z};
                float length = std::sqrt(LengthSquared(radial));
                if (length >= 5)
                    return {};
                IndependentContours::Ramp ramp(length, 2.4f, 2.6f);
                fade = 1 - ramp.Value;
                if (length > 2.4f)
                    gradient = Vector3{p.x, .68f * radial.y, p.z} * (-ramp.Slope / length);
            }
            else if (group == Mantle)
            {
                IndependentContours::Ramp ramp(-p.y, -1, 3);
                fade = .3f + .7f * ramp.Value;
                gradient.y = -.7f * ramp.Slope;
            }
            const auto local = Vector3{p.x * scale.x, p.y * scale.y, p.z * scale.z};
            if (group == Ribbon)
            {
                float length = std::sqrt(LengthSquared(local));
                if (length <= .18f)
                    return {};
                IndependentContours::Ramp ramp(length, .18f, .82f);
                fade = ramp.Value;
                gradient = Vector3{local.x * scale.x, local.y * scale.y, local.z * scale.z} * (ramp.Slope / length);
            }
            auto compress = [](float v) { return 1.f / std::sqrt(1.f + .39f * v * v); };
            const float a = compress(local.x), b = compress(local.y), c = compress(local.z);
            const float x = local.x * a, y = local.y * b, z = local.z * c;
            auto &w = Fields[group];
            Vector3 d = w[0] + w[1] * x + w[2] * y + w[3] * z + w[4] * (x*y) + w[5] * (x*z) + w[6] * (y*z) +
                        w[7] * (x*x) + w[8] * (y*y) + w[9] * (z*z);
            Vector3 dx = w[1] + w[4] * y + w[5] * z + w[7] * (2*x);
            Vector3 dy = w[2] + w[4] * x + w[6] * z + w[8] * (2*y);
            Vector3 dz = w[3] + w[5] * x + w[6] * y + w[9] * (2*z);
            if (group == Mantle)
            {
                d += w[10] * (x*y*z) + w[11] * (x*y*y) + w[12] * (x*z*z) + w[13] * (y*x*x) +
                     w[14] * (y*z*z) + w[15] * (z*x*x) + w[16] * (z*y*y);
                dx += w[10] * (y*z) + w[11] * (y*y) + w[12] * (z*z) + w[13] * (2*y*x) + w[15] * (2*z*x);
                dy += w[10] * (x*z) + w[11] * (2*x*y) + w[13] * (x*x) + w[14] * (z*z) + w[16] * (2*z*y);
                dz += w[10] * (x*y) + w[12] * (2*x*z) + w[14] * (2*y*z) + w[15] * (x*x) + w[16] * (y*y);
            }
            if (head)
            {
                float g = 1.f / std::sqrt(1.f + 10.f * LengthSquared(d));
                auto limit = [&](Vector3 v) { return (v - d * (10.f * g * g * Dot(d, v))) * g; };
                dx = limit(dx);
                dy = limit(dy);
                dz = limit(dz);
                d = d * g;
            }
            auto reflect = [side](Vector3 v) { return Vector3{v.x * side, v.y, v.z}; };
            return {reflect(d * fade),
                    reflect(dx * (fade * scale.x * a*a*a) + d * gradient.x),
                    reflect(dy * (fade * scale.y * b*b*b) + d * gradient.y),
                    reflect(dz * (fade * scale.z * c*c*c) + d * gradient.z)};
        }

        void Apply(const Rig &rig, const Vertex &v, Vector3 position, bool strands, LocalDeformation &shape) const
        {
            using namespace sim;
            if (!Active)
                return;
            LocalDeformation delta;
            for (int k = 0; k < 4; ++k)
            {
                const float weight = v.Weights[k], index = v.Indices[k];
                if (!(weight > 0 && index >= 0 && index < float(rig.Rest.size())))
                    continue;
                int bone = int(index);
                Group group;
                if (strands && bone == Rig::HairRoot + 1)
                {
                    group = Fringe;
                    bone = Rig::Head;
                }
                else if (strands)
                    continue;
                else if (bone == Rig::Head)
                    group = Crown;
                else if (bone == rig.Back)
                    group = Mantle;
                else if (bone == Rig::LeftArm || bone == Rig::RightArm)
                    group = Ribbon;
                else
                    continue;
                auto local = Evaluate(group, position - rig.Rest[bone], bone == Rig::RightArm ? -1.f : 1.f);
                delta.Move += local.Move * weight;
                delta.Dx += local.Dx * weight;
                delta.Dy += local.Dy * weight;
                delta.Dz += local.Dz * weight;
            }
            shape.Then(delta);
        }
    };
}
