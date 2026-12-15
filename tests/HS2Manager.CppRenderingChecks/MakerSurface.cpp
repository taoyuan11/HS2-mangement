// Optional offline fitting kernels. No renderer or game dependency.
// The patch objective is a proposal mechanism. Compare-Maker remains the acceptance test.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <emmintrin.h>

namespace
{
    float Sum(__m128 value)
    {
        const auto pair = _mm_add_ps(value, _mm_movehl_ps(value, value));
        return _mm_cvtss_f32(_mm_add_ss(pair, _mm_shuffle_ps(pair, pair, 1)));
    }

    void Weights(float x, float *b, float *d)
    {
        const float y = 1 - x;
        b[0] = y * y * y / 6;
        b[1] = 2.f / 3 - x * x + .5f * x * x * x;
        b[2] = 2.f / 3 - y * y + .5f * y * y * y;
        b[3] = x * x * x / 6;
        d[0] = -.5f * y * y;
        d[1] = -2 * x + 1.5f * x * x;
        d[2] = 2 * y - 1.5f * y * y;
        d[3] = .5f * x * x;
    }
}

extern "C" __declspec(dllexport) int ComparePatches(const float *source, const float *target, int width, int height,
                                                  int count, const int *centers, int radius, uint8_t *result)
{
    if (!source || !target || !centers || !result || width <= 0 || height <= 0 || width > 16384 || height > 16384 ||
        radius < 2 || radius > 64 || count < 1 || count > 1000000)
        return 0;
    const int side = 2 * radius + 1;
    for (int m = 0; m < count; ++m)
    {
        const int x = centers[m * 2], y = centers[m * 2 + 1];
        if (x < radius + 3 || y < radius + 3 || x >= width - radius - 4 || y >= height - radius - 4)
            return 0;
        __m128 patch[16], sum{}, squares{};
        const int origin = (y - 3) * width + x - 3;
        for (int k = 0; k < 16; ++k)
        {
            const auto a = _mm_loadu_ps(source + origin + width * (k / 2) + 4 * (k % 2));
            patch[k] = a;
            sum = _mm_add_ps(sum, a);
            squares = _mm_add_ps(squares, _mm_mul_ps(a, a));
        }
        const float mean = Sum(sum) / 64;
        const float variance = std::max(0.f, Sum(squares) / 64 - mean * mean);
        auto *dst = result + size_t(m) * side * side;
        for (int j = -radius; j <= radius; ++j)
        {
            const float *start = target + origin + j * width;
            for (int i = -radius; i <= radius; ++i)
            {
                __m128 b{}, bb{}, ab{};
                for (int k = 0; k < 16; ++k)
                {
                    const auto q = _mm_loadu_ps(start + i + width * (k / 2) + 4 * (k % 2));
                    b = _mm_add_ps(b, q);
                    bb = _mm_add_ps(bb, _mm_mul_ps(q, q));
                    ab = _mm_add_ps(ab, _mm_mul_ps(patch[k], q));
                }
                const float mu = Sum(b) / 64, vb = std::max(0.f, Sum(bb) / 64 - mu * mu);
                const float cov = Sum(ab) / 64 - mean * mu;
                const float dv = mu - mean;
                // A texture match is more informative than equal luminance on a flat region.
                const float shape = (2 * cov + 40) / (variance + vb + 40);
                const float ncc = (cov + 9) / std::sqrt((variance + 9) * (vb + 9));
                const float tone = 1 / (1 + dv * dv / (1800 + .35f * (mu * mu + mean * mean)));
                const float score = (.44f * shape + .56f * ncc) * (.75f + .25f * tone) + .38f * tone;
                *dst++ = uint8_t(std::clamp(103.5f + score * 109, 0.f, 255.f));
            }
        }
    }
    return 1;
}

// Evaluate the cubic B-spline and its analytic derivatives at a proposed reprojection.
// The same score volume is reused by every iteration of the optimizer.
extern "C" __declspec(dllexport) int EvaluatePatches(int count, int side, const uint8_t *map, const float *xy,
                                                   float *values, float *gradients)
{
    if (!map || !xy || !values || !gradients || side < 5 || side > 129 || side % 2 == 0 ||
        count < 1 || count > 1000000)
        return 0;
    const int radius = side / 2;
    for (int i = 0; i < count; ++i)
    {
        const float x = xy[2 * i], y = xy[2 * i + 1];
        if (!std::isfinite(x) || !std::isfinite(y))
            return 0;
        const float a = std::clamp(x, float(1 - radius), float(radius - 1) - .001f);
        const float b = std::clamp(y, float(1 - radius), float(radius - 1) - .001f);
        const int px = int(std::floor(a)), py = int(std::floor(b));
        float bx[4], by[4], dx[4], dy[4];
        Weights(a - px, bx, dx);
        Weights(b - py, by, dy);
        const auto *v = map + size_t(i) * side * side + (radius + py - 1) * side + radius + px - 1;
        float f = 0, gx = 0, gy = 0;
        for (int j = 0; j < 4; ++j)
        {
            const auto *r = v + j * side;
            const float q = bx[0] * r[0] + bx[1] * r[1] + bx[2] * r[2] + bx[3] * r[3];
            const float qx = dx[0] * r[0] + dx[1] * r[1] + dx[2] * r[2] + dx[3] * r[3];
            f += q * by[j];
            gx += qx * by[j];
            gy += q * dy[j];
        }
        values[i] = (f - 103) / 109;
        gradients[2 * i] = x == a ? gx / 109 : 0;
        gradients[2 * i + 1] = y == b ? gy / 109 : 0;
    }
    return 1;
}
