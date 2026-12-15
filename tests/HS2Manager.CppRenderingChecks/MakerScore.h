#pragma once
#include "PaintDocument.h"
#include <array>
#include <cmath>
#include <d3d11.h>
#include <span>

namespace hs2::trial
{
    // CPU evaluator for screening, not the release gate. Both inputs are BGRA8 and use a separate
    // empty image. Integer sums make a seven-pixel rolling window exact, including low-contrast areas.
    struct Moments
    {
        int A{}, B{}, AA{}, BB{}, AB{};

        void Pixel(int a, int b, int sign)
        {
            A += sign * a;
            B += sign * b;
            AA += sign * a * a;
            BB += sign * b * b;
            AB += sign * a * b;
        }

        void Column(const Moments &m, int sign)
        {
            A += sign * m.A;
            B += sign * m.B;
            AA += sign * m.AA;
            BB += sign * m.BB;
            AB += sign * m.AB;
        }

        double Ssim() const
        {
            // RGB SSIM with data_range=255, K1=0.01, K2=0.03 and sample covariance (48 degrees of freedom).
            constexpr int n = 49;
            constexpr double c1 = 6.5025 * n * n, c2 = 58.5225 * n * (n - 1);
            return (2. * A * B + c1) * (2. * (n * AB - A * B) + c2) /
                   ((A * A + B * B + c1) * (n * (AA + BB) - A * A - B * B + c2));
        }
    };

    struct Contrast
    {
        double Reference{}, Preview{};

        explicit Contrast(const std::array<Moments, 3> &kernel)
        {
            // RMS of the per-channel sample deviations, in the original 0..255 units. Pool the
            // variances before taking the square root so isoluminant colour detail is retained.
            for (const auto &m : kernel)
            {
                Reference += 49 * m.AA - m.A * m.A;
                Preview += 49 * m.BB - m.B * m.B;
            }
            Reference = std::sqrt(Reference / (3 * 49 * 48));
            Preview = std::sqrt(Preview / (3 * 49 * 48));
        }
    };

    struct Sum
    {
        double Ssim = 0;
        double ReferenceContrast{}, PreviewContrast{}, ContrastError{};
        uint64_t Error = 0, Count = 0;

        void Add(double score, unsigned error, Contrast detail)
        {
            Ssim += score;
            Error += error;
            ReferenceContrast += detail.Reference;
            PreviewContrast += detail.Preview;
            ContrastError += std::abs(detail.Reference - detail.Preview);
            ++Count;
        }

        Json Result() const
        {
            if (!Count)
                return nullptr;
            return {{"ssim", Ssim / Count}, {"mae", Error / (3. * Count)}, {"pixels", Count},
                    {"contrast", {{"reference", ReferenceContrast / Count}, {"preview", PreviewContrast / Count},
                                  {"mae", ContrastError / Count}}}};
        }
    };

    struct PixelRegion
    {
        int Width{}, Height{}, Left{}, Top{}, Right{}, Bottom{};

        D3D11_BOX Box() const
        {
            return {UINT(std::max(0, Left - 3)), UINT(std::max(0, Top - 3)), 0,
                    UINT(std::min(Width, Right + 3)), UINT(std::min(Height, Bottom + 3)), 1};
        }

        static PixelRegion Region(int width, int height, std::array<double, 4> uv = {0, 0, 1, 1})
        {
            for (auto v : uv)
                if (!(v >= 0 && v <= 1))
                    throw std::invalid_argument("Expected a normalized region");
            PixelRegion rect{width, height, int(width * uv[0]), int(height * uv[1]), int(width * uv[2]),
                           int(height * uv[3])};
            if (rect.Right - rect.Left < 7 || rect.Bottom - rect.Top < 7)
                throw std::invalid_argument("Empty trial region");
            return rect;
        }

        // Average fixed-size blocks only for screening. The final comparison always uses native resolution.
        Bytes Load(const fs::path &file, int scale) const
        {
            auto image = creation::PaintDocument::Import(file);
            if (image.Width != scale * Width || image.Height != scale * Height)
                throw std::invalid_argument("Trial image dimensions differ");
            auto &pixels = *image.Layers.at(0).Pixels;
            auto r = Box();
            int w = r.right - r.left, h = r.bottom - r.top;
            Bytes result(size_t(w) * h * 4);
            for (int y = 0; y < h; ++y)
            {
                auto *src = pixels.data() + (size_t(y + r.top) * image.Width + r.left) * scale * 4;
                auto *dst = result.data() + size_t(y) * w * 4;
                if (scale == 1)
                {
                    std::copy_n(src, size_t(w) * 4, dst);
                    continue;
                }
                for (int x = 0; x < w; ++x)
                    for (int c = 0; c < 3; ++c)
                    {
                        int value = 0;
                        for (int j = 0; j < scale; ++j)
                            for (int k = 0; k < scale; ++k)
                                value += src[(j * image.Width + x * scale + k) * 4 + c];
                        dst[x * 4 + c] = uint8_t((value + scale * scale / 2) / (scale * scale));
                    }
            }
            return result;
        }
    };

