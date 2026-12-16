cbuffer View : register(b0)
{
    row_major float4x4 vp;
    float4 eye;
    float4 tint;
    float4 settings;
    row_major float4x4 lightVP;
    float4 surface; // 法线强度、通道排列、光泽、金属度
    float4 roughness; // 粗糙度范围、法线绿通道编码、表面反射模式
    float4 finish;
    float4 emission;
    float4 head;
    float4 fabricResponse;
    float4 weave; // 不透明织物、光泽混合、透光强度、主光比例
    float4 fabricTint;
    float4 nailColor;
    float4 skinResponse;
    float4 lipResponse;
    float4 hairSpecular;
    float4 environment; // 反射强度、折射或第二反射强度、材质类型、相对折射率
    float4 sampling; // 输出像素比例、发片高光强度、法线与遮蔽重建的发丝、独立发束
    float4 strandResponse; // 纯遮罩、发厚、裁切阈值、鬓发压入量
    float4 flow, colorUV, maskUV;
    float4 strandMap; // 横排图集、彩绘后发或分束图、前发层（正为衔接层，负为原发片）、独立发丝遮罩
    float4 shape, shape2; // 发光层的亮度、对比度、透明度权重、颜色权重
    row_major float4x4 headwearVP;
    float4 scalpSpace;
    float4 layers; // MOD 明确指定的剔除方式、混合模式和深度写入。缺省为 -1。
    float4 bindMin, bindMax; // 试验程序的同槽绑定范围，w 分别记录槽位、是否有有效范围。
    float4 strandDetailUV, strandRelief; // 细节法线坐标、强度、编码、遮蔽图和覆盖模式。
    float4 emissiveUV, emissiveColor;
    row_major float4x4 skylightVP;
    float4 clothUV[2], clothRelief[2], clothMaskUV, clothChannels;
    float4 strandOcclusionUV;
    float4 facetColor, facetRim; // 切面边缘色和强度、偏置、指数、色彩倍率
    float4 keyDirection, backDirection;
    row_major float4x4 fiberVP;
    float4 fiberGrid; // 投影分辨率、深度范围、像素宽度
    float4 cornea; // 高光颜色、类型（0 已烘焙，1 独立反光，2 作者贴图）
    float4 hairReflection; // 发环开关、材质控制、边缘反射指数、原始发片材质
    float4 normalUV;
    float4 hairBayer; // 有序覆盖开关、抖动强度、各向异性强度、对比度
    float4 clothResponse[2]; // 细节层的金属度、遮蔽强度和对比度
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
    float drape : TEXCOORD1;
    float4 tangent : TANGENT;
};

struct Fragment
{
    float4 p : SV_POSITION;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float drape : TEXCOORD3;
    float3 bindPosition : TEXCOORD4;
    float4 tangent : TEXCOORD5;
};

Fragment VS(Input v)
{
    Fragment f;
    float4x4 skin = bones[v.indices.x] * v.weights.x + bones[v.indices.y] * v.weights.y +
                    bones[v.indices.z] * v.weights.z + bones[v.indices.w] * v.weights.w;
    f.world = mul(float4(v.p, 1), skin).xyz;
    f.normal = mul(float4(v.normal, 0), skin).xyz;
    f.tangent = float4(mul(float4(v.tangent.xyz, 0), skin).xyz, v.tangent.w);
    if (v.tangent.w != 0 && (roughness.w > 0 || surface.y == 4))
    {
        // 蒙皮矩阵含非均匀缩放，用余子式变换法线，切线随镜像变号。
        float3 x = skin[0].xyz, y = skin[1].xyz, z = skin[2].xyz;
        float3 yz = cross(y, z);
        float det = dot(x, yz);
        if (abs(det) > 1.e-6)
        {
            f.normal = normalize(v.normal.x * yz + v.normal.y * cross(z, x) + v.normal.z * cross(x, y)) * sign(det);
            f.tangent.w *= sign(det);
        }
    }
    f.p = mul(float4(f.world, 1), vp);
    f.uv = v.uv;
    f.drape = v.drape;
    f.bindPosition = v.p;
    if (settings.y == 2 && cornea.w > 0)
    {
        // 每个眼球刚性绑定一条视线骨骼。切换到眼睛自身的坐标系，转头和眼球注视都改变反光。
        f.bindPosition = normalize(skin[2].xyz);
        f.tangent.xyz = normalize(skin[0].xyz);
    }
    return f;
}

Texture2D diffuse : register(t0);
Texture2D<float> depthImage : register(t1);
Texture2D normalImage : register(t2);
Texture2D glossImage : register(t3);
Texture2D finishImage : register(t6);
TextureCube reflectedLight : register(t7);
TextureCube transmittedLight : register(t8);
Texture2D flowImage : register(t9);
Texture2D glowRamp : register(t10);
Texture2D<float> headwearDepth : register(t11);
Texture2D strandDetail : register(t12);
Texture2D<float> skylightDepth : register(t13);
Texture2D clothFirst : register(t14);
Texture2D clothSecond : register(t15);
Texture2D clothMask : register(t16);
Texture2D strandOcclusion : register(t17);
Texture2D<float> fiberFront : register(t18);
Texture2D<float4> fiberDensity : register(t19);
Texture2D<float> ornamentDepth : register(t20);
Texture2D<float4> fiberAbsorption : register(t21);
SamplerState normalSampler : register(s6);
SamplerState strandOcclusionSampler : register(s5);
SamplerState clothFirstSampler : register(s3);
SamplerState clothSecondSampler : register(s4);
SamplerState strandSampler : register(s2);
SamplerState texSampler : register(s0);
SamplerComparisonState shadowSampler : register(s1);

float StrandAlpha(float opacity, float2 uv)
{
    if (settings.y == 1 && strandMap.z < 0)
    {
        // 同色发束重叠时先合并发片中段的覆盖率，在最后一段逐渐收尖。
        float q = frac(uv.y);
        float fiber = sin(155.71*uv.x)+.3*cos(570*uv.x+q*2);
        float profile = smoothstep(.54,.862,q)*(1-.93*smoothstep(.848,.997,q));
        opacity = lerp(opacity,1,.91*profile*saturate(1-.54*fiber));
    }
    return opacity;
}

// 发束光密度在网格的切线空间中定义。镜像 UV 和横放的发片仍使用原图的发轴方向。
// 沿发束法线与透明度同时采样。根据纹理足迹逐步减少会产生闪烁的细纹。
float FiberSample(float2 uv, float2 strandUV)
{
    float across = strandUV.x;
    float along = strandUV.y;
    float width = fwidth(across);
    float longWave = (1 - smoothstep(.003, .014, width)) * sin(302*across + 1.1*sin(23*across+along));
    float fineWave = (1 - smoothstep(.0005, .0035, width)) * cos(1055*across + .38*sin(37*along));
    float phase = .052 * longWave + .043 * fineWave;
    if (surface.x > 0)
    {
        float4 ridge = normalImage.SampleBias(normalSampler, uv * normalUV.xy + normalUV.zw, -.38);
        float4 mean = normalImage.SampleBias(normalSampler, uv * normalUV.xy + normalUV.zw, 2.17);
        float2 slope = float2(ridge.x * ridge.a - mean.x * mean.a, ridge.y - mean.y);
        float crossSlope = strandMap.x > 0 ? slope.y : slope.x;
        phase += .95 * clamp(crossSlope, -.37, .29);
    }
    return clamp(phase, -.39, .32);
}

// 每个输出像素覆盖多根小于一像素的纤维。有序子采样同时用于覆盖度和穿过缝隙的次级反射。
// 透射量随覆盖度、发轴方向和法线细节变化，完全透明的 UV 岛不参与。
float StrandSample(float2 pixel)
{
    uint2 cell = uint2(pixel * sampling.x) & 1;
    return cell.y == 0 ? (cell.x == 0 ? .375 : .625) : (cell.x == 0 ? .875 : .125);
}

float FiberTransmission(Fragment f, float variation)
{
    float fine = diffuse.SampleBias(texSampler, f.uv, -.44).a;
    float wide = diffuse.SampleBias(texSampler, f.uv, 2.25).a;
    // 密度间隙越宽，来自后层的反射越多。以双层吸收近似估计穿过发丝的光量。
    float sampleDepth = StrandSample(f.p.xy);
    float optical = exp2(2.8 * sampleDepth);
    // 覆盖测试只保留本层最靠近观察者的发丝。厚束内层仍然有透射，
    // 稀疏区域的间隙已由后层参与着色，不对空白部分重复补光。
    float through = strandRelief.w > 1 ? 0 : strandRelief.w > 0 ? .87 * smoothstep(.13, .78, wide) : 1;
    float transmitted = (2.98 - optical) * (.147 * through);
    float density = saturate(wide * 6);
    float slope = variation * .22 + (fine - wide) * .088;
    return clamp(transmitted * density + slope, -.53, .42);
}

float StrandCoverage(float opacity)
{
    if (strandRelief.w > 0)
        return opacity;
    if (hairBayer.x > 0)
    {
        // 厚度改变纤维的光程，保留原图里的细孔和独立发梢。
        float density = saturate((opacity - .28 * strandResponse.z) / max(.01, 1 - .28 * strandResponse.z));
        float fiber = 1 - pow(1 - density, 1 + 1.65 * strandResponse.y);
        float sheet = smoothstep(.022, .193, opacity);
        return lerp(fiber, sheet, .86 * strandResponse.y);
    }
    if (strandResponse.x > 0)
        opacity = pow(saturate(opacity), .83);
    float thick = strandResponse.y;
    if (thick <= 0)
        return opacity;
    float threshold = .57 * strandResponse.z;
    float edge = smoothstep(.009, max(.012,threshold+.073), opacity);
    float dense = lerp(pow(saturate(opacity), .26), edge, .875);
    return lerp(opacity, dense, thick);
}

// 不透明面料的灰度区域用于织纹和阴影。保留透明孔洞和轮廓覆盖，消除实体布面漏光。
float ClothCoverage(float opacity)
{
    return settings.y == 6 && (settings.w == 0 || settings.w == 36) && weave.x > 0 ? saturate(opacity * 1.82) : opacity;
}

// 高分辨率模式的覆盖率与彩色通道必须采同一级纹理，尤其是细丝、镂空和饰边。
float GarmentBias()
{
    if (settings.y == 1 && strandMap.y > 0 && sampling.w == 0)
        return .26;
    if (settings.y == 4 && settings.w == 2)
        return -1.22;
    // 用投影纹素的大小选择颜色层级。对不透明服装和装饰保留纹理原有的刺绣、
    // 拼缝和色区，避免将粗糙度或金属度贴图当成降低颜色分辨率的理由。
    if (settings.y == 6 || settings.y == 0)
    {
        float detail = settings.y == 6 ? -.59 : -.38;
        if (settings.w == 37)
            detail = -.74;
        return lerp(detail, 0, saturate(2 * (1 - sampling.x)));
    }
    return settings.y == 1 ? .1 : -.32;
}

float TaperBundle(float4 tex, Fragment f)
{
    if (settings.y == 1 && sampling.w > 0)
    {
        // 独立发束以 UV 的纵向表示发根到发尾的距离，内层保持密度，外层逐束收尖。
        float t = f.uv.y;
        float a = 6.2831853 * (f.uv.x + .027 * sin(6*t) * sin(6.2831853*f.uv.x));
        float bands = .53*sin(a*17 + 1.45*cos(a*9-t)) + .51*sin(a*62-t);
        float fine = .45*cos(a*107+.29*t) + .38*cos(a*233+2.8*t);
        float taper = saturate(.81 + .37*sin(a*9+2*t) + .18*(bands+.24*fine));
        float warm = smoothstep(.036,.162,tex.r-tex.g);
        tex.a *= lerp(1,taper,smoothstep(.66,.925,t)*(1-.26*warm));
        tex.a *= 1 - .84*(1-.27*warm)*smoothstep(.687,.97,t);
        if (sampling.w == 2 && f.drape > 0)
        {
            // 发束根部完全遮盖，额前的主束和补在其间的细发逐渐透光，共用相同的深度与颜色轮廓。
            float streaks = sin(a * 9 + .51 * cos(a * 7));
            float density = .61 + .57 * bands + .29 * fine + .25 * streaks + .17 * sin(a * 3 + .14 * t);
            float openness = .94 * smoothstep(.302, .612, t) * f.drape;
            float layer = saturate(density - .24 * t) * lerp(.51, .58, smoothstep(.31, .79, t));
            tex.a *= lerp(1, layer, openness);
        }
    }
    return tex.a;
}

