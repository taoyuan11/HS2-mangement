#pragma once
#include "Character/IndependentProportions.h"
#include <array>
#include <cmath>
#include <cstdint>

namespace hs2::independent
{
    // 静态绑定空间中的局部形变。位置、切线和法线共用同一个微分，UV 接缝处也取相同的值。
    struct LocalDeformation
    {
        Vector3 Move{}, Dx{}, Dy{}, Dz{};

        Vector3 Direction(Vector3 t) const
        {
            using namespace sim;
            return t + Dx * t.x + Dy * t.y + Dz * t.z;
        }

        void Then(const LocalDeformation &after)
        {
            using namespace sim;
            Move += after.Move;
            Dx = after.Direction(Dx) + after.Dx;
            Dy = after.Direction(Dy) + after.Dy;
            Dz = after.Direction(Dz) + after.Dz;
        }

        Vector3 Normal(Vector3 n) const
        {
            using namespace sim;
            const auto x = Dx + Vector3{1, 0, 0}, y = Dy + Vector3{0, 1, 0}, z = Dz + Vector3{0, 0, 1};
            return Unit(Cross(y, z) * n.x + Cross(z, x) * n.y + Cross(x, y) * n.z, n);
        }
    };

    struct IndependentContours
    {
        struct Profile
        {
            Vector3 Neutral, First, Second, Third;

            Vector3 At(float a, float b, float c) const
            {
                using namespace sim;
                return Neutral + First * a + Second * b + Third * c;
            }
        };
        struct Landmark
        {
            float CenterX, Drop, RadiusX, RadiusY, Near, Depth;
            float Y, Z, Width, Height, X, Tilt, Slope, Curve;
        };
        // 三次平滑阶跃及对输入的导数。两端的斜率都是零。
        struct Ramp
        {
            float Value, Slope;
            Ramp(float x, float origin, float range)
            {
                auto t = std::clamp((x - origin) / range, 0.f, 1.f);
                Value = t * t * (3 - 2 * t);
                Slope = 6 * t * (1 - t) / range;
            }
        };

        static constexpr int Bands = 9;
        // 局部坐标、前后插值和支撑范围都在绑定空间求导，长袖与手臂、长靴与腿
        // 使用同一连续场。梯度包含局部坐标随骨架方向旋转产生的交叉项。
        struct Field
        {
            std::array<Vector3, Bands> Front{}, Back{};

            void Apply(float h, Vector3 gradH, float side, Vector3 gradSide, float w, Vector3 gradW,
                       float lateral, float slope, LocalDeformation &out) const
            {
                using namespace sim;
                if (w <= 0)
                    return;
                Vector3 d{}, dh{}, df{};
                for (int i = 0; i < Bands; ++i)
                {
                    float q = (h - .01f) * 5.65f - (i - 1);
                    if (std::abs(q) > 4.f)
                        continue;
                    float k = std::exp(-1.06f * q * q);
                    auto difference = Front[i] - Back[i];
                    auto value = (Back[i] + difference * side) * k;
                    d += value;
                    dh += value * (-2.12f * q * 5.65f);
                    df += difference * k;
                }
                Vector3 scale{lateral, 1, 1};
                auto gradient = [&](float a, float b, float c)
                {
                    return Product(d * a + dh * (w * b) + df * (w * c), scale);
                };
                out.Move += Product(d, scale) * w;
                out.Dx += gradient(gradW.x, gradH.x, gradSide.x) + Vector3{d.x * w * slope, 0, 0};
                out.Dy += gradient(gradW.y, gradH.y, gradSide.y);
                out.Dz += gradient(gradW.z, gradH.z, gradSide.z);
            }
        };
        Field Trunk, Legs, Sleeves;
        BindAdjustment MainHair{}, MountedHair{};
        Vector3 Shoulder{}, ArmAxis{}, AlongArm{};
        float Foot{}, InverseLeg{};
        Vector3 Head{};
        float Hips{}, InverseHeight{};
        bool Active = false;

        std::array<Landmark, 8> Features{};

