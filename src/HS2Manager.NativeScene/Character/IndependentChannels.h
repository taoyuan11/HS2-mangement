#pragma once
#include "Character/IndependentRig.h"
#include <algorithm>
#include <cmath>

namespace hs2::independent
{
    // 内置形变提供的是区域权重与方向。有些区域只有一个形变，对应多项人物卡参数。
    // 在未编辑的同一性别网格上计算局部坐标，保证权重与滑杆应用顺序无关。
    struct ShapeChannels
    {
        Vector3 Eye, Shoulder, Hip, Knee, Ankle;
        bool Female;

        static float Ramp(float t)
        {
            t = std::clamp(t, 0.f, 1.f);
            return t * t * (3 - 2 * t);
        }

        // 复用另一目标的覆盖区。例如眼眶整体前后要包含眼角和眼球，不能只移动外眼角。
        static size_t FaceSource(size_t i)
        {
            switch (i)
            {
            case 54:
            case 55: return 56;
            case 13: return 15;
            case 18: return 17;
            case 21: return 19;
            case 28: return 29;
            case 29: return 28;
            default: return i;
            }
        }

        static bool ControlsJaw(size_t i)
        {
            return i == 6 || (i >= 8 && i <= 11);
        }

        // 独立头部的下颌高度和颏尖高度用的是同一个稀疏形变，跨过口腔内壁和颈部。
        // 在中性头部的连续分区内重建这几个方向，各自围绕耳前或颏尖的轴工作。
        Vector3 Jaw(size_t i, Vector3 p, Vector2 uv) const
        {
            float u = uv.x * 1024, side = std::abs(uv.y * 1024 - 529.24f);
            float front = Ramp((151 - side) / 58.f);
            float edge = Ramp((u - 931.f + std::min(side * .20f, 14.f)) / 39.f);
            float jaw = front * edge * Ramp((1017.f - u) / 25.f);
            float tip = Ramp((u - 936.f) / 32.f) * Ramp((1009.f - u) / 24.f) * Ramp((69.f - side) / 55.f);
            float x = std::abs(p.x), y = p.y - Eye.y, z = p.z - Eye.z;
            switch (i)
            {
            case 6: // 整体升降
                return {0, -.204f * jaw, 0};
            case 8: // 绕耳前横轴转动
                return {0, .28f * (z + .214f) * jaw, -.28f * (y + .72f) * jaw};
            case 9: // 下颌底缘
                return {0, jaw * (.091f + .187f * Ramp((x - .047f) * 2.6f)), 0};
            case 10: // 围绕中线缩放，避免相邻顶点被挤到同一位置
                return {p.x * .85f * tip, 0, 0};
            case 11:
                return {0, -.303f * tip - .035f * jaw, 0};
            default: return {};
            }
        }

        Vector3 Face(size_t i, Vector3 p, Vector3 offset) const
        {
            using namespace sim;
            float x = std::abs(p.x), side = std::copysign(1.f, p.x);
            float y = p.y - Eye.y, z = p.z - Eye.z;
            float chin = Ramp((.37f - x) * 5.f) * Ramp((-y - .61f) * 4.6f);
            float wing = Ramp((x - .024f) * 12.f);
            switch (i)
            {
            case 3: // 下半脸前后，保留唇下区域的位移
                return offset * (1.22f - .97f * chin);
            case 4: // 下脸宽度不应牵动前额
                return {offset.x * Ramp((.08f - y) * 2.6f) * 1.45f, offset.y * .18f, 0};
            case 5:
                return offset * (1.28f - .82f * chin);
            case 12:
                return offset * (chin * 2.1f);
            case 13: // 下脸颊高度
                return {0, -2.1f * Length(offset) * Ramp((-y - .14f) * 4.5f), 0};
            case 15: // 下脸颊宽度
                return {offset.x * 1.3f, offset.y * .3f, offset.z * .33f};
            case 17: // 颧骨前后与宽度独立
                return {offset.x * .24f, 0, std::abs(offset.x) * 1.08f};
            case 21:
                return {0, 0, offset.y * .96f};
            case 22: // 眼宽与眼睑开度独立
                return {offset.x * 1.40f, offset.y * .71f, offset.z};
            case 23:
                return offset * 1.16f;
            case 25: // 眼眶沿竖轴的前后角度
                return {offset.x * .22f, 0, offset.z * 1.65f};
            case 27: // 外眼角横移，内眦不动
                return {side * Length(offset) * 2.45f * Ramp((x - std::abs(Eye.x)) * 8.f), 0, offset.z * .3f};
            case 28:
            case 29:
                return offset * 1.55f;
            case 34: // 绕鼻梁转动鼻底
                return {0, offset.y * (1.42f - .93f * wing), offset.y * (.21f - z) * 8.f};
            case 36: // 鼻梁高度
                return {offset.x, offset.y * .22f, offset.z + .89f * std::abs(offset.y) * Ramp((y + .39f) * 5.f)};
            case 40: // 只提鼻翼
                return offset * (1.75f * wing);
            case 41:
                return {offset.x * .17f, offset.y, -std::abs(offset.x) * 2.5f};
            case 44: // 鼻尖前突
                return {0, offset.y * .15f, 2.75f * Length(offset)};
            case 45: // 鼻尖向下转动，两侧鼻翼基本不动
                return {0, -2.8f * Length(offset) * (1.f - .65f * wing), offset.z};
            case 46:
                return offset * 1.65f;
            case 47:
                return {offset.x, offset.y * 1.4f, offset.z * .4f};
            case 48:
                return {offset.x * 1.33f, offset.y, offset.z};
            case 54:
            case 55:
            case 56:
            {
                // 使用耳轮目标界定影响范围。大小围绕耳道，前后和倾斜分别绕局部纵轴、深度轴。
                float influence = Ramp(Length(offset) / .069f);
                float lateral = x - (Female ? .607f : .667f);
                float vertical = y + (Female ? .186f : .213f);
                float depth = z + (Female ? .632f : .76f);
                if (i == 54)
                    return Vector3{side * (lateral - .041f), vertical, depth} * (1.04f * influence);
                if (i == 55)
                    return Vector3{-side * depth, 0, lateral} * (1.36f * influence);
                return Vector3{side * vertical, -lateral, 0} * (.982f * influence);
            }
            case 57:
            {
                // 上耳轮向外、向上并稍向后。耳垂的形变由单独的通道负责。
                float amount = Ramp((y + .306f) * 3.9f) * Ramp(Length(offset) / .106f);
                return Vector3{side * .467f, .262f, -.24f} * amount;
            }
            case 58:
                return {offset.x, offset.y * 2.52f, offset.z};
            default:
                return offset;
            }
        }

