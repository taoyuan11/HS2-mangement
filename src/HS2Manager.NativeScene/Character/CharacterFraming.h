#pragma once
#include "Scene/SceneTypes.h"
#include <stop_token>

namespace hs2
{
    NativeRendererBounds MeasureDrawnBounds(const NativeCharacterScene &scene, bool face = false,
                                            std::stop_token token = {});

    // 适用于纵向视场角 35° 的正面预览。横向缩放同时适配桌面窄栏和横屏批量渲染。
    float CharacterDistance(NativeRendererBounds bounds, float aspect, bool face);
}
