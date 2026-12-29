#pragma once

#include <cesium_bgfx/BgfxContext.h>
#include <cesium_bgfx/Clock.h>
#include <cesium_bgfx/EntityManager.h>
#include <cesium_bgfx/GlobeViewerConfig.h>
#include <cesium_bgfx/PostProcessStage.h>
#include <cesium_bgfx/SpatialAnalysis.h>
#include <cesium_bgfx/TilePicker.h>
#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/GlobeCamera.h>
#include <cesium_bgfx/InputController.h>
#include <cesium_bgfx/Window.h>

#include <functional>
#include <memory>
#include <vector>

namespace cesium_bgfx {

// High-level entry point: owns bgfx, the 3D Tiles streaming pipeline, sky,
// camera, input handling and HUD, and draws into a Window that the application
// provides (the library itself uses no windowing library). Minimal use:
//
//     cesium_bgfx::GlobeViewerConfig config;
//     config.source.tilesetUrl = "https://example.com/tileset.json";
//     auto window = std::make_shared<MyWindow>(config.display);   // a Window
//     return cesium_bgfx::GlobeViewer(config, window).run();
//
// For an application-owned loop, call initialize(), then renderFrame() until
// it returns false, then shutdown() (also done by the destructor).
class CESIUM_BGFX_API GlobeViewer {
public:
    // `window` must be created from config.display by the caller (size, title,
    // fullscreen, ...); the viewer keeps it alive and, when display settings
    // change, asks it to apply them (Window::applyDisplay).
    GlobeViewer(GlobeViewerConfig config, std::shared_ptr<Window> window);
    ~GlobeViewer();

    GlobeViewer(const GlobeViewer&) = delete;
    GlobeViewer& operator=(const GlobeViewer&) = delete;

    // Creates all GPU/streaming resources on the window. Returns false (after
    // printing the reason to stderr) on failure.
    bool initialize();

    // Pumps the window's events (Window::pumpEvents) and renders one frame.
    // Returns false once the viewer should close (window closed, Quit action,
    // requestQuit(), or screenshot taken).
    bool renderFrame();

    // initialize() if needed, loop renderFrame(), shutdown().
    // Returns a process exit code: 0 on success, 1 if initialization failed.
    int run();

    // Releases everything. Safe to call more than once.
    void shutdown();

    // Thread- and signal-safe request to leave the loop.
    void requestQuit() noexcept;

    bool isInitialized() const noexcept;
    /// True when depth is reversed (float depth buffer, near -> 1): see BgfxContext::isReversedZ().
    bool usesReversedDepth() const noexcept;
    /// True when rendering into an offscreen back buffer (OffscreenWindow).
    bool isHeadless() const noexcept;
    /// Capabilities and conventions of the active renderer (valid once initialized).
    BackendReport backendReport() const;

    // --- Settings ---------------------------------------------------------
    // Thread safety
    //   Render thread: the thread that calls initialize() and renderFrame()
    //   (bgfx and the window must be used from one thread). initialize(),
    //   renderFrame(), run() and shutdown() belong to it, as does camera().
    //   Any thread: requestQuit(), isInitialized(), config(), cameraView(),
    //   setCameraView() and every setter below.
    //
    // A setter called from another thread queues the change and returns true
    // at once; the render thread applies it at the start of its next frame.
    // Changes queued by several threads combine in order. Called on the render
    // thread between frames, a setter applies immediately and returns whether
    // that worked. Before initialize() (or after shutdown()) a setter just
    // stores the values.
    //
    // Each setter changes only what differs from the current settings:
    //   lighting, camera view, FPS cap, controls ... applied at once
    //   quality: screen-space error, descendant limit ... on the live tileset
    //            MSAA, anisotropy, vsync, fullscreen, size, title ... on the live window
    //            overlay detail ... overlay is re-created
    //   hardware: threads, tile loads, cache budget ... on the live pools
    //             disk cache ... tileset is re-created (tiles reload from the cache)
    //             renderer / GPU ... graphics are restarted (same window)
    //   source: tileset or overlay ... tileset / overlay is re-created
    // If a queued graphics restart fails, renderFrame() returns false.

    // A snapshot of the settings in effect. Queued changes show up once the
    // render thread has applied them. After QualityPreset::Auto or
    // hardware.autoTune it holds the values that were chosen.
    GlobeViewerConfig config() const;

