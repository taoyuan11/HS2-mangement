#pragma once
#include "Character/IndependentRig.h"
#include <algorithm>
#include <numbers>

namespace hs2::independent
{
    struct Garment
    {
        std::vector<Vertex> Vertices;
        std::vector<unsigned> Triangles;

        template <class Sample> void Tube(int sides, int rings, Sample sample, bool closed = true)
        {
            using namespace sim;
            for (int i = 0; i <= rings; ++i)
            {
                unsigned start = unsigned(Vertices.size());
                for (int j = 0; j <= sides; ++j)
                {
                    auto &v = Vertices.emplace_back();
                    float u = float(j) / sides;
                    sample(v, 2 * std::numbers::pi_v<float> * (u - .5f), u, i);
                    if (!i || !j)
                        continue;
                    auto d = start + j, c = d - 1, b = d - sides - 1, a = b - 1;
                    Triangles.insert(Triangles.end(), {a, b, c, b, d, c});
                    auto n = Cross(Vertices[b].Position - Vertices[a].Position,
                                   Vertices[c].Position - Vertices[a].Position);
                    auto m = Cross(Vertices[d].Position - Vertices[b].Position,
                                   Vertices[c].Position - Vertices[b].Position);
                    Vertices[a].Normal += n;
                    Vertices[b].Normal += n + m;
                    Vertices[c].Normal += n + m;
                    Vertices[d].Normal += m;
                }
            }
            if (!closed)
                return;
            auto first = Vertices.size() - size_t(sides + 1) * (rings + 1);
            for (int i = 0; i <= rings; ++i)
            {
                auto row = first + i * (sides + 1);
                auto &a = Vertices[row], &b = Vertices[row + sides];
                a.Normal += b.Normal;
                b.Normal = a.Normal;
            }
        }

        template <class Pattern>
        void Publish(NativeSceneRenderer &renderer, const Rig &rig, const std::string &name, int width, int height,
                     Pattern pattern)
        {
            using namespace sim;
            for (auto &v : Vertices)
            {
                v.Normal = Unit(v.Normal, {0, 0, 1});
                auto t = Unit(Cross({0, 1, 0}, v.Normal), {1, 0, 0});
                v.Tangent = {t.x, t.y, t.z, 1};
            }
            auto mesh = renderer.Mesh = std::make_shared<GpuMeshData>();
            mesh->Name = name;
            mesh->IndexSize = 4;
            mesh->IndexBytes.resize(Triangles.size() * sizeof(unsigned));
            std::memcpy(mesh->IndexBytes.data(), Triangles.data(), mesh->IndexBytes.size());
            mesh->Submeshes = {{0, int(Triangles.size())}};
            rig.SetMesh(renderer, Vertices);
            mesh->Validate();
            auto image = std::make_shared<GpuTextureData>();
            image->Width = width;
            image->Height = height;
            image->Format = 4;
            image->Name = name;
            image->WrapV = 1;
            image->Bytes.resize(width * height * 4);
            for (int y = 0; y < height; ++y)
                for (int x = 0; x < width; ++x)
                {
                    auto color = pattern((x + .5f) / width, (y + .5f) / height);
                    auto p = image->Bytes.data() + 4 * (y * width + x);
                    auto channel = [](float v)
                    {
                        return uint8_t(std::clamp(v, 0.f, 1.f) * 255 + .5f);
                    };
                    p[0] = channel(color.x);
                    p[1] = channel(color.y);
                    p[2] = channel(color.z);
                    p[3] = 255;
                }
            renderer.Diffuse = image;
            auto mat = std::make_shared<GpuMaterialData>();
            mat->Name = name;
            mat->Colors["_Color"] = {1, 1, 1, 1};
            renderer.Materials.push_back(mat);
        }
    };
}
