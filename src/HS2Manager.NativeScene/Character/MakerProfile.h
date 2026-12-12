#pragma once
#include "Library/StandaloneLibrary.h"

namespace hs2
{
    // 独立库只访问库内资源。旧版直接传入素材目录的验证工具仍可读取原有清单。
    struct MakerProfile
    {
        fs::path Root, Bundles, Scene, Types;
        std::string Warning;
        bool Imported = false, Builtin = false;

        explicit MakerProfile(const fs::path &library)
        {
            Root = library / "Assets/Maker";
            if (!ResourceContext::Initialized(library) && fs::is_directory(library / "abdata/list/characustom"))
            {
                Bundles = library / "abdata";
                Scene = library / "HoneySelect2_Data";
                Types = Scene / "Managed";
                return;
            }
            UseBuiltin();
            try
            {
                if (!fs::is_regular_file(Root / "profile.json"))
                    return;
                auto manifest = Json::parse(ReadFile(Root / "profile.json", 4096));
                if (manifest.value("format", "") != "hs2manager-maker" || manifest.value("version", 0) != 1)
                    throw std::runtime_error("版本不受支持");
                if (!fs::is_directory(Root / "Bundles/list/characustom") ||
                    !fs::is_regular_file(Root / "Bundles/chara/oo_base.unity3d") ||
                    !fs::is_regular_file(Root / "Scene/globalgamemanagers") ||
                    !fs::is_regular_file(Root / "Types/Assembly-CSharp.types") ||
                    !fs::is_regular_file(Root / "rig.shapes"))
                    throw std::runtime_error("文件不完整");
                Bundles = Root / "Bundles";
                Scene = Root / "Scene";
                Types = Root / "Types";
                Imported = true;
                Builtin = false;
            }
            catch (const std::exception &error)
            {
                UseBuiltin(error.what());
            }
        }

        void UseBuiltin(std::string reason = {})
        {
            Imported = false;
            Builtin = true;
            Bundles = Root.parent_path() / "Bundles";
            Scene.clear();
            Types.clear();
            if (!reason.empty())
                Warning = "已使用内置模型。可选场景资源不可用，" + reason;
        }
    };
}
