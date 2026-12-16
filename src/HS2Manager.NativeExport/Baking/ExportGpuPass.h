#pragma once
#include "Device/GpuResources.h"

namespace hs2
{
    class ExportGpuPass final
    {
    public:
        ExportGpuPass(GraphicsDevice &graphics, const std::string &source, const char *pixelEntry, int constantBytes);
        ExportGpuPass(GraphicsDevice &graphics, std::span<const uint8_t> vertex, std::span<const uint8_t> pixel,
                      int constantBytes);
        void Draw(GpuTexture &target, std::span<const std::uint8_t> constants,
                  std::span<ID3D11ShaderResourceView *const> views, std::span<ID3D11SamplerState *const> samplers);

    private:
        void Create(std::span<const uint8_t> vertex, std::span<const uint8_t> pixel);
        GraphicsDevice &graphics_;
        int constantBytes_;
        ComPtr<ID3D11VertexShader> vertex_;
        ComPtr<ID3D11PixelShader> pixel_;
        ComPtr<ID3D11Buffer> constants_;
        ComPtr<ID3D11RasterizerState> rasterizer_;
        ComPtr<ID3D11DepthStencilState> depth_;
        ComPtr<ID3D11BlendState> blend_;
    };
}
