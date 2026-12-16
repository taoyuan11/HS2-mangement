#pragma once
#include "Baking/ExportGpuPass.h"
#include "Common/Core.h"
#include "Materials/IndependentMaterial.h"
#include <map>
#include <set>

namespace hs2
{
    // 一次导出使用一个实例，所有路径和去重记录都限制在本次模型目录内。
    class IndependentPbrBake final
    {
    public:
        IndependentPbrBake(GraphicsDevice &graphics, const fs::path &directory, bool hasHead);
        Json Bake(const NativeSceneRenderer &renderer, const std::string &id, std::stop_token token = {});
        std::set<std::string> Issues, Warnings;

    private:
        GraphicsDevice &graphics_;
        fs::path directory_;
        bool hasHead_;
        ExportGpuPass pass_;
        std::map<std::string, std::string> files_;
    };
}
