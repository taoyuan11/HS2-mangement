#include "Pipeline/IndependentFrame.h"
#include "Character/IndependentEnvelope.h"
#include "Geometry/StrandOcclusion.h"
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
        };

        struct Constants
        {
            Matrix4x4 VP;
            Vector4 Eye, Tint, Settings;
            Matrix4x4 LightVP;
            Vector4 Surface, Roughness{}, Finish{}, Emission{}, Head{};
            Vector4 FabricResponse{};
            Vector4 Weave{}, FabricTint{};
            Vector4 NailColor{}, SkinResponse{}, LipResponse{}, HairSpecular{}, Environment{}, Sampling{}, StrandResponse{};
            Vector4 Flow{}, ColorUV{}, MaskUV{}, StrandMap{}, Shape{}, Shape2{};
            Matrix4x4 HeadwearVP{};
            Vector4 ScalpSpace{}, Layers{};
            Vector4 BindMin{}, BindMax{};
            Vector4 StrandDetailUV{}, StrandRelief{};
        };

        struct Item
        {
            std::shared_ptr<NativeSceneRenderer> Renderer;
            std::shared_ptr<GpuTexture> Texture, Normal, Surface, Finish, Reflection, Refraction, GlowMask, GlowRamp;
            std::shared_ptr<GpuTexture> StrandDetail;
            Vector4 Flow{};
            Vector4 Environment{}, Roughness{};
            Vector4 FinishParams{0, -1, 0, 0};
            Vector4 Emission{};
            Vector4 FabricResponse{.040f, .042f, 0, 0};
            Vector4 Weave{}, FabricTint{};
            Vector4 NailColor{}, SkinResponse{}, LipResponse{}, HairSpecular{}, StrandResponse{}, StrandMap{};
            Vector4 ScalpSpace{}, Layers{-1, -1, -1, -1};
            Vector4 BindMin{}, BindMax{};
            float StrandHighlight = 0;
            bool StrandRidges = false, ShadeStrands = false;
            float Locks = 0;
            float Gloss = .24f, Metal = 0, NormalScale = .57f, SurfaceChannels = 0;
            bool Translucent = false, Glow = false, MetallicMap = false, Inlay = false, Silk = false;
            ComPtr<ID3D11Buffer> Vertices, Indices;
            std::vector<Vertex> Data;
            std::vector<float> Weights;
            bool Skinned = false;
            bool Ornament = false;
            bool ArmVeil = false, Headwear = false;
            float FabricMode = 0;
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

            void UpdateShapes(GraphicsDevice &graphics)
            {
                auto &r = *Renderer;
                auto data = DeformMesh(*r.Mesh, r.BlendWeights);
                for (size_t i = 0; i < Data.size(); ++i)
                {
                    Data[i].Position = data.Positions.at(i);
                    Data[i].Normal = data.Normals.at(i);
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
        ComPtr<ID3D11DepthStencilView> ShadowDepth, HeadwearDepth;
        ComPtr<ID3D11ShaderResourceView> ShadowView, HeadwearView;
        ComPtr<ID3D11SamplerState> ShadowSampler;
        Matrix4x4 LightVP{};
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

        void Lighting(const NativeCharacterScene &scene)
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
            D3D11_SAMPLER_DESC sampler{};
            sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
            sampler.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
            sampler.ComparisonFunc = D3D11_COMPARISON_GREATER_EQUAL;
            sampler.MaxLOD = D3D11_FLOAT32_MAX;
            CheckHResult(dev->CreateSamplerState(&sampler, &ShadowSampler), "独立阴影采样");
            using namespace DirectX;
            float y = scene.Bones.contains("cf_J_Head") ? scene.Bones.at("cf_J_Head")->Position().y : 15.f;
            float extent = std::max(17.f, y + 3);
            auto center = XMVectorSet(0, .52f * y, 0, 1);
            auto direction = XMVector3Normalize(XMVectorSet(.31f, .54f, 1, 0));
            auto light = XMVectorAdd(center, XMVectorScale(direction, 26));
            XMStoreFloat4x4(&LightVP, XMMatrixLookAtRH(light, center, XMVectorSet(0, 1, 0, 0)) *
                                          XMMatrixOrthographicRH(extent, extent, 52, 1));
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
                {"TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 0, 64, D3D11_INPUT_PER_VERTEX_DATA, 0}};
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
            Lighting(scene);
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
                item.Ornament = !r->Materials.empty() && r->Materials.front()->Floats.contains("IndependentOrnament");
                bool cutout = item.Ornament && r->Materials.front()->Floats.contains("IndependentOrnamentAlpha");
                item.Translucent = (r->Role == "hair" && (!item.Ornament || cutout)) || (r->Role == "face" && r->Slot != 0) ||
                                   (r->Role == "clothes" && !r->FrontDrape && (r->Slot == 5 || r->Slot == 6)) ||
                                   (!r->Materials.empty() && r->Materials.front()->Floats.contains("IndependentHair"));
                if (auto &layer = r->GlowLayer)
                {
                    item.Texture = upload(layer->Color);
                    item.GlowMask = upload(layer->Mask, false, !layer->Ramp);
                    item.GlowRamp = upload(layer->Ramp);
                    item.Flow.x = layer->Ramp ? 3.f : layer->ColoredMask ? 2.f : 1.f;
                }
                else
                    item.Texture = upload(r->Diffuse);
                item.Normal = upload(r->NormalMap, true);
                item.StrandDetail = upload(r->StrandDetail, true);
                bool decal = r->Role == "head" && r->SurfaceMap && r->SurfaceMap->Name == "face_decal";
                item.Surface = upload(r->SurfaceMap, !decal, decal);
                if (decal && item.Surface)
                    item.SkinResponse.z = 1;
                item.Finish = upload(r->FinishMap, true);
                item.Reflection = upload(r->ReflectionCube, true);
                item.Refraction = upload(r->RefractionCube, true);
                if (r->Role == "head" && item.Finish && r->FinishMap->Name == "face_paint")
                    item.SkinResponse.y = 1;
                else if (r->Role == "head" && item.Finish && r->FinishMap->Name == "face_makeup")
                    item.SkinResponse.y = 2;
                if (r->Part)
                {
                    auto &colors = r->Part->Parameters.Get("colorInfo");
                    if (!colors.Children.empty())
                    {
                        auto &info = colors.Children[0];
                        item.Gloss = std::clamp(info.Float("glossPower", .24f), 0.f, 1.f);
                        item.Metal = std::clamp(info.Float("metallicPower", 0), 0.f, 1.f);
                    }
                    if (r->Part->Prefab.Asset == "mandarin" && colors.Children.empty())
                        item.Gloss = .7f;
                }
                if (!r->Materials.empty())
                {
                    auto &f = r->Materials.front()->Floats;
                    if (item.Reflection || item.Refraction)
                    {
                        auto strength = [&](const char *key, float fallback = 1.f)
                        {
                            auto it = f.find(key);
                            return it != f.end() && std::isfinite(it->second) ? std::clamp(it->second, 0.f, 4.f) : fallback;
                        };
                        // 双反射与内外两层的折射材质使用不同的参数命名。
                        bool pearl = f.contains("_Reflect2Strenth") || f.contains("_ReflectStrenth");
                        bool cut = f.contains("_ReflectStrength") || f.contains("_ReflectInt");
                        auto reflect = pearl ? strength("_ReflectStrenth")
                                             : strength("_ReflectStrength", strength("_ReflectInt", strength("_ReflectionIntensity")));
                        auto refract = pearl ? strength("_Reflect2Strenth") : strength("_RefractInt");
                        item.Environment = {item.Reflection ? reflect : 0.f, item.Refraction ? refract : 0.f,
                                            pearl ? 2.f : cut ? 1.f : 0.f,
                                            1.f / std::clamp(strength("_IOR", 1.5f), 1.f, 3.f)};
                        if (cut && item.Normal)
                            item.NormalScale = strength("_BumpScale", .57f);
                    }
                    if (auto &colors = r->Materials.front()->Colors; colors.contains("_EmissionColor"))
                    {
                        item.Emission = colors.at("_EmissionColor");
                        const auto &keywords = r->Materials.front()->Keywords;
                        if (f.contains("_EmissionStrength") &&
                            std::find(keywords.begin(), keywords.end(), "_EMISSION") != keywords.end())
                            item.FinishParams.z = std::clamp(f.at("_EmissionStrength"), 0.f, 4.f);
                    }
                    // 直接烘好颜色且没有染色遮罩的附件沿用材质光泽。不能用同一槽的金属染色值盖掉发片或棉布。
                    if (f.contains("IndependentUndyed"))
                    {
                        item.Gloss = .31f;
                        item.Metal = 0;
                    }
                    if (r->Part->Prefab.Bundle != "builtin" && (r->Role != "hair" || cutout))
                    {
                        if (f.contains("_Glossiness"))
                            item.Gloss = std::clamp(std::lerp(item.Gloss, f.at("_Glossiness"), .33f), 0.f, 1.f);
                        if (f.contains("_Metallic"))
                            item.Metal = std::clamp(std::lerp(item.Metal, f.at("_Metallic"), .29f), 0.f, 1.f);
                        auto mode = f.find("_Mode");
                        if (mode != f.end() && (mode->second == 2 || mode->second == 3))
                            item.Translucent = true;
                        if (f.contains("IndependentDyeOpacity"))
                            item.Translucent = true;
                        // 薄纱和不透明刺绣可共用颜色图。着色器仍声明默认模式，
                        // 实际混合由双层织物的混合参数和抖动开关决定，零裁切也保留连续透明度。
                        if (r->Role == "clothes" && f.contains("_BlendSCR") && f.at("_BlendSCR") == 5 &&
                            f.contains("_BlendDST") && f.at("_BlendDST") == 11 && !f.contains("_DitherSwitch") &&
                            f.contains("_AlphaEx") && f.at("_AlphaEx") <= 0 && mode != f.end() && mode->second == 0)
                            item.Translucent = true;
                        // 部分随卡薄纱着色器只声明渲染队列和透明系数，没有标准材质的 _Mode。
                        if (r->Role == "clothes" && mode == f.end() && f.contains("_AlphaEx") &&
                            (r->Materials.front()->Queue >= 2900 || (f.contains("_Cutoff") && f.at("_Cutoff") < .1f)))
                            item.Translucent = true;
                        if (f.contains("IndependentVeil") && f.contains("IndependentCutoff") &&
                            (mode == f.end() || mode->second == 0))
                            item.Translucent = true;
                    }
                    // 带独立金属系数及光滑度范围的材质，红色与透明度通道直接指定表面属性。
                    if (item.Surface && f.contains("IndependentSurfaceChannels"))
                    {
                        item.SurfaceChannels = f.at("IndependentSurfaceChannels");
                        auto roughness = [&](const char *name, float fallback)
                        {
                            auto value = f.find(name);
                            return value != f.end() && std::isfinite(value->second)
                                       ? std::clamp(value->second, 0.f, 1.f)
                                       : fallback;
                        };
                        item.Roughness.x = roughness("_Roughness", 1.f);
                        item.Roughness.y = roughness("_Roughness1", item.Roughness.x);
                    }
                    else if (item.Surface && f.contains("_Metal") && f.contains("_GlossMin") && f.contains("_GlossMax") &&
                        std::isfinite(f.at("_Metal")) && std::isfinite(f.at("_GlossMin")) &&
                        std::isfinite(f.at("_GlossMax")))
                    {
                        item.MetallicMap = true;
                        item.Metal = std::clamp(f.at("_Metal"), 0.f, 1.f);
                        item.Gloss = std::clamp(f.at("_GlossMax"), 0.f, 1.f);
                    }
                    if (r->Role == "clothes" || r->Role == "accessory")
                    {
                        auto mode = [&](const char *name)
                        {
                            auto it = f.find(name);
                            return it != f.end() && std::isfinite(it->second) ? it->second : -1.f;
                        };
                        item.Layers = {mode("_CullMode"), mode("_Cull"), mode("_Mode"), mode("_ZWrite")};
                    }
                    if (r->Role == "head" && r->Materials.front()->Colors.contains("IndependentScalp"))
                        item.ScalpSpace = r->Materials.front()->Colors.at("IndependentScalp");
                    if (r->Role == "body" && f.contains("IndependentNailGloss") &&
                        r->Materials.front()->Colors.contains("IndependentNail"))
                    {
                        item.NailColor = r->Materials.front()->Colors.at("IndependentNail");
                        item.SkinResponse.x = f.at("IndependentNailGloss");
                    }
                    if (r->Role == "head" && f.contains("IndependentLipGloss") && f.contains("IndependentLipStyle") &&
                        f.contains("IndependentLipValue") && f.contains("IndependentLipAlpha"))
                        item.LipResponse = {f.at("IndependentLipGloss"), f.at("IndependentLipStyle"),
                                            f.at("IndependentLipValue"), f.at("IndependentLipAlpha")};
                    if (f.contains("IndependentDecalSpecular"))
                        item.SkinResponse.w = f.at("IndependentDecalSpecular");
                    if (f.contains("IndependentGloss"))
                        item.Gloss = f.at("IndependentGloss");
                    if (f.contains("IndependentHair"))
                    {
                        auto value = [&](const char *key, float fallback = 0.f)
                        {
                            auto it = f.find(key);
                            return it != f.end() && std::isfinite(it->second) ? std::clamp(it->second, 0.f, 1.f) : fallback;
                        };
                        if (auto shine = f.find("_HighLight");
                            r->Role == "hair" && shine != f.end() && std::isfinite(shine->second))
                            item.StrandHighlight = std::clamp(shine->second, 0.f, 64.f);
                        item.StrandRidges = value("IndependentStrandRidges") > 0;
                        item.StrandResponse = {value("IndependentStrandMask"), value("_HairThickness"),
                                               value("IndependentCutoff", value("_Cutoff", .5f)),
                                               value("IndependentStrandInset")};
                        item.StrandMap = {value("IndependentStrandHorizontal"), value("IndependentStrandVariation"),
                                          value("IndependentFringeRoot"), value("IndependentStrandFallback")};
                    }
                    if (f.contains("IndependentStrandIds"))
                        item.StrandMap.y = -1;
                    if (f.contains("IndependentFringeLock"))
                        item.StrandMap.z = -1;
                    if (f.contains("IndependentPaintedHair"))
                        item.StrandMap.y = 1;
                    if (f.contains("IndependentMetal"))
                        item.Metal = f.at("IndependentMetal");
                    if (f.contains("IndependentHairMetal") &&
                        r->Materials.front()->Colors.contains("IndependentHairSpecular"))
                    {
                        item.HairSpecular = r->Materials.front()->Colors.at("IndependentHairSpecular");
                        item.Metal = f.at("IndependentHairMetal");
                    }
                    item.Emission.w =
                        f.contains("_OcclusionStrength") ? std::clamp(f.at("_OcclusionStrength"), 0.f, 1.f) : .79f;
                    if (item.MetallicMap)
                    {
                        item.FinishParams.x = std::clamp(f.at("_GlossMin"), 0.f, item.Gloss);
                        item.FabricTint.w = r->Role == "clothes" && r->Slot == 4 ? 1.f : 0.f;
                    }
                    else if (item.Finish && r->Role != "body" && !f.contains("IndependentOcclusionOnly"))
                        item.FinishParams.x =
                            (f.contains("IndependentMetal") ? 0.f : 1.f) + (f.contains("IndependentGloss") ? 0.f : 2.f);
                    if (f.contains("IndependentCutoff") &&
                        (!item.Translucent || (f.contains("_Mode") && f.at("_Mode") == 1)))
                    {
                        item.Translucent = false;
                        item.FinishParams.y = f.at("IndependentCutoff");
                    }
                    if (f.contains("IndependentEmission"))
                        item.FinishParams.z = f.at("IndependentEmission");
                    else if (r->Role == "accessory" && item.Translucent && !f.contains("_EmissionStrength"))
                    {
                        const auto &mat = *r->Materials.front();
                        auto main = mat.Textures.find("_MainTex"), glow = mat.Textures.find("_EmissionMap");
                        if (main != mat.Textures.end() && glow != mat.Textures.end() &&
                            main->second.Texture.PathId && main->second.Texture == glow->second.Texture &&
                            mat.Colors.contains("_EmissionColor") &&
                            std::find(mat.Keywords.begin(), mat.Keywords.end(), "_EMISSION") != mat.Keywords.end())
                            item.FabricMode = 11;
                    }
                    if (f.contains("IndependentExtraGloss"))
                        item.FinishParams.w = f.at("IndependentExtraGloss");
                    item.Inlay = r->Role == "clothes" && item.Normal && item.Finish && f.contains("IndependentInlay");
                    auto &flags = r->Materials.front()->Keywords;
                    if (r->Role == "accessory" && item.Surface && !item.Translucent &&
                        f.contains("_EmissionColorTexBase") && f.at("_EmissionColorTexBase") > 0 &&
                        f.contains("_EmissionStrength") && std::isfinite(f.at("_EmissionStrength")) &&
                        std::find(flags.begin(), flags.end(), "_EMISSIONCOLORTEXBASE_ON") != flags.end())
                    {
                        item.FabricMode = 12;
                        item.FinishParams.z = std::clamp(f.at("_EmissionStrength") * .119f, 0.f, 2.f);
                    }
                    else if (r->Role == "clothes" && item.Surface && item.Finish && !item.Translucent &&
                             f.contains("IndependentGilt"))
                        item.FabricMode = 13;
                    else if (r->Role == "accessory" && item.Finish && !item.Surface && !item.Translucent &&
                             f.contains("IndependentLayeredDye") && r->Part &&
                             r->Part->Parameters.String("parentKey").starts_with("N_Shoulder"))
                        item.FabricMode = 14;
                    if (r->Role == "clothes" && f.contains("IndependentTights"))
                        item.FabricMode = 15;
                    if (r->Mantle && item.Finish && !item.Surface && !item.Translucent && f.contains("_Mode") &&
                        f.at("_Mode") == 0 && f.contains("_Translucency") && f.at("_Translucency") > 0 &&
                        std::find(flags.begin(), flags.end(), "_EMISSION") != flags.end())
                        item.FabricMode = r->Part && r->Part->Parameters.String("parentKey").starts_with("N_Arm")
                                              ? 17.f
                                              : 16.f;
                    item.Silk = r->Role == "clothes" && item.Normal && item.Finish && !item.Surface &&
                                !f.contains("_Mode") && f.contains("_Translucency") && f.at("_Translucency") > 4 &&
                                f.contains("_DitherSwitch") && f.at("_DitherSwitch") == 0 &&
                                std::find(flags.begin(), flags.end(), "_ALPHABLEND_ON") != flags.end();
                    if (f.contains("_TransmissionStrength") && std::isfinite(f.at("_TransmissionStrength")))
                        item.FabricResponse = {.081f, .074f, std::clamp(f.at("_TransmissionStrength"), 0.f, 2.f), 0};
                    else if (r->Materials.front()->Colors.contains("_SpecColor"))
                        item.FabricResponse = {.081f, .074f, 0, 0};
                    if (r->Role == "clothes")
                    {
                        auto value = [&](const char *key, float maximum)
                        {
                            auto it = f.find(key);
                            return it != f.end() && std::isfinite(it->second)
                                       ? std::clamp(it->second, 0.f, maximum)
                                       : 0.f;
                        };
                        bool sparkle = value("_SparkleSwitch", 1) > .5f && value("_SparklePower", 100) > 0 &&
                                       value("_SparkleStrength", 1) > 0 && item.Normal && item.Finish &&
                                       std::find(flags.begin(), flags.end(), "_SPARKLESWITCH_ON") != flags.end();
                        if (sparkle)
                        {
                            item.FabricMode = r->Slot == 0 ? 27.f : r->Slot == 1 ? 28.f : 29.f;
                            item.StrandResponse.x = value("_SparkleStrength", 1);
                        }
                        else if (r->Slot == 6 && item.Normal && item.Finish &&
                                 !item.Surface && f.contains("_Mode") && f.at("_Mode") == 0 &&
                                 value("_Metallic", 1) < .01f && flags.empty())
                            item.FabricMode = 30;
                        bool solid = !item.Translucent && item.Surface && !item.MetallicMap && f.contains("_Mode") &&
                                     f.at("_Mode") == 0 && value("_DitherSwitch", 1) == 0;
                        float transmission = value("_Translucency", 16);
                        float amount = std::lerp(.36f, .83f, std::clamp(transmission * .23f, 0.f, 1.f));
                        if (f.contains("IndependentDyeOpacity"))
                            amount *= .76f;
                        item.Weave = {solid ? 1.f : 0.f, amount, transmission, value("_TransDirect", 1)};
                        if (!f.contains("_Mode") && value("_DitherSwitch", 1) > .5f &&
                            f.contains("_Translucency") && transmission == 0 && item.Normal && item.Finish)
                        {
                            if (item.Surface && item.FabricResponse.z > 1.9f && value("_DetailNormalMapScale", 1) > .75f)
                                item.FabricMode = r->Slot == 4 ? 19.f : 18.f;
                            else if (!item.Surface && r->Slot == 1 && f.contains("IndependentDyeOpacity"))
                                item.FabricMode = 20;
                            else if (!item.Surface && item.FabricResponse.z > 1.9f &&
                                     value("_DetailNormalMapScale", 1) > .75f && f.contains("_Float0") &&
                                     value("_Float0", 1) < .9f)
                                item.FabricMode = 34;
                        }
                    }
                    if (r->Role == "clothes" && !f.contains("_Mode") && !f.contains("IndependentDyeOpacity"))
                    {
                        auto keyword = [&](const char *flag)
                        { return std::find(flags.begin(), flags.end(), flag) != flags.end(); };
                        const auto &colors = r->Materials.front()->Colors;
                        if (item.Translucent && !item.Surface && item.Finish && item.Normal &&
                            f.contains("_DitherSwitch") && f.at("_DitherSwitch") > .5f &&
                            f.contains("_Translucency") && f.at("_Translucency") > 4 && f.contains("_Float0") &&
                            f.at("_Float0") > 1.f && colors.contains("_BaseColor"))
                        {
                            auto color = colors.at("_BaseColor");
                            auto gain = [](float c) { return std::isfinite(c) ? std::clamp(c, 0.f, 4.f) : 1.f; };
                            item.FabricMode = 31;
                            item.FabricTint = {gain(color.x), gain(color.y), gain(color.z), 1};
                        }
                        else if (item.Translucent && keyword("_DITHERSWITCH_ON") && f.contains("_Translucency") &&
                            f.at("_Translucency") > 4 && item.FabricResponse.z > .31f)
                            item.FabricMode = 7;
                        else if (item.Translucent && keyword("ALPHAFADEUSESHAPE1_ON"))
                            item.FabricMode = 8;
                        else if (keyword("_IRIDESCENT_ON") && f.contains("_NormalBackDirInvert") &&
                                 f.at("_NormalBackDirInvert") == 0)
                            item.FabricMode = 9;
                    }
                    // 染色面料可在同一透明裁切模式下使用双面绣线或半透缎带。
                    if (!item.Surface && item.Finish && f.contains("_Mode") && f.at("_Mode") == 0 &&
                        f.contains("_BlendSCR") && f.at("_BlendSCR") == 5 && f.contains("_BlendDST") &&
                        f.contains("_DitherSwitch") && f.at("_DitherSwitch") > .5f &&
                        f.contains("_Cutoff") && f.at("_Cutoff") > 0 && f.contains("_Translucency"))
                    {
                        bool ribbon = r->Role == "accessory" && item.Normal && f.at("_BlendDST") == 11 &&
                                      f.at("_Translucency") == 1 && !f.contains("_AlphaEx");
                        bool embroidery = r->Role == "clothes" && f.at("_BlendDST") == 10 &&
                                          f.at("_Translucency") > 0 && f.at("_Cutoff") < .2f &&
                                          f.contains("_AlphaEx") && f.at("_AlphaEx") < 0;
                        if (ribbon || embroidery)
                            item.FabricMode = 35;
                    }
                    if (r->Role == "clothes" && item.Translucent && f.contains("IndependentSheerKnit"))
                        item.FabricMode = f.contains("IndependentDyeOpacity") ? 26.f : 25.f;
                    if (r->Role == "accessory" && f.contains("IndependentPile") && !f.contains("IndependentCutoff"))
                    {
                        item.FabricMode = 10;
                        item.Translucent = false;
                    }
                    if (auto light = f.find("IndependentGlow"); light != f.end())
                    {
                        item.Translucent = item.Glow = true;
                        item.FabricResponse.w = light->second;
                        if (f.contains("_UseFresnel") && f.at("_UseFresnel") > 0)
                        {
                            auto parameter = [&](const char *key)
                            {
                                auto it = f.find(key);
                                return it != f.end() && std::isfinite(it->second) ? it->second : 1.f;
                            };
                            item.Flow.y = std::clamp(parameter("_Fresnel"), .05f, 16.f);
                            item.Flow.z = std::clamp(parameter("_FresnelEmission"), 0.f, 8.f);
                            if (r->Role == "clothes" && r->Slot == 1)
                                item.FabricMode = 20;
                        }
                    }
                    if (r->Role == "accessory")
                    {
                        if (f.contains("_ReflectStrength") || f.contains("_ReflectInt"))
                            item.FabricMode = 21;
                        else if (r->Part && r->Part->Parameters.String("parentKey") == "N_Back" &&
                                 item.Normal && item.Finish && !item.Surface && item.FabricResponse.z > 1.9f &&
                                 f.contains("_Mode") && f.at("_Mode") == 3 &&
                                 f.contains("_Translucency") && f.at("_Translucency") == 0)
                            item.FabricMode = 35;
                        else if (f.contains("_IriBrightness") && f.contains("IndependentCutoff") && r->Part &&
                                 r->Part->Parameters.String("parentKey") == "N_Head_top")
                            item.FabricMode = 22;
                        else if (r->Part && item.Finish && !item.Surface && !item.Normal && !item.Translucent &&
                                 std::find(flags.begin(), flags.end(), "_NOTUSETEXSPECULAR_ON") != flags.end())
                        {
                            auto parent = r->Part->Parameters.String("parentKey");
                            if (parent.starts_with("N_Earring"))
                                item.FabricMode = 23;
                            else if (parent.starts_with("N_Hair_twin"))
                                item.FabricMode = 24;
                        }
                    }
                    if (item.Surface && item.Finish && f.contains("IndependentDyeRegions") &&
                        (r->Role == "clothes" || r->Role == "accessory"))
                    {
                        if (f.contains("IndependentCoatedFabric"))
                        {
                            item.FabricMode = 32;
                            item.NormalScale *= 1.45f;
                        }
                        else if (f.contains("IndependentStudioSurface"))
                        {
                            item.FabricMode = 33;
                            item.Translucent = true;
                        }
                    }
                    if (item.FabricMode == 0 && item.Normal && item.Finish && !item.Inlay &&
                        f.contains("IndependentEncodedNormalY") && f.contains("_Mode") && f.at("_Mode") == 0 &&
                        f.contains("_AlphaEx") && f.at("_AlphaEx") == 1 && f.contains("_DitherSwitch") &&
                        f.at("_DitherSwitch") == 0 && f.contains("_Translucency"))
                    {
                        if (r->Role == "clothes" && item.Surface && !item.MetallicMap && !item.SurfaceChannels &&
                            f.at("_Translucency") == 4)
                            item.FabricMode = 36;
                        else if (r->Role == "accessory" && !item.Surface && item.FinishParams.x >= 2 &&
                                 f.at("_Translucency") == 1)
                            item.FabricMode = 37;
                        else if (r->Role == "clothes" && r->Slot == 7 && !item.Surface && item.FinishParams.x >= 2 &&
                                 f.at("_Translucency") == 4)
                            item.FabricMode = 38;
                    }
                    if (item.FabricMode == 0 && item.Normal && item.Finish && !item.Surface &&
                        (r->Role == "clothes" || r->Role == "accessory") && f.contains("IndependentWoven"))
                    {
                        item.FabricMode = 39;
                        item.NormalScale = .811f;
                        item.FabricTint.w = r->Role == "clothes" && r->Slot == 7 ? 1.f : 0.f;
                        if (auto it = f.find("_OcculusionStrength");
                            it != f.end() && !f.contains("_OcclusionStrength") && std::isfinite(it->second))
                            item.Emission.w = std::clamp(it->second, 0.f, 1.f);
                    }
                    if (item.FabricMode == 0 && r->Role == "accessory" && r->Part && item.Normal && item.Finish &&
                        !item.Surface && f.contains("IndependentEncodedNormalY") && f.contains("IndependentUndyed") &&
                        f.contains("_Metallic") && f.at("_Metallic") > .85f &&
                        r->Part->Parameters.String("parentKey") == "N_Head")
                        item.FabricMode = 41;
                    if (Head && r->Brim && item.FabricMode == 0 && item.Normal && !item.Surface && !item.Finish &&
                        r->Materials.front()->Textures.contains("_DetailGlossMap") && f.contains("_OcculusionStrength") &&
                        f.contains("IndependentUndyed") && f.contains("_DetailNormalMapScale"))
                    {
                        item.FabricMode = 40;
                        item.NormalScale = .78f;
                    }
                    item.ArmVeil = r->Role == "accessory" && r->Part && item.Translucent && !item.Glow &&
                                   f.contains("IndependentVeil") && f.contains("_Metallic") && f.at("_Metallic") > .75f &&
                                   r->Part->Parameters.String("parentKey").starts_with("N_Arm");
                }
                if (r->Role == "hair" && !r->Materials.empty())
                {
                    auto &f = r->Materials.front()->Floats;
                    if (auto locks = f.find("IndependentLocks"); locks != f.end())
                        item.Locks = locks->second;
                }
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
                item.ShadeStrands = (filtered || (r->Role == "hair" && item.StrandMap.y > 0)) &&
                                    !item.Ornament && item.Locks == 0 && (m.BlendShapes.empty() || r->Role == "hair");
                item.Data.resize(m.VertexCount);
                for (int i = 0; i < m.VertexCount; i++)
                {
                    auto &v = item.Data[i];
                    v.UV = {m.Read(4, i, 0), m.Read(4, i, 1)};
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
                if (m.BlendShapes.empty())
                    std::vector<Vertex>{}.swap(item.Data);
                item.Indices = g.CreateBuffer(UINT(m.IndexBytes.size()), D3D11_BIND_INDEX_BUFFER, m.IndexBytes.data());
                item.Headwear = Head && r->Brim && r->ShadowCasting != 0 && !item.Glow && !item.Translucent;
                Items.push_back(std::move(item));
            }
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
        Constants params{s.LightVP, {camera.Position.x, camera.Position.y, camera.Position.z, 1},
                         {},        {Options.KeyLightMultiplier, 0, float(s.Samples), 0},
                         s.LightVP, {}};
        if (s.Head)
        {
            auto center = s.Head->TransformPoint({0, .49f, 0});
            params.Head = {center.x, center.y, center.z, 1};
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
        auto draw = [&](bool shadow, bool translucent = false, bool glow = false, bool headwear = false)
        {
            ctx->VSSetShader(s.VS.Get(), nullptr, 0);
            ctx->PSSetShader(shadow ? s.DepthPS.Get() : measureParts ? s.CoveragePS.Get() : s.PS.Get(), nullptr, 0);
            ctx->IASetInputLayout(s.Layout.Get());
            std::array<Matrix4x4, 128> matrices{};
            bool sorted = translucent && !glow;
            if (sorted)
                s.SortLayers(camera.View());
            for (size_t slot = 0; slot < (sorted ? s.Layers.size() : s.Items.size()); ++slot)
            {
                auto &item = s.Items[sorted ? s.Layers[slot].Index : slot];
                auto &r = *item.Renderer;
                if ((headwear && !item.Headwear) || item.Glow != glow || (glow && item.FabricResponse.w <= 0) ||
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
                bool builtin = r.Part && r.Part->Prefab.Bundle == "builtin";
                params.Settings.y = item.Ornament                                                                 ? 0.f
                                    : r.Role == "hair" || r.Materials.front()->Floats.contains("IndependentHair") ? 1.f
                                    : r.Role == "face"                     ? (r.Slot == 0 ? 2.f : 4.f)
                                    : r.Role == "body" || r.Role == "head" ? 3.f
                                    : r.Role == "clothes"                  ? (builtin ? 5.f : 6.f)
                                                                           : 0.f;
                params.Settings.z = item.Translucent ? (translucent ? -1.f : 0.f) : float(s.Samples);
                bool dyed = r.Materials.front()->Floats.contains("IndependentHair");
                params.Settings.w = item.FabricMode > 0                                                  ? item.FabricMode
                                    : item.Inlay                                                         ? 4.f
                                    : item.ArmVeil                                                       ? 6.f
                                    : item.Silk                                                          ? 5.f
                                    : r.FrontDrape                                                       ? -1.f
                                    : (r.Role == "head" || (r.Role == "face" && r.Slot == 2)) && builtin ? 2.f
                                    : r.Materials.front()->Floats.contains("IndependentHosiery")          ? 3.f
                                    : builtin && !dyed                                                   ? 1.f
                                                                                                         : 0.f;
                // 布料和饰品的微表面起伏分别计算。折射材质有独立的法线强度。
                float relief = item.NormalScale;
                if (params.Settings.y == 6.f && params.Settings.w != 5.f && params.Settings.w != 38.f &&
                    params.Settings.w != 39.f)
                    relief *= .44f;
                else if (params.Settings.y == 0.f && !item.Reflection && !item.Refraction &&
                         params.Settings.w != 39.f && params.Settings.w != 40.f)
                    relief *= .57f;
                float channels = item.MetallicMap ? 2.f : item.Surface && item.SkinResponse.z == 0 ? 1.f : 0.f;
                params.Surface = {item.Inlay ? .684f : item.Normal ? relief : 0.f,
                                  item.SurfaceChannels ? item.SurfaceChannels : channels, item.Gloss, item.Metal};
                params.Roughness = item.Roughness;
                params.Finish = item.FinishParams;
                params.Emission = item.Emission;
                params.FabricResponse = item.FabricResponse;
                params.Weave = item.Weave;
                params.FabricTint = item.FabricTint;
                params.NailColor = item.NailColor;
                params.SkinResponse = item.SkinResponse;
                params.ScalpSpace = item.ScalpSpace;
                params.Layers = item.Layers;
                params.BindMin = item.BindMin;
                params.BindMax = item.BindMax;
                params.StrandDetailUV = r.StrandDetailUV;
                params.StrandRelief = item.StrandDetail ? r.StrandRelief : Vector4{};
                params.LipResponse = item.LipResponse;
                params.HairSpecular = item.HairSpecular;
                params.StrandResponse = item.StrandResponse;
                params.StrandMap = item.StrandMap;
                params.Flow = item.Flow;
                if (auto &layer = r.GlowLayer)
                {
                    auto scroll = [&](Vector4 uv, float x, float y)
                    {
                        uv.z += std::fmod(r.MaterialTime * x, 1.f);
                        uv.w += std::fmod(r.MaterialTime * y, 1.f);
                        return uv;
                    };
                    auto speed = layer->Speed;
                    params.ColorUV = scroll(layer->ColorUV, speed.x, speed.y);
                    params.MaskUV = scroll(layer->MaskUV, speed.z, speed.w);
                    params.Shape = layer->Shape;
                    params.Shape2 = layer->Shape2;
                    params.Flow.w = layer->Alpha;
                }
                params.Environment = item.Environment;
                params.Sampling = {s.HighResolution ? .5f : 1.f, item.StrandHighlight,
                                   float(item.StrandRidges),
                                   item.Locks};
                ctx->UpdateSubresource(s.Params.Get(), 0, nullptr, &params, 0, 0);
                UINT stride = sizeof(Vertex), offset = 0;
                ctx->IASetVertexBuffers(0, 1, item.Vertices.GetAddressOf(), &stride, &offset);
                ctx->IASetIndexBuffer(item.Indices.Get(),
                                      r.Mesh->IndexSize == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
                ctx->PSSetShaderResources(0, 1, item.Texture->View.GetAddressOf());
                if (!shadow)
                {
                    ID3D11ShaderResourceView *maps[] = {item.Normal ? item.Normal->View.Get() : nullptr,
                                                        item.Surface ? item.Surface->View.Get() : nullptr};
                    ctx->PSSetShaderResources(2, 2, maps);
                    ID3D11ShaderResourceView *detail[] = {item.Finish ? item.Finish->View.Get() : nullptr,
                                                          item.Reflection ? item.Reflection->View.Get() : nullptr,
                                                          item.Refraction ? item.Refraction->View.Get() : nullptr,
                                                          item.GlowMask ? item.GlowMask->View.Get() : nullptr,
                                                        item.GlowRamp ? item.GlowRamp->View.Get() : nullptr};
                    ctx->PSSetShaderResources(6, UINT(std::size(detail)), detail);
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
            draw(true, false, false, true);
        }
        D3D11_VIEWPORT viewport{0, 0, float(width), float(height), 0, 1};
        ctx->RSSetViewports(1, &viewport);
        ctx->OMSetRenderTargets(1, s.ColorTarget.GetAddressOf(), s.DepthTarget.Get());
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
        ID3D11ShaderResourceView *empty[13]{};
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
