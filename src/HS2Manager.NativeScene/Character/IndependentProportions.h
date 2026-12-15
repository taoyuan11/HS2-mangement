#pragma once
#include "Character/IndependentAppearance.h"
#include "Character/IndependentRig.h"
#include <algorithm>
#include <array>

namespace hs2::independent
{
    // 在独立模型的绑定空间中叠加小幅平移、各轴伸缩和转角。角度使用弧度。
    // 同一关节对皮肤、衣料和配饰使用相同的变换。没有按文件、角色名或 MOD 分支。
    struct BindAdjustment
    {
        Vector3 Offset{}, Stretch{}, Tilt{};

        void Add(const BindAdjustment &other, float influence)
        {
            using namespace sim;
            Offset += other.Offset * influence;
            Stretch += other.Stretch * influence;
            Tilt += other.Tilt * influence;
        }
        Vector3 Delta(Vector3 p) const
        {
            using namespace sim;
            return Product(Stretch, p) + Cross(Tilt, p);
        }
        Vector3 Direction(Vector3 p) const
        {
            using namespace sim;
            return p + Delta(p);
        }
        Vector3 Point(Vector3 p) const
        {
            using namespace sim;
            return Direction(p) + Offset;
        }
        Vector3 Normal(Vector3 n) const
        {
            using namespace sim;
            const auto x = Direction({1, 0, 0}), y = Direction({0, 1, 0}), z = Direction({0, 0, 1});
            return Unit(Cross(y, z) * n.x + Cross(z, x) * n.y + Cross(x, y) * n.z, n);
        }
    };

