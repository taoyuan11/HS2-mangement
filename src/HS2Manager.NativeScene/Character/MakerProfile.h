#pragma once
#include "Library/StandaloneLibrary.h"

namespace hs2
{
    // Only opt in after an explicit import. No drive discovery or game access at preview time.
    struct MakerProfile
    {
        fs::path Root, Bundles, Scene, Types;
        bool Imported = false, Builtin = false;

        explicit MakerProfile(const fs::path &library)
        {
            Root = library / "Assets/Maker";
            bool independent = ResourceContext::Initialized(library);
            Imported = independent && fs::is_regular_file(Root / "profile.json");
            Builtin = independent && !Imported;
            if (Imported)
            {
                auto manifest = Json::parse(ReadFile(Root / "profile.json", 4096));
                if (manifest.value("format", "") != "hs2manager-maker" || manifest.value("version", 0) != 1)
                    throw std::runtime_error("本地捏人资源版本不受支持");
            }
            Bundles = Imported ? Root / "Bundles" : library / "abdata";
            Scene = Imported ? Root / "Scene" : library / "HoneySelect2_Data";
            Types = Imported ? Root / "Types" : Scene / "Managed";
        }
    };
}