    bool setConfig(const GlobeViewerConfig& config);
    bool setQuality(const QualitySettings& quality);
    bool setQualityPreset(QualityPreset preset);
    bool setHardware(const HardwareSettings& hardware);
    bool setDisplay(const DisplaySettings& display);
    bool setSource(const DataSourceSettings& source);
    bool setLighting(const LightingSettings& lighting);
    bool setScene(const SceneSettings& scene);
    // Keyboard and mouse controls: see ControlSettings. Takes effect on the
    // next frame; a drag in progress is dropped.
    bool setControls(const ControlSettings& controls);
    // Shorthands that change one action of the current controls.
    bool setActionEnabled(ControlAction action, bool enabled);
    bool bindAction(ControlAction action, std::vector<InputBinding> bindings);
    // Arms (or, with an empty path, cancels) a screenshot-and-exit.
    bool setScreenshot(const ScreenshotSettings& screenshot);

    // Camera pose: a snapshot taken at the end of the last frame, and a
    // request applied at the start of the next one. Both work from any thread.
    GlobeCamera::View cameraView() const;
    void setCameraView(const GlobeCamera::View& view);

    // --- Scene modes ------------------------------------------------------------
    // Shows the globe in 3D, as a 2D map or as a Columbus view (2.5D: a flat map
    // with 3D relief, tilting allowed), morphing between them over
    // `morphDurationSeconds` (0 = at once; negative = SceneSettings::
    // morphDurationSeconds). The camera glides into the pose the new mode needs
    // (2D looks straight down). Any thread, like the setters above.
    bool setSceneMode(SceneMode mode, double morphDurationSeconds = -1.0);
    SceneMode sceneMode() const;
    // Progress of a scene mode change in [0, 1]: 0 as it starts, 1 once done
    // (and while none is running). Updated every frame.
    double sceneMorphTime() const;
    // Vertical exaggeration of terrain, tiles and entities (see SceneSettings).
    bool setTerrainExaggeration(double scale, double relativeHeightMeters = 0.0);
    bool setGlobeTranslucency(const GlobeTranslucencySettings& translucency);
    // Lets the camera go below ground and see through the surface (see
    // SceneSettings::undergroundInspection).
    bool setUndergroundInspection(bool enabled);

    // --- Imagery, styling, point clouds and clipping ------------------------------
    // Imagery layers draped on the main tileset (WMS, WMTS, ArcGIS MapServer, OpenStreetMap /
    // XYZ, TMS, ion), bottom to top. Changing a provider re-creates the layers; changing only
    // an appearance (alpha, brightness, contrast, hue, saturation, gamma, split direction,
    // visibility) or the split position applies on the next frame. Works from any thread.
    bool setImagery(const ImagerySettings& imagery);
    bool setImageryLayerAppearance(size_t layerIndex, const ImageryLayerAppearance& appearance);
    // 0 = left edge, 1 = right edge. The user can also drag the divider.
    bool setImagerySplitPosition(float position);
    // Applies a 3D Tiles style (JSON, see Cesium3DTileStyle) to the main tileset. Returns
    // false, with the reason in `error`, for an invalid style; an empty string removes it.
    // Tiles are not reloaded; the lookup texture is rebuilt over the next frames.
    bool setStyle(const std::string& json, std::string* error = nullptr);
    bool setStyleSettings(const TilesetStyleSettings& style);
    bool setPointCloudSettings(const PointCloudSettings& points);
    // --- Visual effects ---------------------------------------------------------
    // Cascaded shadow maps, the ocean, the atmosphere, clouds, night lights and the
    // HDR post-processing chain. Each takes effect on the next frame; what is
    // drawn is also limited by the quality preset (QualitySettings::effects) and
    // by the adaptive quality controller, which sheds effects first when the frame
    // rate drops (AdaptiveQualitySettings::adaptEffects).
    bool setShadowSettings(const ShadowSettings& shadows);
    bool setOceanSettings(const OceanSettings& ocean); // enabling it or the water mask restarts the tileset
    bool setAtmosphereSettings(const AtmosphereSettings& atmosphere);
    bool setCloudSettings(const CloudSettings& clouds);
    bool setNightLightsSettings(const NightLightsSettings& lights);
    bool setPostProcessSettings(const PostProcessSettings& postProcess);
    // Custom post-processing stages, run in the order added after tone mapping
    // (see PostProcessStage). The viewer shares ownership; change a stage's
    // parameters or enable / disable it from any thread.
    void addPostProcessStage(std::shared_ptr<PostProcessStage> stage);
    bool removePostProcessStage(const std::shared_ptr<PostProcessStage>& stage);
    void clearPostProcessStages();

