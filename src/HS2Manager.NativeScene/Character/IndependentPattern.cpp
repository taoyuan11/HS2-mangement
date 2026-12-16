#include "Character/IndependentPattern.h"
#include "Character/IndependentTexture.h"
#include "Common/Core.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace hs2::independent
{
    namespace
    {
        constexpr float Pi = std::numbers::pi_v<float>;

        float Unit(float v, float fallback = .5f)
        {
            return std::isfinite(v) ? std::clamp(v, 0.f, 1.f) : fallback;
        }

        float Stripe(float t, float radius = .125f)
        {
            return std::abs(t - std::round(t)) < radius ? 1.f : 0.f;
        }

        float Flower(float x, float y)
        {
            float r = std::hypot(x, y);
            float petal = .5f + .5f * std::cos(5 * std::atan2(y,x) + r);
            float width = .21f + .21f * std::sqrt(petal);
            if (r > width)
                return 0;
            if (r < .065f)
                return .35f;
            return Unit(.57f + .42f * r / width - .19f * Stripe(petal * 4, .066f));
        }

        float Leaf(float x, float y)
        {
            float along = .74f * x + .67f * y, side = std::abs(.74f * y - .67f * x);
            float radius = .25f * std::max(0.f, 1 - (along * along) / .169f);
            if (side >= radius)
                return 0;
            if (side < .011f)
                return .18f;
            float vein = Stripe(8 * (along - side * .7f), .082f);
            return Unit(.84f - .45f * vein + .11f * std::sin(44 * side));
        }

        // 以常用图案的语义生成独立遮罩。没有图案说明的编号不猜测材质。
        float Ink(int id, float x, float y)
        {
            auto checker = [](float a, float b) { return (a < 0) != (b < 0) ? 1.f : 0.f; };
            switch (id)
            {
            case 1: return Stripe(x, .25f);
            case 2: return Stripe(y, .25f);
            case 3: return std::max(.62f * Stripe(x, .14f) + .38f * Stripe(y, .14f),
                                    .91f * std::max(Stripe(x + .22f, .025f), Stripe(y + .22f, .025f)));
            case 4: return x*x + y*y < .055f ? 1.f : 0.f;
            case 6: return std::abs(x) + std::abs(y) < .5f ? 1.f : 0.f;
            case 7:
            case 25: return std::hypot(x,y) < .31f + .11f * std::cos(5 * std::atan2(x, y)) ? 1.f : 0.f;
            case 8:
            {
                float a = x * 2.78f, b = y * 2.81f + .07f;
                float c = a*a + b*b - 1;
                return c*c*c - a*a*b*b*b < 0 ? 1.f : 0.f;
            }
            case 9: return std::max(Stripe(x), Stripe(y));
            case 11: return std::max(Stripe(x + y, .05f), Stripe(x - y, .05f));
            case 13: return Stripe(4*x + .31f * std::sin(2*Pi*y) + .11f*std::sin(4*Pi*(y+x)), .24f);
            case 14:
            {
                float a = std::sin(6*Pi*x + std::cos(4*Pi*y)) + .62f*std::sin(10*Pi*(x+y)) +
                          .72f*std::sin(6*Pi*y + .4f*std::sin(18*Pi*x));
                return a < -.7f ? .03f : a < .05f ? .37f : a < .73f ? .72f : 1.f;
            }
            case 15: return std::max(Stripe(2*y, .05f), Stripe(x + (y < 0 ? .5f : 0), .031f));
            case 17: return checker(x,y);
            case 19:
            {
                float d = std::hypot(x, y + .5f);
                if (d > .5f)
                    d = std::hypot(std::abs(x) - .5f, y);
                if (d > .5f)
                    d = std::hypot(x,y - .5f);
                return Stripe(10*d, .14f);
            }
            case 27: return .5f + .5f * std::cos(2*Pi*y);
            case 28:
            case 41: return Flower(x,y);
            case 29: return Stripe(x,.049f);
            case 30: return Stripe(y,.049f);
            case 32: return std::max(std::abs(x) + std::abs(y) < .42f ? .68f : 0.f,
                                    std::max(Stripe(x-y,.023f), Stripe(x+y,.023f)));
            case 34: return .5f * (Stripe(x,.25f) + Stripe(y,.25f));
            case 35: return std::max(Stripe(x,.18f), Stripe(x+.31f,.033f));
            case 36: return std::max(Stripe(y,.18f), Stripe(y+.31f,.033f));
            case 37: return std::abs(std::hypot(x,y) - .31f) < .045f ? 1.f : 0.f;
            case 40: return Leaf(x,y);
            case 43: return Stripe(3*x,.083f);
            default: return -1.f;
            }
        }
    }

    std::optional<GpuTextureData> IndependentPattern(int id)
    {
        if (Ink(id,.1f,.1f) < 0)
            return {};
        GpuTextureData texture;
        texture.Name = "fabric_pattern_" + std::to_string(id);
        constexpr int size = 192;
        texture.Width = texture.Height = size;
        texture.Format = 4;
        texture.Bytes.resize(size * size * 4);
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x)
            {
                auto p = texture.Bytes.data() + (y * size + x) * 4;
                float ink = 0;
                for (float i : {.25f, .75f})
                    for (float j : {.25f, .75f})
                        ink += Ink(id, (x+i)/size - .5f, (y+j)/size - .5f);
                p[0] = p[1] = p[2] = uint8_t(255.f * (1 - .25f * ink) + .5f);
                p[3] = 255;
            }
        return texture;
    }

    FabricPrint::FabricPrint(const FabricPatterns &patterns, const Parameter &colors, int width, int height,
                             std::stop_token token)
    {
        if (width <= 0 || height <= 0)
            return;
        auto scale = [](float v) { return std::isfinite(v) && std::abs(v) > .00001f && std::abs(v) <= 128 ? v : 1.f; };
        for (int i = 0; i < 3; ++i)
        {
            auto mask = patterns.Masks[i];
            if (!mask || !HasRgbaPixels(*mask))
                continue;
            auto &zone = regions_[i];
            auto &params = ItemAt(colors, i);
            auto &color = params.Get("patternColor");
            zone.Dye = Color(color);
            zone.Dye.w = color.Children.size() > 3 ? Unit(float(color.Children[3].Number), 1.f) : 1.f;
            if (zone.Dye.w <= 0)
                continue;
            auto &layout = params.Get("layout").Children;
            auto component = [&](size_t k){ return k < layout.size() ? Unit(float(layout[k].Number)) : .5f; };
            float sx = scale(patterns.Scale.x) * (20 - 19 * component(0));
            float sy = scale(patterns.Scale.y) * (20 - 19 * component(1));
            float angle = (2 * Unit(params.Float("rotation", .5f)) - 1) * Pi;
            float sn = std::sin(angle), cs = std::cos(angle);
            zone.Right = {sx * cs / width, -sy * sn / width};
            zone.Down = {sx * sn / height, sy * cs / height};
            zone.Origin = {2*component(2) - .5f - .5f * ((width-1)*zone.Right.x + (height-1)*zone.Down.x),
                           2*component(3) - .5f - .5f * ((width-1)*zone.Right.y + (height-1)*zone.Down.y)};
            zone.Width = mask->Width;
            zone.Height = mask->Height;
            zone.Coverage.resize(size_t(zone.Width) * zone.Height);
            for (size_t j = 0; j < zone.Coverage.size(); ++j)
            {
                if (!(j & 0xffff))
                    CheckCancelled(token);
                auto p = mask->Bytes.data() + 4*j;
                zone.Coverage[j] = uint8_t(((255 - p[0]) * p[3] + 127) / 255);
            }
            // 各向独立缩小预滤波。细线在高重复率下仍保持面积，转动衣物不会产生跳动的条带。
            float du = std::hypot(zone.Right.x, zone.Down.x), dv = std::hypot(zone.Right.y, zone.Down.y);
            for (;;)
            {
                CheckCancelled(token);
                int dx = zone.Width > 1 && du * zone.Width >= 1.72f ? 2 : 1;
                int dy = zone.Height > 1 && dv * zone.Height >= 1.72f ? 2 : 1;
                if (dx == 1 && dy == 1)
                    break;
                int w = (zone.Width + dx - 1) / dx, h = (zone.Height + dy - 1) / dy;
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                    {
                        int x0 = x*dx, x1 = std::min(x0 + dx - 1, zone.Width - 1);
                        int y0 = y*dy, y1 = std::min(y0 + dy - 1, zone.Height - 1);
                        auto &p = zone.Coverage;
                        p[y*w+x] = uint8_t((p[y0*zone.Width+x0] + p[y0*zone.Width+x1] +
                                             p[y1*zone.Width+x0] + p[y1*zone.Width+x1] + 2) / 4);
                    }
                zone.Width = w;
                zone.Height = h;
            }
            zone.Coverage.resize(size_t(zone.Width) * zone.Height);
        }
    }

    float FabricPrint::Region::Sample(int x, int y) const
    {
        float u = Origin.x + Right.x*x + Down.x*y;
        float v = Origin.y + Right.y*x + Down.y*y;
        float a = (u - std::floor(u)) * Width - .5f, b = (v - std::floor(v)) * Height - .5f;
        int x0 = int(std::floor(a)), y0 = int(std::floor(b));
        float tx = a - x0, ty = b - y0;
        if (x0 < 0) x0 += Width;
        if (y0 < 0) y0 += Height;
        int x1 = x0 + 1 == Width ? 0 : x0 + 1;
        int y1 = y0 + 1 == Height ? 0 : y0 + 1;
        float top = Coverage[y0*Width+x0] * (1-tx) + Coverage[y0*Width+x1] * tx;
        float bottom = Coverage[y1*Width+x0] * (1-tx) + Coverage[y1*Width+x1] * tx;
        return ((1-ty)*top + ty*bottom) * (Dye.w / 255.f);
    }

    uint8_t FabricPrint::Apply(int x, int y, const std::array<int, 3> &mask, int sum,
                               std::array<Vector4, 4> &tints) const
    {
        uint8_t bits = 0;
        for (int i = 0; i < 3; ++i)
        {
            auto &zone = regions_[i];
            if (zone.Coverage.empty() || (i == 0 ? sum >= 255 : !mask[i-1]))
                continue;
            float ink = zone.Sample(x,y);
            if (ink < .5f / 255.f)
                continue;
            auto &t = tints[i];
            t.x += ink * (zone.Dye.x - t.x);
            t.y += ink * (zone.Dye.y - t.y);
            t.z += ink * (zone.Dye.z - t.z);
            bits |= uint8_t(1 << i);
        }
        return bits;
    }
}
