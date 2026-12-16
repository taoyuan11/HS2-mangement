#include "StandaloneAssets.h"
#include <iostream>

using namespace hs2;
using namespace hs2::creation::standalone;

int wmain(int argc, wchar_t **argv)
{
    try
    {
        if (argc != 4)
            throw std::invalid_argument("Usage: hs2_standalone_assets <cache> <scripts/assets> <new directory>");
        auto cache = fs::absolute(argv[1]), assets = fs::absolute(argv[2]), output = fs::absolute(argv[3]);
        auto source = cache / "makehuman.zip", systemAssets = cache / "system.zip";
        if (fs::exists(output))
            throw std::invalid_argument("资源编译需要新的输出目录");
        auto recipe = Json::parse(ReadFile(assets / "StandaloneRecipe.json", 64 * 1024));
        for (auto &file : {source, systemAssets})
            if (HashFile(file) != recipe.at("archives").at(Utf8(file.filename())).at("sha256").get<std::string>())
                throw std::runtime_error("MakeHuman 源归档 SHA-256 不符：" + Utf8(file));
        Mesh base;
        std::map<std::string, std::string> images;
        ZipArchive system(systemAssets);
        auto model = CompileGeometry(ZipArchive(source), system, recipe, base, images);
        std::cout << "Compiled " << base.Points.size() << " points, " << model.at("parts").size() << " parts, "
                  << model.at("shapes").size() << " shapes\n";
        model["textures"] = CompileTextures(system, base, images);
        auto bytes = Json::to_msgpack(model);
        if (bytes.size() > 64 * 1024 * 1024)
            throw std::runtime_error("HSM2 模型超过解压上限");
        if (!fs::create_directory(output))
            throw std::runtime_error("无法创建资源编译目录");
        WriteAtomic(output / "character.msgpack", bytes);
        for (int sex = 0; sex < 2; ++sex)
        {
            auto name = sex ? "female.png" : "male.png";
            WriteAtomic(output / name, DefaultCard(sex, ReadFile(assets / "portraits" / name)));
        }
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
