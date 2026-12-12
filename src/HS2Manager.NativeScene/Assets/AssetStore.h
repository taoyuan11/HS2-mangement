#pragma once
#include "Assets/AssetReader.h"
#include <list>
#include <stop_token>
#include <unordered_set>

namespace hs2
{
    class NativeGpuAssetStore
    {
    public:
        NativeGpuAssetStore(std::vector<std::filesystem::path> bundles, std::filesystem::path game,
                            std::shared_ptr<const UnityClassDatabase> database, std::stop_token cancellation = {},
                            std::shared_ptr<UnityBlockCache> blockCache = {}, std::filesystem::path sceneDirectory = {});
        std::shared_ptr<NativeGpuAssetReader> Reader(const std::filesystem::path &path);
        std::shared_ptr<const GpuPrefabData> Prefab(const std::filesystem::path &path, const std::string &name);
        void IndexShaderNames(const std::shared_ptr<NativeGpuAssetReader> &reader);
        std::vector<std::string> ShaderNames();
        std::optional<GpuAssetPointer> FindShader(const std::filesystem::path &path, std::string_view name);
        void SetScriptSchema(
            std::function<std::vector<UnityTypeNode>(const GpuAssetPointer &, std::string_view)> resolver);
        void AddPath(const std::filesystem::path &path);
        // 场景已持有转换结果时释放加载源；名称索引保留，后续编辑可按需重读。
        void ReleaseLoadingCache();
        std::size_t ReaderResidentBytes() const;

        void Cancellation(std::stop_token value)
        {
            cancellation_ = value;
        }

        GpuAssetPointer Resolve(const GpuAssetPointer &pointer);
        GpuAssetPointer Find(const std::filesystem::path &path, std::string_view name, int classId);
        std::optional<GpuAssetPointer> TryFind(const std::filesystem::path &path, std::string_view name, int classId);
        std::shared_ptr<GpuMeshData> Mesh(const GpuAssetPointer &pointer);
        GpuTextureData Texture(const GpuAssetPointer &pointer);
        std::shared_ptr<GpuMaterialData> Material(const GpuAssetPointer &pointer);
        Parameter Metadata(const GpuAssetPointer &pointer);
        std::optional<int> AssetClass(const GpuAssetPointer &pointer);
        GpuAssetPointer GameResource(std::string_view name, int classId, int textureSize = 0);

        struct ReaderStatistics
        {
            std::size_t Loads = 0, Hits = 0, Evictions = 0;
            double LoadSeconds = 0;
            std::size_t CabIndexLoads = 0;
            double CabIndexSeconds = 0;
            std::unordered_map<std::string, std::pair<size_t, double>> Resources;
        };

        const ReaderStatistics &ReaderStats() const
        {
            return readerStats_;
        }

        UnityBlockCache::Statistics BlockStats() const
        {
            return blockCache_ ? blockCache_->Stats() : UnityBlockCache::Statistics{};
        }

        const std::vector<std::filesystem::path> &Paths() const
        {
            return paths_;
        }

    private:
        std::filesystem::path sceneDirectory_;
        std::shared_ptr<const UnityClassDatabase> database_;
        std::shared_ptr<UnityBlockCache> blockCache_;
        std::stop_token cancellation_;
        std::vector<std::filesystem::path> paths_;
        std::unordered_set<std::string> pathKeys_;
        std::unordered_map<std::string, std::shared_ptr<NativeGpuAssetReader>> readers_;
        std::list<std::string> recent_;
        std::unordered_map<std::string, std::vector<std::filesystem::path>> cabs_;
        std::unordered_map<std::string, std::string> cabNames_;

        struct ShaderIndex
        {
            NativeGpuAssetReader::NameLookup Aliases;
            std::vector<std::string> Names;
        };

        std::unordered_map<std::string, ShaderIndex> shaderNames_;
        std::unordered_map<std::string, std::shared_ptr<GpuMeshData>> meshes_;
        std::unordered_map<std::string, std::unordered_map<std::string, std::shared_ptr<const GpuPrefabData>>> prefabs_;
        std::unordered_map<std::string, std::shared_ptr<GpuMaterialData>> materials_;
        std::unordered_map<std::string, GpuAssetPointer> resolved_, gameResources_;
        std::unordered_map<std::string, std::optional<GpuAssetPointer>> namedAssets_;
        std::unordered_map<std::string, std::optional<int>> classes_;
        size_t indexed_ = 0;
        ReaderStatistics readerStats_;
        std::function<std::vector<UnityTypeNode>(const GpuAssetPointer &, std::string_view)> scriptSchema_;
        void Cancel() const;
        void TrimReaders(const std::string &keep);
        void RememberReader(const std::string &key, const std::shared_ptr<NativeGpuAssetReader> &reader,
                            double seconds);
        void IndexCabNames();
    };
}
