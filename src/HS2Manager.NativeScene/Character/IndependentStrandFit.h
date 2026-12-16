#pragma once
#include "Character/IndependentContours.h"

namespace hs2::independent
{
    // 用颅心坐标表示发根、发冠与后颈的局部曲率。参数来自独立网格的多视角重投影拟合。
    // 每个角色只解算一次控制点。所有发片使用相同的位移及微分，避免在分片处产生裂缝。
    struct StrandFit
    {
        std::array<Vector3, 12> Values{};
        bool Active = false;

        static bool Applies(const GpuMaterialData &material)
        {
            const auto &f = material.Floats;
            auto value = [&](const char *name)
            {
                auto p = f.find(name);
                return p != f.end() && std::isfinite(p->second) ? p->second : 0.f;
            };
            return f.contains("IndependentHair") && !f.contains("IndependentOrnament") &&
                   value("IndependentStrandMask") > 0 && value("_HighLight") > 0 && value("_HairThickness") < .5f;
        }

        void Configure(const Parameter &body, const Parameter &face, bool accessory = false)
        {
            using namespace sim;
            Active = false;
            Values = {};
            if (body.Children.size() <= 9 || face.Children.size() < 3)
                return;
            static constexpr int roots[6][12][3]{
                {
                    {-2202, 4293, 241}, {-667, 100, -13363}, {978, 6522, 20690},
                    {2114, 1901, 6136}, {-3461, 4103, 5603}, {2547, -887, 5076},
                    {5528, -16966, -62}, {-1915, 3582, 2908}, {383, 9680, 12292},
                    {-1312, 12194, 6114}, {2453, -3137, 4808}, {250, 5895, -9965}
                },
                {
                    {-2304, -6364, -359}, {1186, -256, -2517}, {499, -303, 7182},
                    {2631, 3063, 861}, {-1359, 197, 3048}, {-221, -139, 1189},
                    {1303, 2906, -210}, {-239, -1890, -106}, {1160, 3092, -1795},
                    {-129, -1256, -740}, {1121, 686, 2074}, {-642, 606, -2507}
                },
                {
                    {336, -19356, 3421}, {-9120, 4826, 1407}, {-241, -16141, -1812},
                    {4658, -2331, -6157}, {-221, -2218, 783}, {-3153, 221, -427},
                    {3157, -2018, -222}, {-731, 4613, -157}, {-729, 1965, -586},
                    {1007, -3837, 2251}, {3398, -9928, -795}, {-750, 1384, 2545}
                },
                {
                    {1165, -483, 552}, {266, -923, 926}, {737, -5316, -3374},
                    {-41, -1426, 233}, {-952, 876, -410}, {-352, 1202, 245},
                    {-1868, 50, -194}, {-341, 3011, 509}, {-1217, -1665, 618},
                    {-424, 470, 248}, {-712, -1615, -671}, {-100, 999, 632}
                },
                {
                    {-621, -7430, -3212}, {889, 3391, -4323}, {-2069, 10852, 699},
                    {1495, -4794, 5939}, {-2223, 2287, 266}, {1604, 1421, 4061},
                    {294, 1124, -5615}, {-525, 4401, 744}, {481, 8556, 1664},
                    {-866, 7568, -2645}, {1008, 1878, -920}, {856, -4592, -2447}
                },
                {
                    {1168, 3959, 6857}, {3928, -2523, 2976}, {2080, -7710, -9391},
                    {-2044, 541, 147}, {-1916, 531, -2863}, {-82, 2213, -173},
                    {-2277, -6361, 494}, {-393, 3095, 1165}, {1247, -5493, 3412},
                    {326, -113, 1197}, {-1049, -3574, -934}, {-388, 1025, 2402}
                }};
            static constexpr int mounted[6][12][3]{
                {
                    {367, 3232, -3109}, {6173, -1256, 14710}, {-4789, -428, 693},
                    {7047, 3118, 9985}, {-6952, -6215, 1646}, {3141, 3592, 1473},
                    {-4226, 6697, 10440}, {106, 16990, 9504}, {-3760, 5932, 4281},
                    {-4436, 3673, 14071}, {4709, -2431, 11603}, {-4421, -1135, -8821}
                },
                {
                    {665, -759, -2469}, {5264, 3254, -3747}, {-6284, 2558, 6633},
                    {7538, 9068, 9879}, {-5593, -296, 1933}, {-3686, 1802, 4112},
                    {2675, -1452, -3256}, {3791, 3571, -1231}, {6485, -413, 2530},
                    {-3115, -666, -5879}, {2751, 3142, 1276}, {593, -4232, -6035}
                },
                {
                    {-5748, -13261, 1137}, {-2350, 2068, 318}, {-2405, -4902, 6783},
                    {10198, 2697, -309}, {-5643, -1482, 1226}, {-3130, 498, -1052},
                    {182, 1879, -2175}, {26, 3871, 991}, {4495, 2212, 3475},
                    {-645, -608, -845}, {669, -3143, -45}, {-2156, -2474, -3228}
                },
                {
                    {63, -7549, -5525}, {567, -1114, -1989}, {3032, -5883, -1731},
                    {-1798, -8365, -864}, {-781, 843, 181}, {-1203, 251, 2},
                    {-1136, -4245, 589}, {-1109, 1121, -2112}, {-2247, -359, -956},
                    {315, -2376, -95}, {-230, -7337, -1992}, {589, 474, 600}
                },
                {
                    {-562, -3999, -1586}, {-873, 726, -1435}, {1387, -3703, -4031},
                    {-2728, -4772, -1979}, {108, -266, -17}, {-1064, 47, -142},
                    {254, -4141, 2417}, {-585, 501, -1994}, {-511, -1636, 433},
                    {498, -3324, 948}, {-501, -4500, -1540}, {944, 732, 2368}
                },
                {
                    {1839, 10760, -6108}, {2480, -2609, -2385}, {-915, -5850, -885},
                    {-440, -3867, 4651}, {-1898, 1348, -952}, {-4947, 2072, 1866},
                    {2283, -3879, 1866}, {-545, 1867, -3993}, {750, -1674, 3186},
                    {1789, -3278, -2301}, {1181, -1147, -799}, {2171, 5212, -1973}
                }};
            auto &coefficients = accessory ? mounted : roots;
            const float gain = accessory ? 1.94e-6f : 1.24e-6f;
            auto slider = [](const Parameter &p, size_t index, float center, float spread)
            {
                float v = float(p.Children[index].Number);
                return std::clamp(((std::isfinite(v) ? v : .5f) - center) / spread, -1.55f, 1.55f);
            };
            float factors[]{1, slider(body, 0, .64f, .22f), slider(body, 9, .16f, .12f),
                            slider(face, 0, .14f, .096f), slider(face, 1, .34f, .12f), slider(face, 2, .22f, .16f)};
            for (size_t i = 0; i < Values.size(); ++i)
                for (size_t j = 0; j < std::size(factors); ++j)
                {
                    auto &v = coefficients[j][i];
                    Values[i] += Vector3{float(v[0]), float(v[1]), float(v[2])} * (gain * factors[j]);
                }
            Active = true;
        }

