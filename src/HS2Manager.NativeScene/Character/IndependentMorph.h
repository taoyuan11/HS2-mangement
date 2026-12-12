#pragma once
#include "Character/IndependentRig.h"
#include "Animation/Animation.h"

namespace hs2::independent
{
    // ABMX 包含大量局部缩放辅助骨。把局部变化施加到基础网格，再由眼睛和服饰的绑定关系传递。
    struct Regions
    {
        Vector3 Head, Eye, Neck, Shoulder, Hip, Knee;

        bool Apply(const BoneAdjustment &change, std::span<Vector3> vertices) const
        {
            using namespace sim;
            std::string_view name = change.Name;
            if (!name.starts_with("cf_J_") && !name.starts_with("cm_J_"))
                return false;
            name.remove_prefix(5);
            float side = name.ends_with("_R") ? 1.f : name.ends_with("_L") ? -1.f : 0.f;
            if (side)
                name.remove_suffix(2);
            Vector3 origin{}, radius{};
            float power = .55f;
            float face = Eye.y;
            if (name == "FaceBase")
            {
                origin = Head;
                radius = {1.10f, 1.22f, 1.40f};
            }
            else if (name.starts_with("Eye") && side)
            {
                origin = {side * std::abs(Eye.x), face, Eye.z};
                if (name.starts_with("Eye01_"))
                    origin.x -= side * .10f;
                if (name.starts_with("Eye03_"))
                    origin.x += side * .10f;
                if (name.starts_with("Eye02_"))
                    origin.y += .06f;
                if (name.starts_with("Eye04_"))
                    origin.y -= .06f;
                radius = {.26f, .20f, .28f};
                power = name.starts_with("EyePos") ? .6f : .28f;
            }
            else if (name.starts_with("Cheek"))
            {
                origin = {side * .38f, face - (name.starts_with("CheekUp") ? .16f : .37f), Eye.z - .11f};
                radius = {.32f, .26f, .34f};
                power = .40f;
            }
            else if (name.starts_with("Chin"))
            {
                origin = {0, face - .70f, Eye.z - .08f};
                radius = {.48f, .36f, .48f};
            }
            else if (name.starts_with("Nose"))
            {
                float drop = name.starts_with("NoseBridge") ? .13f : .30f;
                origin = {0, face - drop, Eye.z + .10f};
                radius = {.22f, .22f, .24f};
            }
            else if (name.starts_with("Mouth"))
            {
                origin = {side * .148f, face - .54f, Eye.z + .055f};
                if (name == "MouthLow")
                    origin.y -= .023f;
                if (name == "Mouthup")
                    origin.y += .026f;
                radius = {side ? .19f : .32f, .152f, .24f};
                power = .39f;
            }
            else if (name == "Neck_s")
            {
                origin = Neck;
                radius = {.87f, 1.06f, .94f};
            }
            else if (name.starts_with("Shoulder") && side)
            {
                origin = {side * std::abs(Shoulder.x), Shoulder.y, Shoulder.z};
                radius = {1.25f, 1.33f, 1.32f};
            }
            else if (name == "Spine01_s" || name == "Spine02_s" || name == "Spine03_s")
            {
                float t = name == "Spine01_s" ? .35f : name == "Spine02_s" ? .56f : .81f;
                origin = {0, std::lerp(Hip.y, Shoulder.y, t), .23f};
                radius = {2.45f, 1.71f, 2.20f};
                power = .68f;
            }
            else if (name.starts_with("Mune") && side)
            {
                origin = {side * .60f, Shoulder.y - 1.23f, .80f};
                radius = {.95f, 1.12f, 1.45f};
            }
            else if (name.starts_with("Kosi"))
            {
                origin = Hip;
                radius = {2.55f, 1.82f, 1.95f};
            }
            else if (name.starts_with("Siri") && side)
            {
                origin = {side * .76f, Hip.y - .06f, Hip.z - .55f};
                radius = {1.15f, 1.1f, .95f};
            }
            else if (name == "LegUpDam_s" && side)
            {
                origin = {side * .9f, Hip.y - .5f, Hip.z};
                radius = {1.36f, (Hip.y - Knee.y) * .80f, 1.37f};
                power = .42f;
            }
            else
                return false;
            auto clamp = [](Vector3 value, float lo, float hi)
            {
                return Vector3{std::clamp(value.x, lo, hi), std::clamp(value.y, lo, hi), std::clamp(value.z, lo, hi)};
            };
            auto scale = clamp(change.Scale, .47f, 1.63f);
            auto rot = EulerRotation(clamp(change.Rotation, -30.f, 30.f));
            auto offset = clamp(change.Position, -.24f, .24f);
            float length = std::clamp(change.Length - 1.f, -.3f, .3f);
            if (name == "FaceBase" || name.starts_with("Nose"))
                offset.z += length * .11f;
            else
                offset.x += length * .35f * side;
            for (auto &v : vertices)
            {
                auto local = v - origin;
                auto q = Vector3{local.x / radius.x, local.y / radius.y, local.z / radius.z};
                auto t = 1.f - LengthSquared(q);
                if (t <= 0)
                    continue;
                auto weight = power * t * t * (3 - 2 * t);
                v += (Rotate(rot, Product(local, scale)) + offset - local) * weight;
            }
            return true;
        }
    };
}
