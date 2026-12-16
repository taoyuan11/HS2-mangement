#pragma once
// Optional, local cache for the developer benchmark only. Stores the posed independent scene
// before drawing any camera. It contains no shaders, reference data, evaluation results or game files.
#include "Character/CharacterDefinition.h"
#include "Preview/TemporaryPreviewSession.h"
#include <fstream>

namespace hs2::trial
{
    // This is a private, build-specific format. The executable hash is part of every key.
    template <bool Loading> class SceneArchive
    {
        using Stream = std::conditional_t<Loading, std::ifstream, std::ofstream>;
        Stream File;
        std::vector<NativeSceneNode *> Nodes;
        std::unordered_map<const NativeSceneNode *, int> NodeIds;
        std::vector<std::shared_ptr<const GpuTextureData>> Images{nullptr};
        std::unordered_map<const GpuTextureData *, int> ImageIds{{nullptr, 0}};

        static void Check(bool ok)
        {
            if (!ok)
                throw std::runtime_error("Invalid independent scene cache");
        }

        template <typename T> void Raw(T *p, size_t count)
        {
            static_assert(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>);
            if (!count)
                return;
            Check(count <= (1ull << 30) / sizeof(T));
            if constexpr (Loading)
                File.read(reinterpret_cast<char *>(p), count * sizeof(T));
            else
                File.write(reinterpret_cast<const char *>(p), count * sizeof(T));
        }

        template <typename T> void Field(T &value)
        {
            Raw(&value, 1);
        }

        void Field(std::string &value)
        {
            auto n = Count(value.size(), 1 << 20);
            if constexpr (Loading)
                value.resize(n);
            Raw(value.data(), n);
        }

        size_t Count(size_t value, size_t limit = 1 << 18)
        {
            Field(value);
            Check(value <= limit);
            return value;
        }

        template <typename T> void Field(std::vector<T> &values)
        {
            constexpr bool flat = std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>;
            auto n = Count(values.size(), flat ? (1ull << 30) / sizeof(T) : 1 << 18);
            if constexpr (Loading)
                values.resize(n);
            if constexpr (flat)
                Raw(values.data(), n);
            else
                for (auto &value : values)
                    Field(value);
        }

        template <typename T> void Field(std::unordered_map<std::string, T> &values)
        {
            auto n = Count(values.size());
            if constexpr (Loading)
                for (size_t i = 0; i < n; ++i)
                {
                    std::string key;
                    Field(key);
                    Field(values[key]);
                }
            else
                for (auto &[name, v] : values)
                {
                    auto key = name;
                    Field(key);
                    Field(v);
                }
        }

        template <typename... T> void Fields(T &...values)
        {
            (Field(values), ...);
        }

        void Field(NativeSceneNode *&node)
        {
            int id = 0;
            if constexpr (!Loading)
                id = NodeIds.at(node);
            Field(id);
            if constexpr (Loading)
                node = Nodes.at(id);
        }

        void Field(GpuBlendFrame &f)
        {
            Fields(f.Weight, f.Indices, f.Positions, f.Normals, f.Tangents);
        }

        void Field(GpuBlendShape &s)
        {
            Fields(s.Name, s.Hash, s.Frames);
        }

        void Field(GpuMeshData &m)
        {
            Fields(m.Name, m.VertexCount, m.Channels, m.StreamOffsets, m.StreamStrides, m.VertexBytes,
                   m.IndexSize, m.IndexBytes, m.Submeshes, m.BindPoses, m.BlendShapes);
            if constexpr (Loading)
                m.Validate();
        }

        void Field(GpuTextureBinding &t)
        {
            // IndependentFrame consumes the bound textures below. No external asset paths are needed.
            Fields(t.Texture.FileId, t.Texture.PathId, t.Scale, t.Offset);
        }

        void Field(std::shared_ptr<const GpuTextureData> &p)
        {
            int id = 0;
            if constexpr (!Loading)
                id = ImageIds.try_emplace(p.get(), static_cast<int>(ImageIds.size())).first->second;
            Field(id);
            if (id == Images.size())
            {
                auto data = std::make_shared<GpuTextureData>();
                auto &t = Loading ? *data : const_cast<GpuTextureData &>(*p);
                Fields(t.Name, t.Width, t.Height, t.MipCount, t.ImageCount, t.Dimension, t.Format, t.Srgb,
                       t.Filter, t.Anisotropy, t.MipBias, t.WrapU, t.WrapV, t.WrapW, t.Bytes);
                Images.push_back(Loading ? data : p);
            }
            if constexpr (Loading)
                p = Images.at(id);
        }

        void Field(std::shared_ptr<const NativeGlowLayer> &p)
        {
            bool present = bool(p);
            Field(present);
            if (!present)
                return;
            NativeGlowLayer g = p ? *p : NativeGlowLayer{};
            Fields(g.Color, g.Mask, g.Ramp, g.Speed, g.ColorUV, g.MaskUV, g.Shape, g.Shape2, g.Alpha, g.ColoredMask);
            if constexpr (Loading)
                p = std::make_shared<NativeGlowLayer>(std::move(g));
        }

        void Field(std::shared_ptr<const NativeClothDetail> &p)
        {
            bool present = bool(p);
            Field(present);
            if (!present)
                return;
            auto detail = p ? *p : NativeClothDetail{};
            for (auto &layer : detail.Layers)
                Fields(layer.Map, layer.UV, layer.Relief, layer.Response);
            Fields(detail.Mask, detail.MaskUV);
            if constexpr (Loading)
                p = std::make_shared<NativeClothDetail>(std::move(detail));
        }

        void Part(CharacterPart &p)
        {
            // Only independent material inputs. Do not archive the document, plugins or archive identifiers.
            bool builtin = p.Prefab.Bundle == "builtin";
            auto parent = p.Parameters.String("parentKey");
            const auto &colors = p.Parameters.Get("colorInfo").Children;
            bool hasDye = !colors.empty();
            float gloss = hasDye ? colors.front().Float("glossPower", .24f) : .24f;
            float metal = hasDye ? colors.front().Float("metallicPower", 0) : 0;
            Fields(builtin, p.Prefab.Asset, parent, hasDye, gloss, metal);
            if constexpr (Loading)
            {
                p.Prefab.Bundle = builtin ? "builtin" : "companion";
                auto &key = p.Parameters.Children.emplace_back();
                key.Name = "parentKey";
                key.Text = parent;
                if (hasDye)
                {
                    auto &info = p.Parameters.Children.emplace_back();
                    info.Name = "colorInfo";
                    auto &values = info.Children.emplace_back().Children;
                    auto &g = values.emplace_back();
                    g.Name = "glossPower";
                    g.Number = gloss;
                    auto &m = values.emplace_back();
                    m.Name = "metallicPower";
                    m.Number = metal;
                }
            }
        }

        void Renderer(NativeSceneRenderer &r)
        {
            bool part = bool(r.Part);
            Fields(r.Node, r.Role, r.Slot, r.Source.Skinned, r.Bones, r.BlendWeights, r.Enabled,
                   r.ShadowCasting, r.ReceiveShadows, r.FrontDrape, r.Mantle, r.Brim, r.FittedSole, r.MaterialTime, part);
            if (part)
            {
                if constexpr (Loading)
                    r.Part = std::make_shared<CharacterPart>();
                Part(*r.Part);
            }
            if constexpr (Loading)
                r.Mesh = std::make_shared<GpuMeshData>();
            Fields(*r.Mesh, r.Diffuse, r.NormalMap, r.SurfaceMap, r.FinishMap, r.ReflectionCube,
                   r.RefractionCube, r.GlowLayer, r.StrandDetail, r.StrandDetailUV, r.StrandRelief,
                   r.EmissiveMap, r.StrandOcclusion, r.StrandOcclusionUV, r.ClothDetail);
            auto n = Count(r.Materials.size(), 1024);
            for (size_t i = 0; i < n; ++i)
            {
                if constexpr (Loading)
                    r.Materials.push_back(std::make_shared<GpuMaterialData>());
                auto &m = *r.Materials.at(i);
                Fields(m.Name, m.Queue, m.Keywords, m.Floats, m.Colors, m.Textures, m.OverrideTags);
            }
        }

    public:
        SceneArchive(const fs::path &file, NativeCharacterScene &scene)
        {
            File.exceptions(std::ios::failbit | std::ios::badbit);
            File.open(file, std::ios::binary);
            auto count = Count(scene.Nodes.size());
            Nodes = {nullptr, scene.Root.get()};
            NodeIds[nullptr] = 0;
            NodeIds[scene.Root.get()] = 1;
            for (size_t i = 0; i < count; ++i)
            {
                if constexpr (Loading)
                    scene.Nodes.push_back(std::make_unique<NativeSceneNode>());
                auto node = scene.Nodes[i].get();
                NodeIds[node] = static_cast<int>(Nodes.size());
                Nodes.push_back(node);
            }
            for (auto *node : Nodes)
            {
                if (!node)
                    continue;
                auto pos = node->LocalPosition(), scale = node->LocalScale();
                auto rot = node->LocalRotation();
                auto parent = node->Parent();
                Fields(node->Name, node->Active, pos, rot, scale, parent);
                if constexpr (Loading)
                {
                    node->RestoreLocalTransform(pos, rot, scale);
                    node->SetParent(parent);
                }
            }
            Field(scene.Bones);
            auto n = Count(scene.Renderers.size());
            for (size_t i = 0; i < n; ++i)
            {
                if constexpr (Loading)
                    scene.Renderers.push_back(std::make_shared<NativeSceneRenderer>());
                Renderer(*scene.Renderers.at(i));
            }
            if constexpr (Loading)
            {
                auto end = static_cast<std::streamoff>(File.tellg());
                Check(end >= 0 && static_cast<uintmax_t>(end) == fs::file_size(file));
                scene.Definition = std::make_shared<CharacterDefinition>();
                scene.Definition->Standalone = true;
            }
            File.close();
        }
    };