    inline auto ProportionAdjustments(const Rig &rig, const Parameter &body)
    {
        using namespace sim;
        std::array<BindAdjustment, Rig::Joints> result{};
        if (body.Children.size() <= 18)
            return result;
        // 由四视角的局部误差拟合，范围与数值搜索时一致，极端滑块不作无限外推。
        float height = std::clamp((Slider(body, 0) - .14f) * 2, -1.5f, 1.5f);
        float headSize = std::clamp((Slider(body, 9) + .34f) * 6, -1.5f, 1.5f);
        float legLength = std::clamp((Slider(body, 18) + .32f) * 3, -1.3f, 1.3f);
        // 每行依次为平移量、缩放增量和转角。关节序号见独立 Rig。
        // 骨盆、腰和胸廓
        result[0] = {{.00385f, -.00786f, -.02355f}, {-.00781f, .00265f, .00964f}, {-.02095f, -.00364f, .00893f}};
        result[0].Add({{-.01411f, .01913f, -.00076f}, {.02982f, .00263f, .00399f}, {.00479f, -.01247f, -.00087f}}, height);
        result[0].Add({{-.00271f, -.00004f, -.00078f}, {-.00061f, -.00344f, -.00625f}, {.00187f, .00162f, -.00636f}}, headSize);
        result[0].Add({{.00521f, -.06669f, .03962f}, {-.00285f, -.0094f, -.00423f}, {-.00001f, .00771f, .00297f}}, legLength);
        result[1] = {{-.00094f, .00619f, .03215f}, {-.02069f, -.04011f, .04148f}, {.01642f, .00276f, -.00713f}};
        result[1].Add({{.0071f, .02582f, .00103f}, {.00595f, .00166f, .00206f}, {-.00173f, .00038f, -.00019f}}, height);
        result[1].Add({{-.02021f, -.01515f, -.01089f}, {-.01728f, .0021f, -.00947f}, {-.00354f, .00726f, -.0005f}}, headSize);
        result[1].Add({{-.0005f, .05519f, -.01893f}, {-.00167f, .00826f, -.00538f}, {-.01563f, -.00356f, -.00324f}}, legLength);
        result[2] = {{-.00614f, -.01142f, .03898f}, {-.00052f, .01361f, -.08632f}, {.0117f, -.0011f, -.00626f}};
        result[2].Add({{-.00445f, .02024f, -.0101f}, {.01914f, .01396f, .0085f}, {.00552f, .00086f, -.00351f}}, height);
        result[2].Add({{-.00137f, -.02558f, .0117f}, {-.01577f, .00196f, .00588f}, {-.00462f, .00358f, -.00276f}}, headSize);
        result[2].Add({{-.00119f, .00659f, .00992f}, {.0057f, .0035f, -.00026f}, {.00978f, -.00096f, .00061f}}, legLength);
        // 颈根
        result[3] = {{-.00922f, -.01135f, .04989f}, {-.01198f, .0276f, -.07047f}, {-.03371f, .00992f, -.01344f}};
        result[3].Add({{.01651f, .04264f, .0198f}, {.06057f, -.00669f, .01146f}, {-.0065f, .00481f, .00319f}}, height);
        result[3].Add({{.00462f, .01486f, .01684f}, {-.03854f, -.00862f, -.01829f}, {.00239f, -.01573f, -.00384f}}, headSize);
        // 左右上臂、前臂和手
        result[5] = {{.03077f, -.03996f, -.00851f}, {.00425f, -.02494f, -.05174f}, {-.03222f, .0043f, .00602f}};
        result[5].Add({{.09041f, .03839f, .02861f}, {.0144f, .01788f, .00759f}, {-.0018f, -.00382f, -.00358f}}, height);
        result[6] = {{.03068f, -.01723f, .00079f}, {-.0297f, -.03469f, -.04551f}, {.00086f, -.0009f, .00427f}};
        result[6].Add({{.06627f, .01738f, -.01853f}, {.01559f, -.00021f, .00229f}, {-.0011f, .00561f, .00271f}}, height);
        result[7] = {{-.03951f, .02f, .03505f}, {-.04159f, .00577f, .00975f}, {-.00872f, .01104f, -.00105f}};
        result[7].Add({{.03964f, -.0189f, .03308f}, {.00378f, .00088f, .01419f}, {-.00035f, .00278f, .0009f}}, height);
        result[11] = {{.00462f, -.03522f, .00573f}, {-.00773f, -.01009f, .01416f}, {-.01473f, -.02877f, -.00517f}};
        result[11].Add({{-.06668f, .04455f, -.0001f}, {.0055f, .00918f, .00505f}, {.00205f, -.00398f, .00229f}}, height);
        result[12] = {{.00507f, .00898f, .01595f}, {-.05754f, -.01576f, .0078f}, {-.01065f, -.01596f, .00719f}};
        result[12].Add({{-.04614f, .00594f, -.0195f}, {.01558f, .00318f, .00321f}, {.00063f, -.00195f, -.00167f}}, height);
        result[13] = {{-.00954f, -.0245f, .01903f}, {-.05009f, .00871f, .0195f}, {-.00087f, -.01153f, .00214f}};
        result[13].Add({{-.03828f, -.02138f, .0361f}, {.00757f, .00311f, .01275f}, {.00007f, -.00256f, -.00191f}}, height);
        // 左右大腿、小腿和脚
        result[8] = {{.01984f, -.05267f, -.01686f}, {-.08602f, -.02016f, -.06557f}, {-.00631f, -.01534f, -.00436f}};
        result[8].Add({{.04746f, .02553f, -.03826f}, {.02673f, -.00647f, .00779f}, {.00863f, .00522f, .00796f}}, height);
        result[8].Add({{-.01809f, -.05584f, .02116f}, {-.05319f, -.00419f, -.05969f}, {.00428f, .00133f, .01037f}}, legLength);
        result[9] = {{-.01259f, -.00136f, -.06548f}, {-.01919f, .0089f, -.02064f}, {-.01838f, -.02284f, .00961f}};
        result[9].Add({{.06501f, .00246f, -.0343f}, {.00919f, .00336f, .01919f}, {.00204f, .00353f, .01111f}}, height);
        result[9].Add({{-.0001f, .00688f, .01946f}, {-.01682f, -.00154f, .02215f}, {.00155f, .01084f, .00364f}}, legLength);
        result[10] = {{.01796f, -.01433f, .04952f}, {.01152f, .01539f, -.02005f}, {-.01523f, -.04088f, .00511f}};
        result[10].Add({{.02138f, -.02586f, .00006f}, {.00022f, .00732f, .00289f}, {.00035f, .00129f, .00081f}}, height);
        result[10].Add({{.04724f, -.0123f, .02964f}, {.00058f, -.006f, .00801f}, {-.0102f, -.01312f, .00515f}}, legLength);
        result[14] = {{-.0366f, -.05722f, -.02863f}, {-.03463f, -.00927f, .01763f}, {-.03137f, .02639f, .00714f}};
        result[14].Add({{-.03007f, .01462f, -.00132f}, {.02198f, -.00268f, .00132f}, {-.00061f, .00082f, -.00479f}}, height);
        result[14].Add({{.00773f, -.04201f, -.00824f}, {-.03966f, -.00591f, -.00231f}, {.00769f, -.01096f, -.00546f}}, legLength);
        result[15] = {{.02321f, .01075f, -.02777f}, {-.02509f, -.01023f, -.0156f}, {.01874f, .00845f, -.01417f}};
        result[15].Add({{-.03343f, .00857f, -.00458f}, {.00797f, .00078f, .0007f}, {.00113f, .00156f, -.0051f}}, height);
        result[15].Add({{.0092f, .01943f, .00597f}, {-.01153f, -.00071f, .0036f}, {.00422f, -.00585f, -.00684f}}, legLength);
        result[16] = {{-.01451f, -.01091f, -.03953f}, {.01533f, .00675f, .01643f}, {-.00116f, .02274f, -.00972f}};
        result[16].Add({{-.00334f, -.00115f, -.0021f}, {-.00025f, -.00015f, .00208f}, {-.00026f, -.00221f, -.00045f}}, height);
        result[16].Add({{-.00244f, -.02269f, .03849f}, {.00449f, .00455f, -.00438f}, {-.00634f, .00647f, -.00089f}}, legLength);
        // 将关节原点移入常数项，后续每个顶点仅需用蒙皮权重线性混合。
        for (size_t i = 0; i < result.size(); ++i)
        {
            auto &a = result[i];
            a.Offset = a.Offset - a.Delta(rig.Rest.at(i));
        }
        return result;
    }
}
