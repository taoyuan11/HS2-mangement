#include "StandaloneAssets.h"
#include "Character/IndependentFitting.h"
#include <algorithm>
#include <charconv>
#include <numeric>
#include <set>
#include <sstream>

namespace hs2::creation::standalone
{
    using namespace independent;

    namespace
    {
        void Require(bool ok, const std::string &message)
        {
            if (!ok)
                throw std::runtime_error(message);
        }

        std::string ReadText(const ZipArchive &zip, const std::string &path)
        {
            auto bytes = zip.Read(path, 32 * 1024 * 1024);
            return {bytes.begin(), bytes.end()};
        }

        // HSM2 固定使用 Windows 小端布局，与独立预览共用面角、蒙皮和绑定结构。
        static_assert(sizeof(Corner) == 12 && sizeof(Skin) == 20 && sizeof(Link) == 36 && sizeof(Vector3) == 12);

        template <class T> Json Packed(const std::vector<T> &rows)
        {
            static_assert(std::is_trivially_copyable_v<T>);
            Bytes bytes(rows.size() * sizeof(T));
            if (!bytes.empty())
                std::memcpy(bytes.data(), rows.data(), bytes.size());
            return Json::binary(std::move(bytes));
        }

        unsigned ParseIndex(std::string_view field, size_t size)
        {
            unsigned index = 0;
            auto end = field.data() + field.size();
            auto parsed = std::from_chars(field.data(), end, index);
            Require(parsed.ec == std::errc{} && parsed.ptr == end && index > 0 && index <= size, "OBJ 索引越界");
            return index - 1;
        }

        uint8_t Bone(std::string_view name)
        {
            auto side = name.ends_with(".L") ? Rig::LeftArm : Rig::RightArm;
            auto matches = [&](std::initializer_list<const char *> prefixes)
            {
                return std::any_of(prefixes.begin(), prefixes.end(),
                                   [&](auto prefix)
                                   {
                                       return name.starts_with(prefix);
                                   });
            };
            if (matches({"pelvis", "root", "spine04", "spine05"}))
                return 0;
            if (name == "spine03")
                return 1;
            if (matches({"spine", "breast", "clavicle", "shoulder"}))
                return 2;
            if (name.starts_with("neck"))
                return 3;
            if (name.starts_with("upperarm"))
                return uint8_t(side);
            if (name.starts_with("lowerarm"))
                return uint8_t(side + 1);
            if (matches({"wrist", "metacarpal", "finger"}))
                return uint8_t(side + 2);
            if (name.starts_with("upperleg"))
                return uint8_t(side + 3);
            if (name.starts_with("lowerleg"))
                return uint8_t(side + 4);
            if (matches({"foot", "toe"}))
                return uint8_t(side + 5);
            return Rig::Head;
        }

        Json Shapes(const ZipArchive &source, const Json &recipe, size_t count)
        {
            std::map<std::string, std::string> paths;
            for (auto &entry : source.Entries())
            {
                if (!entry.Name.ends_with(".target"))
                    continue;
                if (entry.Name.find("/expression/units/") != std::string::npos &&
                    entry.Name.find("/expression/units/asian/") == std::string::npos)
                    continue;
                paths[Utf8(Path(entry.Name).stem())] = entry.Name;
            }

            struct Delta
            {
                unsigned Id;
                Vector3 Offset;
            };

            static_assert(sizeof(Delta) == 16);
            Json result = Json::array();
            auto channel = [&](std::vector<std::string> names)
            {
                std::vector<Delta> deltas;
                for (const auto &name : names)
                {
                    Require(paths.contains(name), "缺少形变通道：" + name);
                    std::istringstream stream(ReadText(source, paths.at(name)));
                    for (std::string line; std::getline(stream, line);)
                    {
                        std::istringstream row(line);
                        row >> std::ws;
                        if (row.eof() || row.peek() == '#')
                            continue;
                        Delta d{};
                        double x, y, z;
                        Require((row >> d.Id >> x >> y >> z) && d.Id < count, "形变数据无效：" + name);
                        d.Offset = {float(x), float(y), float(z)};
                        deltas.push_back(d);
                    }
                }
                Require(!deltas.empty(), "形变通道为空");
                result.push_back(Packed(deltas));
            };
            channel({"asian-male-young"});
            channel({"asian-female-young"});
            Require(recipe.at("face").size() == 59 && recipe.at("body").size() == 33, "滑杆通道数不匹配");
            for (auto field : {"face", "body"})
                for (const auto &name : recipe.at(field).get<std::vector<std::string>>())
                    if (paths.contains(name))
                        channel({name});
                    else
                        channel({"l-" + name, "r-" + name});
            channel({"eye-left-closure", "eye-right-closure"});
            return result;
        }
    }

