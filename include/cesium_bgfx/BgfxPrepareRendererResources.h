#pragma once

#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/MapProjection.h>
#include <Cesium3DTilesSelection/IPrepareRendererResources.h>
#include <CesiumGltf/Model.h>
#include <CesiumImage/Ktx2TranscodeTargets.h>

#include <bgfx/bgfx.h>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace cesium_bgfx {

struct CESIUM_BGFX_API TileVertex {
    float x, y, z;
    float nx, ny, nz;
    float tx, ty, tz, tw;
    float u, v;
    float ou0, ov0;
    float ou1, ov1;
    uint32_t abgr;
    // Second material UV set (see BgfxPrimitiveRenderResource::*UvSet).
    float u1, v1;
    // Raster overlay coordinate sets 2 and 3 (sets 0 and 1 are ou0..ov1).
    float ou2, ov2, ou3, ov3;
    // Cell of the 3D Tiles style lookup texture: feature ID + 1, or 0 without a feature.
    float featureCell;

    static bgfx::VertexLayout getLayout();
};

// Second vertex stream: where the vertex is on the flat map (scene modes 2D and
// Columbus view) and how it would be exaggerated. Built next to TileVertex when
// a tile is prepared, in double precision, so the map is as jitter-free as the
// globe.
struct CESIUM_BGFX_API TileMapVertex {
    // Map x, y relative to BgfxPrimitiveRenderResource::mapOrigin (meters), and
    // the height above the ellipsoid.
    float x, y, height;
    // Geodetic surface normal (ECEF), each component in [-1, 1] stored as
    // (n * 0.5 + 0.5) * 255. The direction vertical exaggeration pushes along.
    uint8_t up[4];

    static bgfx::VertexLayout getLayout();
};

struct AttachedRasterOverlay {
    bgfx::TextureHandle texture = BGFX_INVALID_HANDLE;
    // Which of the vertices' four overlay coordinate sets the texture uses.
    int32_t uvSet = 0;
    glm::vec2 translation{0.0f, 0.0f};
    glm::vec2 scale{1.0f, 1.0f};
    bool active = false;
};

// How a primitive's index (or vertex) stream is drawn. glTF triangle strips and
// fans and line loops are converted to these when the tile is prepared.
enum class PrimitiveTopology : uint8_t {
    TriangleList,
    LineList,
    LineStrip,
    PointList,
};

// CPU-side copy of an EXT_mesh_features feature ID texture (`featureId.texture`),
// reduced to the channels it reads. Kept because the decoded glTF image is
// released once it is uploaded to the GPU.
struct CESIUM_BGFX_API FeatureIdTextureData {
    enum class Wrap : uint8_t { Repeat, ClampToEdge, MirroredRepeat };

    int32_t width = 0;
    int32_t height = 0;
    // Bytes per texel: the number of channels the feature ID is made of (1-4).
    // The first channel is the least significant byte of the ID.
    uint8_t channelCount = 0;
    Wrap wrapS = Wrap::Repeat;
    Wrap wrapT = Wrap::Repeat;
    // Feature ID that means "no feature" (EXT_mesh_features nullFeatureId).
    int64_t nullFeatureId = -1;
    // width * height * channelCount bytes, top row first.
    std::vector<uint8_t> texels;
    // Per-vertex texture coordinates (the feature ID texture's own `texCoord` set).
    std::vector<glm::vec2> uvs;

    bool valid() const noexcept {
        return width > 0 && height > 0 && channelCount >= 1 && channelCount <= 4 &&
               texels.size() == static_cast<size_t>(width) * static_cast<size_t>(height) * channelCount;
    }

    // Feature ID at a texture coordinate, sampled with nearest filtering and the
    // sampler's wrap modes. -1 when the texture is invalid or the ID is the null ID.
    int64_t sample(glm::vec2 uv) const noexcept;
};

struct PrimitiveStyleState; // 3D Tiles style evaluation progress (GlobeViewer.cpp)