    // --- Spatial analysis -------------------------------------------------------
    /// Terrain shading modes (elevation / slope / aspect ramps and contour lines)
    /// applied to every surface drawn, and a viewshed: the visible and occluded
    /// parts of the surface around an observer (a depth cube rendered from the
    /// observer; 3D scene mode only). Any thread, like the setters above.
    bool setTerrainAnalysis(const TerrainAnalysisSettings& terrain);
    bool setViewshed(const ViewshedSettings& viewshed);
    /// Measurements and line of sight against the tiles drawn last frame. Render
    /// thread only (between frames).
    SpatialAnalysis& analysis() noexcept;
    /// Tests whether `target` is visible from `observer` and shows the result as
    /// entities `<id>/visible` (green) and `<id>/occluded` (red, beyond the
    /// obstruction); a previous result with the same id is replaced. Render thread.
    LineOfSightResult addLineOfSight(
        const LonLatHeight& observer,
        const LonLatHeight& target,
        const std::string& id = "los",
        const LineOfSightStyle& style = {});
    /// Writes the next rendered frame to a PNG (render thread). The file exists
    /// once the frame after next has been rendered.
    void captureFrame(const std::string& pngPath);

    bool setClippingPlanes(const ClippingPlaneCollection& planes);
    bool setClippingPolygons(const ClippingPolygonCollection& polygons);

    // --- Entities and vector data ------------------------------------------
    // Points, lines, polygons, billboards, labels and glTF models placed on the
    // globe, optionally draped onto the loaded terrain / 3D Tiles (see Entity
    // and EntityManager). All of these work from any thread, at any time (the
    // entities are kept across graphics restarts); the render thread picks the
    // changes up at the start of its next frame. GPU resources of removed
    // entities are destroyed then, the rest on shutdown().
    EntityManager& entities() noexcept;
    EntityId addEntity(Entity entity);
    bool removeEntity(const EntityId& id);
    void clearEntities();
    bool setEntityVisible(const EntityId& id, bool visible);
    // Loads a GeoJSON / KML / CZML file (or text) into a layer of entities.
    VectorSourceResult addVectorSource(const VectorSource& source);
    size_t removeVectorSource(const std::string& layerId);
    bool setVectorSourceVisible(const std::string& layerId, bool visible);

    // --- Simulation clock (time-dynamic data) -----------------------------------
    // The clock drives everything that changes with time: entities with
    // sampled positions (CZML), their orientation, availability, paths and
    // particle systems, and, with LightingSettings::sunFromClock, the Sun. It
    // starts paused at J2000; loading CZML with a clock sets and starts it (see
    // VectorSource::applyClock). The render thread advances it once per frame
    // by (real elapsed time) x multiplier, honouring the range.
    //
    // All of these may be called from any thread, at any time, and take effect
    // at once (the clock is internally synchronised; the frame in progress
    // keeps the time it started with).
    Clock& clock() noexcept;
    ClockSettings clockSettings() const;
    void setClockSettings(const ClockSettings& settings);
    JulianDate currentTime() const;
    void setCurrentTime(const JulianDate& time);
    // Simulation seconds per real second: > 0 forward, < 0 backward, 0 paused.
    void setClockMultiplier(double multiplier);
    void setClockRange(ClockRange range);
    void setShouldAnimate(bool animate);

    // --- Tracking -------------------------------------------------------------
    // Makes the camera follow an entity: it flies over to it, then stays on it
    // as it moves (also when it is time-dynamic), keeping its distance, heading
    // and pitch in the entity's local East-North-Up frame. Orbiting (tilt /
    // look drags) and zooming still work around the entity; panning and
    // spinning are off. An empty id or setCameraView() lets go.
    // The id is the one of the entity in the manager (for a loaded file
    // "<layerId>/<id>"). Works before the entity exists or while it is not
    // available (the camera waits). Any thread.
    void setTrackedEntity(const EntityId& id);
    EntityId trackedEntity() const;

    // --- Picking -------------------------------------------------------------
    // The result of the last Pick action (a click, by default). Any thread.
    PickResult lastPick() const;
    // Called on the render thread after every Pick action with what was
    // under the cursor: an entity (PickResult::entityId, its properties in
    // `metadata`) or a tile. Pass an empty function to remove it.
    void setPickCallback(std::function<void(const PickResult&)> callback);
    // Picks at window coordinates: entities first, where they are not hidden
    // by terrain or tiles, else tiles. Render thread, between frames.
    PickResult pick(double mouseX, double mouseY);

    // The live camera and input controller. Render thread only.
    GlobeCamera& camera() noexcept;
    InputController& input() noexcept;

private:
    bool change(const std::function<void(GlobeViewerConfig&)>& mutate);

    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace cesium_bgfx
