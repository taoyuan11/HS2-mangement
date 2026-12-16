#pragma once
#include "Pipeline/NativeRenderCamera.h"

namespace hs2::independent
{
    struct CameraLighting
    {
        Vector4 Key, Back;
    };

    // 方向均从被照点指向灯。目标引擎保存的光线传播方向需另取反。
    inline CameraLighting StudioLights(const NativeRenderCamera &camera)
    {
        using namespace DirectX;
        auto world = camera.World();
        auto frame = XMLoadFloat4x4(&world);
        CameraLighting lights;
        XMStoreFloat4(&lights.Key, XMVector3Normalize(XMVector3TransformNormal(
                                       XMVectorSet(.33869f, .13917f, -.93055f, 0), frame)));
        XMStoreFloat4(&lights.Back, XMVector3Normalize(XMVector3TransformNormal(
                                        XMVectorSet(0, -.25882f, .96593f, 0), frame)));
        return lights;
    }
}
