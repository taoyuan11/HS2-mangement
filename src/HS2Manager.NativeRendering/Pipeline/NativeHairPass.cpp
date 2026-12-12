#include "Pipeline/NativeHairPass.h"
#include "Common/RenderMath.h"
#include <d3dcompiler.h>
#include <stdexcept>

namespace hs2
{
    NativeHairPass::NativeHairPass(GraphicsDevice &graphics) : graphics_(graphics)
    {
        graphics.VerifyThread();
        static constexpr char source[] = R"hlsl(
Texture2D<float3> hairColor : register(t0);
Texture2D<float> hairDepth : register(t1);
Texture2D<float> opaqueDepth : register(t2);

float4 VS(uint id : SV_VertexID) : SV_Position
{
    return float4(float2((id << 1) & 2, id & 2) * float2(2, -2) + float2(-1, 1), 0, 1);
}

float4 SampleDepths(int2 p)
{
    return float4(hairDepth[p], hairDepth[p + int2(1, 0)],
                  hairDepth[p + int2(0, 1)], hairDepth[p + int2(1, 1)]);
}

float Nearest(float4 z)
{
    return max(max(z.x, z.y), max(z.z, z.w));
}

float DepthPS(float4 position : SV_Position) : SV_Depth
{
    return Nearest(SampleDepths(2 * int2(position.xy)));
}

float4 PS(float4 position : SV_Position, out float depth : SV_Depth) : SV_Target
{
    int2 p = int2(position.xy);
    float4 samples = SampleDepths(2 * p);
    depth = Nearest(samples);
    float scene = opaqueDepth[p];
    // Reversed Z. Never expand the silhouette into an empty or occluded pixel.
    if (depth == 0 || depth < scene)
        discard;

    // Keep geometric coverage separate from colour. Overlapping layers should
    // not dilute the nearest lock as much as samples on that same surface.
    float coverage = 0;
    float4 sum = 0;
    [unroll] for (int i = 0; i < 4; ++i)
    {
        if (samples[i] > 0 && samples[i] >= scene)
        {
            float separation = (depth - samples[i]) / depth;
            float weight = lerp(1, 0.25, smoothstep(0.001, 0.014, separation));
            sum += float4(hairColor[2 * p + int2(i & 1, i >> 1)], 1) * weight;
            coverage += 0.25;
        }
    }
    float3 color = sum.rgb / sum.a;

    // Each dither phase occurs twice in this ring. Only compare visible hair
    // samples, never the background or skin showing through a gap.
    static const int2 offsets[8] = {
        int2(-1,-1), int2(2,-1), int2(-1,2), int2(2,2),
        int2(-2,0), int2(1,-2), int2(3,1), int2(0,3)
    };
    const float3 luma = float3(0.2126, 0.7152, 0.0722);
    float count = 0, light = 0, overlap = 0;
    [unroll] for (int j = 0; j < 8; ++j)
    {
        int2 q = 2 * p + offsets[j];
        float z = hairDepth[q];
        if (z > 0 && z >= opaqueDepth[q >> 1])
        {
            count += 1;
            light += dot(hairColor[q], luma);
            float gap = (z - depth) / depth;
            overlap += smoothstep(0.002, 0.018, gap) * (1 - smoothstep(0.04, 0.09, gap));
        }
    }

    // Repeated screen-space masks under-cover dense layers. Blend toward
    // three independent layers (1 - (1 - coverage)^3), preserving loose wisps.
    float density = saturate(count / 5);
    coverage += density * coverage * (1 - coverage) * (2 - coverage);
    float value = dot(color, luma);
    float contrast = (count * value - light) / (8 * max(value, 0.001));
    color *= (1 + clamp(contrast * 0.65, -0.12, 0.12)) * (1 - 0.45 * overlap / 8);
    return float4(color * coverage, coverage);
}
)hlsl";
        auto compile = [](const char *entry, const char *target)
        {
            ComPtr<ID3DBlob> code, error;
            if (FAILED(D3DCompile(source, sizeof(source) - 1, "HairResolve", nullptr, nullptr, entry, target, 0, 0,
                                  &code, &error)))
                throw std::runtime_error(error ? static_cast<const char *>(error->GetBufferPointer())
                                               : "Hair resolve shader compilation failed.");
            return code;
        };
        static const auto vs = compile("VS", "vs_5_0"), ps = compile("PS", "ps_5_0");
        static const auto ds = compile("DepthPS", "ps_5_0");
        auto *device = graphics.Device();
        CheckHResult(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex_),
                     "Create hair resolve vertex shader");
        CheckHResult(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel_),
                     "Create hair resolve pixel shader");
        CheckHResult(device->CreatePixelShader(ds->GetBufferPointer(), ds->GetBufferSize(), nullptr, &depthPixel_),
                     "Create hair depth shader");
        D3D11_BLEND_DESC blend{};
        auto &rt = blend.RenderTarget[0];
        rt.BlendEnable = TRUE;
        rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ONE;
        rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        CheckHResult(device->CreateBlendState(&blend, &blend_), "Create hair coverage blend");
        D3D11_DEPTH_STENCIL_DESC test{};
        test.DepthEnable = TRUE;
        test.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        test.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
        CheckHResult(device->CreateDepthStencilState(&test, &test_), "Create hair resolve depth state");
    }

    void NativeHairPass::Begin(int width, int height)
    {
        graphics_.VerifyThread();
        if (width < 1 || height < 1 || width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION / 2 ||
            height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION / 2)
            throw std::invalid_argument("Invalid hair sampling dimensions.");
        if (!color_ || color_->Width() != width * 2 || color_->Height() != height * 2)
        {
            auto color = std::make_unique<GpuTexture>(graphics_, width * 2, height * 2, true,
                                                      DXGI_FORMAT_R11G11B10_FLOAT, false);
            depth_ = std::make_unique<GpuDepthSurface>(graphics_, width * 2, height * 2, false);
            color_ = std::move(color);
            // 原材质在深度和颜色通道中都用 _ScreenParams 计算网点相位。
            screenParams_ = {2.f * width, 2.f * height, 1 + .5f / width, 1 + .5f / height};
        }
        const float zero[4]{};
        graphics_.Context()->ClearRenderTargetView(color_->Target.Get(), zero);
        graphics_.Context()->ClearDepthStencilView(depth_->Depth.Get(), D3D11_CLEAR_DEPTH, 0, 0);
    }

    void NativeHairPass::Bind()
    {
        graphics_.VerifyThread();
        SetTarget(graphics_, color_->Target.Get(), color_->Width(), color_->Height(), depth_->Depth.Get());
    }

    void NativeHairPass::ResolveDepth(const GpuDepthSurface &depth)
    {
        Draw(depth, nullptr, nullptr);
    }

    void NativeHairPass::Resolve(GpuTexture &target, const GpuDepthSurface &opaque, const GpuDepthSurface &depth)
    {
        Draw(depth, target.Target.Get(), opaque.View.Get());
    }

    void NativeHairPass::Draw(const GpuDepthSurface &depth, ID3D11RenderTargetView *target,
                              ID3D11ShaderResourceView *opaque)
    {
        graphics_.VerifyThread();
        auto *ctx = graphics_.Context();
        ctx->ClearState();
        SetTarget(graphics_, target, depth.Width, depth.Height, depth.Depth.Get());
        ctx->OMSetDepthStencilState(test_.Get(), 0);
        ctx->OMSetBlendState(blend_.Get(), nullptr, ~0u);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vertex_.Get(), nullptr, 0);
        ctx->PSSetShader(target ? pixel_.Get() : depthPixel_.Get(), nullptr, 0);
        ID3D11ShaderResourceView *inputs[]{color_->View.Get(), depth_->View.Get(), opaque};
        ctx->PSSetShaderResources(0, 3, inputs);
        ctx->Draw(3, 0);
        ctx->ClearState();
    }
}
