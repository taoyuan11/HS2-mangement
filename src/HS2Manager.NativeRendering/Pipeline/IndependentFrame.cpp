#include "Pipeline/IndependentFrame.h"
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>

namespace hs2
{
    namespace
    {
        // 独立预览从 CPU 蒙皮结果绘制，和工作台、导出使用同一套坐标与 UV。
        constexpr char shader[] = R"(
cbuffer View : register(b0) {
    row_major float4x4 vp;
    float4 eye;
    float4 tint;
    float4 settings;
};
struct Input {float3 p: POSITION;float3 normal: NORMAL;float2 uv: TEXCOORD;};
struct Fragment {float4 p:SV_POSITION;float3 world:TEXCOORD0;float3 normal:TEXCOORD1;float2 uv:TEXCOORD2;};
Fragment VS(Input v) {
    Fragment f;
    f.p=mul(float4(v.p,1),vp);
    f.world=v.p; f.normal=v.normal;f.uv=v.uv;
    return f;
}
Texture2D diffuse:register(t0);
SamplerState texSampler:register(s0);
float4 PS(Fragment f):SV_TARGET {
    float4 tex=diffuse.Sample(texSampler,f.uv);
    clip(tex.a-.36);
    float3 n=normalize(f.normal);
    float3 v=normalize(eye.xyz-f.world);
    if(dot(n,v)<0)n=-n;
    float3 l=normalize(float3(.45,.72,.67));
    float wrap=saturate((dot(n,l)+.28)/1.28);
    float3 albedo=tex.rgb*pow(max(tint.rgb,.02),1.6);
    if(settings.y==1) albedo=lerp(tint.rgb*.07,tint.rgb*1.3,saturate(dot(tex.rgb,float3(.6,1.1,.3))));
    if(settings.y==2) albedo=tex.rgb*lerp(tint.rgb,1,smoothstep(.22,.7,tex.g));
    float spec=pow(saturate(dot(normalize(v+l),n)),settings.y==2?95:38);
    float rim=pow(1-saturate(dot(v,n)),3)*saturate(dot(n,float3(-.6,.6,-.55)));
    float3 c=albedo*(float3(.38,.405,.46)+float3(1.04,.96,.90)*wrap*settings.x);
    c+=rim*float3(.32,.36,.44)+spec*settings.x*(settings.y==2?.72:.057);
    return float4(c,1);
}
)";

        ComPtr<ID3DBlob> Compile(const char *name, const char *profile)
        {
            ComPtr<ID3DBlob> blob, errors;
            if (FAILED(D3DCompile(shader, sizeof(shader) - 1, "Independent", nullptr, nullptr, name, profile,
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &errors)))
                throw std::runtime_error(errors ? static_cast<char *>(errors->GetBufferPointer())
                                                : "独立着色器编译失败");
            return blob;
        }

        struct Vertex
        {
            Vector3 Position, Normal;
            Vector2 UV;
        };

        struct Constants
        {
            Matrix4x4 VP;
            Vector4 Eye, Tint, Settings;
        };

