#pragma once

#include <cesium_bgfx/Export.h>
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

    static bgfx::VertexLayout getLayout();
};

struct AttachedRasterOverlay {
    bgfx::TextureHandle texture = BGFX_INVALID_HANDLE;
    glm::vec2 translation{0.0f, 0.0f};
    glm::vec2 scale{1.0f, 1.0f};
    bool active = false;
};

struct PickingPrimitiveData {
    // Rebased local positions (same origin as vertex buffer) and triangle indices
    std::vector<glm::vec3> positions;
    std::vector<uint32_t> indices;
    // Optional per-vertex _FEATURE_ID_0 (empty if not present)
    std::vector<int64_t> featureIds;
    int32_t propertyTableIndex = -1;
};

// GPU-side resources owned by a single loaded tile (created on main thread, destroyed in free()).
struct BgfxPrimitiveRenderResource {
    bgfx::VertexBufferHandle vbh = BGFX_INVALID_HANDLE;
    bgfx::IndexBufferHandle ibh = BGFX_INVALID_HANDLE;

    int32_t baseColorTexIndex = -1;
    int32_t metallicRoughnessTexIndex = -1;
    int32_t normalTexIndex = -1;
    int32_t emissiveTexIndex = -1;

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

    PickingPrimitiveData picking;
};

struct BgfxTileRenderResources {
    static constexpr size_t kMaxRasterOverlays = 2;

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
    bgfx::TextureHandle _fallbackWhiteTexture  = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle _fallbackNormalTexture = BGFX_INVALID_HANDLE;
};

} // namespace cesium_bgfx