        void ConfigureFace(const Parameter *face)
        {
            // 眼眶、眉弓、鼻梁、鼻尖、嘴唇、下颌、下巴、面颊。共用对称的局部坐标。
            static constexpr std::array<Landmark, 8> base{{
                {.27f, .226f, .245f, .144f, .36f, .31f,
                 .00004f, .0003f, -.0044f, .0016f, .00111f, -.00671f, -.00599f, .00008f},
                {.299f, .078f, .278f, .082f, .31f, .31f,
                 .00273f, .00446f, -.00269f, -.00013f, .00311f, .00168f, 0, 0},
                {0, .319f, .13f, .21f, .47f, .36f,
                 .00363f, .00353f, .00732f, -.00313f, 0, 0, 0, 0},
                {.026f, .504f, .135f, .101f, .49f, .27f,
                 .0015f, -.00283f, -.0034f, -.00279f, 0, 0, .00109f, -.00223f},
                {0, .706f, .193f, .106f, .37f, .32f,
                 -.00056f, .00079f, .00012f, .00244f, 0, -.00231f, .00077f, .00013f},
                {.248f, .785f, .313f, .269f, .13f, .45f,
                 .00006f, -.00124f, .00232f, -.00134f, -.00238f, .00034f, .00214f, 0},
                {0, .946f, .25f, .177f, .16f, .51f,
                 .00014f, -.00058f, -.01205f, -.00139f, 0, 0, -.00038f, 0},
                {.365f, .495f, .213f, .282f, .11f, .48f,
                 .00101f, -.00693f, -.00078f, .00136f, -.00115f, 0, 0, 0},
            }};
            Features = base;
            if (!face)
                return;
            // 直接滑杆和上、下半脸的宽深响应相互独立。先给每张卡求一次有界系数，
            // 顶点阶段仍使用连续的对称权重和相同的几何微分。
            std::array<float, 54> values{};
            auto set = [&](size_t index, float center, float scale)
            {
                if (index < face->Children.size())
                {
                    auto raw = face->Children[index].Number;
                    if (std::isfinite(raw))
                        values[index] = float(std::clamp((raw - center) * scale, -1.5, 1.5));
                }
            };
            set(1, .311f, 4.77f);
            set(2, .182f, 5.85f);
            set(3, .456f, 5.85f);
            set(4, .339f, 5.85f);
            set(5, .204f, 4.2f);
            set(6, .17f, 5.85f);
            set(7, .496f, 5.85f);
            set(8, .128f, 5.85f);
            set(9, 1.037f, 5.85f);
            set(10, .29f, 5.85f);
            set(11, .24f, 5.85f);
            set(12, .516f, 5.85f);
            set(13, .495f, 5.85f);
            set(14, .348f, 5.85f);
            set(15, .366f, 3.27f);
            set(16, .372f, 5.85f);
            set(18, .336f, 5.09f);
            set(19, .589f, 5.85f);
            set(20, .49f, 5.85f);
            set(21, .132f, 5.16f);
            set(22, .652f, 5.85f);
            set(23, .366f, 5.85f);
            set(24, .522f, 5.85f);
            set(25, .75f, 3.65f);
            set(28, .44f, 4.32f);
            set(32, .3f, 5.85f);
            set(33, .499f, 5.85f);
            set(34, .269f, 5.85f);
            set(35, .47f, 5.85f);
            set(36, .208f, 5.85f);
            set(37, .413f, 5.85f);
            set(40, .52f, 5.85f);
            set(44, .361f, 4.62f);
            set(47, .837f, 5.85f);
            set(48, .312f, 4.8f);
            set(49, .854f, 4.25f);
            set(50, .268f, 5.85f);
            set(51, .175f, 5.85f);
            set(52, .742f, 5.85f);
            set(53, -.2f, 5.48f);
            // 眼眶
            Features[0].Y += .00751f * values[19] + .00148f * values[2];
            Features[0].Z += .00451f * values[21] + .00003f * values[1];
            Features[0].Width -= .00009f * values[22] - .00017f * values[2];
            Features[0].Height -= .00014f * values[23] + .00164f * values[1];
            Features[0].X += .00373f * values[20] + .0004f * values[2];
            Features[0].Tilt -= .00104f * values[24] - .00091f * values[2];
            Features[0].Slope -= .00162f * values[25] + .00006f * values[1];
            Features[0].Curve += .00116f * values[28] + .00184f * values[1];
            // 眉弓
            Features[1].Y -= .00557f * values[19] - .00179f * values[2];
            Features[1].Z -= .00019f * values[1];
            Features[1].Width += .00106f * values[22] - .00063f * values[2];
            Features[1].Height -= .0014f * values[2] - .00145f * values[1];
            Features[1].X -= .00033f * values[20] - .00098f * values[2];
            Features[1].Tilt -= .00136f * values[24] - .00117f * values[2];
            // 鼻梁
            Features[2].Y -= .00046f * values[36] + .00195f * values[2];
            Features[2].Z += .00062f * values[33] - .00217f * values[1];
            Features[2].Width += .00548f * values[37] - .00008f * values[2];
            Features[2].Height -= .0006f * values[32] + .00074f * values[1];
            // 鼻尖
            Features[3].Y += .00289f * values[32] - .00016f * values[4];
            Features[3].Z += .00074f * values[33] - .00068f * values[3];
            Features[3].Width += .00108f * values[35] - .00034f * values[4];
            Features[3].Height += .00015f * values[44] + .00028f * values[3];
            Features[3].Slope += .00026f * values[34] + .00013f * values[3];
            Features[3].Curve -= .00014f * values[40] + .00018f * values[3];
            // 嘴唇
            Features[4].Y -= .00438f * values[47] + .00021f * values[4];
            Features[4].Z += .0048f * values[50] + .00132f * values[3];
            Features[4].Width += .00238f * values[48] - .00064f * values[4];
            Features[4].Height += .00365f * values[49] + .00011f * values[3];
            Features[4].Tilt += .00119f * values[53];
            Features[4].Slope -= .00014f * values[51] + .00005f * values[3];
            Features[4].Curve += .00217f * values[52] + .00015f * values[3];
            // 下颌
            Features[5].Y -= .00597f * values[6] + .00292f * values[4];
            Features[5].Z += .00993f * values[7] + .00351f * values[3];
            Features[5].Width -= .00258f * values[5] - .003f * values[4];
            Features[5].Height -= .00258f * values[9] + .00004f * values[3];
            Features[5].X -= .0034f * values[4];
            Features[5].Tilt += .00151f * values[8] + .00018f * values[4];
            Features[5].Slope -= .00037f * values[7] - .0004f * values[3];
            // 下巴
            Features[6].Y -= .01348f * values[11] + .00221f * values[4];
            Features[6].Z += .00579f * values[12] + .00255f * values[3];
            Features[6].Width += .00206f * values[10] + .00072f * values[4];
            Features[6].Height += .00219f * values[9] - .00105f * values[3];
            Features[6].Slope += .00061f * values[8] - .00005f * values[3];
            // 面颊
            Features[7].Y -= .00059f * values[13] + .00111f * values[4];
            Features[7].Z -= .00453f * values[14] + .00433f * values[3];
            Features[7].Width -= .0027f * values[18] - .00237f * values[4];
            Features[7].Height -= .00501f * values[16] + .00089f * values[3];
            Features[7].X += .00015f * values[15] + .00606f * values[4];
        }