        static size_t BodySource(size_t i)
        {
            // 下躯干横向缩放需要整圈腰腹网格。只复用躯干目标的顶点索引，位移在骨骼坐标中计算。
            return i == 16 ? 2 : i;
        }

        // 躯干按骨长归一。不同体型共用分区，交界处的位移平滑衰减。
        Vector3 Body(size_t i, Vector3 p, Vector3 offset) const
        {
            using namespace sim;
            float x = std::abs(p.x), side = std::copysign(1.f, p.x);
            float h = (p.y - Hip.y) / std::max(.1f, Shoulder.y - Hip.y);
            float core = Ramp((1.8f - x) * 1.9f);
            float upper = Ramp((h - .30f) * 3.4f);
            float waist = Ramp((h + .1f) * 4.5f);
            switch (i)
            {
            case 2: // 躯干整体平移目标只在胸前的过渡带使用
            case 3:
            case 4:
            case 5:
            case 6:
            case 7:
            case 8:
            case 32:
            {
                float area = core * Ramp((p.z - Shoulder.z - .46f) * 2.6f) *
                             Ramp((h - .4f) * 4.f) * Ramp((1.015f - h) * 5.f);
                float span = x - .84f, level = p.y - Shoulder.y + 1.05f;
                float radius2 = span * span + level * level;
                float detail = Ramp(1.f - radius2 * 5.f);
                float center = Ramp(1.f - radius2 * 29.f);
                switch (i)
                {
                case 2: return {0, .92f * area, 0};
                case 3: return Vector3{0, (p.z - 1.f) * .82f, -.72f * level} * area;
                case 4: return {side * .52f * area * Ramp(x * 2.7f), 0, 0};
                case 5: return Vector3{side * (p.z - 1.f) * .64f * Ramp(x * 2.7f), 0, -.85f * span} * area;
                case 6: return offset * (area * 1.55f);
                case 7: return {0, 0, area * detail * .124f};
                case 8: return Vector3{side * span, level, 0} * (.65f * detail * area);
                default: return {0, 0, area * center * .073f};
                }
            }
            case 10: // 在短颈和长颈上都按颈根半径分配横向位移。
                return {offset.x * 1.84f, 0, 0};
            case 11:
                return {0, 0, offset.z * 1.91f};
            case 12: // 肩宽，手臂随肩峰平移
                return offset * (1.14f - .68f * core);
            case 13: // 肩部纵深
                return {0, 0, Length(offset) * std::clamp(3.f * (p.z - Shoulder.z), -1.f, 1.f) * 1.7f};
            case 14:
                return offset * (core * upper);
            case 15:
                return offset * upper;
            case 16:
                return {.32f * p.x * core * Ramp((h - .14f) * 5.f) * Ramp((.71f - h) * 5.f), 0, 0};
            case 17:
                return offset * (1.65f * (1.f - upper));
            case 19:
            case 20:
                return offset * (1.53f * waist);
            case 21:
            case 22:
                return offset * (1.26f - .96f * waist);
            case 23: // 以骨盆为基准保留后侧体积。正面的腹部不跟随局部转角。
                return Vector3{.59f * offset.x, .78f * offset.y, offset.z * 2.57f};
            case 24:
            {
                float rear = Ramp((Hip.z - p.z - .07f) * 1.77f);
                float rise = Ramp(1 - std::abs(p.y - Hip.y + .28f) * .68f);
                return {offset.x * .32f, .59f * rear * rise + .75f * offset.y, .62f * offset.z};
            }
            case 25:
                return offset * (1.39f * Ramp((p.y - Knee.y) / std::max(.1f, Hip.y - Knee.y) * 1.72f));
            case 28: // 小腿横向目标仅保留踝上部分
                return offset * (1.7f * Ramp((Knee.y - p.y) / std::max(.1f, Knee.y - Ankle.y) * 2.1f - .72f));
            default:
                return offset;
            }
        }
    };
}