struct PickingPrimitiveData {
    // Rebased local positions (same origin as vertex buffer) and triangle indices.
    // Empty for line and point primitives, which are not pickable.
    std::vector<glm::vec3> positions;
    std::vector<uint32_t> indices;
    // Optional per-vertex _FEATURE_ID_n attribute (empty if not present)
    std::vector<int64_t> featureIds;
    // Optional feature ID texture, used when `featureIds` is empty.
    FeatureIdTextureData featureIdTexture;
    int32_t propertyTableIndex = -1;
};

// GPU-side resources owned by a single loaded tile (created on main thread, destroyed in free()).
struct BgfxPrimitiveRenderResource {
    bgfx::VertexBufferHandle vbh = BGFX_INVALID_HANDLE;
    bgfx::IndexBufferHandle ibh = BGFX_INVALID_HANDLE;
    // TileMapVertex stream (same vertex count as vbh).
    bgfx::VertexBufferHandle mapVbh = BGFX_INVALID_HANDLE;
    // The primitive's origin on the map (x, y), double precision.
    glm::dvec2 mapOrigin{0.0};

    int32_t baseColorTexIndex = -1;
    int32_t metallicRoughnessTexIndex = -1;
    int32_t normalTexIndex = -1;
    int32_t occlusionTexIndex = -1;
    int32_t emissiveTexIndex = -1;

    // Which of the two vertex UV sets (0: TileVertex::u/v, 1: TileVertex::u1/v1)
    // each texture samples, taken from the texture's own glTF `texCoord`.
    uint8_t baseColorUvSet = 0;
    uint8_t metallicRoughnessUvSet = 0;
    uint8_t normalUvSet = 0;
    uint8_t occlusionUvSet = 0;
    uint8_t emissiveUvSet = 0;

    PrimitiveTopology topology = PrimitiveTopology::TriangleList;
    // The mesh has a TANGENT attribute. Without one the shader derives the
    // tangent frame from screen-space derivatives.
    bool hasTangents = false;
    float occlusionStrength = 1.0f;

    glm::dmat4 modelToEcef{1.0};
    glm::vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    float metallicFactor = 1.0f;
    float roughnessFactor = 1.0f;
    float normalScale = 1.0f;
    glm::vec3 emissiveFactor{0.0f, 0.0f, 0.0f};
    bool doubleSided = false;
    float alphaCutoff = -1.0f; // >= 0 only for alphaMode MASK
    bool alphaBlend = false;   // alphaMode BLEND
    bool unlit = false;        // KHR_materials_unlit
    // Terrain water mask: 0 unknown, 1 all water, 2 all land, 3 mask texture
    // (waterMaskTexIndex into BgfxTileRenderResources::textures; 255 = water).
    uint8_t waterMode = 0;
    int32_t waterMaskTexIndex = -1;

    // Rows of the primitive's property table (feature cells = count + 1); 0 if none.
    int64_t featureCount = 0;
    // Typical distance between neighbouring points (m), for point size attenuation.
    float pointSpacing = 0.05f;
    // The mesh has NORMAL: point clouds are lit.
    bool hasNormals = false;

    // The 3D Tiles style lookup texture of this primitive (see Cesium3DTileStyle.h),
    // created and replaced by the viewer when the style changes; owned here.
    bgfx::TextureHandle styleLut = BGFX_INVALID_HANDLE;
    uint64_t styleLutVersion = 0;     // style version `styleLut` holds
    bool styleTranslucent = false;    // some feature's style colour is translucent
    std::shared_ptr<PrimitiveStyleState> styleState;

    PickingPrimitiveData picking;
};

struct BgfxTileRenderResources {
    // Imagery layers per tile; rasterOverlays[i] is the layer named "cbgfx-layer-i".
    static constexpr size_t kMaxRasterOverlays = 4;

    std::vector<bgfx::TextureHandle> textures;
    std::vector<BgfxPrimitiveRenderResource> primitives;
    std::array<AttachedRasterOverlay, kMaxRasterOverlays> rasterOverlays;
};

struct BgfxRasterOverlayResource {
    bgfx::TextureHandle texture = BGFX_INVALID_HANDLE;
};

