#pragma once

// Turns entities (plain data) into bgfx geometry and draws them. Private to
// the library: GlobeViewer owns one. Render thread only.

#include <cesium_bgfx/BgfxContext.h>
#include <cesium_bgfx/BgfxPrepareRendererResources.h>
#include <cesium_bgfx/Entity.h>
#include <cesium_bgfx/EntityManager.h>
#include <cesium_bgfx/EntityPicker.h>
#include <cesium_bgfx/GlobeCamera.h>

#include <CesiumAsync/AsyncSystem.h>

#include <bgfx/bgfx.h>

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace cesium_bgfx {

class FontAtlas;

class EntityRenderer {
public:
    // Ground height (m above the ellipsoid) of the loaded terrain / tiles at a
    // position, or nothing where none is loaded.
    using HeightSampler = std::function<std::optional<double>(double lonDeg, double latDeg)>;

    struct Stats {
        uint32_t entities  = 0;
        uint32_t drawCalls = 0;
        uint32_t pending   = 0; // entities waiting for ground heights / a build slot
    };

    EntityRenderer();
    ~EntityRenderer();
    EntityRenderer(const EntityRenderer&) = delete;
    EntityRenderer& operator=(const EntityRenderer&) = delete;

    bool init(const BgfxContext& context, BgfxPrepareRendererResources& prepare, const CesiumAsync::AsyncSystem& async,
              const std::string& fontPath);
    // Destroys every bgfx resource (vertex buffers, textures, uniforms, the
    // program, loaded models). Safe to call twice.
    void shutdown();

    // Brings the GPU state in line with the manager: builds new and changed
    // entities (within a time budget), re-clamps draped ones when the ground
    // changed (`groundVersion` changes), and destroys the removed ones.
    void update(const EntityManager& manager, const HeightSampler& sampler, uint64_t groundVersion);

    // Draws into `view` (depth-tested against what is already there).
    // `windowWidth/Height` are in the units of mouse positions, the
    // framebuffer size in pixels.
    void render(bgfx::ViewId view, const GlobeCamera& camera, uint32_t windowWidth, uint32_t windowHeight,
                uint32_t framebufferWidth, uint32_t framebufferHeight);

    // Current pick geometry (valid until the next update()).
    const std::vector<EntityPickShape>& pickShapes() const noexcept;
    // Standalone models to draw with the tile program (after render()).
    const std::vector<const BgfxTileRenderResources*>& modelsToDraw() const noexcept;
    Stats stats() const noexcept;

    // Live GPU objects, for leak checks in tests.
    size_t chunkCount() const noexcept;
    size_t imageCount() const noexcept;
    size_t modelCount() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace cesium_bgfx
