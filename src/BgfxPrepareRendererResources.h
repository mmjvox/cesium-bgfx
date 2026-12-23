#pragma once

#include <Cesium3DTilesSelection/IPrepareRendererResources.h>

#include <bgfx/bgfx.h>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <vector>

namespace cesium_bgfx {

struct TileVertex {
    float x, y, z;
    float nx, ny, nz;
    float u, v;
    uint32_t abgr;

    static bgfx::VertexLayout getLayout();
};

// GPU-side resources owned by a single loaded tile (created on main thread, destroyed in free()).
struct BgfxPrimitiveRenderResource {
    bgfx::VertexBufferHandle vbh = BGFX_INVALID_HANDLE;
    bgfx::IndexBufferHandle ibh = BGFX_INVALID_HANDLE;
    int32_t textureIndex = -1; // Index into BgfxTileRenderResources::textures, or -1 for fallback
    glm::dmat4 modelToEcef{1.0};
    glm::vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    bool doubleSided = false;
};

struct BgfxTileRenderResources {
    std::vector<bgfx::TextureHandle> textures;
    std::vector<BgfxPrimitiveRenderResource> primitives;
};

class BgfxPrepareRendererResources final
    : public Cesium3DTilesSelection::IPrepareRendererResources {
public:
    BgfxPrepareRendererResources();
    ~BgfxPrepareRendererResources() override;

    BgfxPrepareRendererResources(const BgfxPrepareRendererResources&) = delete;
    BgfxPrepareRendererResources& operator=(const BgfxPrepareRendererResources&) = delete;

    // Must be called after bgfx::init() and before bgfx::shutdown().
    void initGpuResources();
    void shutdownGpuResources();

    bgfx::TextureHandle getFallbackWhiteTexture() const noexcept {
        return _fallbackWhiteTexture;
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
    bgfx::TextureHandle _fallbackWhiteTexture = BGFX_INVALID_HANDLE;
};

} // namespace cesium_bgfx
