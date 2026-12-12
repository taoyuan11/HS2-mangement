#pragma once
#include "Pipeline/NativeFramePipeline.h"

namespace hs2
{
    class IndependentFrame
    {
        struct State;
        std::unique_ptr<State> state_;

    public:
        IndependentFrame(GraphicsDevice &graphics, NativeCharacterScene &scene, NativeFrameOptions options);
        ~IndependentFrame();
        NativeFrameOptions Options;
        const GpuTexture &Draw(NativeRenderCamera camera, int width, int height);
        const GpuTexture &LastFrame() const;
    };
}
