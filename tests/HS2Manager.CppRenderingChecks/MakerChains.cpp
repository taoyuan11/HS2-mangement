// Developer-only inventory of chain settings in the card's own companion MODs.
// Read serialized values as data. No game code, animation clips or installed resources are loaded.
#include "Animation/SimulationMath.h"
#include "Assets/AssetReader.h"
#include "Character/CharacterCatalog.h"
#include "Character/IndependentTexture.h"
#include <cmath>
#include "Library/StandaloneLibrary.h"
#include "Preview/TemporaryPreviewSession.h"
#include <iostream>
#include <map>
#include <objbase.h>
#include <set>

using namespace hs2;
namespace
{
    void Require(bool ok, const char *message)
    {
        if (!ok)
            throw std::runtime_error(message);
    }

    Json Coordinate(const Parameter &v)
    {
        return Json::array({v.Float("x"), v.Float("y"), v.Float("z")});
    }

    Json Inspect(const GpuPrefabData &prefab)
    {
        std::unordered_map<int64_t, const GpuNodeData *> nodes;
        std::unordered_map<int64_t, size_t> influences;
        for (const auto &node : prefab.Nodes)
            nodes.emplace(node.Id, &node);
        for (const auto &r : prefab.Renderers)
            if (r.Skinned && r.Enabled)
                for (const auto &bone : r.Bones)
                    if (!bone.FileId && nodes.contains(bone.PathId))
                        ++influences[bone.PathId];
        auto chains = Json::array(), handles = Json::array();
        std::map<std::string, int> categories;
        for (const auto &component : prefab.Components)
        {
            if (component.ClassId != 114)
                continue;
            const auto &d = component.Data;
            for (auto &group : d.Get("boneInfo").Array())
            {
                auto &correct = group.Get("trfCorrect");
                auto id = correct.Int("m_PathID");
                if (correct.Int("m_FileID") || !id || !nodes.contains(id))
                    continue;
                auto &n = *nodes.at(id);
                handles.push_back({{"node", n.Name}, {"chains", group.Get("dynamicBone").Array().size()},
                                   {"position", {n.Position.x,n.Position.y,n.Position.z}},
                                   {"low", Coordinate(group.Get("posMin"))}, {"high", Coordinate(group.Get("posMax"))},
                                   {"lowAngles", Coordinate(group.Get("rotMin"))},
                                   {"highAngles", Coordinate(group.Get("rotMax"))}});
            }
            if (!d.Has("m_Elasticity") || !d.Has("m_Stiffness"))
            {
                if (d.Has("m_Gravity") || d.Has("m_Force") || d.Has("m_Root"))
                    ++categories["otherChain"];
                else
                    ++categories["other"];
                continue;
            }
            auto &ref = d.Get("m_Root");
            auto root = ref.Int("m_PathID");
            if (ref.Int("m_FileID") || !root || !nodes.contains(root))
            {
                ++categories["unavailable"];
                continue;
            }
            if (!d.Int("m_Enabled", 1))
            {
                ++categories["disabled"];
                continue;
            }
            std::set<int64_t> excluded;
            for (auto &entry : d.Get("m_Exclusions").Array())
                if (!entry.Int("m_FileID"))
                    excluded.insert(entry.Int("m_PathID"));
            size_t branches = 0, depth = 0, matched = 0;
            std::vector<std::pair<int64_t, size_t>> queue{{root, 0}};
            std::set<int64_t> visited{root};
            while (!queue.empty())
            {
                auto [id, level] = queue.back();
                queue.pop_back();
                auto node = nodes.at(id);
                if (influences.contains(id))
                    ++matched;
                if (node->Children.size() > 1)
                    ++branches;
                depth = std::max(depth, level);
                for (auto child : node->Children)
                    if (!excluded.contains(child) && nodes.contains(child) && visited.insert(child).second)
                        queue.push_back({child, level + 1});
            }
            auto parent = nodes.at(root)->ParentId;
            chains.push_back({{"root", nodes.at(root)->Name},
                              {"parent", nodes.contains(parent) ? nodes.at(parent)->Name : ""},
                              {"depth", depth}, {"branches", branches}, {"joints", visited.size()},
                              {"skinned", matched}, {"damping", d.Float("m_Damping")},
                              {"elasticity", d.Float("m_Elasticity")}, {"stiffness", d.Float("m_Stiffness")},
                              {"inert", d.Float("m_Inert")}, {"radius", d.Float("m_Radius")},
                              {"colliders", d.Get("m_Colliders").Array().size()}, {"exclusions", excluded.size()},
                              {"rate", d.Float("m_UpdateRate")}, {"force", Coordinate(d.Get("m_Force"))},
                              {"gravity", Coordinate(d.Get("m_Gravity"))}});
        }
        return {{"renderers", prefab.Renderers.size()}, {"bones", influences.size()},
                {"other", categories}, {"handles", std::move(handles)}, {"chains", std::move(chains)}};
    }

