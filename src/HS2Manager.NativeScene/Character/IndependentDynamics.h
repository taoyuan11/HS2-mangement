#pragma once
#include "Character/IndependentRig.h"
#include <stop_token>

namespace hs2::independent
{
    class DrapeBatch;
    void PrepareIndependentDynamics(NativeCharacterScene &scene, const Rig &rig, NativeScenePart &skeleton,
                                    std::stop_token token, std::span<DrapeBatch> batches = {});
}