    Mesh ReadObj(std::string text)
    {
        Mesh mesh;
        std::istringstream input(std::move(text));
        std::string group;
        for (std::string line; std::getline(input, line);)
        {
            std::istringstream row(line);
            std::string kind;
            row >> kind;
            if (kind == "v")
            {
                Point p{};
                Require(bool(row >> p.X >> p.Y >> p.Z), "OBJ 顶点无效");
                mesh.Points.push_back(p);
            }
            else if (kind == "vt")
            {
                TexCoord uv{};
                Require(bool(row >> uv.U >> uv.V), "OBJ 纹理坐标无效");
                mesh.Uvs.push_back(uv);
            }
            else if (kind == "g")
                row >> group;
            else if (kind == "f")
            {
                auto found = std::find_if(mesh.Groups.begin(), mesh.Groups.end(),
                                          [&](const auto &g)
                                          {
                                              return g.first == group;
                                          });
                if (found == mesh.Groups.end())
                {
                    mesh.Groups.emplace_back().first = group;
                    found = std::prev(mesh.Groups.end());
                }
                std::vector<Index> polygon;
                for (std::string value; row >> value && !value.starts_with('#');)
                {
                    std::string_view item(value);
                    auto slash = item.find('/');
                    auto point = ParseIndex(item.substr(0, slash), mesh.Points.size());
                    auto uv = slash == item.npos ? std::string_view{} : item.substr(slash + 1);
                    uv = uv.substr(0, uv.find('/'));
                    polygon.push_back({point, uv.empty() ? 0 : ParseIndex(uv, mesh.Uvs.size())});
                }
                Require(polygon.size() >= 3, "OBJ 面缺少顶点");
                // 固定 CC0 资源的四边形对角线决定蒙皮和 UV 插值，保留既有的首点扇形顺序。
                for (size_t i = 2; i < polygon.size(); ++i)
                    found->second.push_back({polygon.front(), polygon[i - 1], polygon[i]});
            }
        }
        Require(!mesh.Groups.empty() && !mesh.Uvs.empty(), "OBJ 缺少面或纹理坐标");
        return mesh;
    }

    void InsetMouth(Mesh &mesh, const std::vector<Triangle> &faces)
    {
        // 只移动口腔内壁。与外表面共用位置的唇缘保持不动。
        std::vector<unsigned> region(mesh.Points.size());
        for (auto &face : faces)
            for (auto [id, t] : face)
            {
                auto uv = mesh.Uvs.at(t);
                region.at(id) |= uv.U > .75 && uv.V < .15 ? 1u : 2u;
            }
        for (size_t i = 0; i < region.size(); ++i)
            if (region[i] == 1)
            {
                auto &p = mesh.Points[i];
                double weight = std::clamp((p.Y - 6.63) / .15, 0., 1.) * std::clamp((p.Z - 1) / .3, 0., 1.);
                p.Z -= .10 * weight;
            }
    }

    Json Surface(const Mesh &mesh, const std::vector<Triangle> &faces)
    {
        Require(!faces.empty(), "部件没有可用三角形");
        std::map<Index, unsigned> ids;
        std::vector<Corner> corners;
        std::vector<unsigned> indices;
        for (auto &face : faces)
            for (auto index : face)
            {
                auto [it, added] = ids.try_emplace(index, unsigned(corners.size()));
                if (added)
                {
                    auto uv = mesh.Uvs.at(index.Uv);
                    corners.push_back({index.Point, {float(uv.U), float(1 - uv.V)}});
                }
                indices.push_back(it->second);
            }
        return {{"vertices", Packed(corners)}, {"indices", Packed(indices)}};
    }

