#include "StandaloneAssets.h"
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace hs2::creation::standalone
{
    namespace
    {
        namespace gd = Gdiplus;
        constexpr int Size = 1024;
        constexpr double Pi = std::numbers::pi;

        void Check(gd::Status status)
        {
            if (status != gd::Ok)
                throw std::runtime_error("离线贴图处理失败：" + std::to_string(status));
        }

        struct Imaging
        {
            ULONG_PTR Token = 0;

            Imaging()
            {
                gd::GdiplusStartupInput input;
                Check(gd::GdiplusStartup(&Token, &input, nullptr));
            }

            ~Imaging()
            {
                gd::GdiplusShutdown(Token);
            }
        };

        // 只使用内存位图，绝不获取桌面或窗口的设备上下文。HSM2 按 RGBA 存储。
        Bytes Resize(gd::Bitmap &source, int size, bool gray = false)
        {
            Check(source.GetLastStatus());
            gd::Bitmap target(size, size, PixelFormat32bppARGB);
            {
                gd::Graphics paint(&target);
                Check(paint.SetCompositingMode(gd::CompositingModeSourceCopy));
                Check(paint.SetInterpolationMode(gd::InterpolationModeHighQualityBicubic));
                Check(paint.SetPixelOffsetMode(gd::PixelOffsetModeHalf));
                gd::ImageAttributes edges;
                Check(edges.SetWrapMode(gd::WrapModeTileFlipXY));
                Check(paint.DrawImage(&source, gd::Rect(0, 0, size, size), 0, 0, INT(source.GetWidth()),
                                      INT(source.GetHeight()), gd::UnitPixel, &edges));
            }
            Bytes pixels(size_t(size) * size * (gray ? 1 : 4));
            gd::BitmapData data;
            gd::Rect bounds(0, 0, size, size);
            Check(target.LockBits(&bounds, gd::ImageLockModeRead, PixelFormat32bppARGB, &data));
            for (int y = 0; y < size; ++y)
            {
                auto row = static_cast<uint8_t *>(data.Scan0) + y * data.Stride;
                for (int x = 0; x < size; ++x)
                {
                    size_t i = y * size + x;
                    if (gray)
                        pixels[i] = row[4 * x];
                    else
                    {
                        pixels[4 * i] = row[4 * x + 2];
                        pixels[4 * i + 1] = row[4 * x + 1];
                        pixels[4 * i + 2] = row[4 * x];
                        pixels[4 * i + 3] = row[4 * x + 3];
                    }
                }
            }
            Check(target.UnlockBits(&data));
            return pixels;
        }

        Bytes Load(const ZipArchive &archive, const std::string &path, int size)
        {
            auto bytes = archive.Read(path, 64 * 1024 * 1024);
            Microsoft::WRL::ComPtr<IStream> stream;
            stream.Attach(SHCreateMemStream(bytes.data(), UINT(bytes.size())));
            if (!stream)
                throw std::runtime_error("贴图读取失败：" + path);
            gd::Bitmap source(stream.Get());
            return Resize(source, size);
        }

        // 分两次一维高斯滤波，柔化照片烘入的高光和阴影，同时保留原始细节。
        void Soften(Bytes &image)
        {
            constexpr int radius = 5;
            double kernel[2 * radius + 1]{}, sum = 0;
            for (int i = -radius; i <= radius; ++i)
                sum += kernel[i + radius] = std::exp(-i * i / (2 * 1.35 * 1.35));
            Bytes blurred(image.size());
            for (int pass = 0; pass < 2; ++pass)
                for (int y = 0; y < Size; ++y)
                    for (int x = 0; x < Size; ++x)
                        for (int channel = 0; channel < 4; ++channel)
                        {
                            auto i = 4 * (y * Size + x) + channel;
                            double value = 0;
                            for (int j = -radius; j <= radius; ++j)
                            {
                                auto px = std::clamp(x + j, 0, Size - 1);
                                auto py = std::clamp(y + j, 0, Size - 1);
                                value += kernel[j + radius] * (pass ? blurred[4 * (py * Size + x) + channel]
                                                                    : image[4 * (y * Size + px) + channel]);
                            }
                            if (pass)
                                image[i] = uint8_t(std::lround(.48 * image[i] + .52 * value / sum));
                            else
                                blurred[i] = uint8_t(std::lround(value / sum));
                        }
        }

        double Distance(Point p, bool upper)
        {
            auto x = std::abs(p.X);
            if (!upper)
            {
                auto seam = std::min(x, 1.57);
                auto front = std::clamp((p.Z + .58) / 1.07, 0., 1.);
                return std::min({p.Y + .58 - (.53 + .15 * front) * seam, .51 + .2 * seam - p.Y, 2.3 - x});
            }
            auto front = std::clamp((p.Z + .25) / .95, 0., 1.);
            auto cup = 4.15 - .26 * std::max(0., 1 - x * 1.7) - .57 * std::exp(-std::pow(x / .24, 2));
            auto top = 3.81 + (cup - 3.81) * front;
            auto hem = 3.08 - front * .10 * std::exp(-std::pow((x - .76) / .57, 2));
            return std::min({p.Y - hem, top - p.Y, 1.83 - x});
        }

        Bytes Lining(const Mesh &mesh, bool upper)
        {
            gd::Bitmap mask(2 * Size, 2 * Size, PixelFormat32bppARGB);
            {
                gd::Graphics draw(&mask);
                Check(draw.Clear(gd::Color(0, 0, 0)));
                gd::SolidBrush fill(gd::Color(255, 255, 255));
                gd::Pen edge(gd::Color(255, 255, 255), 3.f);
                Check(edge.SetLineJoin(gd::LineJoinRound));
                // 在表面距离变号处裁切并插值 UV。加宽边缘避免不同 UV 岛间出现漏色。
                for (auto &[name, faces] : mesh.Groups)
                    if (name == "body")
                        for (auto &face : faces)
                        {
                            gd::Point polygon[4];
                            int n = 0;
                            auto add = [&](double u, double v)
                            {
                                polygon[n++] = {int(std::round(u * (2 * Size - 1))),
                                                int(std::round((1 - v) * (2 * Size - 1)))};
                            };
                            auto prev = face.back();
                            double before = Distance(mesh.Points.at(prev.Point), upper);
                            for (auto current : face)
                            {
                                auto [u, v] = mesh.Uvs.at(current.Uv);
                                double side = Distance(mesh.Points.at(current.Point), upper);
                                if ((side < 0) != (before < 0))
                                {
                                    auto [a, b] = mesh.Uvs.at(prev.Uv);
                                    auto t = side / (side - before);
                                    add(u + t * (a - u), v + t * (b - v));
                                }
                                if (side >= 0)
                                    add(u, v);
                                prev = current;
                                before = side;
                            }
                            if (n >= 3)
                            {
                                Check(draw.FillPolygon(&fill, polygon, n));
                                Check(draw.DrawPolygon(&edge, polygon, n));
                            }
                        }
            }
            return Resize(mask, Size, true);
        }

        // 立领裙的卷草图案使用单通道，配色由人物卡决定。
        class Brocade
        {
            gd::Graphics draw;
            using Line = std::vector<gd::PointF>;

            static gd::Color Gray(int value)
            {
                return gd::Color(BYTE(value), BYTE(value), BYTE(value));
            }

            void Stroke(const Line &points, int value, int width)
            {
                // 画布已经按两倍分辨率缩放，画笔宽度也随变换一起放大。
                gd::Pen pen(Gray(value), float(width));
                Check(pen.SetLineJoin(gd::LineJoinRound));
                Check(draw.DrawLines(&pen, points.data(), int(points.size())));
            }

            void Petal(double x, double y, double angle, double length, double width)
            {
                Line outline;
                auto point = [&](double u, double v)
                {
                    return gd::PointF(float(x + u * std::cos(angle) - v * std::sin(angle)),
                                      float(y + u * std::sin(angle) + v * std::cos(angle)));
                };
                for (int i = 0; i <= 32; ++i)
                {
                    double t = 2 * Pi * i / 32;
                    outline.push_back(
                        point((1 - std::cos(t)) * length * .5, std::sin(t) * width * (.70 + .30 * std::cos(t))));
                }
                gd::SolidBrush brush(Gray(145));
                Check(draw.FillPolygon(&brush, outline.data(), int(outline.size())));
                Stroke(outline, 250, 2);
                Stroke({point(0, 0), point(length * .74, 0)}, 65, 1);
            }

            void Flower(double x, double y, double scale)
            {
                for (int k = 0; k < 8; ++k)
                    Petal(x, y, k * Pi / 4 + .38, 32 * scale, 9 * scale);
                for (int k = 0; k < 5; ++k)
                    Petal(x, y, k * 2 * Pi / 5, 15 * scale, 6 * scale);
                gd::SolidBrush fill(Gray(255));
                gd::Pen pen(Gray(65), 1.f);
                Check(draw.FillEllipse(&fill, float(x - 3.5), float(y - 3.5), 7.f, 7.f));
                Check(draw.DrawEllipse(&pen, float(x - 3.5), float(y - 3.5), 7.f, 7.f));
            }

            void Scroll(double x, double y, int sign, double r)
            {
                Line points;
                for (int j = 0; j <= 72; ++j)
                {
                    double a = j * 2 * Pi * 1.48 / 72, radius = r * (1 - .92 * j / 72);
                    points.emplace_back(float(x + sign * (r - radius * std::cos(a))), float(y + radius * std::sin(a)));
                }
                Stroke(points, 100, 6);
                Stroke(points, 242, 3);
                for (int j : {7, 14, 20, 37})
                {
                    auto p = points[j], q = points[j + 1];
                    Petal(p.X, p.Y, std::atan2(q.Y - p.Y, q.X - p.X) + sign * .85, r * .64, r * .19);
                }
            }

        public:
            explicit Brocade(gd::Bitmap &bitmap) : draw(&bitmap)
            {
                Check(draw.Clear(gd::Color(0, 0, 0)));
                Check(draw.ScaleTransform(2.f, 2.f));
                Check(draw.SetSmoothingMode(gd::SmoothingModeAntiAlias));
                for (auto [origin, amp, phase] : {Point{512, 101, .3}, Point{117, 44, 1.2}, Point{890, 53, .1}})
                {
                    Line path;
                    for (int y = 24; y < 1020; ++y)
                        path.emplace_back(float(origin + amp * std::sin(y * .0106 + phase)), float(y));
                    Stroke(path, 83, 6);
                    Stroke(path, 233, 2);
                    for (int y = 90, k = 0; y < 968; y += 67, ++k)
                    {
                        auto x = path[y - 24].X;
                        Scroll(x, y, k % 2 ? 1 : -1, 24 + 7 * (k % 3));
                        if (k % 3 == 1)
                            Flower(x, y, .84 + (k % 2) * .4);
                    }
                }
                for (int sign : {-1, 1})
                {
                    Line neck;
                    for (int y = 0; y < 203; ++y)
                        neck.emplace_back(float(512 + sign * 130 * std::pow(y / 203., 1.7)), float(33 + y));
                    Stroke(neck, 61, 7);
                    Stroke(neck, 216, 3);
                    for (int y = 55, i = 0; y < 221; y += 47, ++i)
                    {
                        auto x = neck[y - 33].X;
                        Scroll(x, y, sign, 15 + 3 * (i % 2));
                        if (i == 2)
                            Flower(x, y + 7, .66);
                    }
                    for (auto [x, y, r] : {Point{49, 365, 32}, Point{39, 408, 17}, Point{104, 716, 32},
                                           Point{53, 805, 31}, Point{42, 875, 26}})
                        Scroll(512 + sign * x, y, -sign, r);
                    for (int i = 0; i < 6; ++i)
                    {
                        int x = 512 + sign * (12 + 41 * i);
                        Scroll(x, i % 2 ? 933 : 953, sign, 18);
                        if (i % 2)
                            Flower(x, 958, .64);
                    }
                    for (auto [x, y, scale] :
                         {Point{76, 375, .58}, Point{88, 751, .93}, Point{115, 840, 1.28}, Point{51, 913, .86}})
                        Flower(512 + sign * x, y, scale);
                }
                for (float y : {7.f, 17.f, 59.f, 1005.f, 1015.f})
                    Stroke({{0, y}, {1024, y}}, 240, y == 7 || y == 1015 ? 3 : y == 59 ? 2 : 1);
            }
        };
    }

    Json CompileTextures(const ZipArchive &system, const Mesh &base, const std::map<std::string, std::string> &images)
    {
        Imaging imaging;
        Json textures;
        for (auto &[name, path] : images)
            textures[name] = Json::binary(Load(system, path, 512));
        auto upper = Lining(base, true), lower = Lining(base, false);
        Bytes mask(2 * upper.size());
        for (size_t i = 0; i < upper.size(); ++i)
        {
            mask[2 * i] = upper[i];
            mask[2 * i + 1] = lower[i];
        }
        textures["lining"] = Json::binary(std::move(mask));
        for (std::string sex : {"female", "male"})
        {
            auto image =
                Load(system, "skins/young_asian_" + sex + "/young_lightskinned_" + sex + "_diffuse3.png", Size);
            Soften(image);
            auto paint = [&](const Bytes &coverage, std::array<int, 4> color)
            {
                for (size_t i = 0; i < coverage.size(); ++i)
                    for (size_t k = 0; k < 4; ++k)
                    {
                        auto &v = image[4 * i + k];
                        v = uint8_t(((255 - coverage[i]) * v + coverage[i] * color[k] + 127) / 255);
                    }
            };
            paint(upper, {46, 51, 62, 255});
            paint(lower, {40, 44, 53, 255});
            textures[sex] = Json::binary(std::move(image));
        }
        gd::Bitmap fabric(2 * Size, 2 * Size, PixelFormat32bppARGB);
        Brocade{fabric};
        textures["brocade"] = Json::binary(Resize(fabric, Size, true));
        return textures;
    }
}
