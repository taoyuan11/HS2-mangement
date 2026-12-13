#pragma once
#include "Pipeline/NativeFramePipeline.h"
#include <map>

namespace hs2
{
    class IndependentFrame
    {
        struct State;
        std::unique_ptr<State> state_;
        const GpuTexture &DrawFrame(NativeRenderCamera camera, int width, int height, bool measureParts);

    public:
        IndependentFrame(GraphicsDevice &graphics, NativeCharacterScene &scene, NativeFrameOptions options);
        ~IndependentFrame();
        NativeFrameOptions Options;
        const GpuTexture &Draw(NativeRenderCamera camera, int width, int height);
        // 不保存图像。与预览共用蒙皮、纹理透明度和深度测试，只统计可见的部件像素。
        std::map<std::string, size_t> MeasureParts(NativeRenderCamera camera, int width, int height);
        const GpuTexture &LastFrame() const;
    };
}