    Json Channels(NativeGpuAssetReader &reader, int64_t id)
    {
        auto map = reader.Texture(id);
        if (map.Dimension != 2 || map.ImageCount != 1 || map.Width <= 0 || map.Height <= 0 ||
            map.Width > 8192 || map.Height > 8192 || map.Bytes.size() > 64 * 1024 * 1024)
            return nullptr;
        map = independent::Rgba(std::move(map), 512);
        if (!independent::HasRgbaPixels(map))
            return nullptr;
        Json measures = Json::array();
        for (int k = 0; k < 4; ++k)
        {
            double sum = 0, sq = 0, dx = 0, dy = 0;
            const double n = double(map.Width) * map.Height;
            for (int y = 0; y < map.Height; ++y)
                for (int x = 0; x < map.Width; ++x)
                {
                    auto p = map.Bytes.data() + (size_t(y) * map.Width + x) * 4 + k;
                    sum += *p;
                    sq += *p * *p;
                    if (x)
                        dx += std::abs(*p - p[-4]);
                    if (y)
                        dy += std::abs(*p - p[-4 * map.Width]);
                }
            double avg = sum / n;
            measures.push_back({avg, std::sqrt(std::max(0., sq / n - avg * avg)), dx / n, dy / n});
        }
        return measures;
    }

    // Inventory only the material bindings of the current companion prefab. Header reads
    // allow reporting scale and format without decoding a texture or opening another package.
    Json MaterialBindings(NativeGpuAssetReader &reader, const GpuPrefabData &prefab, bool channels)
    {
        Json materials = Json::array();
        std::set<int64_t> visited;
        std::map<int64_t, Json> measures;
        for (const auto &renderer : prefab.Renderers)
        {
            if (!renderer.Enabled)
                continue;
            for (const auto &slot : renderer.Materials)
            {
                if (slot.FileId || !slot.PathId || reader.AssetClass(slot.PathId) != 21 ||
                    !visited.insert(slot.PathId).second)
                    continue;
                Json item = Json::object();
                try
                {
                    auto mat = reader.Material(slot.PathId);
                    item["queue"] = mat.Queue;
                    item["keywords"] = mat.Keywords;
                    item["controls"] = mat.Floats;
                    auto &textures = item["textures"] = Json::object();
                    for (auto &[name, binding] : mat.Textures)
                    {
                        auto ptr = binding.Texture;
                        if (!ptr.PathId)
                            continue;
                        Json entry{{"uv", {binding.Scale.x, binding.Scale.y, binding.Offset.x, binding.Offset.y}}};
                        if (ptr.FileId || reader.AssetClass(ptr.PathId) != 28)
                            entry["local2D"] = false;
                        else
                        {
                            try
                            {
                                auto header = reader.MetadataHeader(ptr.PathId);
                                auto &sampler = header.Get("m_TextureSettings");
                                entry.update({{"local2D", true}, {"size", {header.Int("m_Width"), header.Int("m_Height")}},
                                              {"format", header.Int("m_TextureFormat")},
                                              {"levels", header.Int("m_MipCount", 1)},
                                              {"bias", sampler.Float("m_MipBias")},
                                              {"filter", sampler.Int("m_FilterMode", 1)},
                                              {"aniso", sampler.Int("m_Aniso", 1)}});
                                if (channels && (name.starts_with("_Detail") || name == "_BumpMap" ||
                                                 name == "_MainTex" || name == "_OcclusionMap"))
                                {
                                    auto [it, inserted] = measures.try_emplace(ptr.PathId);
                                    if (inserted)
                                        it->second = Channels(reader, ptr.PathId);
                                    entry["channels"] = it->second;
                                }
                            }
                            catch (const std::exception &)
                            {
                                entry["unreadable"] = true;
                            }
                        }
                        textures[name] = std::move(entry);
                    }
                }
                catch (const std::exception &)
                {
                    item["unreadable"] = true;
                }
                materials.push_back(std::move(item));
            }
        }
        return materials;
    }

