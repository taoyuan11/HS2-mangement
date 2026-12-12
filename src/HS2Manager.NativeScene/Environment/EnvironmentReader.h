#pragma once
#include "Character/CharacterDefinition.h"
#include "Assets/AssetStore.h"
#include "Common/Core.h"
#include "Preview/PreviewResourceContext.h"

namespace hs2
{
    void CheckMakerLighting(const fs::path &root);
    std::vector<fs::path> ExtractUnityBundles(const fs::path &source, const fs::path &cache,
                                              std::stop_token cancellation = {});
    EnvironmentDefinition ReadCharacterEnvironment(const fs::path &game, const fs::path &cache,
                                                   NativeGpuAssetStore &assets, std::vector<AssetSelection> &selections,
                                                   std::vector<std::string> &diagnostics,
                                                   std::stop_token cancellation = {}, PreviewResources resources = {});
}
