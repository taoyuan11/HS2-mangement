#include "Pipeline/IndependentFrame.h"
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>

namespace hs2
{
    namespace
    {
        // 顶点常驻显存，逐帧仅更新骨骼矩阵。表情变化时再更新对应网格的局部形变。
        constexpr char shader[] = R"hlsl(
cbuffer View : register(b0)
{
    row_major float4x4 vp;
    float4 eye;
    float4 tint;
    float4 settings;
    row_major float4x4 lightVP;
    float4 surface;
};

cbuffer Skin : register(b1)
{
    row_major float4x4 bones[128];
};

struct Input
{
    float3 p : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
    float4 weights : BLENDWEIGHT;
    uint4 indices : BLENDINDICES;
};

struct Fragment
{
    float4 p : SV_POSITION;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
};

Fragment VS(Input v)
{
    Fragment f;
    float4x4 skin = bones[v.indices.x] * v.weights.x + bones[v.indices.y] * v.weights.y +
                    bones[v.indices.z] * v.weights.z + bones[v.indices.w] * v.weights.w;
    f.world = mul(float4(v.p, 1), skin).xyz;
    f.normal = mul(float4(v.normal, 0), skin).xyz;
    f.p = mul(float4(f.world, 1), vp);
    f.uv = v.uv;
    return f;
}

Texture2D diffuse : register(t0);
Texture2D<float> depthImage : register(t1);
Texture2D normalImage : register(t2);
Texture2D glossImage : register(t3);
SamplerState texSampler : register(s0);
SamplerComparisonState shadowSampler : register(s1);

void DepthPS(Fragment f)
{
    clip(diffuse.Sample(texSampler, f.uv).a - .48);
}

struct Background
{
    float4 p : SV_POSITION;
    float2 ndc : TEXCOORD0;
};

Background BackVS(uint index : SV_VertexID)
{
    Background f;
    f.ndc = float2((index << 1) & 2, index & 2) * 2 - 1;
    f.p = float4(f.ndc, 0, 1);
    return f;
}

// 高清缓冲使用 sRGB 视图，四个子像素读成线性颜色再合并。
float4 ReducePS(Background f) : SV_TARGET
{
    int3 p = int3(int2(f.p.xy) * 2, 0);
    return .25 * (diffuse.Load(p) + diffuse.Load(p + int3(1, 0, 0)) + diffuse.Load(p + int3(0, 1, 0)) +
                  diffuse.Load(p + int3(1, 1, 0)));
}

float4 BackPS(Background f) : SV_TARGET
{
    float2 uv = f.ndc;
    float2 d = float2(uv.x * surface.x, uv.y - .03);
    float sky = exp2(-1.98 * dot(d, d));
    float pool = exp2(-4.3 * (d.x * d.x + 2.5 * (d.y + .69) * (d.y + .69)));
    float3 bg = float3(.0012, .0024, .0037) + float3(.019, .025, .034) * sky + float3(.050, .048, .050) * pool;
    // 地面接触阴影与透视相机一致，抬高镜头或放大头像时自动离开画面。
    float4 ray = mul(float4(f.ndc, .5, 1), vp);
    float3 dir = ray.xyz / ray.w - eye.xyz;
    if (dir.y < -.00001 && eye.y > 0)
    {
        float3 plane = eye.xyz - dir * (eye.y / dir.y);
        float2 delta = float2(abs(plane.x) - 1.f, plane.z - .5);
        float shadow = .67 * exp2(-2. * dot(delta * float2(1.3, .68), delta * float2(1.3, .68)));
        shadow += .20 * exp2(-.18 * dot(plane.xz, plane.xz));
        bg *= 1 - shadow;
    }
    return float4(bg, 1);
}

Texture2DMS<float> multiZ : register(t4);
Texture2D<float> singleZ : register(t5);

float ViewDepth(int2 pixel)
{
    float raw = surface.w > 1 ? multiZ.Load(pixel, 0) : singleZ.Load(int3(pixel, 0));
    return surface.x / max(1e-8, raw + surface.y);
}

float Horizon(int2 pixel, float z, int2 offset, float unit)
{
    float delta = z - ViewDepth(pixel + offset);
    float radius2 = dot(float2(offset), float2(offset)) * unit * unit;
    return delta * rsqrt(max(1e-9, radius2 + delta * delta)) * saturate(1 - abs(delta) * 1.62);
}

// 在屏幕深度上成对取样，斜面相互抵消，只给接缝、衣褶及发丝下的凹处增加局部遮蔽。
float4 ContactPS(Background f) : SV_TARGET
{
    int2 pixel = int2(f.p.xy);
    float z = ViewDepth(pixel);
    clip(eye.w * .9998 - z);
    float unit = surface.z * z;
    float radius = clamp(.235 / max(unit, 1e-5), 4, 86);
    float shade = 0;
    static const float2 rays[6] = {float2(1, 0), float2(.866, .5),  float2(.5, .866),
                                   float2(0, 1), float2(-.5, .866), float2(-.866, .5)};
    [unroll] for (int i = 0; i < 6; ++i)
    {
        float2 ray = rays[i];
        float a = -1, b = -1;
        [unroll] for (int j = 0; j < 3; ++j)
        {
            int2 offset = int2(round(ray * max(1.25, radius * (j == 0 ? .105 : j == 1 ? .41 : 1))));
            a = max(a, Horizon(pixel, z, offset, unit));
            b = max(b, Horizon(pixel, z, -offset, unit));
        }
        shade += max(a + b - .09, 0);
    }
    float occlusion = saturate(shade * .105);
    return float4(1 - occlusion * float3(.55, .595, .63), 1);
}

float Visibility(float3 p, float3 n, float cosL)
{
    float4 lightSpace = mul(float4(p + n * (.008 + .017 * (1 - saturate(cosL))), 1), lightVP);
    float2 uv = lightSpace.xy * float2(.5, -.5) + .5;
    float z = lightSpace.z + .00020;
    float value = 0;
    static const float2 disk[12] = {float2(.10, -.25),  float2(-.33, .04), float2(.22, .36),  float2(.47, -.25),
                                    float2(-.34, -.52), float2(-.22, .66), float2(.67, .27),  float2(-.78, -.26),
                                    float2(.34, -.86),  float2(.28, .81),  float2(-.77, .54), float2(.94, -.04)};
    [unroll] for (int i = 0; i < 12; ++i) value +=
        depthImage.SampleCmpLevelZero(shadowSampler, uv + disk[i] * (2.95 / 2048.), z);
    return value * (1. / 12.);
}

float3 PerturbNormal(Fragment f, float3 n)
{
    float4 bump = normalImage.Sample(texSampler, f.uv);
    // Unity DXT5nm 的 X 位于透明通道，普通法线图的 A 为 1。
    float2 slope = float2(bump.x * bump.a, bump.y) * 2 - 1;
    float3 dp1 = ddx(f.world), dp2 = ddy(f.world);
    float2 duv1 = ddx(f.uv), duv2 = ddy(f.uv);
    float3 a = cross(dp2, n), b = cross(n, dp1);
    float3 t = a * duv1.x + b * duv2.x;
    float3 u = a * duv1.y + b * duv2.y;
    float factor = rsqrt(max(1e-12, max(dot(t, t), dot(u, u))));
    return normalize(n + (t * slope.x + u * slope.y) * factor * surface.x);
}

float4 PS(Fragment f) : SV_TARGET
{
    float4 tex = diffuse.SampleBias(texSampler, f.uv, -.32);
    // 发丝、睫毛和网眼织物先写入不透明部分，余下部分按连续透明度混合。
    // 硬件的 alpha-to-coverage 在多层发片上会重复同一组覆盖掩码，产生规则网点。
    float alpha = settings.z > 1 ? saturate((tex.a - .06) * 1.13) : step(.36, tex.a);
    if (settings.z <= 0)
    {
        if (settings.z == 0)
            alpha = step(.93, tex.a);
        else
            alpha = tex.a >= .93 ? 0 : saturate((tex.a - .035) / .91);
    }
    clip(alpha - .001);
    float3 n = normalize(f.normal);
    float3 v = normalize(eye.xyz - f.world);
    if (dot(n, v) < 0)
        n = -n;
    float3 l = normalize(float3(.50, .82, .95));
    float3 h = normalize(v + l);
    bool hair = settings.y == 1, eyes = settings.y == 2, skin = settings.y == 3;
    bool brows = settings.y == 4;
    float visibility = eye.w > 0 ? Visibility(f.world, n, dot(n, l)) : 1;
    if (surface.x > 0)
        n = PerturbNormal(f, n);
    if (settings.z < 0 && settings.y >= 5)
    {
        // 半透明纱线掠射时的光程更长，减少袜子轮廓透出背景的亮边。
        alpha = 1 - pow(1 - alpha, 1 / max(.26, abs(dot(n, v))));
    }
    float wrap = skin ? .48 : .13;
    float diffuseLight = saturate((dot(n, l) + wrap) / (1 + wrap));
    float3 base = pow(max(tint.rgb, .008), 2.0);
    float3 albedo = tex.rgb * base;
    if (hair)
    {
        float strand = sqrt(dot(tex.rgb, float3(.25, .62, .13)));
        albedo = settings.w > 0 ? base * (.16 + 1.25 * strand) : tex.rgb * base;
    }
    if (brows)
        albedo = base * (.46 + .8 * tex.r);
    if (eyes)
        albedo = tex.rgb;
    if (skin)
    {
        float value = dot(tex.rgb, float3(.3, .55, .15));
        float3 balance = float3(1.018, 1.285, 1.545);
        albedo = lerp(tex.rgb, value.xxx, .35) * balance * pow(max(tint.rgb, .01), 1.05);
    }
    if (settings.y == 5)
    {
        float strength = saturate((1 - min(tint.r, min(tint.g, tint.b))) * 2.6);
        float gray = dot(tex.rgb, float3(.3, .55, .15));
        albedo = lerp(tex.rgb, gray.xxx * 2.1, strength) * base;
    }
    float4 map = glossImage.Sample(texSampler, f.uv);
    float gloss = surface.y > 0 ? lerp(surface.z, map.a, .40) : surface.z;
    float metal = surface.y > 0 ? lerp(surface.w, map.r, .63) * .58 : surface.w * .52;
    float3 ambient = float3(.113, .132, .19) * (.96 + .18 * n.y);
    float fill = saturate(dot(n, normalize(float3(-.58, .32, .71))));
    // 独立棚灯的背面补光。保持世界坐标中的光位，转动相机时面料不会突然变暗。
    float3 bounceDir = normalize(float3(-.42, .65, -.91));
    float bounce = saturate((dot(n, bounceDir) + wrap) / (1 + wrap));
    ambient += float3(.49, .46, .465) * bounce * (.65 + .35 * settings.x);
    float3 direct = float3(.866, .844, .84) * settings.x * diffuseLight;
    float3 c =
        albedo * ((ambient + .092 * fill) * lerp(.79, 1, visibility) + direct * lerp(skin ? .26 : .04, 1, visibility));
    float spec = pow(saturate(dot(h, n)), eyes ? 117 : hair ? 32 : skin ? 48 : lerp(19, 130, gloss));
    float rim = pow(1 - saturate(dot(v, n)), 3) * saturate(dot(n, float3(-.68, .55, -.57)));
    float3 flare = lerp(float3(.93, .95, 1), albedo, metal);
    float shine = eyes ? .74 : hair ? .105 : skin ? .025 : (.01 + .46 * gloss * gloss * gloss + .05 * metal);
    c += rim * float3(.135, .175, .238) + spec * settings.x * shine * flare * visibility;
    if (settings.y >= 5)
    {
        // 宽柔光箱在光滑织物上的反射，同时保留凹褶的细小高光。
        float3 r = reflect(-v, n);
        float3 key = normalize(float3(-.51, .54, 1));
        float panel = pow(saturate(dot(r, key)), lerp(6, 23, gloss));
        float back = pow(saturate(dot(r, bounceDir)), lerp(6, 26, gloss));
        float sheen = smoothstep(.17, .96, gloss);
        float strip = pow(saturate(dot(r, normalize(float3(.15, .37, 1)))), 9) * exp2(-133 * (r.y - .34) * (r.y - .34));
        c += ((.187 * panel + .25 * strip) * lerp(.28, 1, visibility) + .098 * back) * sheen * flare * settings.x;
    }
    if (hair)
    {
        float highlight = saturate(1 - abs(dot(h, n) - .90) * 7);
        c += float3(.065, .075, .095) * highlight * highlight * visibility * (.6 + albedo);
    }
    if (eyes)
        c = c * .67 + albedo * .36;
    // 提升亮暗面过渡的对比度。在眼部和皮肤上保留柔和的漫反射。
    if (!skin && !eyes)
        c *= .68 + .38 * smoothstep(.008, .237, max(c.r, max(c.g, c.b)));
    float3 excess = max(0, c - .69);
    c = min(c, .69) + excess / (1 + excess * 3.23);
    return float4(c, alpha);
}
)hlsl";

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
            float Weights[4]{};
            uint32_t Indices[4]{};
        };

        struct Constants
        {
            Matrix4x4 VP;
            Vector4 Eye, Tint, Settings;
            Matrix4x4 LightVP;
            Vector4 Surface;
        };

        struct Item
        {
            std::shared_ptr<NativeSceneRenderer> Renderer;
            std::shared_ptr<GpuTexture> Texture, Normal, Surface;
            float Gloss = .24f, Metal = 0;
            bool Translucent = false;
            ComPtr<ID3D11Buffer> Vertices, Indices;
            std::vector<Vertex> Data;
            std::vector<float> Weights;
            bool Skinned = false;

            void UpdateShapes(GraphicsDevice &graphics)
            {
                auto &r = *Renderer;
                auto data = DeformMesh(*r.Mesh, r.BlendWeights);
                for (size_t i = 0; i < Data.size(); ++i)
                {
                    Data[i].Position = data.Positions.at(i);
                    Data[i].Normal = data.Normals.at(i);
                }
                graphics.Context()->UpdateSubresource(Vertices.Get(), 0, nullptr, Data.data(), 0, 0);
                Weights = r.BlendWeights;
            }
        };
    }

    struct IndependentFrame::State
    {
        GraphicsDevice &Graphics;
        std::unique_ptr<GpuTexture> Output, HighResolution;
        bool Hardware = false;
        std::unique_ptr<GpuDepthSurface> Depth;
        ComPtr<ID3D11Texture2D> Multisampled;
        ComPtr<ID3D11RenderTargetView> ColorTarget;
        ComPtr<ID3D11DepthStencilView> DepthTarget;
        ComPtr<ID3D11BlendState> Coverage, Modulate, Opacity;
        ComPtr<ID3D11ShaderResourceView> DepthView;
        UINT Samples = 1;
        ComPtr<ID3D11VertexShader> VS, BackVS;
        ComPtr<ID3D11PixelShader> PS, BackPS, DepthPS, ContactPS, ReducePS;
        ComPtr<ID3D11DepthStencilView> ShadowDepth;
        ComPtr<ID3D11ShaderResourceView> ShadowView;
        ComPtr<ID3D11SamplerState> ShadowSampler;
        Matrix4x4 LightVP{};
        ComPtr<ID3D11InputLayout> Layout;
        ComPtr<ID3D11DepthStencilState> DepthTest, ReadOnlyDepth;
        ComPtr<ID3D11RasterizerState> Raster;
        ComPtr<ID3D11Buffer> Params, Skin;
        std::vector<Item> Items;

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
            static auto reducePS = Compile("ReducePS", "ps_5_0");
            CheckHResult(
                dev->CreatePixelShader(reducePS->GetBufferPointer(), reducePS->GetBufferSize(), nullptr, &ReducePS),
                "独立预览缩小着色器");
            static auto contactPS = Compile("ContactPS", "ps_5_0");
            CheckHResult(
                dev->CreatePixelShader(contactPS->GetBufferPointer(), contactPS->GetBufferSize(), nullptr, &ContactPS),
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
            static auto depthPS = Compile("DepthPS", "ps_5_0"), backVS = Compile("BackVS", "vs_5_0"),
                        backPS = Compile("BackPS", "ps_5_0");
            CheckHResult(
                dev->CreatePixelShader(depthPS->GetBufferPointer(), depthPS->GetBufferSize(), nullptr, &DepthPS),
                "独立阴影着色器");
            CheckHResult(dev->CreateVertexShader(backVS->GetBufferPointer(), backVS->GetBufferSize(), nullptr, &BackVS),
                         "独立背景顶点着色器");
            CheckHResult(dev->CreatePixelShader(backPS->GetBufferPointer(), backPS->GetBufferSize(), nullptr, &BackPS),
                         "独立背景像素着色器");
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = desc.Height = 2048;
            desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
            desc.Format = DXGI_FORMAT_R32_TYPELESS;
            desc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
            ComPtr<ID3D11Texture2D> shadow;
            CheckHResult(dev->CreateTexture2D(&desc, nullptr, &shadow), "独立阴影贴图");
            D3D11_DEPTH_STENCIL_VIEW_DESC depth{};
            depth.Format = DXGI_FORMAT_D32_FLOAT;
            depth.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
            CheckHResult(dev->CreateDepthStencilView(shadow.Get(), &depth, &ShadowDepth), "独立阴影深度");
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = DXGI_FORMAT_R32_FLOAT;
            view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            view.Texture2D.MipLevels = 1;
            CheckHResult(dev->CreateShaderResourceView(shadow.Get(), &view, &ShadowView), "独立阴影视图");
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
            auto direction = XMVector3Normalize(XMVectorSet(.50f, .82f, .95f, 0));
            auto light = XMVectorAdd(center, XMVectorScale(direction, 26));
            XMStoreFloat4x4(&LightVP, XMMatrixLookAtRH(light, center, XMVectorSet(0, 1, 0, 0)) *
                                          XMMatrixOrthographicRH(extent, extent, 52, 1));
        }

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
                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"BLENDINDICES", 0, DXGI_FORMAT_R32G32B32A32_UINT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0}};
            CheckHResult(dev->CreateInputLayout(input, UINT(std::size(input)), vs->GetBufferPointer(),
                                                vs->GetBufferSize(), &Layout),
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
            Params = g.CreateBuffer(sizeof(Constants), D3D11_BIND_CONSTANT_BUFFER);
            Skin = g.CreateBuffer(128 * sizeof(Matrix4x4), D3D11_BIND_CONSTANT_BUFFER);
            Lighting(scene);
            std::unordered_map<const GpuTextureData *, std::shared_ptr<GpuTexture>> textures;
            auto upload = [&](const std::shared_ptr<const GpuTextureData> &image,
                              bool optional = false) -> std::shared_ptr<GpuTexture>
            {
                if (!image)
                    return {};
                if (auto it = textures.find(image.get()); it != textures.end())
                    return it->second;
                auto &tex = textures[image.get()];
                if (!optional && image->Format == 4 && image->Width > 1 && image->Height > 1 &&
                    image->Bytes.size() >= size_t(image->Width) * image->Height * 4)
                {
                    tex = std::make_shared<GpuTexture>(g, image->Width, image->Height, false,
                                                       DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, true, D3D11_FILTER_ANISOTROPIC,
                                                       4);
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
                item.Translucent = r->Role == "hair" || (r->Role == "face" && r->Slot != 0) ||
                                   (r->Role == "clothes" && (r->Slot == 5 || r->Slot == 6)) ||
                                   (!r->Materials.empty() && r->Materials.front()->Floats.contains("IndependentHair"));
                item.Texture = upload(r->Diffuse);
                item.Normal = upload(r->NormalMap, true);
                item.Surface = upload(r->SurfaceMap, true);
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
                    if (f.contains("IndependentGloss"))
                        item.Gloss = f.at("IndependentGloss");
                    if (f.contains("IndependentMetal"))
                        item.Metal = f.at("IndependentMetal");
                }
                item.Skinned = r->Source.Skinned && !m.BindPoses.empty();
                if (item.Skinned && (m.BindPoses.size() > 128 || r->Bones.size() != m.BindPoses.size()))
                    throw std::runtime_error("独立模型骨骼数量不符");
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
                        }
                }
                item.Vertices = g.CreateBuffer(UINT(sizeof(Vertex) * m.VertexCount), D3D11_BIND_VERTEX_BUFFER);
                item.UpdateShapes(g);
                if (m.BlendShapes.empty())
                    std::vector<Vertex>{}.swap(item.Data);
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
            s.Resize(width, height);
        auto &target = s.HighResolution ? *s.HighResolution : *s.Output;
        width = target.Width();
        height = target.Height();
        auto ctx = g.Context();
        auto bg = Options.Background.value_or(Vector4{.073f, .087f, .108f, 1});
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
        auto draw = [&](bool shadow, bool translucent = false)
        {
            ctx->VSSetShader(s.VS.Get(), nullptr, 0);
            ctx->PSSetShader(shadow ? s.DepthPS.Get() : s.PS.Get(), nullptr, 0);
            ctx->IASetInputLayout(s.Layout.Get());
            std::array<Matrix4x4, 128> matrices{};
            for (auto &item : s.Items)
            {
                auto &r = *item.Renderer;
                if ((translucent && !item.Translucent) || !r.Visible() || (shadow && r.ShadowCasting == 0) ||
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
                params.Eye.w = r.ReceiveShadows ? 1.f : 0.f;
                bool builtin = r.Part && r.Part->Prefab.Bundle == "builtin";
                params.Settings.y = r.Role == "hair" || r.Materials.front()->Floats.contains("IndependentHair") ? 1.f
                                    : r.Role == "face"                     ? (r.Slot == 0 ? 2.f : 4.f)
                                    : r.Role == "body" || r.Role == "head" ? 3.f
                                    : r.Role == "clothes"                  ? (builtin ? 5.f : 6.f)
                                                                           : 0.f;
                params.Settings.z = item.Translucent ? (translucent ? -1.f : 0.f) : float(s.Samples);
                params.Settings.w = builtin ? 1.f : 0.f;
                params.Surface = {item.Normal ? .57f : 0.f, item.Surface ? 1.f : 0.f, item.Gloss, item.Metal};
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
        D3D11_VIEWPORT viewport{0, 0, float(width), float(height), 0, 1};
        ctx->RSSetViewports(1, &viewport);
        ctx->OMSetRenderTargets(1, s.ColorTarget.GetAddressOf(), s.DepthTarget.Get());
        if (Options.UseGameBackground)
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
        ctx->PSSetSamplers(1, 1, s.ShadowSampler.GetAddressOf());
        draw(false);
        ctx->OMSetDepthStencilState(s.ReadOnlyDepth.Get(), 0);
        ctx->OMSetBlendState(s.Opacity.Get(), nullptr, 0xffffffff);
        draw(false, true);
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
        ctx->Draw(3, 0);
        ID3D11ShaderResourceView *empty[6]{};
        ctx->PSSetShaderResources(0, 6, empty);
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
        return *s.Output;
    }
}