class CESIUM_BGFX_API BgfxPrepareRendererResources final
    : public Cesium3DTilesSelection::IPrepareRendererResources {
public:
    BgfxPrepareRendererResources();
    ~BgfxPrepareRendererResources() override;

    BgfxPrepareRendererResources(const BgfxPrepareRendererResources&) = delete;
    BgfxPrepareRendererResources& operator=(const BgfxPrepareRendererResources&) = delete;

    // The projection of the map streams of tiles prepared from now on. Tiles that
    // are already loaded keep theirs: the viewer reloads them when it changes.
    void setMapProjection(const MapProjection& projection);
    MapProjection mapProjection() const;

    // Must be called after bgfx::init() and before bgfx::shutdown().
    void initGpuResources();
    void shutdownGpuResources();

    // Prepares a standalone glTF (not part of a tileset) synchronously on the
    // calling thread, which must be the render thread. `modelToEcef` maps the
    // glTF's Z-up space (after the Y-up to Z-up conversion) to ECEF. Returns
    // null if the model has nothing drawable. Free with freeStandaloneModel().
    BgfxTileRenderResources* prepareStandaloneModel(
        const CesiumAsync::AsyncSystem& asyncSystem,
        CesiumGltf::Model&& model,
        const glm::dmat4& modelToEcef);
    static void freeStandaloneModel(BgfxTileRenderResources* pResources) noexcept;

    // Query bgfx hardware capabilities to tell cesium-native which KTX2 formats to transcode to.
    static CesiumImage::Ktx2TranscodeTargets queryKtx2TranscodeTargets();

    bgfx::TextureHandle getFallbackWhiteTexture() const noexcept {
        return _fallbackWhiteTexture;
    }
    bgfx::TextureHandle getFallbackNormalTexture() const noexcept {
        return _fallbackNormalTexture;
    }

    // --- Cesium3DTilesSelection::IPrepareRendererResources ---
    CesiumAsync::Future<Cesium3DTilesSelection::TileLoadResultAndRenderResources>
    prepareInLoadThread(
        const CesiumAsync::AsyncSystem& asyncSystem,
        Cesium3DTilesSelection::TileLoadResult&& tileLoadResult,
        const glm::dmat4& transform,
        const std::any& rendererOptions) override;

    void* prepareInMainThread(
        Cesium3DTilesSelection::Tile& tile,
        void* pLoadThreadResult) override;

    void free(
        Cesium3DTilesSelection::Tile& tile,
        void* pLoadThreadResult,
        void* pMainThreadResult) noexcept override;

    void attachRasterInMainThread(
        const Cesium3DTilesSelection::Tile& tile,
        int32_t overlayTextureCoordinateID,
        const CesiumRasterOverlays::RasterOverlayTile& rasterTile,
        void* pMainThreadRendererResources,
        const glm::dvec2& translation,
        const glm::dvec2& scale) override;

    void detachRasterInMainThread(
        const Cesium3DTilesSelection::Tile& tile,
        int32_t overlayTextureCoordinateID,
        const CesiumRasterOverlays::RasterOverlayTile& rasterTile,
        void* pMainThreadRendererResources) noexcept override;

    // --- CesiumRasterOverlays::IPrepareRasterOverlayRendererResources ---
    void* prepareRasterInLoadThread(
        CesiumImage::ImageAsset& image,
        const std::any& rendererOptions) override;

    void* prepareRasterInMainThread(
        CesiumRasterOverlays::RasterOverlayTile& rasterTile,
        void* pLoadThreadResult) override;

    void freeRaster(
        const CesiumRasterOverlays::RasterOverlayTile& rasterTile,
        void* pLoadThreadResult,
        void* pMainThreadResult) noexcept override;

private:
    bgfx::VertexLayout _vertexLayout;
    bgfx::VertexLayout _mapVertexLayout;
    mutable std::mutex _projectionMutex;
    MapProjection _projection{};
    bgfx::TextureHandle _fallbackWhiteTexture  = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle _fallbackNormalTexture = BGFX_INVALID_HANDLE;
};

} // namespace cesium_bgfx
