#pragma once
#include "Character/CharacterDefinition.h"
#include "Animation/SimulationMath.h"
#include <algorithm>
#include <cmath>
#include <string_view>

namespace hs2::independent
{
    // 受周期基座加速度驱动的阻尼摆。稳态解与自由衰减项相加，初始角和角速度均为零。
    // 按播放时间直接求值，跳帧、拖动时间轴和反复打开动作不依赖先前的帧率。
    inline float Pendulum(float t, float omega, float damping, float drive)
    {
        if (!(t > 0))
            return 0;
        float a = omega * omega - drive * drive;
        float b = 2 * damping * omega * drive;
        float c = drive * drive / (a * a + b * b);
        float s = a * c, q = -b * c;
        float output = s * std::sin(t * drive) + q * std::cos(t * drive);
        float decay = damping * omega;
        if (decay * t < 16.f)
        {
            float damped = omega * std::sqrt(1.f - damping * damping);
            float initial = -q, velocity = (decay * initial - s * drive) / damped;
            output += std::exp(-decay * t) *
                      (initial * std::cos(damped * t) + velocity * std::sin(damped * t));
        }
        return output;
    }

    inline Vector3 SpringRotation(const IndependentSpring &spring, std::string_view motion, float time)
    {
        using Type = IndependentSpring::Type;
        if (motion == "mannequin" || spring.Profile.Fixed || !(time > 0))
            return {};
        float length = std::clamp(spring.Length, .27f, 5.f);
        float stiffness = spring.Profile.Stiffness;
        float damping = std::clamp(.17f + .69f * spring.Profile.Damping, .15f, .91f);
        float gravity = std::sqrt(98.f / length); // 场景单位为分米。
        float frequency = gravity * (.74f + .63f * stiffness + .45f * spring.Profile.Elasticity);
        float compliance = 1 - .88f * stiffness;
        float breathe = compliance * Pendulum(time, frequency, damping, 2.2f);
        float turn = motion == "look" ? compliance * Pendulum(time, frequency, damping, 1.45f) : 0;
        float wave = motion == "wave" ? compliance * Pendulum(time, frequency, damping, 5.f) : 0;
        float side = spring.Side;
        if (spring.Kind == Type::Pendant)
            return {std::clamp(3.f * breathe + 24.f * turn + 2.f * wave, -8.f, 8.f),
                    std::clamp(31.f * turn, -9.f, 9.f),
                    std::clamp(side * (4.5f * breathe + 6.f * wave) + 58.f * turn, -14.f, 14.f)};
        if (spring.Kind == Type::Skirt)
            return {std::clamp(.76f * breathe + .61f * wave, -1.3f, 1.3f),
                    std::clamp(1.31f * breathe + 2.1f * turn + 1.2f * wave, -2.1f, 2.1f),
                    std::clamp(.78f * wave + .58f * breathe, -1.f, 1.f)};
        if (spring.Chain >= 0)
        {
            using sim::operator-;
            // 各关节只接收相邻弧段的角差。末段较慢，转向时根部和发梢不会刚性同步。
            float wake = 1 - .74f * spring.Inertia;
            float below = std::clamp((spring.Shoulder - .88f) / 1.13f, 0.f, 1.f);
            float supported = below * below * (3 - 2 * below);
            auto bend = [&](float arc)
            {
                float t = std::max(0.f, time - arc * std::min(.19f, length * .043f) * wake);
                float lag = compliance * wake;
                float idle = Pendulum(t, frequency, damping, 2.2f) * lag;
                float yaw = motion == "look" ? Pendulum(t, frequency, damping, 1.45f) * lag : 0.f;
                float sway = motion == "wave" ? Pendulum(t, frequency, damping, 5.f) * lag : 0.f;
                float base = motion == "look" ? -std::sin(time * 1.45f) * supported * 27.f : 0.f;
                float fold = std::clamp(1.04f - spring.Radius, .52f, 1.f);
                return Vector3{std::clamp(3.7f * idle + 1.3f * sway, -3.f, 3.f) * arc,
                               std::clamp(base + std::clamp(26.f * yaw + 2.f * sway, -5.f, 5.f), -29.f, 29.f) * arc,
                               std::clamp(side * (1.7f * idle + 1.3f * sway) + 28.f * yaw, -4.f, 4.f) * arc * fold};
            };
            return bend(spring.Arc) - bend(spring.ParentArc);
        }
        float drape = std::clamp((spring.Length - .86f) / 1.03f, 0.f, 1.f);
        drape = drape * drape * (3.f - 2.f * drape);
        // 长发下段受到背部支撑，头部大幅转动时发尾不跟着刚性穿过肩膀。
        float gravityYaw = motion == "look" ? -29.f * drape * std::sin(time * 1.45f) : 0;
        return {std::clamp(2.5f * breathe + 1.3f * wave, -2.1f, 2.1f),
                std::clamp(gravityYaw + std::clamp(26.f * turn + 2.f * wave, -6.f, 6.f), -24.6f, 24.6f),
                std::clamp(.93f * breathe + 11.f * turn + 1.6f * wave, -2.7f, 2.7f)};
    }
}