    class TrialCache
    {
        fs::path Folder;
        std::string Key;

    public:
        TrialCache(const fs::path &path, const fs::path &runtime) : Folder(path)
        {
            if (Folder.empty())
                return;
            fs::create_directories(Folder);
            Key = HashFile(runtime / "hs2_maker_trials.exe") + HashFile(runtime / "classdata.tpk") +
                  HashFile(runtime / "Resources/Standalone/character.hsm");
        }

        fs::path Lookup(const PreviewResourceContext &context, const std::string &hash, float time) const
        {
            if (Folder.empty() || !context.PackageOnly)
                return {};
            Json sources = Json::array({Key, hash, time});
            sources.push_back({context.Index.HairSubstitute, context.Index.MigrationEnabled});
            for (auto &mod : context.Index.Files)
                sources.push_back({mod.Path, mod.Size, mod.ModifiedUtcTicks, context.Index.Priority(Path(mod.Path))});
            for (auto &[relative, file] : context.Files)
                sources.push_back({relative, Utf8(file), fs::file_size(file), ModifiedTicks(file)});
            auto key = Sha256(Json::to_msgpack(sources));
            return Folder / Path(key);
        }

        static std::shared_ptr<NativeCharacterScene> Load(const fs::path &path)
        {
            if (path.empty() || !fs::is_regular_file(path / "ready.json"))
                return {};
            auto file = path / "scene.bin";
            auto check = Json::parse(ReadFile(path / "ready.json", 4096));
            if (check.at("size") != fs::file_size(file) || check.at("sha256") != HashFile(file))
                throw std::runtime_error("Damaged trial cache. Use a fresh cache directory.");
            auto scene = std::make_shared<NativeCharacterScene>();
            SceneArchive<true> read(file, *scene);
            return scene;
        }

        static void Save(const fs::path &path, NativeCharacterScene &scene)
        {
            if (path.empty() || !scene.Definition->Standalone || !fs::create_directory(path))
                return;
            auto file = path / "scene.bin";
            SceneArchive<false> write(file, scene);
            WriteJson(path / "ready.json", {{"size", fs::file_size(file)}, {"sha256", HashFile(file)}});
        }
    };
}
