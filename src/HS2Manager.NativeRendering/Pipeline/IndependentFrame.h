#pragma once
#include "Pipeline/NativeFramePipeline.h"
#include <map>

namespace hs2
{
    namespace independent
    {
        struct SlotEnvelopes;
    }

    struct IndependentPrograms
    {
        ComPtr<ID3D11VertexShader> VS, BackVS;
        ComPtr<ID3D11PixelShader> PS, BackPS, DepthPS, ContactPS, ReducePS, BrightPS, SoftPS, CoveragePS, LensPS;
        ComPtr<ID3D11PixelShader> FiberFrontPS, FiberDensityPS;
    };

    class IndependentFrame
    {
        struct State;
        std::unique_ptr<State> state_;
        const GpuTexture &DrawFrame(NativeRenderCamera camera, int width, int height, bool measureParts);

    public:
        IndependentFrame(GraphicsDevice &graphics, NativeCharacterScene &scene, NativeFrameOptions options);
        ~IndependentFrame();
        NativeFrameOptions Options;
        // 允许同一设备线程上的开发工具替换已编译的程序，保留场景和常驻 GPU 资源。
        IndependentPrograms &Programs();
        // 开发工具可向试验程序提供装配后的服装与发束范围。常规预览不需要扫描绑定顶点。
        void SetSlotEnvelopes(const independent::SlotEnvelopes &bounds);
        const GpuTexture &Draw(NativeRenderCamera camera, int width, int height);
        // 标签图使用 RGB 三个通道表示编号的高、中、低位。混合边缘另计。
        const GpuTexture &DrawParts(NativeRenderCamera camera, int width, int height)
        {
            return DrawFrame(camera, width, height, true);
        }
        // 不保存图像。与预览共用蒙皮、纹理透明度和深度测试，只统计可见的部件像素。
        std::map<std::string, size_t> MeasureParts(NativeRenderCamera camera, int width, int height);
        const GpuTexture &LastFrame() const;
    };
}