    inline int Difference(const uint8_t *a, const uint8_t *b)
    {
        return std::max({std::abs(int(a[0]) - b[0]), std::abs(int(a[1]) - b[1]), std::abs(int(a[2]) - b[2])});
    }

    struct Target
    {
        PixelRegion Rect;
        Bytes Reference, Visibility, Empty, Parts;

        Target(PixelRegion rect, Bytes reference, const Bytes &blank, Bytes empty, const Bytes &labels)
            : Rect(rect), Reference(std::move(reference)), Empty(std::move(empty))
        {
            auto r = rect.Box();
            size_t size = size_t(r.right - r.left) * (r.bottom - r.top);
            if (Reference.size() != size * 4 || blank.size() != size * 4 || Empty.size() != size * 4 ||
                labels.size() != size * 4)
                throw std::invalid_argument("Incomplete trial target");
            Visibility.resize(size);
            Parts.resize(size);
            for (size_t i = 0; i < size; ++i)
            {
                Visibility[i] = uint8_t(Difference(Reference.data() + 4 * i, blank.data() + 4 * i));
                int id = 0;
                for (int j = 0; j < 3; ++j)
                {
                    uint8_t b = labels[4 * i + j];
                    if (b >= 230)
                        id |= 1 << j;
                    else if (b > 112)
                    {
                        id = 8;
                        break;
                    }
                }
                Parts[i] = uint8_t(id);
            }
        }

        Json Score(std::span<const uint8_t> pixels, std::span<const uint8_t> blank = {}) const
        {
            if (blank.empty())
                blank = Empty;
            if (pixels.size() != Reference.size() || blank.size() != pixels.size())
                throw std::invalid_argument("Incorrect trial readback size");
            auto box = Rect.Box();
            int w = box.right - box.left, h = box.bottom - box.top;
            int left = Rect.Left - int(box.left), right = Rect.Right - int(box.left);
            int top = Rect.Top - int(box.top), bottom = Rect.Bottom - int(box.top);
            auto mirror = [](int x, int length) { return x < 0 ? -x - 1 : x >= length ? 2 * length - x - 1 : x; };
            std::vector<std::array<Moments, 3>> columns(w);
            auto update = [&](int y, int sign)
            {
                int start = 4 * w * mirror(y, h);
                for (int x = 0; x < w; ++x)
                    for (int c = 0; c < 3; ++c)
                    {
                        int pos = start + x * 4 + c;
                        columns[x][c].Pixel(Reference[pos], pixels[pos], sign);
                    }
            };
            for (int y = top - 3; y < top + 3; ++y)
                update(y, 1);
            Sum all, anchor, core;
            std::array<Sum, 9> parts{};
            int ref = 0, actual = 0, overlap = 0, solid = 0, unionSolid = 0;
            for (int y = top; y < bottom; ++y)
            {
                if (y > top)
                    update(y - 4, -1);
                update(y + 3, 1);
                std::array<Moments, 3> kernel{};
                auto slide = [&](int x, int sign)
                {
                    const auto &column = columns[mirror(x, w)];
                    for (int c = 0; c < 3; ++c)
                        kernel[c].Column(column[c], sign);
                };
                for (int x = left - 3; x < left + 3; ++x)
                    slide(x, 1);
                for (int x = left; x < right; ++x)
                {
                    if (x > left)
                        slide(x - 4, -1);
                    slide(x + 3, 1);
                    int i = y * w + x;
                    auto *a = Reference.data() + 4 * i, *b = pixels.data() + 4 * i;
                    int g = Visibility[i], p = Difference(b, blank.data() + 4 * i);
                    if (g <= 4 && p <= 4)
                        continue;
                    ref += g > 4;
                    actual += p > 4;
                    overlap += g > 4 && p > 4;
                    solid += g > 35 && p > 35;
                    unionSolid += g > 35 || p > 35;
                    double s = (kernel[0].Ssim() + kernel[1].Ssim() + kernel[2].Ssim()) / 3;
                    unsigned e = std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]);
                    const Contrast detail(kernel);
                    all.Add(s, e, detail);
                    if (g > 4)
                        anchor.Add(s, e, detail);
                    if (g > 35)
                        core.Add(s, e, detail);
                    parts[Parts[i]].Add(s, e, detail);
                }
            }
            if (ref < 100 || actual < 100)
                throw std::runtime_error("Empty trial region or missing foreground");
            auto out = all.Result();
            out["iou"] = double(overlap) / all.Count;
            out["solidIou"] = double(solid) / std::max(1, unionSolid);
            out["anchor"] = anchor.Result();
            out["core"] = core.Result();
            constexpr const char *names[]{"background", "head", "eyes", "body", "hair", "clothes",
                                          "accessory", "makeup", "mixed"};
            for (size_t i = 0; i < parts.size(); ++i)
                if (parts[i].Count)
                    out["parts"][names[i]] = parts[i].Result();
            return out;
        }
    };
}
