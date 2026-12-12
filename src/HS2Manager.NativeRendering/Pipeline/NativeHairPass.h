#pragma once
#include "Device/GpuResources.h"
#include <memory>

namespace hs2
{
    // 每个输出像素覆盖头发着色器的完整 2×2 透明度网格。
    class NativeHairPass final
    {
    public:
        explicit NativeHairPass(GraphicsDevice &graphics);
        void Begin(int width, int height);
        void Bind();

        const std::vector<float> &ScreenParams() const
        {
            return screenParams_;
        }

        void ResolveDepth(const GpuDepthSurface &depth);
        void Resolve(GpuTexture &target, const GpuDepthSurface &opaque, const GpuDepthSurface &depth);

    private:
        void Draw(const GpuDepthSurface &depth, ID3D11RenderTargetView *target, ID3D11ShaderResourceView *opaque);
        GraphicsDevice &graphics_;
        std::vector<float> screenParams_;
        std::unique_ptr<GpuTexture> color_;
        std::unique_ptr<GpuDepthSurface> depth_;
        ComPtr<ID3D11VertexShader> vertex_;
        ComPtr<ID3D11PixelShader> pixel_, depthPixel_;
        ComPtr<ID3D11BlendState> blend_;
        ComPtr<ID3D11DepthStencilState> test_;
    };
}
