#include "Standalone/StandaloneAssets.h"
#include "Character/IndependentFitting.h"
#include "ThirdParty/Miniz/miniz_tinfl.h"
#include <iostream>

using namespace hs2;
using namespace hs2::creation::standalone;

namespace
{
    void Check(bool ok, const std::string &message)
    {
        if (!ok)
            throw std::runtime_error(message);
    }

    void Synthetic()
    {
        auto mesh = ReadObj("v 0 7 1.5\nv 1 7 1.5\nv 1 0 1.5\nv 0 0 1.5\nvt .8 .1\nvt .9 .1\nvt .2 .2\n"
                            "g body\nf 1/1 2/2 3/2 4/1\nf 1/3 3/2 4/1\n");
        auto &faces = mesh.Groups.at(0).second;
        InsetMouth(mesh, faces);
        Check(mesh.Points[0].Z == 1.5 && mesh.Points[1].Z == 1.4 && mesh.Points[2].Z == 1.5, "口腔接缝发生偏移");
        auto surface = Surface(mesh, faces);
        Check(surface.at("vertices").get_binary().size() == 5 * sizeof(independent::Corner) &&
                  surface.at("indices").get_binary().size() == 9 * sizeof(unsigned),
              "UV 接缝或扇形拆分丢失");
        bool rejected = false;
        try
        {
            ReadObj("v 0 0 0\nvt 0 0\nf 1/1 1/1 2/1\n");
        }
        catch (const std::runtime_error &)
        {
            rejected = true;
        }
        Check(rejected, "未拒绝越界的 OBJ 顶点");
        const auto rig = nlohmann::ordered_json::parse(
            R"({"license":"CC0","weights":{"spine01":[[0,0.2]],"spine02":[[0,0.4]],"neck":[[0,0.2]],)"
            R"("foot.L":[[0,0.3]],"upperleg.R":[[0,0.1]],"head":[[0,0.01]]}})");
        auto weights = SkinWeights(rig, 1);
        independent::Skin skin{};
        std::memcpy(&skin, weights.get_binary().data(), sizeof(skin));
        Check(skin.Bone[0] == 2 && skin.Bone[1] == 10 && skin.Bone[2] == 3 && skin.Bone[3] == 14 &&
                  skin.Weight[0] == .5f && skin.Weight[1] == .25f,
              "蒙皮合并、截断或归一化错误");
    }

    Json ReadModel(const fs::path &file)
    {
        auto input = ReadFile(file, 64 * 1024 * 1024);
        Check(input.size() > 8 && !std::memcmp(input.data(), "HSM2", 4), "模型头无效");
        uint32_t size;
        std::memcpy(&size, input.data() + 4, sizeof(size));
        Check(size > 0 && size <= 64 * 1024 * 1024, "模型大小无效");
        Bytes bytes(size);
        Check(tinfl_decompress_mem_to_mem(bytes.data(), size, input.data() + 8, input.size() - 8, 0) == size,
              "模型解压失败");
        return Json::from_msgpack(bytes);
    }

    // 重建时比对所有几何缓冲，不把压缩器或位图过滤器的差异算作网格变化。
    void Compare(const Json &expected, const Json &model)
    {
        for (auto name : {"version", "base", "joints", "weights", "shapes"})
            Check(model.at(name) == expected.at(name), std::string("模型字段不一致：") + name);
        Check(model.at("parts").size() == expected.at("parts").size(), "部件数量不符");
        for (auto &[name, part] : expected.at("parts").items())
            for (auto &[key, value] : part.items())
                Check(value == model.at("parts").at(name).at(key), "部件不一致：" + name + "/" + key);
        const auto &textures = model.at("textures");
        Check(textures.size() == expected.at("textures").size(), "贴图数量不符");
        double largest = 0;
        std::string worst;
        for (auto &[name, image] : expected.at("textures").items())
        {
            auto &before = image.get_binary();
            auto &after = textures.at(name).get_binary();
            Check(!before.empty() && before.size() == after.size(), "贴图大小不符：" + name);
            uint64_t sum = 0;
            bool hasData = false;
            for (size_t i = 0; i < before.size(); ++i)
            {
                sum += std::abs(int(before[i]) - int(after[i]));
                hasData |= after[i] != 0;
            }
            Check(hasData, "生成了空白贴图：" + name);
            auto error = double(sum) / before.size();
            if (error > largest)
            {
                largest = error;
                worst = name;
            }
        }
        std::cout << "Textures: " << textures.size() << ", largest mean absolute byte difference: " << largest
                  << " / 255 (" << worst << ")\n";
        std::cout << "PASS HSM2 geometry: " << model.at("base").get_binary().size() / sizeof(Vector3) << " points, "
                  << model.at("shapes").size() << " shapes, " << model.at("parts").size() << " parts\n";
    }
}

int wmain(int argc, wchar_t **argv)
{
    try
    {
        Check(argc == 3 || argc == 4, "Expected portrait directory, reference resources and optional rebuilt HSM2");
        Synthetic();
        for (int sex = 0; sex < 2; ++sex)
        {
            auto name = sex ? "female.png" : "male.png";
            auto card = DefaultCard(sex, ReadFile(fs::path(argv[1]) / name));
            Check(card == ReadFile(fs::path(argv[2]) / name), std::string("新建人物卡内容不符：") + name);
        }
        if (argc == 4)
            Compare(ReadModel(fs::path(argv[2]) / "character.hsm"), ReadModel(argv[3]));
        std::cout << "PASS native OBJ, skin weights and both default cards\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
