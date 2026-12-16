#include "StandaloneAssets.h"
#include <bit>

namespace hs2::creation::standalone
{
    namespace
    {
        // 保持卡片字段顺序和单精度浮点编码，便于直接比对已发布的两张新建卡。
        using Record = nlohmann::ordered_json;

        void Append(Bytes &to, const Bytes &from)
        {
            to.insert(to.end(), from.begin(), from.end());
        }

        template <class T> void Number(Bytes &to, T n)
        {
            static_assert(std::endian::native == std::endian::little);
            auto bytes = std::bit_cast<std::array<uint8_t, sizeof(T)>>(n);
            to.insert(to.end(), bytes.begin(), bytes.end());
        }

        void Block(Bytes &out, const Record &value)
        {
            auto bytes = Record::to_msgpack(value);
            Number(out, uint32_t(bytes.size()));
            Append(out, bytes);
        }
    }

    Bytes DefaultCard(int sex, Bytes portrait)
    {
        if ((sex != 0 && sex != 1) || CardParser::FindPngEnd(portrait) != portrait.size())
            throw std::invalid_argument("新建卡要求合法的性别和纯 PNG 封面");
        const Record white = {1.f, 1.f, 1.f, 1.f};
        const Record dark = sex ? Record{.27f, .16f, .13f, 1.f} : Record{.15f, .11f, .10f, 1.f};
        const Record mid(4, .5f);
        const Record eye = {{"whiteColor", white},
                            {"pupilId", 0},
                            {"pupilColor", sex ? Record{.34f, .22f, .17f, 1.f} : Record{.23f, .27f, .26f, 1.f}},
                            {"pupilW", .59f},
                            {"pupilH", .59f},
                            {"pupilEmission", 0.f},
                            {"blackId", 0},
                            {"blackColor", {.04f, .03f, .02f, 1.f}},
                            {"blackW", .5f},
                            {"blackH", .5f}};
        const Record makeup = {{"cheekId", sex},   {"cheekColor", {.97f, .45f, .42f, .36f}},
                               {"lipId", sex},     {"lipColor", {.78f, .32f, .33f, .54f}},
                               {"eyeshadowId", 0}, {"eyeshadowColor", dark}};
        const Record face = {{"shapeValueFace", Record(59, .5f)},
                             {"headId", 0},
                             {"skinId", 0},
                             {"detailId", 0},
                             {"detailPower", .5f},
                             {"eyebrowId", sex ? 1 : 8},
                             {"eyebrowColor", dark},
                             {"eyebrowLayout", mid},
                             {"eyebrowTilt", .5f},
                             {"eyelashesId", sex ? 2 : 0},
                             {"eyelashesColor", dark},
                             {"pupilSameSetting", true},
                             {"pupilY", .5f},
                             {"whiteShadowScale", .5f},
                             {"pupil", Record(2, eye)},
                             {"hlId", 0},
                             {"hlColor", white},
                             {"hlLayout", mid},
                             {"hlTilt", .5f},
                             {"moleId", 0},
                             {"moleColor", dark},
                             {"moleLayout", mid},
                             {"beardId", 0},
                             {"beardColor", dark},
                             {"makeup", makeup}};
        const Record body = {{"shapeValueBody", Record(33, .5f)},
                             {"skinId", 0},
                             {"skinColor", sex ? Record{.97f, .855f, .795f, 1.f} : Record{.9f, .75f, .64f, 1.f}},
                             {"detailId", 0},
                             {"detailPower", .5f},
                             {"bustSoftness", .5f},
                             {"bustWeight", .5f},
                             {"nailColor", white},
                             {"sunburnId", 0},
                             {"sunburnColor", white},
                             {"nipId", 0},
                             {"nipColor", white},
                             {"underhairId", 0},
                             {"underhairColor", dark}};
        Record hair = {{"sameSetting", true}, {"autoSetting", false}, {"parts", Record::array()}};
        for (int i = 0; i < 4; ++i)
        {
            int id = i == 0 ? (sex ? 2 : 5) : 0;
            hair["parts"].push_back({{"bundleId", id},
                                     {"id", id},
                                     {"baseColor", dark},
                                     {"topColor", dark},
                                     {"underColor", dark},
                                     {"specular", white},
                                     {"meshType", 0},
                                     {"meshColor", dark},
                                     {"acsColorInfo", Record::array()},
                                     {"dictBundle", Record::object()}});
        }
        const Record fabric = {{"baseColor", white}, {"pattern", 0},      {"patternColor", white}, {"layout", mid},
                               {"rotation", 0.f},    {"glossPower", .3f}, {"metallicPower", 0.f}};
        Record clothes = {{"parts", Record::array()}};
        for (int i = 0; i < 8; ++i)
        {
            int id = i < 2 ? (sex ? 1 : 3) : int(i == 7);
            clothes["parts"].push_back(
                {{"id", id}, {"breakRate", 0.f}, {"colorInfo", Record(3, fabric)}, {"hideOpt", {false, false}}});
        }
        const Record color = {{"color", white}, {"glossPower", .5f}, {"metallicPower", 0.f}, {"smoothnessPower", .5f}};
        const Record zero(3, 0.f), one(3, 1.f);
        const Record slot = {{"type", 350},
                             {"id", 0},
                             {"parentKey", "N_Head"},
                             {"hideCategory", 0},
                             {"hideTiming", 0},
                             {"noShake", false},
                             {"partsOfHead", true},
                             {"addMove", {2, 3, {zero, zero, one, zero, zero, one}}},
                             {"colorInfo", Record(4, color)}};
        Bytes custom, coordinate;
        Block(custom, face);
        Block(custom, body);
        Block(custom, hair);
        Block(coordinate, clothes);
        Block(coordinate, {{"parts", Record(20, slot)}});

        Record info = Record::array();
        Bytes data;
        auto add = [&](const char *name, const Bytes &bytes)
        {
            info.push_back({{"name", name}, {"pos", data.size()}, {"size", bytes.size()}, {"version", "1.0.0"}});
            Append(data, bytes);
        };
        add("Custom", custom);
        add("Coordinate", coordinate);
        add("Parameter", Record::to_msgpack({{"sex", sex},
                                             {"fullname", "新角色"},
                                             {"birthMonth", 1},
                                             {"birthDay", 1},
                                             {"futanari", false},
                                             {"personality", 0},
                                             {"voiceRate", .5f}}));
        add("Parameter2",
            Record::to_msgpack({{"personality", 0}, {"voiceRate", .5f}, {"trait", 0}, {"mind", 0}, {"hAttribute", 0}}));
        Number(portrait, uint32_t(100));
        for (std::string_view text : {"【AIS_Chara】", "1.0.0"})
        {
            portrait.push_back(uint8_t(text.size()));
            portrait.insert(portrait.end(), text.begin(), text.end());
        }
        portrait.resize(portrait.size() + 6);
        Block(portrait, {{"lstInfo", info}});
        Number(portrait, uint64_t(data.size()));
        Append(portrait, data);
        return portrait;
    }
}
