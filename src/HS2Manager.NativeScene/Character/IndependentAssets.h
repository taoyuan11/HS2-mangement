#pragma once
#include <array>
#include <string>

namespace hs2::independent
{
    // 编辑器、预览和导出共用同一组编号。原卡中的外部编号只用于读取，不写回替代项。
    struct Style
    {
        const char *Name, *Mesh;
    };

    constexpr Style Hair[] = {{"短发", "short01"},     {"侧分波波头", "bob02"}, {"披肩长发", "long01"},
                              {"马尾", "ponytail01"},  {"齐肩短发", "bob01"},   {"短碎发", "short02"},
                              {"偏分短发", "short03"}, {"利落短发", "short04"}, {"长辫", "braid01"},
                              {"蓬松卷发", "afro01"}};
    constexpr Style Shoes[] = {{"皮鞋", "shoes04"}, {"运动鞋", "shoes05"}};
    constexpr Style Female[] = {{"日常款", "female_casualsuit01"},
                                {"休闲款", "female_casualsuit02"},
                                {"正装", "female_elegantsuit01"},
                                {"运动款", "female_sportsuit01"}};
    constexpr Style Male[] = {{"日常款", "male_casualsuit03"},
                              {"休闲款", "male_casualsuit02"},
                              {"正装", "male_elegantsuit01"},
                              {"运动款", "male_casualsuit04"}};
    constexpr int PleatedSkirt = 5;
    constexpr int Brows = 12, Lashes = 4;

    inline std::string Brow(int index)
    {
        return std::string(index < 9 ? "eyebrow00" : "eyebrow0") + std::to_string(index + 1);
    }

    inline std::string Lash(int index)
    {
        return "eyelashes0" + std::to_string(index + 1);
    }
}