        // 五官随头围、身高和上半脸比例联动。将共享的响应合并到现有局部坐标，
        // 仍由同一个连续曲面计算脸、眼睛和妆面的法线。零号因子为中性偏移。
        void FitFacialProportions(const Parameter &face, const Parameter &body)
        {
            if (face.Children.size() < 6 || body.Children.size() < 32)
                return;
            auto slider = [](const Parameter &p, size_t i, double center, double gain)
            {
                auto v = p.Children[i].Number;
                return std::isfinite(v) ? float(std::clamp((v - center) * gain, -1.5, 1.5)) : 0.f;
            };
            const float factors[]{
                1.f,
                slider(face, 1, 0.3115, 4.846),
                slider(face, 2, 0.1823, 6.061),
                slider(face, 3, 0.4565, 6.061),
                slider(face, 4, 0.3386, 6.061),
                slider(face, 5, 0.2036, 4.267),
                slider(body, 0, 0.6388, 4.572),
                slider(body, 9, 0.1604, 6.061),
                slider(body, 10, 0.6936, 5.234),
                slider(body, 11, 0.3161, 6.061),
                slider(body, 18, 0.2664, 1.599),
                slider(body, 31, 0.3779, 6.061),
            };
            struct Response
            {
                uint8_t Region, Factor;
                int16_t Y, Z, Width, Height, X, Tilt, Slope, Curve;
            };
            static constexpr Response terms[]{
                // 眼眶
                {0, 0, 183, 336, 343, 45, 378, -61, 11, -14},
                {0, 1, -81, -67, 0, 0, -28, 0, 0, 0},
                {0, 2, 39, 0, 0, 0, 0, 0, 0, 0},
                {0, 3, 27, 0, 0, -36, 40, 0, 0, 0},
                {0, 5, -31, 0, 0, 0, 0, 0, 0, 0},
                {0, 6, 207, -271, -26, -55, -222, 38, -41, -33},
                {0, 7, -173, -125, -99, 0, -335, 22, 0, 0},
                {0, 8, -48, -231, -209, 51, -131, 25, 0, 0},
                {0, 9, -122, 72, 32, -39, 104, 0, 0, 21},
                {0, 10, 36, 244, -127, -29, -201, 0, 0, 0},
                {0, 11, -22, -208, 0, -89, 28, 21, 0, 0},
                // 眉弓
                {1, 0, -32, 55, 35, -6, -108, 69, 0, 0},
                {1, 1, -21, 0, 0, 0, 0, 0, 0, 0},
                {1, 5, 48, 0, 0, 0, 0, 0, 0, 0},
                {1, 6, -47, 42, 0, 48, -29, 0, 0, 0},
                {1, 7, 77, 17, 0, 0, -16, 0, 0, 0},
                {1, 8, 0, -28, -15, 44, 0, -47, 0, 0},
                {1, 9, -65, -16, 0, 26, 23, 0, 0, 0},
                {1, 10, -143, 0, -37, -63, 36, -24, 0, 0},
                {1, 11, 0, 0, 0, 39, 0, 0, 0, 0},
                // 鼻尖
                {3, 0, -21, -215, -75, 51, 0, 0, 33, 6},
                {3, 1, 0, -68, 0, 0, 0, 0, 0, 0},
                {3, 3, 23, 0, 0, 0, 0, 0, 0, 0},
                {3, 5, 26, -40, 0, 0, 0, 0, 0, 0},
                {3, 6, 41, 0, 25, 0, 0, 0, 0, 0},
                {3, 7, 50, 24, -22, 0, 0, 0, 20, 0},
                {3, 8, -52, 43, -27, -35, 0, 0, 0, 0},
                {3, 9, 20, 17, 0, 0, 0, 0, 0, 0},
                {3, 10, 0, 150, -40, -36, 0, 0, -32, 0},
                {3, 11, 34, 0, 0, 0, 0, 0, 0, 0},
                // 嘴唇
                {4, 0, -132, -267, 239, 291, 0, -62, -14, -10},
                {4, 1, 27, -37, 0, 0, 0, 0, 0, 0},
                {4, 5, 38, -32, 0, 0, 0, 0, 0, 0},
                {4, 6, 0, 119, 0, 0, 0, -22, 0, 0},
                {4, 7, 123, 0, 27, 64, 0, 0, 0, 0},
                {4, 8, 0, 171, -57, -73, 0, 0, 0, 0},
                {4, 9, -55, 0, 23, 0, 0, 0, 0, 0},
                {4, 10, 70, 66, -87, -91, 0, 33, 0, 0},
                {4, 11, -55, 35, 0, 0, 0, 0, 0, 0},
                // 下巴
                {6, 0, 77, 335, 24, 3, 0, 0, 83, 0},
                {6, 1, 40, -110, 0, 0, 0, 0, 0, 0},
                {6, 3, 0, 54, 0, 0, 0, 0, 0, 0},
                {6, 5, 0, -49, 0, 28, 0, 0, 0, 0},
                {6, 6, 0, -118, -31, -52, 0, 0, -41, 0},
                {6, 7, 111, 84, 0, 51, 0, 0, 0, 0},
                {6, 8, 0, -52, -30, -50, 0, 0, -45, 0},
                {6, 9, 0, 0, 36, 0, 0, 0, 0, 0},
                {6, 10, -33, -239, 61, -26, 0, 0, 0, 0},
                {6, 11, 0, -46, 0, 0, 0, 0, 0, 0},
            };
            std::array<Landmark, 8> delta{};
            for (auto &term : terms)
            {
                auto &f = delta.at(term.Region);
                float gain = factors[term.Factor] * .00001f;
                f.Y += term.Y * gain;
                f.Z += term.Z * gain;
                f.Width += term.Width * gain;
                f.Height += term.Height * gain;
                f.X += term.X * gain;
                f.Tilt += term.Tilt * gain;
                f.Slope += term.Slope * gain;
                f.Curve += term.Curve * gain;
            }
            for (size_t k = 0; k < Features.size(); ++k)
            {
                const auto &d = delta[k];
                auto &f = Features[k];
                f.Y += std::clamp(d.Y, -.012f, .012f);
                f.Z += std::clamp(d.Z, -.017f, .017f);
                f.Width += std::clamp(d.Width, -.0075f, .0075f);
                f.Height += d.Height;
                f.X += std::clamp(d.X, -.014f, .014f);
                f.Tilt += d.Tilt;
                f.Slope += d.Slope;
                f.Curve += d.Curve;
            }
        }