    Json SkinWeights(const nlohmann::ordered_json &rig, size_t count)
    {
        Require(rig.at("license") == "CC0", "蒙皮资源许可不符");
        using Pair = std::pair<uint8_t, double>;
        std::vector<std::vector<Pair>> rows(count);
        for (auto &[name, weights] : rig.at("weights").items())
        {
            auto bone = Bone(name);
            for (auto &entry : weights)
            {
                auto &row = rows.at(entry.at(0).get<size_t>());
                auto it = std::find_if(row.begin(), row.end(),
                                       [&](auto &v)
                                       {
                                           return v.first == bone;
                                       });
                auto weight = entry.at(1).get<double>();
                Require(weight >= 0 && std::isfinite(weight), "蒙皮权重无效");
                if (it == row.end())
                    row.emplace_back(bone, weight);
                else
                    it->second += weight;
            }
        }
        // 先按骨骼合并，再稳定选出前四项。并列权重沿用文件顺序。
        std::vector<Skin> skins(count);
        for (size_t i = 0; i < count; ++i)
        {
            auto &row = rows[i];
            std::stable_sort(row.begin(), row.end(),
                             [](auto &a, auto &b)
                             {
                                 return a.second > b.second;
                             });
            row.resize(4);
            double total = 0;
            for (auto &pair : row)
                total += pair.second;
            for (size_t k = 0; k < 4; ++k)
            {
                skins[i].Bone[k] = row[k].first;
                skins[i].Weight[k] = total > 0 ? float(row[k].second / total) : 0.f;
            }
        }
        return Packed(skins);
    }

    namespace
    {
        // 解析归档内部的相对路径，不将包内路径解压到宿主文件系统。
        std::string Relative(const std::string &directory, const std::string &text, const std::string &key)
        {
            std::istringstream lines(text);
            for (std::string line; std::getline(lines, line);)
            {
                std::istringstream row(line);
                std::string tag, value;
                if (row >> tag >> value && tag == key)
                    return (Path(directory) / Path(value)).lexically_normal().generic_string();
            }
            throw std::runtime_error("素材缺少 " + key + "：" + directory);
        }

        struct Binding
        {
            std::vector<Link> Links;
            std::array<Json, 3> Scale;
            std::set<unsigned> Hidden;
        };

        Binding ReadBinding(const std::string &text, size_t count)
        {
            Require(text.find("CC0") != std::string::npos, "服装资源许可不符");
            std::istringstream input(text);
            Binding result;
            bool vertices = false;
            for (std::string line; std::getline(input, line);)
            {
                std::istringstream row(line);
                std::string key;
                if (!(row >> key) || key.starts_with('#'))
                    continue;
                if (key == "delete_verts")
                {
                    unsigned a, b;
                    while (input >> a)
                    {
                        b = a;
                        input >> std::ws;
                        if (input.peek() == '-')
                        {
                            input.get();
                            Require(bool(input >> b), "缺少遮挡范围终点");
                        }
                        Require(a <= b && b < count, "遮挡索引越界");
                        for (auto i = a; i <= b; ++i)
                            result.Hidden.insert(i);
                    }
                    Require(input.eof(), "遮挡范围格式无效");
                    break;
                }
                if (key == "verts")
                    vertices = true;
                else if (key == "x_scale" || key == "y_scale" || key == "z_scale")
                {
                    unsigned a, b;
                    double length;
                    Require((row >> a >> b >> length) && a < count && b < count && length > 0, "服装缩放基准无效");
                    result.Scale[key.front() - 'x'] = {a, b, float(length)};
                }
                // 部分 CC0 发型和鞋子把 material、vertexboneweights_file 写在顶点表尾部。
                else if (vertices && key.front() >= '0' && key.front() <= '9')
                {
                    Link link{};
                    std::istringstream values(line);
                    Require(bool(values >> link.Index[0]), "服装绑定索引无效");
                    values >> std::ws;
                    if (values.eof())
                        link.Weight[0] = 1;
                    else
                    {
                        Require(bool(values >> link.Index[1] >> link.Index[2] >> link.Weight[0] >> link.Weight[1] >>
                                     link.Weight[2] >> link.Offset.x >> link.Offset.y >> link.Offset.z),
                                "服装绑定行不完整");
                    }
                    for (auto index : link.Index)
                        Require(index < count, "服装绑定超出基础网格");
                    result.Links.push_back(link);
                }
            }
            for (auto &axis : result.Scale)
                Require(axis.is_array(), "缺少服装缩放基准");
            return result;
        }