void DepthPS(Fragment f)
{
    float opacity = StrandAlpha(TaperBundle(diffuse.Sample(texSampler, f.uv),f),f.uv);
    if (settings.y == 1)
        opacity = StrandCoverage(opacity);
    if (settings.y == 0 && settings.w == 10)
        opacity = saturate((opacity - .403) * 4 + .5);
    clip(ClothCoverage(opacity) - (finish.y < 0 ? .48 : max(.001, finish.y)));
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

// 在显示空间估计织物和发束的局部对比度。场景着色、光晕和最终 sRGB 写入保持线性。
float3 ToDisplay(float3 x)
{
    return lerp(x * 12.92, 1.055 * pow(max(x, .000001), 1. / 2.4) - .055, step(.0031308, x));
}

float3 FromDisplay(float3 x)
{
    return lerp(x / 12.92, pow(max(0, (x + .055) / 1.055), 2.4), step(.04045, x));
}

float3 PixelRing(float2 uv, float radius)
{
    float2 t = surface.xy * radius;
    float2 q = float2(t.x, -t.y);
    float2 lo = surface.xy * .5, hi = 1 - lo;
    float3 taps = diffuse.SampleLevel(texSampler, clamp(uv + t, lo, hi), 0).rgb +
                  diffuse.SampleLevel(texSampler, clamp(uv - t, lo, hi), 0).rgb +
                  diffuse.SampleLevel(texSampler, clamp(uv + q, lo, hi), 0).rgb +
                  diffuse.SampleLevel(texSampler, clamp(uv - q, lo, hi), 0).rgb;
    return ToDisplay(taps * .25);
}

float4 LensPS(Background f) : SV_TARGET
{
    float2 uv = f.p.xy * surface.xy;
    float3 p = ToDisplay(diffuse.Load(int3(int2(f.p.xy), 0)).rgb);
    float3 fine = PixelRing(uv, .5), mid = PixelRing(uv, 1.3), wide = PixelRing(uv, 3.8);
    float y = dot(p, float3(.26, .65, .09));
    float spread = max(max(p.r, p.g), p.b) - min(min(p.r, p.g), p.b);
    float chroma = smoothstep(.12, .7, spread / (y + .08));
    float dark = 1 - smoothstep(.15, .6, y);
    float3 detail = abs(p - fine), volume = abs(fine - mid);
    float3 contrast = max(.5 * (detail + volume), .35 * abs(p - wide));
    float energy = max(max(contrast.x, contrast.y), contrast.z);
    float hard = smoothstep(.025, .152, energy);
    float gentle = smoothstep(.002, .08, energy);

    // 区分染料的细纹和强反差轮廓。暗部保留灰阶，亮边抑制过冲。
    float response = -.002926 + .00285 * chroma + .109494 * (1 - smoothstep(.012, .061, y)) -
                     .036301 * gentle + .087856 * hard;
    float3 result = p + (1 - p) * p * response;
    result -= .004752 * (1 - smoothstep(.024, .22, p));
    result += .011781 * smoothstep(.05, .50, p);
    result += (p - fine) * (.0268604 * chroma - .116759 * hard) - .058086 * (p - mid) * dark;
    result += (.025812 * (fine - mid) - .007514 * (mid - wide)) * hard;
    result -= .072956 * detail * dark + .053404 * abs(fine - wide);
    return float4(FromDisplay(saturate(result)), 1);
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
    // 限制最亮表面向外散射的能量，保留深色衣料上较窄的彩色反光。
    if (surface.w == 0)
    {
        float chroma = (max(c.r,max(c.g,c.b))-min(c.r,min(c.g,c.b))) / max(.015,energy);
        float tint = smoothstep(.04,.68,chroma);
        float soft = 1 - smoothstep(.05,.56,energy);
        float hot = smoothstep(.44,.89,energy);
        c *= .90 * (1 + .12*soft + .174*tint - .057*hot);
        // 中间调的高饱和反光在散射层衰减更快。保留低亮区域与最亮的直射光。
        float middle = smoothstep(.014, .17, energy) - smoothstep(.41, .82, energy);
        c *= 1 - .008 * middle;
        float spread = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
        c *= 1 - .032 * middle * smoothstep(.01, .58, spread / max(.015, energy));
        c *= 1 - .013 * middle * smoothstep(.31, .62, c.b / (.01 + c.r + c.g + c.b));
    }
    else
        c *= 1 + .022 * (1-smoothstep(.035,.33,energy));
    float scatter = 1.36 - .814 * smoothstep(.41, .93, energy);
    return float4(c * (surface.w > 0 ? 1 : scatter * smoothstep(.012, .216, energy)), 1);
}

float4 SoftPS(Background f) : SV_TARGET
{
    float2 uv = .5 + f.ndc * float2(.5, -.5);
    float2 stepUV = surface.xy;
    if (surface.w > 0)
        return float4(diffuse.SampleLevel(texSampler, uv, 0).rgb * surface.z, 1);
    float3 blurred = diffuse.SampleLevel(texSampler, uv, 0).rgb * .227027;
    blurred += (diffuse.SampleLevel(texSampler, uv + stepUV * 1.384615, 0).rgb +
                diffuse.SampleLevel(texSampler, uv - stepUV * 1.384615, 0).rgb) * .316216;
    blurred += (diffuse.SampleLevel(texSampler, uv + stepUV * 3.230769, 0).rgb +
                diffuse.SampleLevel(texSampler, uv - stepUV * 3.230769, 0).rgb) * .070270;
    return float4(blurred * surface.z, 1);
}

// 独立的傍晚水岸。用视线方向决定岸线、天际线和灯光所在方位，
// 道路、反光与水面的光柱各用一条有宽度和斜率的光带表示。
float PierLight(float2 xy, float2 center, float2 spread, float slope)
{
    float2 q = xy - center;
    q.y -= slope * q.x;
    q *= spread;
    return exp2(-dot(q, q));
}

float3 SkyLight(float3 code)
{
    float3 x = saturate(code * (1.0 / 255.0));
    return lerp(x / 12.92, pow(max(0, (x + .055) / 1.055), 2.4), step(.04045, x));
}

float3 BankHaze(float2 xy, float3 twilight, float3 mist, float3 water, float3 sunset, float4 shape,
                float phase, float warmth, float4 light, float4 nearWave, float4 farWave, float2 detail)
{
    float ridge = shape.x + shape.y * xy.x + shape.z * sin(5.2 * xy.x + phase) +
                  shape.w * sin(13 * xy.x - 1.7 * phase);
    float4 q = xy.x * float4(2.14, 5.9, 9.3, 13.7);
    ridge += dot(nearWave, cos(q)) + dot(farWave, sin(q));
    ridge += dot(detail, float2(cos(18.4*xy.x), sin(18.4*xy.x)));
    float sky = smoothstep(-.095, .113, xy.y - ridge);
    float2 illumination = lerp(light.xy, light.zw, smoothstep(-1.3, 1.44, xy.x));
    warmth *= max(.02, lerp(illumination.x, illumination.y, smoothstep(.42, 1.16, xy.y)));
    float surface = 1 - smoothstep(-.69, .042, xy.y);
    return SkyLight(lerp(lerp(mist, water, surface), twilight + sunset * warmth, sky));
}

float3 Walkway(float2 p)
{
    float3 haze = BankHaze(p, float3(.021415, 3.566, 3.5501), float3(.039426, 4.6572, 4.7342),
                           float3(.047123, 7.6256, 12.061), float3(15.361, 2.3823, .0091577),
                           float4(.27908, .05267, .015945, -.011464), 0, smoothstep(-.65, 1.05, p.x),
                           float4(1.4675, .096045, 1.5782, .67677), float4(-.063524, .01676, .053941, .0021061),
                           float4(.084849, -.025047, -.057937, -.018405), float2(-.0088883, .0085293));
    haze += float3(.050985, .074267, .10249) * PierLight(p, float2(-.39035, .71612), float2(12.389, 15.696), .065065);
    haze += float3(.00074354, .0022761, .002931) * PierLight(p, float2(-.56386, .4871), float2(2.0699, 2.8), .30629);
    haze += float3(.017733, .013435, .0073611) * PierLight(p, float2(-.41875, .046801), float2(6.2532, 13.644), -.46301);
    haze += float3(.027089, .017189, .0177) * PierLight(p, float2(.22659, .30818), float2(19.501, 17.715), -.042103);
    haze += float3(.018198, .0019694, .00052818) * PierLight(p, float2(1.2272, -.0050531), float2(19.56, 18.497), .073897);
    haze += float3(.016518, .011437, .0040094) * PierLight(p, float2(.92219, -.18182), float2(7.1858, 21.838), -.37028);
    haze += float3(.0011155, .0024969, .0048243) * PierLight(p, float2(1.3401, -.28335), float2(2.6909, 7.8471), -.23821);
    haze += float3(.056157, .054902, .088366) * PierLight(p, float2(-.44663, -.61947), float2(7.7464, 10.07), .0056763);
    haze += float3(.029029, .029307, .045968) * PierLight(p, float2(-.21347, -.86453), float2(10.264, 12.303), .34928);
    haze += float3(.024851, .0237, .033226) * PierLight(p, float2(-.19314, -.49946), float2(6.4357, 10.896), .42906);
    haze += float3(.0039895, .0028946, .0010101) * PierLight(p, float2(.89225, -.50082), float2(1.0002, 6.0594), -.59479);
    haze += float3(.0018933, .0033813, .0025596) * PierLight(p, float2(.10662, -.32758), float2(2.3382, 23.171), -.34493);
    haze += float3(.0048612, .0063214, .00948) * PierLight(p, float2(-1.0885, -.048826), float2(1.4311, 16.531), .034403);
    haze += float3(.0073101, .0051393, .0026197) * PierLight(p, float2(-.12707, -.81451), float2(1.6749, 4.45), .030133);
    haze += float3(.023297, .021155, .023249) * PierLight(p, float2(-1.4424, -.67587), float2(1.0732, 8.6141), .26494);
    haze += float3(.0038584, .0042242, .0047106) * PierLight(p, float2(1.235, -.13552), float2(1.8079, 21.39), -.096462);
    haze += float3(.073121, .076127, .064439) * PierLight(p, float2(.47387, -.14054), float2(4.0392, 18.253), .10094);
    haze += float3(.0029378, .0060823, .0083971) * PierLight(p, float2(.25836, .18), float2(10.623, 9.4563), -.24963);
    haze += float3(.024782, .02043, .0040567) * PierLight(p, float2(.59865, -.35174), float2(17.662, 5.0722), -.077376);
    haze += float3(.064982, .018493, .00083699) * PierLight(p, float2(-1.2872, -.019865), float2(12.301, 20.231), -.14345);
    haze += float3(.062702, .058007, .099895) * PierLight(p, float2(-1.5447, -.68851), float2(12.96, 6.8585), .34857);
    haze += float3(.061884, .060244, .1022) * PierLight(p, float2(-1.0572, -.55962), float2(14.382, 7.8908), .15407);
    haze += float3(.041567, .042349, .075499) * PierLight(p, float2(-.74465, -.52952), float2(15.929, 6.7394), .076608);
    haze += float3(.037955, .03872, .059109) * PierLight(p, float2(-.51903, -.45059), float2(20.776, 8.6165), -.039986);
    haze += float3(.11797, .11352, .16798) * PierLight(p, float2(-.35527, -.98531), float2(5.2345, 5.3211), -.59397);
    haze += float3(.034691, .032736, .056806) * PierLight(p, float2(-.11474, -.28943), float2(9.6166, 12.012), .36312);
    haze += float3(.008957, .008472, .011822) * PierLight(p, float2(-.62363, -.8077), float2(4.1507, 14.44), .47425);
    haze += float3(.094239, .11065, .14645) * PierLight(p, float2(.19278, -.26113), float2(6.9346, 11.224), -.073213);
    haze += float3(.12036, .12075, .16924) * PierLight(p, float2(.21863, -.56924), float2(11.682, 4.2447), -.22891);
    haze += float3(.0040791, .0061776, .0093419) * PierLight(p, float2(-.032641, -.061933), float2(10.58, 21.213), .042626);
    haze += float3(.0040777, .003978, .0042328) * PierLight(p, float2(-.3093, -.11543), float2(8.9859, 13.304), -.60407);
    haze += float3(.014632, .0080112, .01163) * PierLight(p, float2(-.43749, .58332), float2(5.9192, 8.2645), .040593);
    haze += float3(.028962, .0087306, .0015498) * PierLight(p, float2(.24552, -.031619), float2(12.583, 9.287), -.30155);
    haze += float3(.0092765, .0078498, .01231) * PierLight(p, float2(-1.4232, -.90028), float2(3.9251, 13.34), .16649);
    haze += float3(.016907, .016174, .016143) * PierLight(p, float2(-1.4452, -1.1677), float2(1.3615, 5.2497), -.16063);
    haze += float3(.021504, .020118, .027835) * PierLight(p, float2(-1.0296, -.82137), float2(6.5874, 10.682), .32512);
    haze += float3(.015421, .0098447, .0020984) * PierLight(p, float2(.34403, -.070683), float2(3.4731, 24.793), -.087223);
    haze += float3(.001801, .0027237, .003025) * PierLight(p, float2(-.5399, -.25604), float2(8.2277, 15.175), -.66652);
    haze += float3(.0079587, .0090038, .0064928) * PierLight(p, float2(1.0904, -.40732), float2(2.1732, 11.68), -.79896);
    haze += float3(.029735, .024619, .020239) * PierLight(p, float2(.27364, -.4793), float2(6.9898, 8.785), -.35081);
    haze += float3(.012901, .012413, .019031) * PierLight(p, float2(.066985, -.55287), float2(9.3626, 5.1829), -.181);
    haze += float3(.020534, .029695, .040723) * PierLight(p, float2(.45521, -.10659), float2(7.4051, 26.898), -.027383);
    haze += float3(.0079214, .0068693, .006929) * PierLight(p, float2(-.46831, -.43622), float2(1.6728, 18.752), .087065);
    return haze;
}

float3 FarShore(float2 p)
{
    float3 haze = BankHaze(p, float3(9.8107, 6.6786, 3.8149), float3(.018472, 1.9584, 3.1171),
                           float3(.030139, 5.0251, 6.3866), float3(8.3025, .11236, 1.6095),
                           float4(.62004, -.021211, -.0011632, -.0011208), 1, smoothstep(-.65, 1.05, p.x),
                           float4(1.3718, 1.8046, .18985, .35992), float4(.067005, -.0039345, .028632, -.0015412),
                           float4(-.0061251, -.019575, .0064714, -.017675), float2(-.0015073, -.012546));
    haze += float3(.04035, .038974, .052739) * PierLight(p, float2(1.5685, .47614), float2(13.107, 12.049), .10123);
    haze += float3(.0013798, .0055284, .0087581) * PierLight(p, float2(1.5452, .31139), float2(3.8107, 5.3371), .15615);
    haze += float3(.0065947, .0076854, .0088586) * PierLight(p, float2(1.3122, -.48432), float2(1.7033, 3.1693), .22632);
    haze += float3(.0042141, .0051499, .0056972) * PierLight(p, float2(-.19302, -.20514), float2(.99636, 23.949), .18972);
    haze += float3(.015531, .016066, .015705) * PierLight(p, float2(1.3999, -.10758), float2(3.399, 14.46), .47594);
    haze += float3(.10547, .1171, .16362) * PierLight(p, float2(1.106, -.2991), float2(9.0497, 5.6907), -.63787);
    haze += float3(.040674, .041525, .053725) * PierLight(p, float2(1.3883, -.23378), float2(3.108, 15.214), -.23654);
    haze += float3(.083897, .083508, .10928) * PierLight(p, float2(1.5482, -.87169), float2(9.6348, 3.7888), .29523);
    haze += float3(.012805, .011961, .015594) * PierLight(p, float2(.25516, -.54114), float2(2.9755, 11.191), .91001);
    haze += float3(.001011, .002592, .0075487) * PierLight(p, float2(.50648, -.17439), float2(2.5393, 9.7581), .26442);
    haze += float3(.00061156, .0029201, .0033559) * PierLight(p, float2(.3668, -.40709), float2(2.7468, 2.8222), .65235);
    haze += float3(.0066731, .013652, .022541) * PierLight(p, float2(1.0993, .1611), float2(9.4091, 14.671), .40147);
    haze += float3(.017043, .0094743, .0011937) * PierLight(p, float2(-1.7309, -.39653), float2(16.444, 10.397), -.1148);
    haze += float3(.08531, .088665, .12698) * PierLight(p, float2(1.6057, -.49483), float2(3.9536, 6.8823), .12386);
    haze += float3(.014885, .017327, .015963) * PierLight(p, float2(1.0481, -.127), float2(8.0746, 16.668), -.088109);
    haze += float3(.00059796, .00050997, .00060142) * PierLight(p, float2(-1.2771, .099022), float2(3.9493, 25.966), .029015);
    haze += float3(.00031064, .00063759, .0013056) * PierLight(p, float2(-.53527, -.51908), float2(2.6848, 7.5458), .30833);
    haze += float3(.0069869, .009083, .0093233) * PierLight(p, float2(1.2986, -.001479), float2(9.7206, 19.819), .014009);
    haze += float3(.024809, .034892, .073735) * PierLight(p, float2(1.2915, -.22203), float2(9.9658, 9.8303), -.26347);
    haze += float3(.049336, .047052, .071143) * PierLight(p, float2(1.6753, -.98147), float2(9.4245, 7.3658), -.36952);
    haze += float3(.0036407, .0040796, .0047982) * PierLight(p, float2(.88769, -.66319), float2(10.86, 32.374), .90546);
    return haze;
}

float3 Dock(float2 p)
{
    float3 haze = BankHaze(p, float3(7.6323, 4.4169, 1.916), float3(.12464, 3.5581, 1.8821),
                           float3(.045845, 3.8731, 3.8106), float3(11.072, 1.8081, .012159),
                           float4(.20328, .017685, .064162, .011071), 2, 1 - smoothstep(-1.35, 1.2, p.x),
                           float4(1.2298, .89333, 1.4098, 2.2392), float4(.036894, -.025022, -.029914, -.010746),
                           float4(-.053465, .010734, -.028676, .018312), float2(-.0064518, .0099275));
    haze += float3(.057674, .0068255, .00012311) * PierLight(p, float2(-1.2574, -.39713), float2(16.726, 10.558), .094858);
    haze += float3(.068703, .0097183, .00011256) * PierLight(p, float2(-.81538, -.3561), float2(18.598, 8.0457), .017257);
    haze += float3(.036488, .0052583, 9.7114e-05) * PierLight(p, float2(-.48979, -.25372), float2(19.168, 5.8932), -.24539);
    haze += float3(.021326, .0042529, 7.3765e-05) * PierLight(p, float2(-.25961, -.21693), float2(22.061, 11.922), -.01133);
    haze += float3(.0059535, .00063636, 5.3917e-05) * PierLight(p, float2(-.91488, -.05487), float2(2.3196, 22.001), .054953);
    haze += float3(.0025965, .00046861, 2.0161e-05) * PierLight(p, float2(-.13865, .0097896), float2(3.8575, 26.504), .11939);
    haze += float3(.0053181, .0010614, 8.6833e-05) * PierLight(p, float2(1.3464, .0059323), float2(1.945, 7.544), -.31402);
    haze += float3(.022918, .0026535, 6.2919e-05) * PierLight(p, float2(.17408, -.17914), float2(14.717, 11.257), .17788);
    haze += float3(.0086331, .0011722, 1.9489e-05) * PierLight(p, float2(-.11165, -.18024), float2(21.968, 15.307), -.068522);
    haze += float3(.0082542, .00062262, 2.7636e-05) * PierLight(p, float2(-.79188, -.04231), float2(7.7689, 20.353), -.38283);
    haze += float3(.014919, .0021258, 1.9385e-05) * PierLight(p, float2(-1.2517, -.034572), float2(12.42, 20.248), .01633);
    haze += float3(.055743, .0048054, 5.3538e-05) * PierLight(p, float2(1.6738, -.079657), float2(7.8171, 10.883), -.26846);
    haze += float3(.012538, .002002, 2.8274e-05) * PierLight(p, float2(1.0248, -.021484), float2(6.6535, 15.583), .1861);
    haze += float3(.021044, .002258, .0003154) * PierLight(p, float2(-.8306, .0068953), float2(15.83, 17.131), .26173);
    haze += float3(.013133, .0025497, .00032845) * PierLight(p, float2(-1.2369, .085193), float2(12.789, 17.194), .28091);
    haze += float3(.035536, .01074, 3.1372e-05) * PierLight(p, float2(1.3033, .0072516), float2(11.66, 19.603), .064703);
    haze += float3(.0046938, .0042884, .0035162) * PierLight(p, float2(.036198, -.61716), float2(.1797, 24.773), -.048418);
    return haze;
}

float3 Causeway(float2 p)
{
    float3 haze = BankHaze(p, float3(.11174, 5.2041, 5.2579), float3(.034783, 4.0011, 4.1408),
                           float3(.074919, 4.2309, 11.016), float3(2.015, 1.5361, 1.5361),
                           float4(.44971, .0783, .0022438, .036599), 3, smoothstep(-.65, 1.05, p.x),
                           float4(.7, .95, 1.3, 1.6), float4(.011598, -.003644, -.00091848, -.0063189),
                           float4(-.011648, .024048, -.012358, .00069998), float2(.0058672, -.0065341));
    haze += float3(.011078, .0037544, .00029763) * PierLight(p, float2(-.72511, -.032909), float2(6.7592, 33.581), .050052);
    haze += float3(.0071291, .0046329, .00030405) * PierLight(p, float2(-1.0576, -.0093863), float2(15.46, 18.625), .0049249);
    haze += float3(.032907, .0086422, .00014986) * PierLight(p, float2(-.94791, -.024825), float2(19.798, 29.637), -.091472);
    haze += float3(.01407, .0050145, .00019988) * PierLight(p, float2(-.53114, -.054637), float2(33.632, 14.786), -.010821);
    haze += float3(.019629, .0070153, 9.999e-05) * PierLight(p, float2(-.48927, -.043672), float2(25.178, 14.246), -.0042835);
    haze += float3(.044528, .038813, .00092682) * PierLight(p, float2(-1.2396, -.38068), float2(5.5924, 14.208), -.065167);
    haze += float3(.10061, .10294, .15893) * PierLight(p, float2(-.74401, -.43682), float2(19.653, 9.5867), -.08988);
    haze += float3(.12045, .13255, .16566) * PierLight(p, float2(-.68367, -.50693), float2(5.4564, 10.357), -.1496);
    haze += float3(.069551, .080455, .10994) * PierLight(p, float2(-.36933, -.48093), float2(13.061, 8.1721), .0062145);
    haze += float3(.12281, .15302, .18787) * PierLight(p, float2(-.33853, -.66012), float2(13.126, 5.0279), .0011459);
    haze += float3(.029, .031, .035) * PierLight(p, float2(-.7, -.795), float2(1.63, 16), .21);
    haze += float3(.16242, .15755, .29418) * PierLight(p, float2(-.50111, -.89663), float2(.58564, 7.0354), -.4391);
    haze += float3(.049333, .055373, .080594) * PierLight(p, float2(-.8817, -.60953), float2(12.08, 12.125), .40578);
    haze += float3(.019, .022, .037) * PierLight(p, float2(-.718, -.722), float2(3.2, 36), .24);
    haze += float3(.016039, .0039717, .00010531) * PierLight(p, float2(-.62165, -.17184), float2(6.895, 42.619), .50016);
    haze += float3(.00064049, .0010627, .00031026) * PierLight(p, float2(-.50524, -.1896), float2(2.8993, 11.788), .3977);
    return haze;
}

float3 WaterFront(float3 ray)
{
    float3 dir = normalize(ray);
    float shore = smoothstep(.565, .873, abs(dir.z) * rsqrt(max(1e-6, dot(dir.xz, dir.xz))));
    float3 glow = 0;
    if (shore > 0)
    {
        bool nearBank = dir.z < 0;
        float2 p = float2(nearBank ? -dir.x : dir.x, dir.y) * 3.17 / max(.45, abs(dir.z));
        glow = shore * (nearBank ? Walkway(p) : FarShore(p));
    }
    if (shore < 1)
    {
        float2 p = dir.zy / max(.45, abs(dir.x));
        glow += (1 - shore) * (dir.x < 0 ? Dock(3.17 * p) : Causeway(p));
    }
    return glow;
}

float4 BackPS(Background f) : SV_TARGET
{
    float4 ray = mul(float4(f.ndc, .5, 1), vp);
    float3 dir = ray.xyz / ray.w - eye.xyz;
    float3 bg = .97 * WaterFront(dir);
    // 地面接触阴影与透视相机一致，抬高镜头或放大头像时自动离开画面。
    if (dir.y < -.00001 && eye.y > 0)
    {
        float3 plane = eye.xyz - dir * (eye.y / dir.y);
        float2 delta = float2(abs(plane.x) - 1.f, plane.z - .5);
        float shadow = .19 * exp2(-2. * dot(delta * float2(1.3, .68), delta * float2(1.3, .68)));
        shadow += .2 * exp2(-.18 * dot(plane.xz, plane.xz));
        bg *= 1 - .53 * shadow;
    }
    return float4(bg, 1);
}

Texture2DMS<float> multiZ : register(t4);
Texture2D<float> singleZ : register(t5);

float ViewDepth(int2 pixel)
{
    float raw = surface.w > 1 ? multiZ.Load(pixel, 0) : singleZ.Load(int3(pixel, 0));
    // 反向深度的清屏值为零。远近平面跨度较大时，反投影后的空背景会落在远平面以内。
    return raw > 0 ? surface.x / max(1e-8, raw + surface.y) : eye.w;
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
    float occlusion = saturate(shade * lerp(.044, .078, smoothstep(6, 16, z)));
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


// 直接光与局部环境光分开。根据遮挡物到接收面的距离扩展半影，缩小耳后和鬓角的间隙。
float OverheadShade(float3 world, float3 normal)
{
    float4 p = mul(float4(world + .012 * normal, 1), skylightVP);
    float2 uv = p.xy * float2(.5, -.5) + .5;
    float edge = max(abs(p.x),abs(p.y));
    if (edge >= .998)
        return 0;
    float frontDepth = skylightDepth.Load(int3(int2(uv * 768),0));
    float distance = max(0, (frontDepth - p.z) * 11.9);
    float radius = clamp(.009 + .048 * distance, .013, .075) * .2;
    float occ = 0;
    static const float2 ring[12] = {float2(.15,.08),float2(-.13,-.31),float2(.34,-.23),float2(-.38,.25),
                                    float2(.16,.55),float2(-.58,-.27),float2(.62,.22),float2(.07,-.76),
                                    float2(-.42,.72),float2(.84,-.4),float2(-.94,.01),float2(.58,.78)};
    [unroll] for(int i=0;i<12;++i)
        occ += 1 - skylightDepth.SampleCmpLevelZero(shadowSampler, uv + ring[i]*radius, p.z + .0016);
    return (1 - smoothstep(.82,.998,edge)) * occ / 12;
}

float HeadwearVisibility(float3 p)
{
    float4 local = mul(float4(p, 1), headwearVP);
    float2 uv = local.xy * float2(.5, -.5) + .5;
    float light = 0;
    [unroll] for (int i = 0; i < 9; ++i)
    {
        float2 q = float2(i % 3 - 1, i / 3 - 1);
        light += headwearDepth.SampleCmpLevelZero(shadowSampler, uv + q * (2.46 / 512.), local.z + .0021);
    }
    return light / 9.;
}

float2 ClothRotate(float2 v, float angle)
{
    float si, co;
    sincos(angle, si, co);
    return float2(co*v.x - si*v.y, si*v.x + co*v.y);
}

// 同一函数用于预览和 UV 烘焙。只在确认高度通道后沿纹理轴取差分，
// 均匀的灰色不改变法线，镜像和旋转在还原斜率时逆变换。
void ClothGrain(Texture2D image, SamplerState filterMode, float2 uv, float4 transform,
                float4 profile, float4 weights, float mask, inout float2 slope, inout float3 change)
{
    float2 st = (ClothRotate(uv - .5, profile.w) + .5) * transform.xy + transform.zw;
    float4 texel = image.Sample(filterMode, st);
    if (profile.z == 3)
    {
        change.x += mask * profile.y * (texel.g - .5);
        return;
    }
    if (profile.z >= 4)
    {
        float sheen = profile.z == 4 ? texel.b : texel.r;
        float conductor = profile.z == 4 ? texel.r : texel.b;
        float center = weights.w > 0 ? weights.w : .5;
        change.x += mask * profile.y * (sheen - center);
        change.y += mask * weights.x * (conductor - center);
        float cavities = saturate((center - texel.g) * (1 + weights.z));
        change.z += mask * weights.y * cavities;
        if (profile.x > 0)
        {
            uint w, h;
            image.GetDimensions(w, h);
            float2 dx = float2(1. / max(w, 1u), 0);
            float2 dy = float2(0, 1. / max(h, 1u));
            float2 diff = float2(image.Sample(filterMode, st - dx).g - image.Sample(filterMode, st + dx).g,
                                 image.Sample(filterMode, st - dy).g - image.Sample(filterMode, st + dy).g);
            float2 grain = ClothRotate(diff * sign(transform.xy), -profile.w);
            slope += grain * (.5 * mask * profile.x);
        }
        return;
    }
    float y = profile.z == 2 ? pow(saturate(texel.g), 2.2) : texel.g;
    float2 grain = float2(texel.r * texel.a, y) * 2 - 1;
    grain = ClothRotate(grain, -profile.w) * sign(transform.xy);
    // 同一细节图铺满整件衣物时的物理起伏梯度小于高密度平铺。
    float density = sqrt(abs(transform.x * transform.y));
    float scale = clamp(.089 * density, .035, 1);
    slope += mask * min(1.6, profile.x) * grain * scale;
}

float2 MaterialSlope(Fragment f, out float3 clothEffect)
{
    clothEffect = 0;
    bool polished = settings.y == 6 && (settings.w == 18 || settings.w == 19 || settings.w == 34);
    float bias = polished ? -.41 : settings.y == 6 ? -.37 : settings.y == 0 ? -.27 : 0;
    if (settings.w == 35 && (settings.y == 6 || settings.y == 0))
        bias = settings.y == 6 ? -1.61 : -1.18;
    if (settings.w == 36 || settings.w == 37 || settings.w == 38)
        bias = settings.w == 37 ? -.32 : .22;
    if (settings.w == 39 || settings.w == 40)
        bias = settings.w == 39 ? -.16 : -.19;
    if (settings.y == 6 && settings.w == 36)
        bias = -.22;
    if (roughness.w > 0)
        bias = 0;
    float4 bump = normalImage.SampleBias(normalSampler, f.uv * normalUV.xy + normalUV.zw, bias);
    // Unity DXT5nm 的 X 位于透明通道，普通法线图的 A 为 1。
    float2 slope = float2(bump.x * bump.a, bump.y) * 2 - 1;
    if (roughness.z > 0 && settings.w != 36 && settings.w != 37 && settings.w != 38 && settings.w != 5)
        slope.y = 2 * pow(saturate(bump.g), 2.2) - 1;
    // 丝织物需要先解码绿色斜率，再对两个分量一起还原法线。
    if (roughness.w > 0 && !(settings.y == 6 && settings.w == 5 && bump.r > .96))
        slope *= (roughness.w == 2 ? .88 : roughness.w == 3 ? .96 : .57) *
                 rsqrt(max(.17, 1 - dot(slope, slope)));
    if (surface.y == 2)
        slope *= settings.y == 0 ? .63 : .81;
    if (polished)
        slope *= 1.27;
    if (settings.w == 36 || settings.w == 37)
    {
        slope.y = 2 * pow(saturate(bump.g), 2.2) - 1;
        slope *= settings.w == 36 ? float2(.69, .85) : 1.37;
        slope *= rsqrt(max(.14, 1 - .48 * dot(slope, slope)));
    }
    if (settings.y == 6 && (settings.w == 5 || settings.w == 38) && bump.r > .96)
    {
        // 这类 DXT5nm 的绿色分量按颜色编码，透明通道的横向斜率仍是线性的。
        slope.y = 2 * pow(saturate(bump.g), 2.2) - 1;
        if (settings.w == 38)
            slope.y += .012;
        slope *= (settings.w == 38 ? .73 : .69) * rsqrt(max(.14, 1 - .62 * dot(slope, slope)));
    }
    if (settings.w == 35 && (settings.y == 6 || settings.y == 0))
        slope *= settings.y == 6 ? 1.16 : .92;
    if (settings.w == 40)
        slope.y *= .93;
    slope = surface.x > 0 ? slope * sign(normalUV.xy) : 0;
    if (settings.y == 1 && strandRelief.x > 0)
    {
        float2 uv = f.uv * strandDetailUV.xy + strandDetailUV.zw;
        float4 grain = strandDetail.Sample(strandSampler, uv);
        float g = strandRelief.y > 0 ? pow(saturate(grain.g), 2.2) : grain.g;
        float2 detail = 2 * float2(grain.a * grain.r, g) - 1;
        if (strandRelief.w > 0)
            slope = lerp(slope, detail * sign(strandDetailUV.xy), saturate(strandRelief.x));
        else
            slope += detail * sign(strandDetailUV.xy) * (.34 * strandRelief.x);
    }
    if (clothChannels.x + clothChannels.y > 0)
    {
        float2 mask = float2(1, 1);
        if (clothChannels.z > 0)
            mask = clothMask.Sample(texSampler, f.uv * clothMaskUV.xy + clothMaskUV.zw).rg;
        if (clothChannels.x > 0)
        {
            ClothGrain(clothFirst, clothFirstSampler, f.uv, clothUV[0], clothRelief[0], clothResponse[0],
                       mask.r, slope, clothEffect);
        }
        if (clothChannels.y > 0)
        {
            ClothGrain(clothSecond, clothSecondSampler, f.uv, clothUV[1], clothRelief[1], clothResponse[1],
                       mask.g, slope, clothEffect);
        }
    }
    return slope;
}

float3 PerturbNormal(Fragment f, float3 n, out float3 clothEffect)
{
    float2 slope = MaterialSlope(f, clothEffect);
    float amplitude = surface.x > 0 ? surface.x : 1;
    float3 dp1 = ddx(f.world), dp2 = ddy(f.world);
    float2 duv1 = ddx(f.uv), duv2 = ddy(f.uv);
    if ((roughness.w > 0 || surface.y == 4 || settings.w == 45 || settings.w == 22 ||
         (settings.y == 6 && (settings.w == 35 || settings.w >= 42))) &&
        abs(f.tangent.w) > .995)
    {
        float3 u = f.tangent.xyz - n * dot(n, f.tangent.xyz);
        float mag2 = dot(u, u);
        if (mag2 > 1.e-10)
        {
            u *= rsqrt(mag2);
            float side = dot(n, f.normal) < 0 ? -1 : 1;
            float3 v = cross(n, u) * sign(f.tangent.w) * side;
            return normalize(n + (slope.x * u + slope.y * v) * amplitude);
        }
    }
    if (roughness.w > 0 || surface.y == 4 || settings.y == 1 || environment.z == 1 || settings.w == 45 ||
        (settings.y == 6 && (settings.w == 5 || settings.w == 36 || settings.w == 39)))
    {
        // 织物贴图的两个分量分别表示沿 U/V 的斜率。先消除 UV 岛拉伸带来的
        // 非正交和尺度差，并保留镜像 UV，避免长袖、窄饰条有一个方向的褶皱消失。
        float det = duv1.x * duv2.y - duv1.y * duv2.x;
        float3 warp = (dp1 * duv2.y - dp2 * duv1.y) * sign(det);
        float3 weft = (dp2 * duv1.x - dp1 * duv2.x) * sign(det);
        warp -= n * dot(n,warp);
        float len2 = dot(warp,warp);
        if (abs(det) > 1.e-14 && len2 > 1.e-24)
        {
            warp *= rsqrt(len2);
            float3 perp = cross(n,warp);
            perp *= dot(perp,weft) < 0 ? -1 : 1;
            return normalize(n + (warp * slope.x + perp * slope.y) * amplitude);
        }
    }
    float3 a = cross(dp2, n), b = cross(n, dp1);
    float3 t = a * duv1.x + b * duv2.x;
    float3 u = a * duv1.y + b * duv2.y;
    float factor = rsqrt(max(1e-12, max(dot(t, t), dot(u, u))));
    return normalize(n + (t * slope.x + u * slope.y) * factor * amplitude);
}

float CoverageDensity(float opacity)
{
    if (fabricResponse.w > 0)
        return opacity;
    if (settings.y == 1)
        opacity = StrandCoverage(opacity);
    if (settings.y == 4 && settings.w < 1.5)
        opacity = pow(saturate(opacity), .76);
    if (settings.y == 0 && settings.w == 10)
        return saturate((opacity - .403) * 4 + .5);
    // 纱层的明暗图同时表示织物密度。显式分区染色的透明度已在纹理阶段处理。
    if (settings.y == 6 && settings.w == 7)
        opacity = saturate(pow(saturate(opacity), .82) * (1 + .76 * smoothstep(.066, .40, opacity)));
    if (settings.y == 6 && settings.w == 8)
        opacity = saturate(pow(saturate(opacity), .48) * 1.54);
    if (settings.w == 33)
        opacity = saturate(opacity * 1.31);
    return ClothCoverage(opacity);
}

float MaterialAlpha(float opacity)
{
    if (fabricResponse.w > 0)
        return opacity;
    opacity = CoverageDensity(opacity);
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

bool FilterStrands()
{
    return settings.y == 1 && sampling.y > 0 && strandResponse.x > 0 && strandResponse.y < .5 &&
           strandMap.w == 0 && strandMap.y >= 0;
}


float StrandBias(bool filtered)
{
    // 多层窄发片按实际投影足迹取样，保留发线间透明缝隙。
    // 原来统一偏移四级 mip，眉间和鬓角的发束会扩散为一片半透明的灰色。
    return filtered ? -.24 : GarmentBias();
}

// 细纱用贴图的连续密度控制透光，不能先裁掉袜面再给背后的皮肤补色。
// 覆盖率检查和主渲染共用，导出和换装时不修改原图。
float KnitOpacity(float density, Fragment f)
{
    if (settings.y != 6 || (settings.w != 25 && settings.w != 26))
        return density;
    float facing = saturate(abs(dot(normalize(eye.xyz-f.world),normalize(f.normal))));
    float weavePower = settings.w == 26 ? 1.55 : 1.28;
    float fade = .017*smoothstep(.43,.82,density)*(1-.47*smoothstep(.964,1,density));
    float opacity = pow(saturate(density),weavePower) - fade;
    return lerp(density,saturate(opacity),saturate(facing*1.21+.11));
}

float StrandOpacity(float density, Fragment f)
{
    if (strandRelief.w > 0)
        return density;
    density = StrandAlpha(density,f.uv);
    if (settings.y == 1 && strandMap.y > 0 && sampling.w == 0)
    {
        float broad = diffuse.SampleBias(texSampler, f.uv, 1.37).a;
        float fiber = lerp(density, broad, .34);
        float cut = saturate(.184 + strandResponse.z);
        density = lerp(smoothstep(cut - .13, cut + .13, fiber), fiber, .29);
        density = saturate(density * 1.12);
    }
    if (settings.y == 1 && sampling.z > 0)
    {
        // 法线和阴影已恢复了发片上的透空区域。只对亚像素边缘做过渡，
        // 不在正面再次乘上很低的透明度，额前主发束与侧发使用相同厚度。
        float feather = clamp(.64 * fwidth(density), .06, .36);
        float core = smoothstep(.44 - feather, .44 + feather, density);
        density = lerp(density, core, .47);
    }
    if (FilterStrands())
    {
        float width = clamp(fwidth(density) * .74, .06, .43);
        float cut = clamp(.71 * strandResponse.z, .12, .68);
        float core = smoothstep(cut - width, cut + width, density);
        density = lerp(density, core, .48) * smoothstep(0, .032, density);
    }
    return density;
}

// 加色层的主贴图是亮度或色带，噪声贴图决定覆盖度。四个速度分量分别作用于两套 UV。
float4 SampleGarment(float2 uv, float bias)
{
    float2 coords = flow.x == 0 ? uv : uv * colorUV.xy + colorUV.zw;
    float4 color = diffuse.SampleBias(texSampler, coords, bias);
    if (flow.x == 0)
        return color;
    float4 mask = flowImage.SampleBias(texSampler, uv * maskUV.xy + maskUV.zw, bias);
    if (flow.x == 3)
    {
        float a = saturate((color.r - .5) * shape.y + .5 + shape.x);
        float b = saturate((mask.r - .5) * shape2.y + .5 + shape2.x);
        float value = saturate(a * b * sqrt(shape.w * shape2.w));
        uint width, height;
        glowRamp.GetDimensions(width, height);
        // 主纹理的采样器循环平铺，将色带坐标限于首尾像素中心。
        float2 at = float2((value * (width - 1) + .5) / width, .5);
        float4 gradient = glowRamp.SampleLevel(texSampler, at, 0);
        gradient.a *= color.a * mask.a * saturate(a * b * shape.z * shape2.z * flow.w);
        return gradient;
    }
    float amount = mask.r;
    if (flow.x > 1)
    {
        amount = max(mask.r, max(mask.g, mask.b));
        color.rgb *= mask.rgb / max(.0001, amount);
    }
    color.a *= amount * mask.a;
    return color;
}

// 薄纱既有用正反面分离的网格，也有在同一张面上双面混合的材质。
// 区分透射层和不透明层，防止重复写入深度和叠色。部位图共用这个判定。
float ShellOpacity(float alpha, bool front)
{
    if (front)
        return alpha;
    if (settings.y == 6)
    {
        bool plain = settings.w == 0;
        if (plain == (settings.z > 0))
            return 0;
    }
    if (settings.y == 0 && settings.w == 0)
        return settings.z > 0 ? 0 : .28 * alpha;
    if (settings.y == 0 && settings.w == 45)
        return settings.z == 0 ? 0 : .42 * alpha;
    return alpha;
}

// 带显式裁剪值的外衣在原始透明度域中计算边缘。先保留低密度织物，
// 再沿高密度区提高阈值。曲线单调且覆盖两端，始终排除零透明度的底色。
float ShellCutoff(float cut)
{
    return max(.001, max(.012 * cut, (cut - .53) / .47));
}

float GarmentDensity(float4 tex, Fragment f)
{
    float densityCloth = KnitOpacity(tex.a, f);
    if (settings.y == 6 && settings.w == 35 && fabricTint.z > 0)
    {
        float width = clamp(fwidth(tex.a), .01, .18);
        densityCloth *= smoothstep(fabricTint.z - width, fabricTint.z + width, tex.a);
    }
    if (settings.y == 6 && settings.w == 42)
    {
        // 薄纱纹理中低密度的纱线仍有颜色，零密度孔洞保持透明。
        float dye = max(tex.r,max(tex.g,tex.b));
        float color = saturate((dye-min(tex.r,min(tex.g,tex.b)))/max(.005,dye));
        float thickness = tex.a * lerp(.69,2.80,smoothstep(.06,.28,tex.a)) + .22 * pow(saturate(tex.a),.86);
        densityCloth = saturate(thickness * (.91 + .09 * color));
    }
    return densityCloth;
}

// 深色发片的合成顺序会影响发束间的可见性。把高密度区域分散写入深度，
// 保留边缘处的连续混合。半透明层与深度层互斥，部位检查也使用同一个判定。
float SurfaceOpacity(float4 tex, Fragment f, bool filtered, bool front)
{
    if (layers.x == 0 || (layers.x < 0 && layers.y == 0))
        front = true;
    if (settings.y == 6 && finish.y >= 0)
    {
        float width = clamp(fwidth(tex.a), .012, .23);
        float cut = ShellCutoff(finish.y);
        float edge = settings.z > 1 ? saturate((tex.a - cut) / width + .5) : step(cut, tex.a);
        return front ? edge * step(.001, tex.a) : 0;
    }
    if (settings.y == 1 && strandRelief.w > 0)
    {
        // 输出像素的 2 × 2 覆盖格。将四个等级放在开区间内，
        // 高分辨率通道使用相同的输出像素坐标，不混入下一格的颜色。
        uint2 ij = uint2(f.p.xy * sampling.x) & 1;
        uint rank = ij.y == 0 ? 2 + ij.x : 4 - 3 * ij.x;
        float threshold = strandRelief.w > 1 ? max(.001, strandResponse.z) : float(rank) / 5;
        float density = saturate(tex.a);
        if (strandRelief.w == 1)
        {
            // 压缩后的透明发片在缩小时会丢失细发。只在原有纤维内部补偿覆盖率。
            float projected = diffuse.SampleBias(texSampler, f.uv, 1.47).a;
            float amount = .52 + .31 * smoothstep(.22, .77, projected);
            // 贴近脸部的发梢已经由透射层衰减。对分辨率足够的深色细丝保留原始空隙。
            float3 local = f.world - head.xyz;
            float fine = 1 - smoothstep(.0025,.012,max(fwidth(f.uv.x),fwidth(f.uv.y)));
            float tips = smoothstep(.55,.84,local.z) * (1 - smoothstep(.16,.48,local.y));
            float dark = 1 - smoothstep(.02,.14,dot(tex.rgb,float3(.23,.66,.11)));
            amount *= 1 - .82 * fine * tips * dark;
            density += amount * density * (1 - density);
        }
        return step(threshold, density);
    }
    float densityCloth = GarmentDensity(tex, f);
    float alpha = ShellOpacity(MaterialAlpha(densityCloth), front);
    if (hairBayer.x > 0 && settings.y == 1 && settings.z <= 0)
    {
        // 发束本身带有有序抖动标记。深度层使用同一像素的覆盖阈值，余下的透射由透明层混合。
        static const float bayer[16] = {0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5};
        uint2 pixel = uint2(f.p.xy) & 3;
        float ordered = (bayer[pixel.x + pixel.y * 4] + .5) / 16;
        float threshold = .85 + (ordered - .5) * (.23 * hairBayer.y);
        float density = StrandCoverage(tex.a);
        float solid = step(threshold, density);
        float transmit = 1 - pow(saturate(1 - density), .75 + .25 * hairBayer.y);
        return settings.z == 0 ? solid : (1 - solid) * transmit;
    }
    bool reconstructed = settings.y == 1 && sampling.z > 0;
    if ((!filtered && !reconstructed) || settings.z > 0)
        return alpha;

    float density = StrandCoverage(tex.a);
    float dye = sqrt(saturate(dot(tex.rgb * tint.rgb * tint.rgb, float3(.23, .66, .11))));
    float dark = 1 - smoothstep(.19, .67, dye);
    // 多层同色发片的半透明边缘会重复叠加。按像素的子采样位置决定哪一层盖住背景，
    // 透明通道只透过小部分散射光，避免发梢锯齿和发片叠成实心色块。
    float subpixel = StrandSample(f.p.xy);
    float occlusion = reconstructed ? .8 : .79 * dark * dark;
    float cutoff = lerp(.94 - .06 * dark, subpixel, occlusion);
    float solid = step(cutoff, density);
    float transmission = saturate((density - .035) / .91);
    transmission *= 1 - dark * lerp(.47 * (1 - smoothstep(.15,.87, density)), .64, occlusion);
    if (reconstructed)
        transmission *= .38;
    return settings.z == 0 ? solid : transmission * (1 - solid);
}

// 发束投影与颜色使用同一发丝密度。小面积的透明边缘也能投影，无需把整片头发当实心遮挡物。
float OpticalCoverage(Fragment f)
{
    float4 tex = diffuse.SampleBias(texSampler, f.uv, -.23);
    return StrandCoverage(StrandOpacity(TaperBundle(tex, f), f));
}

void FiberFrontPS(Fragment f)
{
    clip(OpticalCoverage(f) - .07);
}

// 相机和主光一起旋转。各像素从光线碰到的第一根发丝算起，近处多分配深度精度。
// 以负对数累积独立部分的透射率，绘制次序不影响层间明暗。
struct FiberLayers
{
    float4 density : SV_TARGET0;
    float4 absorption : SV_TARGET1;
};

FiberLayers FiberDensityPS(Fragment f)
{
    float4 tex = diffuse.SampleBias(texSampler, f.uv, -.23);
    float a = StrandCoverage(StrandOpacity(TaperBundle(tex, f), f));
    clip(a - .07);
    float z = fiberFront.Load(int3(int2(f.p.xy), 0));
    float distance = max(0, (z - f.p.z) * fiberGrid.y);
    float3 split = smoothstep(float3(.025,.115,.37), float3(.064,.21,.64), distance);
    float4 weights = float4(1 - split.x, split.x - split.y, split.y - split.z, split.z);
    FiberLayers result;
    result.density = weights * -log2(max(.12, 1 - .88 * saturate(a)));
    // 抖动发片的缝隙透出真实皮肤。分别积累覆盖层与染料的吸光厚度，
    // 让发根、发尾和叠在一起的异色发束按各自的颜色投影。
    float value = dot(saturate(tex.rgb * tint.rgb * tint.rgb), float3(.23, .66, .11));
    float absorb = 1 - smoothstep(.015, .61, value);
    result.absorption = strandRelief.w > 0 ? result.density * absorb : 0;
    return result;
}

// 不透明头饰和半透明发丝共用光空间。接触处保留硬边，间隔增大时半影随之扩大。
// 遮挡物的投影只落在接近它的接收面上，远处的发簪不应把整个侧脸压黑。
float OrnamentShade(float3 world)
{
    float3 p = mul(float4(world,1),fiberVP).xyz;
    float edge = max(abs(p.x),abs(p.y));
    if (edge >= .992)
        return 0;
    float2 uv = p.xy * float2(.5,-.5) + .5;
    float distance = (ornamentDepth.Load(int3(int2(uv * fiberGrid.x),0)) - p.z) * fiberGrid.y;
    float radius = (1.08 + 5.7 * saturate(distance * 2.5)) / fiberGrid.x;
    float occlusion = 0;
    static const float2 taps[12] = {float2(.09,.04),float2(-.33,.12),float2(.17,-.32),float2(.29,.36),
                                    float2(-.49,-.28),float2(.57,-.17),float2(-.07,.63),float2(-.21,-.65),
                                    float2(-.81,.22),float2(.44,-.73),float2(.73,.54),float2(-.46,.80)};
    [unroll] for (int i=0; i<12; ++i)
        occlusion += 1 - ornamentDepth.SampleCmpLevelZero(shadowSampler,uv + radius * taps[i],p.z + .00051);
    return (occlusion / 12) * (1 - smoothstep(.09,.62,distance)) * (1 - smoothstep(.85,.99,edge));
}

float FiberOpticalDepth(float3 pos, bool receiver, out float absorption)
{
    absorption = 0;
    float3 p = mul(float4(pos,1),fiberVP).xyz;
    float edge = max(abs(p.x), abs(p.y));
    if (edge >= .995)
        return 0;
    float2 at = (p.xy * float2(.5,-.5) + .5) * fiberGrid.x - .5;
    int2 cell = int2(floor(at));
    float2 uv = frac(at);
    float result = 0;
    [unroll] for (int i=0; i<4; ++i)
    {
        int2 off = int2(i&1,i>>1);
        int3 key = int3(cell+off,0);
        float z = fiberFront.Load(key);
        float distance = (z - p.z) * fiberGrid.y - 2.25 * fiberGrid.z;
        float4 layers = fiberDensity.Load(key);
        float4 span = smoothstep(float4(.0,.058,.196,.55),float4(.057,.196,.55,1.45),distance);
        float2 weight = lerp(1 - uv,uv,float2(off));
        result += weight.x * weight.y * min(18, dot(layers,span));
        if (receiver)
            absorption += weight.x * weight.y * min(18, dot(fiberAbsorption.Load(key),span));
    }
    float inside = 1 - smoothstep(.84,.99,edge);
    absorption *= inside;
    return result * inside;
}

float FiberOpticalDepth(float3 pos)
{
    float unused;
    return FiberOpticalDepth(pos, false, unused);
}

float4 CoveragePS(Fragment f, bool front : SV_IsFrontFace) : SV_TARGET
{
    bool filtered = FilterStrands();
    float4 tex = SampleGarment(f.uv, StrandBias(filtered));
    tex.a = StrandOpacity(TaperBundle(tex, f), f);
    float alpha = SurfaceOpacity(tex, f, filtered, front);
    clip(alpha - .001);
    return float4(tint.rgb, alpha);
}

// 独立手模的甲床分布在手背的两块 UV 岛。沿各自指尖的长轴计算软边，
// 不经过低分辨率皮肤贴图的 mip 过滤，握拳时仍然跟随指节。
float NailBed(float2 p, float2 axis, float2 radius)
{
    float2 q = float2(dot(p,axis), dot(p,float2(-axis.y,axis.x))) / radius;
    float d = dot(q*q, q*q);
    return 1 - smoothstep(.55, 1.65, d);
}
float NailMask(float2 uv)
{
    float2 p = uv * 1024;
    if (p.y < 932 || p.x < 406 || p.x > 745)
        return 0;
    if (p.x < 575)
        p = float2(1151.4 - p.x, p.y + .5);
    return max(max(NailBed(p - float2(601.3,965.3), float2(-.62,.785), float2(4,3.45)),
                   NailBed(p - float2(638.6,1006.2), float2(-.38,.925), float2(3.97,3.05))),
               max(NailBed(p - float2(695.5,1009.1), float2(.435,.90), float2(3.95,3.17)),
               max(NailBed(p - float2(728.1,977.3), float2(.77,.64), float2(3.95,3.05)),
                   NailBed(p - float2(733.2,940.4), float2(.987,.16), float2(3.38,2.85)))));
}

// 以独立头模的 1024 图集为坐标系。先计算漫反射和局部遮蔽，再叠加随卡妆面。
float3 FaceDiffuse(float3 c, Fragment f, float3 n, float3 v, float3 albedo, float4 tex, float facing)
{
    float2 uv = f.uv * 1024;
    float x = abs(uv.y - 529);
    // 面部的线性法线贴图蓝通道保存遮挡量。遮蔽保留部分暖色散射。
    float cavity = surface.x > 0 ? normalImage.Sample(normalSampler, f.uv * normalUV.xy + normalUV.zw).b : 0;
    c *= 1 - float3(.49, .67, .61) * cavity;
    // 耳廓内侧的透光偏暖，保留耳轮上缘亮线。沿原始表面的 UV 着色以跟随耳形变化。
    float ear = smoothstep(139, 150, x) * (1 - smoothstep(168, 181, x)) *
                (1 - smoothstep(17, 35, abs(uv.x - 864)));
    float concha = smoothstep(146, 152, x) * (1 - smoothstep(154, 157, x));
    c *= 1 - ear * (float3(.014, .071, .059) + concha * float3(.21, .34, .28));
    float nose = exp2(-.010 * x * x - .0033 * (uv.x - 889) * (uv.x - 889));
    float cheek = exp2(-.002 * (x - 51) * (x - 51) - .0014 * (uv.x - 885) * (uv.x - 885));
    float lip = exp2(-.0026 * x * x - .006 * (uv.x - 932) * (uv.x - 932));
    float glow = pow(saturate(dot(n, normalize(v + float3(.1, .2, .5)))), 40);
    float tip = exp2(-.26 * x * x - .20 * (uv.x - 894) * (uv.x - 894));
    c += (.030 * nose + .026 * lip + .007 * cheek) * glow + tip * float3(1, .97, 1.02) * .212;
    c += nose * float3(.016, .015, .016);
    // 正面柔光在颧弓外缘渐暗。遮蔽强度连续变化，避免脸颊出现横向亮带。
    float cheekEdge = smoothstep(33, 94, x) * (1 - smoothstep(91, 126, x)) *
                      (1 - smoothstep(46, 94, abs(uv.x - 881)));
    float malar = exp2(-.0011 * (x - 43) * (x - 43) - .0021 * (uv.x - 888) * (uv.x - 888));
    c = lerp(c, albedo * float3(1.08, 1.035, 1.064), .44 * malar);
    c *= 1 - float3(.041, .059, .057) * cheek - float3(.069, .067, .082) * cheekEdge;
    float bridge = exp2(-.009 * (x - 13) * (x - 13) - .0019 * (uv.x - 878) * (uv.x - 878));
    c *= 1 - float3(.104, .153, .139) * bridge;
    c *= 1 - float3(.102, .115, .134) * nose;
    float mouth = exp2(-.0019 * x * x - .0038 * (uv.x - 931) * (uv.x - 931));
    c = lerp(c, albedo * float3(.952, .835, .882), .49 * mouth);
    // 唇峰下方朝下的部分接收较少顶光。按弧线平滑衰减，保留原有唇色贴图。
    float lipTop = 919 + .034 * x * x - 1.54 * exp2(-.10 * (x - 4) * (x - 4));
    float bow = smoothstep(lipTop - 3, lipTop + 2, uv.x) * (1 - smoothstep(928, 936, uv.x)) *
                (1 - smoothstep(6, 16, x));
    c *= 1 - float3(.062, .125, .128) * bow;
    float shadow = exp2(-.0026 * x * x - .035 * (uv.x - 945) * (uv.x - 945));
    c *= 1 - .257 * shadow;
    float under = exp2(-.0058 * x * x - .024 * (uv.x - 903) * (uv.x - 903));
    c = lerp(c, albedo * float3(1.12, 1.01, 1.06), under * .46);
    float wing = exp2(-.21 * (x - 10) * (x - 10) - .024 * (uv.x - 895) * (uv.x - 895));
    c *= 1 - float3(1, 1.27, 1.18) * .146 * wing;
    // 独立图集在鼻翼向下折叠处断开，接触阴影沿可见外缘收窄。
    float nx = abs(uv.y - 529.25);
    float dx = nx - 5.17;
    float arc = (uv.x - 895.89) - .151 * dx * dx;
    float fold = exp2(-.121 * dx * dx - 1.37 * arc * arc);
    fold *= smoothstep(.5, 2.4, nx) * (1 - smoothstep(7, 9, nx));
    c *= 1 - float3(.353, .45, .4005) * fold;
    float alar = exp2(-.040 * (nx - 7) * (nx - 7) - .018 * (uv.x - 899) * (uv.x - 899));
    c *= 1 - float3(.63, 1, 1.09) * .094 * alar;
    float septum = exp2(-.33 * (uv.x - 905.8 + .33 * nx) * (uv.x - 905.8 + .33 * nx) - .043 * nx * nx);
    c *= 1 - septum * float3(.63, 1, .925) * .12;
    float bulb = exp2(-.16 * (uv.x - 889.3) * (uv.x - 889.3) - .28 * nx * nx);
    c += bulb * .072 * float3(.71, .96, 1.09);
    // 眼睑内侧散射为暖色。限制范围，眼白和睫毛仍使用自身材质。
    float lid = exp2(-.0019 * (x - 36) * (x - 36) - .006 * (uv.x - 857) * (uv.x - 857));
    c = lerp(c, c * float3(1.04, .965, .98) + float3(.090, .043, .036), lid);
    float upper = exp2(-.0027 * (x - 36) * (x - 36) - .024 * (uv.x - 852) * (uv.x - 852));
    c = lerp(c, albedo * float3(1.06, .98, 1.06), .32 * upper);
    float lower = exp2(-.0041 * (x - 35) * (x - 35) - .061 * (uv.x - 872) * (uv.x - 872));
    c *= 1 - float3(.035, .085, .063) * lower;
    float outer = exp2(-.004 * (x - 49) * (x - 49) - .011 * (uv.x - 857) * (uv.x - 857));
    c *= 1 - float3(.047, .22, .17) * outer;
    float edge = 864 - .014 * (x - 34) * (x - 34);
    float liner = exp2(-.003 * (x - 36) * (x - 36) - .15 * (uv.x - edge) * (uv.x - edge));
    c *= 1 - float3(.31, .47, .39) * liner;
    float waterline = exp2(-.013 * (x - 32) * (x - 32) - .96 * (uv.x - edge - 1.8) * (uv.x - edge - 1.8));
    float rimHeight = 863.8 - .015 * (x - 34) * (x - 34);
    float glimmer = exp2(-.022 * (x - 32) * (x - 32) - 1.23 * (uv.x - rimHeight) * (uv.x - rimHeight));
    float margin = exp2(-.004 * (x - 34) * (x - 34) - .63 * (uv.x - rimHeight + 1.27) * (uv.x - rimHeight + 1.27));
    float canthus = exp2(-.058 * (x - 23.3) * (x - 23.3) - .223 * (uv.x - 860) * (uv.x - 860));
    c += (waterline * float3(.1, .125, .135) + glimmer * float3(.25, .29, .31)) *
         smoothstep(.31, .69, facing);
    c *= 1 - float3(.121, .166, .166) * margin - float3(.17, .40, .34) * canthus;
    // 上眼线中保留原始深色笔触，压低眼窝散射在眼线处的亮度。
    float ink = (1 - smoothstep(.016, .16, dot(tex.rgb, float3(.22, .62, .16)))) * lid;
    float rootY = 854.72 + .013 * min(196, (x - 34) * (x - 34));
    float roots = exp2(-.247 * (uv.x - rootY) * (uv.x - rootY) - .0034 * (x - 38) * (x - 38));
    c = lerp(c, albedo, .64 * ink) * (1 - .28 * roots);
    // 唇下暗部和鼻翼只需要柔和的接触阴影。适当填光，让口周圆润过渡到下颌。
    float groove = exp2(-.0034 * x * x - .025 * (uv.x - 949) * (uv.x - 949));
    c = lerp(c, albedo * float3(.97, .995, 1.03), .45 * groove);
    // 下唇的高光集中在向前突起的唇珠，掠射观察时逐渐减弱。细纹在远景自动淡出。
    float ridge = uv.x - 939.21 - .24 * sin(.82 * x);
    float shine = exp2(-.021 * x * x - 2.28 * ridge * ridge) * smoothstep(.24, .82, facing);
    float glint = smoothstep(.46, .96, sin(uv.y * 2.71 + sin(uv.y * 4.04))) * (1 - smoothstep(.25, .87, fwidth(uv.y)));
    c += shine * (.021 + .069 * glint) * float3(1, .864, .84);
    float vermilion = exp2(-.0044 * x * x - .012 * (uv.x - 935) * (uv.x - 935));
    c += vermilion * float3(.109, .002, .014) * saturate(3 * (albedo.r - albedo.g));
    float corner = exp2(-.010 * (x - 27) * (x - 27) - .026 * (uv.x - 931.5) * (uv.x - 931.5));
    c = lerp(c, albedo * float3(1.04, 1.01, 1.04), .65 * corner);
    // 连续唇缘的两侧在 UV 上相隔数个纹素，按到中缝的距离计算接触阴影。
    float cut = abs(uv.x - 930);
    float innerEdge = cut - lerp(4.76, 1.25, smoothstep(10, 22, x));
    float lipEdge = exp2(-.72 * innerEdge * innerEdge - .00082 * x * x) * (1 - smoothstep(19, 27, x));
    float innerLip = exp2(-.15 * (cut - 1) * (cut - 1) - .002 * x * x);
    float shadowLip = exp2(-.17 * (uv.x - 943.15) * (uv.x - 943.15) - .0026 * x * x);
    c += .025 * lip * float3(1, .074, .108) * saturate(3 * (albedo.r - albedo.g));
    c *= (1 - .247 * lipEdge - .20 * innerLip) * (1 - .112 * shadowLip);
    float spark = exp2(-3.63 * (uv.x - 939.75) * (uv.x - 939.75) - .021 * x * x) * facing;
    c += spark * (.006 + .015 * glint);
    float lipFold = exp2(-.0069 * (uv.x - 931) * (uv.x - 931) - .0065 * (x - 17) * (x - 17));
    c *= 1 - float3(.117, .161, .148) * lipFold - .094 * shadowLip;
    float chin = exp2(-.0017 * x * x - .0023 * (uv.x - 960) * (uv.x - 960));
    // 下颌接收柔和的反射光，避免将颏部烘焙的阴影叠加到动态阴影上。
    c = lerp(c, albedo * float3(1.05, 1.03, 1.12), .49 * chin);
    return c;
}

float3 LidDetail(float3 c, float2 uv, float x)
{
    // 眉弓遮住上眼睑的一部分顶光，下眼睑仍保留妆面和水线反射。
    float d = abs(529.25 - uv.y);
    float socket = smoothstep(9, 23, d) * (1 - smoothstep(56, 81, d)) *
                   smoothstep(805, 819, uv.x) * (1 - smoothstep(853, 868, uv.x));
    float wing = exp2(-.0083 * (d - 54) * (d - 54) - .032 * (uv.x - 857) * (uv.x - 857));
    c *= (1 - float3(.194, .252, .245) * socket) * (1 - .185 * wing);

    // 内眼角与下睑有独立的遮蔽和水线反射。
    float shade = exp2(-.004 * (x - 39) * (x - 39) - .01 * (uv.x - 849) * (uv.x - 849));
    float crease = exp2(-.0036 * (x - 39) * (x - 39) - .026 * (uv.x - 854) * (uv.x - 854));
    float corner = exp2(-.032 * (x - 16) * (x - 16) - .013 * (uv.x - 859) * (uv.x - 859));
    float waterline = exp2(-.0041 * (x - 39) * (x - 39) - .044 * (uv.x - 867) * (uv.x - 867));
    c *= (1 - shade * float3(.142, .206, .177)) * (1 - crease * float3(.236, .281, .264));
    c *= (1 - corner * float3(.143, .184, .163)) * (1 - waterline * float3(.011, .104, .065));
    float tearDuct = exp2(-.059 * (x - 21) * (x - 21) - .076 * (uv.x - 858) * (uv.x - 858));
    float outerRim = exp2(-.011 * (x - 55) * (x - 55) - .0093 * (uv.x - 861) * (uv.x - 861));
    float tear = exp2(-.0085 * (x - 30) * (x - 30) - .088 * (uv.x - 865) * (uv.x - 865));
    float lid = exp2(-.0044 * (x - 44) * (x - 44) - .019 * (uv.x - 868) * (uv.x - 868));
    float cornerShade = exp2(-.04 * (x - 16) * (x - 16) - .11 * (uv.x - 866) * (uv.x - 866));
    float edgeY = uv.x - 863.34 + .012 * (x - 34) * (x - 34);
    float lashShadow = exp2(-.012 * (x - 41) * (x - 41) - 1.3 * edgeY * edgeY);
    float glint = exp2(-.021 * (x - 32) * (x - 32) - .98 * (edgeY - 1.2) * (edgeY - 1.2));
    float orbit = exp2(-.01 * (x - 37) * (x - 37) - .009 * (uv.x - 839) * (uv.x - 839));
    c = c * (1 - .136 * lid) + tearDuct * float3(.162, .14, .119);
    c *= 1 - .096 * outerRim - .48 * lashShadow - .139 * cornerShade;
    c *= 1 - tear * float3(.085, .123, .176) - .098 * crease;
    float canthus = smoothstep(20,28,x) * (1 - smoothstep(42,50,x));
    float lashLine = exp2(-3.7 * (edgeY - .55) * (edgeY - .55)) * canthus;
    float wet = exp2(-1.65 * (edgeY + .84) * (edgeY + .84)) * canthus;
    float creaseLine = exp2(-1.9 * (uv.x - 855.3) * (uv.x - 855.3)) * canthus;
    float edgeOcclusion = exp2(-.80 * (edgeY + .1) * (edgeY + .1)) * canthus;
    c *= 1 - edgeOcclusion * float3(.08,.31,.26) - lashLine * float3(.41,.58,.52) - .47 * creaseLine;
    c += wet * float3(.042,.008,.008) + .064 * glint + float3(.041, .023, .019) * lid;
    c *= 1 + .093 * orbit;
    // 眉峰的投影与睫毛根的阴影沿眼眶展开，外眼角反射从下睑延伸至鬓侧。
    float browShade = exp2(-.003 * (x - 31) * (x - 31) - .17 * (uv.x - 839) * (uv.x - 839));
    float tail = exp2(-.007 * (x - 48) * (x - 48) - .029 * (uv.x - 861) * (uv.x - 861));
    float reflection = exp2(-.021 * (x - 35) * (x - 35) - .079 * (uv.x - 863) * (uv.x - 863));
    float lashes = exp2(-.019 * (x - 43) * (x - 43) - .114 * (uv.x - 852) * (uv.x - 852));
    c *= 1 - .117 * browShade - .113 * lashes + .146 * tail + .063 * reflection;
    c += reflection * float3(.009, .0024, .003);

    // 沿眉弓勾出根部，在眉头向内眼角平滑过渡。将投影与眉毛本身的透明度分开。
    float arch = uv.x - 839.2 - .0067 * (x - 33) * (x - 33);
    float root = exp2(-.067 * (x - 21) * (x - 21) - .77 * arch * arch);
    float base = exp2(-.0037 * (x - 32) * (x - 32) - .36 * arch * arch);
    float bridge = exp2(-.014 * (x - 16) * (x - 16) - .0061 * (uv.x - 848) * (uv.x - 848));
    float tip = exp2(-.027 * (x - 51) * (x - 51) - .14 * arch * arch);
    c *= 1 - float3(.88, 1, .92) * (.39 * root + .137 * base + .223 * bridge + .139 * tip);

    // 泪阜与睑缘相接，眼角颜色略暖，反射带沿着下睑收窄。
    float duct = exp2(-.113 * (x - 25) * (x - 25) - .095 * (uv.x - 858) * (uv.x - 858));
    float rimY = uv.x - 863.6 + .018 * (x - 34) * (x - 34);
    float liner = exp2(-.032 * (x - 46) * (x - 46) - .51 * (rimY + 1.04) * (rimY + 1.04));
    float basin = exp2(-.003 * (x - 49) * (x - 49) - .014 * (uv.x - 867) * (uv.x - 867));
    float light = exp2(-.018 * (x - 32) * (x - 32) - .91 * (rimY - 1.28) * (rimY - 1.28));
    c *= 1 - float3(.62, 1, .87) * (.289 * duct + .46 * liner + .15 * basin);
    c += .077 * light * float3(1, .95, .91);
    return c;
}

float3 NoseDetail(float3 c, float2 uv, float x)
{
    // 鼻梁的高光落在鼻尖上方，鼻翼内侧接收柔和的暖色反光。
    float ala = exp2(-.022 * (x - 13) * (x - 13) - .0087 * (uv.x - 891) * (uv.x - 891));
    float spot = exp2(-.19 * x * x - .088 * (uv.x - 893) * (uv.x - 893));
    c *= (1 - .181 * spot) * (1 - ala * float3(.68, 1, 1.07) * .178);
    float cheekSide = exp2(-.0017 * (x - 77) * (x - 77) - .0011 * (uv.x - 904) * (uv.x - 904));
    c *= 1 - cheekSide * float3(.069, .064, .042);
    float cheekPlane = exp2(-.0019 * (x - 26) * (x - 26) - .009 * (uv.x - 892) * (uv.x - 892));
    float bp = abs(uv.y - 529.25);
    float plane = exp2(-.0061 * bp * bp - .0071 * (uv.x - 891) * (uv.x - 891));
    float bridge = exp2(-.057 * bp * bp - .012 * (uv.x - 885) * (uv.x - 885));
    c *= (1 - cheekPlane * float3(.016, .049, .039)) * (1 - plane * float3(.055, .074, .079));
    c += .027 * bridge * float3(.51, 1, .98);
    float archN = exp2(-.088 * (bp - 4.2) * (bp - 4.2) - .16 * (uv.x - 898) * (uv.x - 898));
    float under = exp2(-.068 * bp * bp - .049 * (uv.x - 903) * (uv.x - 903));
    float alar = exp2(-.034 * (bp - 9.5) * (bp - 9.5) - .008 * (uv.x - 889) * (uv.x - 889));
    c *= 1 - under * float3(.58, .94, 1) * .094 + .031 * archN;
    c *= 1 - alar * float3(.48, 1, 1) * .077;
    c += float3(1, .93, .98) * .035 * plane;
    float nosePoint = exp2(-.53 * bp * bp - .64 * (uv.x - 890.26) * (uv.x - 890.26));
    c += nosePoint * float3(.97, 1, 1.06) * .134;
    float sideWidth = bp - 9.1;
    float y = uv.x - 893.2;
    float shadow = exp2(-.19 * sideWidth * sideWidth - .027 * y * y);
    c *= 1 - .137 * float3(.78, 1, .935) * shadow;
    float dy = uv.x - 899.4 - .31 * (bp - 11);
    float rim = exp2(-.076 * (bp - 12.6) * (bp - 12.6) - .102 * dy * dy);
    float turn = exp2(-.13 * (bp - 13.2) * (bp - 13.2) - .028 * (uv.x - 894.8) * (uv.x - 894.8));
    float flank = exp2(-.027 * (bp - 16) * (bp - 16) - .017 * (uv.x - 898) * (uv.x - 898));
    float inner = exp2(-.36 * (bp - 5.6) * (bp - 5.6) - .021 * (uv.x - 895) * (uv.x - 895));
    c *= (1 + .084 * turn) * (1 - .172 * rim * float3(.78, 1, .964));
    c += .034 * flank + .011 * inner;
    float foldN = uv.x - 900.1 + .12 * (bp - 11) * (bp - 11);
    float shadowN = exp2(-.14 * (bp - 11.6) * (bp - 11.6) - .81 * foldN * foldN);
    c *= 1 - .219 * shadowN;
    float sideN = exp2(-.04 * (bp - 18) * (bp - 18) - .028 * (uv.x - 887) * (uv.x - 887));
    c *= 1 - .059 * sideN;
    float lightN = exp2(-.027 * (bp - 9) * (bp - 9) - .058 * (uv.x - 903) * (uv.x - 903));
    c += .031 * lightN;
    float alaEdge = exp2(-.14 * (x - 13.67) * (x - 13.67) - .027 * (uv.x - 890) * (uv.x - 890));
    float alaTop = exp2(-.036 * (x - 9) * (x - 9) - .019 * (uv.x - 887) * (uv.x - 887));
    c *= 1 - .12 * alaEdge - .052 * alaTop;
    c += cheekPlane * float3(.036, .035, .033);
    return c;
}

float3 LipDetail(float3 c, float2 uv, float x, float3 albedo, float3 n, float3 v)
{
    // 嘴角与唇中间的色素浓度不同。唇珠只在有色妆面上补色。
    float arcLip = exp2(-.0076 * (x - 8) * (x - 8) - .009 * (uv.x - 931) * (uv.x - 931));
    float bead = exp2(-.038 * x * x - .026 * (uv.x - 929) * (uv.x - 929));
    float arch = exp2(-.038 * (x - 7) * (x - 7) - 1.9 * (uv.x - 925.5) * (uv.x - 925.5));
    float lipCorner = exp2(-.023 * (x - 21) * (x - 21) - .055 * (uv.x - 932) * (uv.x - 932));
    c += bead * float3(.063, .0024, .0035) * saturate(4 * (albedo.r - albedo.g));
    c *= 1 - arcLip * float3(.014, .221, .214);
    c *= 1 - exp2(-.013 * x * x - .81 * (uv.x - 938.7) * (uv.x - 938.7)) * float3(.19, .229, .213);
    c += lipCorner * float3(.0134, .008, .0084);
    float gap = exp2(-.021 * x * x - .129 * (uv.x - 930) * (uv.x - 930));
    c *= (1 - .117 * arch) * (1 - gap * float3(.127, .249, .235));
    float detail = sin(2.91 * uv.y + .45 * uv.x) + .54 * sin(6.55 * uv.y - .72 * uv.x) + .18 * cos(9.83 * x + .35 * uv.x);
    float sparkle = exp2(-.023 * x * x - .46 * (uv.x - 939.4) * (uv.x - 939.4)) * saturate(abs(dot(n, v)));
    c += sparkle * detail * float3(1, .76, .84) * .008 * (1 - smoothstep(.45, 1.22, fwidth(uv.y)));
    // 接触暗线在靠近两侧唇峰处最深，嘴角延伸的细线比口腔边缘浅。
    float side = abs(uv.y - 529.25);
    float along = uv.x - 930.3;
    float path = along + 1.1 * smoothstep(20, 29, side);
    float creaseTop = exp2(-.026 * (side - 9) * (side - 9) - .77 * (along + 4.92) * (along + 4.92));
    float creaseLow = exp2(-.021 * (side - 5) * (side - 5) - .42 * (along - 4.52) * (along - 4.52));
    float junction = exp2(-.044 * (side - 23) * (side - 23) - .071 * along * along);
    float lipLine = exp2(-.026 * (side - 11) * (side - 11) - .114 * along * along);
    float mouthEnd = exp2(-.020 * (side - 23) * (side - 23) - .77 * path * path);
    c = lerp(c, albedo * float3(1.01, .95, .98), .36 * junction);
    c *= (1 - .426 * lipLine - .195 * mouthEnd) * (1 + .08 * creaseTop - .206 * creaseLow);

    // 唇珠与两侧唇缘接收不同的散射光。沿嘴角逐渐收窄下唇的接触阴影。
    float bowY = uv.x - 920.5 - .017 * (x - 5) * (x - 5);
    float upperBow = exp2(-.28 * bowY * bowY - .012 * (x - 5) * (x - 5));
    float dimple = exp2(-.016 * (x - 22) * (x - 22) - .226 * (uv.x - 926) * (uv.x - 926));
    float middle = exp2(-.026 * x * x - .014 * (uv.x - 933) * (uv.x - 933));
    float bottom = exp2(-.031 * (x - 19) * (x - 19) - .025 * (uv.x - 938) * (uv.x - 938));
    float rimY = uv.x - 932.12 + .083 * (x - 13) * (x - 13);
    float lowerRim = exp2(-.022 * (x - 12) * (x - 12) - .098 * rimY * rimY);
    float lips = exp2(-.0038 * x * x - .0089 * (uv.x - 934) * (uv.x - 934));
    float gleam = exp2(-.026 * x * x - .64 * (uv.x - 937.7) * (uv.x - 937.7));
    c *= 1 - .044 * upperBow - .267 * dimple;
    c += middle * float3(.088, .060, .055) - lips * float3(.005, .011, .009);
    c *= 1 + .095 * bottom - .529 * lowerRim;
    c += gleam * float3(.04, .024, .028);
    // 独立头模的口腔内壁另有一块 UV 岛。唇缝中只接收弱反射，避免嘴角漏白。
    if (uv.x > 718 && uv.y > 875)
        c = c * float3(.165, .12, .146) + float3(.024, .002, .003);
    // 鼻柱下方柔和的接触阴影与唇峰的反光。
    float septum = exp2(-.148 * x * x - .102 * (uv.x - 902.6) * (uv.x - 902.6));
    float cupid = exp2(-.04 * x * x - .50 * (uv.x - 919.2) * (uv.x - 919.2));
    float curl = exp2(-.041 * (x - 17.6) * (x - 17.6) - .097 * (uv.x - 929) * (uv.x - 929));
    float outer = exp2(-.039 * (x - 24.2) * (x - 24.2) - .114 * (uv.x - 929.7) * (uv.x - 929.7));
    float rose = exp2(-.019 * (x - 9) * (x - 9) - .043 * (uv.x - 934) * (uv.x - 934));
    float shadeBow = exp2(-.042 * (x - 5.3) * (x - 5.3) - .11 * (uv.x - 923) * (uv.x - 923));
    c *= 1 - .143 * septum + .082 * curl - .15 * outer - .132 * shadeBow;
    c += curl * float3(.038, .031, .032) + .055 * cupid;
    c += (.05 * middle + .041 * rose) * saturate(6 * (albedo.r - albedo.g)) * float3(.85, .086, .138);
    c += lips * (.108 * (c - dot(c, float3(.28, .66, .06))) - float3(.003, .008, .008));
    float groove = exp2(-.0042 * x * x - .045 * (uv.x - 946.25) * (uv.x - 946.25));
    float chinRoll = exp2(-.00047 * x * x - .0022 * (uv.x - 962) * (uv.x - 962));
    c *= (1 - groove * float3(.074, .082, .078)) * (1 - chinRoll * float3(.096, .128, .113));
    // 上唇和下唇接触处沿弧线收窄。细小的湿润高光只在近景中可分辨。
    float detailVis = 1 - smoothstep(.75, 1.43, fwidth(uv.y));
    // 中缝沿上唇侧可见的图集边界展开，远景按像素覆盖率衰减。
    float seamY = lerp(924.76, 928.58, smoothstep(1.56, 8.1, side));
    seamY = lerp(seamY, 929.14, smoothstep(7, 14, side));
    seamY = lerp(seamY, 928.73, smoothstep(14, 22, side));
    float lipY = uv.x - seamY;
    float contactWidth = .655 + .151 * min(fwidth(uv.x), 2.5);
    float contact = exp2(-lipY * lipY/(contactWidth * contactWidth)) * (1 - smoothstep(17, 25, side));
    float cornerLip = exp2(-.063 * (x - 21.1) * (x - 21.1) - .49 * (uv.x - 928.1) * (uv.x - 928.1));
    float lipTone = exp2(-.019 * (x - 8) * (x - 8) - .024 * (uv.x - 932) * (uv.x - 932));
    float moist = exp2(-.026 * x * x - 1.42 * (uv.x - 939.4) * (uv.x - 939.4));
    float ridges = sin(4.3 * uv.y + .93 * uv.x) + .61 * sin(8.2 * uv.y + 1.71 * uv.x) + .42 * cos(1.68 * uv.y - 2.51 * uv.x);
    float arcBow = exp2(-.054 * (x - 4) * (x - 4) - .035 * (uv.x - 924) * (uv.x - 924));
    float lipRim = exp2(-.014 * x * x - .77 * (uv.x - 917.9) * (uv.x - 917.9));
    float curve = exp2(-.038 * (x - 17) * (x - 17) - .045 * (uv.x - 928) * (uv.x - 928));
    float lowerLip = exp2(-.026 * (x - 7) * (x - 7) - .09 * (uv.x - 938.4) * (uv.x - 938.4));
    c *= 1 - .064 * arcBow - .084 * lowerLip + .12 * curve + .119 * junction - .314 * cornerLip;
    c *= (1 - .701 * contact * lerp(.35, 1, detailVis)) * (1 - lipTone * float3(.061, .27, .232));
    c += detailVis * moist * (.028 * max(0, ridges) - .013) * float3(1, .97, .95);
    c += lipRim * float3(1, .943, .876) * .076;
    c += exp2(-.014 * x * x - 1.4 * (uv.x - 940.2) * (uv.x - 940.2)) * detailVis * float3(1, .84, .87) * .029;

    float stained = exp2(-.015 * (side - 6) * (side - 6) - .11 * (uv.x - 920.8) * (uv.x - 920.8));
    float flesh = exp2(-.0047 * side * side - .063 * (uv.x - 939) * (uv.x - 939));
    float creaseHue = exp2(-.022 * (side - 18) * (side - 18) - .096 * lipY * lipY);
    float rimHeight = uv.x - 939.54 + .22 * sin(1.09 * side);
    float fleck = exp2(-.022 * side * side - .56 * rimHeight * rimHeight);
    float glossRidge = max(0, sin(4.04 * uv.y + .176 * uv.x) * .62 + sin(3.3 * uv.y - .632 * uv.x) * .73 - .05);
    float tintWeight = saturate(4.7 * (albedo.r - albedo.g));
    c *= 1 - stained * float3(.027, .077, .077);
    c *= 1 - flesh * float3(.049, -.052, -.052);
    c += creaseHue * .014 + float3(.017, .002, .003) * tintWeight * bead;
    // 唇彩下的透光随肤色衰减。反光在近景分成短小的点，随视角和唇彩光泽变化。
    float warm = 1 - smoothstep(.675, .834, tint.g);
    float volume = exp2(-.0027 * side * side - .0059 * (uv.x - 933) * (uv.x - 933));
    c *= 1 - .496 * warm * volume * float3(.52, 1, 1);
    c *= 1 - .218 * (1 - smoothstep(.79, .945, tint.r)) * chinRoll;
    float gloss = .17 + 1.44 * lipResponse.x;
    float close = (1 - smoothstep(.29, .97, fwidth(uv.y))) * saturate(abs(dot(n, v)));
    float pores = sin(7.71 * uv.y - .773 * uv.x + .31 * cos(uv.x * .604)) +
                  .71 * sin(4.77 * uv.y + .293 * uv.x) + .39 * sin(15.21 * uv.y + .726 * uv.x);
    float noise = frac(dot(sin(floor(uv * float2(3.7, 6.8)) * float2(.7169, .7149)), float2(37.429, 183.24)));
    float grain = saturate(.092 + .28 * sin(8.31 * uv.y + .48 * uv.x) + .16 * sin(4.671 * uv.y - .626 * uv.x) +
                           .53 * noise + .16 * cos(17.63 * uv.y + 1.01 * uv.x));
    float glintY = uv.x - 939.6 - .23 * cos(uv.y * 1.76);
    float glint = exp2(-1.37 * glintY * glintY - .021 * side * side);
    float topY = uv.x - 918.62 - .61 * cos(side * .67);
    float highlight = .067 * pow(grain, 5) + .089 * pow(grain, 19) + .018 * saturate(pores - 1.11) * smoothstep(.25, .69, noise);
    c *= 1 + .012 * close * pores * flesh;
    c += gloss * detailVis * fleck * .029 * glossRidge * float3(1, .96, 1);
    c += gloss * close * glint * (highlight - .005) * float3(1, .982, 1.031);
    c += gloss * close * .019 * exp2(-.41 * topY * topY - .04 * side * side) * float3(.93, .98, 1);
    return c;
}

// 直接以金属度和光滑度纹理描述的饰件。把高增益染料与镜面亮度分开，避免将浅色织物一同压暗。
float3 CoatedAccessory(float3 c, float3 pigment, float3 r, float3 n, float3 h, float face,
                   float gloss, float metal)
{
    float key = pow(saturate(dot(n, h)), 107);
    float side = abs(r.x + .12) - .74;
    float panel = exp2(-243 * side * side - 2.48 * r.y * r.y);
    float contrast = max(tint.r, max(tint.g, tint.b));
    float hdr = smoothstep(1.55, 2.5, contrast);
    float polished = smoothstep(.41, .86, metal);
    float3 color = c * lerp(.984, lerp(.83, .014, polished) * float3(.87, 1, .926), hdr);
    float value = dot(color, float3(.27, .62, .11));
    color = max(0, lerp(value.xxx, color, lerp(2.26, 1.04, hdr)));
    color *= lerp(lerp(1.12, .47, polished), 1, hdr);
    float3 source = pigment * float3(1, .84, .69);
    float disc = pow(face, 99);
    float beam = exp2(-108 * (r.y + .46) * (r.y + .46) - 3.45 * r.x * r.x) * smoothstep(.27, .79, r.z);
    float light = lerp(.004 * panel + .023 * disc + .029 * beam,
                       .17 * disc + .061 * key + .001 * panel, hdr);
    float reflection = exp2(-89.0 * (r.x + .16) * (r.x + .16) - 4.7 * r.y * r.y) * smoothstep(.28, .73, r.z);
    light += (1 - hdr) * (.024 * reflection + .009 * pow(face, 22));
    color += source * (light + .031 * key) * polished * smoothstep(.24, .69, gloss) * settings.x;
    return color;
}

// 纤维、镶边和金属片可共用一张图集。磨砂区域以底色为主，光滑区域补足窄亮边。
float3 CoatedFabric(float3 c, float3 dye, float3 r, float3 n, float3 v, float3 h, float face,
                  float gloss, float metal, float visibility)
{
    // 手套通常复用衣料图集，弧面上的窄灯带要弱于平直的金属板。
    float sleeve = fabricTint.w;
    float front = smoothstep(.2, .75, v.z);
    float side = smoothstep(.12, .83, abs(v.x));
    float level = max(dye.r, max(dye.g, dye.b));
    float gold = smoothstep(.028, .27, dye.r - dye.b);
    float luster = smoothstep(.24, .69, gloss);
    float angle = lerp(.84, 1, face) * lerp(1, .91, luster) * lerp(1, .69, gold);
    float strength = lerp(1, .71, front) * lerp(1, .72, side);
    c *= lerp(1.05, .92, smoothstep(.065, .35, level)) * angle * strength;
    c *= float3(1, .77, .69) * lerp(.97, .22, sleeve);
    float cool = smoothstep(-.08, .077, dye.b - dye.g);
    float soft = 1 - smoothstep(.11, .82, metal);
    c = lerp(c, dye * float3(.15, .22, .41) * .66, soft * cool * .83);

    float lobe = pow(saturate(dot(n, h)), 72.0);
    float lamp = exp2(-259 * (r.y - .029) * (r.y - .029) - 3 * r.x * r.x);
    float strip = exp2(-161 * (r.x + .11) * (r.x + .11) - 3.6 * (r.y - .24) * (r.y - .24));
    float panel = pow(saturate(dot(r, normalize(float3(-.12, .19, .99)))), 109);
    float light = .65 * lobe + .19 * panel + (.033 * strip + .069 * lamp) * smoothstep(.31, .84, r.z);
    float3 white = lerp(dye * float3(.91, .84, .79) + .044, .081, sleeve);
    float3 spec = white * light * lerp(.71, .058, sleeve);
    float beam = pow(saturate(dot(r, normalize(float3(-.017, .06, 1)))), 156);
    float glint = .56 * pow(face, 52.0) + .67 * beam + .017 * strip;
    spec += float3(1, .94, .88) * glint * lerp(.96, .24, sleeve);
    return c + spec * smoothstep(.41, .86, metal) * luster * lerp(.68, 1, visibility) * settings.x;
}

// 带分区遮罩的双面织物。以法线和视线计算缎带高光，
// 利用染色区的金属度区分绣线与底布，保留透明边缘的原始覆盖率。
float3 Satin(float3 c, float3 pigment, float3 n, float3 v, Fragment f, float visibility,
             bool accessory, float4 zone, float opacity)
{
    float3 dye = saturate(pigment);
    float peak = max(dye.r, max(dye.g, dye.b));
    float luma = dot(dye, float3(.22, .66, .12));
    float chroma = (peak - min(dye.r, min(dye.g, dye.b))) / max(.003, peak);
    float color = smoothstep(.13, .62, chroma) * smoothstep(.03, .29, peak);
    float3 r = reflect(-v, n);
    float facing = saturate(dot(v, n));
    float outer = smoothstep(-.17, .36, dot(normalize(f.normal), v));
    float band = exp2(-141 * (abs(r.x)-.074) * (abs(r.x)-.074) - 4 * r.y * r.y);
    float scatter = pow(facing, 16);
    float4 bump = normalImage.SampleBias(normalSampler, f.uv * normalUV.xy + normalUV.zw, -1.15);
    float2 slope = surface.x > 0 ? float2(bump.r*bump.a, bump.g) - .5 : 0;
    float3 fiber = max(.0001, lerp(luma.xxx, dye, accessory ? 1.87 : 1.76));
    float3 tone = lerp(1, dye / max(.01, peak), accessory ? .68 : .39);
    if (accessory)
    {
        float grain = saturate(length(slope) * 2.4);
        float env = lerp(.91, 1, outer) * lerp(.51, 1.19, facing);
        float3 coated = pow(fiber, 1.29);
        float3 lit = coated * tone * 1.84 * env * lerp(.91, 1, visibility);
        lit += .18 * (.08 * band + .14 * scatter + .037) * coated;
        return lerp(c * float3(.89, .81, .75), lit * (1 - .41 * grain), color);
    }

    // 漫反射保留纹理明度。高饱和染料在幂运算前限制峰值，避免压平绣线细节。
    float3 thread = pow(min(fiber, 1.32), 1.61) * tone;
    float side = smoothstep(.11, .92, abs(v.x));
    float direct = lerp(.38, 1.47, pow(facing, 1.12)) * lerp(.47, 1, smoothstep(.05, .38, peak));
    float3 base = thread * direct * 1.29 * lerp(.77, 1, abs(v.z));
    float3 gloss = lerp(float3(1.02, .91, .85), thread / max(.16, peak), .61);
    float beam = pow(saturate(abs(dot(r, normalize(float3(.13, .24, 1))))), 89);
    float lamp = .41 * pow(facing, 48) + .34 * scatter + .54 * beam + .21 * band + .07;
    float ao = lerp(1, saturate(1 - zone.b) * 1.27, .64);
    float raised = saturate((zone.r-.48) * 2.5 + .16);
    float3 lit = base * lerp(.79, 1, smoothstep(.41, .97, opacity));
    lit += gloss * lamp * ao * lerp(.66, 1, outer);
    lit *= lerp(.66, 1, outer);

    // 在织物折线两侧形成细窄的反射带，提亮朝向光源的绣线。
    float2 across = float2(-v.z, v.x) * rsqrt(max(.0001, dot(v.xz, v.xz)));
    float tilt = dot(n.xz, across) - .079;
    float glint = exp2(-47 * tilt * tilt - 2.1 * n.y * n.y) * lerp(.61, 1, side);
    float3 silk = lerp(float3(1, .66, .51), dye, .44);
    float spec = pow(saturate(.45 + 1.76 * (slope.y - slope.x)), 5);
    float fleck = pow(saturate(zone.r - zone.b + spec * .63 + .17), 3);
    float detail = smoothstep(.17, .6, max(abs(slope.x), abs(slope.y)) * 1.88);
    float key = pow(facing, 7) * ao;
    lit += lerp(silk, gloss, .21) * key * (.59 * fleck + .85 * detail * spec);
    lit *= 1 - .32 * detail;
    lit += silk * ((.21 * glint + .25 * beam) * ao + .22 * raised * facing * facing * peak);
    float inlay = saturate(2.17 * (1.39 * zone.r + .39 * smoothstep(.04, .36, luma) - 1.26));
    // 薄纱的环境透光与迎光绣线分开计算。透射只作用在透光的薄层。
    float through = saturate(weave.z * (1 - opacity));
    float forward = pow(saturate(dot(-v, reflect(v,n))), max(.01, fabricTint.y));
    // 透射给薄纱染色，密实的金属绣线遮挡背光。避免整片发亮而冲掉纹样。
    float threadMask = saturate(max(inlay, raised * smoothstep(.09, .48, luma)));
    lit += dye * through * (.26 * fabricTint.x + forward * weave.w) * ao * (1 - threadMask);
    float trim = smoothstep(.24,.61,luma) * raised;
    lit += lerp(sqrt(dye),1,.24) * trim * (.17 + .58 * key) * ao;
    lit += lerp(float3(1, .81, .65), dye, .19) * inlay *
           ((1.32 * key + .78 * detail) * lerp(.25, 1, opacity) + .85 * spec);
    lit *= lerp(.56, 1, smoothstep(.27, .98, opacity)) * lerp(.9, 1, visibility);
    lit *= lerp(.64, 1, color) * lerp(.59, 1, smoothstep(.02, .87, facing));
    return lerp(c, lit, .81);
}

// 将反射向量投到水平观察方向的坐标系。绕人物观察时灯带连续移动，侧视时也可见。
float3 ReflectedView(float3 n, float3 v)
{
    float3 r = reflect(-v, n);
    float2 view = v.xz * rsqrt(max(.00001, dot(v.xz, v.xz)));
    return float3(dot(r.xz, float2(view.y, -view.x)), r.y, dot(r.xz, view));
}

// 分区涂层的暗色纤维和高亮镶边共用一张法线。透光量小的暗部保留窄反射和掠射处的冷色。
float3 LacqueredCloth(float3 c, float3 pigment, float3 n, float3 v, float3 h, float3 normal,
                      float visibility, float metal, float extraMetal, float smoothness)
{
    float mask = smoothstep(.62, .78, metal) * smoothstep(.49, .63, smoothness) *
                 (1 - smoothstep(.025, .29, extraMetal));
    if (mask < .001)
        return c;

    float3 dye = max(.0001, pigment);
    float high = max(dye.r, max(dye.g, dye.b));
    float chroma = (high - min(dye.r, min(dye.g, dye.b))) / max(.006, high);
    float color = smoothstep(.33, .53, chroma) * (1 - smoothstep(.84, .97, chroma));
    float front = smoothstep(.19, .84, v.z);
    float rear = smoothstep(.23, .86, -v.z);
    float side = 1 - front - rear;
    float3 r = ReflectedView(n, v);
    float x = r.x - .075 - .023 * side + .04 * rear;
    float y = r.y + .033;
    float facing = saturate(dot(n, v));
    float spot = pow(saturate(r.z + .041 * r.y), 16);
    float beam = exp2(-(39 - 24 * side) * x * x - 4.1 * y * y) * smoothstep(.17, .82, r.z);
    beam *= 1 - .79 * rear * smoothstep(.09, .52, abs(y));
    float edges = exp2(-116 * (abs(x)-.62)*(abs(x)-.62) - 1.46*y*y) * smoothstep(.07, .67, r.z);
    float tube = .147 * spot + .93 * beam + .008 * edges;
    float glint = pow(saturate(dot(n, h)), 153);
    float3 hue = pow(dye / high, 1.18);
    float3 lamp = lerp(float3(.78,.84,1.21), hue * float3(1.23,1.14,1.06), .52 * color);
    float shine = tube * (.82 * front + .93 * side + .29 * rear) + .16 * glint;
    float intensity = lerp(.043, 1, color) * smoothstep(.004, .026, high);
    float3 luster = lamp * shine * intensity * lerp(.79, 1, visibility);
    float3 fiber = dye * (.116 * lerp(.23, 1, facing) + .31 * pow(facing, 11));
    fiber = (fiber + 1.18 * luster) * float3(.84, .95, 1.23);
    float3 silver = pow(dye, 1.54) * (.023 + .38 * pow(facing, 15) + 1.6 * tube + .76 * glint);
    silver += float3(.72, .89, 1) * .051 * pow(facing, 45);
    float3 lit = lerp(fiber, silver, smoothstep(.071, .15, high));
    float outer = smoothstep(-.22, .17, dot(normal, v));
    return lerp(c, lit * lerp(.31, 1, outer), .86 * mask);
}

// 金属饰件通过颜色遮罩分别控制镶嵌、金箔和磨砂区域。保留局部凹凸和双面翻折处的遮光。
float3 Foil(float3 c, float3 pigment, float3 n, float3 v, float3 h, float3 normal,
            float visibility, float metal, float extraMetal, float smoothness)
{
    float mask = smoothstep(.82, .98, metal) * smoothstep(.48, .59, smoothness) *
                 smoothstep(.014, .29, pigment.g + pigment.b);
    if (mask < .001)
        return c;
    float3 dye = max(.00001, pigment);
    float high = max(dye.r, max(dye.g, dye.b));
    float chroma = (high - min(dye.r, min(dye.g, dye.b))) / max(.006, high);
    float bright = smoothstep(.09, .38, high);
    float gold = smoothstep(.024, .24, dye.r - dye.b);
    float foil = smoothstep(.06, .21, extraMetal);
    float outer = smoothstep(-.24, .21, dot(normal, v));
    float rear = smoothstep(.16, .82, -v.z);
    float front = smoothstep(.16, .82, v.z);
    float side = 1 - front - rear;
    float3 center = dot(normal, v) < 0 ? -normal : normal;
    float3 fiber = normalize(lerp(center, n, lerp(.76, .41, rear)));
    float facing = saturate(dot(fiber, v));
    float3 r = ReflectedView(fiber, v);
    float x = r.x + .016 + .041 * side + .056 * rear;
    float y = r.y - .11 - .18 * rear;
    float spot = pow(saturate(r.z + .047 * r.y), 19);
    float ring = exp2(-83 * (abs(x)-.64)*(abs(x)-.64) - 2.1*y*y) * smoothstep(-.13, .67, r.z);
    float tube = exp2(-51*x*x - 2.7*y*y) * smoothstep(.16, .69, r.z);
    float pin = exp2(-182*(x-.12)*(x-.12) - 5.1*y*y) * smoothstep(.16, .69, r.z);
    float loft = exp2(-14*(y-.18)*(y-.18) - 1.2*x*x) * smoothstep(-.91, .67, r.z);
    float strip = exp2(-149*(abs(x)-.27)*(abs(x)-.27) - 2.6*y*y) * smoothstep(-.09, .78, r.z);
    float key = exp2(-8*(x+.04)*(x+.04) - 8*(y-.41)*(y-.41)) * smoothstep(.14, .74, r.z);
    float lamp = .1*tube + .076*loft + .53*spot + .186*pin + .087*strip + .39*key*rear;
    lamp += .026 * pow(facing, 7) + .003 * pow(1 - facing, 3) + .037 * ring;
    float glint = pow(saturate(dot(n,h)), 111);
    float3 hue = pow(dye, 1.19) * lerp(float3(.94, 1, 1.07), float3(1.18, .95, .91), gold);
    float3 tint = lerp(float3(.81, .88, 1.07), hue, bright);
    tint = lerp(tint, tint * tint, .29 * saturate(chroma));
    float3 ore = pow(dye, .64) + pow(max(.001, dye) * .52, 2.2);
    tint = lerp(tint, ore, foil * .65 * smoothstep(.15, .65, chroma));
    float spec = lamp * (.72 * front + 1.69 * rear + .16 * side) + .75 * glint;
    float3 lit = tint * spec * lerp(.89, 1, visibility) * lerp(.079, 1, bright);
    lit *= lerp(1, 1.16, foil) * lerp(.39, 1, outer);
    float3 inlay = (dye + .13 * pow(dye, .49)) * pow(facing, 24) * .36 + float3(.88,.92,1) * glint;
    lit += .002 * dye + inlay * lerp(.02, 1, foil) * .75 + c * .36 * (1 - gold) * (1 - facing);
    return lerp(c, lit + .026 * c, .94 * mask);
}

// 分区染色的漆皮没有单独的反射图。较宽的灯带跟随靴筒弧度，细高光保留压纹的凹凸和遮蔽。
float3 PatentLeather(float3 c, float3 pigment, float3 n, float3 v, float3 h, float3 center, float3 zone, float visibility)
{
    float facing = dot(center, v);
    float3 normal = normalize(lerp(facing < 0 ? -center : center, n, .78));
    float3 across = normalize(float3(-v.z, .0001, v.x));
    float side = smoothstep(.19, .82, abs(v.x));
    float rear = smoothstep(.19, .82, -v.z);
    float outer = smoothstep(-.19, .26, facing);
    float x = dot(normal, across) - .096 + side * .053;
    float y = normal.y + .173 - side * .011;
    float strip = exp2(-146 * x * x - 41 * y * y);
    float2 edge = float2(abs(x) - .71, y - .07);
    float rim = exp2(-142 * edge.x * edge.x - 29 * edge.y * edge.y);
    float slope = dot(n, across) - .01;
    float beam = exp2(-437 * slope * slope - 19 * n.y * n.y);
    float taper = 1 - .86 * side * smoothstep(-.19, .061, normal.y);
    float glint = pow(saturate(dot(n, h)), 161);
    float shine = 1.96 * strip * taper + .009 * rim + .105 * glint + .053 * beam;
    float source = lerp(1, .67, side) * lerp(1, .085, rear);
    float spec = lerp(.45, 1, zone.r) * lerp(.71, 1, zone.g);
    float occ = (1 - .91 * zone.b) * lerp(.61, 1, visibility);
    float3 light = float3(.94, 1, 1.13) * spec * source * occ * lerp(.23, 1, outer);
    float3 dye = pow(max(.00001, pigment), 1.37) * .066 * lerp(1, .48, side) * float3(.91, .94, 1.09);
    float glossy = shine + .009 * pow(saturate(dot(v, normal)), 6);
    return c * .174 * lerp(1, .57, side) + dye + light * glossy * settings.x;
}

// 同一套面料可以覆盖披肩、金属扣和鞋面。粗糙度图的局部差异保留织纹，
// 大范围的亮度变化由表面法线与入射角决定。
float3 WovenCloth(float3 c, float3 pigment, float3 n, float3 v, float3 l, float3 bounceDir,
                   Fragment f, float3 zone, float visibility)
{
    float bright = dot(pigment, float3(.25, .65, .10));
    float pale = smoothstep(.081, .236, bright);
    float hardware = smoothstep(.51, .76, zone.b);
    float broad = finishImage.SampleLevel(texSampler, f.uv, 3.6).r;
    float facing = saturate(dot(normalize(f.normal), v));
    float local = saturate(dot(n, v));
    float rear = smoothstep(.1, .95, -v.z);
    float3 ray = reflect(-v, n);
    float3 lampDir = normalize(lerp(l, bounceDir, rear) + float3(0, .34, 0));
    float mount = saturate(dot(n, normalize(lampDir + v)));
    float tube = exp2(-139 * pow(abs(ray.y - .22), 2) - 61 * pow(abs(abs(ray.x) - .51), 2));
    float flash = pow(saturate(dot(ray, normalize(float3(.93, .48, .21)))), 12);
    float panel = pow(saturate(dot(n, normalize(v + float3(-.57, .41, .53)))), 38);
    float diffuse = .214 + .036 * saturate(dot(n, l)) + .14 * saturate(dot(n, bounceDir));
    diffuse += .372 * local + .27 * facing;
    diffuse *= lerp(.76, 1, visibility) * (1 + .096 * (1 - abs(v.z)));
    float3 specular = float3(.86, .85, 1.16);
    float3 dye = lerp(bright.xxx, pigment, 1.29);
    float spec = .13 * pow(mount, 82) + .018 * pow(mount, 11) + .031 * flash + .009 * pow(1 - local, 4);
    spec *= exp2(.88 * (.44 - zone.r)) * lerp(.43, 1, visibility);
    float cut = lerp(.91, 1, smoothstep(.13, .57, zone.r));
    float thread = exp2(.28 * (zone.r - .54) + .92 * (zone.r - broad));
    float3 fabric = dye * float3(.944, .969, 1.096) * cut * thread * diffuse * .974;
    fabric *= 1 - .71 * pow(1 - facing, 2);
    fabric += pale * float3(.94, .96, 1.07) * .084 * smoothstep(.19, .83, facing);
    fabric += specular * (spec * (.23 + .93 * hardware) + hardware * (.051 * panel + .035 * pow(local, 18) * zone.r));
    float2 fine = normalImage.SampleBias(normalSampler, f.uv * normalUV.xy + normalUV.zw, -.83).ag;
    float contrast = .94 * (zone.r - broad) + .21 * (fine.x + fine.y - 1);
    float dark = .783 * lerp(.55 + .51 * facing, diffuse, .14);
    dark *= 1 - .257 * hardware + .118 * saturate(n.y + .12) - .102 * (1 - visibility);
    float3 coated = dye * dark * float3(.95, .928, 1.117) * exp2(contrast);
    float gloss = spec + .013 * pow(local, 17) + .114 * tube + .083 * panel;
    coated += specular * gloss * (.16 + .084 * hardware + .059 * zone.r) * visibility;
    coated -= float3(1, .92, .66) * .069 * pow(max(0, bright), .94);
    float shoe = fabricTint.w;
    fabric *= lerp(1, .766 * (1 + .41 * (zone.r - .37)), shoe);
    float3 color = lerp(coated, fabric, saturate(pale + shoe));
    return max(0, lerp(c, color, settings.y == 0 ? .84 : .873));
}

// 带帽檐的皮质面料。帽檐下方缺少顶光，亮色饰面和缝边对柔光箱的反射则更强。
float3 Visor(float3 c, float3 pigment, float3 n, float3 v, float3 h, float3 p, float fill,
             float bounce, float visibility)
{
    float facing = saturate(dot(n, v));
    float bright = smoothstep(.066, .22, dot(pigment, float3(.26, .63, .11)));
    float front = smoothstep(.41, 1.19, p.z);
    float lower = 1 - smoothstep(.31, .84, p.y);
    float crown = smoothstep(.93, 1.16, p.y);
    float tip = smoothstep(1.41, 1.66, p.y);
    float3 ray = reflect(-v, n);
    float strip = exp2(-37 * pow(abs(ray.y - .051), 2) - 5.8 * pow(abs(ray.x - .396), 2));
    float lamp = exp2(-133 * pow(abs(ray.y + .31), 2) - 5 * ray.x * ray.x) * smoothstep(-.04, .51, ray.z);
    float diffuse = .576 + .17 * facing + .27 * fill + .092 * bounce + .22 * tip;
    diffuse *= 1 + .137 * bright + .161 * lower + .28 * crown - .177 * front;
    float spec = .068 * pow(saturate(dot(n, h)), 24) + .064 * pow(facing, 17) + .011 * pow(1 - facing, 4);
    spec += .093 * lamp + .11 * strip;
    float3 color = pigment * float3(1.092, .95, 1.36) * diffuse;
    color += spec * float3(.97, .9, 1.19) * (.12 + .62 * bright) * settings.x;
    color *= lerp(.52, 1, visibility) * lerp(.891, 1, front);
    color += float3(.0033, .0018, .0026) * lower;
    color *= lerp(.493, 1, saturate(.61 + saturate(n.y) - .2 * lower));
    return max(0, lerp(c * .397, color, .57));
}

// 光滑的小型金属饰品。主反射使用原始曲面法线，避免细法线图切断整条高光。
float3 PolishedMetal(float3 c, float3 normal, float3 v, float visibility)
{
    float3 n = normalize(normal);
    float3 ray = reflect(-v, n);
    float facing = saturate(abs(dot(n, v)));
    float band = exp2(-1024 * pow(abs(facing - .964), 2));
    float strip = exp2(-71 * pow(abs(ray.y - .051), 2) - 20 * pow(abs(ray.z - .16), 2));
    float upper = pow(saturate(dot(ray, normalize(float3(.22, .46, .82)))), 74);
    float lower = pow(saturate(dot(ray, normalize(float3(-.81, -.61, .11)))), 37);
    float bar = exp2(-47 * pow(abs(ray.y - .14), 2) - 9 * pow(abs(ray.z - .29), 2));
    float shine = 1.43 * strip * smoothstep(.3, .93, ray.x) + .47 * upper + .146 * lower + .084 * bar;
    shine += band * lerp(.004, .069, smoothstep(.54, .98, abs(v.x)));
    float3 tint = c * float3(.048, .034, .04) + float3(.0021, .0016, .002);
    return tint + float3(.91, .89, 1.06) * shine * settings.x * lerp(.34, 1, visibility);
}

// 发丝沿两条半角向量形成不同宽度的反射带。输入来自独立材质或随卡的切线和法线。
float FiberBand(float offset, float sharpness)
{
    return exp2(-sharpness * offset * offset);
}

// 阴影、透射与染料的联合响应。校正在线性空间中以曝光级为单位，避免改变发片的深度覆盖率。
float FiberExposure(Fragment f, float3 c, float3 albedo, float3 n, float3 v, float3 contour,
                    float3 source, float3 halfDir, float3 second, float3 tangent, float height,
                    float visibility, float opacity, float alpha, float filtered, float locks)
{
    float high = max(albedo.r, max(albedo.g, albedo.b));
    float low = min(albedo.r, min(albedo.g, albedo.b));
    float spread = high - low;
    float dark = 1 - smoothstep(.011, .165, high);
    float pale = smoothstep(.075, .52, low);
    float vivid = smoothstep(.016, .64, spread);
    float silver = 1 - smoothstep(.01, .15, spread);
    float golden = smoothstep(.04, .18, albedo.r - albedo.b);
    float dye = dot(albedo, float3(.26, .62, .12));
    float specular = dot(hairSpecular.rgb, .333333);
    float polish = smoothstep(.47, .89, specular) * smoothstep(.1, .45, hairSpecular.w);
    float shine = saturate(sampling.y * .063);
    float trans = settings.z < 0 ? 1 : 0;
    float bundle = diffuse.SampleBias(texSampler, f.uv, 2.24).a;
    float4 fineMap = normalImage.SampleBias(normalSampler, f.uv * normalUV.xy + normalUV.zw, -.45);
    float4 atlas = normalImage.SampleBias(normalSampler, f.uv * normalUV.xy + normalUV.zw, 1.9);
    float slope = surface.x > 0 ? 2 * fineMap.r * fineMap.a - 1 : 0;
    float coarse = surface.x > 0 ? 2 * atlas.r * atlas.a - 1 : 0;
    float lowG = surface.x > 0 ? 2 * atlas.g - 1 : 0;

    float3 ray = reflect(-v, n);
    float facing = dot(n, v);
    float outward = dot(contour, v);
    float along = dot(tangent, v);
    float rear = smoothstep(.16, .79, -contour.z);
    float primaryLobe = FiberBand(dot(tangent, halfDir) - .087 + .124 * slope, 67) * saturate(facing);
    float secondaryLobe = FiberBand(dot(tangent, second) - .026 + .096 * slope, 84) * saturate(facing);
    float crown = smoothstep(-.96, .89, height) - .52;
    float ends = smoothstep(-4.74, -.3, height) - .74;
    float neck = smoothstep(-2.31, -.4, height);
    float fringe = FiberBand(height + .16 * along - .02 + .2 * rear + .091 * slope, 39) * saturate(outward);
    float tip = FiberBand(height - .723, 63) * saturate(outward);
    float side = FiberBand(height + .61, 13) * saturate(outward);
    float backBand = FiberBand(height + .28 * along + .16, 18) * saturate(dot(contour, halfDir));
    float sideBand = FiberBand(height - .28 * along - .16, 23) * saturate(outward);

    float correction = 0.122842 - 0.199198 * visibility - 0.076078 * f.drape - 0.020335 * n.y + 0.057646 * n.z -
                       0.052678 * dot(contour, halfDir) - 0.022305 * ray.z - 0.054101 * abs(tangent.y) -
                       0.065386 * dot(n, source) + 0.021590 * dot(contour, n) + 0.127704 * neck - 0.037774 * tip +
                       0.095185 * side + 0.071186 * lowG + 0.046655 * (opacity - bundle) + 0.039889 * bundle -
                       0.034739 * surface.w + 0.166664 * hairSpecular.w + 0.073311 * trans + 0.042187 * alpha -
                       0.057822 * spread - 0.083530 * dye - 0.026519 * golden;
    correction += dark * (0.030178 - 0.155706 * visibility - 0.051673 * n.x + 0.094696 * n.y - 0.026433 * n.z -
                          0.186997 * facing + 0.161070 * dot(contour, halfDir) - 0.050338 * ray.y -
                          0.064677 * ray.z - 0.061878 * abs(contour.x) - 0.059003 * abs(tangent.y) +
                          0.041921 * dot(n, source) + 0.158450 * outward + 0.075463 * dot(contour, n) +
                          0.081257 * FiberBand(dot(tangent, second)-.05, 64) + 0.064925 * primaryLobe +
                          0.082201 * secondaryLobe + 0.259791 * FiberBand(facing-1, 44) + 0.264648 * crown -
                          0.111244 * ends + 0.100050 * neck - 0.082087 * tip + 0.082254 * sideBand -
                          0.063275 * lowG - 0.147815 * surface.w - 0.165423 * specular +
                          0.087139 * hairSpecular.w - 0.034429 * trans - 0.066958 * polish + 0.035610 * alpha);
    correction += filtered * (0.124360 + 0.117046 * visibility - 0.045820 * f.drape - 0.052475 * n.y +
                              0.050775 * n.z + 0.090036 * facing - 0.085068 * dot(contour, halfDir) +
                              0.015744 * ray.x + 0.029443 * ray.y + 0.025850 * abs(tangent.y) -
                              0.048310 * dot(n, source) - 0.030217 * primaryLobe + 0.140762 * crown -
                              0.146419 * ends - 0.067932 * neck + 0.020628 * fringe - 0.034419 * tip -
                              0.020265 * coarse + 0.045855 * (opacity - bundle) - 0.136493 * surface.w -
                              0.228541 * specular + 0.059394 * shine - 0.071728 * polish + 0.025701 * alpha +
                              0.079378 * dye);
    correction += strandMap.w * (-0.044715 - 0.054278 * visibility + 0.274378 * f.drape + 0.042032 * n.z +
                                 0.097032 * facing - 0.055632 * abs(tangent.y) - 0.029145 * dot(n, source) -
                                 0.042713 * outward - 0.067508 * dot(contour, n) + 0.174620 * crown +
                                 0.061068 * neck - 0.094764 * surface.w + 0.068808 * specular +
                                 0.040333 * hairSpecular.w + 0.049710 * polish - 0.066053 * alpha +
                                 0.045882 * spread - 0.104927 * dye - 0.091756 * silver);
    correction += locks * (-0.184087 + 0.107700 * visibility + 0.184900 * f.drape + 0.009840 * n.x -
                           0.045200 * n.y + 0.064476 * dot(contour, halfDir) + 0.006853 * contour.z -
                           0.076261 * FiberBand(facing-1, 44) + 0.042248 * crown + 0.079088 * neck -
                           0.098667 * fringe - 0.111788 * side + 0.043410 * backBand + 0.066953 * surface.w -
                           0.103725 * trans - 0.122088 * spread - 0.079339 * dye + 0.111345 * silver);
    correction += pale * (-0.121994 + 0.133896 * visibility + 0.014278 * n.x - 0.047145 * n.y +
                          0.087868 * dot(contour, halfDir) + 0.069661 * ray.y + 0.001005 * contour.z -
                          0.024196 * dot(n, source) + 0.095799 * outward + 0.029572 * dot(contour, n) +
                          0.034795 * FiberBand(dot(tangent, halfDir)-.12, 21) - 0.059914 * crown -
                          0.066439 * ends - 0.067580 * neck - 0.039903 * side + 0.032639 * (opacity - bundle) +
                          0.002629 * trans - 0.041044 * dye);
    correction += vivid * (-0.035708 + 0.144984 * f.drape - 0.046965 * n.y - 0.092184 * facing -
                           0.027618 * dot(n, source) + 0.044735 * outward + 0.034384 * dot(contour, n) +
                           0.032443 * primaryLobe - 0.024406 * FiberBand(facing-1, 44) - 0.103836 * ends -
                           0.071704 * neck - 0.036139 * backBand - 0.030681 * sideBand - 0.049735 * bundle +
                           0.034239 * specular + 0.020442 * polish);

    // 避免把极暗的发梢提亮成一圈灰边。薄发片只接收部分散射光。
    float received = smoothstep(.006, .065, dot(c, float3(.26, .62, .12))) * smoothstep(.001, .045, high);
    float shell = lerp(1, smoothstep(.15, .93, opacity), .17);
    return exp2(clamp(1.67 * correction * received * shell, -.92, .88));
}

// 以头部空间的椭圆光斑和视线方向描述眼窝、颧骨与下颌的明暗过渡。
float LocalSoftLight(float3 pos, float height, float wide, float off, float size)
{
    float a = (abs(pos.x - .5) - off) / size;
    float b = (pos.y - height) / wide;
    return exp2(-a * a - b * b) * smoothstep(.55, .74, pos.z);
}

// 工作室灯条的角宽随粗糙度增加，辐射能量保持有限。灯光固定在世界坐标中。
float3 StudioRadiance(float3 r, float spread)
{
    float wide = .047 + .24 * spread;
    float tall = .83 + .12 * spread;
    float2 strip = (float2(r.x, r.x) - float2(.32, -.62)) / wide;
    float2 bank = exp2(-strip * strip - 2.1 * (r.y - .15) * (r.y - .15) / (tall * tall));
    float band = (abs(r.y) - .58) / (wide * 1.42);
    float rim = exp2(-band * band);
    float sky = .047 + .18 * saturate(r.y + .23);
    return float3(.80, .89, 1.13) * sky +
           (.065 / wide) * (bank.x * float3(2.42, 2.38, 2.55) +
                            bank.y * float3(1.45, 1.86, 2.38) + rim * float3(.69, .58, .57));
}

// 导出经纬图和预览沿用同一组反射条灯和远景。vp 的三个行向量是模型局部轴在世界中的方向。
float4 StudioPS(Background f) : SV_TARGET
{
    float lon = f.ndc.x * 3.14159265;
    float lat = f.ndc.y * 1.57079633;
    float3 local = float3(sin(lon) * cos(lat), sin(lat), cos(lon) * cos(lat));
    float3 d = normalize(mul(local, (float3x3)vp));
    if (settings.x == 2)
        return float4(.97 * WaterFront(d), 1);
    if (settings.x == 1)
        return float4(StudioRadiance(d, .034), 1);
    // 漫反射天光不含条灯或直射光，避免重复照亮。
    return float4(float3(.27, .30, .37) * (.86 + .31 * d.y + .35 * saturate(-d.z)), 1);
}

// 导体保留有色反射，绝缘体使用中性 F0。GGX 可见项采用高度相关 Smith 遮蔽。
float3 GlossSurface(float3 pigment, float3 n, float3 v, float3 l, float3 h, float metallic, float smoothness,
                    float ao, float visibility)
{
    float nv = max(.035, saturate(dot(n,v))), nl = saturate(dot(n,l));
    float nh = saturate(dot(n,h)), hv = saturate(dot(h,v));
    float rough = clamp(1 - smoothness, .12, .92);
    float a = max(.048, rough * rough);
    // 把像素内的微法线方差合并到 GGX 分布，减少细纹在转身时闪烁。底色仍按原分辨率采样。
    float3 dx = ddx(n), dy = ddy(n);
    float variance = min(.18, .22 * (dot(dx, dx) + dot(dy, dy)));
    float a2 = saturate(a * a + variance);
    a = sqrt(a2);
    float d = nh * nh * (a2 - 1) + 1;
    float dist = a2 / max(.0001, 3.141593 * d * d);
    float gv = nl * sqrt(nv * nv * (1 - a2) + a2);
    float gl = nv * sqrt(nl * nl * (1 - a2) + a2);
    float smith = .5 / max(.001, gv + gl);
    float3 f0 = lerp(.041.xxx, pigment, metallic);
    float3 spec = f0 + (1 - f0) * pow(1 - hv,5);
    float3 base = pigment * (1 - metallic);
    float3 direct = settings.x * nl * (base * (1 - spec) + 1.16 * spec * dist * smith) * lerp(.12,1,visibility);
    float3 r = reflect(-v,n);
    float3 fresnel = f0 + (max(f0, 1 - rough) - f0) * pow(1 - nv,5);
    float3 bounce = float3(.27,.30,.37) * (.86 + .31 * n.y + .35 * saturate(-n.z));
    float3 indirect = base * bounce + fresnel * StudioRadiance(r, a) * (1 - .46 * a);
    // 棚顶漫射屏和背面补光分别由法线和反射向量驱动。补光与强光共用材质粗糙度。
    float3 rear = backDirection.xyz;
    float back = saturate(dot(n, rear));
    float rearPanel = saturate(dot(r, rear));
    float3 fill = (base + .36 * fresnel) * back + fresnel * pow(rearPanel, lerp(96, 5, rough)) * 1.7;
    float3 rgb = direct + (indirect + fill * settings.x) * ao * lerp(.53, 1, visibility);
    float box = pow(saturate(dot(r, l)), lerp(168, 22, a));
    float sideLight = pow(saturate(abs(r.x * .91 + r.y * .29)), 18);
    float energy = settings.x * ao * lerp(.44, 1, visibility);
    float stability = (rough * rough + .038) / (a + .038);
    float filmFacing = smoothstep(.16, .94, nv);
    if (roughness.w == 2)
    {
        // 微晶面之间的多次反射产生带色漫射。对高能量的单次反射保留高光肩部。
        float3 multi = float3(.75,.911,1.1) * (.032 + .041*abs(n.y) + .022*back);
        rgb = multi + rgb * float3(.78,.92,1.06) * lerp(1.24, .60, saturate(dot(n,l)));
        rgb += energy * (stability * (.48*sideLight + 1.32*box) +
                         .065 * smoothstep(-.25,.65,r.y) + .066*abs(r.x));
    }
    else
    {
        // 亮条反射在金属及覆膜表面可见。掠射时有色导体向白色过渡。
        float width = .062 + a * .099;
        float off = (r.x - .12) / width;
        float horizon = (r.y - .24) / (.159 + a * .38);
        float beam = exp2(-off * off - 2.08 * r.y * r.y) * smoothstep(.6,.97,abs(r.z));
        float bank = exp2(-horizon * horizon - 6 * r.x * r.x);
        float3 film = lerp(.21.xxx, pow(max(pigment,.001),.39), metallic);
        float3 specular = film * (.062 / width) * (3.6 * beam + .77 * bank) * float3(.94,.98,1.16);
        if (roughness.w == 3)
        {
            // 染色织物的金属参数控制丝线反光比例。染料吸收从纤维之间返回的镜面光。
            float3 silk = lerp(specular * pigment, specular, .039 * smoothstep(.45,.81,smoothness));
            float3 yarnColor = pow(saturate(pigment), .6);
            // 尼龙涂层下的纤维会吸收透过表层的光，直接用无色金属 F0 会抬高暗部。
            float3 attenuate = lerp(1, yarnColor, smoothstep(.38,.8,metallic));
            float3 reflectedKey = yarnColor * spec * dist * smith * nl * visibility * settings.x;
            float under = saturate(dot(r,normalize(l - float3(0,.45,0))));
            float shimmer = pow(under, 47.) * (1 - saturate(a));
            float3 thread = (.082 + .29 * metallic) * (box + .29 * sideLight) * (.21 + pigment * .92);
            float3 yarn = lerp(1, saturate(pigment / max(.02,max(pigment.r,max(pigment.b,pigment.g)))), .52);
            float highlight = pow(saturate(dot(r,l)), 39) * smoothstep(.27,.78,smoothness);
            if (settings.w == 5)
            {
                float3 stripe = r - normalize(l - float3(0,.43,0));
                float strip = exp2(-154*stripe.y*stripe.y - 3*stripe.x*stripe.x) * under;
                float glowLine = .086 * highlight + smoothness * (.154 * shimmer + .142 * strip);
                rgb = (direct * .245 + indirect * .28 * ao) * attenuate + reflectedKey * .27 +
                      energy * (silk * .085 + .54 * thread + glowLine * yarn) * stability;
            }
            else
                rgb = direct * .27 + indirect * .32 * ao +
                      energy * (silk * .21 + thread + .28 * highlight * yarn) * stability;
        }
        else
        {
            // 复合表面的透明涂层有无色反射，底层金属保留有色反射。粗糙底布不能
            // 沿用涂层的白色灯带。以微表面斜率修正镜面能量，保留暗色底图的刻线。
            float smooth = smoothstep(.21, .74, smoothness);
            float clear = (1 - metallic) * smooth * smooth;
            float3 glaze = (.09 + .67 * metallic) * (box * 1.5 + sideLight * .18);
            float3 dark = lerp(rgb, rgb * .36, metallic);
            float3 filmSpec = (specular + glaze) * (.29 + .91 * filmFacing) * smooth;
            float strip = exp2(-19 * (1 - nv) - 4.5 * n.y * n.y);
            float lobe = pow(saturate(dot(r, l)), 27);
            float3 coating = (strip * .42 + lobe * .43) * clear * float3(.85, .92, 1.04);
            rgb = dark + energy * stability * (filmSpec + coating);
        }
    }
    // 色调映射保留高亮区的色相和纹理。
    float high = max(rgb.r,max(rgb.g,rgb.b));
    float excess = max(high - .48, 0);
    return rgb * ((high - excess + .51 * excess / (.51 + excess)) / max(1.e-5, high));
}

// 织物中的金属滚边和亮面丝线只接收方向性的高光，不改变无光照区的明度。
float3 TextileGlint(float3 pigment, float3 n, float3 v, float3 zone, float ao, float visibility)
{
    bool canvas = settings.w == 39;
    bool silk = settings.w == 5;
    float metal = canvas ? smoothstep(.49,.78,zone.b) : zone.r;
    float smoothness = canvas ? 1 - zone.r : zone.g;
    float3 r = reflect(-v,n);
    float rough = clamp(1-smoothness,.12,.9);
    float width = .009 + .028 * rough * rough;
    float3 dx = ddx(n), dy = ddy(n);
    float variance = min(.13,.13 * (dot(dx,dx)+dot(dy,dy)));
    float a = width + variance;
    float y = r.y - .42;
    // 表层丝线映出主光方向的窄条灯，不再让仰起的裙片映出一整片白带。
    float3 lampAxis = normalize(keyDirection.xyz + float3(0, .07, 0));
    if (silk)
        y = r.y - lampAxis.y;
    float soft = exp2(-y*y/a - 3.42*r.x*r.x) * smoothstep(.36,.78,abs(r.z));
    float side = abs(r.x) - .83;
    float edge = exp2(-side*side/a - 4*(r.y-.22)*(r.y-.22));
    float3 halfway = v + keyDirection.xyz;
    halfway *= rsqrt(max(1.e-7,dot(halfway,halfway)));
    float spot = pow(saturate(dot(halfway,n)), 5/a);
    float value = max(pigment.r,max(pigment.g,pigment.b));
    float3 dye = pigment / max(.013,value);
    float3 tint = lerp(1, sqrt(saturate(dye)), metal * (silk ? .9 : .68));
    float strength = (silk ? .137 : .092) * (.14 + .86 * metal) * smoothstep(.13,.78,smoothness);
    float lamp = soft + edge * .22 + spot * 1.2;
    if (silk)
    {
        float reflectivity = pow(saturate(dot(r,lampAxis)), 2.2 / a);
        float conductor = smoothstep(.62, .91, metal);
        float3 fillAxis = normalize(keyDirection.xyz - float3(0, .57, 0));
        float fill = pow(saturate(dot(r,fillAxis)), 1.4 / a);
        lamp = .21 * soft + .22 * edge + (.39 * spot + .14 * reflectivity + 1.43 * fill) * (1 + conductor);
        tint = lerp(tint,1,conductor * .58);
    }
    float aoTerm = canvas ? 1 : lerp(.25,1,ao);
    return settings.x * strength * tint * float3(.94,.99,1.13) * lamp * (width/a) * visibility * aoTerm;
}

// 单级立方图没有硬件预滤波。按光束在一个像素内扫过的范围取样，
// 限制在同一切面附近，避免跨棱边时把另一侧的反光带进来。
float3 FacetReflection(float3 direction, float rough)
{
    float3 dx = ddx(direction), dy = ddy(direction);
    float extent = min(.016, .003 + rough*.008);
    dx *= min(.29, extent * rsqrt(max(1.e-14,dot(dx,dx))));
    dy *= min(.29, extent * rsqrt(max(1.e-14,dot(dy,dy))));
    return .25 * (reflectedLight.SampleLevel(texSampler,direction + dx + .37*dy,0).rgb +
                  reflectedLight.SampleLevel(texSampler,direction - dx - .37*dy,0).rgb +
                  reflectedLight.SampleLevel(texSampler,direction + dy - .37*dx,0).rgb +
                  reflectedLight.SampleLevel(texSampler,direction - dy + .37*dx,0).rgb);
}

float3 CornealLight(Fragment f, float3 view, float3 light, float visibility)
{
    float3 axis = normalize(f.bindPosition);
    float3 right = normalize(f.tangent.xyz);
    float3 up = normalize(cross(axis,right));
    float3 halfAngle = normalize(view + light);
    float2 incident = float2(dot(halfAngle,right), -dot(halfAngle,up));
    float2 look = float2(dot(view,right), -dot(view,up));
    // 局部眼图的 u 从画面右侧向左增加。正面使用卡片给定的位置，掠射时逐渐减少位移。
    float2 offset = clamp(incident - float2(-.173,-.071), -.67, .67);
    float angle = saturate(dot(axis, view));
    float2 refractUV = f.uv - .006 * look * angle;
    float4 base = finishImage.SampleBias(texSampler, refractUV, -1.06);
    float2 reflectUV = f.uv - float2(.043,.042) * offset;
    float glint = finishImage.SampleBias(texSampler, reflectUV, -.42).a;
    float intensity = saturate(glint * (cornea.w > 1 ? 1.22 : 1.03));
    intensity *= smoothstep(.12,.53, angle) * lerp(.74,1,visibility);
    float3 reflected = pow(max(.0001,cornea.rgb),2.2) * (cornea.w > 1 ? 1.20 : 1.09);
    // 微弱的环境反光保持在角膜，作者高光有独立形状和透明度。
    return lerp(base.rgb, reflected * (.28 + .72 * settings.x), intensity);
}

float3 MaterialPigment(Fragment f, float4 tex, out float3 base, out float faceArea)
{
    bool hair = settings.y == 1, skin = settings.y == 3, brows = settings.y == 4;
    base = pow(max(tint.rgb, .008), 2.0);
    // 普通染色是伽马空间的颜色，高于白点的增益在线性空间保留。
    base /= max(1, tint.rgb);
    float3 albedo = tex.rgb * base;
    if (hair)
    {
        float strand = sqrt(dot(tex.rgb, float3(.25, .62, .13)));
        albedo = settings.w > 0 ? base * (.16 + 1.25 * strand) : tex.rgb * base;
    }
    if (brows)
        albedo = base * (.46 + .8 * tex.r);
    faceArea = 0;
    if (skin)
    {
        float value = dot(tex.rgb, float3(.3, .55, .15));
        // 头部包含脖子，颈根和躯干使用同一张图集，面部调色只在妆容区域内过渡。
        float2 uv = f.uv * 1024;
        faceArea = settings.w > 1.5 ? smoothstep(680, 772, uv.x) *
                   (1 - smoothstep(112, 174, abs(uv.y-529))) : 0;
        float3 balance = lerp(float3(.965, 1.228, 1.529), float3(.813, 1.261, 1.441), faceArea);
        albedo = lerp(tex.rgb, value.xxx, .242) * balance * pow(max(tint.rgb, .01), 1.05);
    }
    if (settings.y == 5)
    {
        float strength = saturate((1 - min(tint.r, min(tint.g, tint.b))) * 2.6);
        float gray = dot(tex.rgb, float3(.3, .55, .15));
        albedo = lerp(tex.rgb, gray.xxx * 2.1, strength) * base;
    }
    return albedo;
}

void SurfaceValues(float4 map, inout float4 zone, float3 response,
                   out float metal, out float gloss, out float extraMetal, out float packedAO)
{
    gloss = finish.x >= 2 ? zone.g : surface.z;
    float deltaGloss = response.x;
    if (deltaGloss != 0)
    {
        gloss = saturate(gloss + deltaGloss);
        zone.g = saturate(zone.g + deltaGloss);
        if (settings.w == 39)
            zone.r = saturate(zone.r - deltaGloss);
    }
    metal = (int(finish.x) & 1) ? zone.r : surface.w;
    extraMetal = (int(finish.x) & 1) ? 1 - zone.a : 0;
    packedAO = 1;
    if (surface.y == 3)
    {
        // MetGlossAndAO 按红绿通道分别调制金属度和光泽，蓝通道为附加阴影。
        metal *= map.r;
        gloss = lerp(gloss, map.g, .5);
        packedAO = 1 - map.b;
    }
    else if (surface.y == 4)
    {
        // MetallicRoughMap 的 A 是破损遮罩，不参与表面反光。
        metal = map.g * roughness.y;
        gloss = saturate((1 - map.r) * roughness.x + deltaGloss);
        packedAO = map.b;
    }
    else if (surface.y >= 5)
    {
        // RMA 和 MetallicSmoothnessMap 使用同一组数据的不同排列。
        float3 rma = surface.y == 5 ? map.rgb : map.brg;
        metal = rma.g;
        gloss = 1 - rma.r*roughness.x;
        packedAO = rma.b;
    }
    else if (surface.y > 0)
    {
        // 配套服饰中的全白金属度图表示保留区域参数。不能让一张白图把所有布料都变成镜面。
        gloss *= lerp(.31, 1, map.a);
        metal *= lerp(.18, 1, map.r);
        if (surface.y == 2)
        {
            metal = surface.w * pow(saturate(map.r), .59);
            gloss = lerp(finish.x, surface.z, map.a);
        }
    }
    if (response.y != 0)
    {
        metal = saturate(metal + response.y);
        zone.r = saturate(zone.r + response.y);
    }
    gloss = saturate(gloss + finish.w * (1 - gloss) * .48);
}

// 导出使用同一个参数块和材质采样器。输出行 0 对应 V=1，FBX 保留原始 UV。
// head.w 选择底色、切线法线、合并的金属度/粗糙度/AO 或自发光。
// 只保留与视线无关的物理通道，流光固定到当前时刻。
float4 BakePS(Background plane) : SV_TARGET
{
    Fragment f = (Fragment)0;
    f.uv = plane.ndc * .5 + .5;
    f.normal = float3(0, 0, 1);
    if (head.w == 0 || head.w == 3)
    {
        float4 tex = SampleGarment(f.uv, 0);
        float3 base;
        float faceArea;
        float3 color = MaterialPigment(f, tex, base, faceArea);
        if (head.w == 3)
        {
            float mask = surface.y > 0 ? glossImage.SampleLevel(texSampler, f.uv, 0).g : 1;
            float3 light = emission.rgb * (.31 * finish.z * mask) * color;
            if (emissiveColor.w > 0)
                light = FromDisplay(flowImage.SampleLevel(texSampler, f.uv * emissiveUV.xy + emissiveUV.zw, 0).rgb)
                        * emissiveColor.rgb * emissiveColor.w;
            if (fabricResponse.w > 0)
                light = tex.rgb * base * (.29 * fabricResponse.w);
            return float4(light / max(1,head.x), 1);
        }
        if (settings.y == 2)
        {
            // 角膜反光位置与视线有关。导出采用静态眼图，保留该卡片的虹膜和高光。
            color = tex.rgb;
            if (cornea.w > 0)
            {
                float4 iris = finishImage.SampleLevel(texSampler, f.uv, 0);
                float3 glint = pow(max(.0001,cornea.rgb), 2.2) * (cornea.w > 1 ? 1.20 : 1.09);
                color = lerp(iris.rgb, glint, saturate(iris.a * (cornea.w > 1 ? 1.22 : 1.03)));
            }
        }
        if (skinResponse.y > 0)
        {
            float2 p = (f.uv * 1024 - float2(704,352)) / float2(320,352);
            float4 makeup = finishImage.SampleLevel(texSampler, saturate(p), 0);
            if (all(p >= 0) && all(p <= 1))
                color = color * (1 - makeup.a) + makeup.rgb;
        }
        if (skinResponse.z > 0)
        {
            float2 p = (f.uv * 1024 - float2(728,400)) / 256;
            float4 decal = glossImage.SampleLevel(texSampler, saturate(p), 0);
            if (all(p >= 0) && all(p <= 1))
                color = color * (1 - decal.a) + decal.rgb;
        }
        tex.a = StrandOpacity(TaperBundle(tex,f), f);
        float a = settings.y == 6 && finish.y >= 0 ? tex.a : CoverageDensity(GarmentDensity(tex, f));
        return float4(fabricResponse.w > 0 ? 0 : color, saturate(a));
    }
    float3 reaction = 0;
    float2 slope = 0;
    if (surface.x > 0 || clothChannels.x + clothChannels.y > 0)
        slope = MaterialSlope(f,reaction);
    if (head.w == 1)
        return float4(.5 + .5 * normalize(float3(slope * (surface.x > 0 ? surface.x : 1), 1)), 1);

    float4 zone = finishImage.SampleLevel(texSampler, f.uv, 0);
    if (skinResponse.y > 0 || cornea.w > 0)
        zone = 0;
    float4 map = glossImage.SampleLevel(texSampler, f.uv, 0);
    float metal, gloss, extraMetal, packedAO;
    SurfaceValues(map, zone, reaction, metal, gloss, extraMetal, packedAO);
    float ao = (1 - zone.b * emission.w) * lerp(1, packedAO, emission.w) * saturate(1 - reaction.z);
    if (roughness.w == 1)
    {
        metal = map.r * surface.w;
        gloss = lerp(roughness.x, roughness.y, saturate(map.a));
    }
    if (roughness.w == 2)
    {
        metal = saturate(zone.r * 1.31);
        gloss = saturate(zone.g + .17);
    }
    if (settings.w == 39)
    {
        metal = smoothstep(.49,.78,zone.b);
        gloss = 1 - zone.r;
    }
    if (settings.y == 1 && strandRelief.z > 0)
    {
        float2 uv = f.uv * strandOcclusionUV.xy + strandOcclusionUV.zw;
        ao *= max(.10, strandOcclusion.Sample(strandOcclusionSampler, uv).g);
    }
    return float4(saturate(metal), 1 - saturate(gloss), saturate(ao), 1);
}

float4 PS(Fragment f, bool front : SV_IsFrontFace) : SV_TARGET
{
    bool filtered = FilterStrands();
    float4 tex = SampleGarment(f.uv, StrandBias(filtered));
    tex.a = StrandOpacity(TaperBundle(tex,f),f);
    bool locks = settings.y == 1 && sampling.w > 0;
    float alpha = SurfaceOpacity(tex, f, filtered, front);
    clip(alpha - .001);
    float3 n = normalize(f.normal);
    float3 v = normalize(eye.xyz - f.world);
    if (settings.y == 1)
    {
        // 发片的两面共用顶点。先统一到头部外侧，再混合少量几何法线，
        // 避免薄发片在轮廓处突然翻成一块亮面。
        float3 radial = (f.world - head.xyz) * float3(1,.4,1);
        radial *= rsqrt(max(1.e-8, dot(radial,radial)));
        float3 geom = cross(ddy(f.world),ddx(f.world));
        geom *= rsqrt(max(1.e-16, dot(geom,geom)));
        if (dot(geom,v) < 0)
            geom = -geom;
        if (dot(n,radial) < 0)
            n = -n;
        float fade = 1 - smoothstep(.11,.81,abs(dot(n,radial)));
        n = normalize(lerp(n,radial,.43*fade));
        n = normalize(lerp(n,geom,.22*fade));
    }
    if (dot(n, v) < 0)
        n = -n;
    float3 l = keyDirection.xyz;
    float3 h = normalize(v + l);
    bool hair = settings.y == 1, eyes = settings.y == 2, skin = settings.y == 3;
    bool brows = settings.y == 4;
    float visibility = eye.w > 0 ? Visibility(f.world, n, dot(n, l)) : 1;
    float3 clothEffect = 0;
    if (surface.x > 0 || clothChannels.x + clothChannels.y > 0)
        n = PerturbNormal(f, n, clothEffect);
    if (settings.z < 0 && settings.y >= 5 && fabricResponse.w == 0)
    {
        // 半透明纱线掠射时的光程更长，减少袜子轮廓透出背景的亮边。
        alpha = 1 - pow(saturate(1 - alpha), 1 / max(.26, abs(dot(n, v))));
    }
    float wrap = skin ? .76 : .19;
    float diffuseLight = saturate((dot(n, l) + wrap) / (1 + wrap));
    float3 base;
    float faceArea;
    float3 albedo = MaterialPigment(f, tex, base, faceArea);
    if (eyes)
        albedo = cornea.w > 0 ? CornealLight(f, v, l, visibility) : tex.rgb;
    float glossBias = settings.y == 6 ? -.36 : settings.y == 0 ? -.25 : 0;
    if (roughness.w > 0)
        glossBias = 0;
    float4 map = glossImage.SampleBias(texSampler, f.uv, glossBias);
    // 头部的独立彩绘只占图集的一角，预乘采样避免透明边缘的黑边。
    float2 paintUV = (f.uv * 1024 - float2(704,352)) / float2(320,352);
    float4 zone = finishImage.Sample(texSampler, skinResponse.y > 0 ? saturate(paintUV) : f.uv);
    float4 paint = 0;
    if (skinResponse.y > 0)
    {
        paint = zone;
        zone = 0;
    }
    float metal, gloss, extraMetal, packedAO;
    SurfaceValues(map, zone, clothEffect, metal, gloss, extraMetal, packedAO);
    bool fabric = settings.y >= 5 || settings.y == 0;
    float3 pigment = albedo;
    bool accessory = settings.y == 0;
    // 未提供独立表面贴图的分区面料通常以金属度控制缎面光泽。保留高金属区域的镜面反射。
    float polished = smoothstep(.56, .96, metal);
    float ribbon = surface.y <= 0 && finish.x >= 2 && settings.z <= 0 ? 1 : 0;
    float satin = ribbon * smoothstep(.31, .56, metal);
    float paintedMetal = (1 - ribbon) * polished * (accessory ? 1 : 0);
    if (fabric && surface.y != 2)
    {
        gloss *= lerp(.55, 1, polished);
        metal *= 1 - .31 * satin;
    }
    float strength = smoothstep(.17, .89, metal);
    if (fabric)
    {
        // 导体由有色镜面反射主导。高光保留金属原色，非金属反射以中性色为主。
        float coat = saturate(metal * 1.18);
        albedo *= lerp(1, .35 + .27 * pigment, coat);
    }
    float3 ambient = float3(.113, .132, .19) * (.96 + .18 * n.y);
    float fill = saturate(dot(n, normalize(float3(-.58, .32, .71))));
    // 背灯相对相机略向下，漫反射和轮廓的冷光来自同一个方向。
    float3 bounceDir = backDirection.xyz;
    float bounce = saturate((dot(n, bounceDir) + wrap) / (1 + wrap));
    ambient += float3(.188, .317, .38) * bounce * (.65 + .35 * settings.x);
    float softbox = saturate(dot(n, v)) * smoothstep(-.78, .76, -v.z);
    ambient += float3(.063, .069, .093) * softbox;
    if (skin)
        ambient += float3(.143, .108, .124) * (.38 + .62 * saturate(dot(n,v)));
    if (fabric)
        ambient += float3(.103, .127, .147) * saturate(dot(n,v));
    // 独立管线的常量 emission.w 保存环境遮蔽强度。直接照明和自发光不受影响。
    float occlusion = (1 - zone.b * emission.w) * lerp(1, packedAO, emission.w) * saturate(1 - clothEffect.z);
    ambient *= occlusion;
    float3 direct = float3(.892, .80, .742) * settings.x * diffuseLight;
    float3 c =
        albedo * ((ambient + .092 * fill) * lerp(.79, 1, visibility) + direct * lerp(.18, 1, visibility));
    if (skin)
    {
        // 宽正面柔光和皮肤的漫散射补偿，避免帽檐与刘海投下生硬黑块。
        float facing = saturate(dot(n, v));
        float3 soft = float3(.253, .256, .31) + float3(.21, .218, .22) * facing;
        soft += float3(.013, .074, .094) * (1 - faceArea) * (.49 + .51 * facing);
        c = albedo * (soft + .46 * ambient + direct * (.36 + .158 * visibility)) * lerp(.95, 1, visibility);
        if (settings.w > 1.5)
            c = FaceDiffuse(c, f, n, v, albedo, tex, facing);
    }

    float spec = pow(saturate(dot(h, n)), eyes ? 117 : hair ? 32 : skin ? 48 : lerp(19, 139, gloss));
    float rim = pow(1 - saturate(dot(v, n)), 3) * saturate(dot(n, float3(-.68, .55, -.57)));
    float3 flare = lerp(float3(.93, .95, 1), pigment * 1.16 + .011, saturate(metal * 1.30));
    float skinGloss = .013 + .041 * gloss + .024 * metal;
    float shine = eyes ? .19 : hair ? .023 : skin ? skinGloss : (.009 + .37 * gloss * gloss * gloss + .041 * metal);
    c += (hair ? 0 : rim) * float3(.087, .106, .164) + spec * settings.x * shine * flare * visibility;
    if (skin && settings.w == 1)
    {
        float3 r = reflect(-v, n);
        float side = r.x - .13;
        float tall = exp2(-15 * side * side - 2 * (r.y - .15) * (r.y - .15)) * smoothstep(.25, .79, r.z);
        c += tall * float3(.079, .076, .074) * visibility * settings.x * (.35 + .76 * gloss);
        // 主灯投下的阴影不应遮住独立的背光箱。反射方向随视点变化，光箱位置固定。
        float rear = exp2(-11 * (r.x + .17) * (r.x + .17) - 1.7 * r.y*r.y) * smoothstep(.28, .88, -r.z);
        c += rear * float3(.044, .043, .051) * settings.x * (.33 + .75 * gloss) * saturate(-n.z);
    }
    if (fabric && surface.y == 2)
    {
        // 直接提供金属度、光滑度的面料以材质图为准。HDR 染料增益不应放大白色灯光。
        float3 r = reflect(-v, n);
        float facing = saturate(abs(dot(n, v)));
        float glancing = pow(1 - facing, 4);
        float sheen = smoothstep(.31, .78, gloss);
        float sharpness = lerp(21, 118, sheen);
        float key = pow(saturate(dot(n, h)), sharpness * 1.54);
        float rear = pow(saturate(dot(r, bounceDir)), sharpness * .4);
        float side = abs(r.x + .12) - .74;
        float strip = exp2(-243 * side * side - 2.48 * r.y * r.y);
        float lamp = 2.09 * key + .54 * rear + .024 * strip;
        float panel = smoothstep(-.19, .56, -r.z) * smoothstep(-.63, .56, -v.z);
        float glow = .014 * (.62 + 1.05 * max(0, r.y)) + .052 * glancing +
                     .061 * panel * (.42 + .72 * saturate(.38 - r.y));
        float3 dye = tex.rgb * pow(max(.003, tint.rgb), 1.11);
        float3 matte = dye * float3(.98, .93, 1.09) * (.59 + .29 * visibility + .21 * facing);
        float3 coat = (dye + float3(.03, .02, .03)) * (lamp * sheen + glow) * lerp(.33, 1, visibility);
        c = lerp(1.83 * matte, lerp(.73 * matte, coat, smoothstep(.19, .57, gloss)), metal);
        if (settings.z <= 0)
        {
            // 薄纱和镶边共用一张图集。纤维能透光，光滑边缘仍保持金属的完整反射。
            float silk = 1 - smoothstep(.33, .74, gloss);
            float tube = exp2(-121 * (r.x+.072) * (r.x+.072) - 3.9 * (r.y-.13) * (r.y-.13)) *
                         smoothstep(.35, .62, r.z);
            float3 thread = dye * float3(1.36, 1.16, 1.54) + float3(.86, .84, 1.11) *
                            (tube * .31 + .015 * pow(facing, 4));
            c = lerp(lerp(c, thread, silk), matte * 1.35, .15 * (1 - metal));
            if (settings.z < 0)
                alpha *= lerp(1, .42 + .36 * smoothstep(1, 4, tint.r), silk);
        }
        if (accessory)
        {
            float3 metalLight = dye * float3(.061, .033, .041) * (.72 + 1.66 * lamp + .04 * sheen);
            metalLight += (.06 + dye) * float3(1.67, .86, .73) * (.39 * key + .37 * rear + .093 * strip);
            float3 fiber = dye * float3(1.27, 1.16, 1.33) * lerp(.82, 1, facing);
            float gain = max(tint.r, max(tint.g, tint.b));
            c = lerp(lerp(fiber, metalLight, metal), c, smoothstep(1.5, 3.8, gain));
        }
        c += finish.z * emission.rgb * pigment * (.31 * map.g);
    }
    else if (fabric)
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
        // 缎面纤维沿掠射方向散射出柔和的冷色，深色布料在背光面仍能分辨褶皱。
        float dark = 1 - smoothstep(.044, .21, high);
        float facing = abs(dot(n,v));
        float3 scatter = pow(max(.0001, pigment), .91) * (.55 + .19 * saturate(dot(n,l)) + .44 * facing + .22 * bounce);
        c = lerp(c, scatter * float3(.94, 1.02, 1.11), .60 * satin * (1 - .65 * polished));
        c += float3(.73, .81, 1) * (1.15 - .75 * abs(dot(n,l)) + .5 * facing) * .046 * dark * satin;
        float matte = smoothstep(.02, .36, gloss) * (1 - polished);
        c *= 1 - (.21 * matte + .81 * paintedMetal) * (1 - satin);
        if (surface.y > 0)
        {
            // 只有带表面贴图的漆面或金属使用窄灯带，避免把布料和透明薄纱照成塑料。
            float sharp = smoothstep(.36, .78, gloss) * smoothstep(.29, .86, metal);
            float shadow = 1 - pow(saturate(dot(n,v)), 8);
            float tube = exp2(-470 * (r.x + .057) * (r.x + .057) - 1.9 * r.y * r.y) * smoothstep(.18, .73, r.z);
            float lamp = pow(saturate(dot(h,n)), 82) + .68 * tube;
            c *= 1 - sharp * shadow * .49;
            float3 film = lerp(float3(.89, .91, 1), sqrt(max(0, pigment) / max(.016, high)), .67);
            c += sharp * lamp * (.029 + pigment * 1.83) * film * lerp(.53, 1, visibility);
        }

        if (settings.y == 6)
        {
            // 漫反射织物上的柔光箱倒影受涂层和金属度抑制。强透光纤维在掠射处散射更多光。
            float shade = lerp(.26, 1, visibility) * occlusion;
            float lamp = exp2(-65 * (r.x + .057) * (r.x + .057) - 1.14 * (r.y - .24) * (r.y - .24)) *
                         smoothstep(.14, .63, r.z);
            float soft = max(metal, gloss) * (1 - smoothstep(.81, .98, metal)) *
                         (1 - smoothstep(.43, .82, metal) * chroma);
            float3 reflected = float3(.86, .92, 1) * soft *
                               (fabricResponse.x * facing * facing * facing + fabricResponse.y * lamp);
            float grazing = pow(1 - saturate(facing), 4) * smoothstep(-.28, .21, dot(n, l));
            float3 scattered = float3(.75, .81, 1) * (.050 * facing + .051 * grazing + pigment * .16);
            c += lerp(reflected, scattered, smoothstep(1.01, 1.88, fabricResponse.z)) * shade * settings.x;
            if (surface.y > 0 && surface.x > 0 && settings.z > 0)
            {
                // 漆面布料上表层的反射保留棚灯的颜色。镀层和普通纤维仍使用各自的反射率。
                float coating = (1 - smoothstep(.062,.19,high)) * smoothstep(.36,.55,gloss) *
                                smoothstep(.67,.82,metal) * (1 - smoothstep(.036,.24,extraMetal));
                float direction = smoothstep(-.32,.32,v.z) * 2 - 1;
                float rx = r.x * direction, rz = r.z * direction;
                float band = exp2(-25 * (rx-.086)*(rx-.086) - 1.12*(r.y-.04)*(r.y-.04)) *
                             smoothstep(.31,.86,rz);
                float strips = exp2(-76*(abs(rx)-.64)*(abs(rx)-.64) - 1.87*r.y*r.y) * smoothstep(.1,.57,rz);
                float purity = smoothstep(.12,.41,saturation) * (1 - smoothstep(.84,.97,saturation));
                float level = lerp(.22,1,purity) * smoothstep(.003,.024,high);
                float light = .81 * band + .037 * pow(saturate(rz-.05*r.y),12) + .008 * strips;
                float3 shine = lerp(float3(.78,.84,1), pigment / max(.012,high), .15) * light * shade * settings.x;
                shine *= level * (1 - .80 * smoothstep(.73,.96,-v.z)) * lerp(.83,1,smoothstep(-.32,.8,dot(n,v)));
                shine += float3(.74,.86,1) * smoothstep(.12,.24,max(c.r,max(c.g,c.b))) * .092 * saturate(light);
                c = lerp(c, shine + c * (.225 + .014 * pow(facing,4)), coating * lerp(.7,1,purity));
            }
            if (surface.y == 0 && surface.x > 0 && fabricResponse.z > 1)
            {
                // 部分带透射的深色涂层只有法线、染色区和金属度。用灯箱的无色镜面反射保留褶皱，
                // 避免黑色颜料吸收全部反光。转向侧面时平滑切换两侧的灯，不让高光跳变。
                float coating = (1 - smoothstep(.155,.29,high)) * smoothstep(.40,.62,metal) *
                                smoothstep(1,1.65,fabricResponse.z);
                float plate = smoothstep(.166,.258,extraMetal);
                float direction = smoothstep(-.26,.26,v.z) * 2 - 1;
                float rx = r.x * direction;
                float rz = r.z * direction;
                float tube = exp2(-56 * (rx+.055)*(rx+.055) - 2.36*(r.y-.11)*(r.y-.11)) * smoothstep(.35,.67,rz);
                float edgeLight = exp2(-82*(abs(rx)-.64)*(abs(rx)-.64) - 1.78*r.y*r.y) * smoothstep(.1,.56,rz);
                float overhead = pow(saturate(rz + .12*r.y),31);
                float wide = pow(saturate(facing),5);
                float light = .0028 + .045*wide + .012*edgeLight + .085*tube + .006*glancing + .115*overhead;
                float shine = light * (1-.37*wide) * (1 + .88*plate);
                shine += smoothstep(.63,.96,-v.z) * (.093*tube + .046*overhead);
                float3 specular = float3(.88,.914,1.13) * shine * settings.x * lerp(.36,1,visibility) * occlusion;
                c = lerp(c, specular + c*.084, coating);
            }

            if (settings.w == 5)
            {
                // 由染色遮罩区分导体镶边与底布。饱和纤维保留透射颜色，暗色区域只在反射方向出现灯带。
                float3 reflectedKey = r - l;
                float beam = exp2(-157*reflectedKey.x*reflectedKey.x - 6*reflectedKey.y*reflectedKey.y) *
                             saturate(dot(v,r));
                // 主灯随相机移动，背部不再额外叠加等同于第二盏主灯的定向补偿。
                float diffuse = .125 + .395*saturate(dot(n,l)) + .17 * bounce;
                float3 dye = pow(max(.0001,pigment),float3(1.122,1.162,1.075)) * float3(1.09,.95,1.125);
                float3 darkCloth = dye * diffuse * lerp(.37,1,visibility)*lerp(.67,1,occlusion)*lerp(1,.72,metal);
                float3 silk = pow(max(.0001,pigment),float3(1.31,1.085,.94))*float3(.44,.96,1.24) *
                              (.14+1.41*lerp(facing,diffuse,.63))*lerp(.4,1,visibility);
                float3 ink = lerp(darkCloth,silk,chroma);
                float scatter = lerp(.12,.36,chroma)*pow(facing,6)*(.26+.74*bounce);
                float light = .89*pow(saturate(dot(n,h)),84) + .81 * beam;
                float3 reflection = (.044*light + .16*scatter + .019*glancing)*float3(.84,.9,1.14);
                float3 clear = reflection*lerp(.37,1,visibility)*lerp(.08,1,gloss)*lerp(1,.33,chroma);
                float contrast = lerp(1,.482+.11*gloss,smoothstep(.083,.41,high));
                c = ink*contrast + clear + c*.026;
            }
            if (settings.w == 4)
            {
                // 镶片和珠光涂层以法线图刻画刻面。透明的边缘散射较强，实心部分仍能映出条形灯。
                float facet = smoothstep(.74,.97,low) * smoothstep(.15,.45,zone.r);
                float latitude = r.y + .13*r.z;
                float offset = abs(r.x - .07) - .43;
                float led = exp2(-112*offset*offset - 2.2*latitude*latitude);
                float shade = exp2(-39*(latitude-.16)*(latitude-.16));
                float ring = exp2(-50*(latitude-.54)*(latitude-.54)) + .79*exp2(-67*(latitude+.5)*(latitude+.5));
                float radiance = .93*led + .58*ring + .33*smoothstep(.01,.82,latitude);
                float3 reflected = pigment * float3(.815,.961,1.097) *
                                   (.335 + .16*abs(r.y) + .13*smoothstep(.09,.52,radiance) + .23*radiance);
                float spark = pow(saturate(1-facing),3)*.18;
                reflected = (reflected*(1-.21*shade) + spark) * lerp(.69,1,visibility);
                reflected *= lerp(1,.81,smoothstep(.35,.87,-v.z));
                if (settings.z < 0)
                {
                    float3 pearl = pigment * float3(.926,.974,1) * (.51 + .15*pow(saturate(facing),5) + .08*radiance);
                    reflected = lerp(reflected, pearl, .6);
                    alpha = lerp(alpha, 1 - pow(saturate(1-alpha),1.38), facet);
                }
                c = lerp(c, reflected, .97*facet);
            }
        }
    }
    if (hair)
    {
        // 浅色发束有较多散射透光。用发丝本身的颜色补偿发片之间的遮挡，保留深发的明暗对比。
        float high = max(albedo.r,max(albedo.g,albedo.b));
        float low = min(albedo.r,min(albedo.g,albedo.b));
        float dyed = smoothstep(.16,.79,(high-low)/max(high,.067));
        float scatter = smoothstep(.07,.47,low) * (1-visibility);
        c += albedo * scatter * .268 * (.54 + .46 * saturate(dot(n,l)));
        c += float3(.0058,.0028,.0042) * (1 - smoothstep(.014,.064,high));
        // 染色发束的散射随通道吸收率变化，避免浅色高光把饱和的发色冲成橙色。
        float chroma = dyed * smoothstep(.09, .48, high);
        c *= 1 - float3(.45,.60,.23) * chroma;
        c += chroma * float3(.001,.0002,.012) * saturate(11 * albedo / max(.01, high));
        c += pow(saturate(1 - dot(n, v)), 2) * (.009 + .025 * albedo) * (.4 + .6 * visibility);
        float highlight = saturate(1 - abs(dot(h, n) - .90) * 7);
        c += float3(.029, .031, .04) * highlight * highlight * visibility * (.31 + albedo);
        // 低饱和浅发受天光影响较强，暖色深发则保留透过发束的红光。
        float pale = smoothstep(.19, .42, low) * (1 - smoothstep(.04,.22,high-low));
        c *= lerp(1, float3(.76, .82, .94), pale);
        // 暖金色保留发丝的黄色调，接近无色的银白发丝降低散射亮度，避免发片叠加泛白。
        float honey = smoothstep(.12, .36, high) * smoothstep(.019, .11, albedo.r - albedo.b) *
                      smoothstep(.04, .19, albedo.g) * (1 - smoothstep(.15, .32, albedo.r - albedo.g));
        float blond = honey * smoothstep(.23, .53, (high - low) / max(.1, high));
        float silver = smoothstep(.36, .79, low) * (1 - smoothstep(.15, .46, high - low));
        c *= 1 + blond * float3(.052, .191, -.068) - .176 * silver;
        float warm = smoothstep(.012,.08,albedo.r-albedo.b) * (1 - smoothstep(.05,.15,high));
        c += warm * float3(.028, .013, .025);

        // 按发片排布选择切线方向，避免横排或镜像的发片把反射带翻到另一侧。
        float2 strandUV = strandMap.x > 0 ? f.uv.yx : f.uv;
        float3 du = ddx(f.world)*ddy(strandUV.x) - ddy(f.world)*ddx(strandUV.x);
        float3 tangent = du * rsqrt(max(1.e-16,dot(du,du)));
        tangent *= tangent.y < 0 ? -1 : 1;
        float3 source = lerp(l, bounceDir, 1-smoothstep(-.62,.26,v.z));
        float3 halfDir = v + source;
        halfDir *= rsqrt(max(1.e-8,dot(halfDir,halfDir)));
        float height = f.world.y-head.y;
        float axis = lerp(dot(tangent,halfDir), -.81 * height + .081, .38) - .13;
        float fiber = sin(743*strandUV.x + 5*strandUV.y) * .64 + .36*sin(2551*strandUV.x - 6*strandUV.y);
        axis += .039 * fiber;
        float lobe = exp2(-171 * axis * axis * (.53 + hairSpecular.w)) * (1 + .53*fiber);
        float3 radial = float3(f.world.x-head.x,.34*height,f.world.z-head.z);
        float3 contour = radial * rsqrt(max(1.e-8,dot(radial,radial)));
        float lamp = lerp(.57,1,visibility) * (.4 + .6*saturate(dot(n,v))) *
                     (.21 + .79*saturate(dot(halfDir,contour)));
        float reflectivity = smoothstep(.08,.66,surface.w);
        float3 color = hairSpecular.rgb * hairSpecular.rgb;
        // 反射越强，进入深色发丝的漫射光越少。青色染料依据发色与高光色共同决定。
        float black = 1 - smoothstep(.011,.082,high);
        float cyan = smoothstep(.24,.51,(albedo.g - albedo.r) / max(.003,high));
        float blue = smoothstep(.019,.165,albedo.b-albedo.r) * smoothstep(.012,.086,albedo.g-albedo.r) *
                     smoothstep(.036,.117,hairSpecular.g-hairSpecular.r) *
                     smoothstep(.043,.21,hairSpecular.b-hairSpecular.r);
        float absorption = .22 * smoothstep(.012,.29,color.r) + .19;
        c *= 1 - absorption * black * reflectivity * float3(1.2,.94,.74);
        c *= lerp(1, float3(.666-.279*cyan,1.33+.608*cyan,.868+.83*cyan), blue);
        float3 reflectance = (.013 + color * (.078 + .914*hairSpecular.w)) * float3(1,.97,1.11);
        float3 band = reflectance * lerp(1,float3(.47,.86,1.03),blue);
        c += .12 * reflectivity * band * lamp * lobe * saturate(black + blue);
        if (strandResponse.x > 0)
        {
            // 纯发丝遮罩上的颜色是染料色，缺少真实发束内部的吸收。按色度与发梢位置衰减
            // 漫反射，保持深发的反射带和颜色贴图已有的明暗。
            float neutral = 1 - smoothstep(.092,.279,high-low);
            float light = smoothstep(.39,.86,low);
            float cool = 1 - smoothstep(.014,.084,albedo.r-albedo.b);
            float golden = smoothstep(.14,.42,low) * smoothstep(.06,.24,high-low);
            float vivid = smoothstep(.31,.66,hairSpecular.g-hairSpecular.r) * smoothstep(.39,.72,albedo.g) *
                          (1-smoothstep(.046,.205,hairSpecular.b-hairSpecular.g));
            float weight = lerp(.70,1,cool);
            float silverDye = smoothstep(.038,.19,low) * neutral;
            float3 shade = lerp(1,float3(.976,.94,.952)*lerp(.395,.651,light),silverDye);
            shade *= 1-.47*golden*(1-silverDye);
            shade = lerp(shade,float3(1.64,1.24,.85)*.341,vivid);
            float colored = saturate(silverDye+golden+vivid);
            shade *= 1 + .264 * colored * (smoothstep(-1.74,.38,height)-.54);
            c *= lerp(1,shade,weight);
            c += weight * .04 * (1+.36*fiber) * band * lamp * lobe * colored;
        }
        if (strandResponse.y > 0)
        {
            // 加厚发片的掠射高光沿头围滑过。编发的法线仍参与局部反射，
            // 主灯和背面的柔光分别按世界空间的发束朝向衰减。
            float3 delta = f.world - head.xyz;
            float3 q = delta * float3(1,.79,1);
            float3 outward = q * rsqrt(max(1.e-8,dot(q,q)));
            float facing = saturate(dot(outward,v));
            float rear = smoothstep(.03,.83,-outward.z);
            float top = exp2(-10.7*(delta.y-.502)*(delta.y-.502));
            float3 key = normalize(float3(.247,.47,.95-1.98*rear));
            float3 dir = normalize(lerp(outward,n,.46));
            float lobes = exp2(-2.87*(1-saturate(dot(dir,key))));
            float frontLight = lerp(.07,1,top) * (.77*lobes + .23*facing);
            float sideLight = (.076+.59*top)*(1-abs(outward.z));
            float lowerLight = .49*smoothstep(.13,1.29,-delta.y) * saturate(facing+.36);
            float rearLight = (.017+.71*lobes*lobes) * smoothstep(-.83,-.21,delta.y) *
                              (1-.71*smoothstep(.4,.97,delta.y));
            float energy = lerp(.79*frontLight,rearLight,rear)+lowerLight+sideLight;
            float strand = saturate(.53*StrandCoverage(tex.a) + tex.r*.58);
            float3 dark = float3(.22,.174,.139)*.26;
            float3 dense = .058*c + albedo*(dark+float3(.798,.872,.828)*energy) * (.49+.54*strand);
            dense += float3(.945,1,1.05) * (.082 * energy * strand);
            float3 halfView = dir + v;
            halfView *= rsqrt(max(1.e-8,dot(halfView,halfView)));
            float sheen = saturate(1-abs(dot(n,halfView)-.82)*2.8);
            dense *= lerp(1,.58+.73*sheen,rear*.77) * lerp(.965,1,visibility);
            dense *= 1-.45*smoothstep(.66,.99,delta.y);
            dense *= 1-.23*smoothstep(.26,.72,abs(delta.x)) * (1-rear);
            c = lerp(c,dense,strandResponse.y);
        }

        // 深发主要由多层发丝的散射光和沿切线的窄反射带照亮，避免通用轮廓光描出整张发片。
        float darkRoot = 1 - smoothstep(.021,.092,high);
        float edgeFacing = saturate(abs(dot(v,n)));
        float lum = dot(c,float3(.23,.68,.09));
        float saturation = saturate((high-low)/max(.002,high));
        float3 ratio = max(.001,albedo/max(.006,high));
        float red = smoothstep(.081,.271,albedo.r-albedo.g)*smoothstep(.063,.14,albedo.r-albedo.b)*
                    (1 - smoothstep(.14,.49,albedo.g/max(.005,high)));
        float brown = smoothstep(.009,.073,albedo.r-albedo.b)*(1-smoothstep(.24,.4,high));
        float purple = smoothstep(.002,.009,albedo.b-albedo.g)*smoothstep(.001,.006,albedo.r-albedo.g)*
                       (1-smoothstep(.024,.11,high));
        c *= lerp(1,.73,darkRoot) * pow(max(.014,lum/.134),-.104);
        c *= lerp(1,pow(ratio,.23),smoothstep(.32,.82,saturation));
        c *= lerp(1,.75,brown)*lerp(1,float3(1,.26,.33),.59*red);
        c *= .9823 + .0384 * edgeFacing * edgeFacing;
        float3 q = (f.world-head.xyz)*float3(1,.74,1);
        float forward = saturate(dot(q,v)*rsqrt(max(1.e-8,dot(q,q))));
        float3 reflected = v + float3(.33,.19,.74*v.z);
        float stripe = dot(reflected,tangent)*rsqrt(max(1.e-8,dot(reflected,reflected))) - .146;
        float ringGain = hairReflection.x * hairReflection.y;
        float ring = exp2(-69*stripe*stripe)*smoothstep(.14,.81,forward) * ringGain;
        float3 fiberColor = lerp(float3(.94,.93,1),pow(ratio,.43),.5*saturation);
        float3 lift = fiberColor*(.0051+.021*edgeFacing*edgeFacing+.026*ring)*lerp(.66,1,visibility);
        c += .00165 * darkRoot * float3(1,.844,1.06);
        c += .26 * darkRoot * lift * lerp(1,.1,smoothstep(.14,.66,surface.w));
        c += float3(.0168,.012,.018)*purple;
        // 染料在发干内部吸收漫射光，光泽较低的浅色发束保留更多散射。
        float matte = 1 - smoothstep(.075,.41,hairSpecular.w);
        float bright = smoothstep(.097,.34,low);
        float silverTone = 1 - smoothstep(.03,.17,high-low);
        float grey = smoothstep(.03,.16,low) * (1 - smoothstep(.19,.7,low)) * silverTone;
        float ash = grey * (1 - strandResponse.y) * matte;
        float golden = bright * smoothstep(.026,.169,albedo.r-albedo.b) * matte;
        float light = bright * matte * (1 - .84*reflectivity);
        c *= 1 + .29 * light + .39 * ash * (1-reflectivity);
        c *= 1 + float3(-.018,.072,-.005) * golden;
        c *= 1 - .16 * strandResponse.y;
        float dark = 1 - smoothstep(.023,.134,high);
        float absorptionMask = dark * strandResponse.x * (1 - smoothstep(.001,.031,high-low));
        float dull = 1 - smoothstep(.03,.49,hairSpecular.g);
        float under = 1 - smoothstep(-1.12,.41,height);
        float ink = absorptionMask * dull * reflectivity;
        float violet = dark * smoothstep(.0007,.004,albedo.r-albedo.g) *
                       smoothstep(.0007,.003,albedo.b-albedo.g);
        c *= lerp(1,float3(.35,.26,.36),ink);
        c *= lerp(1,lerp(.19,1.36,under),absorptionMask * .22);
        c += violet * (.019+.007*under) * float3(.714,.55,.762);
        float3 ht = v + float3(.23,.25,.41*v.z);
        ht *= rsqrt(max(1.e-8,dot(ht,ht)));
        float spec1 = dot(tangent,ht) - .042;
        float band1 = exp2(-51*spec1*spec1)*smoothstep(.07,.6,forward) * ringGain;
        float spread = 1 - smoothstep(.04,.43,high);
        float darkGloss = spread*(1-reflectivity)*smoothstep(.16,.52,hairSpecular.g);
        c *= 1 + darkGloss*.205*(1-dyed);
        c += .23*darkGloss*float3(.003,.001,.007)*spread;
        c += .52*ash*float3(.98,.91,1.07)*(.038+.046*band1);
        float response = dot(n,ht) - .94;
        float highlight2 = .34*band1 + .48*ring + .18*exp2(-82*response*response);
        c += blue*cyan*highlight2*float3(.006,.099,.073)*(.46+.81*tex.a);
        if (strandMap.w > 0)
        {
            // 缺少底图的蓝色染发在不同材质的刘海和发饰间共享同一层漫反射。
            float azure = smoothstep(.07,.24,albedo.b - albedo.r) * smoothstep(.01,.13,albedo.g);
            c *= 1 + azure*float3(.142,.44,.0);
            c += azure*float3(.014,.119,.149)*lerp(.78,1.06,edgeFacing);
        }
        if (strandMap.z > 0)
        {
            float3 base = pow(max(.003, albedo), .84);
            float3 root = base * float3(.57,1.12,1.18);
            c = lerp(c,root,.58) * lerp(.98,1.18,saturate(f.uv.y));
        }
        if (strandMap.z < 0)
        {
            float4 normal = normalImage.SampleBias(normalSampler, f.uv * normalUV.xy + normalUV.zw,-.87);
            float slope = surface.x > 0 ? normal.r*normal.a*2-1 : 0;
            float end = smoothstep(.54,.88,frac(f.uv.y));
            c *= 1+.43*slope-.12*end;
            c += sqrt(max(.001,albedo))*float3(.38,.226,.175)*end*(.78+.4*slope);
            c += float3(.012,.018,.029);
        }
        if (strandMap.y < 0)
        {
            float shine = .006*ring + .002*highlight2 + .004*pow(saturate(dot(n,ht)),48);
            c = (albedo + shine + .012*emission.rgb) * lerp(.47,1,visibility);
        }

        float strandLight = 0;
        if (filtered)
        {
            // 在发束内部按遮罩的局部密度估计透射光。保留原图的细纹，
            // 让高光带沿切线移动。浅发和金属度高的染料对透射光的响应不同。
            float meanAlpha = diffuse.SampleLevel(texSampler,f.uv,3.25).a;
            float fiberAlpha = diffuse.SampleBias(texSampler,f.uv,-.26).a;
            float density = lerp(tex.a,fiberAlpha,.26);
            float hard = smoothstep(.56,.86,surface.w);
            float polished = smoothstep(.33,.67,hairSpecular.w);
            float powder = (1-smoothstep(.01,.25,hairSpecular.w)) * (1-smoothstep(.13,.74,surface.w));
            float paleBand = smoothstep(.018,.081,low) * (1-smoothstep(.38,.79,low)) * silverTone;
            float warmBand = smoothstep(.046,.19,albedo.r-albedo.b) * smoothstep(.03,.22,high);
            float rear = smoothstep(.23,.91,-contour.z);
            float facing = saturate(abs(dot(normalize(lerp(contour,n,.27)),v)));
            float sheen = .4*band1+.25*ring+.35*exp2(-7.1*(height-.29)*(height-.29));
            float peak = (1-.83*dark)*sheen*sheen*sheen;
            float lighting = 1 + .305*(.46-visibility) + .147*(.36-facing);
            float dye = saturate(surface.w);
            float lightness = .993 - (.166*paleBand + .20*warmBand)*lerp(.35,1,dye);
            lightness += .031*smoothstep(.34,.72,low) + .017*golden*(1-dye);
            lightness += .115*(saturate(.52+.7*height)-.65);
            lightness *= 1-.143*blue*cyan;
            float3 fiberLight = c * max(.09,lighting*lightness);
            fiberLight += float3(.96,.88,1)*((.0013*reflectivity+.00044*dull)*dark+.018*peak);
            fiberLight *= exp2(-.32*(density-meanAlpha)+.24*(fiberAlpha-tex.a));
            fiberLight += blue*cyan*float3(.008,.074,.103)*(highlight2+.22*peak);
            fiberLight *= 1-.032*polished*bright-.196*peak*(1-hard);
            fiberLight *= 1+.071*powder;
            fiberLight += .013*powder*(.55+.45*peak);

            // 发丝亮度和透射量分开，避免将镜面反射一起叠加两次。
            float silverGloss = smoothstep(.18,.58,high)*silverTone*(1-hard)*polished;
            float shine = smoothstep(.26,.62,hairSpecular.g) * smoothstep(.16,.49,hairSpecular.w);
            float transmission = saturate(smoothstep(.021,.19,high)+.19*shine*dark);
            transmission *= (1-.23*rear*smoothstep(.23,.73,low))*(1-.178*smoothstep(.15,.77,low));
            transmission *= 1+(.13+smoothstep(.16,.46,low))*(.54-density)+.24*(meanAlpha-density);
            transmission *= lerp(.45,1,smoothstep(.18,.84,hairSpecular.g+.43*high));
            transmission *= lerp(1.03,.61,powder)*(1+.132*saturation-.05*paleBand);
            transmission *= 1+.11*hard*(1-polished);
            transmission *= 1-.45*(1-smoothstep(.025,.118,high))*(1-hard);
            transmission *= 1-.65*silverGloss;
            transmission *= 1-.42*smoothstep(.44,.87,high)*rear;
            float strength = lerp(smoothstep(.003, .039, high), 1, .06 + .08 * hard);
            strandLight = strength * min(1.14, .87 * transmission);
            c = lerp(c, max(0, lerp(fiberLight, c, .18 * silverGloss)), strength);
        }
        bool restored = sampling.z > 0;
        if ((restored || filtered || sampling.y == 0) && strandMap.y >= 0 && strandMap.z == 0 && strandResponse.w == 0)
        {
            // 共用染料的发饰与主体发片应有相同的散射色。沿发丝的坡度和密度仅调制局部反射。
            float4 fine = diffuse.SampleBias(texSampler,f.uv,-.48);
            float4 relief = normalImage.SampleBias(normalSampler, f.uv * normalUV.xy + normalUV.zw,-.28);
            float slope = surface.x > 0 ? 2*relief.r*relief.a-1 : 0;
            float micro = .106*fiber+.25*slope+.28*(fine.a-tex.a)+2.3*(fine.g-tex.g);
            float glint = exp2(clamp(micro,-2,2));
            float rear = smoothstep(.11,.77,-contour.z);
            float axis = height-lerp(.176,-.253,rear)+.045*dot(tangent,v)+.033*micro;
            float focus = exp2(-61*axis*axis*lerp(1,.51,rear));
            float flare = focus*lerp(.81,1,visibility)*smoothstep(.23,.95,forward);
            float silver = silverTone*smoothstep(.061,.32,low)*smoothstep(.39,.88,hairSpecular.g);
            float gleam = smoothstep(.08,.57,hairSpecular.g)*(.29+.71*reflectivity);
            float wet = smoothstep(.012,.55,hairSpecular.w);
            float black = 1-smoothstep(.009,.065,high);
            float gloss = smoothstep(.31,.47,hairSpecular.w)*smoothstep(.25,.67,surface.w);
            float rich = lerp(.29,1,gloss)*smoothstep(.06,.46,hairSpecular.g);
            float3 ink = c*(.741+.08*(.54-visibility)-.19*smoothstep(.25,.59,height));
            float3 shine = float3(1,.87,1.07)*gleam*.026*flare*(1+.73*rear*flare)*glint*glint;
            shine += .0055*rear*gleam*smoothstep(-.13,.62,-height);
            float strength = .53*black*rich*(1-.67*saturation);
            float3 dye = lerp(c,ink*lerp(1,glint,.32)+shine,strength);
            float3 pale = lerp(c,dot(c,float3(.26,.63,.11))*float3(.923,1.011,1.062),.88);
            pale = lerp(pale,albedo*float3(.425,.46,.49),.51);
            pale *= (1+.096*(.61-visibility)+.26*(forward-.66))*lerp(1,glint,.112);
            pale += .29*flare*(.044+.27*albedo)*float3(.95,.98,1.05);
            pale *= .96+.189*(1-wet)*(1-reflectivity)+.11*smoothstep(.68,.91,low);
            float amount = (.49+.27*smoothstep(.48,.79,low))*(1-.78*smoothstep(.55,.79,surface.w));
            if (restored)
            {
                float blond = smoothstep(.037,.211,albedo.r-albedo.b)*smoothstep(.11,.41,high);
                float3 color = c*lerp(.81,.935,blond)*(.87+.27*forward);
                color *= 1+.26*(.56-visibility)+.16*flare;
                dye = lerp(dye,color,1-black);
                pale = lerp(pale,color*float3(.933,1.023,1.027),.28);
                amount = .65;
            }
            c = lerp(dye,pale,saturate(silver*amount));
        }
        if (filtered)
        {
            // 用多方向投影估计层间遮挡。发顶的反射随发丝切线偏转，背光区保留较宽的次级反射。
            float4 fine = diffuse.SampleBias(texSampler, f.uv, -.48);
            float4 relief = normalImage.SampleBias(normalSampler, f.uv * normalUV.xy + normalUV.zw, -.31);
            float slope = surface.x > 0 ? 2 * relief.r * relief.a - 1 : 0;
            float avg = diffuse.SampleLevel(texSampler, f.uv, 3.25).a;
            float rear = smoothstep(.19, .77, -contour.z);
            float facing = saturate(dot(contour, v));
            float steep = saturate(abs(dot(n, v)));
            float cover = f.drape;
            float light = smoothstep(.06, .47, high);
            float dark = 1 - smoothstep(.014, .066, high);
            float dense = smoothstep(8.1, 13, sampling.y);
            float warm = smoothstep(.11, .36, hairSpecular.r - hairSpecular.b) * (1 - light);
            float pale = light * silverTone * (1 - smoothstep(.28, .6, surface.w));
            float blond = light * (1 - smoothstep(.02, .13, hairSpecular.w));
            float chalk = pale * smoothstep(.27, .66, hairSpecular.w);
            float silver = silverTone * light * smoothstep(.47, .75, surface.w) * smoothstep(.34, .56, hairSpecular.w);
            float vivid = smoothstep(.12, .26, albedo.b - albedo.r) * smoothstep(.18, .36, albedo.g);
            float polished = smoothstep(.32, .59, hairSpecular.w);
            float thick = smoothstep(.45, .83, low) * (1 - smoothstep(.39, .65, surface.w));
            float pearl = smoothstep(.43, .86, high) * (1 - smoothstep(.35, .55, surface.w)) *
                          smoothstep(.15, .65, hairSpecular.g);
            float paleDye = light * smoothstep(.29, .53, low) * smoothstep(.36, .81, hairSpecular.g);
            float plain = paleDye * (1 - smoothstep(.15, .66, surface.w));
            float rough = .173 * slope + .08 * (fine.a - tex.a) + .152 * (avg - .51);
            rough += .064 * fiber * (1 - smoothstep(.001, .013, fwidth(strandUV.x)));
            float depth = (.566 - cover) * lerp(.46, .29, rear);
            float shade = depth + rough - .078 * (visibility - .54);
            shade -= .094 * (smoothstep(-.21, .88, height) - .52);
            shade += dense * (.643 * (visibility - .61) - .425) + .04 * pale;
            shade += .42 * vivid * (.54 - cover);
            float3 tone = c * exp2(shade);
            tone *= lerp(1, float3(.651, .85, 1.13), dense * .87);
            float3 shine = lerp(float3(1, .89, 1.02), saturate(hairSpecular.rgb + .08), .85);
            shine = lerp(shine, max(.019, albedo), .75 * smoothstep(.03, .41, high - low));
            tone = lerp(tone, dot(tone, float3(.29, .62, .09)) * float3(.937, .994, 1.06), .243 * silver);
            float axis = height - .11 + .188 * dot(tangent, v) + .068 * rough;
            float glow = exp2(-45 * axis * axis) * facing;
            float along = dot(tangent, ht) + .069 * slope - .032;
            float gloss = lerp(exp2(-86 * along * along) * steep, pow(steep, 7), .49);
            float focus = exp2(-73 * pow(abs(steep - 1), 2));
            float star = lerp(.21, 1, polished) * (1 - .47 * cover) * exp2(.67 * rough);
            float key = .051 * glow + .125 * gloss + .087 * glow * gloss;
            key += .067 * focus * smoothstep(-.21, .88, height);
            float3 lamp = shine * star * key * (.03 + light + .43 * vivid) * (1 - .54 * pale);
            float shift = height + 2.56 + 1.94 * abs(contour.x);
            float reflected = exp2(-.77 * shift * shift) * rear;
            float reveal = .87 * focus * reflected + .271 * (focus * band1 + .29 * glow);
            lamp += silver * float3(.81, .905, 1.005) * reveal * exp2(.53 * rough);
            lamp += vivid * float3(.02, 1, 1.05) * .082 * glow * gloss * lerp(.1, 1, steep);
            lamp -= dense * albedo * .189 * steep * glow;
            lamp += .105 * albedo * (1 - cover) * gloss * vivid;
            lamp += .018 * focus * gloss * (1 - light) * warm;
            tone *= lerp(1, float3(1.068, .93, .87), .81 * warm);
            float3 strands = max(0, tone + lamp * saturate(sampling.y * .126));
            if (settings.z < 0)
            {
                alpha = saturate(alpha * (.983 + .208 * dense + .053 * vivid - .319 * pearl));
                strands *= 1 + .052 * (.49 - fine.a);
            }
            // 由发丝自身的细纹和法线控制透射光。沿发根到末端保持纹理连续。
            float micro = 1 - smoothstep(.0008, .006, fwidth(strandUV.x));
            float fiberVariation = clamp((fine.a-avg) * .79 + micro*(.139*fiber + .08*slope), -.37, .34);
            fiberVariation = FiberTransmission(f, FiberSample(f.uv, strandUV)) + .24 * fiberVariation;
            float darkGloss = smoothstep(.06, .71, hairSpecular.g) * smoothstep(.01, .29, hairSpecular.w);
            float weight = .345 * dark * darkGloss + .35 * silver + .225 * (1 - dark) * (1 - silver);
            weight = lerp(weight, .118, dense * dark);
            weight += .24 * dense * (1 - dark) + warm * .718 + blond * .201;
            float frost = smoothstep(.35, .76, hairSpecular.g) * (1 - smoothstep(.1, .28, saturation));
            weight *= 1 - .79 * chalk;
            weight += .345 * (1 - light) * smoothstep(.042, .134, high);
            weight *= 1 - .27 * plain;
            float through = strandLight * lerp(1.23, .957, blue + .31 * saturation);
            float visible = lerp(1, .437, saturate(frost * thick + .38 * pale));
            visible = lerp(visible, .865, silver);
            visible *= lerp(1, .88, smoothstep(.33, .65, hairSpecular.w) * (1 - smoothstep(.37, .52, surface.w)));
            float3 passage = pow(max(.00001, strands), .748) * weight;
            passage += pow(max(.00001, tone), .81) * through * (1 + .157 * max(0, -fiberVariation) * tex.a);
            // 深色染料配黑色高光时，发片主要吸收穿透光，侧光仍在表面形成窄反射带。
            float specularValue = max(hairSpecular.r, max(hairSpecular.g, hairSpecular.b));
            float jet = smoothstep(.49, .74, hairSpecular.w) * (1 - smoothstep(.008, .12, specularValue)) *
                        (1 - smoothstep(.057, .165, high));
            float3 transmitted = strands + fiberVariation * visible * passage;
            if (jet > 0)
            {
                float3 ray = reflect(-v, n);
                float sideLight = pow(saturate(dot(ray, normalize(float3(1, .067, .23)))), 182);
                sideLight *= smoothstep(-.37, .04, height) * smoothstep(-.05, .27, 1.1 - height);
                sideLight *= lerp(1, visibility, .68) * exp2(.67 * slope - .59 * cover + .19 * (fine.a - .5));
                float attenuation = .088 * (.5 - cover) - .11 * (visibility - .51) - .137 * slope;
                attenuation += rear * (.28 - 1.34 * cover + .04 * slope);
                float3 pigment = strands * float3(.838, .806, .813) * exp2(attenuation);
                pigment += sideLight * float3(.146, .131, .148);
                pigment *= max(.12, 1 + 1.17 * fiberVariation);
                transmitted = lerp(transmitted, pigment, jet);
            }
            c = max(0, transmitted);
        }
        // 浅色分束图只记录各束明暗。按发片的遮挡量衰减透射光，发冠的高光随切线变化。
        if (strandMap.y > 0 && !locks)
        {
            float4 fine = diffuse.SampleBias(texSampler, f.uv, -.23);
            float broad = diffuse.SampleLevel(texSampler, f.uv, 3.33).a;
            float rear = smoothstep(.19, .91, -contour.z);
            float crown = smoothstep(-1.53, .68, height);
            float cover = f.drape;
            float direct = saturate(dot(contour, v));
            float light = 1.11 + .12 * (direct - .61) - .128 * rear + .09 * (crown - .56);
            float decay = 1.3 * (.48 - cover) + .44 * (broad - .53) + .12 * (fine.a - .78);
            float3 color = dot(c, float3(.27, .61, .12)) * float3(.99, 1, 1.164);
            float3 body = color * max(.07, light) * exp2(decay);
            body *= lerp(1, albedo / max(.001, high), .42);
            body *= 1 - .21 * smoothstep(.65, .97, cover);
            body *= 1 + .158 * (.49 - visibility);
            float axis = height - .18 + .102 * dot(tangent, v);
            float ringlet = exp2(-49 * axis * axis) * direct;
            float key = (.07 * ringlet + .075 * band1) * (.057 + .49 * albedo.g);
            key += .068 * smoothstep(.57, .88, height) * saturate(n.y);
            body += key * saturate(.122 * sampling.y) * (1 - smoothstep(.27, .81, cover));
            if (settings.z < 0)
            {
                body *= .98;
                alpha *= 1 - .14;
            }
            float fiberVariation = clamp(.77*(fine.a-broad) + .19*fiber*(1-smoothstep(.001,.007,fwidth(strandUV.x))),
                                 -.38,.32);
            fiberVariation = FiberTransmission(f, FiberSample(f.uv, strandUV)) + .24 * fiberVariation;
            float through = .49 + .62 * (1 - fine.a);
            c = max(0, body + through * fiberVariation * pow(max(.0001, body), .85));
        }
        if (locks)
        {
            // 发轴方向的带状反射随观察角移动。缩小时逐步抑制细丝，保留发束的明暗层次。
            float u = f.uv.x, t = f.uv.y;
            float a = 6.2831853 * (u + .027*sin(6*t)*sin(6.2831853*u));
            float coarse = sin(a*17+.3*sin(a*7));
            float ridges = cos(a*41+3.18*sin(a*7+.8*t));
            float fine = cos(a*151+3.4*sin(a*23+t));
            float value = (.67*fine+.41*ridges)*(1-smoothstep(.0016,.011,fwidth(u)))+.38*coarse;
            float fiber = exp2(1.18*value);
            float rear = smoothstep(.16,.84,-contour.z);
            float pale = smoothstep(.035,.37,low);
            float red = smoothstep(.03,.18,albedo.r-albedo.g);
            float blue = smoothstep(.03,.13,albedo.b-albedo.r);
            float neutral = 1-smoothstep(.003,.071,high-low);
            float dark = neutral*(1-smoothstep(.025,.106,high));
            float offset = height-lerp(.146,-.29,rear)+.06*dot(v,tangent)+.048*value;
            float band = exp2(-60*offset*offset)*smoothstep(.17,.92,forward);
            float sheen = (.0042+.0048*rear)*band+.0014*ring+.0015*(1-forward);
            float3 lamp = lerp(float3(1,.854,1.013),fiberColor,.36)*sheen*lerp(.3,1,visibility);
            lamp *= lerp(1,fiber,.43);
            float3 shade = c*lerp(.98,.77,dark);
            shade *= (1+.01*(1-forward))*(1-.082*rear)*(1-.025*smoothstep(.74,.995,t));
            shade *= 1+.053*forward*dark-.01*dark*smoothstep(.44,1.1,height);
            shade *= lerp(1,.81,red)*lerp(1,.931,pale);
            shade += .049*pow(max(.0001,albedo),.86)*(1-dark);
            shade += blue*float3(.00086,.0106,.0118) + float3(.00023,.00018,.00030)*dark;
            float3 gray = dot(shade,float3(.23,.62,.15))*float3(1,1.016,1.06);
            shade = lerp(shade,gray,.028*(1-dark)*pale);
            shade *= lerp(1,.88,pale*neutral)*(1-.03*smoothstep(.31,.97,height));
            lamp += .013*albedo*highlight2+dark*(.00116*t*t+.001*fiber);
            c = shade+lamp*(1-.968*red)+red*float3(.014,.001,.01)*band;
            if (sampling.w == 2)
            {
                // 独立短发的高光沿弯曲的发轴移动，在发束相互重叠处衰减。
                float slope = dot(tangent, halfDir);
                float curl = sin(6.2831853 * 3 * u + .31 * t);
                float tilt = height - .34 + .16 * slope + .023 * curl;
                float streaks = saturate(.62 + .19 * value + .18 * curl);
                float sheen = .0052 * exp2(-44 * tilt * tilt) * forward + .00096 * (1 + exp2(-56 * slope * slope));
                float3 lustre = float3(.91, .80, 1.07) * sheen * streaks;
                c = lerp(c, c * (.739 + .076 * value) + lustre, dark);
            }
        }
        if (locks)
        {
            float coverage = FiberTransmission(f, FiberSample(f.uv, strandUV)) + .068 * fiber * (1-smoothstep(.001,.007,fwidth(strandUV.x)));
            float lightness = dot(c, float3(.27, .63, .10));
            float paleFiber = smoothstep(.023, .19, lightness);
            float amount = lerp(.26, .71, paleFiber);
            float retains = 1 - smoothstep(.19, .54, abs(hairSpecular.r - hairSpecular.g));
            float neutral = 1 - smoothstep(.52, .88, saturation);
            float opacity = retains * neutral;
            float3 scatter = amount * opacity * pow(max(.00001, c), .78);
            c = max(0, c + coverage * scatter);
            // 按各通道的染料吸收修正亮度，发根至发梢保持连续的明暗变化。
            float3 pigment = max(.000001, albedo);
            float3 ratio = pigment / max(.0001, max(max(pigment.r, pigment.g), pigment.b));
            float fiberLight = -.3665 + .1454 * (saturate(abs(dot(n, v))) - .54) -
                               .4004 * (visibility - .65) - .1713 * (saturate(dot(n, l)) - .49) +
                               .1539 * (smoothstep(-.5, .8, height) - .5) - .3616 * (saturate(f.uv.y) - .5);
            c = lerp(c * exp2(fiberLight + (ratio - .5) * .7701), pigment, .0008);
        }
        if (strandMap.w > 0 && !locks && !filtered && strandMap.y <= 0)
        {
            // 只有法线的发片没有颜色底图。用同一套发丝覆盖采样补足明暗，
            // 浅色发束减少透射和直射亮度，深色保留层间的透光变化。
            float average = diffuse.SampleBias(texSampler, f.uv, 2.65).a;
            float cell = clamp(.64 * (tex.a - average) + .165 * fiber *
                               (1 - smoothstep(.001, .006, fwidth(strandUV.x))), -.37, .31);
            cell = FiberTransmission(f, FiberSample(f.uv, strandUV)) + .24 * cell;
            float3 rgb = max(.00001, c);
            float pale = smoothstep(.19, .52, dot(rgb, float3(.287, .598, .115)));
            float3 transmission = pow(rgb, .77) * (.22 * (1.5 - pale));
            c = max(0, c * exp2(-.12 * pale) + cell * transmission);
        }
        c *= FiberExposure(f, c, albedo, n, v, contour, source, halfDir, ht, tangent, height,
                           visibility, tex.a, alpha, filtered ? 1 : 0, locks ? 1 : 0);
        c *= lerp(1,float3(.32,.31,.295),strandResponse.w);
    }
    if (brows)
        c = settings.w > 1.5 ? albedo * .56 + c * .05 + float3(.009, .003, .005)
                             : albedo * .84 + c * .12 + float3(.038, .015, .021);
    if (eyes)
    {
        // 角膜高光已按眼球局部坐标采样。这里仅保留少量环境反射。
        c = c * .028 + albedo * .982 + float3(.0017, .0012, .003);
        float luminance = dot(c, float3(.22,.64,.14));
        c = max(.0001, lerp(luminance.xxx, c, 1.12)) * (1.066 - .102 * smoothstep(.24, .73, luminance));
    }
    if (skin && settings.w == 1)
    {
        float weft = .92 + .08 * sin(6.283 * 167 * (f.uv.x + f.uv.y));
        float3 cloth = tex.rgb * weft * (ambient + .16 * fill + direct * lerp(.08, 1, visibility));
        c = lerp(c, cloth + .006 * spec * visibility, zone.a);
        if (nailColor.a > 0)
        {
            float mask = NailMask(f.uv) * nailColor.a;
            float3 paint = pow(max(nailColor.rgb, .01), 2.65);
            float reflected = pow(saturate(dot(n,h)), lerp(24, 97, skinResponse.x));
            float3 nail = paint * (.64 + .35 * diffuseLight) * lerp(.76, 1, visibility);
            nail += skinResponse.x * (.28 * reflected + .065 * rim) * settings.x;
            c = lerp(c, nail, mask);
        }
    }
    if (skinResponse.y > 0)
    {
        float2 p = f.uv * 1024;
        float x = abs(529.25 - p.y);
        float3 color = saturate(paint.rgb / max(.01,paint.a));
        float3 ink = pow(color,2.17);
        float peak = max(color.r,max(color.g,color.b));
        float chroma = smoothstep(.15,.48,peak - min(color.r,min(color.g,color.b))) * paint.a;
        float middle = (1-smoothstep(10,24,x)) * (1-smoothstep(833,848,p.x));
        c += ink * chroma * middle * float3(1.41,.94,.79);
        // 独立额纹不影响眼眶。眼妆按上下睑调整反射，保留彩绘中的高饱和细线和亮片。
        if (skinResponse.y > 1)
        {
            float orbit = smoothstep(13,25,x)*smoothstep(807,842,p.x) *
                          (1-smoothstep(869,890,p.x))*(1-smoothstep(53,75,x));
            float lash = (1-smoothstep(865,879,p.x))*smoothstep(853,860,p.x)*orbit;
            float lower = (1-smoothstep(870,882,p.x))*smoothstep(858,865,p.x)*orbit;
            float coverage = pow(saturate(paint.a),.61)*orbit;
            float tone = dot(c,float3(.28,.61,.11));
            // 眼影在上睑毛根处随睫毛遮光，外眼角和下睑保留彩色线条。
            float upper = smoothstep(15, 26, x) * (1 - smoothstep(50, 62, x)) *
                          (1 - smoothstep(854, 861, p.x)) * smoothstep(839, 848, p.x);
            float top = 1 - smoothstep(853, 863, p.x);
            float red = saturate((color.r - color.g) * 2.44) * smoothstep(.02, .27, paint.a);
            float wing = smoothstep(847, 856, p.x) * (1 - smoothstep(857, 867, p.x)) *
                         smoothstep(33, 48, x) * (1 - smoothstep(51, 65, x));
            c *= (1 - orbit * float3(.252, .314, .252) * .81) * (1 - .153 * lash) * (1 + .39 * lower);
            float weight = lerp(.46, .17, top) * chroma * orbit;
            c = lerp(c, ink * float3(1.36, .74, 1.1), weight);
            c = max(0, lerp(tone.xxx, c, 1 + .04 * coverage));
            float scattering = .41 + .33 * smoothstep(.27, .72, color.g);
            c += ink * chroma * orbit * scattering * (1 - .66 * upper);
            float value = dot(c, float3(.22, .66, .12));
            c = lerp(c, value.xxx, (.19 * upper + .17 * wing) * red);
            float reflection = exp2(-.006 * (x - 38) * (x - 38) - .12 * (p.x - 866) * (p.x - 866));
            c += reflection * float3(.008, .016, .011);
            c *= 1 + .032 * orbit * (1 - coverage) + .18 * coverage * (1 - smoothstep(.27, .68, peak));
            c *= 1 + .11 * red * lower;
            c += .04 * smoothstep(.48, .99, peak) * orbit * (1 - red) * chroma;
            float arc = exp2(-.0028 * (x - 38) * (x - 38) - .06 * (p.x - 851) * (p.x - 851));
            c += red * arc * float3(.027, .013, .013);
            c *= 1 + .09 * arc + .048 * upper * red;
            // 保留随卡彩绘里覆盖度高的实色小图案。半透明眼影仍和原有肤色混合。
            float stroke = smoothstep(.37, .83, paint.a);
            float enamel = smoothstep(.68, .98, peak) * paint.a;
            float shade = 1 - smoothstep(.2, .41, peak);
            float detail = smoothstep(18, 26, x) * (1 - smoothstep(52, 66, x));
            detail *= smoothstep(860, 865, p.x) * (1 - smoothstep(872, 882, p.x));
            float amount = saturate(.91 * chroma * stroke + .34 * enamel + .18 * stroke * shade);
            float accent = saturate((peak - min(color.r, min(color.g, color.b))) * 1.56);
            float mark = smoothstep(.12, .56, paint.a) * accent * smoothstep(.18, .47, peak);
            float bright = smoothstep(.46, .86, peak) * (1 - accent) * smoothstep(.026, .50, paint.a);
            float3 pigmentInk = ink + .31 * (ink - dot(ink, float3(.24, .67, .09)));
            float3 solid = max(pigmentInk, 0) * .47 * (1 + .03 * mark) + .009 * tone;
            solid += .17 * (1 - accent) * bright;
            float spot = exp2(-.0027 * (x - 38) * (x - 38) - .10 * (p.x - 867) * (p.x - 867));
            amount = saturate(amount * lerp(.96, 1.61, spot) + mark * (.21 + .44 * spot) - .24 * bright);
            float pen = mark * spot * detail;
            c = lerp(c, solid, detail * amount);
            c *= 1 - .305 * pen;
            c.r += .16 * pen * solid.r;
            c.gb *= 1 - .73 * pen * red;
        }
    }
    if (skin && settings.w == 2)
    {
        float2 uv = f.uv * 1024;
        float x = abs(uv.y - 529);
        c = LidDetail(c, uv, x);
        c = NoseDetail(c, uv, x);
        c = LipDetail(c, uv, x, albedo, n, v);
        // 下颌在掠射角下加深，衣领和发片仍保留自己的法线与明暗。
        float sideFace = smoothstep(38,88,x)*(1-smoothstep(103,131,x))*smoothstep(805,877,uv.x);
        float rolloff = 1-smoothstep(.012,.232,abs(dot(normalize(f.normal),v)));
        float underJaw = smoothstep(874,954,uv.x)*(1-smoothstep(83,146,x))*smoothstep(.24,.38,abs(v.z));
        c *= 1-sideFace*float3(.057,.076,.063)-rolloff*underJaw*float3(.119,.135,.131);
        c += .0015*faceArea;
        if (scalpSpace.w > 0)
        {
            // 用头部局部坐标连接额头、耳后与颈部，避免发根底色染到外露皮肤。
            float3 p = (f.bindPosition - scalpSpace.xyz) / scalpSpace.w;
            float scalp = smoothstep(-.78, -.14, p.y) * (1 - smoothstep(.13, .62, p.z));
            scalp = max(scalp, smoothstep(.54, .85, p.y));
            float2 localEar = float2((p.y - .191) / .278, (p.z + .025 - .26 * (p.y - .205)) / .236);
            float ear = smoothstep(.514, .673, abs(p.x)) * (1 - smoothstep(.51, 1.18, length(localEar)));
            float cosine = saturate(dot(normalize(f.normal), v));
            float wrap = pow(cosine, 1.6);
            float3 diffuseSkin = tint.rgb * float3(.475, .512, .551);
            float3 skinLight = diffuseSkin * (1 + .367 * (wrap - .69) + .094 * (n.y - .35) + .063 * n.z);
            skinLight *= 1 + float3(.07, -.005, -.028) * (1 - wrap);
            skinLight *= (1 - smoothstep(.55, .93, p.y) * .046) * (1 - .14 * smoothstep(.21, .64, -p.y));
            skinLight = lerp(skinLight, c * float3(1.02, .92, .938) * (.47 + .80 * cosine), ear * .83);
            c = lerp(c, skinLight, scalp * .955);
        }
        if (skinResponse.z > 0)
        {
            // 额纹等小贴花保留高分辨率遮罩。独立展开的纵轴与头模的横轴一致。
            float2 coordinates = (uv - float2(728, 400)) / 256;
            float4 decal = glossImage.SampleBias(texSampler, clamp(coordinates, .001, .999), -.28);
            if (all(coordinates >= 0) && all(coordinates <= 1) && decal.a > 0)
            {
                float3 dye = decal.rgb * float3(.916, .974, 1.025);
                float3 lit = dye * lerp(.79, 1.02, saturate(dot(n, v))) * lerp(.77, 1, visibility);
                // 正视时金属纹样反射上方柔光，侧视时只保留底色和细边。
                float3 reflection = normalize(normalize(f.normal) - float3(0, .16, 0));
                float highlight = pow(saturate(dot(reflection, v)), 20);
                lit += min(3.1 * dye, decal.a * .67) * skinResponse.w * highlight * visibility;
                c = c * (1 - decal.a) + lit;
            }
        }
    }
    if (brows && settings.w > 1.5)
        c *= .363;
    // 贴腿织物的底色已经与内衬合成。透射光随观察方向变宽，织物光泽仍随棚灯移动。
    if (settings.y == 5 && settings.w == 3)
    {
        float3 r = reflect(-v, n);
        float facing = saturate(dot(v,n));
        float wide = pow(facing, 4);
        float lamp = exp2(-47 * (r.x-.11) * (r.x-.11) - 3.1 * (r.y-.14) * (r.y-.14)) * smoothstep(.19,.83,r.z);
        float transmitted = .31 + .34 * facing + .05 * saturate(.3 + .7 * dot(n,l)) + .15 * wide;
        float3 reflected = float3(.74, .84, 1) * (.34 * lamp + .22 * spec + .032 * wide);
        c = tex.rgb * float3(.909, 1.051, 1.199) * transmitted * lerp(.92, 1, visibility);
        c += reflected * surface.z * settings.x * visibility;
    }
    // 薄连裤袜已在独立体表纹理中混合衬色。透射光与表面高光分开，保留外层袜饰的纹理。
    if (settings.y == 5 && settings.w == 15)
    {
        float3 r = reflect(-v,n);
        float facing = saturate(dot(n,v));
        float wide = pow(facing,4);
        float lamp = exp2(-49*(r.x-.083)*(r.x-.083)-3.9*(r.y-.23)*(r.y-.23)) * smoothstep(.19,.83,abs(r.z));
        float scatter = 1.048 + .36*facing + .45*wide + .10*bounce;
        float3 lace = pow(max(0, tex.rgb),.93) * float3(1.10,1.02,1.066);
        c = lace * scatter * lerp(.9,1,visibility);
        c += float3(.82,.86,.99) * (.072*lamp+.044*spec+.008*wide) * surface.z * settings.x;
    }
    if (settings.y == 0 && settings.w == 11)
    {
        // 同一张图同时绘制半透明底色与发光花纹。分离中性底色，避免叠加后变成白色块。
        float3 light = max(0, pigment - .8 * min(pigment.r, min(pigment.g, pigment.b)));
        float density = .18 + .82 * saturate(tex.a);
        c = (.12 * c + emission.rgb * 2.96 * pow(light, 1.37)) * density;
        alpha = sqrt(saturate(alpha));
    }
    if ((accessory && settings.w == 12) || (settings.y == 6 && settings.w == 13))
    {
        // 金属饰边的反光随视点移动，发光区由材质图绿色通道控制，颜色取自卡片的分区染色。
        float3 r = reflect(-v,n);
        float key = pow(saturate(dot(n,h)),91) * 1.69;
        float strip = exp2(-189*r.x*r.x - 4.4*r.y*r.y) * smoothstep(.21,.78,r.z);
        float top = smoothstep(.41,.91,r.y);
        float edge = pow(1-saturate(abs(dot(n,v))),4) * smoothstep(-.37,.29,dot(n,l));
        float lamp = (key + strip) * .71 + .094 * edge + .113 * top;
        float3 dye = pow(max(0,pigment),float3(1.05,1.46,1.41)) * float3(1.3,.72,.38);
        float3 metalColor = c * (accessory ? .34 : .18) * float3(1,.77,.48);
        metalColor += dye * lamp * settings.x * lerp(.55,1,visibility);
        if (accessory)
        {
            float3 glow = pow(max(0,pigment),float3(1.05,1.37,1.31)) * float3(1.43,.91,1);
            c = lerp(metalColor, glow * finish.z, smoothstep(.035,.48,map.g));
        }
        else
        {
            float gilt = smoothstep(.15,.47,tex.g-tex.b) * smoothstep(.11,.44,tex.r-tex.b);
            // 竖直的金属片反射侧面灯箱，雕花的法线决定亮边宽度。
            float panel = .139*pow(saturate(abs(dot(n,v))),8) +
                          .19*pow(abs(v.x),4)*pow(saturate(abs(n.x)),3);
            metalColor += pow(max(0,pigment),1.22)*float3(1.24,1.07,.46)*panel*settings.x;
            c = lerp(c,metalColor,gilt * smoothstep(.06,.22,extraMetal));
        }
    }
    if (accessory && settings.w == 14)
    {
        // 分层染色的挂帘使用双面漫反射。保留同一材质上较暗的金属流苏。
        float scatter = .71 + .23 * abs(dot(n,v)) + .17 * abs(dot(n,l));
        float3 cloth = pigment * float3(.847,.915,1.041) * scatter * .51;
        c = lerp(c * .086,cloth,1 - smoothstep(.53,.99,metal));
    }
    // 提升亮暗面过渡的对比度。在眼部和皮肤上保留柔和的漫反射。
    if (!skin && !eyes)
        c *= .72 + .37 * smoothstep(.008, .237, max(c.r, max(c.g, c.b)));
    float3 excess = max(0, c - .69);
    c = min(c, .69) + excess / (1 + excess * 3.23);
    // 加色衣纹只贡献自身的光，不随布料阴影变暗。覆盖度来自同一 UV 下的亮纹遮罩。
    if (fabricResponse.w > 0)
    {
        float rim = flow.y > 0 ? pow(1 - saturate(abs(dot(n,v))), flow.y) * flow.z : 0;
        c = tex.rgb * base * ((.29 + .14 * rim) * fabricResponse.w);
    }
    // 仅在绑定到垂饰的区域衰减反射。袖口和悬垂部件常共用一张材质。
    if (settings.y == 6 && f.drape > 0)
    {
        float rim = 1 - saturate(dot(v,n));
        c *= lerp(1, .093 + .11 * rim * rim, f.drape);
    }
    if (settings.y == 0 && settings.w == 10)
    {
        // 绒毛的散射近似双面漫反射。颈部遮挡靠内的绒毛，后缘受冷色的背光照亮。
        float3 local = f.world - head.xyz;
        float cavity = 1 - smoothstep(.98,1.67,length(local.xz));
        float rear = smoothstep(.23,.71,-local.z) * smoothstep(-.94,-.39,local.y) * cavity;
        float3 pile = pow(max(0,tex.rgb),.738) * tint.rgb * float3(.924,.971,1.143);
        float spread = .68+.23*abs(dot(v,n))+.17*abs(dot(n,l));
        float side = smoothstep(.62,1.32,abs(local.x));
        float outside = smoothstep(.86,1.43,length(local.xz));
        float root = smoothstep(-.96,-.45,local.y);
        float under = (1-outside) * smoothstep(.03,.73,-local.z);
        float3 fiber = lerp(float3(.73,.84,1.12),float3(1.17,1.15,1.03),side);
        pile *= (1 - .62*cavity) * lerp(1,float3(.48,.71,.91),rear);
        pile *= fiber * lerp(1.04,2.07,outside) * (1 - .48 * under * root);
        c = lerp(c,pile * spread * lerp(.75,1,visibility) * .924,.958);
    }
    if (settings.y == 0 && settings.w == 6)
    {
        float scatter = lerp(.79, .25, saturate(-f.drape));
        c *= scatter * lerp(.69, 1, smoothstep(.16, .96, tex.a));
        alpha = pow(saturate(alpha), 1.12);
    }
    if (settings.y == 6 && settings.w >= 7)
    {
        float inside = 1 - smoothstep(-.31, .21, dot(normalize(f.normal), v));
        float gray = dot(c,float3(.22,.71,.07));
        if (settings.w == 7)
        {
            float density = smoothstep(.073,.526,tex.a);
            float3 transmittance = lerp(float3(.47,.44,.978),float3(.85,.96,.93),density);
            c = max(.0,lerp(gray.xxx,c,1.16)) * transmittance;
            c += pow(abs(dot(n,v)),4) * float3(.023,.033,.053) * (.46 + .54 * density);
            c *= lerp(1,.73,inside);
        }
        else if (settings.w == 8)
            c = max(.0,lerp(gray.xxx,c,1.17)) * float3(.86,1.028,1.073);
        else if (settings.w == 9)
            c *= lerp(1,.081,inside);
    }
    if (settings.y == 6 && (settings.w == 0 || settings.w == 5 || settings.w == 6 || settings.w == 35 || settings.w == 36))
    {
        // 纤维在掠射角上互相遮挡，染色纱线在正对灯光时保留较高的饱和度。
        float facing = abs(dot(v,n));
        float inside = 1 - smoothstep(-.31,.21,dot(normalize(f.normal),v));
        float high = max(pigment.r,max(pigment.g,pigment.b));
        float low = min(pigment.r,min(pigment.g,pigment.b));
        float chroma = smoothstep(.28,.84,(high-low)/max(high,.008));
        float3 hue = pow(max(.001,pigment/max(.003,high)),.62);
        float3 cloth = c * lerp(1,1.34*hue,chroma);
        cloth = max(0,lerp(dot(cloth,float3(.22,.68,.1)).xxx,cloth,1.15));
        cloth *= lerp(.23,1.27,facing) * lerp(.95,1,smoothstep(.015,.25,high));
        if (settings.w == 5)
        {
            // 翻折处的内衬受外层遮光，开口边缘仍有透射色。
            c = cloth * lerp(1,.064,inside) * lerp(1,.84,chroma);
        }
        else if (weave.x > 0)
        {
            float backlight = saturate(weave.z * weave.w);
            cloth *= lerp(1,1.18 + .16*backlight,chroma);
            cloth *= lerp(1,.68,smoothstep(.43,.79,low)) * lerp(1,.61,inside);
            c = lerp(c,cloth,lerp(.5*weave.y+.23,1,chroma));
        }
        else
        {
            float amount = settings.z < 0 ? .75*weave.y : weave.y;
            c = lerp(c,cloth * lerp(1,.39,inside),amount);
        }
    }

    if (accessory && (settings.w == 16 || settings.w == 17))
    {
        // 光滑披帛上的丝印与织物使用同一张贴图。织物略有色散，浅色线迹按纤维漫反射。
        float3 dye = saturate(albedo);
        float high = max(dye.r, max(dye.g, dye.b));
        float chroma = (high - min(dye.r, min(dye.g, dye.b))) / max(.009, high);
        float3 fiber = pow(dye,1.08) * float3(.76,.94,1.31);
        fiber = max(0, lerp(dot(fiber,float3(.22,.68,.10)).xxx, fiber, 1.28));
        float thread = 1 - smoothstep(.12,.52,chroma);
        float3 ink = lerp(fiber, dye * float3(.67,.69,.73),thread);
        float side = dot(normalize(f.normal),v);
        float3 cloth = ink * (.74 + .26 * abs(side)) * lerp(.84,1,visibility) + .014 * spec;
        float lining = 1 - smoothstep(-.34,.09,side);
        if (settings.w == 17)
            cloth = lerp(cloth,fiber*.56,.91);
        c = lerp(cloth * lerp(1,.22,lining) * lerp(1,.47,smoothstep(.3,.88,v.z)), c,.12);
    }
    if (settings.y == 6 && (settings.w == 25 || settings.w == 26))
    {
        // 保留金属织线的原色。密织区从正面可见窄高光，薄纱的反射则沿曲面散开。
        bool dyed = settings.w == 26;
        float facing = saturate(dot(n,v));
        float3 reflected = reflect(-v,n);
        float gleam = exp2(-104*(reflected.x-.09)*(reflected.x-.09)-2.1*reflected.y*reflected.y);
        float peak = pow(facing,52);
        float shade = 1-smoothstep(.036,.19,max(albedo.r,max(albedo.g,albedo.b)));
        float density = dyed ? smoothstep(.793,.978,tex.a) : 0;
        float3 yarn = c*float3(.38,.324,.35) + albedo*float3(.38,.23,.32)*lerp(.64,1,shade)*(.81+.25*facing);
        float3 scatter = dyed ? float3(.013,.006,.006) : float3(.054,.014,.037);
        yarn += scatter*shade*(.76+.29*facing)*(.68+.43*smoothstep(.834,.961,tex.a));
        if (!dyed)
            yarn += float3(.006,.005,.013)*pow(saturate(1-facing),1.6);
        float lamp = .005*pow(facing,4)+.098*peak+.003*gleam+.043*spec;
        lamp *= lerp(.18,1,density)*(dyed ? lerp(.44,1,smoothstep(.08,.32,metal)) : 1);
        lamp *= (1-.19*smoothstep(.09,.73,-v.z))*lerp(.715,1,visibility);
        yarn += lerp(float3(1.18,.601,.76),float3(.913,.978,1.121),density)*lamp;
        c = lerp(c,yarn,.76*smoothstep(.1,.62,tex.a));
    }
    if (settings.y == 6 && (settings.w == 18 || settings.w == 19))
    {
        // 深色硬涂层由宽反光和狭窄灯带共同照亮。浅色织物和强饱和印花保留原有底色。
        float3 r = reflect(-v,n);
        float high = max(pigment.r,max(pigment.g,pigment.b));
        float sat = (high-min(pigment.r,min(pigment.g,pigment.b)))/max(.003,high);
        float lacquer = smoothstep(.2,.67,(pigment.r-pigment.b)/max(.01,high));
        float face = saturate(abs(dot(n,v)));
        float rear = smoothstep(.11,.66,-v.z);
        float3 color = lerp(dot(pigment,float3(.21,.72,.07)).xxx,pigment,1.45);
        float3 dye = pow(max(color,.0001),1.09)*float3(.93,.82,1);
        float tube = exp2(-135*(r.x-.115)*(r.x-.115)-5.7*(r.y-.13)*(r.y-.13))*smoothstep(.05,.65,abs(r.z));
        float spot = pow(saturate(abs(r.z)+.097*r.y),65);
        float strip = exp2(-179*(abs(r.x)-.62)*(abs(r.x)-.62)-7.7*r.y*r.y)*smoothstep(.1,.5,abs(r.z));
        float lamp = (.064*tube+.091*spot+.019*strip)*lerp(.2,1,smoothstep(.16,.74,map.a));
        lamp *= (1+.07*rear)*(1-.26*sat);
        lamp += (.019+.043*rear)*pow(face,6)+.044*pow(face,56)+.003*pow(1-face,4);
        float3 highlight = float3(.724,.74,1)*lamp*(1-.68*lacquer)*1.22;
        float direct = .019+.117*(pow(saturate(dot(n,h)),49)+.14*pow(face,8));
        highlight += float3(.7,.8,1)*direct*(1-.84*lacquer)*smoothstep(.16,.91,v.z);
        highlight += float3(.41,.52,1)*.007*pow(1-face,3.5);
        float3 coating = (highlight + dye*.237*lerp(.66,1.12,face)) * lerp(.83,1,visibility);
        coating *= (1-.44*lacquer) * settings.x;
        c = lerp(c,coating,.94*(1-smoothstep(.31,.75,high)));
        // 透明清漆的第二层反射沿原始轮廓分布，底层金属仍使用贴图法线。
        float3 smoothN = normalize(lerp(normalize(f.normal),n,.52));
        float facingShell = saturate(abs(dot(smoothN,v)));
        float3 resin = lerp(float3(.64,.67,1),float3(1,.091,.21),lacquer);
        float sleeve = settings.w == 19 ? .32 : 1;
        float collar = smoothstep(-4.3,-1.21,f.world.y-head.y);
        float lower = 1-smoothstep(-10,-6.4,f.world.y-head.y);
        float3 base = c*lerp(float3(1,1,1.17),float3(1,.43,.76)*1.33,lacquer);
        base *= .69*sleeve*lerp(1,.76,lower);
        float reflection = .348*pow(facingShell,21)+.103*pow(face,54);
        reflection += .038*pow(face,10)+.096*pow(saturate(.4*n.y+.87*face),14);
        reflection *= lerp(.37,.95,visibility)*(.57+.43*map.a)*lerp(.27,1,collar);
        float3 gloss = settings.x*resin*reflection*lerp(1,.63,lower);
        gloss += .102*float3(1,.047,.13)*pow(face,23)*lacquer;
        gloss += .47*float3(.16,.22,.44)*pow(facingShell,69)*smoothstep(.76,.99,metal);
        c = lerp(c,base+gloss,1-smoothstep(.19,.98,high));
        // 局部凹凸只改变最窄的一层高光，不扩大发光纹路和肩甲的轮廓。
        float detail = smoothstep(0, .54, abs(normalize(f.normal).y - n.y));
        float upper = smoothstep(-6.4, -2, f.world.y - head.y);
        float tight = pow(face, 38);
        float energy = (.1 * smoothstep(.06, .74, v.z) + .19 * rear) * tight + .14 * detail * pow(face, 17);
        energy += (.092 * upper + .151 * lower) * pow(face, 29);
        energy *= lerp(.69, 1, map.a);
        float3 cool = float3(.77, .86, 1.17) * lerp(.42, 1, visibility);
        float3 varnish = lerp(cool, float3(1, .086, .18), lacquer);
        float flash = .037 * pow(saturate(dot(n, h)), 109) + .005 * pow(1 - face, 4) + .004 * tube + .008 * strip;
        float3 sheen = cool * flash * (1 - .78 * lacquer) + varnish * energy;
        c *= lerp(1.015, 1.26, smoothstep(.19, .52, high)) * (1 + .04 * lacquer);
        if (settings.w == 19)
        {
            c *= 1.084;
            sheen += varnish * (1 - .32 * lacquer) * (.134 * pow(face, 17) + .06 * upper * face * face);
            sheen *= .67;
        }
        else
            sheen *= lerp(1.2, 1, lower);
        c += .75 * sheen;
    }
    if (settings.y == 6 && settings.w == 34)
    {
        // 无金属度贴图的亮面布料由法线和分区染色决定高光，背光处保留窄反射。
        float face = saturate(abs(dot(n, v)));
        float3 r = reflect(-v, n);
        float rear = smoothstep(.06, .74, -v.z);
        float upper = smoothstep(-6.4, -2, f.world.y - head.y);
        float shine = .083 * pow(face, 24) + .033 * rear * pow(face, 50) + .177 * pow(face, 65);
        float3 highlight = float3(.84, .91, 1.03) * shine * lerp(.86, 1, visibility);
        float tube = exp2(-172 * (r.x - .07) * (r.x - .07) - 4.3 * (r.y - .085) * (r.y - .085));
        float strip = exp2(-269 * (abs(r.x) - .48) * (abs(r.x) - .48) - 4.7 * r.y * r.y);
        float3 flash = float3(.64, .72, 1.06) * (.007 * pow(saturate(dot(n, h)), 109) + .003 * tube + .004 * strip);
        float high = max(pigment.r, max(pigment.g, pigment.b));
        c *= lerp(.715, 1.24, smoothstep(.012, .37, high));
        c = (c + highlight + flash) * lerp(1, .49, upper);
    }
    if (settings.y == 6 && settings.w == 20)
    {
        // 透光披巾由底料和流动的亮纹组成。底料密度来自透明通道，亮纹强度来自色带。
        float face = saturate(abs(dot(n, v)));
        float fresnel = pow(1 - face, 3);
        float stripe = smoothstep(.27, .71, tex.r);
        if (fabricResponse.w > 0)
        {
            float light = (.61 + .64 * stripe) * (1 - .74 * smoothstep(.03, .67, -v.z));
            light *= lerp(1.6, 2.62, smoothstep(.12, .86, tex.r)) * lerp(.68, 1.34, smoothstep(-.4, .8, v.z));
            c *= float3(.176, .161, .17) * light;
            c += fresnel * .56 * tex.rgb + .021 * tex.a * smoothstep(.13, .86, v.z);
            alpha = pow(saturate(alpha), 1.29);
        }
        else
        {
            float density = smoothstep(.024, .313, tex.a);
            c *= .434 * (1 - .32 * stripe) * lerp(.14, .945, density);
            c += (.061 * fresnel + .033 * density * smoothstep(.4, .93, v.z)) * tex.rgb;
            alpha = pow(saturate(alpha), .86);
        }
    }
    else if (settings.y == 6 && fabricResponse.w > 3)
    {
        // 高强度发光花纹只叠加有覆盖的细线，避免透明区的底色渗入亮带。
        alpha = pow(saturate(alpha),.41);
        c = pow(max(0,c),.92)*.51 + alpha*float3(.081,.006,.012);
    }
    if (accessory && settings.w == 35)
    {
        // 光亮背饰保留冷色金属与有色漆面的分界，法线控制边缘的窄反光。
        float high = max(pigment.r, max(pigment.g, pigment.b));
        float low = min(pigment.r, min(pigment.g, pigment.b));
        float face = saturate(abs(dot(n, v)));
        float3 r = reflect(-v, n);
        float side = smoothstep(.23, .9, abs(v.x));
        float rear = smoothstep(-.4, .8, -v.z);
        float lamp = .08 * pow(face, 12) + .124 * pow(face, 64) + .027 * pow(1 - face, 4);
        lamp += .188 * pow(saturate(dot(n, h)), 85) + .112 * exp2(-93 * r.x * r.x - 4.4 * r.y * r.y) * abs(r.z);
        float3 dye = max(.00001, lerp(dot(pigment, float3(.21, .71, .08)).xxx, pigment, 1.46));
        float ink = smoothstep(.07, .3, high);
        float3 panel = pow(dye, 2.19) * lerp(.076, 3.35, ink);
        float saturation = smoothstep(.12, .52, (high - low) / max(.01, high));
        panel += float3(.82, .93, 1) * lamp * lerp(.012, 1, ink) * (1 - .53 * saturation);
        float warm = smoothstep(.015, .22, pigment.r - pigment.g);
        float3 bright = lerp(panel, pigment * 1.86 + lamp * float3(.14, .025, .004), warm);
        c = bright * lerp(.67, 1, visibility) * lerp(1, .19, side) * lerp(1, .46, rear);
    }
    if (accessory && (settings.w == 22 || (settings.w == 21 && environment.z == 0)))
    {
        // 切面与包边分开反射灯带。保留染色和底色，让反光跟随法线与视线移动。
        float3 r = reflect(-v,n);
        float edge = pow(1-saturate(dot(v,n)),3.1);
        float spot = pow(saturate(abs(r.z)+.16*r.y),18);
        float band = exp2(-74*(abs(r.x)-.32)*(abs(r.x)-.32)-5*(r.y-.29)*(r.y-.29));
        float strip = exp2(-71*(abs(r.y)-.63)*(abs(r.y)-.63)-2*r.x*r.x);
        float3 metal = float3(.055,.063,.17)*(dot(c,float3(2,2,2))+.024);
        float3 facet = float3(.19,.41,1)*(.08*abs(n.x)+.066*(spot+band+.56*strip)+.054*edge+.009);
        float3 glow = settings.w == 21 ? facet*(.15+.92*tint.rgb)+.69*metal
                                        : float3(.24,.273,.45)*strip*.19+.33*metal;
        c = c*.34 + glow*.31;
    }

    if (environment.x > 0 || environment.y > 0)
    {
        float3 reflectDir = reflect(-v, n);
        float3 outside = reflectedLight.SampleLevel(texSampler, reflectDir, 0).rgb;
        float fresnel = pow(1 - saturate(dot(n,v)), 3);
        float3 reflected = environment.x * outside;
        if (environment.z == 1)
        {
            // 内层使用切面法线，外层还含有独立的折射图。用真实三角面求光轴，
            // 叠加法线贴图起伏。染色只衰减透射分量，界面反射保留光源颜色。
            float3 flat = cross(ddy(f.world), ddx(f.world));
            flat *= rsqrt(max(1.e-16, dot(flat,flat)));
            flat *= dot(v,flat) < 0 ? -1 : 1;
            float3 baseN = normalize(f.normal);
            baseN *= dot(v,baseN) < 0 ? -1 : 1;
            float3 axis = lerp(baseN, flat, .92) + .82 * (n - baseN);
            float3 g = axis * rsqrt(max(1.e-12, dot(axis,axis)));
            float cosI = saturate(dot(g,v));
            float3 r = reflect(-v,g);
            float3 t = refract(-v,g,environment.w);
            float3 light = FacetReflection(r, 1 - gloss);
            float3 depth = transmittedLight.SampleGrad(texSampler,t,ddx(t),ddy(t)).rgb;
            // 折射率为 1 时，光线直达背面。仍由背面切面与贴图法线决定二次反射的方向。
            float3 backing = normalize(2 * baseN - g);
            float3 tw = reflect(t, backing);
            float3 inner = FacetReflection(tw, 1 - gloss);
            float index = (1 - environment.w) / (1 + environment.w);
            float f0 = max(.034, index * index);
            float fr = f0 + (1 - f0)*pow(1-cosI,5);
            float3 dye = max(.0001, albedo * facetRim.w);
            float energy = max(dye.r,max(dye.g,dye.b));
            // 不为白底、透明无染料的宝石指定固定色相。由底图和吸收光程决定色散。
            float path = 1.3 + (1 - cosI) * 4.4 + 3.3*metal;
            float3 transmittance = pow(saturate(dye/energy),path);
            float3 coating = lerp(float3(.77,.80,1), transmittance, .63);
            float3 studio = float3(.86,.78,1.12);
            float3 lightBox = StudioRadiance(r, .034);
            float3 returnBox = StudioRadiance(tw, .076);
            float3 reflectedFacet = light * (.061 + .56*light) + .95 * lightBox * (fr + .10);
            float3 transmittedFacet = depth * (.08 + 1.47*inner*inner + .51*returnBox) * (1 - fr);
            float edge = saturate(facetRim.x + facetRim.y * pow(1 - cosI,facetRim.z));
            float3 rimShine = facetColor.rgb * (edge * facetColor.w);
            float3 specular = (.08 + .44*gloss) * reflectedFacet * environment.x;
            float3 bounce = (transmittedFacet * environment.y + .19*inner*inner) * transmittance;
            float3 radiance = sqrt(energy) * studio * (specular * coating + bounce) + rimShine;
            // 当折射率为 1 时各个切面的直通光接近同色，棱边仍需保留来自灯条的反射。
            float3 frontLamp = StudioRadiance(r,.015);
            float3 backLamp = StudioRadiance(tw,.026);
            float3 glare = pow(max(0,frontLamp - .18),1.69) * environment.x;
            float3 flash = pow(max(0,backLamp - .21),1.51) * environment.y;
            float3 planes = (glare * coating + flash * transmittance) * (.035 + .19 * gloss);
            float3 refraction = inner * depth * transmittance * environment.y;
            float3 internalLight = lerp(.14,.69,fr) * refraction;
            // 粗糙表面将离散灯带展宽，光滑的切面则能反射另一面的灯带。
            float clear = smoothstep(.19,.36,gloss) * smoothstep(.05,.105,energy);
            float3 internalRay = reflect(reflect(-v,g),baseN);
            float3 facetLight = StudioRadiance(internalRay,(1-gloss) * .052);
            float3 returnLight = (.21 * facetLight + .4 * lightBox) * depth * transmittance;
            float3 caustic = (planes + internalLight + returnLight) * sqrt(energy);
            float3 colored = radiance * lerp(1,.27,clear) + caustic * (3.76 * clear);
            c = colored * lerp(.57,1,visibility) + .016 * albedo;
        }
        else if (environment.z == 2)
        {
            float3 second = transmittedLight.SampleLevel(texSampler, reflectDir, 0).rgb;
            c += (.28 + .46*fresnel) * (reflected + environment.y * second) * (.24 + tint.rgb);
        }
        else
        {
            c += reflected * (.047+.24*fresnel) * (.23+.77*tint.rgb);
        }
    }
    if (accessory && (settings.w == 23 || settings.w == 24))
    {
        // 无反射图的抛光配饰。前方有柔光箱，两侧为窄灯带，漆面与金属共用原来的分区遮罩。
        float3 r = reflect(-v,n);
        float3 paint = pow(max(.0001,pigment),1.04);
        float high = max(paint.r,max(paint.g,paint.b));
        float low = min(paint.r,min(paint.g,paint.b));
        float facing = saturate(abs(dot(v,n)));
        float saturation = (high-low)/max(.01,high);
        paint = max(0,lerp(dot(paint,float3(.24,.65,.11)).xxx,paint,1.33));
        float bare = smoothstep(.048,.28,high);
        float side = (1-abs(n.z))*(1-abs(n.z));
        float band = exp2(-18*(r.y-.05)*(r.y-.05))*smoothstep(-.14,.6,abs(r.z));
        float window = exp2(-1.56*r.x*r.x-2.53*(r.y-.13)*(r.y-.13))*smoothstep(-.14,.81,r.z);
        float tube = exp2(-144*(abs(r.x)-.49)*(abs(r.x)-.49)-2.7*r.y*r.y)*smoothstep(.25,.82,r.z);
        float front = exp2(-6.7*n.x*n.x-3*n.y*n.y)*smoothstep(.13,.76,n.z);
        float back = exp2(-1.45*r.y*r.y)*smoothstep(.18,.91,-r.z);
        float sky = smoothstep(-.19,.82,r.y);
        float lamp = .071*sky+.052*window+.233*front+.019*pow(1-facing,5)+.016*band+.026*back+.036*tube;
        bool ear = settings.w == 23;
        float3 coated = paint * (float3(.081,.08,.105) + side*.072) + float3(.85,.99,1.15)*lamp*(paint+.047);
        coated *= lerp(.86,1,visibility) * (ear ? .76 : 1.08);
        float dark = 1-smoothstep(.01,.23,high);
        float color = smoothstep(.12,.62,saturation);
        coated *= (1-.71*dark) * (ear ? 1-.5*smoothstep(.12,.66,-n.z) : 1-.42*side);
        coated += float3(.76,.92,1.13)*bare*(.245*pow(saturate(n.z),25)*facing+.029*band*paint.b);
        coated += float3(.17,.15,.08)*color*pow(saturate(n.z),6) + .023*color*pow(facing,3);
        coated += .047*dark*pow(facing,33);
        c = lerp(c,coated*settings.x,.9*smoothstep(.33,.68,metal));
    }
    if (accessory && strandMap.y > 0)
    {
        // 彩绘贴图已包含发束的层次，保留图上的明暗并压低冷色发梢上的暖色反射。
        float cool = smoothstep(.017,.18,albedo.b-albedo.r);
        c = lerp(c, albedo * float3(.34,1.095,1.16), .69 * cool) * .83;
    }

    if (settings.y == 6 && settings.w >= 27 && settings.w <= 29)
    {
        // 亮片布的底色、窄面高光与金属包边各自反射。微光在布料的 UV 中保持稳定。
        float3 g = normalize(lerp(n,normalize(f.normal),.32));
        float3 r = reflect(-v,g);
        float face = saturate(abs(dot(v,g)));
        float stripe = exp2(-72*(r.x-.16)*(r.x-.16)-1.74*r.y*r.y);
        float glare = .216*pow(face,67)+.015*pow(face,8)+.068*pow(saturate(dot(g,h)),58)+.083*stripe;
        float noise = frac(52.982*frac(dot(frac(f.uv*1978.72),float2(.06711,.005838))));
        float energy = settings.x*lerp(.41,1.1,visibility)*(.43+.57*smoothstep(.14,.88,v.z));
        glare *= energy*(1+.54*strandResponse.x*(noise-.48));
        float3 shine = float3(.94,1,1.067)*glare;
        float trim = smoothstep(.09,.43,(pigment.r-pigment.b)/max(.02,pigment.r));
        if (settings.w == 27)
        {
            float pale = smoothstep(.17,.54,pigment.g);
            c *= lerp(.69,.89,pale)*float3(1.022,1,.978);
            c += shine*(1-.86*trim)*lerp(.84,1,pale);
        }
        else if (settings.w == 28)
        {
            c = c*.91+.82*shine*(1-.21*trim)+.126*pow(face,14)*float3(.8,.9,.94)*energy;
        }
        else
        {
            c = .445*c+.026*shine;
            c += energy*(float3(.87,.92,1)*(.186*pow(face,52)+.012*stripe)+
                         float3(.001,.013,.021)*pow(face,12));
        }
    }
    if (settings.y == 6 && settings.w == 30)
    {
        // 无金属通道的针织袜以漫射为主，高光随织物表面的起伏减弱。
        c = lerp(c,albedo*float3(.42,.46,.51)*lerp(.69,1,visibility),.81);
    }

    if (settings.y == 6 && (surface.y == 3 || surface.y == 4))
    {
        float3 r = reflect(-v,n);
        float face = saturate(abs(dot(n,v)));
        float spot = pow(saturate(abs(r.z) + .055*r.y),43);
        float strip = exp2(-117*(abs(r.x)-.17)*(abs(r.x)-.17) - 4.7*r.y*r.y)*smoothstep(.16,.7,abs(r.z));
        float rear = smoothstep(.12,.66,-v.z);
        // 细密织物保留明暗拼接，朝向棚顶的布面和斜看时的反射分开计算。
        if (surface.y == 4)
        {
            // 金属丝嵌在漫射纤维中，缎面的光带沿着法线变化。光斑宽度由实际粗糙度决定。
            float density = saturate(metal);
            float smoothness = saturate(gloss);
            float3 yarn = pigment * float3(.90, 1.015, 1.11);
            float3 panel = yarn * (.196 + .56*face + .17*diffuseLight + .04*rear);
            panel *= lerp(.49,1,visibility) * lerp(.63,1,occlusion);
            float width = lerp(4., 54., smoothness*smoothness);
            float softbox = pow(face, width);
            float lamp = pow(saturate(dot(n,h)), width*3.6);
            float3 reflected = lerp(.23.xxx, sqrt(saturate(pigment)), density);
            float highlight = smoothness * (1.03 * softbox + .56 * lamp + .5 * strip + .34 * spot);
            c = panel * (1 - density * .12) + reflected * highlight * settings.x * visibility;
        }
        else
        {
            // 薄纱织纹的密度、底色和金属镶边分别参与柔光与背光。
            float high = max(pigment.r,max(pigment.g,pigment.b));
            float color = smoothstep(.23,.66,(high-min(pigment.r,min(pigment.g,pigment.b)))/max(high,.002));
            float band = smoothstep(.13,.57,map.g);
            float3 silk = pigment*float3(.88,.95,1)*(.427+.43*face+.25*diffuseLight+.093*bounce)*lerp(.77,1,visibility);
            float3 dye = lerp(c,silk,.649);
            float sheen = lerp(1-.307*band,.756+.11*map.g,color);
            dye *= lerp(float3(.997,.939,1),float3(.92,1.08,1.12),color)*.956;
            dye *= lerp(1,.84,smoothstep(.1,.78,v.z)*(1-color));
            dye *= 1-.67*saturate(fwidth(map.g));
            float flash = .016*(.86*spot+.34*strip+pow(face,9)) + .024*pow(1-face,4);
            float fill = .161*pow(face,5)*(.06+.94*rear);
            float light = flash*(1-.59*color)+fill+.075*band*pow(face,11) + .008*(spot+.54*strip);
            c = dye*sheen + (1-.33*color)*(.74+.26*map.r)*light*lerp(.56,1,visibility)*settings.x;
        }
    }
    if (settings.y == 6 && settings.w == 31)
    {
        // 双层缎面在染色后还要乘以材质的底色增益。腰带与裙面共享法线，分开计算饰边和漫射。
        float3 r = reflect(-v,n);
        float face = saturate(abs(dot(n,v)));
        float front = smoothstep(.1,.7,v.z);
        float back = smoothstep(.1,.7,-v.z);
        float inside = 1-smoothstep(-.31,.21,dot(normalize(f.normal),v));
        float bar = exp2(-101*(r.x+.094)*(r.x+.094)-1.73*r.y*r.y)*smoothstep(.16,.67,abs(r.z));
        float lobe = pow(saturate(dot(n,h)),66.);
        float strip = exp2(-315*(abs(r.x)-.31)*(abs(r.x)-.31)-2.39*r.y*r.y)*abs(r.z);
        float beam = pow(face,21);
        float3 dye = max(.0001,pigment);
        float gray = dot(dye,float3(.29,.59,.12));
        float3 gain = fabricTint.rgb;
        float coated = smoothstep(1.,1.44,max(gain.x,max(gain.y,gain.z)));
        float3 panel = pow(max(.0001,dye*gain*gain+c*.58),.595);
        panel = lerp(dot(panel,float3(.29,.59,.12)).xxx,panel,1.02)*float3(.805,1.01,1.073);
        panel *= .29+.514*face+.114*saturate(dot(l,n))+.31*back;
        float shade = lerp(.56,1,occlusion)*lerp(.74,1,visibility);
        panel *= shade*lerp(1.34,.48,smoothstep(.08,.49,gray));
        float light = .072*strip+.089*bar+.19*beam+.052*pow(1.-face,3.7)+.082*lobe;
        panel += light*lerp(.67,1,gloss)*float3(.8,.94,1.08)*settings.x;
        panel *= (.98-.15*front+.074*back)*lerp(1,.88,inside);
        panel += .026*shade;
        float3 trim = c*.79*lerp(.96,1,occlusion)*lerp(.91,1,face);
        trim = lerp(dot(trim,float3(.27,.62,.11)).xxx,trim,.66);
        trim += .074+.026*(bar+strip+lobe+beam)*settings.x;
        trim *= lerp(.67,1.,face)*lerp(.93,1.,visibility);
        trim += .089*dye*back+.032*front;
        c = lerp(trim,panel,coated);
        if (settings.z < 0)
            alpha = saturate(alpha*(1+.31*coated)+.22*saturate(alpha*6));
    }
    if (fabric && settings.w == 32)
    {
        // 同一张服饰图集可同时含有弹力布、银色金属和带色镀层。四个染色区共用反射方向。
        float3 r = reflect(-v,n);
        float face = saturate(abs(dot(n,v)));
        float3 dye = max(.0001,pigment);
        float high = max(dye.r,max(dye.g,dye.b));
        float color = smoothstep(.13,.53,(high-min(dye.r,min(dye.g,dye.b))) / high);
        float gold = smoothstep(.016,.107,dye.g-dye.b);
        float polishedCoat = smoothstep(.16,.85,extraMetal);
        float3 hue = pow(dye/high,1.2);
        float spot = pow(saturate(abs(r.z)+.056*r.y),43);
        float bar = exp2(-145*(r.x+.058)*(r.x+.058)-2.9*r.y*r.y)*smoothstep(.16,.67,abs(r.z));
        float strip = exp2(-268*(abs(r.x)-.48)*(abs(r.x)-.48)-3.1*r.y*r.y)*abs(r.z);
        float lamp = 1.49*pow(saturate(dot(n,h)),71) + .21*spot + .17*bar + .093*strip;
        lamp += .035*smoothstep(.28,.88,r.y) + .018*pow(1-face,4);
        float3 fiber = hue*float3(1.33,.862,1.08)*pow(high,.85)*(.2 + .53*pow(face,1.39) + .04*diffuseLight);
        fiber = (fiber + .004*lamp*settings.x)*lerp(.16,1.1,color);
        float3 coating = pow(dye,1.66)*(.03 + .22*face + .44*pow(face,27));
        coating += dye*lamp*.63*settings.x;
        float3 gilt = hue*hue*high*(.079 + .89*pow(face,19) + .52*lamp*settings.x);
        float3 foil = pow(dye,.93)*(.018 + .12*face + 1.19*pow(face,16) + .55*lamp*settings.x);
        foil += color*.154*dye;
        float3 coated = lerp(coating*.76,foil*1.12,polishedCoat)*float3(.94,.986,1.14);
        coated = lerp(coated,gilt,gold)*lerp(.79,1,smoothstep(.31,.87,gloss));
        float3 shade = lerp(fiber,coated,saturate(smoothstep(.41,.84,metal)+gold));
        if (accessory)
            shade *= 1.07;
        c = shade*lerp(.97,1,visibility) + 1.27*finish.z*emission.rgb*map.g*dye;
    }
    if (fabric && settings.w == 33)
    {
        // 半透明罩面保留底层几何的阴影和纹理。透明度在写入深度前统一计算。
        float3 matte = float3(1.025,.827,1.043)*(.109*pow(max(pigment,.001),1.18)+.046);
        c = (matte + .037*c)*lerp(.934,1,visibility);
    }
    if (fabric && surface.y == 2)
    {
        float3 r = reflect(-v, n);
        float face = saturate(dot(n, v));
        if (accessory)
            c = CoatedAccessory(c, pigment, r, n, h, face, gloss, metal);
        else if (settings.z < 0)
        {
            float cool = smoothstep(.014, .26, pigment.b - pigment.r);
            c *= .64 * lerp(1, 1.08, cool);
            alpha = pow(saturate(alpha), 1.98);
        }
        else
        {
            c = CoatedFabric(c, pigment, r, n, v, h, face, gloss, metal, visibility);
            if (settings.z == 0)
                c *= float3(.89, 1.06, 1.19);
        }
    }
    if (fabric && settings.w == 35)
        c = Satin(c, pigment, n, v, f, visibility, accessory, zone, tex.a);
    if (settings.y == 6 && (settings.w == 42 || settings.w == 43))
    {
        // 纱线密度直接使用底图的透明通道。沿皱褶法线分离纤维反射和染料，
        // 让叠在一起的金属绣线、透明裙片和流苏仍有各自的轮廓。
        float facing = saturate(abs(dot(n,v)));
        float3 dye = max(.0001, pigment);
        float3 ray = reflect(-v, n);
        float axis = dot(ray, normalize(float3(.31, .56, .77)));
        float beam = exp2(-112 * (axis-.81)*(axis-.81));
        float strip = exp2(-47 * ray.x * ray.x - 3 * ray.y * ray.y);
        float highlight = .37 * beam + .64 * strip + .18 * pow(1-facing,3);
        float selvedge = smoothstep(.42,.96,tex.a);
        float3 glossColor = lerp(1, dye/max(.01,max(dye.r,max(dye.g,dye.b))),saturate(metal));
        float3 fabricColor = dye * (.31 + .53 * diffuseLight + .25 * facing);
        fabricColor += glossColor * highlight * (.39 + .61 * selvedge) * (.56 + .61 * gloss);
        c = lerp(c, fabricColor * (.57 + .43 * visibility) * settings.x, .73);
    }
    // 在曝光和光晕之前调整暗部与白点。饱和的布料兼顾亮度和最亮通道。
    if (fabric || hair || skin)
    {
        float luma = dot(c, float3(.28, .606, .114));
        float value = lerp(luma, max(c.r, max(c.g, c.b)), .28);
        float shadow = 1 - smoothstep(.006, .076, value);
        float gain = lerp(.9, 1.2, shadow);
        gain = lerp(gain, .97, smoothstep(.045, .217, value));
        gain = lerp(gain, .742, smoothstep(.27, .61, value));
        gain = lerp(gain, .59, smoothstep(.601, .967, value));
        float3 color = max(0, lerp(luma.xxx, c, 1.04)) * gain + .0034 * shadow;
        color *= 1 - .11 * smoothstep(.01, .043, value) * (1 - smoothstep(.08, .17, value));
        c = max(0, lerp(c, color, accessory ? 1.19 : hair ? .68 : skin ? .22 : 1));
    }
    if (settings.w == 36)
        c = LacqueredCloth(c, pigment, n, v, h, normalize(f.normal), visibility, metal, extraMetal, zone.g);
    if (settings.w == 37)
        c = Foil(c, pigment, n, v, h, normalize(f.normal), visibility, metal, extraMetal, zone.g);
    if (settings.w == 38)
        c = PatentLeather(c, pigment, n, v, h, normalize(f.normal), zone.rgb, visibility);
    if (settings.w == 39)
        c = WovenCloth(c, pigment, n, v, l, bounceDir, f, zone.rgb, visibility);
    if (settings.w == 41)
        c = PolishedMetal(c, f.normal, v, visibility);
    if (settings.w == 40)
        c = Visor(c, pigment, n, v, h, f.world - head.xyz + float3(0, .49, 0), fill, bounce, visibility);
    if (head.w > 1 && eye.w > 0 && ((skin && settings.w == 2) || brows || eyes || hair))
    {
        float3 p = f.world - head.xyz;
        float under = smoothstep(-.39, -.12, p.y) * smoothstep(.13, .39, p.z);
        float shade = under * (1 - HeadwearVisibility(f.world));
        float3 reflected = c * float3(.0068, .0036, .0056) + float3(.0024, .0012, .0015);
        c = lerp(c, reflected, saturate(shade * (hair ? .961 : .975)));
    }
    if (settings.y == 1 || settings.y == 6 || settings.y == 0)
    {
        // 从反射亮度、色度和底色估计染料在暗部的吸收。仅用显示空间计算色度，
        // 表面反射及其增益仍在线性空间叠加，保持发片透明度和高光的渐变。
        float3 display = 1.055 * pow(max(.00313,c), .416667) - .055;
        float brightness = dot(display, float3(.26, .65, .09));
        float luminance = dot(c, float3(.26, .65, .09));
        float spread = max(display.x, max(display.y, display.z)) - min(display.x, min(display.y, display.z));
        float chroma = smoothstep(.24, 1.5, spread / (brightness + .035));
        float3 hue = (display - brightness) / (brightness + .094);
        float stops = log2(max(.0001, luminance + .006));
        float value = clamp(stops + 4, -3, 4);
        float dark = 1 - smoothstep(.012, .092, luminance);
        float facing = saturate(abs(dot(n, v)));
        float sheen = pow(facing, 9);
        float incident = saturate(dot(n, l));
        float absorption = clamp(log2(max(pigment.x, max(pigment.y, pigment.z)) + .006) - stops, -3, 3);
        float3 gain;
        if (settings.y == 1)
        {
            float dye = .093 - .048 * value - .259 * dark - .22 * chroma - .263 * saturate(metal) +
                        .123 * absorption + .078 * hue.b;
            float light = .095 * (visibility - 1) + .13 * sheen - .1 * incident + .063 * n.y;
            gain = .55 * dye + .46 * light + .034;
        }
        else if (settings.y == 6)
        {
            float dye = -.12 + .056 * value - .056 * dark - .244 * chroma - .104 * saturate(metal) -
                        .116 * saturate(gloss) + .065 * absorption + .106 * hue.b + .05 * hue.r;
            float light = (.113 + .145 * metal) * sheen - .072 * incident - .051 * n.y - .052 * (1 - facing);
            float3 color = float3(-.037, .072, -.035) * chroma +
                           float3(-.064, .017, .047) * smoothstep(.18, .48, luminance) +
                           float3(.078, -.13, .052) * hue.r + float3(-.177, -.01, .187) * hue.b +
                           float3(.027, .006, -.033) * gloss;
            gain = .26 * dye + .88 * light + .78 * color - .014;
        }
        else
        {
            float dye = -.146 + .047 * value + .055 * dark - .145 * chroma - .093 * saturate(metal) +
                        .115 * saturate(gloss) + .155 * (settings.z < 0 ? 1 : 0) + .129 * hue.b;
            float light = (.11 + .075 * metal) * sheen - .101 * incident + .11 * n.y - .06 * (1 - facing);
            gain = .14 * dye + .44 * light + .016;
        }
        c *= exp2(clamp(2.37 * gain, -1.85, 1.74));
    }
    if (skin && head.w > 0 && settings.w == 2)
    {
        // 颏下与颈前共享一层反射。沿 UV 缝左右连续衰减，按几何法线计算局部遮挡，
        // 让颈根受环境反射，避免细节法线中的毛孔被放大成阴影。
        float2 uv = f.uv * 1024;
        float3 geom = normalize(f.normal);
        float underside = smoothstep(.16,.74,-geom.y);
        float mandible = smoothstep(968,992,uv.x) * (1-smoothstep(69,122,abs(uv.y-529.24)));
        float throat = (1-smoothstep(19,40,abs(uv.x-390))) *
                       smoothstep(33,49,uv.y) * (1-smoothstep(54,82,uv.y));
        float cavity = max(mandible,throat) * smoothstep(.39,.72,head.y-f.world.y);
        float facing = saturate(dot(v,geom));
        float grazing = 1 - smoothstep(.10,.49,facing);
        float shade = (.56 * underside + .12 + .19 * grazing) * cavity;
        c *= 1 - shade * float3(.85,.99,.95);
        c += throat * albedo * float3(.064,.048,.101) * facing * (1-.84*underside);
    }
    // 以表面可见度、染料吸收和入射方向修正反射能量。各材质共用光照量，
    // 光泽、遮挡和发丝透射仍由当前视角与独立场景计算。明暗修正在线性空间叠加。
    if ((settings.y == 0 || settings.y == 6 || hair || skin) && environment.z != 1)
    {
        float3 weights = float3(.26, .65, .09);
        float3 reflected = saturate(c);
        float3 display = 1.055 * pow(max(.00313, reflected), .416667) - .055;
        float brightness = dot(display, weights);
        float luma = dot(reflected, weights);
        float3 hue = (display - brightness) / (.094 + brightness);
        float spread = max(display.x, max(display.y, display.z)) - min(display.x, min(display.y, display.z));
        float chroma = smoothstep(.24, 1.5, spread / (.035 + brightness));
        float stops = clamp(log2(.006 + luma) + 4, -3, 4);
        float dark = 1 - smoothstep(.008, .07, luma);
        float highlight = smoothstep(.23, .74, luma);
        float dye = saturate(max(pigment.r, max(pigment.g, pigment.b)));
        float absorption = clamp(log2(.006 + dye) - log2(.006 + luma), -3, 3);
        float m = saturate(metal), g = saturate(gloss);
        float facing = saturate(abs(dot(n, v)));
        float sheen = pow(facing, 10);
        float incident = saturate(dot(n, l));
        float glint = pow(saturate(dot(n, h)), 8);
        float spark = pow(saturate(dot(n, h)), 55);
        float altitude = reflect(-v, n).y;
        float slope = saturate(1 - abs(dot(n, normalize(f.normal))));
        float translucent = settings.z < 0 ? 1 : 0;
        float standard = settings.w == 0 ? 1 : 0;
        float threadLuma = clamp(log2(dot(weights, saturate(tex.rgb)) + .014) + 3, -3, 3);
        float edgeSheen = pow(1 - facing, 3);
        float lambert = incident * incident;
        float3 ray = reflect(-v, n);
        float broad = exp2(-7 * ray.y * ray.y);
        float rail = exp2(-38 * ray.y * ray.y - 12 * ray.x * ray.x);
        float pole = exp2(-31 * ray.x * ray.x - 4 * ray.y * ray.y);
        float band = exp2(-59 * (abs(ray.x) - .51) * (abs(ray.x) - .51) - 9 * ray.y * ray.y);
        float incidentFlat = smoothstep(.48, .91, incident);
        float shadowEdge = 1 - smoothstep(.24, .78, visibility);
        float lightMid = smoothstep(.024, .114, dye) * (1 - smoothstep(.34, .65, dye));
        float sheenLobe = exp2(-43 * (facing - .73) * (facing - .73));
        float lateral = abs(n.x);
        float threadColor = smoothstep(.29, .74, chroma);
        float panel = smoothstep(.26, .66, m);
        float ridge = smoothstep(.31, .7, zone.g);
        float burnish = smoothstep(.4, .93, zone.r);
        float mirror = smoothstep(.14, .42, g);
        float foil = settings.w == 36 || settings.w == 37 ? 1 : 0;
        float3 response;
        if (settings.y == 6)
        {
            float value = -.06745 * dark - .20331 * highlight - .10579 * dye - .265 * m - .10392 * m * g +
                          .04987 * step(.5, surface.y) - .075 * incident + .05918 * facing - .03346 * n.y +
                          .07234 * n.x - .16385 * (visibility - 1) - .08909 * (occlusion - 1) + .03331 * sheen +
                          .12331 * m * sheen - .339 * m * (1 - facing) + .01445 * g * sheen - .14654 * edgeSheen -
                          .15385 * threadColor + .03411 * saturate(map.g) + .12964 * panel * sheen -
                          .02266 * panel * stops + .08729 * panel * broad - .01258 * foil * stops -
                          .02169 * shadowEdge * stops;
            response = value +
                       float3(.00003, .00406, -.00408) * stops +
                       float3(-.07042, -.05525, -.04666) * hue.r +
                       float3(-.00287, -.03898, -.07272) * hue.b +
                       float3(-.20534, -.1993, -.20861) * chroma +
                       float3(.13547, .1324, .13163) * absorption +
                       float3(.02347, -.01195, -.01151) * g +
                       float3(-.00653, -.00101, .00754) * m * altitude +
                       float3(-.00662, -.00347, .01009) * panel +
                       float3(-.00343, -.00186, .00529) * translucent * threadLuma +
                       float3(-.13001, -.12343, -.10963) * burnish * m;
        }
        else if (settings.y == 0)
        {
            float value = -.12643 - .01141 * hue.r - .05629 * hue.b - .1484 * chroma - .19389 * m +
                          .169 * facing - .05642 * n.y + .04729 * n.x - .04784 * (visibility - 1) -
                          .08664 * (occlusion - 1) + .04758 * m * sheen - .2099 * m * (1 - facing) -
                          .04374 * slope + .02714 * threadLuma - .05539 * edgeSheen + .01826 * lightMid +
                          .03359 * mirror - .00909 * panel * stops + .02393 * standard * altitude +
                          .01356 * standard * threadLuma + .02112 * foil * threadLuma - .01627 * ridge * m +
                          .02955 * ridge * facing;
            response = value +
                       float3(-.08288, -.06924, -.06834) * stops +
                       float3(.13104, .12948, .13221) * absorption +
                       float3(-.02483, -.02912, -.03484) * step(.5, surface.y) +
                       float3(-.08676, -.07766, -.07356) * incident +
                       float3(.08313, .07936, .0715) * sheen +
                       float3(.05207, .05993, .06506) * altitude +
                       float3(-.00821, .00024, .00798) * foil +
                       float3(.00621, -.00008, -.00612) * saturate(map.r) +
                       float3(.00151, .00154, -.00304) * foil * stops +
                       float3(-.01192, .00096, .01096) * foil * hue.b +
                       float3(.00182, -.00066, -.00116) * shadowEdge * threadLuma;
        }
        else if (hair)
        {
            float density = filtered ? 1 : 0;
            float value = -.08235 * dark - .05346 * highlight - .16857 * chroma + .06066 * translucent -
                          .19953 * m + .10917 * g + .08595 * facing - .06525 * n.y + .05247 * n.x -
                          .09801 * glint - .09513 * slope + .10314 * saturate(hairSpecular.w) +
                          .06318 * strandMap.y - .08892 * strandMap.w - .04068 * density;
            response = value +
                       float3(-.00054, -.02214, .02268) +
                       float3(-.07551, -.05535, -.05841) * stops +
                       float3(-.12573, -.17163, -.13752) * hue.r +
                       float3(.09225, .05922, .06615) * absorption +
                       float3(-.06633, -.07335, -.08613) * (visibility - 1) +
                       float3(.0225, -.02277, .00018) * saturate(sampling.w);
        }
        else if (settings.w == 2)
        {
            float value = -.13359 * dark - .18847 * highlight - .01711 * stops + .05659 * hue.b -
                          .04926 * chroma + .01664 * absorption - .06533 * dye - .05367 * n.y + .10284 * glint -
                          .03234 * spark + .05321 * altitude - .06231 * g * spark - .07683 * pole -
                          .03058 * band - .03401 * incidentFlat + .02378 * ray.x - .07359 * highlight * g -
                          .07861 * highlight * broad - .08981 * shadowEdge * threadLuma +
                          .19281 * shadowEdge * facing;
            response = value +
                       float3(-.1661, -.11449, -.1113) * hue.r +
                       float3(.01363, .00432, -.01795) * g +
                       float3(-.01046, .01025, .00021) * incident +
                       float3(.19063, .2052, .21103) * facing +
                       float3(-.04774, -.03952, -.02892) * n.x +
                       float3(-.03619, -.01485, -.00498) * sheen +
                       float3(.06364, .10017, .14196) * g * sheen +
                       float3(-.09247, -.14286, -.16234) * edgeSheen +
                       float3(-.01498, -.04452, -.05997) * lightMid +
                       float3(.02627, .03714, .05285) * sheenLobe;
        }
        else
        {
            float value = .24784 + .03252 * dark - .25302 * stops + .02942 * hue.r + .04884 * chroma -
                          .13897 * dye + .29709 * g + .1364 * incident - .12528 * n.y + .06193 * n.x +
                          .13687 * sheen - .06882 * glint - .08047 * threadLuma - .14725 * edgeSheen -
                          .04258 * rail + .08157 * shadowEdge + .02324 * g * lateral -
                          .05233 * shadowEdge * threadLuma + .03792 * shadowEdge * facing;
            response = value +
                       float3(-.34288, -.36119, -.39871) * highlight +
                       float3(.26368, .24113, .22478) * absorption +
                       float3(.44359, .52584, .55235) * facing +
                       float3(-.03463, -.02919, -.01132) * (visibility - 1) +
                       float3(.07937, .08702, .11078) * altitude +
                       float3(-.10323, -.00699, .01954) * g * sheen +
                       float3(.00222, -.05406, -.0555) * g * spark +
                       float3(.01071, .00048, -.01119) * broad +
                       float3(-.02648, -.02, -.0187) * ray.x +
                       float3(.01613, -.01788, .00175) * highlight * lambert +
                       float3(-.20465, -.15345, -.13003) * highlight * g;
        }
        c *= exp2(clamp(response, -1.14, 1.06));
    }
    // 在最后一层材质上估计漫反射和高光的曝光偏差，保持半透明混合顺序与法线方向。
    if (settings.y == 6 || settings.y == 5 || settings.y == 0 || skin || eyes)
    {
        float3 weights = float3(.26, .65, .09);
        float3 reflected = saturate(c);
        float3 display = 1.055 * pow(max(.00313, reflected), .416667) - .055;
        float brightness = dot(display, weights);
        float luma = dot(reflected, weights);
        float3 hue = (display - brightness) / (.094 + brightness);
        float spread = max(display.x, max(display.y, display.z)) - min(display.x, min(display.y, display.z));
        float chroma = smoothstep(.24, 1.5, spread / (.035 + brightness));
        float stops = clamp(log2(.006 + luma) + 4, -3, 4);
        float dark = 1 - smoothstep(.008, .07, luma);
        float highlight = smoothstep(.23, .74, luma);
        float dye = saturate(max(pigment.r, max(pigment.g, pigment.b)));
        float absorption = clamp(log2(.006 + dye) - log2(.006 + luma), -3, 3);
        float m = saturate(metal), g = saturate(gloss);
        float facing = saturate(abs(dot(n, v)));
        float sheen = pow(facing, 10);
        float incident = saturate(dot(n, l));
        float glint = pow(saturate(dot(n, h)), 8);
        float spark = pow(saturate(dot(n, h)), 55);
        float altitude = reflect(-v, n).y;
        float relief = facing - abs(dot(normalize(f.normal), v));
        float slope = saturate(1 - abs(dot(n, normalize(f.normal))));
        float translucent = settings.z < 0 ? 1 : 0;
        float standard = settings.w == 0 ? 1 : 0;
        float gap = 1 - saturate(tex.a);
        float3 beam = reflect(-v, n);
        float recess = 1 - occlusion, brightSide = smoothstep(-.77, .19, beam.y);
        float late = settings.z <= 0 ? 1 : 0, reverse = front ? 0 : 1;
        float thick = map.r, frost = map.a, coating = zone.g;
        float cold = smoothstep(.05, .5, pigment.b - pigment.r);
        float subtle = clamp(surface.x, 0, 2), lightness = brightness, value = luma;
        float dyeTint = tex.g;
        float3 Hpos = saturate(.5 + .4 * (f.world - head.xyz));
        float light1 = LocalSoftLight(Hpos, 0.59, 0.145, 0.15, 0.12);
        float light2 = LocalSoftLight(Hpos, 0.55, 0.057, 0.124, 0.087);
        float light3 = LocalSoftLight(Hpos, 0.427, 0.091, 0.072, 0.079);
        float light4 = LocalSoftLight(Hpos, 0.35, 0.082, 0.03, 0.081);
        float light5 = LocalSoftLight(Hpos, 0.61, 0.068, 0.0, 0.089);
        float light6 = LocalSoftLight(Hpos, 0.714, 0.103, 0.14, 0.18);
        float light7 = LocalSoftLight(Hpos, 0.487, 0.094, 0.164, 0.103);
        float light8 = LocalSoftLight(Hpos, 0.296, 0.076, 0.02, 0.161);
        float shiftValue = 0;
        if (settings.y == 6)
        {
            shiftValue = - .279390 * dark - .364659 * highlight - .053174 * stops + .115177 * hue.b
                        - .163232 * chroma + .036227 * absorption + .195116 * dye + .049222 * translucent
                        - .189067 * gap - .123781 * m - .181255 * g - .457498 * m * g - .144130 * standard
                        + .161210 * facing - .124335 * n.y + .083470 * n.x - .065793 * (visibility - 1)
                        + .143441 * (occlusion - 1) - .106301 * glint + .242587 * altitude
                        - .070213 * m * altitude + .808089 * m * sheen + .220697 * g * sheen
                        - .125509 * g * spark + .325060 * relief + .082544 * n.z - .037954 * beam.x
                        + .045821 * beam.z - .072102 * beam.x*altitude + .101391 * beam.z*altitude
                        + .067875 * beam.x*beam.x + .162779 * altitude*altitude + .121170 * n.x*n.y
                        - .087585 * n.z*n.y + .085963 * n.x*n.x - .457910 * n.y*n.y + .139525 * recess*m
                        + .150138 * late - .217320 * reverse - .089554 * reverse*visibility
                        - .239412 * abs(hue.b) + .064910 * hue.r*hue.b - .081044 * m*glint
                        - .052193 * facing*visibility - .101490 * incident*dark + .145854 * dye*glint
                        + .150346 * dye*dark - .082560 * dye*n.y - .117149 * facing*dye + .053570 * frost
                        - .139495 * thick*m + .237192 * coating - .106768 * cold - .167089 * subtle
                        + .159483 * dyeTint - .097871 * incident*incident - .093174 * facing*facing
                        - .102336 * dark*stops + .061545 * dark*absorption + .071872 * dark*n.x
                        - .071468 * dark*incident + .054728 * dark*m - .105995 * dark*g - .081380 * dark*spark
                        + .059766 * dark*(visibility - 1) + .091790 * dark*sheen + .092423 * dark*hue.r
                        + .154701 * dark*hue.b + .177033 * standard*absorption - .135401 * standard*m
                        - .150356 * standard*g + .073347 * standard*facing + .064615 * standard*sheen
                        - .055111 * standard*hue.r - .102988 * standard*hue.b - .070434 * gap*stops
                        + .121752 * gap*incident + .085731 * gap*hue.r;
        }
        if (settings.y == 5)
        {
            shiftValue = - .371934 * highlight - .148332 * stops - .451376 * hue.b - .606016 * chroma
                        + .224962 * absorption - .262239 * dye - .257907 * translucent - .248792 * m
                        - .172007 * standard - .110191 * step(.5, surface.y) - .247063 * incident
                        + .263013 * facing - .108320 * (visibility - 1) + .123001 * sheen
                        + .537448 * m * altitude + .425607 * m * sheen - .247172 * m * (1 - facing)
                        + .230144 * g * sheen - .114435 * slope + .054391 * beam.x + .049444 * beam.z
                        - .079584 * beam.z*altitude + .170137 * altitude*altitude + .643494 * late
                        - .117368 * reverse + .083823 * reverse*visibility - .172531 * abs(hue.b)
                        + .049795 * stops*visibility + .221870 * m*n.z - .077087 * facing*visibility
                        - .120240 * highlight*sheen - .099468 * incident*dark - .110094 * incident*incident
                        + .121612 * facing*facing - .063857 * dark*stops - .077003 * dark*n.x
                        - .070044 * dark*incident - .119968 * dark*(visibility - 1)
                        - .155913 * standard*absorption;
        }
        if (settings.y == 0)
        {
            shiftValue = - .177688 - .183069 * dark - .161650 * highlight - .032563 * stops - .041129 * hue.r
                        + .040784 * hue.b - .059789 * chroma + .172743 * absorption - .064840 * gap - .509507 * m
                        + .190609 * g - .437688 * m * g - .101816 * saturate(extraMetal) - .110828 * standard
                        - .152323 * incident + .170403 * facing - .068711 * n.y + .093753 * n.x
                        + .076998 * (visibility - 1) + .083266 * sheen - .042581 * glint + .083366 * altitude
                        - .044313 * m * (1 - facing) + .186660 * g * sheen + .400308 * relief - .089988 * slope
                        + .079379 * n.z - .036828 * beam.x + .023487 * beam.z - .076152 * beam.x*altitude
                        + .083852 * beam.z*altitude + .027049 * beam.x*beam.x + .099632 * altitude*altitude
                        + .210118 * n.x*n.y + .126253 * n.z*n.y - .028505 * n.x*n.x - .177455 * n.y*n.y
                        + .077318 * brightSide*g + .052876 * late - .169221 * reverse
                        - .069773 * reverse*visibility + .186213 * abs(hue.r) - .234275 * abs(hue.b)
                        + .250960 * hue.r*hue.b - .028630 * stops*visibility - .008285 * stops*altitude
                        - .091304 * g*n.y - .051633 * m*n.z - .251496 * highlight*sheen - .068418 * incident*dark
                        - .080377 * dye*visibility + .103581 * dye*dark + .085359 * dye*n.y - .095631 * frost
                        + .130790 * thick*m + .346203 * coating - .150119 * cold + .053347 * subtle
                        + .191558 * dyeTint - .165472 * incident*incident + .147325 * facing*facing
                        - .023309 * dark*stops - .048178 * dark*incident + .089415 * dark*m - .074072 * dark*g
                        + .046219 * dark*(visibility - 1) + .068869 * dark*sheen - .025150 * standard*stops
                        + .065071 * standard*absorption + .044024 * standard*n.x + .091957 * standard*n.y
                        - .123452 * standard*g + .074407 * standard*facing - .048391 * standard*(visibility - 1)
                        + .184365 * standard*sheen - .054579 * standard*hue.r - .067646 * standard*hue.b
                        - .059758 * gap*hue.b;
        }

        if (settings.y == 6 || settings.y == 5 || settings.y == 0)
        {
            // 限制掠射角、透明边缘与高亮区域的增益，减轻过度散射形成的光边。
            float energy = dot(c, float3(.23, .66, .11)) * .68 + .32 * max(c.r, max(c.g, c.b));
            float lit = smoothstep(.06, .26, energy);
            float influence = lerp(.9, .6, lit);
            float angular = lerp(1, smoothstep(.05, .86, facing), .63);
            float volume = lerp(1, step(0, settings.z) * smoothstep(.02, .68, tex.a), .78);
            shiftValue = clamp(shiftValue * influence * angular * volume, -.35, .34);
            shiftValue *= 1 - .6 * smoothstep(.27, .69, energy);
            shiftValue *= lerp(1, smoothstep(.007, .098, energy), .42);
        }
        if (skin && settings.w == 2)
        {
            shiftValue = .047144 - .148989 * dark - .022350 * highlight - .251621 * hue.r + .152441 * hue.b
                        + .204673 * chroma + .104597 * absorption + .029078 * translucent + .036165 * gap
                        - .039675 * g - .022658 * m * g + .006844 * incident - .062257 * facing - .086802 * n.y
                        + .051787 * n.x + .059864 * (visibility - 1) + .091521 * sheen - .052426 * glint
                        + .025914 * m * altitude - .056293 * g * sheen - .020313 * g * spark + .028602 * slope
                        + .049555 * n.z - .029047 * beam.x - .022066 * beam.z + .007857 * beam.x*altitude
                        + .035487 * beam.z*altitude - .018747 * beam.x*beam.x - .033073 * altitude*altitude
                        + .043012 * n.x*n.y - .006665 * n.x*n.x + .010384 * n.y*n.y + .019661 * brightSide
                        - .034231 * brightSide*g + .014472 * late - .115939 * abs(hue.r) - .076754 * abs(hue.b)
                        - .012552 * stops*altitude + .072082 * g*altitude - .024294 * g*n.y + .014345 * g*facing
                        - .185378 * facing*visibility + .032937 * incident*g - .025427 * incident*dark
                        - .010074 * dye*visibility + .042981 * dye*glint - .089266 * dye*dark + .046391 * dye*n.y
                        + .047859 * facing*dye - .020004 * cold - .010154 * value - .055392 * dyeTint
                        - .015490 * dyeTint*sheen - .050940 * incident*incident + .100884 * facing*facing
                        - .113924 * light1 + .032252 * light1*hue.r + .089987 * light2 + .040436 * light2*hue.r
                        + .120896 * light2*facing + .027968 * light3 - .042003 * light3*hue.r
                        - .071291 * light3*facing - .017421 * light4 + .050597 * light4*visibility
                        - .105357 * light4*hue.r + .125266 * light4*facing - .018334 * light5*visibility
                        + .046886 * light5*facing + .063189 * light6 + .161795 * light6*visibility
                        + .013070 * light7*visibility + .028619 * light7*hue.r + .204925 * light7*facing
                        - .032805 * light8 + .038784 * light8*visibility - .163157 * light8*hue.r
                        + .043997 * light8*facing;
        }
        if (eyes)
        {
            shiftValue = .015955 + .068786 * dark - .006587 * highlight - .068967 * stops + .039625 * hue.r
                        + .101700 * hue.b + .072265 * chroma + .065049 * absorption - .056241 * dye
                        - .013664 * gap + .006214 * g + .008240 * incident + .024211 * facing + .042113 * n.y
                        - .019481 * n.x - .007968 * (visibility - 1) - .161059 * sheen - .058605 * glint
                        + .183764 * spark + .046206 * altitude - .052252 * g * sheen + .055447 * g * spark
                        - .003480 * n.z - .035167 * beam.x - .024769 * beam.z + .013321 * beam.x*altitude
                        + .044795 * beam.z*altitude + .036621 * beam.x*beam.x + .105066 * altitude*altitude
                        + .056917 * n.z*n.y + .025579 * n.x*n.x + .024311 * n.y*n.y - .032947 * brightSide
                        - .008535 * brightSide*g + .021060 * abs(hue.r) + .037336 * abs(hue.b)
                        + .024408 * hue.r*hue.b - .017136 * stops*visibility + .009138 * stops*altitude
                        + .018218 * g*altitude + .008676 * g*n.y + .001572 * g*facing
                        + .002943 * facing*visibility + .038921 * incident*dark - .010776 * dye*visibility
                        - .025529 * dye*glint + .004182 * dye*dark + .013376 * dye*n.y - .022572 * facing*dye
                        - .037844 * cold - .009902 * lightness - .005404 * value - .016909 * dyeTint
                        - .025434 * dyeTint*sheen - .004353 * incident*incident + .005283 * facing*facing
                        + .031449 * light1 + .011502 * light1*visibility + .017162 * light1*hue.r
                        + .022441 * light1*facing + .004371 * light2 + .003452 * light2*facing - .014845 * light3
                        + .007427 * light3*visibility + .021088 * light3*hue.r + .004352 * light3*facing
                        - .054813 * light4 - .016996 * light4*visibility - .003321 * light4*hue.r
                        - .028544 * light4*facing + .061507 * light7 + .019181 * light7*visibility
                        + .031582 * light7*hue.r + .040775 * light7*facing - .026126 * light8
                        - .013934 * light8*visibility + .002570 * light8*hue.r - .019126 * light8*facing;
        }
        if (skin && settings.w != 2)
        {
            shiftValue = .143302 + .086736 * dark - .112600 * highlight - .104892 * stops - .014352 * hue.r
                        + .063916 * hue.b + .078894 * chroma + .064949 * absorption + .019407 * dye - .026509 * m
                        + .036018 * g - .026250 * m * g - .034334 * incident + .074446 * facing - .048437 * n.y
                        + .021544 * n.x - .053851 * (visibility - 1) + .094702 * sheen + .033232 * glint
                        - .003473 * altitude + .076795 * m * sheen - .016743 * m * (1 - facing)
                        + .017786 * g * sheen + .023831 * g * spark - .014118 * relief - .056865 * slope
                        - .003495 * n.z - .005810 * beam.x + .025063 * beam.z - .030313 * beam.x*altitude
                        + .004270 * beam.z*altitude + .019317 * beam.x*beam.x + .082386 * altitude*altitude
                        + .039287 * n.x*n.y - .049385 * n.z*n.y - .036442 * n.x*n.x - .019769 * n.y*n.y
                        + .067619 * brightSide - .014017 * brightSide*m + .032870 * brightSide*g
                        + .020195 * abs(hue.b) + .006537 * hue.r*hue.b + .006492 * stops*visibility
                        - .008243 * stops*altitude + .041015 * g*altitude - .002226 * m*glint - .003011 * g*n.y
                        - .011080 * m*n.z - .028731 * g*facing + .006235 * facing*visibility
                        + .013185 * incident*g - .013973 * highlight*sheen + .018053 * incident*dark
                        + .059341 * dye*visibility - .083950 * dye*glint + .003678 * dye*dark - .027963 * dye*n.y
                        - .048716 * facing*dye - .008647 * cold + .017385 * subtle - .010178 * lightness
                        - .013084 * value + .004693 * dyeTint - .020622 * dyeTint*sheen
                        - .007624 * incident*incident - .057486 * facing*facing - .007501 * dark*stops
                        - .006016 * dark*absorption + .005259 * dark*n.x - .005487 * dark*n.y
                        + .012713 * dark*incident + .025998 * dark*g + .000881 * dark*spark
                        + .038483 * dark*facing - .034016 * dark*(visibility - 1) + .020451 * dark*sheen
                        + .005655 * dark*hue.r + .007148 * dark*hue.b;
        }

        c *= exp2(clamp(shiftValue, -1.48, 1.36));
    }
    if (settings.y == 6 && surface.y == 4)
    {
        // 粗金属线反射宽面灯。窄光带与斜向法线共同表现织纹，避免给深色染区加白雾。
        float3 r = reflect(-v,n);
        float nv = saturate(abs(dot(n,v)));
        float smoothness = saturate(gloss);
        float3 wet = lerp(.04.xxx, saturate(pigment), saturate(metal));
        float3 rim = wet + (1 - wet) * pow(1 - nv, 5.);
        float facing = pow(nv, 2. + 5. * smoothness);
        float3 tilt = r - l;
        float stripLight = exp2(-lerp(5.,65.,smoothness)*tilt.y*tilt.y - 1.5*tilt.x*tilt.x) * saturate(dot(r,v));
        float3 dyed = lerp(saturate(pigment), rim, .32);
        float fill = (.19 * facing + .34 * smoothness * stripLight) * lerp(1.,.72,smoothness);
        c += dyed * fill * settings.x * saturate(visibility) * occlusion;
    }
    if (fabric && roughness.w > 0)
    {
        float m = zone.r;
        float g = zone.g;
        if (roughness.w == 1)
        {
            m = map.r * surface.w;
            g = lerp(roughness.x, roughness.y, saturate(map.a));
        }
        if (roughness.w == 2)
        {
            m = saturate(m * 1.31);
            g = saturate(g + .17);
        }
        float3 response = GlossSurface(pigment, n, v, l, h, m, g, occlusion, visibility);
        float influence = roughness.w == 3 ? (settings.w == 5 ? lerp(.42, .64, smoothstep(.3, .68, m)) : .39) * smoothstep(.13,.64,m)
                          : roughness.w == 2 ? .91
                          : lerp(.22,.93,max(smoothstep(.24,.68,m),smoothstep(.40,.72,g)));
        // 新旧光照模型共用分区发光遮罩。专用的独立发光图在下方单独采样。
        float mask = surface.y > 0 ? map.g : 1;
        float3 glow = .31 * mask * emission.rgb * finish.z * pigment;
        c = lerp(c, response + glow, influence);
    }
    if (settings.y == 6 && (settings.w == 35 || settings.w == 42))
    {
        float3 baseCloth = saturate(pigment);
        float face = saturate(abs(dot(n,v)));
        float3 sheen = reflect(-v,n);
        float4 threadNormal = normalImage.SampleBias(normalSampler, f.uv * normalUV.xy + normalUV.zw,-1.18);
        float2 slope = float2(threadNormal.r * threadNormal.a, threadNormal.g) - .5;
        if (surface.x == 0)
            slope = 0;
        float warp = dot(slope, float2(.74,.68));
        float brushed = exp2(-116 * (sheen.x-.29) * (sheen.x-.29) - 2.7 * sheen.y * sheen.y);
        float shine = pow(saturate(dot(n,h)), lerp(16,111,saturate(gloss)));
        float frontLamp = smoothstep(.23,.91,face);
        float ridge = abs(slope.x) + abs(slope.y);
        float fresnel = pow(1 - face,3);
        float outer = smoothstep(-.11,.23,dot(v,normalize(f.normal)));
        float ao = lerp(.19,1,saturate(1-zone.b)) * lerp(.62,1,visibility);
        float edge = lerp(.53,1,outer);
        float metalLine = smoothstep(.46,.72,zone.r);
        float3 gold = sqrt(saturate(baseCloth / max(.01,max(baseCloth.r,max(baseCloth.g,baseCloth.b)))));
        float3 lobe = lerp(1, gold, .66 * metalLine);
        float spec = (.21 + .79 * metalLine) * (.045 + .65 * shine + .19 * brushed + .073 * fresnel);
        float weaveLight = exp2(clamp(2.01 * warp, -.92, .87));
        float glint = smoothstep(.04, .28, ridge) * frontLamp * smoothstep(.05,.7,gloss);
        float3 embroidery = lobe * (spec + .42 * glint * weaveLight) * (.62 + .53 * metalLine);
        if (settings.w == 35)
        {
            // 让缎面保持染色后的色相。根据纱线起伏产生局部明暗，内衬只反射散射光。
            float contrast = exp2(clamp(3.32 * warp, -1.23, .67));
            float3 satin = c * contrast * lerp(.66, 1, outer);
            float3 filaments = embroidery * ao * settings.x * edge * (.43 + .57 * face);
            float catchLight = pow(saturate(6 * ridge),3) * frontLamp;
            // 绣线的金属遮罩与主图亮纹相交，反射沿坡度变化，不给整片底色加光。
            float relief = smoothstep(.02, .29, ridge);
            float stitch = smoothstep(.19, .73, metalLine + .26 * relief) *
                           smoothstep(.08, .44, dot(baseCloth, float3(.24, .65, .11)));
            float3 thread = lerp(gold, 1, .31) * stitch * ao * edge * (.07 + .41 * catchLight + .29 * shine);
            // 金属区的有色反射只沿细纹保留，排除大片平滑缎面和透明边缘。
            float threadMask = stitch * metalLine * relief * smoothstep(.27,.84,tex.a);
            float grazing = pow(saturate(1 - abs(dot(n,v))), 2);
            thread += gold * threadMask * ao * (.13 + .49 * catchLight + .22 * grazing) * weaveLight;
            satin *= lerp(1, 1.04, stitch);
            c = lerp(c, satin + filaments * (.068 + .63 * catchLight) + .32 * thread * settings.x, .78);
        }
        else
        {
            float3 dye = saturate(baseCloth * float3(1.02,.97,.94));
            float3 metalThread = dye * (.19 + .32 * diffuseLight + .26 * face) + embroidery * .62;
            float3 woven = max(.0001, metalThread * ao);
            float luster = smoothstep(.12,.81,tex.a);
            float values = lerp(.56, 1.12, luster);
            float3 fiber = woven * values * exp2(clamp(1.83 * warp, -1.6,1.6));
            float flash = .64 * pow(saturate(dot(n,h)),82) + .25 * glint;
            fiber += flash * sqrt(gold) * ao * (.11 + .89 * luster);
            c = lerp(c, fiber * settings.x, lerp(.68,.35,luster));
        }
    }
    if (settings.y == 6 && (settings.w == 39 || settings.w == 36 || settings.w == 5))
        c += TextileGlint(pigment, n, v, zone.rgb, occlusion, visibility);
    if (hair && hairBayer.x > 0)
    {
        // 毛干方向由当前三角形的 UV 导数确定，沿切向和横截面分别求镜面反射。
        float2 strand = strandMap.x > 0 ? f.uv.yx : f.uv;
        float3 axis = ddx(f.world) * ddy(strand.x) - ddy(f.world) * ddx(strand.x);
        axis *= rsqrt(max(dot(axis,axis),1.e-14));
        float3 q = f.world - head.xyz;
        q.y *= .54;
        float3 shell = q * rsqrt(max(dot(q,q),1.e-10));
        float diffuse = saturate(dot(n,l) * .46 + dot(shell,l) * .54);
        float facing = saturate(.56 * dot(n,v) + .44 * dot(shell,v));
        float response = smoothstep(.16,.86,diffuse) * smoothstep(.08,.79,facing);
        float vertical = dot(normalize(f.normal),float3(0,1,0));
        float curtain = smoothstep(.44,1.45,-q.y);
        float alignment = 1 - smoothstep(.32,.78,abs(vertical));
        float bend = smoothstep(.05,.43,vertical) * smoothstep(-.82,.32,q.z);
        float tips = 1 - smoothstep(.1,.53,(f.world-head.xyz).y);
        float curls = 1 - smoothstep(-.18,.44,q.z);
        float foreLock = smoothstep(.41,.89,q.z);
        float overhang = saturate(1 - smoothstep(-.74,.14,vertical));
        response = lerp(response, .65 * alignment + .22, curtain);
        response *= 1 - .68 * overhang * (1 - curtain);
        response *= 1 - .54 * tips * foreLock;
        float grain = FiberSample(f.uv, strand);
        float shift = dot(axis,h) + .065 * dot(n,h) + grain * .13;
        float band = exp2(-shift * shift * lerp(31,142,hairBayer.w));
        float peak = pow(saturate(dot(n,h)),lerp(6,45,hairBayer.w));
        float shine = lerp(peak,band,hairBayer.z) * (.15 + .85 * saturate(dot(n,h)));
        float cavity = smoothstep(.32,.80,f.drape);
        float3 reflected = .073 * hairSpecular.rgb * shine * exp2(2 * grain);
        float3 direction = lerp(float3(.20,.14,.14),float3(1.03,1.06,1.055),response);
        float3 lit = albedo * direction * (.33 + .116 * response) * exp2(1.02 * grain);
        lit *= (1 - .68 * cavity) * (.78 + .27 * alignment + .08 * bend);
        lit *= lerp(float3(1,1,1),float3(.66,.61,.57),tips * foreLock * (1 - curtain));
        lit *= 1 - curls * (.15 + .38 * overhang) * (1 - curtain);
        c = lerp(c, (lit + reflected) * (.77 + .23 * visibility) * settings.x, .76);
    }
    if (skylightVP[3][3] > .5 && eye.w > 0)
    {
        float3 q = f.world - head.xyz;
        float limit = smoothstep(-3.38, -1.25, q.y) * (1 - smoothstep(1.45,2.51,length(q.xz)));
        if (limit > 0)
        {
            float contact = OverheadShade(f.world,normalize(f.normal)) * limit;
            float low = 1 - smoothstep(-1.34,-.66,q.y);
            float face = skin && settings.w == 2 ? 1 : 0;
            // 天光绕过面颊，贴近下颌的颈部只保留环境反射。虹膜的反光比面部漫反射受影响小。
            float falloff = skin ? lerp(.17,lerp(.93,.34,face),low) : hair ? .23 : eyes ? .075 : .17;
            if (face)
            {
                // 只有遮挡投影覆盖的近场才出现窄的颏下暗部。下颌更贴近颈部时，半影收窄。
                float2 uv = f.uv * 1024;
                float neck = (1-smoothstep(21,43,abs(uv.x-390))) * smoothstep(33,49,uv.y) *
                             (1-smoothstep(51,62,uv.y));
                float chin = smoothstep(968,992,uv.x) * (1-smoothstep(65,122,abs(uv.y-529.24)));
                float near = (1-smoothstep(.88,1.05,-q.y)) * smoothstep(.48,.76,-q.y);
                float under = max(neck,chin) * near * (1-smoothstep(.33,.64,q.z));
                falloff = lerp(falloff, .90, under);
            }
            float weight = falloff * lerp(.79, 1, 1 - visibility);
            c *= 1 - contact * weight * lerp(float3(1,1,1), float3(.87,1,.97), max(face,low));
        }
    }
    if (fiberGrid.x > 0 && eye.w > 0 && (hair || skin || eyes || brows))
    {
        if (fiberGrid.w > 0)
        {
            float contact = OrnamentShade(f.world);
            float shadow = hair ? .83 : eyes ? .08 : .24;
            c *= 1 - contact * shadow * float3(.94,.98,1);
        }
        bool receiver = skin && settings.w == 2;
        float absorption;
        float depth = FiberOpticalDepth(f.world,receiver,absorption);
        if (hair)
        {
            // 透光随厚度指数衰减，留出漫射和背光。暗色发丝把更多的能量吸收在外层。
            float pigment = dot(albedo,float3(.26,.65,.09));
            float pale = smoothstep(.065,.48,pigment);
            float3 radial = normalize(f.world - head.xyz + float3(0,.0001,0));
            float rear = smoothstep(.07,.62,-radial.z);
            float opacity = 1 - exp2(-depth * lerp(.25,.15,pale));
            float3 tintThrough = 1 - opacity * lerp(.32,.36,pale) * float3(.99,1,1.01);
            // 发色与光泽贴图已经衰减的间接光不能再以原始染料的亮度叠加。
            float blonde = smoothstep(.27, .65, pigment);
            float3 reflected = min(c * 1.32,albedo) * exp2(-depth * .14);
            float3 scattered = reflected * (.025 + .19 * rear) * blonde * float3(.74,.97,1.20);
            float spec = (1 - smoothstep(.012,.082,pigment)) * (.0024 + .0050 * rear);
            float3 gleam = spec * float3(.77,.91,1.22) * saturate(hairSpecular.w * 2);
            float3 exposed = (scattered + gleam) * (.37 + .63 * saturate(abs(dot(n,v))));
            c = (c + exposed) * tintThrough;
        }
        else
        {
            c *= 1 - (eyes ? .033 : .064) * (1 - exp2(-.45 * depth));
            if (receiver && absorption > 0)
            {
                float brim = smoothstep(-.51,-.16,(f.world-head.xyz).y);
                float thick = smoothstep(1.15,3.6,absorption);
                float blocked = (1 - exp2(-.74 * absorption)) * (.21 + .39 * (1 - visibility) + .36 * thick);
                c *= 1 - brim * blocked * float3(.91,1,.96);
            }
        }
    }
    if (hair && strandRelief.z > 0)
    {
        float2 uv = f.uv * strandOcclusionUV.xy + strandOcclusionUV.zw;
        float4 occ = strandOcclusion.Sample(strandOcclusionSampler, uv);
        float4 area = strandOcclusion.SampleBias(strandOcclusionSampler, uv, 2.65);
        float ridge = clamp((occ.g-area.g)*.78 + (occ.a-area.a)*.50, -.5, .35);
        // 大尺度遮蔽只作用于间接散射光。沿发轴保留贴图里的深浅变化，透明覆盖不变。
        float indirect = lerp(.78, .38, visibility * saturate(dot(n,l)));
        c *= lerp(1, max(.10,area.g), indirect) * exp2(1.57 * ridge);
    }
    if (hair && hairReflection.w > 0 && strandResponse.w <= 0)
    {
        // 镜面分量来自毛干外层，不能与内部染料同样衰减。按网格 UV 解算实际发轴，
        // 沿主光和视线的半角方向形成窄反射，弯曲的发片逐束偏转。
        float2 fiberUV = strandMap.x > 0 ? f.uv.yx : f.uv;
        float3 axis = ddx(f.world) * ddy(fiberUV.x) - ddy(f.world) * ddx(fiberUV.x);
        float length2 = dot(axis, axis);
        axis *= rsqrt(max(length2, 1.e-16));
        axis *= axis.y < 0 ? -1 : 1;
        float3 offset = f.world - head.xyz;
        float3 normal = normalize(offset * float3(1,.46,1) + float3(0,.0001,0));
        float facing = saturate(dot(normal,v));
        float value = dot(albedo,float3(.26,.65,.09));
        float pale = smoothstep(.07,.39,value);
        float spread = FiberSample(f.uv, fiberUV);
        float tilt = dot(axis,h) - .041 + .33 * spread;
        float rough = 1 - hairSpecular.w;
        float width = lerp(252,81,rough);
        float peak = exp2(-tilt * tilt * width);
        float forward = smoothstep(-.19,.64,normal.z);
        float side = abs(dot(n,v));
        float strip = offset.y - lerp(-.21,.058,forward) + .126 * dot(axis,v) + .24 * spread;
        float focus = exp2(-48 * strip * strip);
        float curve = saturate(sampling.y * .28);
        float ring = hairReflection.x * hairReflection.y * step(1.e-16,length2);
        float sheen = pow(saturate(1 - side), hairReflection.z);
        float posture = smoothstep(-.64,-.21,offset.y) * (1 - smoothstep(.35,.82,offset.y));
        float light = (.22 + .78 * visibility) * (.34 + .66 * saturate(dot(h,normal)));
        float band = curve * ring * facing * posture * peak * (.15 + focus * .85);
        float3 color = hairSpecular.rgb * hairSpecular.rgb;
        float3 f0 = (.016 + .047 * color) * lerp(.81,1.28,surface.w);
        float3 rimLight = float3(.023,.023,.035) * sheen * (.17 + .83 * surface.w);
        float3 key = (f0 * band * light + rimLight * (.19 + .43 * visibility)) * (1 - .91 * pale);
        // 仅提升掠射束和发环的各向异性，避免低频漫反射把细纹冲淡。
        float micro = exp2(clamp(7.5 * spread, -2.63, 2.22));
        c += key * micro * (.26 + .61 * hairSpecular.w) * settings.x;
        // 横向遮罩的主发以 UV 解出的弯曲发轴为准。只在迎光纤维上形成窄高光，
        // 背光发绺保留层间暗部，不借用配饰前发的重建纹理。
        if (strandMap.x > 0 && strandMap.w == 0 && strandResponse.x > 0 && sampling.y > 0)
        {
            float orientation = abs(dot(axis, v));
            float roll = FiberBand(dot(axis,h), 24);
            float wrap = pow(saturate(dot(n,h)), 3);
            float relief = saturate(.51 * roll + .35 * wrap + .14 * sheen);
            float cavity = lerp(.34, 1, visibility) * saturate(1 - .66 * f.drape);
            float strength = curve * ring * (1 - pale) * cavity * (.41 + .59 * side);
            float3 luster = (.007 + .021 * color) * (relief * relief * relief + .042 * orientation);
            float3 dye = saturate(c / max(.012, max(c.r, max(c.g, c.b))));
            float3 reflected = luster * lerp(dye, 1, .47) * smoothstep(.38, .83, relief);
            // 横向色罩的发结在转折处形成第二条反射带。按法线和发轴抑制平坦区域及发束缝隙。
            float ridge = smoothstep(.03, .43, abs(dot(n,axis)) + abs(spread));
            float arc = exp2(-36 * pow(abs(dot(axis,h) - .16 + .27 * spread), 2));
            float contour = smoothstep(.24,.77,side) * (1 - smoothstep(.86,1,side));
            float3 coat = lerp(dye, float3(.91,.90,1), .54);
            reflected += coat * (.032 * arc + .009 * roll) * ridge * contour * micro;
            c = max(0, c * (1 - .028 * strength * (1 - wrap)) + reflected * strength * settings.x);
        }
        // 主发和恢复遮罩的发束可有很低的表面光泽，毛干外层仍保留较宽的反射。
        // 平滑法线限定受光面，避免相邻三角形的 UV 导数不连续投出矩形亮片。
        if (strandRelief.w > 0 || sampling.z > 0)
        {
            float roughCoat = 1 - smoothstep(.0,.32,hairSpecular.w);
            float3 nh = normalize(normal + .35 * n);
            float facingLight = saturate(dot(nh,h));
            float sheenLight = pow(facingLight, 4) * (.89 + .11 * peak);
            float coat = ring * curve * roughCoat * (1 - smoothstep(.036,.19,value));
            float cavity = saturate(1 - f.drape);
            float irradiance = (.66 + .34 * visibility) * (.68 + .32 * cavity);
            float under = smoothstep(-.13,.63,-normal.z);
            float3 tint = lerp(color, sqrt(saturate(albedo)), .39);
            c += (.001 + .018 * tint) * coat * irradiance * sheenLight * lerp(.19,1,under) * settings.x;
        }
        if (strandRelief.w > 0)
        {
            float lightFacing = saturate(dot(normal, h));
            float3 shift = lerp(float3(.85,.89,1.12), hairSpecular.rgb, .61);
            float lobe = FiberBand(dot(axis,h) + spread * .58, 107);
            float reflectance = (.14 + .86 * visibility) * (.27 + .73 * lightFacing);
            // 纵向散射主要来自浅色毛干，深色染料保留沿法线变化的掠射边缘。
            float3 broad = min(saturate(albedo), c * 1.28) * (.12 + .27 * lightFacing);
            broad *= (.73 - .49 * f.drape) * lerp(.08, .87, smoothstep(.36,.76,value));
            broad *= lerp(.27, 1, smoothstep(.01,.5,hairSpecular.w));
            float3 curveLight = shift * (.003 + .063 * value) * (ring * lobe + .53 * sheen);
            float shade = .45 - f.drape;
            float variation = (.44 * shade + .29 * spread) * (.42 + saturate(hairSpecular.w));
            c = max(0, c * exp2(variation) + (broad + curveLight) * reflectance * settings.x);
        }
    }
    if (settings.y == 0 && settings.w == 22)
    {
        // 彩膜的反射色取决于入射角与膜厚。只衰减染色，白色灯带仍沿棱边移动。
        float3 ray = reflect(-v,n);
        float facing = saturate(abs(dot(n,v)));
        float fringe = pow(1 - facing,1.6);
        float phase = fabricTint.y + .48 * (1-facing) + .10 * dot(n,l);
        float3 film = .5 + .5*cos(6.28319 * (phase + float3(.06,.41,.72)));
        float3 chroma = lerp(1,film,saturate(fabricTint.w)) * fabricTint.x;
        float3 reflection = StudioRadiance(ray,.031);
        float3 spectral = pow(max(.0001,reflection),.97 + .79*fabricTint.z);
        float3 hue = albedo / max(.001, max(albedo.r, max(albedo.g, albedo.b)));
        float3 rim = spectral * (.075 + .29 * fringe + .078 * gloss);
        float3 baseTint = lerp(float3(.67,.72,1),float3(.93,.61,1),hue.r);
        float3 shine = saturate(rim * (.66 + .45 * chroma)) * baseTint;
        float3 lacquer = albedo * (.09 + .32 * diffuseLight) + shine;
        c = (.16*c + lacquer) * settings.x;
    }
    if (settings.y == 0 && settings.w == 45)
    {
        // 抛光的薄片在掠射角更亮。法线图描述片内刻纹，掠射光来自真实棱边。
        float3 flat = cross(ddy(f.world), ddx(f.world));
        flat *= rsqrt(max(1.e-16,dot(flat,flat)));
        flat *= dot(flat,v) < 0 ? -1 : 1;
        float3 facet = normalize(.76 * n + .24 * flat);
        float3 ray = reflect(-v,facet);
        float facing = abs(dot(v,facet));
        float rim = pow(1-saturate(facing),3);
        float3 specular = StudioRadiance(ray,(1-gloss)*.29);
        float ridge = pow(saturate(dot(facet,h)),lerp(18,124,gloss));
        float shine = lerp(.33,1.71,rim) + 1.23*ridge;
        float3 foil = lerp(.058.xxx,albedo,metal);
        float3 air = albedo * (.015 + .095*diffuseLight*(1-metal));
        float3 returned = (.53 + .47 * visibility) * (specular * shine + 1.05 * ridge);
        float3 inside = normalize(-l - weave.x * facet);
        float scatter = pow(saturate(dot(v,inside)), max(.1,weave.y));
        float direct = scatter * weave.w * lerp(1,visibility,fabricTint.y);
        float glow = .064 * weave.z + .057 * fabricTint.z;
        float behind = saturate(dot(ray, normalize(v + .46*l)));
        float edge = pow(behind,26) * (1.32 + .89*gloss);
        float3 reflected = (returned + edge) * float3(1,.94,1.02);
        float3 tintLight = lerp(float3(.93,.96,1.04),float3(.62,.94,1.22),saturate(fabricTint.z*.24));
        float3 thin = air + foil * reflected + rim * .061;
        thin += glow * (direct + fabricTint.x) * tintLight * albedo;
        c = thin * settings.x;
        if (settings.z < 0)
        {
            float path = 1 / max(.38, facing);
            float reflective = max(returned.r,max(returned.g,returned.b));
            float coverage = .67 + 1.16 * smoothstep(.18,.93,reflective + edge);
            alpha = 1 - pow(1 - saturate(alpha),path * coverage);
        }
    }
    if (settings.y == 0 && settings.w == 44)
    {
        // 无金属贴图的镀层由各染色区定义材质。用法线反射灯带，金属反射保留底色。
        float3 ray = reflect(-v,n);
        float3 key = normalize(lerp(l,v,.31));
        float specular = pow(saturate(dot(ray,key)),lerp(7,68,gloss));
        float strip = exp2(-53 * (ray.y-.32) * (ray.y-.32));
        float face = saturate(dot(n,v));
        float reflection = (.085 + .15 * face + .42 * strip + .94 * specular) * (.47 + .53 * visibility);
        float3 baseMetal = lerp(.047.xxx,albedo,metal);
        float3 radiant = baseMetal * reflection * float3(1.20,1,.84) * settings.x;
        c = lerp(c, radiant + .066 * specular, .81 * metal);
    }
    if (emissiveColor.w > 0)
    {
        float3 mask = flowImage.Sample(texSampler, f.uv * emissiveUV.xy + emissiveUV.zw).rgb;
        c += FromDisplay(mask) * emissiveColor.rgb * emissiveColor.w;
    }
    return float4(c, alpha);
}