        void Configure(const Rig &rig, const Parameter &body, const Parameter *face = nullptr)
        {
            using namespace sim;
            ConfigureFace(face);
            if (face)
                FitFacialProportions(*face, body);
            // 以髋部和肩关节的高度归一化。前后各九个宽度、高度和深度的控制量，
            // 在静止姿势下由多视角局部误差共同拟合。不使用任何相机或图片作为运行时输入。
            static constexpr Profile front[] = {
                {{-.01433f, .03308f, -.04695f}, {.00937f, .02203f, .0246f}, {.02717f, .00628f, -.01493f}, {-.01779f, -.01373f, -.00151f}},
                {{-.04875f, -.07053f, .05999f}, {.00857f, .02539f, .00033f}, {.04422f, -.0308f, .04228f}, {-.01254f, .00199f, -.00577f}},
                {{.03116f, .01751f, .1024f}, {.01501f, .00833f, .00363f}, {.02321f, -.02889f, .02699f}, {-.00487f, .01009f, -.00517f}},
                {{-.01849f, .00425f, .09824f}, {.0128f, .02461f, .00899f}, {-.00653f, -.00077f, .04409f}, {.00339f, -.01088f, -.01257f}},
                {{-.02751f, .01127f, -.02827f}, {.00452f, .04657f, .01257f}, {-.00355f, .0073f, .0533f}, {.00494f, -.01407f, -.00322f}},
                {{.07836f, -.06573f, .02928f}, {-.00274f, -.00816f, -.01199f}, {.05013f, -.05388f, .02272f}, {-.0084f, -.00125f, .00108f}},
                {{.00771f, .10705f, -.05593f}, {.02005f, -.00253f, -.0181f}, {.04176f, .11667f, -.02566f}, {-.01068f, -.03038f, -.01187f}},
                {{-.05234f, -.05059f, .01393f}, {.03891f, .02017f, .01324f}, {-.04139f, .03616f, -.01651f}, {-.01255f, -.01106f, -.05242f}},
                {{.07417f, .01579f, -.06845f}, {.01279f, -.04429f, .01366f}, {-.01021f, -.01381f, .00741f}, {-.00881f, .01006f, -.03759f}},
            };
            static constexpr Profile back[] = {
                {{.01192f, -.03037f, .03487f}, {.00619f, .05434f, .00116f}, {-.00336f, -.06356f, -.03681f}, {-.00693f, .01205f, .0104f}},
                {{-.02142f, .03256f, -.05226f}, {.00691f, -.00116f, .039f}, {-.02237f, -.03619f, -.00997f}, {-.00221f, -.01235f, .01083f}},
                {{.02732f, -.00311f, .00719f}, {.01446f, .00083f, .01546f}, {-.01559f, -.00211f, -.01071f}, {.0002f, .00041f, .00556f}},
                {{-.00975f, .01757f, -.0041f}, {.01707f, .01251f, -.02085f}, {-.02429f, -.01171f, -.01388f}, {.00402f, .01147f, -.00326f}},
                {{.0151f, -.04556f, -.03642f}, {.00713f, .01586f, -.01397f}, {-.01115f, -.04852f, .03271f}, {-.0002f, .00997f, -.00738f}},
                {{.02003f, .0482f, -.02485f}, {.00748f, .01121f, -.00644f}, {-.00399f, -.0173f, .03552f}, {-.00267f, -.00726f, -.0088f}},
                {{-.05219f, .128f, .03367f}, {-.00113f, .00583f, -.01835f}, {-.02704f, .06157f, -.00675f}, {.00572f, -.02054f, -.00967f}},
                {{-.03067f, -.02335f, .06087f}, {-.03043f, -.01569f, -.00676f}, {-.02641f, .02677f, -.01919f}, {.00794f, -.00912f, -.01388f}},
                {{.02555f, -.01699f, -.07697f}, {-.00918f, -.00786f, .00035f}, {-.00156f, .00976f, -.01022f}, {.00242f, -.00083f, -.00958f}},
            };
            static_assert(std::size(front) == Bands && std::size(back) == Bands);
            static constexpr Profile legs[2][Bands] = {
                {
                    {{-.01956f, .01991f, -.03161f}, {.0024f, -.00236f, .00023f}, {-.00692f, .02235f, -.0044f}, {.0028f, -.00106f, .00228f}},
                    {{.00597f, -.0127f, .00292f}, {-.0008f, -.0025f, .00013f}, {-.00051f, .00081f, -.0045f}, {.0018f, -.00021f, .00127f}},
                    {{-.01554f, -.03129f, -.00904f}, {-.00409f, -.00415f, .00625f}, {-.00001f, -.01238f, -.00428f}, {.00081f, .00344f, -.00239f}},
                    {{.02391f, .01266f, .01206f}, {.00251f, -.0021f, .00444f}, {-.0054f, -.00158f, .00258f}, {.00409f, .00691f, -.00804f}},
                    {{-.02214f, -.00773f, -.02125f}, {.0139f, .00081f, .00434f}, {.00309f, -.00423f, .00674f}, {.00433f, .01122f, -.0135f}},
                    {{.02114f, -.00868f, .02109f}, {.005f, .00109f, .00963f}, {.00792f, -.00727f, .00375f}, {.00055f, .0032f, -.00718f}},
                    {{.01936f, .02889f, .00407f}, {-.00342f, .0013f, .01519f}, {-.00069f, -.00056f, -.00681f}, {-.00159f, .00001f, .00961f}},
                    {{-.01348f, -.0251f, -.02614f}, {-.00142f, .00209f, .00956f}, {.00492f, -.0031f, .00809f}, {-.00016f, .00288f, .01127f}},
                    {{-.00078f, -.00307f, -.00187f}, {-.00013f, .0004f, .0013f}, {.00063f, -.00031f, .00427f}, {-.00002f, .00062f, .00207f}},
                },
                {
                    {{.02272f, -.00487f, .02634f}, {.0008f, -.00162f, -.00333f}, {-.01119f, .0152f, -.00216f}, {.00084f, .00045f, -.00397f}},
                    {{.00065f, -.0139f, -.00925f}, {.00275f, -.00058f, -.00714f}, {.0036f, .00468f, .00326f}, {.00114f, .00005f, -.00629f}},
                    {{-.0027f, .02062f, -.00122f}, {.00129f, -.00471f, -.00825f}, {.00157f, .00095f, -.00175f}, {.00221f, .00009f, -.00775f}},
                    {{.01545f, -.01361f, .02733f}, {.0022f, -.00085f, -.01376f}, {.00133f, .00867f, .0044f}, {.0036f, .00338f, -.01661f}},
                    {{-.01601f, .0434f, .00254f}, {.0075f, .00595f, -.01394f}, {-.00009f, -.00754f, .0046f}, {-.00034f, .00126f, -.01499f}},
                    {{.01301f, -.00788f, .00278f}, {.00625f, -.00499f, -.0157f}, {.00023f, -.01263f, .00302f}, {-.00547f, .00547f, -.00895f}},
                    {{.00819f, .01016f, .00736f}, {.00333f, -.00666f, -.00739f}, {.01449f, .00037f, -.01053f}, {-.0108f, .01248f, -.01718f}},
                    {{.01002f, .02723f, .01153f}, {-.0015f, -.00174f, .00136f}, {.00873f, .00027f, -.00166f}, {-.00355f, .00391f, -.00826f}},
                    {{.00272f, .00722f, .00012f}, {-.00045f, -.0004f, .0004f}, {.00052f, -.00062f, .00108f}, {-.00019f, .00038f, -.00113f}},
                },
            };
            static constexpr Profile sleeves[2][Bands] = {
                {
                    {{-.00034f, .0525f, -.05958f}, {-.02286f, -.01566f, -.00505f}, {.00317f, -.00696f, -.00041f}, {}},
                    {{-.05275f, -.0277f, -.0353f}, {.00617f, .05545f, .00289f}, {.0065f, -.00008f, -.00757f}, {}},
                    {{.04622f, .0628f, .02404f}, {.0181f, .01303f, .00744f}, {.00236f, -.00353f, -.0075f}, {}},
                    {{.05592f, .02195f, .03988f}, {.00095f, -.00124f, .00182f}, {-.00065f, -.00163f, -.0036f}, {}},
                    {{-.02198f, .01992f, .03053f}, {.00238f, .00217f, .00096f}, {.00131f, -.00149f, -.00143f}, {}},
                    {{-.0463f, .01872f, .02153f}, {.00609f, .00251f, .00503f}, {-.00226f, -.00598f, -.001f}, {}},
                    {{.03717f, .02529f, -.02096f}, {.00241f, .00119f, .00743f}, {-.00899f, -.0089f, -.00298f}, {}},
                    {{-.01151f, -.00375f, -.01101f}, {.01461f, .0016f, .01086f}, {.00333f, -.00291f, -.00785f}, {}},
                    {{-.02655f, -.04272f, .04027f}, {.01438f, .00089f, .0113f}, {.00431f, .00026f, -.00465f}, {}},
                },
                {
                    {{-.03242f, .06605f, .00968f}, {.01175f, .00067f, -.00006f}, {.01634f, .00852f, -.00225f}, {}},
                    {{-.04522f, -.01044f, .02216f}, {-.04441f, .00437f, -.03054f}, {.01197f, .00505f, -.01006f}, {}},
                    {{.00545f, .00655f, -.00739f}, {.00442f, -.00065f, .00343f}, {.0055f, -.00763f, -.00807f}, {}},
                    {{.01899f, -.02275f, .03278f}, {.03673f, -.0163f, -.00083f}, {-.00166f, -.00397f, -.00559f}, {}},
                    {{.04327f, -.03369f, .01929f}, {.03854f, -.00377f, -.00848f}, {-.00495f, .01176f, .00898f}, {}},
                    {{-.02136f, .01585f, -.00044f}, {.02751f, -.0177f, .00299f}, {-.00347f, -.00687f, .00476f}, {}},
                    {{-.03054f, .01595f, -.03675f}, {.01897f, .00523f, .01518f}, {-.00422f, -.01774f, -.00296f}, {}},
                    {{-.02584f, .00349f, .02802f}, {.01365f, .0173f, .0053f}, {.00063f, -.00543f, -.00581f}, {}},
                    {{-.02251f, -.01705f, .0116f}, {.00353f, .00406f, .00085f}, {.00135f, .00036f, -.00136f}, {}},
                },
            };
            // 胸部高度、间距与倾斜共同影响前后衣片。肩袖与手臂采用相同的升降过渡。
            // 两组位移先在九个控制点上相加，再计算曲面及法线，避免逐顶点重复采样。
            static constexpr Profile bodice[2][Bands] = {
                {
                    {{-.00371f, -.00429f, -.00966f}, {-.0176f, .02492f, .00973f}, {-.00241f, -.00033f, -.00547f}, {-.00261f, -.00644f, -.00111f}},
                    {{.00039f, .00093f, -.00261f}, {.01626f, .00458f, .00756f}, {.0016f, -.00168f, -.00184f}, {-.00836f, -.00793f, -.01131f}},
                    {{.00021f, .0002f, .00871f}, {.01535f, .00173f, .02063f}, {.00096f, .00163f, .00735f}, {-.00691f, -.00667f, -.01474f}},
                    {{-.00065f, -.00069f, .00031f}, {-.00986f, .03333f, -.04882f}, {.00007f, -.00042f, .00637f}, {-.0021f, .00495f, -.0265f}},
                    {{.00013f, .00107f, -.00295f}, {.00144f, .03952f, .0426f}, {.00036f, -.00073f, .00238f}, {.00197f, -.0002f, -.00765f}},
                    {{.00273f, -.00045f, .00277f}, {-.01183f, .0153f, -.00795f}, {-.00143f, .00595f, .00297f}, {.00555f, .01468f, .02132f}},
                    {{-.00166f, .00146f, -.00431f}, {.00185f, -.00028f, .01181f}, {-.00044f, .00297f, .00461f}, {-.00522f, -.0015f, .00736f}},
                    {{.00088f, .00085f, .00527f}, {-.00473f, .01292f, .0073f}, {.00144f, -.00227f, -.0006f}, {-.01119f, -.00523f, -.00172f}},
                    {{.00092f, -.00453f, -.00824f}, {.00003f, -.02055f, .02215f}, {-.00223f, .00677f, -.00869f}, {.00691f, .00642f, .00709f}},
                },
                {
                    {{.00004f, -.00122f, .0036f}, {-.00779f, .00902f, .01064f}, {-.00044f, -.00327f, -.00194f}, {-.00173f, -.01537f, -.00496f}},
                    {{-.00355f, -.0052f, -.00336f}, {.01365f, .00336f, -.02506f}, {-.00099f, -.00336f, -.00177f}, {.00104f, -.00288f, .00029f}},
                    {{.0034f, .0014f, .00132f}, {-.00462f, .00156f, -.04096f}, {-.00171f, -.00025f, .0017f}, {-.00096f, .00838f, .00606f}},
                    {{-.00036f, -.00035f, -.00423f}, {-.01181f, .01102f, -.01977f}, {-.00003f, -.00126f, -.00089f}, {-.00358f, -.0038f, -.00148f}},
                    {{-.0023f, -.0008f, -.00366f}, {-.00661f, .01203f, -.02227f}, {.00195f, .00209f, -.0013f}, {.00198f, -.0106f, -.00996f}},
                    {{-.00091f, -.00283f, -.00784f}, {-.00528f, .01766f, -.02525f}, {.00353f, .001f, .00137f}, {.00119f, .00591f, -.01271f}},
                    {{-.00127f, .00712f, -.00158f}, {.01426f, -.00992f, -.01924f}, {.00281f, .00039f, -.00206f}, {.00227f, .00571f, -.00158f}},
                    {{.00017f, -.0029f, .00569f}, {.00206f, .01816f, .00554f}, {.00389f, -.00261f, .00185f}, {.01206f, -.00656f, .01363f}},
                    {{-.00325f, .00134f, .00014f}, {.00229f, -.03502f, .03493f}, {.00194f, .00094f, .00029f}, {.01202f, .0021f, .01791f}},
                },
            };
            static constexpr Profile armhole[2][Bands] = {
                {
                    {{.02333f, -.01072f, .00171f}, {.01333f, .00167f, .03544f}, {.02855f, -.00504f, .02563f}, {-.02184f, -.00504f, -.01303f}},
                    {{.00034f, -.00022f, .00929f}, {-.016f, .005f, .01934f}, {-.01262f, -.00034f, -.00455f}, {.00136f, .02192f, -.00965f}},
                    {{-.007f, .0144f, .00279f}, {.00993f, .01998f, -.02719f}, {.00515f, .00853f, .01129f}, {.01042f, .00141f, -.00415f}},
                    {{.02159f, -.004f, -.00321f}, {.00194f, -.02075f, -.02369f}, {.00057f, -.01672f, .00671f}, {.00081f, .00003f, -.00107f}},
                    {{.00445f, -.00791f, .01196f}, {-.0068f, .00576f, -.00949f}, {.00781f, -.00644f, .00125f}, {.00093f, .00127f, .0005f}},
                    {{-.01873f, -.00379f, .00442f}, {-.01869f, -.02918f, -.01573f}, {.00822f, -.029f, .00826f}, {.00089f, -.01047f, .00475f}},
                    {{.0165f, .01504f, -.0215f}, {.00428f, -.00979f, -.03079f}, {.02875f, -.03218f, .00755f}, {.00582f, -.01503f, .00604f}},
                    {{-.0004f, .00013f, -.02338f}, {.0123f, -.01851f, .03353f}, {-.00681f, -.01881f, .00317f}, {.01403f, -.00561f, .00342f}},
                    {{.02462f, .01145f, .02883f}, {-.01854f, -.04111f, .03068f}, {-.00644f, -.02338f, .00978f}, {.0037f, -.00279f, .00062f}},
                },
                {
                    {{-.02515f, .01479f, -.01282f}, {.0049f, -.00216f, .00806f}, {-.01816f, .00764f, -.01471f}, {.02008f, -.01139f, .00249f}},
                    {{.00526f, -.01399f, -.00581f}, {-.0018f, .00322f, .00924f}, {.03189f, -.00856f, -.00558f}, {-.03151f, -.01895f, -.02458f}},
                    {{.00084f, .0067f, .00143f}, {.02318f, .00517f, .00184f}, {-.01305f, -.01473f, -.00073f}, {.01209f, .01627f, -.0096f}},
                    {{.00771f, .01202f, -.00654f}, {-.00213f, -.01496f, -.00077f}, {.01154f, -.00136f, -.00257f}, {.00917f, -.00343f, -.01486f}},
                    {{.02636f, -.02762f, -.00221f}, {-.01339f, .03867f, .05054f}, {.00899f, -.02608f, -.00084f}, {.0044f, -.01061f, -.01208f}},
                    {{.00291f, -.00392f, -.00197f}, {.03096f, -.04688f, .0097f}, {.00164f, -.00775f, .00446f}, {.00325f, -.0317f, .00663f}},
                    {{.01479f, -.00651f, .00013f}, {.02785f, -.02693f, -.00808f}, {.00982f, -.00914f, .01199f}, {.00644f, -.02492f, .01064f}},
                    {{-.01108f, .01108f, .0104f}, {.00379f, -.04277f, .00314f}, {.00031f, -.03077f, -.01253f}, {.00471f, -.00351f, .00471f}},
                    {{-.0079f, -.00364f, .0047f}, {.00571f, -.00735f, .0086f}, {.00301f, -.00464f, -.00663f}, {.00133f, .00079f, .00104f}},
                },
            };
            Active = body.Children.size() > 18;
            if (!Active)
                return;
            Head = rig.Rest.at(Rig::Head) + Vector3{0, .49f, 0};
            Hips = rig.Rest.at(0).y;
            InverseHeight = 1.f / std::max(2.7f, rig.Rest.at(Rig::LeftArm).y - Hips);
            Foot = rig.Rest.at(10).y;
            InverseLeg = 1.f / std::max(4.f, Hips - Foot);
            Shoulder = rig.Rest.at(Rig::LeftArm);
            ArmAxis = rig.Rest.at(Rig::LeftArm + 2) - Shoulder;
            AlongArm = ArmAxis / std::max(.01f, LengthSquared(ArmAxis));
            float length = std::clamp((Slider(body, 18) + .32f) * 3, -1.3f, 1.3f);
            float hip = std::clamp((Slider(body, 22) + .06f) * 2, -1.5f, 1.5f);
            float height = std::clamp((Slider(body, 0) - .14f) * 2.f, -1.5f, 1.5f);
            float bust = std::clamp((Slider(body, 1) + .03f) * 2.f, -1.5f, 1.5f);
            float width = std::clamp((Slider(body, 16) + .15f) * 3.f, -1.5f, 1.5f);
            // 两类发根共享同一颅心。普通发型和配饰槽发束的原点与头围响应不同。
            float size = std::clamp((Slider(body, 9) + .34f) * 6, -1.5f, 1.5f);
            MainHair = {{-.00128f, -.00016f, -.00007f}, {-.00205f, .00208f, .00002f}, {.00432f, .00125f, -.00016f}};
            MainHair.Add({{.0001f, .00029f, .00009f}, {-.00315f, .00055f, -.00033f}, {.00009f, -.00011f, -.00003f}}, height);
            MainHair.Add({{.00016f, -.00662f, -.00028f}, {.00146f, -.00532f, -.0014f}, {-.00112f, .00038f, .00008f}}, size);
            MountedHair = {{-.01569f, .11536f, .02798f}, {-.04378f, -.00726f, -.06047f}, {.0328f, .00556f, -.0001f}};
            MountedHair.Add({{-.00016f, -.0042f, -.01338f}, {.0126f, -.02745f, .00871f}, {.01891f, .0011f, .00094f}}, height);
            MountedHair.Add({{-.00596f, -.02084f, .01144f}, {-.0256f, -.0278f, -.0213f}, {-.01975f, .00507f, -.00165f}}, size);
            float rise = std::clamp((Slider(body, 2) + .187f) * 2, -1.5f, 1.5f);
            float spacing = std::clamp((Slider(body, 4) + .07f) * 4, -1.5f, 1.5f);
            float tilt = std::clamp((Slider(body, 5) - .1f) * 4, -1.5f, 1.5f);
            for (int i = 0; i < Bands; ++i)
            {
                Trunk.Front[i] = front[i].At(height, bust, width) + bodice[0][i].At(rise, spacing, tilt);
                Trunk.Back[i] = back[i].At(height, bust, width) + bodice[1][i].At(rise, spacing, tilt);
                Legs.Front[i] = legs[0][i].At(height, length, hip);
                Legs.Back[i] = legs[1][i].At(height, length, hip);
                Sleeves.Front[i] = sleeves[0][i].At(height, width, 0) + armhole[0][i].At(rise, length, height);
                Sleeves.Back[i] = sleeves[1][i].At(height, width, 0) + armhole[1][i].At(rise, length, height);
            }
        }

