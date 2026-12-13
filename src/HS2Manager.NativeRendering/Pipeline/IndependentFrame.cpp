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
    float4 finish;
    float4 emission;
    float4 head;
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
Texture2D finishImage : register(t6);
SamplerState texSampler : register(s0);
SamplerComparisonState shadowSampler : register(s1);

void DepthPS(Fragment f)
{
    clip(diffuse.Sample(texSampler, f.uv).a - (finish.y < 0 ? .48 : max(.001, finish.y)));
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

// 四分之一分辨率的线性光晕。亮部来自本次绘制的模型和灯光，不依赖环境资源。
float4 BrightPS(Background f) : SV_TARGET
{
    float2 uv = .5 + f.ndc * float2(.5, -.5);
    float2 d = surface.xy;
    float3 c = .25 * (diffuse.SampleLevel(texSampler, uv - d, 0).rgb +
                      diffuse.SampleLevel(texSampler, uv + d, 0).rgb +
                      diffuse.SampleLevel(texSampler, uv + d * float2(1,-1), 0).rgb +
                      diffuse.SampleLevel(texSampler, uv + d * float2(-1,1), 0).rgb);
    float energy = dot(c, float3(.23, .66, .11)) * .68 + .32 * max(c.r, max(c.g, c.b));
    return float4(c * smoothstep(.14, .68, energy), 1);
}

float4 SoftPS(Background f) : SV_TARGET
{
    float2 uv = .5 + f.ndc * float2(.5, -.5);
    float2 stepUV = surface.xy;
    float3 blurred = diffuse.SampleLevel(texSampler, uv, 0).rgb * .227027;
    blurred += (diffuse.SampleLevel(texSampler, uv + stepUV * 1.384615, 0).rgb +
                diffuse.SampleLevel(texSampler, uv - stepUV * 1.384615, 0).rgb) * .316216;
    blurred += (diffuse.SampleLevel(texSampler, uv + stepUV * 3.230769, 0).rgb +
                diffuse.SampleLevel(texSampler, uv - stepUV * 3.230769, 0).rgb) * .070270;
    return float4(blurred * surface.z, 1);
}

float Glow(float2 d, float2 center, float2 scale)
{
    float2 q = (d - center) * scale;
    return exp2(-dot(q, q));
}

// 光源固定在独立场景的方向上。每组远景光源在视线离开对应方位时平滑淡出。
float3 Evening(float3 ray)
{
    float3 dir = normalize(ray);
    float2 bearing = dir.xz * rsqrt(max(1e-6, dot(dir.xz, dir.xz)));
    float height = dir.y * 3.17;
    float sky = smoothstep(.13, .62, height + .056 * sin(41 * dir.x + 27 * dir.z));
    float dusk = saturate(.38 - .63 * bearing.x - .11 * bearing.y);
    float3 bg = float3(.00072,.00137,.00179) + float3(.0097,.00172,.00034) * sky * dusk;
    float2 side = float2(dir.z, dir.y) * 3.17 / max(.52, abs(dir.x));
    float bank = smoothstep(.60, .91, abs(bearing.x));
    if (bank > 0)
    {
        float3 light = float3(.04,.0063,.0008);
        float lamps = Glow(side, float2(-1.22,-.37), float2(14,6)) +
                      Glow(side, float2(-.78,-.30), float2(14,6)) +
                      Glow(side, float2(-.42,-.26), float2(13,7)) +
                      .42 * Glow(side, float2(-.20,-.20), float2(15,8));
        float railing = side.y + .62 + .052 * side.x;
        float pier = exp2(-540 * railing * railing);
        bg += bank * (light * (lamps + .60 * Glow(side, float2(1.34,-.05), float2(2.8,13))) +
                      float3(.007,.006,.005) * pier);
    }
    float shore = smoothstep(.6,.9,abs(bearing.y));
    if (shore > 0)
    {
        bool front = bearing.y < 0;
        float2 d = float2(front ? -dir.x : dir.x, dir.y) * 3.17 / max(.52, abs(dir.z));
        // 两排灯及其在地板上的模糊倒影。使用同一组函数，绕到背面时消失点随之改变。
        float2 p = d - (front ? float2(.16, -.035) : float2(1.13, -.065));
        float2 lamp = front ? float2(-.41,.725) : float2(1.55,.50);
        float3 haze = float3(.034,.037,.066) * Glow(p, float2(-.27,-.68), float2(1.54,2.47)) * (front ? 1 : .21);
        haze += float3(.069,.088,.123) * Glow(d, lamp, float2(11,13));
        haze += float3(.008,.012,.020) * Glow(d, lamp - .10, float2(3.9,5.4));
        float trail = p.x + (front ? 1.20 * p.y - .36 : -1.12 * p.y + .24);
        float path = p.y + .20 + (front ? .20 : -.20) * p.x;
        haze += float3(.019,.017,.016) * exp2(-163*trail*trail) * (1-smoothstep(-.16,.12,p.y));
        haze += float3(.006,.006,.008) * exp2(-538*path*path) * (1-smoothstep(-.11,.19,p.y));
        if (front)
        {
            haze += float3(.005,.006,.012) * Glow(d, float2(-1.28,-.72), float2(2,3));
            haze += float3(.055,.053,.041) * Glow(d, float2(.505,-.10), float2(3.1,16));
            haze += float3(.016,.012,.009) * Glow(d, float2(.23,.315), float2(13,11));
            haze += float3(.034,.024,.007) * Glow(d, float2(.60,-.29), float2(17,5));
            haze += float3(.036,.014,.002) * Glow(d, float2(-1.32,-.01), float2(9,15));
            float glows = Glow(d, float2(-1.56,-.66), float2(14,6)) +
                          Glow(d, float2(-1.06,-.58), float2(14,4.8)) +
                          Glow(d, float2(-.76,-.54), float2(16,4.6)) +
                          Glow(d, float2(-.53,-.52), float2(19,4.4)) +
                          Glow(d, float2(-.35,-.91), float2(6,5));
            haze += float3(.068,.069,.108) * glows;
        }
        else
            haze += float3(.068,.075,.111) * Glow(p, float2(.34,-.23), float2(4.5,8.1)) +
                    float3(.06,.064,.079) * Glow(p,float2(.42,-.61),float2(9.5,3.5));
        float reflections = Glow(p, float2(.035,-.40), float2(11,3.85)) +
                        .41 * Glow(p, float2(-.055,-.24), float2(6.8,6));
        haze += float3(.106,.116,.158) * reflections;
        bg += shore * haze;
    }
    return bg;
}

float4 BackPS(Background f) : SV_TARGET
{
    float4 ray = mul(float4(f.ndc, .5, 1), vp);
    float3 dir = ray.xyz / ray.w - eye.xyz;
    float3 bg = Evening(dir);
    // 地面接触阴影与透视相机一致，抬高镜头或放大头像时自动离开画面。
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
    // 近景缩小大范围遮蔽的权重，保留鼻翼和唇缘的局部接触阴影。
    float occlusion = saturate(shade * lerp(.042, .074, smoothstep(6, 16, z)));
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

)hlsl"
                                  R"hlsl(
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

float MaterialAlpha(float opacity)
{
    // 发丝、睫毛和网眼织物先写入不透明部分，余下部分按连续透明度混合。
    // 硬件的 alpha-to-coverage 在多层发片上会重复同一组覆盖掩码，产生规则网点。
    float alpha = settings.z > 1 ? saturate((opacity - .06) * 1.13) : step(.36, opacity);
    if (finish.y >= 0)
    {
        // 只对明确指定阈值的材质裁边。透明底的零值不能变成不透明黑面。
        float threshold = max(.001, finish.y);
        float feather = clamp(fwidth(opacity), .012, .23);
        alpha = settings.z > 1 ? saturate((opacity - threshold) / feather + .5) : step(threshold, opacity);
        alpha *= step(.001, opacity);
    }
    if (settings.z <= 0)
    {
        if (settings.z == 0)
            alpha = step(.93, opacity);
        else
            alpha = opacity >= .93 ? 0 : saturate((opacity - .035) / .91);
    }
    return alpha;
}

float4 CoveragePS(Fragment f) : SV_TARGET
{
    float alpha = MaterialAlpha(diffuse.SampleBias(texSampler, f.uv, -.32).a);
    clip(alpha - .001);
    return float4(tint.rgb, alpha);
}

float4 PS(Fragment f) : SV_TARGET
{
    float4 tex = diffuse.SampleBias(texSampler, f.uv, -.32);
    float alpha = MaterialAlpha(tex.a);
    clip(alpha - .001);
    float3 n = normalize(f.normal);
    float3 v = normalize(eye.xyz - f.world);
    if (dot(n, v) < 0)
        n = -n;
    float3 l = normalize(float3(.31, .54, 1));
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
    float wrap = skin ? .76 : .19;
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
    float faceArea = 0;
    if (skin)
    {
        float value = dot(tex.rgb, float3(.3, .55, .15));
        // 头部包含脖子，颈根和躯干使用同一张图集，面部调色只在妆容区域内过渡。
        float2 uv = f.uv * 1024;
        faceArea = settings.w > 1.5 ? smoothstep(680, 772, uv.x) *
                   (1 - smoothstep(112, 174, abs(uv.y-529))) : 0;
        float3 balance = lerp(float3(.966, 1.212, 1.603), float3(.842, 1.217, 1.397), faceArea);
        albedo = lerp(tex.rgb, value.xxx, .242) * balance * pow(max(tint.rgb, .01), 1.05);
    }
    if (settings.y == 5)
    {
        float strength = saturate((1 - min(tint.r, min(tint.g, tint.b))) * 2.6);
        float gray = dot(tex.rgb, float3(.3, .55, .15));
        albedo = lerp(tex.rgb, gray.xxx * 2.1, strength) * base;
    }
    float4 map = glossImage.Sample(texSampler, f.uv);
    float4 zone = finishImage.Sample(texSampler, f.uv);
    float gloss = finish.x >= 2 ? zone.g : surface.z;
    float metal = (int(finish.x) & 1) ? zone.r : surface.w;
    float extraMetal = (int(finish.x) & 1) ? 1 - zone.a : 0;
    if (surface.y > 0)
    {
        // 配套服饰中的全白金属度图表示保留区域参数。不能让一张白图把所有布料都变成镜面。
        gloss *= lerp(.31, 1, map.a);
        metal *= lerp(.18, 1, map.r);
    }
    gloss = saturate(gloss + finish.w * (1 - gloss) * .48);
    bool fabric = settings.y >= 5 || settings.y == 0;
    float3 pigment = albedo;
    bool accessory = settings.y == 0;
    float strength = smoothstep(.17, .89, metal);
    if (fabric)
    {
        // 导体由有色镜面反射主导。高光保留金属原色，非金属反射以中性色为主。
        float coat = saturate(metal * 1.18);
        albedo *= lerp(1, .35 + .27 * pigment, coat);
    }
    float3 ambient = float3(.113, .132, .19) * (.96 + .18 * n.y);
    float fill = saturate(dot(n, normalize(float3(-.58, .32, .71))));
    // 独立棚灯的背面补光。保持世界坐标中的光位，转动相机时面料不会突然变暗。
    float3 bounceDir = normalize(float3(-.42, .65, -.91));
    float bounce = saturate((dot(n, bounceDir) + wrap) / (1 + wrap));
    ambient += float3(.81, .78, .785) * bounce * (.65 + .35 * settings.x);
    float softbox = saturate(dot(n, v)) * smoothstep(-.78, .76, -v.z);
    ambient += float3(.23, .218, .217) * softbox;
    if (skin)
        ambient += float3(.143, .108, .124) * (.38 + .62 * saturate(dot(n,v)));
    if (fabric)
        ambient += float3(.103, .127, .147) * saturate(dot(n,v));
    // 独立管线的常量 emission.w 保存环境遮蔽强度。直接照明和自发光不受影响。
    float occlusion = 1 - zone.b * emission.w;
    ambient *= occlusion;
    float3 direct = float3(.866, .844, .84) * settings.x * diffuseLight;
    float3 c =
        albedo * ((ambient + .092 * fill) * lerp(.79, 1, visibility) + direct * lerp(skin ? .26 : .04, 1, visibility));
    if (skin)
    {
        // 宽正面柔光和皮肤的漫散射补偿，避免帽檐与刘海投下生硬黑块。
        float facing = saturate(dot(n, v));
        float3 soft = float3(.253, .256, .31) + float3(.21, .218, .22) * facing;
        soft += float3(.060, .107, .108) * (1 - faceArea) * (.49 + .51 * facing);
        c = albedo * (soft + .46 * ambient + direct * (.289 + .236 * visibility)) * lerp(.91, 1, visibility);
        // 脸的下缘与颈部之间有较窄的间隙，在环境光中也会遮挡彼此。
        float3 chinSpace = f.world - head.xyz;
        float neckShadow = exp2(-3.5 * chinSpace.x * chinSpace.x - 3.1 * (chinSpace.z-.18) * (chinSpace.z-.18)) *
                           smoothstep(.79,1.06,-chinSpace.y) * (1-smoothstep(1.08,1.72,-chinSpace.y));
        c *= 1 - head.w * neckShadow * float3(.34,.41,.42);
        c += float3(.025, .007, .009) * (1 - facing);
        if (settings.w > 1.5)
        {
            float2 uv = f.uv * 1024;
            float x = abs(uv.y - 529);
            float nose = exp2(-.010 * x * x - .0033 * (uv.x - 889) * (uv.x - 889));
            float cheek = exp2(-.002 * (x - 51) * (x - 51) - .0014 * (uv.x - 885) * (uv.x - 885));
            float lip = exp2(-.0026 * x * x - .006 * (uv.x - 932) * (uv.x - 932));
            float glow = pow(saturate(dot(n, normalize(v + float3(.1,.2,.5)))), 40);
            float tip = exp2(-.26 * x * x - .20 * (uv.x - 894) * (uv.x - 894));
            c += (.030 * nose + .026 * lip + .007 * cheek) * glow + tip * float3(.263,.251,.269);
            // 正面柔光在颧弓外缘渐暗。遮蔽强度连续变化，避免脸颊出现横向亮带。
            float cheekEdge = smoothstep(33, 94, x) * (1 - smoothstep(91, 126, x)) *
                              (1 - smoothstep(46, 94, abs(uv.x - 881)));
            float malar = exp2(-.0011 * (x - 43) * (x - 43) - .0021 * (uv.x - 888) * (uv.x - 888));
            c = lerp(c, albedo * float3(1.08,1.035,1.064), .44 * malar);
            c *= 1 - float3(.041, .059, .057) * cheek - float3(.069, .067, .082) * cheekEdge;
            float bridge = exp2(-.009 * (x - 13) * (x - 13) - .0019 * (uv.x - 878) * (uv.x - 878));
            c *= 1 - float3(.104, .153, .139) * bridge;
            c *= 1 - float3(.102, .115, .134) * nose;
            float mouth = exp2(-.0019 * x * x - .0038 * (uv.x - 931) * (uv.x - 931));
            c = lerp(c, albedo * float3(.952, .835, .882), .49 * mouth);
            // 唇峰下方朝下的部分接收较少顶光。按弧线平滑衰减，保留原有唇色贴图。
            float lipTop = 919 + .034 * x*x - 1.54 * exp2(-.10 * (x - 4) * (x - 4));
            float bow = smoothstep(lipTop - 3, lipTop + 2, uv.x) * (1 - smoothstep(928,936,uv.x)) *
                        (1 - smoothstep(6,16,x));
            c *= 1 - float3(.062, .125, .128) * bow;
            float seamHeight = 930.65 - 1.1 * exp2(-.057 * (x - 5) * (x - 5));
            float seam = exp2(-.0023 * x * x - 1.42 * (uv.x - seamHeight) * (uv.x - seamHeight));
            c *= 1 - .97 * seam;
            float shadow = exp2(-.0026 * x * x - .035 * (uv.x - 945) * (uv.x - 945));
            c *= 1 - .31 * shadow;
            float nostril = exp2(-.36 * (x - 6.8) * (x - 6.8) - .138 * (uv.x - 900) * (uv.x - 900));
            c *= 1 - float3(.33,.5,.45) * nostril;
            float under = exp2(-.0058 * x * x - .024 * (uv.x - 903) * (uv.x - 903));
            c = lerp(c, albedo * float3(1.12, 1.01, 1.06), under * .46);
            float wing = exp2(-.21 * (x - 10) * (x - 10) - .024 * (uv.x - 895) * (uv.x - 895));
            c *= 1 - float3(.18, .23, .215) * wing;
            // 鼻翼和眼眶在软光照明下仍有轮廓，鼻孔外侧保留柔和的红色散射。
            float arc = 898.9 + .22 * (x-5.9) * (x-5.9);
            float fold = exp2(-.077 * (x-5.9) * (x-5.9) - .58 * (uv.x - arc) * (uv.x - arc));
            fold *= 1 - smoothstep(2.3, 3.8, abs(x-5.9));
            c *= 1 - float3(.37, .53, .47) * fold;
            float alar = exp2(-.040 * (x-7)*(x-7) - .018 * (uv.x-899)*(uv.x-899));
            c *= 1 - float3(.008, .066, .057) * alar;
            // 眼睑内侧散射为暖色。限制范围，眼白和睫毛仍使用自身材质。
            float lid = exp2(-.0019 * (x-36)*(x-36) - .006 * (uv.x-857)*(uv.x-857));
            c = lerp(c, c * float3(1.04, .915, .95) + float3(.057, .020, .018), lid);
            float upper = exp2(-.0027 * (x-36)*(x-36) - .024 * (uv.x-852)*(uv.x-852));
            c = lerp(c, albedo * float3(1.06, .98, 1.06), .32 * upper);
            float lower = exp2(-.0041 * (x-35)*(x-35) - .061 * (uv.x-872)*(uv.x-872));
            c *= 1 - float3(.033, .015, .029) * lower;
            float edge = 864 - .014 * (x-34)*(x-34);
            float liner = exp2(-.003 * (x-36)*(x-36) - .15 * (uv.x-edge)*(uv.x-edge));
            c *= 1 - float3(.23, .37, .32) * liner;
            float waterline = exp2(-.013 * (x-32)*(x-32) - .96 * (uv.x-edge-1.8)*(uv.x-edge-1.8));
            c += waterline * float3(.18, .20, .23) * smoothstep(.41, .83, facing);
            // 唇下暗部和鼻翼只需要柔和的接触阴影。适当填光，让口周圆润过渡到下颌。
            float groove = exp2(-.0034 * x * x - .025 * (uv.x - 949) * (uv.x - 949));
            c = lerp(c, albedo * float3(.97, .995, 1.03), .45 * groove);
            // 下唇的高光集中在向前突起的唇珠，掠射观察时逐渐减弱。细纹在远景自动淡出。
            float ridge = uv.x - 940.35 - .29 * sin(.82 * x);
            float shine = exp2(-.021 * x*x - 1.48 * ridge*ridge) * smoothstep(.24,.82,facing);
            float glint = smoothstep(.46,.96,sin(uv.y*2.71 + sin(uv.y*4.04))) * (1 - smoothstep(.25,.87,fwidth(uv.y)));
            c += shine * (.13 + .29 * glint) * float3(1,.864,.84);
            float vermilion = exp2(-.0044 * x*x - .012 * (uv.x-935)*(uv.x-935));
            c += vermilion * float3(.053, .010, .021) * saturate(3 * (albedo.r - albedo.g));
            float corner = exp2(-.010 * (x-27)*(x-27) - .026 * (uv.x-931.5)*(uv.x-931.5));
            c = lerp(c, albedo * float3(1.04, 1.01, 1.04), .45 * corner);
            float chin = exp2(-.0017 * x*x - .0023 * (uv.x-960)*(uv.x-960));
            // 下颌接收柔和的反射光，避免将颏部烘焙的阴影叠加到动态阴影上。
            c = lerp(c, albedo * float3(1.05, 1.03, 1.12), .49 * chin);
            float neck = smoothstep(314, 353, uv.x) * (1 - smoothstep(422, 457, uv.x)) *
                         smoothstep(24, 43, uv.y) * (1 - smoothstep(55, 93, uv.y));
            c *= 1 - float3(.16,.21,.21) * neck;
        }
    }
)hlsl"
                                  R"hlsl(
    float spec = pow(saturate(dot(h, n)), eyes ? 117 : hair ? 32 : skin ? 48 : lerp(19, 139, gloss));
    float rim = pow(1 - saturate(dot(v, n)), 3) * saturate(dot(n, float3(-.68, .55, -.57)));
    float3 flare = lerp(float3(.93, .95, 1), pigment * 1.16 + .011, saturate(metal * 1.30));
    float skinGloss = .019 + .064 * gloss + .037 * metal;
    float shine = eyes ? .19 : hair ? .023 : skin ? skinGloss : (.009 + .37 * gloss * gloss * gloss + .041 * metal);
    c += rim * float3(.087, .106, .164) + spec * settings.x * shine * flare * visibility;
    if (skin && settings.w == 1)
    {
        float3 r = reflect(-v, n);
        float side = r.x - .13;
        float tall = exp2(-15 * side * side - 2 * (r.y - .15) * (r.y - .15)) * smoothstep(.25, .79, r.z);
        c += tall * float3(.112, .111, .119) * visibility * settings.x * (.22 + .76 * gloss);
    }
    if (fabric)
    {
        // 解析计算棚灯与两侧长条灯的倒影。粗糙表面得到更宽、更柔和的反射。
        float3 r = reflect(-v, n);
        float3 key = normalize(float3(-.51, .54, 1));
        float panel = pow(saturate(dot(r, key)), lerp(6, 23, gloss));
        float back = pow(saturate(dot(r, bounceDir)), lerp(6, 26, gloss));
        float sheen = smoothstep(.09, .89, gloss);
        float strip = pow(saturate(dot(r, normalize(float3(.15, .26, 1)))), 9) * exp2(-11 * (r.y - .16) * (r.y - .16));
        float side = (abs(r.x + .075) - .65);
        float bars = exp2(-side * side * lerp(27, 233, gloss) - 2.9 * r.y * r.y) * smoothstep(-.05, .48, r.z);
        float glancing = pow(1 - saturate(dot(v, n)), 4);
        float polish = (.018 + metal * .18) * (.48 + sheen) + .17 * sheen * sheen;
        float3 studio = float3(1, .97, .92) * (.72 * panel + .35 * back + .32 * strip) +
                        float3(.84, .93, 1) * (1.36 * bars + .35 * glancing);
        c += studio * flare * polish * settings.x * lerp(.39, 1, visibility) * lerp(.78, .37, strength);
        // 镜面角度随着三维法线和视点改变。顶灯、长条形主灯与下方反光板之间留出暗区。
        float reflectance = strength * (accessory ? .98 : .76) * smoothstep(.02, .43, gloss);
        reflectance = lerp(reflectance, strength, saturate(extraMetal * 2.5));
        float band = r.y + .12 * r.z - .08 * r.x;
        float sky = .42 * smoothstep(.04,.88,band) + .068 * smoothstep(-.68,-.1,band);
        float panel1 = exp2(-lerp(13,83,sheen) * (band - .61) * (band - .61)) * (.44 + .56 * saturate(r.z));
        float panel2 = exp2(-lerp(24,109,sheen) * (band + .69) * (band + .69));
        float beam = exp2(-lerp(18,103,sheen) * (r.z - .88) * (r.z - .88)) * (.88 + .12 * r.x);
        float shoulder = .52 * bars + .21 * glancing;
        float3 env = (.032 + sky) + float3(1,.986,.95) * (1.23 * panel1 + .84 * beam + shoulder) +
                     float3(.84,.87,1) * (.48 * panel2 + .21 * back);
        // 饰品的反射方向可能首先遇到头部。用随骨骼移动的椭球估计棚灯的可见面积，
        // 对于朝外或远离人物的反射保留完整的环境光。
        if (accessory && head.w > 0)
        {
            float3 axes = float3(1.23, .86, 1);
            float3 delta = (head.xyz - f.world) * axes;
            float3 ray = normalize(r * axes);
            float along = dot(delta, ray);
            float miss = length(delta - along * ray);
            float blocked = smoothstep(.04,.41,along) * (1 - smoothstep(.98,1.18,miss));
            env = lerp(env, .038, blocked);
        }
        float high = max(pigment.r, max(pigment.g, pigment.b));
        float low = min(pigment.r, min(pigment.g, pigment.b));
        float saturation = (high-low) / max(.035,high);
        float colored = smoothstep(.64, .93, saturation);
        if (accessory)
            env *= lerp(.52 + .95 * smoothstep(.28, .91, env), 1, colored);
        // 扩展染色区的金属表面以灯箱反射为主，离开高光时保留涂层颜色并压暗环境漫反射。
        float3 illuminated = smoothstep(.46, 1.5, env);
        float contrast = saturate(extraMetal * 1.75) * strength;
        env *= lerp(1, .16 + .98 * illuminated, contrast);
        float3 coated = pigment * (env + softbox * .39) * (.75 + .25 * settings.x) * lerp(.53,1,visibility) * occlusion;
        // 金属主光同样使用材质的有色反射率，掠射角才逐渐接近白色。
        float3 fresnel = lerp(pigment, 1, pow(1 - saturate(dot(h,v)), 5));
        float3 highlight = fresnel * pow(saturate(dot(h,n)), 128) * .4 * visibility;
        c = lerp(c, coated + glancing * .048 + highlight, reflectance);
        // 涂层的表面反射与深色底布的颜色分开。前后两侧的柔光箱随视角滑过褶皱。
        if (settings.y == 6 && settings.w >= 0)
        {
            float3 axis = normalize(float3(.24,.36, v.z < 0 ? -1 : 1));
            float lobe = pow(saturate(dot(r,axis)), lerp(6,39,sheen));
            float coat = smoothstep(.10,.56,gloss) * (1 - .62 * strength);
            float3 dielectric = float3(.94,.96,1) * (.13 * lobe + .027 * bars + .013 * glancing);
            c += dielectric * coat * occlusion * lerp(.24,1,visibility) * settings.x;
        }
        if (accessory)
        {
            // 金属中映入的高亮灯箱比漫反射底色更接近光源颜色，暗面保留金属固有色。
            float white = smoothstep(.51,1.6,max(env.x,max(env.y,env.z)));
            c += reflectance * white * (.08 + .09 * sheen) * pigment * occlusion * (1 - colored);
        }

        // 饱和涂层在高亮区保留颜色，不让白色灯带把有色玻璃和刺绣洗成灰白色。
        float chroma = smoothstep(.12, .59, saturation);
        c *= lerp(1, float3(1.21,1.19,1.26) * pow(max(.01, pigment / max(.01,high)),.30),
                  chroma * (accessory ? lerp(.45, .83, colored) : .83));
        if (accessory)
        {
            float enamel = strength * smoothstep(.28, .82, chroma);
            float3 dye = pigment / max(.015,high);
            c *= lerp(1, lerp(.80,.69,colored) * pow(max(dye, .024), lerp(.20,.70,colored)), enamel);
        }
        // 自发光强度是颜色的乘数。材质给出黑色时不能把漫反射底图当作光源。
        // 服饰的打包材质图用 G 通道存发光遮罩，黑色区域仍应照常呈现金属反射和布料底色。
        float emissionMask = surface.y > 0 ? map.g : 1;
        c += finish.z * emission.rgb * pigment * (.31 * emissionMask);
        // 薄纱两面都受光。减弱自投影和镜面色块，保留折叠处的细微明暗与透射色。
        if (settings.y == 6 && (settings.w < 0 || settings.z < 0))
        {
            float transmitted = .77 + .24 * abs(dot(n, l)) + .16 * abs(dot(n, v));
            float3 cloth = pow(max(.0001, pigment), .73) * transmitted * lerp(.80, 1, visibility);
            float amount = settings.w < 0 ? .87 : .77 * smoothstep(.20, .71, max(pigment.r, max(pigment.g, pigment.b)));
            c = lerp(c, cloth, amount);
        }
    }
    if (hair)
    {
        // 浅色发束有较多散射透光。用发丝本身的颜色补偿发片之间的遮挡，保留深发的明暗对比。
        float high = max(albedo.r,max(albedo.g,albedo.b));
        float low = min(albedo.r,min(albedo.g,albedo.b));
        float dyed = smoothstep(.16,.79,(high-low)/max(high,.067));
        float scatter = smoothstep(.07,.47,low) * (1-visibility);
        c += albedo * scatter * .215 * (.54 + .46 * saturate(dot(n,l)));
        c += float3(.0058,.0028,.0042) * (1 - smoothstep(.014,.064,high));
        // 染色发束的散射随通道吸收率变化，避免浅色高光把饱和的发色冲成橙色。
        float chroma = dyed * smoothstep(.09, .48, high);
        c *= 1 - float3(.49,.49,.28) * chroma;
        c += chroma * float3(.001,.0002,.012) * saturate(11 * albedo / max(.01, high));
        c += pow(saturate(1 - dot(n, v)), 2) * (.009 + .025 * albedo) * (.4 + .6 * visibility);
        float highlight = saturate(1 - abs(dot(h, n) - .90) * 7);
        c += float3(.029, .031, .04) * highlight * highlight * visibility * (.31 + albedo);
    }
    if (brows)
        c = settings.w > 1.5 ? albedo * .62 + c * .08 + float3(.008, .003, .004)
                             : albedo * .68 + c * .21 + float3(.024, .010, .014);
    if (eyes)
        c = c * .14 + albedo * .81 + float3(.013, .009, .017);
    if (skin && settings.w == 1)
    {
        float weave = .92 + .08 * sin(6.283 * 167 * (f.uv.x + f.uv.y));
        float3 cloth = tex.rgb * weave * (ambient + .16 * fill + direct * lerp(.08, 1, visibility));
        c = lerp(c, cloth + .006 * spec * visibility, zone.a);
    }
    // 提升亮暗面过渡的对比度。在眼部和皮肤上保留柔和的漫反射。
    if (!skin && !eyes)
        c *= .72 + .37 * smoothstep(.008, .237, max(c.r, max(c.g, c.b)));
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
            Vector4 Surface, Finish{}, Emission{}, Head{};
        };

        struct Item
        {
            std::shared_ptr<NativeSceneRenderer> Renderer;
            std::shared_ptr<GpuTexture> Texture, Normal, Surface, Finish;
            Vector4 FinishParams{0, -1, 0, 0};
            Vector4 Emission{};
            float Gloss = .24f, Metal = 0;
            bool Translucent = false;
            ComPtr<ID3D11Buffer> Vertices, Indices;
            std::vector<Vertex> Data;
            std::vector<float> Weights;
            bool Skinned = false;
            bool Ornament = false;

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
        std::unique_ptr<GpuTexture> Output, HighResolution, Highlights, Horizontal;
        bool Hardware = false;
        std::unique_ptr<GpuDepthSurface> Depth;
        ComPtr<ID3D11Texture2D> Multisampled;
        ComPtr<ID3D11RenderTargetView> ColorTarget;
        ComPtr<ID3D11DepthStencilView> DepthTarget;
        ComPtr<ID3D11BlendState> Coverage, Modulate, Opacity, Screen;
        ComPtr<ID3D11ShaderResourceView> DepthView;
        UINT Samples = 1;
        ComPtr<ID3D11VertexShader> VS, BackVS;
        ComPtr<ID3D11PixelShader> PS, BackPS, DepthPS, ContactPS, ReducePS, BrightPS, SoftPS, CoveragePS;
        ComPtr<ID3D11DepthStencilView> ShadowDepth;
        ComPtr<ID3D11ShaderResourceView> ShadowView;
        ComPtr<ID3D11SamplerState> ShadowSampler;
        Matrix4x4 LightVP{};
        ComPtr<ID3D11InputLayout> Layout;
        ComPtr<ID3D11DepthStencilState> DepthTest, ReadOnlyDepth;
        ComPtr<ID3D11RasterizerState> Raster;
        ComPtr<ID3D11Buffer> Params, Skin;
        std::vector<Item> Items;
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
            Highlights.reset();
            Horizontal.reset();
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
            const int reducedW = (w + 3) / 4, reducedH = (h + 3) / 4;
            if (!Highlights || !Horizontal)
            {
                try
                {
                    for (auto *buffer : {&Highlights, &Horizontal})
                        *buffer = std::make_unique<GpuTexture>(Graphics, reducedW, reducedH, true,
                                                               DXGI_FORMAT_R16G16B16A16_FLOAT, false);
                }
                catch (std::runtime_error const &)
                {
                    if (FAILED(Graphics.Device()->GetDeviceRemovedReason()))
                        throw;
                    Highlights.reset();
                    Horizontal.reset();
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
            float radius = std::max(.62f, h / 720.f);
            pass(*Output, *Highlights, BrightPS.Get(), {1.f / w, 1.f / h, 1, 0});
            pass(*Highlights, *Horizontal, SoftPS.Get(), {radius / reducedW, 0, 1, 0});
            ctx->OMSetBlendState(Screen.Get(), nullptr, 0xffffffff);
            pass(*Horizontal, *Output, SoftPS.Get(), {0, radius / reducedH, .040f, 0});
            ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
            // 宽散射先沿两个方向预滤波，再绘制柔和的第二层。两次合成共用缩小的纹理。
            pass(*Horizontal, *Highlights, SoftPS.Get(), {0, radius / reducedH, 1, 0});
            pass(*Highlights, *Horizontal, SoftPS.Get(), {radius * 2.75f / reducedW, 0, 1, 0});
            ctx->OMSetBlendState(Screen.Get(), nullptr, 0xffffffff);
            pass(*Horizontal, *Output, SoftPS.Get(), {0, radius * 2.75f / reducedH, .026f, 0});
            ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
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
            static auto bright = Compile("BrightPS", "ps_5_0"), soft = Compile("SoftPS", "ps_5_0");
            CheckHResult(
                dev->CreatePixelShader(bright->GetBufferPointer(), bright->GetBufferSize(), nullptr, &BrightPS),
                "独立预览亮部提取");
            CheckHResult(dev->CreatePixelShader(soft->GetBufferPointer(), soft->GetBufferSize(), nullptr, &SoftPS),
                         "独立预览柔光");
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
            over.SrcBlend = D3D11_BLEND_ONE;
            over.DestBlend = D3D11_BLEND_INV_SRC_COLOR;
            over.SrcBlendAlpha = D3D11_BLEND_ZERO;
            over.DestBlendAlpha = D3D11_BLEND_ONE;
            CheckHResult(dev->CreateBlendState(&opacity, &Screen), "独立预览光晕混合");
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
                item.Ornament = !r->Materials.empty() && r->Materials.front()->Floats.contains("IndependentOrnament");
                item.Translucent = (r->Role == "hair" && !item.Ornament) || (r->Role == "face" && r->Slot != 0) ||
                                   (r->Role == "clothes" && !r->FrontDrape && (r->Slot == 5 || r->Slot == 6)) ||
                                   (!r->Materials.empty() && r->Materials.front()->Floats.contains("IndependentHair"));
                item.Texture = upload(r->Diffuse);
                item.Normal = upload(r->NormalMap, true);
                item.Surface = upload(r->SurfaceMap, true);
                item.Finish = upload(r->FinishMap, true);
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
                    if (r->Part->Prefab.Bundle != "builtin" && r->Role != "hair")
                    {
                        if (f.contains("_Glossiness"))
                            item.Gloss = std::clamp(std::lerp(item.Gloss, f.at("_Glossiness"), .33f), 0.f, 1.f);
                        if (f.contains("_Metallic"))
                            item.Metal = std::clamp(std::lerp(item.Metal, f.at("_Metallic"), .29f), 0.f, 1.f);
                        auto mode = f.find("_Mode");
                        if (mode != f.end() && (mode->second == 2 || mode->second == 3))
                            item.Translucent = true;
                        // 部分随卡薄纱着色器只声明渲染队列和透明系数，没有标准材质的 _Mode。
                        if (r->Role == "clothes" && mode == f.end() && f.contains("_AlphaEx") &&
                            (r->Materials.front()->Queue >= 2900 || (f.contains("_Cutoff") && f.at("_Cutoff") < .1f)))
                            item.Translucent = true;
                        if (f.contains("IndependentVeil") && f.contains("IndependentCutoff") &&
                            (mode == f.end() || mode->second == 0))
                            item.Translucent = true;
                    }
                    if (f.contains("IndependentGloss"))
                        item.Gloss = f.at("IndependentGloss");
                    if (f.contains("IndependentMetal"))
                        item.Metal = f.at("IndependentMetal");
                    item.Emission.w =
                        f.contains("_OcclusionStrength") ? std::clamp(f.at("_OcclusionStrength"), 0.f, 1.f) : .79f;
                    if (item.Finish && r->Role != "body" && !f.contains("IndependentOcclusionOnly"))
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
                    if (f.contains("IndependentExtraGloss"))
                        item.FinishParams.w = f.at("IndependentExtraGloss");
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
            auto queue = [](const Item &item)
            {
                auto &mats = item.Renderer->Materials;
                int value = mats.empty() ? -1 : mats.front()->Queue;
                return value >= 0 ? value : (item.Translucent ? 3000 : 2000);
            };
            std::stable_sort(Items.begin(), Items.end(),
                             [&](auto &a, auto &b)
                             {
                                 return queue(a) < queue(b);
                             });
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
        return DrawFrame(camera, width, height, false);
    }

    std::map<std::string, size_t> IndependentFrame::MeasureParts(NativeRenderCamera camera, int width, int height)
    {
        auto &s = *state_;
        auto &target = DrawFrame(camera, width, height, true);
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
                static auto mask = Compile("CoveragePS", "ps_5_0");
                CheckHResult(g.Device()->CreatePixelShader(mask->GetBufferPointer(), mask->GetBufferSize(), nullptr,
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
        }
        auto draw = [&](bool shadow, bool translucent = false)
        {
            ctx->VSSetShader(s.VS.Get(), nullptr, 0);
            ctx->PSSetShader(shadow ? s.DepthPS.Get() : measureParts ? s.CoveragePS.Get() : s.PS.Get(), nullptr, 0);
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
                params.Settings.w = r.FrontDrape                                                         ? -1.f
                                    : (r.Role == "head" || (r.Role == "face" && r.Slot == 2)) && builtin ? 2.f
                                    : builtin && !dyed                                                   ? 1.f
                                                                                                         : 0.f;
                params.Surface = {item.Normal ? .57f : 0.f, item.Surface ? 1.f : 0.f, item.Gloss, item.Metal};
                params.Finish = item.FinishParams;
                params.Emission = item.Emission;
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
                    ID3D11ShaderResourceView *finish = item.Finish ? item.Finish->View.Get() : nullptr;
                    ctx->PSSetShaderResources(6, 1, &finish);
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
        if (!measureParts)
            ctx->Draw(3, 0);
        ID3D11ShaderResourceView *empty[7]{};
        ctx->PSSetShaderResources(0, 7, empty);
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
        if (Options.UseGameBackground && !measureParts)
            s.Bloom(params);
        return *s.Output;
    }
}