        LocalDeformation Evaluate(Vector3 p, float weight) const
        {
            using namespace sim;
            const float radius = std::sqrt(p.x*p.x + .3721f*p.y*p.y + p.z*p.z);
            if (!Active || !(weight > 0) || !(radius < 4.7f))
                return {};
            // 饱和坐标 t / sqrt(1 + a t²) 的导数是分母的负三次幂。
            auto inv = [](float t) { return 1.f / std::sqrt(1 + .29f * t*t); };
            const float a = inv(p.x), b = inv(p.y), c = inv(p.z);
            const float x = a*p.x, y = b*p.y, z = c*p.z;
            using Ramp = IndependentContours::Ramp;
            const Ramp rise(p.y, -.74f, 1.37f), front(p.z, -.41f, .97f), outer(radius, 2.3f, 2.4f);
            const auto &v = Values;
            const auto displacement = v[0] + v[1]*(.76f*x) + v[2]*(.79f*y) + v[3]*(.79f*z) +
                                      v[4]*(.45f*x*y) + v[5]*(.5f*x*z) + v[6]*(.52f*y*z) +
                                      v[7]*(.51f*(x*x-.34f)) + v[8]*(.5f*(y*y-.34f)) + v[9]*(.5f*(z*z-.34f)) +
                                      v[10]*(.64f*rise.Value*front.Value) + v[11]*(.64f*(1-rise.Value)*(1-front.Value));
            auto dx = (v[1]*.76f + v[4]*(.45f*y) + v[5]*(.5f*z) + v[7]*(1.02f*x)) * (a*a*a);
            auto dy = (v[2]*.79f + v[4]*(.45f*x) + v[6]*(.52f*z) + v[8]*y) * (b*b*b) +
                      (v[10]*front.Value - v[11]*(1-front.Value)) * (.64f*rise.Slope);
            auto dz = (v[3]*.79f + v[5]*(.5f*x) + v[6]*(.52f*y) + v[9]*z) * (c*c*c) +
                      (v[10]*rise.Value - v[11]*(1-rise.Value)) * (.64f*front.Slope);
            auto grad = Product(p, {1, .3721f, 1}) * (-weight * outer.Slope / std::max(.001f, radius));
            const float w = weight * (1 - outer.Value);
            return {displacement*w, dx*w + displacement*grad.x, dy*w + displacement*grad.y,
                    dz*w + displacement*grad.z};
        }
    };
}