        void Torso(Vector3 p, LocalDeformation &out) const
        {
            using namespace sim;
            float h = (p.y - Hips) * InverseHeight;
            if (h <= -.44f || h >= 1.31f || std::abs(p.x) >= 2.02f || std::abs(p.z) >= 2.19f)
                return;
            Ramp horizontal(std::abs(p.x), 2.02f, -.94f), depth(std::abs(p.z), 2.19f, -.98f);
            Ramp low(h, -.44f, .19f), high(h, 1.31f, -.29f), front(p.z, -.47f, .99f);
            float weight = horizontal.Value * depth.Value * low.Value * high.Value;
            float dx = -std::copysign(std::abs(horizontal.Slope), p.x) * depth.Value * low.Value * high.Value;
            float dy = horizontal.Value * depth.Value * InverseHeight * (low.Slope * high.Value + high.Slope * low.Value);
            float dz = -std::copysign(std::abs(depth.Slope), p.z) * horizontal.Value * low.Value * high.Value;
            Trunk.Apply(h, {0, InverseHeight, 0}, front.Value, {0, 0, front.Slope},
                        weight, {dx, dy, dz}, p.x, 1, out);
        }

        void Lower(Vector3 p, LocalDeformation &out) const
        {
            using namespace sim;
            float h = (p.y - Foot) * InverseLeg;
            if (h <= -.13f || h >= 1.13f || std::abs(p.x) >= 3.42f || std::abs(p.z) >= 2.43f)
                return;
            Ramp horizontal(std::abs(p.x), 3.42f, -1.18f), depth(std::abs(p.z), 2.43f, -.98f);
            Ramp low(h, -.13f, .08f), high(h, 1.13f, -.16f), end(h, 1.31f, -.29f);
            Ramp front(p.z, -.37f, 1.01f);
            float a = low.Value * high.Value * end.Value;
            float da = low.Slope * high.Value * end.Value + low.Value * high.Slope * end.Value +
                       low.Value * high.Value * end.Slope;
            float dx = -std::copysign(std::abs(horizontal.Slope), p.x) * depth.Value * a;
            float dy = horizontal.Value * depth.Value * InverseLeg * da;
            float dz = -std::copysign(std::abs(depth.Slope), p.z) * horizontal.Value * a;
            // 裙摆跨过两腿时保持中线连续；脚底和骨盆上方没有硬边。
            float inv = 1.f / std::sqrt(p.x * p.x + .36f);
            Legs.Apply(h, {0, InverseLeg, 0}, front.Value, {0, 0, front.Slope},
                       horizontal.Value * depth.Value * a, {dx, dy, dz}, p.x * inv, .36f * inv * inv * inv, out);
        }

