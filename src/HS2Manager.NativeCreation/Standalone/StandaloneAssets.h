#pragma once
#include "Common/Core.h"
#include "Archive/ZipArchive.h"
#include <array>
#include <map>

namespace hs2::creation::standalone
{
    // OBJ 的点号同时被形变和服装绑定引用。到 HSM2 序列化时才按 UV 接缝展开面角。
    struct Point
    {
        double X, Y, Z;
    };

    struct TexCoord
    {
        double U, V;
    };

    struct Index
    {
        unsigned Point, Uv;
        auto operator<=>(const Index &) const = default;
    };

    using Triangle = std::array<Index, 3>;

    struct Mesh
    {
        std::vector<Point> Points;
        std::vector<TexCoord> Uvs;
        std::vector<std::pair<std::string, std::vector<Triangle>>> Groups;
    };

    Mesh ReadObj(std::string text);
    void InsetMouth(Mesh &mesh, const std::vector<Triangle> &faces);
    Json Surface(const Mesh &mesh, const std::vector<Triangle> &faces);
    Json SkinWeights(const nlohmann::ordered_json &rig, size_t count);
    Json CompileGeometry(const ZipArchive &source, const ZipArchive &system, const Json &recipe, Mesh &base,
                         std::map<std::string, std::string> &images);
    Json CompileTextures(const ZipArchive &system, const Mesh &base, const std::map<std::string, std::string> &images);
    Bytes DefaultCard(int sex, Bytes portrait);
}
