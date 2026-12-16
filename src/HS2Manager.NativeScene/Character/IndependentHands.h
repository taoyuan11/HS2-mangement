#pragma once
#include "Character/IndependentRig.h"
#include <array>
#include <stop_token>

namespace hs2::independent
{
    // 自有基础模型提供每指的三个关节和指尖。指尖只用于确定末节方向，无须额外骨骼。
    struct HandJoints
    {
        static constexpr std::array Names{"Thumb", "Index", "Middle", "Ring", "Little"};
        using Chain = std::array<Vector3, 4>;
        std::array<std::array<Chain, 5>, 2> Points{};
        static std::string Name(int side, int finger, int link)
        {
            return std::string("cf_J_Hand_") + Names[finger] + "0" + std::to_string(link + 1) + (side ? "_R" : "_L");
        }

        static int Mount(std::string_view key)
        {
            if (!key.starts_with("N_") || (!key.ends_with("_L") && !key.ends_with("_R")))
                return -1;
            key.remove_prefix(2);
            key.remove_suffix(2);
            for (int i = 0; i < 5; ++i)
                if (key == Names[i])
                    return i;
            return -1;
        }
    };

    void BindHands(const Rig &rig, const HandJoints &hands, NativeCharacterScene &scene, NativeScenePart &skeleton,
                   std::stop_token token);
}