        void Sleeve(Vector3 p, LocalDeformation &out) const
        {
            using namespace sim;
            if (std::abs(p.x) <= .78f)
                return;
            float sign = std::copysign(1.f, p.x);
            p.x = std::abs(p.x);
            auto r = p - Shoulder;
            float h = Dot(r, AlongArm);
            auto q = r - ArmAxis * h;
            float d2 = LengthSquared(q);
            if (h <= -.44f || h >= 1.31f || d2 >= 1.05f * 1.05f)
                return;
            float radius = std::sqrt(d2);
            Ramp start(p.x, .78f, .74f), cuff(radius, 1.05f, -.59f);
            Ramp low(h, -.44f, .19f), high(h, 1.31f, -.29f), front(q.z, -.34f, .70f);
            float a = low.Value * high.Value, da = low.Slope * high.Value + low.Value * high.Slope;
            auto gradR = (q - AlongArm * Dot(q, ArmAxis)) / std::max(.0001f, radius);
            auto gradW = AlongArm * (da * start.Value * cuff.Value) + gradR * (a * start.Value * cuff.Slope);
            gradW.x += start.Slope * cuff.Value * a;
            auto gradSide = (Vector3{0, 0, 1} - AlongArm * ArmAxis.z) * front.Slope;
            Vector3 mirror{sign, 1, 1};
            Sleeves.Apply(h, Product(AlongArm, mirror), front.Value, Product(gradSide, mirror),
                          start.Value * cuff.Value * a, Product(gradW, mirror), sign, 0, out);
        }