    Json Inventory(const Json &row, const fs::path &runtime, const fs::path &library, bool channels)
    {
        auto path = fs::canonical(Path(row.at("card").get<std::string>()));
        auto hash = HashFile(path);
        Require(hash == row.at("hash").get<std::string>(), "Card hash mismatch");
        auto session = TemporaryPreviewSession::Open(path, library, runtime / "Data", runtime / "native/win-x64/7z.dll");
        auto &item = session->Cards.at(0);
        Require(item.Card.Status == CardStatus::Valid && item.Resources, "Missing card resources");
        auto document = CharacterDocument::Open(path);
        CharacterCatalog catalog(library, runtime / "Data", runtime / "classdata.tpk", item.Resources);
        Require(catalog.Builtin(), "Only the independent library is supported");
        catalog.Load();
        Json parts = Json::array();
        for (std::string role : {"clothes", "hair", "accessory"})
        {
            int count = role == "hair" ? 4 : role == "clothes" ? 8 : 120;
            for (int slot = 0; slot < count; ++slot)
            {
                auto field = role + ".parts[" + std::to_string(slot) + "].id";
                if (!document.Contains(field))
                    continue;
                auto reference = CharacterAssetReferences::Find(document, field);
                if (!reference)
                    continue;
                Json r{{"role", role}, {"slot", slot}};
                try
                {
                    auto entry = catalog.Resolve(*reference);
                    auto file = catalog.Bundle(entry.Bundle, entry.Archive);
                    NativeGpuAssetReader reader(file, catalog.Database().get());
                    auto prefab = reader.Prefab(entry.Asset);
                    r.update(Inspect(prefab));
                    r["materials"] = MaterialBindings(reader, prefab, channels);
                }
                catch (const std::exception &)
                {
                    r["unresolved"] = true;
                }
                parts.push_back(std::move(r));
            }
        }
        return {{"hash", hash}, {"parts", std::move(parts)}};
    }
}

int wmain(int argc, wchar_t **argv)
{
    try
    {
        bool channels = argc == 5 && std::wstring_view(argv[4]) == L"--channels";
        Require(argc == 4 || channels,
                "Usage: hs2_maker_chains <independent-library> <dataset.json> <new-output> [--channels]");
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
            throw std::runtime_error("COM initialization failed");
        struct Apartment
        {
            ~Apartment() { CoUninitialize(); }
        } com;
        std::wstring path(32768, L'\0');
        auto len = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
        Require(len > 0 && len < path.size(), "Missing independent runtime path");
        auto runtime = fs::path(path.substr(0, len)).parent_path();
        auto library = fs::absolute(argv[1]).lexically_normal(), output = fs::absolute(argv[3]);
        ResourceContext context{library, runtime / "Resources/Standalone"};
        context.VerifyResources();
        context.Initialize(runtime / "Data");
        auto plan = Json::parse(ReadFile(fs::path(argv[2]), 32 << 20));
        Require(plan.at("cases").is_array() && !plan.at("cases").empty(), "Missing cases");
        Require(fs::create_directories(output), "Output already exists");
        for (const auto &row : plan.at("cases"))
        {
            auto record = Inventory(row, runtime, library, channels);
            auto key = record.at("hash").get<std::string>();
            Require(!fs::exists(output / (key + ".json")), "Duplicate card");
            WriteJson(output / (key + ".json"), record);
            std::cout << key << " " << record.at("parts").size() << std::endl;
        }
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
