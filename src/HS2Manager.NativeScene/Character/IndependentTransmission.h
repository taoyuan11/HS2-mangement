#pragma once
#include "Scene/SceneTypes.h"

namespace hs2::independent
{
    // 只有带透射的双面绣线使用这组参数。共用着色器但未启用透光的外衣不接收编辑。
    inline bool TransmittingSatin(const GpuMaterialData &material)
    {
        const auto &f = material.Floats;
        return f.contains("_Mode") && f.at("_Mode") == 0 && f.contains("_BlendSCR") && f.at("_BlendSCR") == 5 &&
               f.contains("_BlendDST") && f.at("_BlendDST") == 10 && f.contains("_DitherSwitch") &&
               f.at("_DitherSwitch") > .5f && f.contains("_Cutoff") && f.at("_Cutoff") > 0 && f.at("_Cutoff") < .2f &&
               f.contains("_AlphaEx") && f.at("_AlphaEx") < 0 && f.contains("_Translucency") && f.at("_Translucency") > 0;
    }
}