        void Body(Vector3 p, LocalDeformation &out, float influence = 1) const
        {
            using namespace sim;
            Torso(p, out);
            // 只跟随附近的绑定点，不让长披挂的远端被腿或手臂带走。
            if (influence <= 0)
                return;
            LocalDeformation limbs;
            auto q = p + out.Move;
            Lower(q, limbs);
            Sleeve(q, limbs);
            limbs.Move = limbs.Move * influence;
            limbs.Dx = limbs.Dx * influence;
            limbs.Dy = limbs.Dy * influence;
            limbs.Dz = limbs.Dz * influence;
            // 衣袖和腿的系数是在躯干拟合后的静态网格上估计的。复合两个雅可比，
            // 让重叠区域的法线和切线也随新形状旋转。
            out.Then(limbs);
        }

        void Strands(Vector3 point, float main, float mounted, LocalDeformation &out) const
        {
            using namespace sim;
            auto p = point - Head;
            auto radius = std::sqrt(p.x * p.x + .64f * p.y * p.y + p.z * p.z);
            if (radius >= 2.83f || (main <= 0 && mounted <= 0))
                return;
            Ramp fade(radius, 2.83f, -1.60f), crown(p.y, -.9f, 1.73f);
            auto grad = Product(p, {1, .64f, 1}) * (fade.Slope / std::max(radius, .0001f));
            BindAdjustment blend;
            blend.Add(MainHair, main);
            blend.Add(MountedHair, mounted * (.74f + .26f * crown.Value));
            auto delta = blend.Delta(p) + blend.Offset;
            auto dy = (MountedHair.Delta(p) + MountedHair.Offset) * (.26f * mounted * crown.Slope);
            LocalDeformation local;
            local.Move = delta * fade.Value;
            local.Dx = blend.Delta({1, 0, 0}) * fade.Value + delta * grad.x;
            local.Dy = (blend.Delta({0, 1, 0}) + dy) * fade.Value + delta * grad.y;
            local.Dz = blend.Delta({0, 0, 1}) * fade.Value + delta * grad.z;
            out.Then(local);
        }