        struct Item
        {
            std::shared_ptr<NativeSceneRenderer> Renderer;
            std::unique_ptr<GpuTexture> Texture;
            ComPtr<ID3D11Buffer> Vertices, Indices;
            std::vector<Vertex> Data;
        };
    }

    struct IndependentFrame::State
    {
        GraphicsDevice &Graphics;
        std::unique_ptr<GpuTexture> Output;
        std::unique_ptr<GpuDepthSurface> Depth;
        ComPtr<ID3D11VertexShader> VS;
        ComPtr<ID3D11PixelShader> PS;
        ComPtr<ID3D11InputLayout> Layout;
        ComPtr<ID3D11DepthStencilState> DepthTest;
        ComPtr<ID3D11RasterizerState> Raster;
        ComPtr<ID3D11Buffer> Params;
        std::vector<Item> Items;

        State(GraphicsDevice &g, NativeCharacterScene &scene) : Graphics(g)
        {
            auto dev = g.Device();
            static auto vs = Compile("VS", "vs_5_0"), ps = Compile("PS", "ps_5_0");
            CheckHResult(dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &VS),
                         "独立顶点着色器");
            CheckHResult(dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &PS),
                         "独立像素着色器");
            D3D11_INPUT_ELEMENT_DESC input[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0}};
            CheckHResult(dev->CreateInputLayout(input, 3, vs->GetBufferPointer(), vs->GetBufferSize(), &Layout),
                         "独立网格布局");
            D3D11_DEPTH_STENCIL_DESC depth{};
            depth.DepthEnable = TRUE;
            depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
            depth.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
            CheckHResult(dev->CreateDepthStencilState(&depth, &DepthTest), "独立深度测试");
            D3D11_RASTERIZER_DESC raster{};
            raster.FillMode = D3D11_FILL_SOLID;
            raster.CullMode = D3D11_CULL_NONE;
            raster.DepthClipEnable = TRUE;
            CheckHResult(dev->CreateRasterizerState(&raster, &Raster), "独立光栅化");
            Params = g.CreateBuffer(sizeof(Constants), D3D11_BIND_CONSTANT_BUFFER);
            for (auto &r : scene.Renderers)
            {
                auto &m = *r->Mesh;
                if (!r->Diffuse || m.IndexBytes.empty())
                    continue;
                Item item;
                item.Renderer = r;
                item.Texture = std::make_unique<GpuTexture>(g, *r->Diffuse);
                item.Data.resize(m.VertexCount);
                for (int i = 0; i < m.VertexCount; i++)
                    item.Data[i].UV = {m.Read(4, i, 0), m.Read(4, i, 1)};
                item.Vertices = g.CreateBuffer(UINT(sizeof(Vertex) * m.VertexCount), D3D11_BIND_VERTEX_BUFFER);
                item.Indices = g.CreateBuffer(UINT(m.IndexBytes.size()), D3D11_BIND_INDEX_BUFFER, m.IndexBytes.data());
                Items.push_back(std::move(item));
            }
        }
    };

    IndependentFrame::IndependentFrame(GraphicsDevice &g, NativeCharacterScene &scene, NativeFrameOptions options)
        : state_(std::make_unique<State>(g, scene)), Options(options)
    {
    }

    IndependentFrame::~IndependentFrame() = default;

    const GpuTexture &IndependentFrame::LastFrame() const
    {
        if (!state_->Output)
            throw std::logic_error("尚未绘制独立角色");
        return *state_->Output;
    }

    const GpuTexture &IndependentFrame::Draw(NativeRenderCamera camera, int width, int height)
    {
        auto &s = *state_;
        auto &g = s.Graphics;
        g.VerifyThread();
        if (width < 1 || height < 1 || width > 8192 || height > 8192)
            throw std::invalid_argument("无效预览尺寸");
        if (!s.Output || s.Output->Width() != width || s.Output->Height() != height)
        {
            auto output = std::make_unique<GpuTexture>(g, width, height, true, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, false);
            s.Depth = std::make_unique<GpuDepthSurface>(g, width, height, false);
            s.Output = std::move(output);
        }
        auto ctx = g.Context();
        auto bg = Options.Background.value_or(Vector4{.16f, .19f, .23f, 1});
        ctx->ClearRenderTargetView(s.Output->Target.Get(), &bg.x);
        ctx->ClearDepthStencilView(s.Depth->Depth.Get(), D3D11_CLEAR_DEPTH, 0, 0);
        ctx->OMSetRenderTargets(1, s.Output->Target.GetAddressOf(), s.Depth->Depth.Get());
        ctx->OMSetDepthStencilState(s.DepthTest.Get(), 0);
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx->RSSetState(s.Raster.Get());
        D3D11_VIEWPORT vp{0, 0, float(width), float(height), 0, 1};
        ctx->RSSetViewports(1, &vp);
        ctx->IASetInputLayout(s.Layout.Get());
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(s.VS.Get(), nullptr, 0);
        ctx->PSSetShader(s.PS.Get(), nullptr, 0);
        ctx->VSSetConstantBuffers(0, 1, s.Params.GetAddressOf());
        ctx->PSSetConstantBuffers(0, 1, s.Params.GetAddressOf());
        Constants params{MultiplyMatrix(camera.View(), camera.Projection(float(width) / height)),
                         {camera.Position.x, camera.Position.y, camera.Position.z, 1},
                         {},
                         {Options.KeyLightMultiplier, 0, 0, 0}};
        for (auto &item : s.Items)
        {
            auto &r = *item.Renderer;
            if (!r.Visible())
                continue;
            auto data = r.Deform();
            auto world = r.Node->WorldMatrix();
            for (size_t i = 0; i < item.Data.size(); i++)
            {
                item.Data[i].Position = TransformPoint(data.Positions.at(i), world);
                item.Data[i].Normal = TransformVector(data.Normals.at(i), world);
            }
            params.Tint = r.Materials.front()->Colors.at("_Color");
            params.Settings.y = r.Role == "hair" ? 1.f : (r.Node->Name == "low-poly" ? 2.f : 0.f);
            ctx->UpdateSubresource(s.Params.Get(), 0, nullptr, &params, 0, 0);
            ctx->UpdateSubresource(item.Vertices.Get(), 0, nullptr, item.Data.data(), 0, 0);
            UINT stride = sizeof(Vertex), offset = 0;
            ctx->IASetVertexBuffers(0, 1, item.Vertices.GetAddressOf(), &stride, &offset);
            ctx->IASetIndexBuffer(item.Indices.Get(),
                                  r.Mesh->IndexSize == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
            ctx->PSSetShaderResources(0, 1, item.Texture->View.GetAddressOf());
            ctx->PSSetSamplers(0, 1, item.Texture->Sampler.GetAddressOf());
            for (auto &sub : r.Mesh->Submeshes)
                if (sub.Topology == 0)
                    ctx->DrawIndexed(sub.IndexCount, sub.FirstIndex, sub.BaseVertex);
        }
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        return *s.Output;
    }
}