        void AddPart(const ZipArchive &zip, const std::string &directory, const Mesh &base, Json &parts,
                     std::map<std::string, std::string> &images)
        {
            auto name = Utf8(Path(directory).filename());
            auto content = ReadText(zip, directory + "/" + name + ".mhclo");
            auto mesh = ReadObj(ReadText(zip, Relative(directory, content, "obj_file")));
            auto binding = ReadBinding(content, base.Points.size());
            Require(binding.Links.size() == mesh.Points.size(), "绑定数量与顶点数量不符：" + name);
            auto mat = Relative(directory, content, "material");
            images.emplace(name,
                           Relative(Path(mat).parent_path().generic_string(), ReadText(zip, mat), "diffuseTexture"));

            // 按连通分量拆开套装。触及上身的面片属于上装，腰带等小件归到下装。
            bool suit = name.find("suit") != std::string::npos;
            std::vector<unsigned> parent(mesh.Points.size());
            std::iota(parent.begin(), parent.end(), 0u);
            auto component = [&](unsigned i)
            {
                while (i != parent[i])
                {
                    parent[i] = parent[parent[i]];
                    i = parent[i];
                }
                return i;
            };
            std::set<unsigned> tops;
            if (suit)
            {
                for (auto &group : mesh.Groups)
                    for (auto &face : group.second)
                        for (auto v : face)
                            parent[component(v.Point)] = component(face[0].Point);
                for (unsigned i = 0; i < mesh.Points.size(); ++i)
                    if (mesh.Points[i].Y > 3)
                        tops.insert(component(i));
            }
            std::array<std::vector<Triangle>, 2> sections;
            for (auto &group : mesh.Groups)
                for (auto &face : group.second)
                    sections[suit && !tops.contains(component(face[0].Point))].push_back(face);
            for (int slot = 0; slot < (suit ? 2 : 1); ++slot)
            {
                auto &part = parts[suit ? name + "_" + std::to_string(slot) : name];
                part = Surface(mesh, sections[slot]);
                part["texture"] = name;
                part["links"] = Packed(binding.Links);
                part["scale"] = binding.Scale;
                part["hide"] = Json::array();
                for (auto index : binding.Hidden)
                    if (!suit || (base.Points.at(index).Y < .9) == slot)
                        part["hide"].push_back(index);
            }
        }
    }

    Json CompileGeometry(const ZipArchive &source, const ZipArchive &system, const Json &recipe, Mesh &base,
                         std::map<std::string, std::string> &images)
    {
        const std::string root = "makehuman-a8bc2d54ff0ac92e78ff71431b1023eda42bf482/makehuman/data/";
        base = ReadObj(ReadText(source, root + "3dobjs/base.obj"));
        Json joints = Json::object(), parts = Json::object();
        for (auto &[name, faces] : base.Groups)
        {
            if (name.starts_with("joint-"))
            {
                std::set<unsigned> indices;
                for (const auto &face : faces)
                    for (auto v : face)
                        indices.insert(v.Point);
                joints[name.substr(6)] = indices;
            }
            if (name == "body")
            {
                InsetMouth(base, faces);
                std::vector<Triangle> head, body;
                for (auto &face : faces)
                {
                    double y = 0;
                    for (auto v : face)
                        y += base.Points.at(v.Point).Y;
                    (y / 3 > 5.85 ? head : body).push_back(face);
                }
                parts["head"] = Surface(base, head);
                parts["body"] = Surface(base, body);
            }
        }
        Require(parts.contains("body") && joints.contains("ground"), "基础网格缺少身体或关节");
        for (auto &directory : recipe.at("parts"))
            AddPart(system, directory.get<std::string>(), base, parts, images);
        std::vector<Vector3> positions;
        for (auto p : base.Points)
            positions.push_back({float(p.X), float(p.Y), float(p.Z)});
        auto rig = nlohmann::ordered_json::parse(ReadText(source, root + "rigs/default_weights.mhw"));
        Json model;
        model["version"] = 2;
        model["joints"] = std::move(joints);
        model["base"] = Packed(positions);
        model["weights"] = SkinWeights(rig, positions.size());
        model["shapes"] = Shapes(source, recipe, positions.size());
        model["parts"] = std::move(parts);
        return model;
    }
}
