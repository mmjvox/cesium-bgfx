#pragma once

// Turns entities (plain data) into bgfx geometry and draws them. Private to
// the library: GlobeViewer owns one. Render thread only.

#include <cesium_bgfx/BgfxContext.h>
#include <cesium_bgfx/BgfxPrepareRendererResources.h>
#include <cesium_bgfx/Entity.h>
#include <cesium_bgfx/EntityManager.h>
#include <cesium_bgfx/EntityPicker.h>
#include <cesium_bgfx/GlobeCamera.h>
#include <cesium_bgfx/JulianDate.h>
#include <cesium_bgfx/SceneView.h>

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
        uint32_t paths     = 0; // time-dynamic paths drawn last frame
        uint32_t particleSystems = 0; // particle emitters drawn last frame
        uint32_t particlesPooled = 0; // total pool slots of those emitters (an upper bound of live particles)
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

    // The time of the next render(): the simulation clock decides where
    // time-dynamic entities are, which are available, and how far paths and
    // particles have come; `wallSeconds` (any origin, increasing) drives
    // particle systems that run in real time.
    void setTime(const JulianDate& simulationTime, double wallSeconds);

    // Called before every ground fill is drawn: sets the shadow receiver state
    // (uniforms and the shadow atlas) for the draw that follows.
    void setShadowBinder(std::function<void()> binder);

    // Draws into `view` (depth-tested against what is already there).
    // `windowWidth/Height` are in the units of mouse positions, the
    // framebuffer size in pixels. `scene` says whether to draw on the globe, the
    // flat map or a blend of the two (it must be what the view transform of
    // `view` was set up for); the default is the plain 3D globe.
    void render(bgfx::ViewId view, const GlobeCamera& camera, uint32_t windowWidth, uint32_t windowHeight,
                uint32_t framebufferWidth, uint32_t framebufferHeight, const SceneView& scene = SceneView{});

    // Where an entity is (ECEF): where it was built, or, if it has a
    // time-dynamic position, where it was drawn last frame. Nothing if it is
    // not built.
    std::optional<glm::dvec3> anchorOf(const EntityId& id) const;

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
