#include "Pipeline/IndependentFrame.h"
#include "Pipeline/IndependentLighting.h"
#include "Materials/IndependentMaterial.h"
#include "Character/IndependentEnvelope.h"
#include "Geometry/StrandOcclusion.h"
#include "Geometry/TransparentTriangles.h"
#include "IndependentBytecode.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace hs2
{
    namespace
    {
        struct Vertex
        {
            Vector3 Position, Normal;
            Vector2 UV;
            float Weights[4]{};
            uint32_t Indices[4]{};
            // 服饰的垂片权重、独立刘海的透光系数或原发片的局部遮蔽量。
            float Drape = 0;
            int16_t Tangent[4]{};
        };
        static_assert(offsetof(Vertex, Tangent) == 68);

        using Constants = independent::MaterialConstants;

        struct Item : independent::MaterialState
        {
            std::shared_ptr<NativeSceneRenderer> Renderer;
            std::shared_ptr<GpuTexture> Texture, Normal, Surface, Finish, Reflection, Refraction, GlowMask, GlowRamp;
            std::shared_ptr<GpuTexture> StrandDetail, StrandOcclusion, ClothDetail[2], ClothMask;
            Vector4 BindMin{}, BindMax{};
            bool ShadeStrands = false, CastStrands = false;
            ComPtr<ID3D11Buffer> Vertices, Indices, Ordered;
            std::vector<Vector4> LastDepthAxes;
            bool OrderTriangles = false;
            std::vector<Vertex> Data;
            std::vector<std::pair<int, float>> Eyelids;
            std::vector<float> Weights;
            bool Skinned = false;
            bool Headwear = false, HeadOrnament = false;
            int Queue = 0;
            // 各骨骼对网格质心的线性贡献。保存骨骼局部坐标后，相机和动画变化时只需更新这些点。
            struct Center
            {
                Vector3 Position{};
                float Weight = 0;
                size_t Bone = 0;
            };
            std::vector<Center> Centers;

            float ViewDepth(const Matrix4x4 &view) const
            {
                float depth = 0;
                for (const auto &c : Centers)
                {
                    const auto &node = Skinned ? Renderer->Bones[c.Bone] : Renderer->Node;
                    depth += c.Weight * TransformPoint(node->TransformPoint(c.Position), view).z;
                }
                return std::isfinite(depth) ? depth : 0;
            }

            ID3D11Buffer *TransparentIndices(GraphicsDevice &graphics, independent::TransparentTriangles &scratch,
                                             const Matrix4x4 &view, std::span<const Matrix4x4> matrices)
            {
                if (!OrderTriangles)
                    return Indices.Get();
                std::array<Vector4, 128> axes{};
                bool changed = LastDepthAxes.size() != Centers.size();
                size_t key = 0;
                float origin = 0;
                for (auto &center : Centers)
                {
                    auto m = MultiplyMatrix(matrices[center.Bone], view);
                    if (!key)
                        origin = m._43;
                    auto &axis = axes[center.Bone];
                    axis = {m._13, m._23, m._33, m._43 - origin};
                    if (!changed)
                    {
                        auto last = LastDepthAxes[key];
                        changed = std::abs(last.x - axis.x) + std::abs(last.y - axis.y) +
                                      std::abs(last.z - axis.z) > .006f ||
                                  std::abs(last.w - axis.w) > .003f;
                    }
                    ++key;
                }
                if (changed)
                {
                    scratch.Depth.resize(Data.size());
                    for (size_t i = 0; i < Data.size(); ++i)
                    {
                        const auto &v = Data[i];
                        auto p = v.Position;
                        float z = 0;
                        for (int k = 0; k < (Skinned ? 4 : 1); ++k)
                            if (float w = v.Weights[k]; w > 0)
                            {
                                const auto &t = axes[v.Indices[k]];
                                z += w * (p.x * t.x + p.y * t.y + p.z * t.z + t.w);
                            }
                        scratch.Depth[i] = z;
                    }
                    if (!scratch.Order(*Renderer->Mesh))
                    {
                        OrderTriangles = false;
                        return Indices.Get();
                    }
                    if (!Ordered)
                        Ordered = graphics.CreateBuffer(UINT(scratch.Bytes.size()), D3D11_BIND_INDEX_BUFFER,
                                                        scratch.Bytes.data());
                    else
                        graphics.Context()->UpdateSubresource(Ordered.Get(), 0, nullptr, scratch.Bytes.data(), 0, 0);
                    LastDepthAxes.clear();
                    for (auto &center : Centers)
                        LastDepthAxes.push_back(axes[center.Bone]);
                }
                return Ordered ? Ordered.Get() : Indices.Get();
            }

            void UpdateShapes(GraphicsDevice &graphics)
            {
                LastDepthAxes.clear();
                auto &r = *Renderer;
                auto data = DeformMesh(*r.Mesh, r.BlendWeights);
                for (size_t i = 0; i < Data.size(); ++i)
                {
                    Data[i].Position = data.Positions.at(i);
                    Data[i].Normal = data.Normals.at(i);
                    if (Normal && r.Part && r.Part->Prefab.Bundle != "builtin" &&
                        (r.Role == "clothes" || r.Role == "accessory"))
                    {
                        auto tangent = data.Tangents.at(i);
                        auto packed = [](float value)
                        {
                            return int16_t(std::clamp(value, -1.f, 1.f) * 32767.f);
                        };
                        auto &t = Data[i].Tangent;
                        t[0] = packed(tangent.x);
                        t[1] = packed(tangent.y);
                        t[2] = packed(tangent.z);
                        t[3] = packed(tangent.w);
                    }
                }
                // 睑缘向下滑动时，眉弓下方收起的皮肤会展开。使用连续且沿 U 单调的映射，
                // 保证不同拓扑密度的顶点不会翻转眼妆。始终从初始坐标求值，避免反复定位产生漂移。
                if (r.Role == "head")
                    for (size_t k = 0; k < r.Mesh->BlendShapes.size() && k < r.BlendWeights.size(); ++k)
                    {
                        if (r.Mesh->BlendShapes[k].Name != "Blink")
                            continue;
                        float blink = std::clamp(r.BlendWeights[k] * .01f, 0.f, 1.f);
                        for (const auto &[vertex, offset] : Eyelids)
                            Data[vertex].UV.x = r.Mesh->Read(4, vertex, 0) - blink * offset;
                    }
                if (ShadeStrands)
                {
                    auto shade = independent::StrandOcclusion(*r.Mesh, data.Positions);
                    for (size_t i = 0; i < shade.size(); ++i)
                        Data[i].Drape = shade[i];
                }
                graphics.Context()->UpdateSubresource(Vertices.Get(), 0, nullptr, Data.data(), 0, 0);
                if (Translucent && !Glow)
                {
                    std::array<Center, 128> weighted{};
                    for (const auto &v : Data)
                        for (int j = 0; j < (Skinned ? 4 : 1); ++j)
                            if (float w = v.Weights[j]; w > 0)
                            {
                                auto &c = weighted[v.Indices[j]];
                                c.Position.x += v.Position.x * w;
                                c.Position.y += v.Position.y * w;
                                c.Position.z += v.Position.z * w;
                                c.Weight += w;
                            }
                    Centers.clear();
                    for (size_t i = 0; i < (Skinned ? r.Bones.size() : 1); ++i)
                    {
                        auto &c = weighted[i];
                        if (c.Weight <= 0)
                            continue;
                        c.Bone = i;
                        c.Position = {c.Position.x / c.Weight, c.Position.y / c.Weight, c.Position.z / c.Weight};
                        if (Skinned)
                            c.Position = TransformPoint(c.Position, r.Mesh->BindPoses[i]);
                        c.Weight /= float(Data.size());
                        Centers.push_back(c);
                    }
                }
                Weights = r.BlendWeights;
            }
        };
    }

    struct IndependentFrame::State : IndependentPrograms
    {
        GraphicsDevice &Graphics;
        std::unique_ptr<GpuTexture> Output, HighResolution, Lens;
        bool LensApplied = false;
        struct BloomLevel
        {
            std::unique_ptr<GpuTexture> Light, Temporary;
        };
        std::array<BloomLevel, 3> Highlights;
        bool Hardware = false;
        std::unique_ptr<GpuDepthSurface> Depth;
        ComPtr<ID3D11Texture2D> Multisampled;
        ComPtr<ID3D11RenderTargetView> ColorTarget;
        ComPtr<ID3D11DepthStencilView> DepthTarget;
        ComPtr<ID3D11BlendState> Coverage, Modulate, Opacity, Screen, Glow;
        ComPtr<ID3D11ShaderResourceView> DepthView;
        UINT Samples = 1;
        ComPtr<ID3D11DepthStencilView> ShadowDepth, HeadwearDepth, SkylightDepth;
        ComPtr<ID3D11ShaderResourceView> ShadowView, HeadwearView, SkylightView;
        ComPtr<ID3D11SamplerState> ShadowSampler;
        static constexpr UINT FiberSize = 896;
        ComPtr<ID3D11DepthStencilView> FiberDepth, OrnamentDepth;
        ComPtr<ID3D11ShaderResourceView> FiberView, OrnamentView;
        std::unique_ptr<GpuTexture> FiberDensity, FiberAbsorption;
        ComPtr<ID3D11BlendState> Accumulate;
        ComPtr<ID3D11InputLayout> Layout;
        ComPtr<ID3D11DepthStencilState> DepthTest, ReadOnlyDepth;
        ComPtr<ID3D11RasterizerState> Raster;
        ComPtr<ID3D11Buffer> Params, Skin;
        std::vector<Item> Items;
        struct Layer
        {
            size_t Index;
            float Depth;
        };
        std::vector<Layer> Layers;
        independent::TransparentTriangles Transparent;
        const NativeSceneNode *Head = nullptr;

        void Resize(int width, int height)
        {
            constexpr auto colorFormat = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
            auto dev = Graphics.Device();
            auto output = std::make_unique<GpuTexture>(Graphics, width, height, true, colorFormat, false);
            ColorTarget.Reset();
            DepthTarget.Reset();
            DepthView.Reset();
            Multisampled.Reset();
            Depth.reset();
            HighResolution.reset();
            Lens.reset();
            LensApplied = false;
            Highlights = {};
            Samples = 1;
            // 小视口中的发丝和网纱会小于一个像素。限制像素预算，4K 和软件渲染不叠加超采样。
            if (Hardware && int64_t(width) * height <= 1048576 && width <= 4096 && height <= 4096)
            {
                try
                {
                    HighResolution =
                        std::make_unique<GpuTexture>(Graphics, width * 2, height * 2, true, colorFormat, false);
                    width *= 2;
                    height *= 2;
                }
                catch (const std::runtime_error &)
                {
                    if (FAILED(dev->GetDeviceRemovedReason()))
                        throw;
                }
            }
            // 有些显卡只对部分格式提供多重采样。尺寸过大或显存不足时可继续用单采样显示。
            UINT support = 0;
            if (SUCCEEDED(dev->CheckFormatSupport(colorFormat, &support)) &&
                (support & D3D11_FORMAT_SUPPORT_MULTISAMPLE_RESOLVE))
                for (UINT count : {4u, 2u})
                {
                    UINT color = 0, depth = 0;
                    if (int64_t(width) * height * count > 33554432 ||
                        FAILED(dev->CheckMultisampleQualityLevels(colorFormat, count, &color)) || !color ||
                        FAILED(dev->CheckMultisampleQualityLevels(DXGI_FORMAT_D32_FLOAT, count, &depth)) || !depth)
                        continue;
                    D3D11_TEXTURE2D_DESC desc{};
                    desc.Width = UINT(width);
                    desc.Height = UINT(height);
                    desc.MipLevels = desc.ArraySize = 1;
                    desc.Format = colorFormat;
                    desc.SampleDesc.Count = count;
                    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
                    ComPtr<ID3D11Texture2D> surface, zbuffer;
                    ComPtr<ID3D11RenderTargetView> target;
                    ComPtr<ID3D11DepthStencilView> z;
                    if (FAILED(dev->CreateTexture2D(&desc, nullptr, &surface)) ||
                        FAILED(dev->CreateRenderTargetView(surface.Get(), nullptr, &target)))
                        continue;
                    desc.Format = DXGI_FORMAT_R32_TYPELESS;
                    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
                    D3D11_DEPTH_STENCIL_VIEW_DESC dsv{};
                    dsv.Format = DXGI_FORMAT_D32_FLOAT;
                    dsv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
                    D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
                    srv.Format = DXGI_FORMAT_R32_FLOAT;
                    srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
                    if (FAILED(dev->CreateTexture2D(&desc, nullptr, &zbuffer)) ||
                        FAILED(dev->CreateDepthStencilView(zbuffer.Get(), &dsv, &z)) ||
                        FAILED(dev->CreateShaderResourceView(zbuffer.Get(), &srv, &DepthView)))
                        continue;
                    Multisampled = std::move(surface);
                    ColorTarget = std::move(target);
                    DepthTarget = std::move(z);
                    Samples = count;
                    break;
                }
            if (Samples == 1)
            {
                Depth = std::make_unique<GpuDepthSurface>(Graphics, width, height, false);
                ColorTarget = HighResolution ? HighResolution->Target : output->Target;
                DepthTarget = Depth->Depth;
                DepthView = Depth->View;
            }
            Output = std::move(output);
        }

        void Bloom(Constants &params)
        {
            if (!Hardware)
                return;
            const int w = Output->Width(), h = Output->Height();
            if (!Highlights.front().Light)
            {
                try
                {
                    int x = w, y = h;
                    for (auto &level : Highlights)
                    {
                        x = (x + 3) / 4;
                        y = (y + 3) / 4;
                        for (auto *buffer : {&level.Light, &level.Temporary})
                            *buffer = std::make_unique<GpuTexture>(Graphics, x, y, true,
                                                                   DXGI_FORMAT_R16G16B16A16_FLOAT, false);
                    }
                }
                catch (std::runtime_error const &)
                {
                    if (FAILED(Graphics.Device()->GetDeviceRemovedReason()))
                        throw;
                    Highlights = {};
                    return;
                }
            }
            auto ctx = Graphics.Context();
            auto pass = [&](GpuTexture &source, GpuTexture &dest, ID3D11PixelShader *pixelShader, Vector4 settings)
            {
                D3D11_VIEWPORT vp{0, 0, float(dest.Width()), float(dest.Height()), 0, 1};
                ctx->RSSetViewports(1, &vp);
                params.Surface = settings;
                ctx->UpdateSubresource(Params.Get(), 0, nullptr, &params, 0, 0);
                ctx->OMSetRenderTargets(1, dest.Target.GetAddressOf(), nullptr);
                ctx->PSSetShader(pixelShader, nullptr, 0);
                ctx->PSSetSamplers(0, 1, source.Sampler.GetAddressOf());
                ctx->PSSetShaderResources(0, 1, source.View.GetAddressOf());
                ctx->Draw(3, 0);
                ID3D11ShaderResourceView *none = nullptr;
                ctx->PSSetShaderResources(0, 1, &none);
                ctx->OMSetRenderTargets(0, nullptr, nullptr);
            };
            // 光晕由当前画面的亮部产生。逐级低通后缩小，远处的散射不重复提取已合成的高光。
            const float radius = 1.100979f * std::clamp(h / 720.f, .55f, 2.2f);
            // 近场保留窄高光，远场使用更大的采样半径。水平和垂直方向始终使用同一级半径。
            constexpr float spread[]{.59f * .904f, 1.011f, 1.13f * .983f};
            // 较远的层级复用上一层的模糊结果。只在水平滤波时乘一次，避免覆盖前一层的能量。
            constexpr float transmission[]{.922f, 1.069f, 1.028f};
            constexpr float energy[]{0.12206350f, 0.03186021f, 0.02368331f};
            auto *source = Output.get();
            for (size_t i = 0; i < Highlights.size(); ++i)
            {
                auto &level = Highlights[i];
                float dx = radius * spread[i] / level.Light->Width();
                float dy = radius * spread[i] / level.Light->Height();
                if (i == 0)
                    pass(*source, *level.Light, BrightPS.Get(), {1.f / w, 1.f / h, 1, 0});
                else
                    pass(*source, *level.Light, BrightPS.Get(), {1.f / source->Width(), 1.f / source->Height(), 1, 1});
                pass(*level.Light, *level.Temporary, SoftPS.Get(), {dx, 0, transmission[i], 0});
                pass(*level.Temporary, *level.Light, SoftPS.Get(), {0, dy, 1, 0});
                source = level.Light.get();
                ctx->OMSetBlendState(Screen.Get(), nullptr, 0xffffffff);
                pass(*source, *Output, SoftPS.Get(), {0, 0, energy[i], float(i + 1)});
                ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
            }
            if (LensPS && !Lens)
            {
                try
                {
                    Lens = std::make_unique<GpuTexture>(Graphics, w, h, true, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, false);
                }
                catch (const std::runtime_error &)
                {
                    if (FAILED(Graphics.Device()->GetDeviceRemovedReason()))
                        throw;
                    return;
                }
            }
            if (LensPS)
            {
                pass(*Output, *Lens, LensPS.Get(), {1.f / w, 1.f / h, float(w), float(h)});
                LensApplied = true;
            }
        }

        // 全身阴影和小范围的头饰投影共用深度格式和反向 Z 比较。
        void ShadowMap(UINT size, ComPtr<ID3D11DepthStencilView> &depthView,
                       ComPtr<ID3D11ShaderResourceView> &resource)
        {
            auto dev = Graphics.Device();
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = desc.Height = size;
            desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
            desc.Format = DXGI_FORMAT_R32_TYPELESS;
            desc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
            ComPtr<ID3D11Texture2D> shadow;
            CheckHResult(dev->CreateTexture2D(&desc, nullptr, &shadow), "独立阴影贴图");
            D3D11_DEPTH_STENCIL_VIEW_DESC depth{};
            depth.Format = DXGI_FORMAT_D32_FLOAT;
            depth.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
            CheckHResult(dev->CreateDepthStencilView(shadow.Get(), &depth, &depthView), "独立阴影深度");
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = DXGI_FORMAT_R32_FLOAT;
            view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            view.Texture2D.MipLevels = 1;
            CheckHResult(dev->CreateShaderResourceView(shadow.Get(), &view, &resource), "独立阴影视图");
        }

        // 发片覆盖率先投影到头部附近的第一层，再沿光线累加四段光学厚度。
        // 设备不支持浮点混合或显存紧张时保留原深度阴影，软件设备不创建额外目标。
        void FiberLighting()
        {
            if (!Head || !Hardware ||
                std::none_of(Items.begin(), Items.end(), [](const Item &i) { return i.CastStrands; }))
                return;
            auto dev = Graphics.Device();
            constexpr auto format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            UINT features{};
            constexpr UINT mask = D3D11_FORMAT_SUPPORT_RENDER_TARGET | D3D11_FORMAT_SUPPORT_BLENDABLE |
                                  D3D11_FORMAT_SUPPORT_SHADER_LOAD;
            if (FAILED(dev->CheckFormatSupport(format, &features)) || (features & mask) != mask)
                return;
            try
            {
                ShadowMap(FiberSize, FiberDepth, FiberView);
                if (std::any_of(Items.begin(), Items.end(), [](const Item &i) { return i.HeadOrnament; }))
                    ShadowMap(FiberSize, OrnamentDepth, OrnamentView);
                FiberDensity = std::make_unique<GpuTexture>(Graphics, FiberSize, FiberSize, true, format, false);
                if (std::any_of(Items.begin(), Items.end(),
                                [](const Item &i) { return i.CastStrands && i.HairCoverage > 0; }))
                    FiberAbsorption = std::make_unique<GpuTexture>(Graphics, FiberSize, FiberSize, true, format, false);
                CheckHResult(dev->CreatePixelShader(IndependentFiberFrontPS, IndependentFiberFrontPSSize, nullptr,
                                                    &FiberFrontPS), "发丝首层投影");
                CheckHResult(dev->CreatePixelShader(IndependentFiberDensityPS, IndependentFiberDensityPSSize, nullptr,
                                                    &FiberDensityPS), "发丝光学厚度");
                D3D11_BLEND_DESC desc{};
                auto &sum = desc.RenderTarget[0];
                sum.BlendEnable = TRUE;
                sum.SrcBlend = sum.DestBlend = sum.SrcBlendAlpha = sum.DestBlendAlpha = D3D11_BLEND_ONE;
                sum.BlendOp = sum.BlendOpAlpha = D3D11_BLEND_OP_ADD;
                sum.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
                CheckHResult(dev->CreateBlendState(&desc, &Accumulate), "发丝透光混合");
            }
            catch (const std::runtime_error &)
            {
                if (FAILED(dev->GetDeviceRemovedReason()))
                    throw;
                FiberDepth.Reset();
                FiberView.Reset();
                OrnamentDepth.Reset();
                OrnamentView.Reset();
                FiberDensity.reset();
                FiberAbsorption.reset();
                FiberFrontPS.Reset();
                FiberDensityPS.Reset();
                Accumulate.Reset();
            }
        }

        void Lighting()
        {
            auto dev = Graphics.Device();
            ComPtr<IDXGIDevice> dxgi;
            ComPtr<IDXGIAdapter> adapter;
            ComPtr<IDXGIAdapter1> details;
            DXGI_ADAPTER_DESC1 info{};
            Hardware = SUCCEEDED(dev->QueryInterface(IID_PPV_ARGS(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
                       SUCCEEDED(adapter.As(&details)) && SUCCEEDED(details->GetDesc1(&info)) &&
                       !(info.Flags & DXGI_ADAPTER_FLAG_SOFTWARE);
            CheckHResult(
                dev->CreatePixelShader(IndependentBrightPS, IndependentBrightPSSize, nullptr, &BrightPS),
                "独立预览亮部提取");
            CheckHResult(dev->CreatePixelShader(IndependentSoftPS, IndependentSoftPSSize, nullptr, &SoftPS),
                         "独立预览柔光");
            CheckHResult(dev->CreatePixelShader(IndependentLensPS, IndependentLensPSSize, nullptr, &LensPS),
                         "独立预览局部色调");
            CheckHResult(
                dev->CreatePixelShader(IndependentReducePS, IndependentReducePSSize, nullptr, &ReducePS),
                "独立预览缩小着色器");
            CheckHResult(
                dev->CreatePixelShader(IndependentContactPS, IndependentContactPSSize, nullptr, &ContactPS),
                "独立环境遮蔽着色器");
            D3D11_BLEND_DESC ao{};
            auto &blend = ao.RenderTarget[0];
            blend.BlendEnable = TRUE;
            blend.SrcBlend = blend.SrcBlendAlpha = D3D11_BLEND_ZERO;
            blend.DestBlend = D3D11_BLEND_SRC_COLOR;
            blend.DestBlendAlpha = D3D11_BLEND_ONE;
            blend.BlendOp = blend.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            blend.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            CheckHResult(dev->CreateBlendState(&ao, &Modulate), "独立环境遮蔽混合");
            CheckHResult(
                dev->CreatePixelShader(IndependentDepthPS, IndependentDepthPSSize, nullptr, &DepthPS),
                "独立阴影着色器");
            CheckHResult(dev->CreateVertexShader(IndependentBackVS, IndependentBackVSSize, nullptr, &BackVS),
                         "独立背景顶点着色器");
            CheckHResult(dev->CreatePixelShader(IndependentBackPS, IndependentBackPSSize, nullptr, &BackPS),
                         "独立背景像素着色器");
            ShadowMap(2048, ShadowDepth, ShadowView);
            if (Head && Hardware)
                ShadowMap(768, SkylightDepth, SkylightView);
            D3D11_SAMPLER_DESC sampler{};
            sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
            sampler.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
            sampler.ComparisonFunc = D3D11_COMPARISON_GREATER_EQUAL;
            sampler.MaxLOD = D3D11_FLOAT32_MAX;
            CheckHResult(dev->CreateSamplerState(&sampler, &ShadowSampler), "独立阴影采样");
        }

        void CameraLights(const NativeRenderCamera &camera, Constants &p) const
        {
            using namespace DirectX;
            auto lights = independent::StudioLights(camera);
            p.KeyDirection = lights.Key;
            p.BackDirection = lights.Back;
            auto key = XMLoadFloat4(&p.KeyDirection);
            auto world = camera.World();
            auto frame = XMLoadFloat4x4(&world);
            float y = Head ? Head->Position().y : 15.f;
            float extent = std::max(17.f, y + 3);
            auto center = XMVectorSet(0, .52f * y, 0, 1);
            auto light = XMVectorAdd(center, XMVectorScale(key, 26));
            XMStoreFloat4x4(&p.LightVP, XMMatrixLookAtRH(light, center, frame.r[1]) *
                                           XMMatrixOrthographicRH(extent, extent, 52, 1));
            p.VP = p.LightVP;
        }

        State(GraphicsDevice &g, NativeCharacterScene &scene) : Graphics(g)
        {
            if (auto it = scene.Bones.find("cf_J_Head"); it != scene.Bones.end())
                Head = it->second;
            auto dev = g.Device();
            CheckHResult(dev->CreateVertexShader(IndependentVS, IndependentVSSize, nullptr, &VS),
                         "独立顶点着色器");
            CheckHResult(dev->CreatePixelShader(IndependentPS, IndependentPSSize, nullptr, &PS),
                         "独立像素着色器");
            D3D11_INPUT_ELEMENT_DESC input[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"BLENDINDICES", 0, DXGI_FORMAT_R32G32B32A32_UINT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 0, 64, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TANGENT", 0, DXGI_FORMAT_R16G16B16A16_SNORM, 0, 68, D3D11_INPUT_PER_VERTEX_DATA, 0}};
            CheckHResult(dev->CreateInputLayout(input, UINT(std::size(input)), IndependentVS, IndependentVSSize, &Layout),
                         "独立网格布局");
            D3D11_DEPTH_STENCIL_DESC depth{};
            depth.DepthEnable = TRUE;
            depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
            depth.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
            CheckHResult(dev->CreateDepthStencilState(&depth, &DepthTest), "独立深度测试");
            depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
            CheckHResult(dev->CreateDepthStencilState(&depth, &ReadOnlyDepth), "独立半透明深度测试");
            D3D11_RASTERIZER_DESC raster{};
            raster.FillMode = D3D11_FILL_SOLID;
            raster.CullMode = D3D11_CULL_NONE;
            raster.DepthClipEnable = TRUE;
            raster.MultisampleEnable = TRUE;
            CheckHResult(dev->CreateRasterizerState(&raster, &Raster), "独立光栅化");
            D3D11_BLEND_DESC coverage{};
            coverage.AlphaToCoverageEnable = TRUE;
            coverage.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            CheckHResult(dev->CreateBlendState(&coverage, &Coverage), "独立预览透明边缘");
            D3D11_BLEND_DESC opacity{};
            auto &over = opacity.RenderTarget[0];
            over.BlendEnable = TRUE;
            over.BlendOp = over.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            over.SrcBlend = D3D11_BLEND_SRC_ALPHA;
            over.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
            over.SrcBlendAlpha = D3D11_BLEND_ONE;
            over.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
            over.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            CheckHResult(dev->CreateBlendState(&opacity, &Opacity), "独立发丝与织物混合");
            over.DestBlend = D3D11_BLEND_ONE;
            over.SrcBlendAlpha = D3D11_BLEND_ZERO;
            over.DestBlendAlpha = D3D11_BLEND_ONE;
            CheckHResult(dev->CreateBlendState(&opacity, &Glow), "独立服饰发光层");
            over.SrcBlend = D3D11_BLEND_ONE;
            over.DestBlend = D3D11_BLEND_INV_SRC_COLOR;
            CheckHResult(dev->CreateBlendState(&opacity, &Screen), "独立预览光晕混合");
            Params = g.CreateBuffer(sizeof(Constants), D3D11_BIND_CONSTANT_BUFFER);
            Skin = g.CreateBuffer(128 * sizeof(Matrix4x4), D3D11_BIND_CONSTANT_BUFFER);
            Lighting();
            std::array<std::unordered_map<const GpuTextureData *, std::shared_ptr<GpuTexture>>, 3> cache;
            auto upload = [&](const std::shared_ptr<const GpuTextureData> &image,
                              bool optional = false, bool linear = false) -> std::shared_ptr<GpuTexture>
            {
                if (!image)
                    return {};
                auto &textures = cache[optional ? 2 : linear ? 1 : 0];
                if (auto it = textures.find(image.get()); it != textures.end())
                    return it->second;
                auto &tex = textures[image.get()];
                if (!optional && image->Format == 4 && image->Width > 1 && image->Height > 1 &&
                    image->Bytes.size() >= size_t(image->Width) * image->Height * 4)
                {
                    tex = std::make_shared<GpuTexture>(g, image->Width, image->Height, false,
                                                       linear ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
                                                       true, D3D11_FILTER_ANISOTROPIC, 4);
                    g.Context()->UpdateSubresource(tex->Texture.Get(), 0, nullptr, image->Bytes.data(),
                                                   image->Width * 4, 0);
                    tex->GenerateMips(g);
                }
                else
                {
                    try
                    {
                        tex = std::make_shared<GpuTexture>(g, *image);
                    }
                    catch (const std::exception &)
                    {
                        if (!optional || FAILED(dev->GetDeviceRemovedReason()))
                            throw;
                    }
                }
                return tex;
            };
            for (auto &r : scene.Renderers)
            {
                auto &m = *r->Mesh;
                if (!r->Diffuse || m.IndexBytes.empty())
                    continue;
                Item item;
                item.Renderer = r;
                if (auto &layer = r->GlowLayer)
                {
                    item.Texture = upload(layer->Color);
                    item.GlowMask = upload(layer->Mask, false, !layer->Ramp);
                    item.GlowRamp = upload(layer->Ramp);
                }
                else
                    item.Texture = upload(r->Diffuse);
                item.Normal = upload(r->NormalMap, true);
                item.StrandDetail = upload(r->StrandDetail, true);
                item.StrandOcclusion = upload(r->StrandOcclusion, true);
                if (const auto &cloth = r->ClothDetail)
                {
                    for (size_t layer = 0; layer < 2; ++layer)
                        item.ClothDetail[layer] = upload(cloth->Layers[layer].Map, true);
                    item.ClothMask = upload(cloth->Mask, true);
                }
                bool decal = r->Role == "head" && r->SurfaceMap && r->SurfaceMap->Name == "face_decal";
                item.Surface = upload(r->SurfaceMap, !decal, decal);
                item.Finish = upload(r->FinishMap, !independent::IsCornea(*r));
                item.Reflection = upload(r->ReflectionCube, true);
                item.Refraction = upload(r->RefractionCube, true);
                if (r->EmissiveMap && !r->GlowLayer && !r->Materials.empty() &&
                    !r->Materials.front()->Floats.contains("IndependentGlow"))
                    item.GlowMask = upload(r->EmissiveMap, true);
                static_cast<independent::MaterialState &>(item) = independent::ResolveMaterial(
                    *r, {bool(item.Normal), bool(item.Surface), bool(item.Finish), bool(item.Reflection),
                         bool(item.Refraction), bool(item.GlowMask)}, Head != nullptr);
                item.Skinned = r->Source.Skinned && !m.BindPoses.empty();
                if (item.Skinned && (m.BindPoses.size() > 128 || r->Bones.size() != m.BindPoses.size()))
                    throw std::runtime_error("独立模型骨骼数量不符");
                // 悬垂和半透明臂饰的遮光系数在绑定空间求值，不随相机或动画帧改变。
                bool pendant = r->Role == "clothes" && item.Surface && r->Slot == 4;
                std::array<bool, 128> hanging{};
                if (pendant && item.Skinned)
                    for (size_t j = 0; j < r->Bones.size(); ++j)
                        hanging[j] = r->Bones[j] && r->Bones[j]->Name.starts_with("N_Sleeve_");
                const bool filtered = item.StrandHighlight > 0 && item.StrandResponse.x > 0 &&
                                      item.StrandResponse.y < .5f && item.StrandMap.w == 0 && item.StrandMap.y >= 0;
                item.ShadeStrands = (filtered || item.StrandRidges || item.HairBayer.x > 0 ||
                                     (r->Role == "hair" && item.StrandMap.y > 0)) &&
                                    !item.Ornament && item.Locks == 0 && (m.BlendShapes.empty() || r->Role == "hair");
                item.OrderTriangles = item.Translucent && !item.Glow && r->Role != "face" &&
                                      independent::TransparentTriangles::Supported(m);
                // 同一份大骨架也可能用于衣服和头饰，只统计真正有权重的头部关节。
                auto onHead = [&](const NativeSceneNode *node)
                {
                    for (; node; node = node->Parent())
                        if (node == Head)
                            return true;
                    return false;
                };
                bool ornament = Head && (r->Role == "accessory" || item.Ornament) && !r->Brim &&
                                !item.Glow && !item.Translucent &&
                                !r->Materials.front()->Floats.contains("IndependentHair");
                std::array<bool, 128> headBones{};
                if (ornament && item.Skinned)
                    for (size_t j = 0; j < r->Bones.size(); ++j)
                        headBones[j] = onHead(r->Bones[j]);
                double headWeight = 0;
                item.Data.resize(m.VertexCount);
                for (int i = 0; i < m.VertexCount; i++)
                {
                    auto &v = item.Data[i];
                    v.UV = {m.Read(4, i, 0), m.Read(4, i, 1)};
                    if (r->Role == "head")
                    {
                        float along = std::abs(v.UV.y * 1024.f - 529);
                        float u = v.UV.x * 1024.f;
                        if (along > 10 && along < 65 && u > 832 && u < 856)
                        {
                            float arch = std::max(0.f, 1.f - std::abs(along - 36) / 27.f);
                            float unfold = std::clamp((u - 832) / 20, 0.f, 1.f);
                            float edge = std::clamp((856 - u) / 2.8f, 0.f, 1.f);
                            item.Eyelids.emplace_back(i, .0073f * unfold * unfold * edge * std::sqrt(arch));
                        }
                    }
                    if (!item.Skinned)
                        v.Weights[0] = 1;
                    else
                        for (int j = 0; j < 4; ++j)
                        {
                            float w = m.Read(12, i, j), index = m.Read(13, i, j);
                            if (w == 0)
                                continue;
                            if (!std::isfinite(w) || w < 0 || !std::isfinite(index) || index < 0 ||
                                index >= r->Bones.size() || std::floor(index) != index)
                                throw std::runtime_error("独立模型蒙皮索引无效");
                            v.Weights[j] = w;
                            v.Indices[j] = static_cast<uint32_t>(index);
                            if (headBones[v.Indices[j]])
                                headWeight += w;
                            if (hanging[v.Indices[j]])
                                v.Drape += w;
                        }
                    if (item.Locks == 2)
                        v.Drape = m.Read(5, i, 0);
                    else if (v.Drape > 0)
                        v.Drape *= std::clamp((11.f - m.Read(0, i, 1)) * .31f, 0.f, 1.f);
                    else if (item.ArmVeil)
                        v.Drape = -std::clamp((m.Read(0, i, 1) - 11.f) * .51f, 0.f, 1.f);
                }
                item.Vertices = g.CreateBuffer(UINT(sizeof(Vertex) * m.VertexCount), D3D11_BIND_VERTEX_BUFFER);
                item.UpdateShapes(g);
                if (m.BlendShapes.empty() && !item.OrderTriangles)
                    std::vector<Vertex>{}.swap(item.Data);
                item.Indices = g.CreateBuffer(UINT(m.IndexBytes.size()), D3D11_BIND_INDEX_BUFFER, m.IndexBytes.data());
                // 可见性和投影开关在 Draw 中逐帧读取。创建资源时保留暂时关闭阴影的几何。
                item.Headwear = Head && r->Brim && !item.Glow && !item.Translucent;
                item.HeadOrnament = ornament && (item.Skinned ? headWeight > .5 * m.VertexCount : onHead(r->Node));
                item.CastStrands = !item.Ornament && !item.Glow &&
                                   (r->Role == "hair" || r->Materials.front()->Floats.contains("IndependentHair"));
                Items.push_back(std::move(item));
            }
            FiberLighting();
            if (std::any_of(Items.begin(), Items.end(), [](const Item &item) { return item.Headwear; }))
                ShadowMap(512, HeadwearDepth, HeadwearView);
            for (auto &item : Items)
            {
                auto &mats = item.Renderer->Materials;
                int value = mats.empty() ? -1 : mats.front()->Queue;
                item.Queue = value >= 0 ? value : (item.Translucent ? 3000 : 2000);
            }
            std::stable_sort(Items.begin(), Items.end(),
                             [&](auto &a, auto &b)
                             {
                                 return a.Queue < b.Queue;
                             });
            for (size_t i = 0; i < Items.size(); ++i)
                if (Items[i].Translucent && !Items[i].Glow)
                    Layers.push_back({i, 0});
        }

        // 透明通道不写深度。在同一渲染队列内从远到近合成，避免转身后发片遮挡背饰。
        void SortLayers(const Matrix4x4 &view)
        {
            for (auto &layer : Layers)
                layer.Depth = Items[layer.Index].ViewDepth(view);
            std::sort(Layers.begin(), Layers.end(), [&](const Layer &a, const Layer &b)
                      {
                          int qa = Items[a.Index].Queue, qb = Items[b.Index].Queue;
                          if (qa != qb)
                              return qa < qb;
                          if (a.Depth != b.Depth)
                              return a.Depth < b.Depth;
                          return a.Index < b.Index;
                      });
        }
    };

    IndependentFrame::IndependentFrame(GraphicsDevice &g, NativeCharacterScene &scene, NativeFrameOptions options)
        : state_(std::make_unique<State>(g, scene)), Options(options)
    {
    }

    IndependentFrame::~IndependentFrame() = default;

    IndependentPrograms &IndependentFrame::Programs()
    {
        state_->Graphics.VerifyThread();
        return *state_;
    }

    void IndependentFrame::SetSlotEnvelopes(const independent::SlotEnvelopes &bounds)
    {
        state_->Graphics.VerifyThread();
        for (auto &item : state_->Items)
        {
            const auto &r = *item.Renderer;
            const auto box = bounds.Get(r);
            item.BindMin = {box.Low.x, box.Low.y, box.Low.z, float(r.Slot)};
            item.BindMax = {box.High.x, box.High.y, box.High.z, float(box.Valid)};
        }
    }

    const GpuTexture &IndependentFrame::LastFrame() const
    {
        if (!state_->Output)
            throw std::logic_error("尚未绘制独立角色");
        return state_->LensApplied ? *state_->Lens : *state_->Output;
    }

    const GpuTexture &IndependentFrame::Draw(NativeRenderCamera camera, int width, int height)
    {
        return DrawFrame(camera, width, height, false);
    }

    std::map<std::string, size_t> IndependentFrame::MeasureParts(NativeRenderCamera camera, int width, int height)
    {
        auto &s = *state_;
        auto &target = DrawParts(camera, width, height);
        auto pixels = s.Graphics.Readback(target.Texture.Get());
        // 颜色缓冲为 BGRA，抗锯齿与透明混合在线性空间进行。只计入明确属于某一类的像素，
        // 让分界处的混色保持未分类，防止发丝边缘被误认为眼球。
        std::array<size_t, 8> counts{};
        size_t mixed = 0;
        for (size_t i = 0; i < pixels.size(); i += 4)
        {
            int label = 0;
            bool boundary = false;
            for (int j = 0; j < 3; ++j)
            {
                auto value = pixels[i + j];
                if (value >= 230)
                    label |= 1 << j;
                else if (value > 112)
                    boundary = true;
            }
            if (boundary)
                ++mixed;
            else
                ++counts[label];
        }
        return {{"background", counts[0]}, {"head", counts[1]},   {"eyes", counts[2]},
                {"body", counts[3]},       {"hair", counts[4]},   {"clothes", counts[5]},
                {"accessory", counts[6]},  {"makeup", counts[7]}, {"mixed", mixed}};
    }

    const GpuTexture &IndependentFrame::DrawFrame(NativeRenderCamera camera, int width, int height, bool measureParts)
    {
        auto &s = *state_;
        auto &g = s.Graphics;
        g.VerifyThread();
        if (width < 1 || height < 1 || width > 8192 || height > 8192)
            throw std::invalid_argument("无效预览尺寸");
        if (!s.Output || s.Output->Width() != width || s.Output->Height() != height)
            s.Resize(width, height);
        auto &target = s.HighResolution ? *s.HighResolution : *s.Output;
        width = target.Width();
        height = target.Height();
        auto ctx = g.Context();
        auto bg = Options.Background.value_or(Vector4{.073f, .087f, .108f, 1});
        if (measureParts)
        {
            bg = {0, 0, 0, 1};
            if (!s.CoveragePS)
            {
                CheckHResult(g.Device()->CreatePixelShader(IndependentCoveragePS, IndependentCoveragePSSize, nullptr,
                                                           &s.CoveragePS),
                             "独立预览部件覆盖检查");
            }
        }
        if (!Options.UseGameBackground)
            bg = {std::pow(bg.x, 2.2f), std::pow(bg.y, 2.2f), std::pow(bg.z, 2.2f), 1};
        ctx->ClearRenderTargetView(s.ColorTarget.Get(), &bg.x);
        ctx->ClearDepthStencilView(s.DepthTarget.Get(), D3D11_CLEAR_DEPTH, 0, 0);
        ctx->ClearDepthStencilView(s.ShadowDepth.Get(), D3D11_CLEAR_DEPTH, 0, 0);
        ctx->OMSetDepthStencilState(s.DepthTest.Get(), 0);
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx->RSSetState(s.Raster.Get());
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetConstantBuffers(0, 1, s.Params.GetAddressOf());
        ctx->VSSetConstantBuffers(1, 1, s.Skin.GetAddressOf());
        ctx->PSSetConstantBuffers(0, 1, s.Params.GetAddressOf());
        auto projection = camera.Projection(float(width) / height);
        auto vp = MultiplyMatrix(camera.View(), projection);
        Constants params{};
        params.Eye = {camera.Position.x, camera.Position.y, camera.Position.z, 1};
        params.Settings = {Options.KeyLightMultiplier, 0, float(s.Samples), 0};
        s.CameraLights(camera, params);
        if (s.Head)
        {
            auto center = s.Head->TransformPoint({0, .49f, 0});
            params.Head = {center.x, center.y, center.z, 1};
            if (s.SkylightDepth && !measureParts)
            {
                // 头部附近的顶光遮挡。只让头模和发片遮住环境光，衣服、下巴和鬓发都能接收。
                using namespace DirectX;
                auto pivot = XMVectorSet(center.x, center.y - .56f, center.z, 1);
                auto light = XMVectorAdd(pivot, XMVectorSet(.36f, 2.86f, 6.f, 0));
                XMStoreFloat4x4(&params.SkylightVP, XMMatrixLookAtRH(light, pivot, XMVectorSet(0, 1, 0, 0)) *
                                                      XMMatrixOrthographicRH(5.f, 5.f, 12.f, .1f));
            }
            if (s.FiberDensity && !measureParts)
            {
                using namespace DirectX;
                auto pivot = XMVectorSet(center.x, center.y - .93f, center.z, 1);
                auto light = XMVectorAdd(pivot, XMVectorScale(XMLoadFloat4(&params.KeyDirection), 6.5f));
                auto world = camera.World();
                XMStoreFloat4x4(&params.FiberVP,
                                XMMatrixLookAtRH(light, pivot, XMLoadFloat4x4(&world).r[1]) *
                                    XMMatrixOrthographicRH(5.8f, 5.8f, 13.f, .1f));
                params.FiberGrid = {float(s.FiberSize), 12.9f, 5.8f / s.FiberSize, s.OrnamentView ? 1.f : 0.f};
            }
            if (s.HeadwearDepth)
            {
                // 帽檐遮挡脸部柔光。每帧按头部位置重新投影，眼球、刘海和面部共用同一片阴影。
                using namespace DirectX;
                auto pivot = XMVectorSet(center.x, center.y, center.z, 1);
                auto light = XMVectorAdd(pivot, XMVectorSet(.18f, .946f, 6.f, 0));
                XMStoreFloat4x4(&params.HeadwearVP, XMMatrixLookAtRH(light, pivot, XMVectorSet(0, 1, 0, 0)) *
                                                      XMMatrixOrthographicRH(4.f, 4.f, 12.f, .1f));
                params.Head.w = 2;
            }
        }
        enum class Casters { All, Brim, Head, Ornament, FiberFront, FiberDensity };
        auto draw = [&](bool shadow, bool translucent = false, bool glow = false, Casters casters = Casters::All)
        {
            ctx->VSSetShader(s.VS.Get(), nullptr, 0);
            bool strands = casters == Casters::FiberFront || casters == Casters::FiberDensity;
            auto shader = casters == Casters::FiberFront ? s.FiberFrontPS.Get()
                          : casters == Casters::FiberDensity ? s.FiberDensityPS.Get()
                          : shadow ? s.DepthPS.Get() : measureParts ? s.CoveragePS.Get() : s.PS.Get();
            ctx->PSSetShader(shader, nullptr, 0);
            ctx->IASetInputLayout(s.Layout.Get());
            std::array<Matrix4x4, 128> matrices{};
            bool sorted = translucent && !glow;
            if (sorted)
                s.SortLayers(camera.View());
            for (size_t slot = 0; slot < (sorted ? s.Layers.size() : s.Items.size()); ++slot)
            {
                auto &item = s.Items[sorted ? s.Layers[slot].Index : slot];
                auto &r = *item.Renderer;
                if ((strands && !item.CastStrands) || (casters == Casters::Brim && !item.Headwear) ||
                    (casters == Casters::Ornament && !item.HeadOrnament) ||
                    (casters == Casters::Head && r.Role != "head" && r.Role != "hair" &&
                     !r.Materials.front()->Floats.contains("IndependentHair")) ||
                    item.Glow != glow || (glow && item.FabricResponse.w <= 0) ||
                    (translucent && !item.Translucent) ||
                    !r.Visible() || (shadow && r.ShadowCasting == 0) ||
                    (!shadow && r.ShadowCasting == 3))
                    continue;
                if (item.Weights != r.BlendWeights)
                    item.UpdateShapes(g);
                if (item.Skinned)
                    for (size_t i = 0; i < r.Bones.size(); ++i)
                        matrices[i] = MultiplyMatrix(r.Mesh->BindPoses[i], r.Bones.at(i)->WorldMatrix());
                else
                    matrices[0] = r.Node->WorldMatrix();
                ctx->UpdateSubresource(s.Skin.Get(), 0, nullptr, matrices.data(), 0, 0);
                params.Tint = r.Materials.front()->Colors.at("_Color");
                if (measureParts)
                {
                    int label = r.Role == "head"   ? 1
                                : r.Role == "face" ? (r.Slot == 0 ? 2 : 7)
                                : r.Role == "body" ? 3
                                : r.Role == "hair" || r.Materials.front()->Floats.contains("IndependentHair") ? 4
                                : r.Role == "clothes"                                                         ? 5
                                                                                                              : 6;
                    params.Tint = {float(label >> 2), float((label >> 1) & 1), float(label & 1), 1};
                }
                params.Eye.w = r.ReceiveShadows ? 1.f : 0.f;
                params.Settings.z = item.Translucent ? (translucent ? -1.f : 0.f) : float(s.Samples);
                independent::BindMaterial(params, r, item, {bool(item.StrandDetail), bool(item.StrandOcclusion),
                    bool(item.ClothDetail[0]), bool(item.ClothDetail[1]), bool(item.ClothMask)},
                    s.HighResolution ? .5f : 1.f);
                params.BindMin = item.BindMin;
                params.BindMax = item.BindMax;
                ctx->UpdateSubresource(s.Params.Get(), 0, nullptr, &params, 0, 0);
                UINT stride = sizeof(Vertex), offset = 0;
                ctx->IASetVertexBuffers(0, 1, item.Vertices.GetAddressOf(), &stride, &offset);
                auto indices = sorted ? item.TransparentIndices(g, s.Transparent, camera.View(), matrices)
                                      : item.Indices.Get();
                ctx->IASetIndexBuffer(indices,
                                      r.Mesh->IndexSize == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
                ctx->PSSetShaderResources(0, 1, item.Texture->View.GetAddressOf());
                if (!shadow)
                {
                    ID3D11ShaderResourceView *maps[] = {item.Normal ? item.Normal->View.Get() : nullptr,
                                                        item.Surface ? item.Surface->View.Get() : nullptr};
                    ctx->PSSetShaderResources(2, 2, maps);
                    if (item.Normal)
                        ctx->PSSetSamplers(6, 1, item.Normal->Sampler.GetAddressOf());
                    ID3D11ShaderResourceView *detail[] = {item.Finish ? item.Finish->View.Get() : nullptr,
                                                          item.Reflection ? item.Reflection->View.Get() : nullptr,
                                                          item.Refraction ? item.Refraction->View.Get() : nullptr,
                                                          item.GlowMask ? item.GlowMask->View.Get() : nullptr,
                                                        item.GlowRamp ? item.GlowRamp->View.Get() : nullptr};
                    ctx->PSSetShaderResources(6, UINT(std::size(detail)), detail);
                    if (r.ClothDetail)
                    {
                        ID3D11ShaderResourceView *cloth[] = {item.ClothDetail[0] ? item.ClothDetail[0]->View.Get() : nullptr,
                                                            item.ClothDetail[1] ? item.ClothDetail[1]->View.Get() : nullptr,
                                                            item.ClothMask ? item.ClothMask->View.Get() : nullptr};
                        ctx->PSSetShaderResources(14, UINT(std::size(cloth)), cloth);
                        for (UINT layer = 0; layer < 2; ++layer)
                            if (auto &detailMap = item.ClothDetail[layer])
                                ctx->PSSetSamplers(3 + layer, 1, detailMap->Sampler.GetAddressOf());
                    }
                    if (item.StrandOcclusion)
                    {
                        ctx->PSSetShaderResources(17, 1, item.StrandOcclusion->View.GetAddressOf());
                        ctx->PSSetSamplers(5, 1, item.StrandOcclusion->Sampler.GetAddressOf());
                    }
                    if (item.StrandDetail)
                    {
                        ctx->PSSetShaderResources(12, 1, item.StrandDetail->View.GetAddressOf());
                        ctx->PSSetSamplers(2, 1, item.StrandDetail->Sampler.GetAddressOf());
                    }
                }
                ctx->PSSetSamplers(0, 1, item.Texture->Sampler.GetAddressOf());
                for (auto &sub : r.Mesh->Submeshes)
                    if (sub.Topology == 0)
                        ctx->DrawIndexed(sub.IndexCount, sub.FirstIndex, sub.BaseVertex);
            }
        };
        D3D11_VIEWPORT shadowViewport{0, 0, 2048, 2048, 0, 1};
        ctx->RSSetViewports(1, &shadowViewport);
        ctx->OMSetRenderTargets(0, nullptr, s.ShadowDepth.Get());
        draw(true);
        if (s.HeadwearDepth)
        {
            ctx->ClearDepthStencilView(s.HeadwearDepth.Get(), D3D11_CLEAR_DEPTH, 0, 0);
            D3D11_VIEWPORT localViewport{0, 0, 512, 512, 0, 1};
            ctx->RSSetViewports(1, &localViewport);
            ctx->OMSetRenderTargets(0, nullptr, s.HeadwearDepth.Get());
            params.VP = params.HeadwearVP;
            draw(true, false, false, Casters::Brim);
        }
        if (s.SkylightDepth && !measureParts)
        {
            ctx->ClearDepthStencilView(s.SkylightDepth.Get(), D3D11_CLEAR_DEPTH, 0, 0);
            D3D11_VIEWPORT localViewport{0, 0, 768, 768, 0, 1};
            ctx->RSSetViewports(1, &localViewport);
            ctx->OMSetRenderTargets(0, nullptr, s.SkylightDepth.Get());
            params.VP = params.SkylightVP;
            draw(true, false, false, Casters::Head);
        }
        if (s.FiberDensity && !measureParts)
        {
            constexpr float clear[4]{};
            D3D11_VIEWPORT grid{0, 0, float(s.FiberSize), float(s.FiberSize), 0, 1};
            ctx->RSSetViewports(1, &grid);
            params.VP = params.FiberVP;
            if (s.OrnamentDepth)
            {
                ctx->ClearDepthStencilView(s.OrnamentDepth.Get(), D3D11_CLEAR_DEPTH, 0, 0);
                ctx->OMSetRenderTargets(0, nullptr, s.OrnamentDepth.Get());
                draw(true, false, false, Casters::Ornament);
            }
            ctx->ClearDepthStencilView(s.FiberDepth.Get(), D3D11_CLEAR_DEPTH, 0, 0);
            ctx->OMSetRenderTargets(0, nullptr, s.FiberDepth.Get());
            draw(true, false, false, Casters::FiberFront);
            ctx->ClearRenderTargetView(s.FiberDensity->Target.Get(), clear);
            ID3D11RenderTargetView *targets[]{s.FiberDensity->Target.Get(), nullptr};
            if (s.FiberAbsorption)
            {
                targets[1] = s.FiberAbsorption->Target.Get();
                ctx->ClearRenderTargetView(targets[1], clear);
            }
            ctx->OMSetRenderTargets(s.FiberAbsorption ? 2 : 1, targets, nullptr);
            ctx->OMSetBlendState(s.Accumulate.Get(), nullptr, 0xffffffff);
            ctx->PSSetShaderResources(18, 1, s.FiberView.GetAddressOf());
            draw(true, false, false, Casters::FiberDensity);
            ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        }
        D3D11_VIEWPORT viewport{0, 0, float(width), float(height), 0, 1};
        ctx->RSSetViewports(1, &viewport);
        ctx->OMSetRenderTargets(1, s.ColorTarget.GetAddressOf(), s.DepthTarget.Get());
        if (s.FiberDensity && !measureParts)
        {
            ctx->PSSetShaderResources(19, 1, s.FiberDensity->View.GetAddressOf());
            ctx->PSSetShaderResources(20, 1, s.OrnamentView.GetAddressOf());
            ID3D11ShaderResourceView *absorption = s.FiberAbsorption ? s.FiberAbsorption->View.Get() : nullptr;
            ctx->PSSetShaderResources(21, 1, &absorption);
        }
        if (Options.UseGameBackground && !measureParts)
        {
            params.VP = InverseMatrix(vp);
            params.Surface.x = float(width) / height;
            ctx->UpdateSubresource(s.Params.Get(), 0, nullptr, &params, 0, 0);
            ctx->IASetInputLayout(nullptr);
            ctx->VSSetShader(s.BackVS.Get(), nullptr, 0);
            ctx->PSSetShader(s.BackPS.Get(), nullptr, 0);
            ctx->Draw(3, 0);
        }
        params.VP = vp;
        ctx->OMSetBlendState(s.Samples > 1 ? s.Coverage.Get() : nullptr, nullptr, 0xffffffff);
        ctx->PSSetShaderResources(1, 1, s.ShadowView.GetAddressOf());
        ctx->PSSetShaderResources(11, 1, s.HeadwearView.GetAddressOf());
        ctx->PSSetShaderResources(13, 1, s.SkylightView.GetAddressOf());
        ctx->PSSetSamplers(1, 1, s.ShadowSampler.GetAddressOf());
        draw(false);
        ctx->OMSetDepthStencilState(s.ReadOnlyDepth.Get(), 0);
        ctx->OMSetBlendState(s.Opacity.Get(), nullptr, 0xffffffff);
        draw(false, true);
        ctx->OMSetBlendState(measureParts ? s.Opacity.Get() : s.Glow.Get(), nullptr, 0xffffffff);
        draw(false, true, true);
        // 深度缓冲已由主通道填好。解除深度写入后原位调制颜色，避免额外的全尺寸颜色副本。
        ctx->OMSetRenderTargets(1, s.ColorTarget.GetAddressOf(), nullptr);
        ctx->OMSetBlendState(s.Modulate.Get(), nullptr, 0xffffffff);
        ctx->IASetInputLayout(nullptr);
        ctx->VSSetShader(s.BackVS.Get(), nullptr, 0);
        ctx->PSSetShader(s.ContactPS.Get(), nullptr, 0);
        params.Surface = {projection._43, projection._33, 2.f / (std::abs(projection._22) * height), float(s.Samples)};
        params.Eye.w = camera.Far;
        ctx->UpdateSubresource(s.Params.Get(), 0, nullptr, &params, 0, 0);
        ctx->PSSetShaderResources(s.Samples > 1 ? 4 : 5, 1, s.DepthView.GetAddressOf());
        if (!measureParts)
            ctx->Draw(3, 0);
        ID3D11ShaderResourceView *empty[22]{};
        ctx->PSSetShaderResources(0, UINT(std::size(empty)), empty);
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        if (s.Multisampled)
            ctx->ResolveSubresource(target.Texture.Get(), 0, s.Multisampled.Get(), 0, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
        if (s.HighResolution)
        {
            viewport.Width = float(s.Output->Width());
            viewport.Height = float(s.Output->Height());
            ctx->RSSetViewports(1, &viewport);
            ctx->OMSetRenderTargets(1, s.Output->Target.GetAddressOf(), nullptr);
            ctx->PSSetShader(s.ReducePS.Get(), nullptr, 0);
            ctx->PSSetShaderResources(0, 1, target.View.GetAddressOf());
            ctx->Draw(3, 0);
            ctx->PSSetShaderResources(0, 1, empty);
            ctx->OMSetRenderTargets(0, nullptr, nullptr);
        }
        s.LensApplied = false;
        if (Options.UseGameBackground && !measureParts)
            s.Bloom(params);
        return LastFrame();
    }
}
