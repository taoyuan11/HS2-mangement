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
    // 只作为缺失发型的显示偏好，不能混进原卡使用的数字编号表。
    constexpr Style ProceduralHair[] = {{"层次齐颌发", "curve_bob"}, {"高束马尾", "curve_ponytail"},
                                        {"双束卷发", "curve_twins"}, {"长波浪", "curve_wave"},
                                        {"双编发", "curve_braids"}, {"盘发", "curve_bun"}};
    struct Ornament
    {
        int Category, Id;
        const char *Name, *Mesh, *Parent;
    };

    // 独立制作的几何版型，不附带原版网格、纹理或缩略图。
    constexpr Ornament Ornaments[] = {
        {351, 0, "双线发夹", "pin", "N_Hair_pin_L"},
        {351, 19, "胶囊形饰件", "capsule", "N_Head_top"},
        {351, 62, "折线装甲", "chevron_plate", "N_Hitai"},
        {351, 65, "侧翼甲片", "wing_plate", "N_Hitai"},
        {351, 67, "盾形装甲", "shield_plate", "N_Face"},
        {351, 81, "天线饰件", "antenna", "N_Head_top"},
        {351, 83, "弧面护目片", "guard_lens", "N_Head"},
        {355, 13, "花边颈饰", "lace_collar", "N_Neck"},
        {355, 203, "金边护颈", "neck_guard", "N_Neck"},
        {355, 217, "双层长飘带", "long_ribbon", "N_Chest_f"},
        {358, 9, "绒球尾饰", "puff_tail", "N_Waist_b"},
        {358, 13, "腰侧护甲", "waist_guard", "N_Waist_L"},
        {361, 1, "双环", "twin_ring", "N_Index_L"},
        {361, 2, "镶珠指环", "bead_ring", "N_Middle_R"},
        {361, 21, "左腕袖口", "left_cuff", "N_Wrist_L"},
        {361, 22, "右腕袖口", "right_cuff", "N_Wrist_R"},
    };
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
