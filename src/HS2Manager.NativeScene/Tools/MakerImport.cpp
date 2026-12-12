#include "Animation/ShapeRig.h"
#include "Environment/EnvironmentReader.h"
#include "Library/StandaloneLibrary.h"
#include "Serialization/CliMetadata.h"
#include <iostream>

using namespace hs2;

namespace
{
    // Omit native code, managed method bodies, user strings, embedded resources and PE headers.
    Bytes TypeStreams(const metadata::Assembly &module)
    {
        Bytes result{'H', 'S', 'T', '1'};
        for (auto stream : {module.Tables, module.Strings, module.Blobs})
        {
            for (int shift = 0; shift < 32; shift += 8)
                result.push_back(static_cast<uint8_t>(stream.size() >> shift));
            result.insert(result.end(), stream.begin(), stream.end());
        }
        return result;
    }

    void Import(const fs::path &game, const fs::path &target)
    {
        auto bundles = game / "abdata", scene = game / "HoneySelect2_Data";
        CheckMakerLighting(game);
        for (auto file :
             {"abdata/abdata", "abdata/chara/oo_base.unity3d", "HoneySelect2_Data/globalgamemanagers",
              "HoneySelect2_Data/globalgamemanagers.assets", "HoneySelect2_Data/Managed/Assembly-CSharp.dll"})
            if (!fs::is_regular_file(game / file))
                throw std::runtime_error(std::string("缺少捏人资源 ") + file);
        auto copy = [&](const fs::path &source, const fs::path &destination)
        {
            if (!Within(fs::canonical(source), game) || !Within(destination, target))
                throw std::runtime_error("资源路径超出导入范围");
            fs::create_directories(destination.parent_path());
            fs::copy_file(source, destination);
            if (HashFile(source) != HashFile(destination))
                throw std::runtime_error("资源校验失败 " + Utf8(source.filename()));
        };
        std::cout << "正在转换骨骼形变和类型信息" << std::endl;
        auto shape = target / "rig.shapes";
        WriteAtomic(shape, NativeShapeRig(game).ExportRecipes());
        NativeShapeRig check(shape);
        for (auto &file : fs::directory_iterator(scene / "Managed"))
            if (file.is_regular_file() && file.path().extension() == ".dll")
            {
                metadata::Assembly module(file.path());
                if (module.Managed)
                {
                    auto dest = target / "Types" / file.path().filename().replace_extension(".types");
                    WriteAtomic(dest, TypeStreams(module));
                    metadata::Assembly verify(dest, metadata::Assembly::SchemaOnly{});
                }
            }
        std::cout << "正在导入捏人环境和灯光" << std::endl;
        for (auto name : {"UserData/setup.xml", "UserData/config/system.xml", "UserData/custom/customscene.dat",
                          "DHH_Data/UserSetting.ini", "DHH_Data/GraphicSetting.dhs", "DHH_Data/ModData/dhpost",
                          "BepInEx/config/BetterAA.cfg"})
            if (fs::is_regular_file(game / name))
                copy(game / name, target / name);
        if (fs::is_directory(game / "DHH_Data/LutTextures"))
            for (auto &file : fs::directory_iterator(game / "DHH_Data/LutTextures"))
                if (file.is_regular_file() && file.path().extension() == ".png")
                    copy(file.path(), target / "DHH_Data/LutTextures" / file.path().filename());
        auto plugins = game / "BepInEx/plugins";
        if (fs::is_regular_file(plugins / "IllusionFixes/HS2_Fix_GravityAdjust.dll"))
            WriteAtomic(target / "gravity", Bytes{1});
        if (fs::is_directory(plugins))
            for (const auto &entry : fs::recursive_directory_iterator(plugins))
                if (entry.is_regular_file() && entry.path().filename() == "HS2_SliderUnlocker.dll")
                {
                    WriteAtomic(target / "unlocked", Bytes{1});
                    break;
                }
        auto shaders = ExtractUnityBundles(plugins / "HS2_BetterAA.dll", target / "Effects");
        if (shaders.size() == 1)
            fs::rename(shaders.front(), target / "Antialiasing.unity3d");
        else if (!shaders.empty())
            throw std::runtime_error("暂不支持此版本的 BetterAA");
        for (auto &file : fs::directory_iterator(scene))
        {
            auto name = Utf8(file.path().filename());
            if (file.is_regular_file() &&
                (name == "globalgamemanagers" || name == "globalgamemanagers.assets" || name.starts_with("level") ||
                 name.starts_with("sharedassets") || name.starts_with("resources.assets")) &&
                (file.path().extension().empty() || file.path().extension() == ".assets" ||
                 file.path().extension() == ".resS" || file.path().extension() == ".resource"))
                copy(file.path(), target / "Scene" / file.path().filename());
        }
        for (auto name : {"unity default resources", "unity_builtin_extra"})
            copy(scene / "Resources" / name, target / "Scene/Resources" / name);
        std::cout << "正在导入人物、服装和动作资源" << std::endl;
        for (auto &file : fs::directory_iterator(bundles))
        {
            auto name = Utf8(file.path().filename());
            if (file.is_regular_file() && file.path().extension().empty() &&
                (name == "abdata" || name.starts_with("add")))
                copy(file.path(), target / "Bundles" / file.path().filename());
        }
        for (auto name : {"list/customshape.unity3d", "list/expression.unity3d"})
            copy(bundles / name, target / "Bundles" / name);
        for (auto group : {"chara", "list/characustom", "custom"})
            for (auto &file : fs::recursive_directory_iterator(bundles / group))
                if (file.is_regular_file() && file.path().extension() == ".unity3d")
                    copy(file.path(), target / "Bundles" / file.path().lexically_relative(bundles));
        WriteJson(target / "profile.json", {{"format", "hs2manager-maker"}, {"version", 1}});
    }
}

int wmain(int argc, wchar_t **argv)
{
    try
    {
        if (argc != 3)
            throw std::invalid_argument("Usage: HS2MakerImport <source-directory> <initialized-library>");
        auto source = fs::canonical(argv[1]), library = fs::canonical(argv[2]);
        if (!ResourceContext::Initialized(library) || SamePath(source, library) || Within(source, library) ||
            Within(library, source) || !fs::is_directory(library / "Assets") ||
            !Within(fs::canonical(library / "Assets"), library))
            throw std::invalid_argument("请指定互不包含的源目录与已初始化的独立库");
        auto destination = library / "Assets/Maker";
        if (fs::exists(destination))
            throw std::runtime_error("捏人资源目录已存在。请先将原目录移至库外备份。");
        auto staging = library / "Assets" / Path(".maker-" + NewId());
        if (!fs::create_directory(staging))
            throw std::runtime_error("无法创建导入暂存目录");
        try
        {
            Import(source, staging);
            fs::rename(staging, destination);
        }
        catch (...)
        {
            fs::remove_all(staging);
            throw;
        }
        std::cout << "导入完成。重新打开应用后生效。" << std::endl;
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