        void Face(Vector3 point, float influence, LocalDeformation &out) const
        {
            using namespace sim;
            auto p = point - Head;
            if (influence <= 0 || p.z < .11f || p.y > .7f || p.y < -1.8f)
                return;
            // 平滑绝对值，防止鼻梁和嘴唇中线因左右分区出现裂口。
            float axis = std::sqrt(p.x * p.x + .000225f);
            float sign = p.x / axis, slope = .000225f / (axis * axis * axis);
            for (const auto &f : Features)
            {
                if (p.z <= f.Near)
                    continue;
                float u = (axis - f.CenterX) / f.RadiusX, v = (-p.y - f.Drop) / f.RadiusY;
                float r2 = u * u + v * v;
                if (r2 > 18.f)
                    continue;
                Ramp front(p.z, f.Near, f.Depth);
                float k = influence * std::exp2(-1.4f * r2);
                float w = k * front.Value;
                float du = sign / f.RadiusX, dv = -1.f / f.RadiusY;
                float lateral = f.X + f.Width * u;
                Vector3 d{sign * lateral, f.Y - f.Height * v + f.Tilt * u + f.Curve * (u * u - .52f),
                          f.Z + f.Slope * v};
                Vector3 dx{sign * f.Width * du + slope * lateral, (f.Tilt + 2 * f.Curve * u) * du, 0};
                Vector3 dy{0, -f.Height * dv, f.Slope * dv};
                constexpr float falloff = -1.9408121f; // -2 * 1.4 * ln(2)
                out.Move += d * w;
                out.Dx += (dx + d * (falloff * u * du)) * w;
                out.Dy += (dy + d * (falloff * v * dv)) * w;
                out.Dz += d * (k * front.Slope);
            }
        }
    };
}
