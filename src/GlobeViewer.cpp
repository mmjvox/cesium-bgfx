#include <cstdlib>
#include <Cesium3DTilesSelection/Tile.h>
#include <Cesium3DTilesSelection/Tileset.h>
#include <Cesium3DTilesSelection/TilesetExternals.h>
#include <Cesium3DTilesSelection/TilesetOptions.h>
#include <Cesium3DTilesSelection/ViewUpdateResult.h>
#include <CesiumAsync/AsyncSystem.h>
#include <CesiumAsync/CachingAssetAccessor.h>
#include <CesiumAsync/SqliteCache.h>
#include <CesiumCurl/CurlAssetAccessor.h>
#include <CesiumGeospatial/Ellipsoid.h>
#include <CesiumGeospatial/GlobeTransforms.h>
#include <CesiumRasterOverlays/IonRasterOverlay.h>
#include <CesiumRasterOverlays/TileMapServiceRasterOverlay.h>
#include <CesiumUtility/CreditSystem.h>
#include <bgfx/bgfx.h>
#include <cesium_bgfx/AdaptiveQuality.h>
#include <cesium_bgfx/Clock.h>
#include <cesium_bgfx/SampledPositionProperty.h>
#include <cesium_bgfx/SolarEphemeris.h>
#include <cesium_bgfx/BgfxContext.h>
#include <cesium_bgfx/BgfxPrepareRendererResources.h>
#include <cesium_bgfx/EntityPicker.h>
#include <cesium_bgfx/VectorMath.h>
#include "AdvancedRenderer.h"
#include "EffectsPlanner.h"
#include "OceanState.h"
#include "PostProcess.h"
#include "AnalysisRenderer.h"
#include "ShadowRenderer.h"
#include "EntityRenderer.h"
#include "ImageryOverlayFactory.h"
#include "SceneUniforms.h"
#include <cesium_bgfx/SceneMorph.h>
#include <cesium_bgfx/SceneView.h>
#include <cesium_bgfx/HardwareProbe.h>
#include <cesium_bgfx/GlobeViewer.h>
#include <cesium_bgfx/InputController.h>
#include <cesium_bgfx/PostProcessStage.h>
#include <cesium_bgfx/SkyRenderer.h>
#include <cesium_bgfx/ThreadPoolTaskProcessor.h>
#include <cesium_bgfx/TilePicker.h>
#include <cesium_bgfx/Window.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <functional>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <spdlog/spdlog.h>

#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace cesium_bgfx {

namespace {

constexpr double kDegToRad = 3.14159265358979323846 / 180.0;

// Opaque geometry and sky go to the first view; blended geometry goes to a
// second one, drawn afterwards from far to near.
constexpr bgfx::ViewId kMainView  = 0;
constexpr bgfx::ViewId kBlendView = 1;
// Entities (vector data, billboards, labels) go last, depth-tested against the globe.
constexpr bgfx::ViewId kVectorView = 2;

// Set from SIGINT / SIGTERM (GlobeViewerConfig::handleQuitSignals).
std::atomic<bool> gSignalQuit{false};

extern "C" void onQuitSignal(int /*signal*/) { gSignalQuit.store(true); }

// Credits arrive as HTML snippets; reduce them to plain text for the HUD. Logo
// credits are images, so fall back to their alt text.
std::string htmlToText(const std::string& html) {
    std::string text;
    size_t i = 0;
    while (i < html.size()) {
        if (html[i] != '<') {
            text += html[i++];
            continue;
        }
        const size_t end = html.find('>', i);
        if (end == std::string::npos) {
            break;
        }
        const std::string tag = html.substr(i, end - i);
        const size_t alt      = tag.find("alt=\"");
        if (alt != std::string::npos) {
            const size_t start = alt + 5;
            text += tag.substr(start, tag.find('"', start) - start);
        }
        i = end + 1;
    }
    return text;
}

std::string collectCredits(CesiumUtility::CreditSystem& creditSystem) {
    std::string line;
    for (const CesiumUtility::Credit& credit : creditSystem.getSnapshot().currentCredits) {
        const std::string text = htmlToText(creditSystem.getHtml(credit));
        if (!text.empty()) {
            line += (line.empty() ? "" : " | ") + text;
        }
    }
    return line;
}

glm::vec3 computeSunDirectionEcef(const glm::dvec3& cameraPosEcef, double azimuthDeg, double elevationDeg) {
    const double az    = azimuthDeg * kDegToRad;
    const double el    = elevationDeg * kDegToRad;
    const double cosEl = std::cos(el);
    const glm::dvec3 sunEnu(std::sin(az) * cosEl,  // East
                            std::cos(az) * cosEl,  // North
                            std::sin(el));         // Up

    const glm::dmat4 enuToEcef = CesiumGeospatial::GlobeTransforms::eastNorthUpToFixedFrame(
        cameraPosEcef, CesiumGeospatial::Ellipsoid::WGS84);
    const glm::dvec3 sunEcef = glm::normalize(glm::dmat3(enuToEcef) * sunEnu);
    return glm::vec3(sunEcef);
}

// The controls in effect: underground inspection turns collision detection off.
ControlSettings effectiveControls(const GlobeViewerConfig& config) {
    ControlSettings controls = config.controls;
    if (config.scene.undergroundInspection) {
        controls.enableCollisionDetection = false;
    }
    return controls;
}

// Alpha-by-distance as the shader wants it: near, far, alpha at near, alpha at far.
glm::vec4 fadeUniform(const NearFarAlpha& fade) {
    return glm::vec4(static_cast<float>(fade.nearMeters), static_cast<float>(std::max(fade.farMeters, fade.nearMeters + 1e-3)),
                     fade.nearAlpha, fade.farAlpha);
}

void logPickResult(const PickResult& pick) {
    if (!pick.hit) {
        std::printf("[Pick] No hit.\n");
        return;
    }
    std::printf("[Pick] %s | Lat: %.6f deg, Lon: %.6f deg, Height: %.2f m",
                pick.hitGeometry ? "Geometry" : "Ellipsoid", pick.latitudeDeg, pick.longitudeDeg,
                pick.heightMeters);
    if (pick.pTile) {
        std::printf(" | Tile: %p", static_cast<const void*>(pick.pTile));
    }
    if (!pick.entityId.empty()) {
        std::printf(" | Entity: %s (%s)", pick.entityId.c_str(), pick.entityName.c_str());
    }
    if (pick.featureId >= 0) {
        std::printf(" | FeatureID: %lld", static_cast<long long>(pick.featureId));
    }
    std::printf("\n");

    for (const auto& [key, val] : pick.metadata) {
        std::printf("  - %s: %s\n", key.c_str(), val.c_str());
    }
    std::fflush(stdout);
}

}  // namespace

struct GlobeViewer::Impl {
    Impl(GlobeViewerConfig cfg, std::shared_ptr<Window> win)
        : window(std::move(win)),
          config(std::move(cfg)),
          pTaskProcessor(std::make_shared<ThreadPoolTaskProcessor>(config.hardware.workerThreads)),
          asyncSystem(pTaskProcessor) {}

    bool initialize();
    bool renderFrame();
    void shutdown();

    void resolveAuto(GlobeViewerConfig& cfg);
    std::shared_ptr<CesiumAsync::IAssetAccessor> makeAssetAccessor();
    void createTileset();
    void destroyTileset();
    void createOverlay();
    std::vector<ImageryLayerSettings> combinedLayers(const GlobeViewerConfig& cfg) const;
    void refreshAppearances();
    void makeAdaptive();
    void armScreenshot();
    bool hudSupported() const;
    bool apply(GlobeViewerConfig next);
    bool restartGraphics(GlobeViewerConfig next);
    void handleActions();
    void sampleSurface(double deltaTime);
    PickResult pickAt(double mouseX, double mouseY, uint32_t viewportW, uint32_t viewportH);
    PickResult pickAtMap(double mouseX, double mouseY, uint32_t viewportW, uint32_t viewportH);
    SceneView makeSceneView(uint32_t width, uint32_t height) const;
    void startSceneMode(SceneMode mode, double seconds);
    void publishPick(const PickResult& result);

    std::shared_ptr<Window> window;
    GlobeViewerConfig config;
    BgfxContext bgfxContext;
    SkyRenderer skyRenderer;
    // Visual effects: cascaded shadow maps, the HDR post-processing chain, the ocean.
    ShadowRenderer shadows;
    AnalysisRenderer analysisRenderer;
    SpatialAnalysis spatial;
    std::string pendingCapture; // a screenshot to write after the next frame
    PostProcess postProcess;
    OceanState ocean;
    bgfx::ProgramHandle depthProgram = BGFX_INVALID_HANDLE; // eye-depth pre-pass (SSAO, edge detection)
    bgfx::UniformHandle uHdrParams   = BGFX_INVALID_HANDLE;
    std::vector<std::shared_ptr<PostProcessStage>> postStages; // guarded by `mutex`
    EffectsPlan effectsPlan;
    uint32_t frameCounter = 0;
    EntityManager entityManager;
    EntityRenderer entityRenderer;
    // The simulation clock (thread-safe by itself) and what follows from it.
    Clock clock;
    std::chrono::steady_clock::time_point wallStart = std::chrono::steady_clock::now();
    // Entity the camera follows. `trackedShared` is the requested id (guarded
    // by `mutex`); the rest is render-thread state.
    std::string trackedShared;
    bool trackedChanged = false; // guarded by `mutex`
    std::string trackedEntity;
    bool trackNeedsBegin = false;
    std::optional<glm::dvec3> trackedPosition(const std::string& id, const JulianDate& time);
    void handleClockActions(const JulianDate& time);
    void updateTracking(const JulianDate& time);
    std::function<void(const PickResult&)> pickCallback; // guarded by `mutex`
    PickResult sharedLastPick;                           // guarded by `mutex`
    bgfx::ProgramHandle tileProgram      = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uTexColor        = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uTexMR           = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uTexNorm         = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uTexEmis         = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uTexOcc          = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uUvSets          = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uUvSets2         = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uBaseColorFactor = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uPbrFactors      = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uEmissiveFactor  = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uSunDirIntensity = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uSunColorAmbient = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uOverlayFlags    = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uCameraUp        = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uMaterialFlags   = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uMapOffset       = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uGlobeParams     = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uGlobeFade       = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uUndergroundColor = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uUndergroundFade = BGFX_INVALID_HANDLE;
    SceneUniforms sceneUniforms;
    AdvancedRenderer advanced;
    // Index into combinedLayers() of each imagery layer that was created, in overlay order.
    std::vector<size_t> activeLayerSources;

    // Scene mode: the morph between the globe and the flat map, and the map
    // projection. `pendingMorphSeconds` (guarded by `mutex`) is how long the
    // next change of config.scene.mode morphs for (< 0: the configured default).
    SceneMorph morph;
    MapProjection projection;
    double pendingMorphSeconds = -1.0;
    std::atomic<double> morphProgress{1.0};

    std::shared_ptr<ThreadPoolTaskProcessor> pTaskProcessor;
    CesiumAsync::AsyncSystem asyncSystem;
    std::shared_ptr<CesiumAsync::IAssetAccessor> pAssetAccessor;
    std::shared_ptr<BgfxPrepareRendererResources> pRendererResources;
    std::shared_ptr<CesiumUtility::CreditSystem> pCreditSystem;
    std::unique_ptr<Cesium3DTilesSelection::Tileset> tileset;
    GlobeCamera camera;
    InputController input{camera};
    std::unique_ptr<AdaptiveQualityController> adaptiveQuality;

    // Thread safety: the render thread (the one that calls initialize() /
    // renderFrame()) owns bgfx, the window and all state below. Other threads only
    // touch what `mutex` guards: `config` (writes), pendingConfig,
    // pendingView and cameraSnapshot. `lifecycleMutex` keeps initialize() and
    // shutdown() from running while a setter decides what to do.
    std::atomic<bool> initialized{false};
    mutable std::mutex mutex;
    std::mutex lifecycleMutex;
    std::optional<GlobeCamera::View> pendingView;
    GlobeCamera::View cameraSnapshot{};
    std::atomic<std::thread::id> renderThread{};
    std::atomic<bool> inFrame{false};
    std::atomic<bool> quitRequested{false};
    bool homogeneousDepth = true;
    std::chrono::steady_clock::time_point lastFrameTime;

    // Screenshot mode: no HUD; capture after the view has been fully loaded
    // for a run of consecutive frames, then exit a few frames later (bgfx
    // delivers the capture asynchronously).
    bool screenshotMode = false;
    std::chrono::steady_clock::time_point screenshotStart;
    uint32_t settledFrames  = 0;
    int32_t framesUntilExit = -1;
    double nextProgressLog  = 5.0;
    uint64_t framesSinceLog = 0;
    bool loggedRootTile     = false;

    // Settings change requested from inside a frame (hotkeys), applied at the
    // start of the next one.
    std::optional<GlobeViewerConfig> pendingConfig;
    uint32_t windowedWidth  = 0;
    uint32_t windowedHeight = 0;

    PickResult lastPick;
    uint64_t groundVersion = 0;
    double surfaceSampleTimer = 0.0;
    // Last camera position known to be above the surface (for collision sweeps).
    std::optional<glm::dvec3> lastSafePosition;
    std::vector<Cesium3DTilesSelection::Tile::ConstPointer> lastRenderedTiles;
};

// Fills the hardware-dependent parts of `cfg` when quality.autoDetect or
// hardware.autoTune is set. Needs bgfx to be initialized.
void GlobeViewer::Impl::resolveAuto(GlobeViewerConfig& cfg) {
    if (!cfg.quality.autoDetect && !cfg.hardware.autoTune) {
        return;
    }
    const SystemInfo system = HardwareProbe::querySystem();
    const GpuInfo gpu       = HardwareProbe::queryGpu();
    const HardwareRecommendation rec = HardwareProbe::recommend(
        system, gpu, static_cast<uint64_t>(bgfxContext.getWidth()) * bgfxContext.getHeight());
    std::printf("Hardware: %u CPU threads, %.1f GB RAM (%.1f GB free), GPU %s (0x%04x:0x%04x)\n",
                system.cpuThreads, static_cast<double>(system.totalRamBytes) / 1.0e9,
                static_cast<double>(system.availableRamBytes) / 1.0e9, gpu.vendorName.c_str(), gpu.vendorId,
                gpu.deviceId);
    if (cfg.quality.autoDetect) {
        const AdaptiveQualitySettings adaptive = cfg.quality.adaptive;
        cfg.quality                            = QualitySettings::fromPreset(rec.preset);
        cfg.quality.adaptive                   = adaptive;
        static const char* const kNames[]      = {"Low", "Medium", "High", "Ultra", "Auto"};
        std::printf("Auto quality: %s (SSE %.0f, %ux MSAA requested)\n", kNames[static_cast<int>(rec.preset)],
                    cfg.quality.maximumScreenSpaceError, cfg.quality.msaaSamples);
    }
    if (cfg.hardware.autoTune) {
        cfg.hardware.maximumSimultaneousTileLoads = rec.maximumSimultaneousTileLoads;
        cfg.hardware.maximumCachedBytes           = rec.maximumCachedBytes;
        std::printf("Auto tune: %u simultaneous loads, %lld MB tile cache\n", rec.maximumSimultaneousTileLoads,
                    static_cast<long long>(rec.maximumCachedBytes / (1024 * 1024)));
    }
    // The chosen values are now ordinary settings. Clearing the flags keeps a
    // later setHardware() / setQuality() from being overridden again.
    cfg.quality.autoDetect = false;
    cfg.hardware.autoTune  = false;
}

std::shared_ptr<CesiumAsync::IAssetAccessor> GlobeViewer::Impl::makeAssetAccessor() {
    CesiumCurl::CurlAssetAccessorOptions curlOptions{};
    curlOptions.userAgent = "cesium-bgfx/0.2";
    for (const char* caPath :
         {"/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt", "/etc/ssl/cert.pem"}) {
        if (std::filesystem::exists(caPath)) {
            curlOptions.certificateFile = caPath;
            break;
        }
    }
    // An explicit CA bundle (e.g. one an Android app assembles from the system store).
    if (const char* caFile = std::getenv("CESIUM_BGFX_CA_FILE"); caFile && *caFile) {
        curlOptions.certificateFile = caFile;
    }
    std::shared_ptr<CesiumAsync::IAssetAccessor> accessor =
        std::make_shared<CesiumCurl::CurlAssetAccessor>(curlOptions);

    // Optional persistent HTTP cache in front of the network.
    if (config.hardware.diskCache.enabled) {
        std::string cachePath = config.hardware.diskCache.path;
        if (cachePath.empty()) {
            cachePath = (std::filesystem::temp_directory_path() / "cesium-bgfx-cache.db").string();
        }
        try {
            auto pCacheDatabase = std::make_shared<CesiumAsync::SqliteCache>(
                spdlog::default_logger(), cachePath, config.hardware.diskCache.maxItems);
            accessor = std::make_shared<CesiumAsync::CachingAssetAccessor>(spdlog::default_logger(), accessor,
                                                                           pCacheDatabase);
            std::printf("Disk cache: %s\n", cachePath.c_str());
        } catch (const std::exception& e) {
            std::fprintf(stderr, "Warning: disk cache disabled (%s: %s)\n", cachePath.c_str(), e.what());
        }
    }
    return accessor;
}

// The legacy single overlay of DataSourceSettings (if set) is the bottom layer, then ImagerySettings::layers.
std::vector<ImageryLayerSettings> GlobeViewer::Impl::combinedLayers(const GlobeViewerConfig& cfg) const {
    std::vector<ImageryLayerSettings> layers;
    if (cfg.source.overlayIonAssetId > 0) {
        ImageryLayerSettings l;
        l.name                    = "legacy-ion";
        l.provider.type           = ImageryProviderType::Ion;
        l.provider.ionAssetId     = cfg.source.overlayIonAssetId;
        l.provider.ionAccessToken = cfg.source.ionAccessToken;
        layers.push_back(std::move(l));
    } else if (!cfg.source.overlayTmsUrl.empty()) {
        ImageryLayerSettings l;
        l.name          = "legacy-tms";
        l.provider.type = ImageryProviderType::TileMapService;
        l.provider.url  = cfg.source.overlayTmsUrl;
        layers.push_back(std::move(l));
    }
    for (const ImageryLayerSettings& l : cfg.imagery.layers) {
        layers.push_back(l);
    }
    return layers;
}

void GlobeViewer::Impl::refreshAppearances() {
    const std::vector<ImageryLayerSettings> layers = combinedLayers(config);
    std::vector<ImageryLayerAppearance> appearances;
    for (const size_t source : activeLayerSources) {
        if (source < layers.size()) {
            appearances.push_back(layers[source].appearance);
        }
    }
    advanced.setLayerAppearances(std::move(appearances));
}

void GlobeViewer::Impl::createOverlay() {
    activeLayerSources.clear();
    if (!tileset) {
        return;
    }
    CesiumRasterOverlays::RasterOverlayOptions overlayOptions{};
    overlayOptions.maximumScreenSpaceError = config.quality.overlayMaximumScreenSpaceError;
    overlayOptions.maximumTextureSize      = std::min<int32_t>(
        config.quality.overlayMaximumTextureSize, static_cast<int32_t>(bgfx::getCaps()->limits.maxTextureSize));

    const std::vector<ImageryLayerSettings> layers = combinedLayers(config);
    for (size_t i = 0; i < layers.size(); ++i) {
        if (activeLayerSources.size() >= BgfxTileRenderResources::kMaxRasterOverlays) {
            std::fprintf(stderr, "Warning: at most %zu imagery layers are drawn; the rest are ignored.\n",
                         BgfxTileRenderResources::kMaxRasterOverlays);
            break;
        }
        // The name carries the layer's slot to the renderer (see overlayLayerIndex()).
        auto overlay = createRasterOverlay("cbgfx-layer-" + std::to_string(activeLayerSources.size()), layers[i].provider,
                                           config.source.ionAccessToken, overlayOptions);
        if (!overlay) {
            continue;
        }
        std::printf("Attaching imagery layer %zu: %s\n", activeLayerSources.size(),
                    layers[i].name.empty() ? "(unnamed)" : layers[i].name.c_str());
        tileset->getOverlays().add(overlay);
        activeLayerSources.push_back(i);
    }
    refreshAppearances();
}

void GlobeViewer::Impl::createTileset() {
    pAssetAccessor = makeAssetAccessor();
    pCreditSystem  = std::make_shared<CesiumUtility::CreditSystem>();

    Cesium3DTilesSelection::TilesetExternals externals{pAssetAccessor, pRendererResources, asyncSystem,
                                                       pCreditSystem};

    Cesium3DTilesSelection::TilesetOptions tilesetOptions{};
    tilesetOptions.maximumScreenSpaceError      = config.quality.maximumScreenSpaceError;
    tilesetOptions.maximumCachedBytes           = config.hardware.maximumCachedBytes;
    tilesetOptions.maximumSimultaneousTileLoads = config.hardware.maximumSimultaneousTileLoads;
    tilesetOptions.loadingDescendantLimit       = config.quality.loadingDescendantLimit;
    tilesetOptions.forbidHoles                  = config.quality.forbidHoles;
    // Siblings outside the view cost bandwidth without adding detail on screen
    // (CesiumJS does not preload them either).
    tilesetOptions.preloadSiblings = false;
    tilesetOptions.contentOptions.enableWaterMask = config.ocean.enabled && config.ocean.useWaterMask;
    tilesetOptions.contentOptions.ktx2TranscodeTargets =
        cesium_bgfx::BgfxPrepareRendererResources::queryKtx2TranscodeTargets();
    tilesetOptions.loadErrorCallback = [](const Cesium3DTilesSelection::TilesetLoadFailureDetails& details) {
        std::fprintf(stderr, "[Cesium Tileset Load Error] HTTP %d: %s\n", details.statusCode,
                     details.message.c_str());
    };

    // Instantiate the tileset from a URL or Cesium ion.
    if (!config.source.tilesetUrl.empty()) {
        std::printf("Streaming 3D Tileset from URL: %s\n", config.source.tilesetUrl.c_str());
        tileset =
            std::make_unique<Cesium3DTilesSelection::Tileset>(externals, config.source.tilesetUrl, tilesetOptions);
    } else if (!config.source.ionAccessToken.empty()) {
        std::printf("Streaming 3D Tileset from Cesium ion Asset ID: %lld\n",
                    static_cast<long long>(config.source.ionAssetId));
        tileset = std::make_unique<Cesium3DTilesSelection::Tileset>(externals, config.source.ionAssetId,
                                                                    config.source.ionAccessToken, tilesetOptions);
    } else {
        std::printf(
            "Note: No tileset URL or Cesium ion access token supplied.\n"
            "Set source.tilesetUrl or source.ionAccessToken to stream a 3D Tileset.\n");
    }
    loggedRootTile = false;
    createOverlay();
}

void GlobeViewer::Impl::destroyTileset() {
    if (!tileset) {
        return;
    }
    // Release tile references first: they must not outlive the tileset.
    lastRenderedTiles.clear();
    lastPick.pTile         = nullptr;
    auto destructionFuture = tileset->getAsyncDestructionCompleteEvent();
    tileset.reset();
    while (!destructionFuture.isReady()) {
        asyncSystem.dispatchMainThreadTasks();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    pAssetAccessor.reset();
}

// (Re)creates the adaptive controller from the current config.
void GlobeViewer::Impl::makeAdaptive() {
    adaptiveQuality.reset();
    if (!config.quality.adaptive.enabled || !config.screenshot.path.empty()) {
        return;
    }
    double targetFps = config.quality.adaptive.targetFps;
    if (targetFps <= 0.0) {
        targetFps = 60.0;
        if (window && window->refreshRate() > 0.0) {
            targetFps = std::clamp(window->refreshRate(), 30.0, 144.0);
        }
    }
    if (!config.display.vsync && config.display.maxFps > 0) {
        targetFps = std::min(targetFps, static_cast<double>(config.display.maxFps));
    }
    adaptiveQuality = std::make_unique<AdaptiveQualityController>(
        config.quality.adaptive, config.quality.maximumScreenSpaceError, targetFps);
    std::printf("Adaptive quality: target %.0f fps, SSE %.0f-%.0f\n", targetFps,
                config.quality.maximumScreenSpaceError, config.quality.adaptive.maxScreenSpaceError);
}

// bgfx's debug-text HUD cannot be drawn into the headless offscreen target on Qualcomm Adreno (Android):
// the driver crashes creating the HUD's pipeline (vkCreateGraphicsPipelines). The HUD works in a window.
bool GlobeViewer::Impl::hudSupported() const {
    if (!bgfxContext.isHeadless()) {
        return true;
    }
    const bgfx::Caps* caps = bgfx::getCaps();
    return !(caps && caps->vendorId == BGFX_PCI_ID_QUALCOMM);
}

void GlobeViewer::Impl::armScreenshot() {
    screenshotMode  = !config.screenshot.path.empty();
    settledFrames   = 0;
    framesUntilExit = -1;
    nextProgressLog = 5.0;
    framesSinceLog  = 0;
    screenshotStart = std::chrono::steady_clock::now();
    bgfx::setDebug(screenshotMode || !hudSupported() ? BGFX_DEBUG_NONE : BGFX_DEBUG_TEXT);
}

// Applies a complete new configuration to the running viewer, changing only
// what differs. Returns false if the graphics had to be restarted and that
// failed (the viewer is then closed).
bool GlobeViewer::Impl::apply(GlobeViewerConfig next) {
    if (!initialized) {
        std::lock_guard<std::mutex> lock(mutex);
        config = std::move(next);
        return true;
    }
    if (next == config) {
        return true;
    }
    resolveAuto(next);

    // A different renderer or GPU needs a new bgfx instance and window.
    if (next.hardware.rendererType != config.hardware.rendererType ||
        next.hardware.gpuVendorId != config.hardware.gpuVendorId ||
        next.hardware.gpuDeviceId != config.hardware.gpuDeviceId ||
        next.scene.projection != config.scene.projection) {
        // (A new map projection places every tile and entity on the map again.)
        return restartGraphics(std::move(next));
    }

    const GlobeViewerConfig old = config;
    {
        std::lock_guard<std::mutex> lock(mutex);
        config = next;
    }

    // Display.
    if (next.display != old.display) {
        bgfxContext.applyDisplay(next.display);
    }

    // MSAA and anisotropic filtering live in the swap chain.
    if (next.quality.msaaSamples != old.quality.msaaSamples ||
        next.quality.anisotropicFiltering != old.quality.anisotropicFiltering) {
        bgfxContext.reconfigure(next.quality.msaaSamples, next.quality.anisotropicFiltering);
    }

    // CPU threads.
    if (next.hardware.workerThreads != old.hardware.workerThreads) {
        pTaskProcessor->setThreadCount(next.hardware.workerThreads);
    }

    // Disk cache and tileset source need a new tileset; everything else can
    // be changed on the existing one.
    const bool sourceChanged = next.source.tilesetUrl != old.source.tilesetUrl ||
                               next.source.ionAssetId != old.source.ionAssetId ||
                               next.source.ionAccessToken != old.source.ionAccessToken;
    // The terrain's water mask is requested when the tileset is created.
    const bool waterMaskChanged = next.ocean.enabled != old.ocean.enabled || next.ocean.useWaterMask != old.ocean.useWaterMask;
    const bool rebuild       = sourceChanged || next.hardware.diskCache != old.hardware.diskCache || waterMaskChanged;
    bool layersChanged = false;
    {
        const auto before = combinedLayers(old);
        const auto after  = combinedLayers(next);
        layersChanged     = before.size() != after.size();
        for (size_t i = 0; !layersChanged && i < before.size(); ++i) {
            layersChanged = !(before[i].provider == after[i].provider);
        }
    }
    const bool overlayChanged = layersChanged ||
                                next.quality.overlayMaximumScreenSpaceError !=
                                    old.quality.overlayMaximumScreenSpaceError ||
                                next.quality.overlayMaximumTextureSize != old.quality.overlayMaximumTextureSize;
    if (rebuild) {
        destroyTileset();
        createTileset();
    } else if (tileset) {
        auto& options                       = tileset->getOptions();
        options.maximumScreenSpaceError      = next.quality.maximumScreenSpaceError;
        options.loadingDescendantLimit       = next.quality.loadingDescendantLimit;
        options.forbidHoles                  = next.quality.forbidHoles;
        options.maximumSimultaneousTileLoads = next.hardware.maximumSimultaneousTileLoads;
        options.maximumCachedBytes           = next.hardware.maximumCachedBytes;
        if (overlayChanged) {
            std::vector<CesiumUtility::IntrusivePointer<const CesiumRasterOverlays::RasterOverlay>> existing;
            for (auto it = tileset->getOverlays().begin(); it != tileset->getOverlays().end(); ++it) {
                existing.push_back(*it);
            }
            for (const auto& overlay : existing) {
                tileset->getOverlays().remove(overlay);
            }
            createOverlay();
        }
    }

    // Imagery appearance, style, clipping and point clouds take effect without reloading anything.
    advanced.setConfig(next);
    refreshAppearances();

    // Adaptive controller: depends on quality, vsync and the FPS cap.
    if (next.quality != old.quality || next.display.vsync != old.display.vsync ||
        next.display.maxFps != old.display.maxFps || next.screenshot != old.screenshot) {
        makeAdaptive();
    }

    if (next.controls != old.controls || next.scene.undergroundInspection != old.scene.undergroundInspection) {
        input.setSettings(effectiveControls(next));
    }
    if (next.scene.mode != old.scene.mode) {
        double seconds;
        {
            std::lock_guard<std::mutex> lock(mutex);
            seconds             = pendingMorphSeconds;
            pendingMorphSeconds = -1.0;
        }
        startSceneMode(next.scene.mode, seconds < 0.0 ? next.scene.morphDurationSeconds : seconds);
    }
    if (next.camera != old.camera) {
        camera.setTarget(next.camera.longitudeDeg, next.camera.latitudeDeg, next.camera.targetHeight,
                         next.camera.distance, next.camera.headingDeg, next.camera.pitchDeg);
    }
    if (next.screenshot != old.screenshot) {
        armScreenshot();
    }
    if (next.handleQuitSignals && !old.handleQuitSignals) {
        std::signal(SIGINT, onQuitSignal);
        std::signal(SIGTERM, onQuitSignal);
    }
    return true;
}

// How this frame is drawn: where between the globe and the flat map the scene
// is, both cameras' eyes, and the copies of the map a 2D view shows.
SceneView GlobeViewer::Impl::makeSceneView(uint32_t width, uint32_t height) const {
    SceneView scene;
    scene.mode                       = morph.mode();
    scene.projection                 = projection;
    scene.globeBlend                 = morph.globeBlend();
    scene.heightScale                = morph.heightScale();
    scene.exaggeration               = std::max(0.0, config.scene.terrainExaggeration);
    scene.exaggerationRelativeHeight = config.scene.terrainExaggerationRelativeHeight;
    scene.eyeEcef                    = camera.getPositionEcef();
    const GlobeCamera::MapPose pose  = camera.getMapPose();
    scene.eyeMap                     = pose.position;

    const double w = scene.globeBlend;
    scene.nearPlane = w <= 0.0 ? camera.getNearPlane()
                    : w >= 1.0 ? camera.getMapNearPlane()
                               : std::min(camera.getNearPlane(), camera.getMapNearPlane());

    // The 2D map repeats around the world: draw every copy that can be seen.
    scene.wrapOffsets = {0.0};
    if (scene.showsMap() && (morph.mode() == SceneMode::Scene2D || morph.fromMode() == SceneMode::Scene2D)) {
        const double worldWidth = projection.worldWidth();
        const double aspect     = static_cast<double>(std::max(1u, width)) / static_cast<double>(std::max(1u, height));
        const double halfHeight = std::max(1.0, pose.position.z) * std::tan(camera.getVerticalFovRad() * 0.5);
        // The view can be turned, so reach as far as its corners.
        const double reach = std::hypot(halfHeight * aspect, halfHeight) * 1.05;
        const int first    = static_cast<int>(std::floor((pose.position.x - reach + 0.5 * worldWidth) / worldWidth));
        const int last     = static_cast<int>(std::floor((pose.position.x + reach + 0.5 * worldWidth) / worldWidth));
        scene.wrapOffsets.clear();
        for (int k = std::max(first, -4); k <= std::min(last, 4); ++k) {
            scene.wrapOffsets.push_back(static_cast<double>(k) * worldWidth);
        }
        if (scene.wrapOffsets.empty()) {
            scene.wrapOffsets = {0.0};
        }
    }
    return scene;
}

void GlobeViewer::Impl::startSceneMode(SceneMode mode, double seconds) {
    morph.setMode(mode, seconds);
    camera.setSceneMode(mode, seconds);
    morphProgress = morph.morphTime();
}

bool GlobeViewer::Impl::restartGraphics(GlobeViewerConfig next) {
    std::printf("Restarting graphics for the new renderer / GPU...\n");
    const GlobeCamera::View view = camera.getView();
    shutdown();
    {
        std::lock_guard<std::mutex> lock(mutex);
        config = std::move(next);
    }
    if (!initialize()) {
        initialized = false;
        return false;
    }
    initialized = true;
    camera.setView(view);
    return true;
}

bool GlobeViewer::Impl::initialize() {
    // 1. Initialize the bgfx graphics context on the application's window.
    if (!window) {
        std::fprintf(stderr, "GlobeViewer needs a Window.\n");
        return false;
    }
    if (!bgfxContext.init(config, *window)) {
        return false;
    }
    if (config.hardware.rendererType != bgfx::RendererType::Count && bgfx::getRendererType() != config.hardware.rendererType) {
        std::fprintf(stderr, "Warning: %s is unavailable here; using %s instead.\n",
                     bgfx::getRendererName(config.hardware.rendererType),
                     bgfx::getRendererName(bgfx::getRendererType()));
    }

    // Opaque geometry and sky go to the first view; blended geometry goes to a
    // second one, drawn afterwards from far to near.
    bgfx::setViewMode(kBlendView, bgfx::ViewMode::DepthDescending);
    bgfx::setViewMode(kVectorView, bgfx::ViewMode::Sequential);

    // Pick settings for the detected hardware (QualityPreset::Auto / autoTune).
    {
        GlobeViewerConfig resolved = config;
        resolveAuto(resolved);
        std::lock_guard<std::mutex> lock(mutex);
        config = std::move(resolved);
    }
    bgfxContext.reconfigure(config.quality.msaaSamples, config.quality.anisotropicFiltering);

    // 2. Load tile PBR shader program, sky renderer, and uniforms.
    tileProgram = bgfxContext.loadProgram("vs_tile", "fs_tile");
    if (!bgfx::isValid(tileProgram)) {
        std::fprintf(stderr, "Failed to load tile shader program (vs_tile / fs_tile).\n");
        bgfxContext.shutdown();
        return false;
    }

    {
        const BackendReport report = bgfxContext.backendReport();
        for (const std::string& problem : report.problems) {
            std::fprintf(stderr, "Warning: %s on the %s renderer: %s.\n", "limited support", report.rendererName.c_str(),
                         problem.c_str());
        }
    }

    if (!skyRenderer.init(bgfxContext)) {
        std::fprintf(stderr, "Failed to initialize SkyRenderer.\n");
    }
    if (!shadows.init(bgfxContext) || !shadows.supported()) {
        std::fprintf(stderr, "Note: shadow maps are not available on this renderer.\n");
    }
    if (!analysisRenderer.init(bgfxContext) || !bgfx::isValid(analysisRenderer.casterProgram())) {
        std::fprintf(stderr, "Note: the viewshed is not available on this renderer.\n");
    }
    spatial.setSurface(
        [this](double lonDeg, double latDeg) -> std::optional<double> {
            if (lastRenderedTiles.empty()) {
                return std::nullopt;
            }
            constexpr double kTop = 12000.0;
            const auto distance   = TilePicker::castRay(vectormath::toEcef({lonDeg, latDeg, kTop}),
                                                        -vectormath::surfaceNormal(lonDeg, latDeg), lastRenderedTiles);
            return distance ? std::optional<double>(kTop - *distance) : std::nullopt;
        },
        [this](const glm::dvec3& origin, const glm::dvec3& direction) {
            // Visibility: a surface blocks the view from either side.
            return TilePicker::castRay(origin, direction, lastRenderedTiles, true);
        });
    if (!postProcess.init(bgfxContext) || !postProcess.supported()) {
        std::fprintf(stderr, "Note: the HDR post-processing chain is not available on this renderer.\n");
    }
    ocean.init();
    depthProgram = bgfxContext.loadProgram("vs_depth", "fs_shadow");
    uHdrParams   = bgfx::createUniform("u_hdrParams", bgfx::UniformType::Vec4);
    {
        // The shadow cascades are drawn before the scene, whatever their view ids.
        std::array<bgfx::ViewId, AnalysisRenderer::kFirstFaceView + 6> order{};
        size_t n = 0;
        order[n++] = AnalysisRenderer::kClearView;
        for (uint32_t i = 0; i < 6; ++i) {
            order[n++] = AnalysisRenderer::faceView(i);
        }
        order[n++] = ShadowRenderer::kClearView;
        for (uint32_t i = 0; i < 4; ++i) {
            order[n++] = ShadowRenderer::cascadeView(i);
        }
        for (bgfx::ViewId v = 0; v <= PostProcess::kOverlayView; ++v) {
            if (v < ShadowRenderer::kClearView || v > ShadowRenderer::cascadeView(3)) {
                order[n++] = v;
            }
        }
        bgfx::setViewOrder(0, static_cast<uint16_t>(n), order.data());
    }

    uTexColor = bgfx::createUniform("s_texColor", bgfx::UniformType::Sampler);
    uTexMR    = bgfx::createUniform("s_texMetallicRoughness", bgfx::UniformType::Sampler);
    uTexNorm  = bgfx::createUniform("s_texNormal", bgfx::UniformType::Sampler);
    uTexEmis  = bgfx::createUniform("s_texEmissive", bgfx::UniformType::Sampler);
    uTexOcc   = bgfx::createUniform("s_texOcclusion", bgfx::UniformType::Sampler);
    uUvSets   = bgfx::createUniform("u_uvSets", bgfx::UniformType::Vec4);
    uUvSets2  = bgfx::createUniform("u_uvSets2", bgfx::UniformType::Vec4);

    uBaseColorFactor = bgfx::createUniform("u_baseColorFactor", bgfx::UniformType::Vec4);
    uPbrFactors      = bgfx::createUniform("u_pbrFactors", bgfx::UniformType::Vec4);
    uEmissiveFactor  = bgfx::createUniform("u_emissiveFactor", bgfx::UniformType::Vec4);
    uSunDirIntensity = bgfx::createUniform("u_sunDirIntensity", bgfx::UniformType::Vec4);
    uSunColorAmbient = bgfx::createUniform("u_sunColorAmbient", bgfx::UniformType::Vec4);
    uOverlayFlags    = bgfx::createUniform("u_overlayFlags", bgfx::UniformType::Vec4);
    uCameraUp        = bgfx::createUniform("u_cameraUp", bgfx::UniformType::Vec4);
    uMaterialFlags   = bgfx::createUniform("u_materialFlags", bgfx::UniformType::Vec4);
    uMapOffset       = bgfx::createUniform("u_mapOffset", bgfx::UniformType::Vec4);
    uGlobeParams     = bgfx::createUniform("u_globeParams", bgfx::UniformType::Vec4);
    uGlobeFade       = bgfx::createUniform("u_globeFade", bgfx::UniformType::Vec4);
    uUndergroundColor = bgfx::createUniform("u_undergroundColor", bgfx::UniformType::Vec4);
    uUndergroundFade = bgfx::createUniform("u_undergroundFade", bgfx::UniformType::Vec4);
    sceneUniforms.create();

    // 3. GPU resources for tile content, then the tileset itself.
    projection = MapProjection(config.scene.projection);
    pRendererResources = std::make_shared<BgfxPrepareRendererResources>();
    pRendererResources->setMapProjection(projection);
    pRendererResources->initGpuResources();
    if (!entityRenderer.init(bgfxContext, *pRendererResources, asyncSystem, config.vector.fontPath)) {
        std::fprintf(stderr, "Entities will not be drawn (vector renderer failed to initialize).\n");
    }
    if (!advanced.init(bgfxContext)) {
        std::fprintf(stderr, "Warning: advanced rendering (styles, clipping, point clouds) failed to initialize.\n");
    }
    advanced.setConfig(config);
    entityRenderer.setShadowBinder([this]() { shadows.bindReceiver(pRendererResources->getFallbackWhiteTexture()); });
    createTileset();

    // 5. Set up double-precision WGS84 globe camera.
    camera.setMapProjection(projection);
    camera.setSceneMode(config.scene.mode, 0.0);
    morph         = SceneMorph(config.scene.mode);
    morphProgress = 1.0;
    camera.setTarget(config.camera.longitudeDeg, config.camera.latitudeDeg, config.camera.targetHeight,
                     config.camera.distance, config.camera.headingDeg, config.camera.pitchDeg);
    input.setSettings(effectiveControls(config));
    input.setPointerHook([this](InputController::PointerEvent e, double x, double y) {
        return advanced.onPointer(static_cast<int>(e), x, y);
    });

    makeAdaptive();

    homogeneousDepth = bgfx::getCaps()->homogeneousDepth;
    lastFrameTime    = std::chrono::steady_clock::now();

    // Screenshot mode: no HUD; capture after the view has been fully loaded for
    // a run of consecutive frames, then exit two frames later (bgfx delivers
    // the capture asynchronously).
    screenshotMode = !config.screenshot.path.empty();
    if (screenshotMode) {
        bgfx::setDebug(BGFX_DEBUG_NONE);
    }
    screenshotStart = std::chrono::steady_clock::now();
    return true;
}

// Settings toggles bound to keys (see ControlSettings); each fires once per press.
void GlobeViewer::Impl::handleActions() {
    // Scene mode keys: morph over the configured duration.
    for (const auto& [action, mode] : {std::pair{ControlAction::SceneMode3D, SceneMode::Scene3D},
                                       std::pair{ControlAction::SceneMode2D, SceneMode::Scene2D},
                                       std::pair{ControlAction::SceneModeColumbus, SceneMode::ColumbusView}}) {
        if (input.consume(action)) {
            std::lock_guard<std::mutex> lock(mutex);
            GlobeViewerConfig next = pendingConfig ? *pendingConfig : config;
            if (next.scene.mode != mode) {
                next.scene.mode     = mode;
                pendingMorphSeconds = -1.0;
                pendingConfig       = std::move(next);
            }
        }
    }
    const bool fKey = input.consume(ControlAction::ToggleFullscreen);
    const bool vKey = input.consume(ControlAction::ToggleVsync);
    const bool cKey = input.consume(ControlAction::ToggleDiskCache);
    const bool k0   = input.consume(ControlAction::QualityAuto);
    const bool k1   = input.consume(ControlAction::QualityLow);
    const bool k2   = input.consume(ControlAction::QualityMedium);
    const bool k3   = input.consume(ControlAction::QualityHigh);
    const bool k4   = input.consume(ControlAction::QualityUltra);
    if (!(fKey || vKey || cKey || k0 || k1 || k2 || k3 || k4)) {
        return;
    }

    GlobeViewerConfig next;
    bool changed;
    {
        std::lock_guard<std::mutex> lock(mutex);
        next    = pendingConfig ? *pendingConfig : config;
        changed = pendingConfig.has_value();
    }
    if (fKey) {
        if (!next.display.fullscreen) {
            // Remember the windowed size; fullscreen uses the native resolution.
            windowedWidth  = next.display.width;
            windowedHeight = next.display.height;
            next.display.width  = 0;
            next.display.height = 0;
        } else {
            next.display.width  = windowedWidth != 0 ? windowedWidth : 1920;
            next.display.height = windowedHeight != 0 ? windowedHeight : 1080;
        }
        next.display.fullscreen = !next.display.fullscreen;
        changed                 = true;
    }
    if (vKey) {
        next.display.vsync = !next.display.vsync;
        changed            = true;
    }
    if (cKey) {
        next.hardware.diskCache.enabled = !next.hardware.diskCache.enabled;
        changed                         = true;
    }
    const struct {
        bool pressed;
        QualityPreset preset;
    } presets[] = {{k0, QualityPreset::Auto}, {k1, QualityPreset::Low},   {k2, QualityPreset::Medium},
                   {k3, QualityPreset::High}, {k4, QualityPreset::Ultra}};
    for (const auto& entry : presets) {
        if (entry.pressed) {
            // Keep the hardware auto-tune choice made at start-up for Auto only.
            next.applyQualityPreset(entry.preset);
            changed = true;
        }
    }
    if (changed) {
        std::lock_guard<std::mutex> lock(mutex);
        pendingConfig = std::move(next);
    }
}

// Tells the camera where the surface is, from the tiles on screen: its height
// around the view centre (for grabbing and zooming toward a pixel) and straight
// below it (for collision detection). A few times a second is plenty.
void GlobeViewer::Impl::sampleSurface(double deltaTime) {
    surfaceSampleTimer += deltaTime;
    if (surfaceSampleTimer < 0.1) {
        return;
    }
    surfaceSampleTimer = 0.0;

    const auto& ellipsoid = CesiumGeospatial::Ellipsoid::WGS84;
    const ControlSettings& controls = input.settings();
    // On the flat map the camera is where the map position unprojects to; the
    // look-at point and the camera's pose in 3D are only an approximation of it.
    const SceneMode mode        = camera.getSceneMode();
    const bool flat             = mode != SceneMode::Scene3D;
    const double altitude       = flat ? camera.getMapAltitudeMeters() : camera.getAltitudeMeters();
    const glm::dvec3 position   = camera.getPositionEcef();
    // What is drawn is the exaggerated terrain: the camera has to keep above that.
    const SceneView exaggeration = [&] {
        SceneView v;
        v.exaggeration               = std::max(0.0, config.scene.terrainExaggeration);
        v.exaggerationRelativeHeight = config.scene.terrainExaggerationRelativeHeight;
        return v;
    }();

    if (lastRenderedTiles.empty()) {
        camera.setSurfaceHeightBelow(std::nullopt);
        lastSafePosition.reset();
        return;
    }

    // Terrain is a rounding error from far away.
    if (altitude > 200000.0 || mode == SceneMode::Scene2D) {
        camera.setGroundHeight(0.0);
    } else if (const auto distance = TilePicker::castRay(position, camera.getForwardEcef(), lastRenderedTiles)) {
        if (const auto carto = ellipsoid.cartesianToCartographic(position + camera.getForwardEcef() * *distance)) {
            camera.setGroundHeight(exaggeration.exaggerate(carto->height));
        }
    }

    // The surface below is also needed to tell whether the camera is underground.
    const bool wantsBelow = config.scene.globeTranslucency.blended();
    camera.setSurfaceHeightBelow(std::nullopt);
    const bool collides = controls.enabled && controls.enableCollisionDetection && altitude < controls.collisionCheckHeight;
    if (mode == SceneMode::Scene2D || !((collides || wantsBelow) && altitude < controls.collisionCheckHeight)) {
        lastSafePosition.reset();
        return;
    }

    // 1. Sweep from the last position known to be above the surface to where the
    //    camera is now. The camera can move further than the downward probe
    //    below reaches between two samples (fast flight, steep slopes); if it
    //    went through the surface, put it back just before it. Longer jumps are
    //    teleports (fly-to, set view), not movement through the terrain.
    constexpr double kMaxSweepMeters = 5000.0;
    glm::dvec3 current = position;
    if (flat) {
        // The camera's place on the map, as a point above the globe.
        const CesiumGeospatial::Cartographic eye = camera.getEyeCartographic();
        current = ellipsoid.cartographicToCartesian(eye);
        lastSafePosition.reset();
    }
    if (lastSafePosition && collides) {
        const glm::dvec3 delta = current - *lastSafePosition;
        const double length    = glm::length(delta);
        if (length > kMaxSweepMeters) {
            lastSafePosition.reset();
        } else if (length > 1e-3) {
            const glm::dvec3 direction = delta / length;
            const auto hit             = TilePicker::castRay(*lastSafePosition, direction, lastRenderedTiles);
            if (hit && *hit < length) {
                const double back = std::max(0.0, *hit - controls.collisionClearance);
                camera.translate(*lastSafePosition + direction * back - current);
                current = camera.getPositionEcef();
            }
        }
    }

    // 2. Height of the surface straight below. Look down from above the camera,
    //    so a camera already under the surface is found too; if it is buried
    //    deeper than that, look down from above the highest terrain instead.
    //    No height is assumed for the ground, so places below sea level (the Dead
    //    Sea, ocean trenches with bathymetry) work like any other.
    const auto currentCarto = ellipsoid.cartesianToCartographic(current);
    const glm::dvec3 up     = ellipsoid.geodeticSurfaceNormal(current);
    const double probe      = 100.0 + 0.2 * altitude;
    std::optional<double> surfaceHeight;
    auto probeFrom = [&](const glm::dvec3& start) {
        if (const auto distance = TilePicker::castRay(start, -up, lastRenderedTiles)) {
            if (const auto carto = ellipsoid.cartesianToCartographic(start - up * *distance)) {
                surfaceHeight = carto->height;
            }
        }
    };
    probeFrom(current + up * probe);
    constexpr double kTerrainTop = 12000.0;
    if (!surfaceHeight && currentCarto && currentCarto->height < kTerrainTop) {
        probeFrom(ellipsoid.cartographicToCartesian(
            CesiumGeospatial::Cartographic(currentCarto->longitude, currentCarto->latitude, kTerrainTop)));
    }
    camera.setSurfaceHeightBelow(surfaceHeight ? std::optional<double>(exaggeration.exaggerate(*surfaceHeight))
                                               : std::nullopt);

    // The position is safe to come back to when it is above the surface (or the
    // surface is unknown).
    if (!flat && (!surfaceHeight ||
                  (currentCarto && currentCarto->height >= exaggeration.exaggerate(*surfaceHeight) + 0.5 * controls.collisionClearance))) {
        lastSafePosition = current;
    }
}

void GlobeViewer::Impl::handleClockActions(const JulianDate&) {
    if (input.consume(ControlAction::ClockTogglePlay)) {
        clock.setShouldAnimate(!clock.shouldAnimate());
    }
    if (input.consume(ControlAction::ClockFaster)) {
        const double m = clock.multiplier();
        clock.setMultiplier(std::abs(m) < 1e-9 ? 1.0 : std::clamp(m * 2.0, -1.0e7, 1.0e7));
    }
    if (input.consume(ControlAction::ClockSlower)) {
        const double m = clock.multiplier();
        clock.setMultiplier(std::abs(m) < 1e-9 ? 1.0 : (std::abs(m) < 1e-3 ? m : m * 0.5));
    }
    if (input.consume(ControlAction::ClockReverse)) {
        const double m = clock.multiplier();
        clock.setMultiplier(std::abs(m) < 1e-9 ? -1.0 : -m);
    }
    if (input.consume(ControlAction::ToggleTracking)) {
        std::lock_guard<std::mutex> lock(mutex);
        trackedShared  = !trackedShared.empty() ? std::string() : lastPick.entityId;
        trackedChanged = true;
    }
}

// Where an entity is at `time`: its time-dynamic position, else where it was
// built (ground-clamped heights included).
std::optional<glm::dvec3> GlobeViewer::Impl::trackedPosition(const std::string& id, const JulianDate& time) {
    const std::shared_ptr<const Entity> entity = entityManager.findEntity(id);
    if (!entity || !entity->availabilityIntervals.isAvailableAt(time)) {
        return std::nullopt;
    }
    if (entity->positionProperty) {
        return entity->positionProperty->evaluateEcefSeconds(time.secondsDifference(entity->positionProperty->epoch()));
    }
    if (const auto anchor = entityRenderer.anchorOf(id)) {
        return anchor;
    }
    return vectormath::toEcef(entity->position.value);
}

void GlobeViewer::Impl::updateTracking(const JulianDate& time) {
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (trackedChanged) {
            trackedChanged = false;
            trackedEntity  = trackedShared;
            trackNeedsBegin = !trackedEntity.empty();
            if (trackedEntity.empty()) {
                camera.endTracking();
            }
        }
    }
    if (trackedEntity.empty()) {
        return;
    }
    if (const auto position = trackedPosition(trackedEntity, time)) {
        if (trackNeedsBegin || !camera.isTracking()) {
            camera.beginTracking(*position, 2.0);
            trackNeedsBegin = false;
        } else {
            camera.updateTracking(*position);
        }
    }
}

bool GlobeViewer::Impl::renderFrame() {
    if (gSignalQuit.load() || quitRequested.load()) {
        return false;
    }
    // Settings queued by other threads (or hotkeys) are applied here, on the
    // render thread, where bgfx and the window may be used.
    {
        std::optional<GlobeViewerConfig> queuedConfig;
        std::optional<GlobeCamera::View> queuedView;
        {
            std::lock_guard<std::mutex> lock(mutex);
            queuedConfig.swap(pendingConfig);
            queuedView.swap(pendingView);
        }
        if (queuedConfig && !apply(std::move(*queuedConfig))) {
            return false;
        }
        if (queuedView) {
            camera.setView(*queuedView);
            // An explicit camera pose lets go of a tracked entity.
            std::lock_guard<std::mutex> lock(mutex);
            if (!trackedShared.empty()) {
                trackedShared.clear();
                trackedChanged = true;
            }
        }
    }
    // Window events go to the input controller (and tell us about a close).
    if (!window->pumpEvents(input)) {
        return false;
    }

    // Cursor positions are in window coordinates, which differ from
    // framebuffer pixels on scaled (HiDPI) displays.
    const WindowSize windowSize = window->size();
    const uint32_t viewportW    = std::max(1u, windowSize.width);
    const uint32_t viewportH    = std::max(1u, windowSize.height);
    input.setViewport(viewportW, viewportH);

    if (input.consume(ControlAction::Quit)) {
        return false;
    }
    handleActions();

    const auto now         = std::chrono::steady_clock::now();
    const double deltaTime = std::chrono::duration<double>(now - lastFrameTime).count();
    lastFrameTime          = now;

    // Interactive sun controls
    {
        std::lock_guard<std::mutex> sunLock(mutex);
        if (input.isActive(ControlAction::SunAzimuthDecrease)) {
            config.lighting.sunAzimuthDeg -= 45.0 * deltaTime;
        }
        if (input.isActive(ControlAction::SunAzimuthIncrease)) {
            config.lighting.sunAzimuthDeg += 45.0 * deltaTime;
        }
        if (input.isActive(ControlAction::SunElevationDecrease)) {
            config.lighting.sunElevationDeg = std::max(2.0, config.lighting.sunElevationDeg - 30.0 * deltaTime);
        }
        if (input.isActive(ControlAction::SunElevationIncrease)) {
            config.lighting.sunElevationDeg = std::min(89.0, config.lighting.sunElevationDeg + 30.0 * deltaTime);
        }
    }

    if (advanced.splitDirty()) {
        std::lock_guard<std::mutex> splitLock(mutex);
        config.imagery.splitPosition = advanced.splitPosition();
    }

    bgfxContext.handleResizeIfNeeded();
    if (bgfxContext.isHeadless()) {
        // Views that draw "to the screen" go to the offscreen target (passes that render
        // elsewhere set their own frame buffer after this).
        for (bgfx::ViewId v = 0; v <= PostProcess::kOverlayView; ++v) {
            bgfx::setViewFrameBuffer(v, bgfxContext.outputTarget());
        }
    }
    const uint32_t width  = bgfxContext.getWidth();
    const uint32_t height = bgfxContext.getHeight();

    // Simulation time for this frame. A long stall (start-up, a breakpoint)
    // must not make the clock jump.
    const JulianDate simTime = clock.tick(std::min(deltaTime, 0.5));
    const double wallSeconds = std::chrono::duration<double>(now - wallStart).count();
    handleClockActions(simTime);
    updateTracking(simTime);

    morph.update(deltaTime);
    morphProgress = morph.morphTime();

    input.update(deltaTime);
    sampleSurface(deltaTime);

    if (input.consume(ControlAction::Pick)) {
        lastPick = pickAt(input.cursorX(), input.cursorY(), viewportW, viewportH);
        logPickResult(lastPick);
        publishPick(lastPick);
    }
    if (input.consume(ControlAction::FlyTo)) {
        const PickResult hit =
            TilePicker::pick(camera, input.cursorX(), input.cursorY(), viewportW, viewportH, lastRenderedTiles);
        if (hit.hit) {
            // Centre on the point and move closer to it.
            GlobeCamera::View view = camera.getView();
            view.longitudeDeg       = hit.longitudeDeg;
            view.latitudeDeg        = hit.latitudeDeg;
            view.targetHeightMeters = hit.heightMeters;
            view.distanceMeters     = std::min(view.distanceMeters, std::max(view.distanceMeters * 0.4, 50.0));
            camera.setGroundHeight(hit.heightMeters);
            camera.flyTo(view, input.settings().flyToDuration);
        }
    }

    // Compute sun direction in ECEF around camera's local ENU frame.
    const glm::vec3 sunDirEcef =
        config.lighting.sunFromClock
            ? glm::vec3(sunDirectionEcef(simTime))
            : computeSunDirectionEcef(camera.getPositionEcef(), config.lighting.sunAzimuthDeg, config.lighting.sunElevationDeg);
    const glm::vec4 sunDirIntensity(sunDirEcef, config.lighting.sunIntensity);
    const glm::vec4 sunColorAmbient(1.0f, 0.96f, 0.90f, config.lighting.ambientStrength);
    const glm::vec4 camLocalUp(glm::vec3(camera.getLocalUpEcef()), 0.0f);

    // Where between the globe and the flat map this frame is (see SceneView).
    const SceneView scene = makeSceneView(width, height);
    const double blend    = scene.globeBlend;

    // Set RTE view (eye at origin) and altitude-adaptive perspective projection.
    // Between the globe and the map the camera turns from one pose to the other;
    // positions are relative to the eye in both, so blending them blends eyes.
    glm::mat4 viewRte = camera.getViewMatrixRte();
    glm::mat4 proj    = camera.getProjectionMatrix(width, height, homogeneousDepth, bgfxContext.isReversedZ());
    if (blend > 0.0) {
        const GlobeCamera::MapPose pose = camera.getMapPose();
        const auto cameraToWorld        = [](const glm::dvec3& forward, const glm::dvec3& up) {
            const glm::dvec3 right = glm::normalize(glm::cross(forward, up));
            return glm::dmat3(right, glm::cross(right, forward), -forward);
        };
        const glm::dquat qMap =
            glm::quat_cast(cameraToWorld(mapToRenderAxes(pose.forward), mapToRenderAxes(pose.up)));
        glm::dquat q = qMap;
        if (blend < 1.0) {
            const glm::dquat qGlobe = glm::quat_cast(cameraToWorld(camera.getForwardEcef(), camera.getUpEcef()));
            q                       = glm::slerp(qGlobe, qMap, blend);
        }
        viewRte = glm::mat4(glm::dmat4(glm::transpose(glm::mat3_cast(q))));

        const double aspect = static_cast<double>(width) / static_cast<double>(std::max(1u, height));
        const double nearP  = blend >= 1.0 ? camera.getMapNearPlane() : std::min(camera.getNearPlane(), camera.getMapNearPlane());
        const double farP   = blend >= 1.0 ? camera.getMapFarPlane() : std::max(camera.getFarPlane(), camera.getMapFarPlane());
        proj = glm::mat4(GlobeCamera::makePerspective(camera.getVerticalFovRad(), aspect, nearP, farP,
                                                      homogeneousDepth, bgfxContext.isReversedZ()));
    }
    for (const bgfx::ViewId view : {kMainView, kBlendView, kVectorView, SkyRenderer::kCloudView}) {
        bgfx::setViewTransform(view, glm::value_ptr(viewRte), glm::value_ptr(proj));
        bgfx::setViewRect(view, 0, 0, static_cast<uint16_t>(width), static_cast<uint16_t>(height));
    }
    bgfx::touch(kMainView);

    // --- Visual effects of this frame: what the config asks for, the quality
    // preset allows and the adaptive controller has not shed.
    std::vector<std::shared_ptr<PostProcessStage>> customStages;
    {
        std::lock_guard<std::mutex> stageLock(mutex);
        customStages = postStages;
    }
    EffectsContext fxContext;
    fxContext.globeOnly            = blend <= 0.0 && camera.getSceneMode() == SceneMode::Scene3D;
    fxContext.cameraAltitude       = camera.getAltitudeMeters();
    fxContext.postProcessSupported = postProcess.supported();
    for (const auto& stage : customStages) {
        fxContext.customStageNeedsDepth = fxContext.customStageNeedsDepth || (stage && stage->enabled() && stage->usesDepth());
    }
    if (adaptiveQuality) {
        adaptiveQuality->setEffectsAdaptive(planEffects(config, fxContext).anySheddable());
        fxContext.adaptiveLevel = adaptiveQuality->effectsLevel();
    }
    effectsPlan = planEffects(config, fxContext);

    PostProcess::Frame postFrame;
    postFrame.width          = width;
    postFrame.height         = height;
    postFrame.view           = viewRte;
    postFrame.proj           = proj;
    postFrame.verticalFovRad = camera.getVerticalFovRad();
    postFrame.seconds        = wallSeconds;
    postFrame.frameIndex     = frameCounter++;
    const std::vector<bgfx::ViewId> sceneViews = {kMainView, kBlendView, kVectorView, AdvancedRenderer::kEdlView,
                                                  SkyRenderer::kCloudView};
    postProcess.beginFrame(effectsPlan, config.postProcess, customStages, postFrame, sceneViews, kMainView);
    if (!postProcess.active()) {
        postProcess.releaseSceneViews(sceneViews);
    }
    const glm::vec4 hdrParams = postProcess.hdrParams();
    bgfx::setUniform(uHdrParams, glm::value_ptr(hdrParams));

    {
        CascadeFitInput fit;
        fit.eyeEcef        = camera.getPositionEcef();
        fit.forward        = camera.getForwardEcef();
        fit.right          = camera.getRightEcef();
        fit.up             = camera.getUpEcef();
        fit.verticalFovRad = camera.getVerticalFovRad();
        fit.aspect         = static_cast<double>(width) / static_cast<double>(std::max(1u, height));
        fit.nearPlane      = camera.getNearPlane();
        fit.farPlane       = camera.getFarPlane();
        fit.toSun          = glm::dvec3(sunDirEcef);
        shadows.beginFrame(effectsPlan, config.shadows, fit);
    }
    {
        analysisRenderer.setTerrain(config.terrainAnalysis);
        analysisRenderer.setViewshed(config.viewshed);
        std::optional<glm::dvec3> observer;
        if (config.viewshed.enabled && camera.getSceneMode() == SceneMode::Scene3D) {
            LonLatHeight o = config.viewshed.observer;
            if (config.viewshed.observerRelativeToGround) {
                if (const auto h = spatial.surfaceHeight(o.lonDeg, o.latDeg)) {
                    o.heightMeters += *h;
                }
            }
            observer = vectormath::toEcef(o);
        }
        analysisRenderer.beginFrame(camera.getPositionEcef(), observer);
    }
    {
        AtmosphereFrame atmosphere;
        atmosphere.physical           = effectsPlan.physicalAtmosphere;
        atmosphere.atmosphere         = config.atmosphere;
        atmosphere.clouds             = effectsPlan.clouds;
        atmosphere.cloudShadows       = effectsPlan.cloudShadows;
        atmosphere.cloudSettings      = config.clouds;
        atmosphere.cloudWindSeconds   = wallSeconds;
        atmosphere.nightLights        = effectsPlan.nightLights;
        atmosphere.nightLightSettings = config.nightLights;
        skyRenderer.setFrame(atmosphere, camera, sunDirEcef);
        ocean.beginFrame(config.ocean, effectsPlan.ocean, camera.getPositionEcef(), wallSeconds);
    }
    {
        AdvancedFrame af;
        af.eyeEcef          = camera.getPositionEcef();
        af.width            = width;
        af.height           = height;
        af.verticalFovRad   = camera.getVerticalFovRad();
        af.view             = viewRte;
        af.proj             = proj;
        af.homogeneousDepth = homogeneousDepth;
        af.windowWidth      = viewportW;
        advanced.beginFrame(af);
    }

    // Render procedural sky dome & horizon glow first (depth write off).
    // (The sky is the globe's: there is none above a flat map.)
    if (blend <= 0.0) {
        skyRenderer.render(kMainView, camera, width, height, sunDirEcef);
    }

    uint32_t renderedTiles = 0;
    uint32_t drawCalls     = 0;

    // Draws one tile's (or standalone model's) primitives with the PBR program.
    const glm::dvec3 camPosEcef         = camera.getPositionEcef();
    const bgfx::TextureHandle whiteTex  = pRendererResources->getFallbackWhiteTexture();
    const bgfx::TextureHandle normalTex = pRendererResources->getFallbackNormalTexture();
    // The globe's own tiles may be drawn translucent / double-sided (see
    // GlobeTranslucencySettings); standalone models never are.
    const GlobeTranslucencySettings& translucency = config.scene.globeTranslucency;
    const bool blendGlobe                         = translucency.blended();
    const glm::vec4 globeFade                     = fadeUniform(translucency.alphaByDistance);
    const glm::vec4 undergroundFade               = fadeUniform(translucency.undergroundAlphaByDistance);
    const glm::vec4 undergroundColor(translucency.undergroundColor[0], translucency.undergroundColor[1],
                                     translucency.undergroundColor[2], translucency.undergroundColor[3]);
    const bool cameraUnderground = camera.isUnderground();
    const auto& ellipsoid        = CesiumGeospatial::Ellipsoid::WGS84;

    // A standalone model is one rigid object: on the map it keeps its shape and
    // its orientation relative to the local East-North-Up frame.
    const auto rigidMapModel = [&](const glm::dmat4& modelToEcef, double wrap) {
        const glm::dvec3 origin(modelToEcef[3]);
        const glm::dvec3 map = projection.projectEcef(origin);
        const glm::dmat4 enu = CesiumGeospatial::GlobeTransforms::eastNorthUpToFixedFrame(origin, ellipsoid);
        const glm::dmat3 enuBasis(glm::normalize(glm::dvec3(enu[0])), glm::normalize(glm::dvec3(enu[1])),
                                  glm::normalize(glm::dvec3(enu[2])));
        const glm::dmat3 local = glm::transpose(enuBasis) * glm::dmat3(modelToEcef);
        // East, north and up are the renderer's Y, Z and X.
        const glm::dmat3 mapBasis(glm::dvec3(0.0, 1.0, 0.0), glm::dvec3(0.0, 0.0, 1.0), glm::dvec3(1.0, 0.0, 0.0));
        const glm::dmat3 rotation = mapBasis * local;
        glm::dmat4 out(rotation);
        out[3] = glm::dvec4(scene.exaggerate(map.z) * scene.heightScale - scene.eyeMap.z,
                            map.x + wrap - scene.eyeMap.x, map.y - scene.eyeMap.y, 1.0);
        return out;
    };

    const auto drawResources = [&](const BgfxTileRenderResources* pResources, bool isModel) {
        const glm::vec4 ovFlags(0.0f, 0.0f, static_cast<float>(camera.getAltitudeMeters()), config.lighting.fogDensity);

        auto resolveTex = [&](int32_t idx, bgfx::TextureHandle fallback) {
            if (idx >= 0 && static_cast<size_t>(idx) < pResources->textures.size() &&
                bgfx::isValid(pResources->textures[static_cast<size_t>(idx)])) {
                return pResources->textures[static_cast<size_t>(idx)];
            }
            return fallback;
        };

        const bool globeSurface = !isModel;
        const bool blended      = globeSurface && blendGlobe;
        // Draw the map once per visible copy of the world.
        const std::vector<double> single{0.0};
        const std::vector<double>& wraps = scene.showsMap() ? scene.wrapOffsets : single;

        for (const cesium_bgfx::BgfxPrimitiveRenderResource& prim : pResources->primitives) {
            if (!bgfx::isValid(prim.vbh) || !bgfx::isValid(prim.mapVbh)) {
                continue;
            }

            // Relative-to-Eye (RTE) origin rebasing in double precision BEFORE float cast!
            glm::dmat4 modelRte = prim.modelToEcef;
            modelRte[3]         = glm::dvec4(glm::dvec3(modelRte[3]) - camPosEcef, 1.0);
            if (isModel && scene.exaggeration != 1.0) {
                // A model is moved with the ground below it, not stretched.
                const glm::dvec3 origin(prim.modelToEcef[3]);
                if (const auto carto = ellipsoid.cartesianToCartographic(origin)) {
                    modelRte[3] += glm::dvec4(ellipsoid.geodeticSurfaceNormal(origin) *
                                                  ((scene.exaggeration - 1.0) *
                                                   (carto->height - scene.exaggerationRelativeHeight)),
                                              0.0);
                }
            }
            const glm::mat4 modelRteFloat(modelRte);

            // 0 = no normal map, 1 = vertex tangents, 2 = derivative-based frame.
            const float normalMode = (prim.normalTexIndex < 0) ? 0.0f : (prim.hasTangents ? 1.0f : 2.0f);
            const glm::vec4 pbrFactors(prim.metallicFactor, prim.roughnessFactor, prim.normalScale, normalMode);
            const glm::vec4 uvSets(prim.baseColorUvSet, prim.metallicRoughnessUvSet, prim.normalUvSet,
                                   prim.occlusionUvSet);
            const glm::vec4 uvSets2(prim.emissiveUvSet, prim.occlusionStrength,
                                    (prim.occlusionTexIndex >= 0) ? 1.0f : 0.0f, 0.0f);
            const glm::vec4 emissiveFactor(prim.emissiveFactor, 0.0f);
            const glm::vec4 materialFlags(prim.alphaCutoff, prim.unlit ? 1.0f : 0.0f,
                                          prim.alphaBlend ? 1.0f : 0.0f, 0.0f);
            const glm::vec4 globeParams(translucency.frontFaceAlpha, translucency.backFaceAlpha,
                                        cameraUnderground ? 1.0f : 0.0f, blended ? 1.0f : 0.0f);

            const bool isPoints     = prim.topology == PrimitiveTopology::PointList;
            const bool styleTrans   = !isModel && !isPoints && advanced.styleTranslucent(prim);
            if (isPoints && !bgfx::isValid(advanced.pointProgram())) {
                continue;
            }
            const bool alphaBlended = prim.alphaBlend || blended || styleTrans;
            uint64_t state =
                BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | bgfxContext.depthTestState() | BGFX_STATE_MSAA;
            if (alphaBlended) {
                state |= BGFX_STATE_BLEND_ALPHA;
            }
            // A translucent globe leaves the depth buffer alone, so what is
            // below it shows; otherwise it hides it as any surface does.
            if (!(prim.alphaBlend || styleTrans || (blended && translucency.enabled))) {
                state |= BGFX_STATE_WRITE_Z;
            }

            switch (prim.topology) {
                case PrimitiveTopology::LineList:
                    state |= BGFX_STATE_PT_LINES;
                    break;
                case PrimitiveTopology::LineStrip:
                    state |= BGFX_STATE_PT_LINESTRIP;
                    break;
                case PrimitiveTopology::PointList:
                    state |= BGFX_STATE_PT_POINTS;
                    break;
                case PrimitiveTopology::TriangleList:
                    break;
            }

            // The underside of the globe is drawn too (translucent, underground).
            if (!prim.doubleSided && !blended && prim.topology == PrimitiveTopology::TriangleList) {
                const double det = glm::determinant(glm::dmat3(prim.modelToEcef));
                state |= (det < 0.0) ? BGFX_STATE_CULL_CCW : BGFX_STATE_CULL_CW;
            }

            for (const double wrap : wraps) {
                glm::mat4 transforms[2] = {modelRteFloat, glm::mat4(1.0f)};
                uint16_t transformCount = 1;
                if (isModel && scene.showsMap()) {
                    transforms[1]  = glm::mat4(rigidMapModel(prim.modelToEcef, wrap));
                    transformCount = 2;
                }
                bgfx::setTransform(transforms, transformCount);
                bgfx::setVertexBuffer(0, prim.vbh);
                bgfx::setVertexBuffer(1, prim.mapVbh);
                if (bgfx::isValid(prim.ibh)) {
                    bgfx::setIndexBuffer(prim.ibh);
                }

                if (isPoints) {
                    // Point clouds: their own program (size, style, eye-dome lighting pass).
                    bgfx::setUniform(uSunDirIntensity, glm::value_ptr(sunDirIntensity));
                    bgfx::setUniform(uSunColorAmbient, glm::value_ptr(sunColorAmbient));
                    bgfx::setUniform(uCameraUp, glm::value_ptr(camLocalUp));
                    sceneUniforms.set(scene);
                    const glm::vec4 pointMapOffset(static_cast<float>(prim.mapOrigin.x + wrap - scene.eyeMap.x),
                                                   static_cast<float>(prim.mapOrigin.y - scene.eyeMap.y), 0.0f, 0.0f);
                    bgfx::setUniform(uMapOffset, glm::value_ptr(pointMapOffset));
                    advanced.bindPointState(prim);
                    bgfx::setUniform(uHdrParams, glm::value_ptr(hdrParams));
                    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z |
                                   bgfxContext.depthTestState() | BGFX_STATE_MSAA | BGFX_STATE_PT_POINTS);
                    bgfx::submit(advanced.pointView(kMainView), advanced.pointProgram());
                    advanced.notePointsDrawn();
                    ++drawCalls;
                    continue;
                }
                advanced.bindTileState(*pResources, prim, isModel, whiteTex);
                bgfx::setTexture(0, uTexColor, resolveTex(prim.baseColorTexIndex, whiteTex));
                bgfx::setTexture(1, uTexMR, resolveTex(prim.metallicRoughnessTexIndex, whiteTex));
                bgfx::setTexture(2, uTexNorm, resolveTex(prim.normalTexIndex, normalTex));
                bgfx::setTexture(3, uTexEmis, resolveTex(prim.emissiveTexIndex, whiteTex));
                bgfx::setTexture(6, uTexOcc, resolveTex(prim.occlusionTexIndex, whiteTex));

                bgfx::setUniform(uUvSets, glm::value_ptr(uvSets));
                bgfx::setUniform(uUvSets2, glm::value_ptr(uvSets2));
                bgfx::setUniform(uBaseColorFactor, glm::value_ptr(prim.baseColorFactor));
                bgfx::setUniform(uPbrFactors, glm::value_ptr(pbrFactors));
                bgfx::setUniform(uEmissiveFactor, glm::value_ptr(emissiveFactor));
                bgfx::setUniform(uSunDirIntensity, glm::value_ptr(sunDirIntensity));
                bgfx::setUniform(uSunColorAmbient, glm::value_ptr(sunColorAmbient));
                bgfx::setUniform(uOverlayFlags, glm::value_ptr(ovFlags));
                bgfx::setUniform(uCameraUp, glm::value_ptr(camLocalUp));
                bgfx::setUniform(uMaterialFlags, glm::value_ptr(materialFlags));
                bgfx::setUniform(uGlobeParams, glm::value_ptr(globeParams));
                bgfx::setUniform(uGlobeFade, glm::value_ptr(globeFade));
                bgfx::setUniform(uUndergroundColor, glm::value_ptr(undergroundColor));
                bgfx::setUniform(uUndergroundFade, glm::value_ptr(undergroundFade));
                sceneUniforms.set(scene);
                // x, y: the primitive's origin on the map relative to the camera's;
                // w: it is a rigid model (placed by the second transform).
                const glm::vec4 mapOffset(static_cast<float>(prim.mapOrigin.x + wrap - scene.eyeMap.x),
                                          static_cast<float>(prim.mapOrigin.y - scene.eyeMap.y), 0.0f,
                                          isModel ? 1.0f : 0.0f);
                bgfx::setUniform(uMapOffset, glm::value_ptr(mapOffset));
                bgfx::setUniform(uHdrParams, glm::value_ptr(hdrParams));
                // Shadows received, atmosphere, clouds, night lights and the ocean.
                skyRenderer.bindEnvironment(whiteTex, !isModel);
                shadows.bindReceiver(whiteTex);
                analysisRenderer.bindReceiver(whiteTex, true);
                ocean.bind(prim, resolveTex(prim.waterMaskTexIndex, whiteTex), whiteTex, !isModel);

                bgfx::setState(state);
                if (alphaBlended) {
                    const double distance = scene.mapDominates()
                                                ? glm::length(glm::dvec3(prim.mapOrigin.x + wrap - scene.eyeMap.x,
                                                                         prim.mapOrigin.y - scene.eyeMap.y, scene.eyeMap.z))
                                                : static_cast<double>(glm::length(glm::vec3(modelRteFloat[3])));
                    bgfx::submit(kBlendView, tileProgram, static_cast<uint32_t>(distance));
                } else {
                    bgfx::submit(kMainView, tileProgram);

                    // The same geometry again, depth only: into each shadow cascade
                    // and into the eye-depth buffer of SSAO.
                    if (prim.topology == PrimitiveTopology::TriangleList && prim.alphaCutoff < 0.0f &&
                        (shadows.active() || postProcess.depthPassActive() || analysisRenderer.viewshedActive()) && wrap == 0.0) {
                        const auto submitDepth = [&](bgfx::ViewId view, bgfx::ProgramHandle program, uint64_t depthState) {
                            bgfx::setTransform(transforms, transformCount);
                            bgfx::setVertexBuffer(0, prim.vbh);
                            bgfx::setVertexBuffer(1, prim.mapVbh);
                            if (bgfx::isValid(prim.ibh)) {
                                bgfx::setIndexBuffer(prim.ibh);
                            }
                            sceneUniforms.set(scene);
                            bgfx::setUniform(uMapOffset, glm::value_ptr(mapOffset));
                            bgfx::setState(depthState);
                            bgfx::submit(view, program);
                        };
                        if (shadows.active()) {
                            for (uint32_t cascade = 0; cascade < shadows.cascadeCount(); ++cascade) {
                                shadows.bindCaster(cascade);
                                submitDepth(ShadowRenderer::cascadeView(cascade), shadows.casterProgram(),
                                            shadows.casterState());
                            }
                        }
                        if (analysisRenderer.viewshedActive()) {
                            for (uint32_t face = 0; face < 6; ++face) {
                                analysisRenderer.bindCaster(face);
                                submitDepth(AnalysisRenderer::faceView(face), analysisRenderer.casterProgram(),
                                            analysisRenderer.casterState());
                            }
                        }
                        if (postProcess.depthPassActive() && bgfx::isValid(depthProgram)) {
                            submitDepth(PostProcess::kDepthView, depthProgram,
                                        BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z |
                                            bgfxContext.depthTestState() | (state & BGFX_STATE_CULL_MASK));
                        }
                    }
                }
                ++drawCalls;
            }
        }
    };


    asyncSystem.dispatchMainThreadTasks();

    if (tileset) {
        if (adaptiveQuality) {
            const double previousSse = tileset->getOptions().maximumScreenSpaceError;
            const double sse = adaptiveQuality->update(deltaTime);
            if (sse != previousSse) {
                std::printf("[Adaptive] screen-space error %.1f -> %.1f (avg frame %.1f ms)\n", previousSse, sse,
                            adaptiveQuality->averageFrameSeconds() * 1000.0);
                tileset->getOptions().maximumScreenSpaceError = sse;
            }
        }
        const std::vector<Cesium3DTilesSelection::ViewState> frustums = {
            camera.createCesiumViewState(width, height)};

        const Cesium3DTilesSelection::ViewUpdateResult& viewUpdate =
            tileset->updateViewGroup(tileset->getDefaultViewGroup(), frustums, static_cast<float>(deltaTime));
        tileset->loadTiles();

        lastRenderedTiles = viewUpdate.tilesToRenderThisFrame;

        groundVersion = 0x9E3779B97F4A7C15ull * (lastRenderedTiles.size() + 1);
        for (const auto& pTile : lastRenderedTiles) {
            groundVersion ^= reinterpret_cast<uintptr_t>(pTile.get()) * 0xff51afd7ed558ccdull;
        }

        // Re-evaluate the 3D Tiles style where it changed (time-sliced; tiles keep drawing meanwhile).
        advanced.updateStyles(viewUpdate.tilesToRenderThisFrame, 0.004);

        for (const Cesium3DTilesSelection::Tile::ConstPointer& pTile : viewUpdate.tilesToRenderThisFrame) {
            if (!pTile) {
                continue;
            }
            const Cesium3DTilesSelection::TileRenderContent* pRenderContent =
                pTile->getContent().getRenderContent();
            if (!pRenderContent) {
                continue;
            }
            const auto* pResources = static_cast<const cesium_bgfx::BgfxTileRenderResources*>(
                pRenderContent->getRenderResources());
            if (!pResources) {
                continue;
            }

            ++renderedTiles;
            drawResources(pResources, false);
        }
    }

    // Entities: sync with the manager, draw, then standalone models with the tile program.
    entityRenderer.setTime(simTime, wallSeconds);
    entityRenderer.update(
        entityManager,
        [this](double lonDeg, double latDeg) -> std::optional<double> {
            if (lastRenderedTiles.empty()) {
                return std::nullopt;
            }
            // A ray straight down from above the highest terrain.
            constexpr double kTop = 12000.0;
            const auto distance   = TilePicker::castRay(vectormath::toEcef({lonDeg, latDeg, kTop}),
                                                        -vectormath::surfaceNormal(lonDeg, latDeg), lastRenderedTiles);
            return distance ? std::optional<double>(kTop - *distance) : std::nullopt;
        },
        groundVersion);
    entityRenderer.render(kVectorView, camera, viewportW, viewportH, width, height, scene);
    for (const BgfxTileRenderResources* pModel : entityRenderer.modelsToDraw()) {
        drawResources(pModel, true);
    }

    bgfx::setUniform(uHdrParams, glm::value_ptr(hdrParams));
    skyRenderer.renderClouds(SkyRenderer::kCloudView, camera, width, height);
    advanced.endFrame();
    postProcess.endFrame();

    // HUD overlay via bgfx debug text.
    bgfx::dbgTextClear();
    if (config.display.hud) {
        bgfx::dbgTextPrintf(0, 0, 0x0f, "cesium-bgfx [%s] | Tiles: %u | Draws: %u | Sun Az/El: %.0f / %.0f deg",
                            bgfx::getRendererName(bgfx::getRendererType()), renderedTiles, drawCalls,
                            config.lighting.sunAzimuthDeg, config.lighting.sunElevationDeg);
        bgfx::dbgTextPrintf(0, 1, 0x07, "Target: (%.4f, %.4f) | Alt: %.1f m | Near/Far: %.2f / %.0f m | SSE %.1f",
                            camera.getTargetLongitudeDeg(), camera.getTargetLatitudeDeg(),
                            camera.getAltitudeMeters(), camera.getNearPlane(), camera.getFarPlane(),
                            tileset ? tileset->getOptions().maximumScreenSpaceError
                                    : config.quality.maximumScreenSpaceError);
        if (camera.getSceneMode() != SceneMode::Scene3D || morph.isMorphing() || config.scene.terrainExaggeration != 1.0) {
            static const char* const kModes[] = {"3D", "2D", "Columbus view"};
            bgfx::dbgTextPrintf(0, 8, 0x0e, "Scene: %s%s | morph %.0f%% | %s | exaggeration x%g",
                                kModes[static_cast<int>(morph.mode())], morph.isMorphing() ? " (morphing)" : "",
                                morph.morphTime() * 100.0,
                                projection.type() == MapProjectionType::WebMercator ? "Web Mercator" : "Geographic",
                                config.scene.terrainExaggeration);
        }
        if (effectsPlan.any()) {
            bgfx::dbgTextPrintf(0, 9, 0x0d, "FX: %s%s%s%s%s%s%s%s%s | shed level %d",
                                effectsPlan.shadows ? "shadows " : "", effectsPlan.physicalAtmosphere ? "atmosphere " : "",
                                effectsPlan.clouds ? "clouds " : "", effectsPlan.ocean ? "ocean " : "",
                                effectsPlan.nightLights ? "lights " : "", postProcess.active() ? "HDR " : "",
                                effectsPlan.ssao && postProcess.active() ? "SSAO " : "",
                                effectsPlan.bloom && postProcess.active() ? "bloom " : "",
                                effectsPlan.fxaa && postProcess.active() ? "FXAA" : "",
                                adaptiveQuality ? adaptiveQuality->effectsLevel() : 0);
        }
        if (lastPick.hit) {
            bgfx::dbgTextPrintf(
                0, 2, 0x0a, "Pick [%s]: Lat %.5f, Lon %.5f, H %.1fm | FeatureID: %lld | Props: %zu",
                lastPick.hitGeometry ? "Mesh" : "WGS84", lastPick.latitudeDeg, lastPick.longitudeDeg,
                lastPick.heightMeters, static_cast<long long>(lastPick.featureId), lastPick.metadata.size());
        }
        if (!lastPick.entityId.empty()) {
            bgfx::dbgTextPrintf(0, 5, 0x0e, "Entity: %s | %s | %zu properties", lastPick.entityId.c_str(),
                                lastPick.entityName.c_str(), lastPick.metadata.size());
        }
        if (entityRenderer.stats().entities > 0) {
            bgfx::dbgTextPrintf(0, 6, 0x08, "Entities: %u | Vector draws: %u%s", entityRenderer.stats().entities,
                                entityRenderer.stats().drawCalls,
                                entityRenderer.stats().pending > 0 ? " | building..." : "");
        }
        {
            const ClockSettings c = clock.settings();
            const char* rangeName = c.range == ClockRange::Clamped ? "clamped" : c.range == ClockRange::LoopStop ? "loop" : "unbounded";
            bgfx::dbgTextPrintf(0, 7, 0x0b, "Time: %s | x%g | %s | %s%s%s", simTime.toIso8601(1).c_str(), c.multiplier,
                                c.shouldAnimate && c.multiplier != 0.0 ? "playing" : "paused", rangeName,
                                trackedEntity.empty() ? "" : " | tracking ", trackedEntity.c_str());
        }
        // Help line from the bindings in effect (first binding of each action).
        {
            const ControlSettings& controls = input.settings();
            const auto firstBinding         = [&](ControlAction action) {
                const ActionControl& control = controls[action];
                if (!controls.enabled || !control.enabled) {
                    return std::string();
                }
                for (const InputBinding& binding : control.bindings) {
                    if (binding.kind != InputBinding::Kind::None) {
                        return toString(binding);
                    }
                }
                return std::string();
            };
            std::string help;
            const auto add = [&](ControlAction action, const char* label) {
                const std::string key = firstBinding(action);
                if (!key.empty()) {
                    help += (help.empty() ? "" : " | ") + key + "=" + label;
                }
            };
            add(ControlAction::Spin, "Spin");
            add(ControlAction::Zoom, "Zoom");
            add(ControlAction::Tilt, "Tilt");
            add(ControlAction::Look, "Look");
            add(ControlAction::FlyTo, "FlyTo");
            add(ControlAction::ResetView, "Home");
            add(ControlAction::Pick, "Pick");
            add(ControlAction::SunAzimuthDecrease, "Sun");
            add(ControlAction::ClockTogglePlay, "Play/Pause");
            add(ControlAction::ClockFaster, "Faster");
            add(ControlAction::ClockSlower, "Slower");
            add(ControlAction::ClockReverse, "Reverse");
            add(ControlAction::ToggleTracking, "Track");
            add(ControlAction::SceneMode3D, "3D");
            add(ControlAction::SceneMode2D, "2D");
            add(ControlAction::SceneModeColumbus, "Columbus");
            add(ControlAction::Quit, "Quit");
            bgfx::dbgTextPrintf(0, 3, 0x08, "%s", help.c_str());

            std::string toggles;
            const auto addToggle = [&](ControlAction action, const char* label, bool on) {
                const std::string key = firstBinding(action);
                if (!key.empty()) {
                    toggles += (toggles.empty() ? "" : " ") + key + "=" + label + ":" + (on ? "on" : "off");
                }
            };
            addToggle(ControlAction::ToggleFullscreen, "Fullscreen", config.display.fullscreen);
            addToggle(ControlAction::ToggleVsync, "VSync", config.display.vsync);
            addToggle(ControlAction::ToggleDiskCache, "DiskCache", config.hardware.diskCache.enabled);
            const std::string quality = firstBinding(ControlAction::QualityAuto);
            if (!quality.empty()) {
                toggles += (toggles.empty() ? "" : " ") + quality + "..=Quality(Auto,Low..Ultra)";
            }
            bgfx::dbgTextPrintf(0, 4, 0x08, "%s | %ux MSAA", toggles.c_str(), bgfxContext.getMsaaSamples());
        }
    }

    // Data providers (Cesium ion, Google) require their attribution on screen.
    const std::string credits = collectCredits(*pCreditSystem);
    if (!credits.empty()) {
        const bgfx::Stats* stats = bgfx::getStats();
        const uint16_t lastRow   = stats->textHeight > 0 ? stats->textHeight - 1 : 0;
        bgfx::dbgTextPrintf(0, lastRow, 0x0f, "%s", credits.c_str());
    }

    if (screenshotMode && tileset) {
        if (framesUntilExit < 0) {
            const float progress = tileset->computeLoadProgress();
            const double elapsed = std::chrono::duration<double>(now - screenshotStart).count();
            ++framesSinceLog;
            if (elapsed >= nextProgressLog) {
                std::printf("Loading: %.1f%% after %.0f s (%.1f fps, %zu tiles drawn)\n", progress, elapsed,
                            static_cast<double>(framesSinceLog) / 5.0, lastRenderedTiles.size());
                std::fflush(stdout);
                framesSinceLog = 0;
                nextProgressLog += 5.0;
            }
            const bool settled  = progress >= 100.0f && !lastRenderedTiles.empty();
            settledFrames       = settled ? settledFrames + 1 : 0;
            const bool timedOut = elapsed >= config.screenshot.timeoutSec;
            if (timedOut) {
                std::fprintf(stderr, "Screenshot: load did not settle in %.0f s; capturing anyway.\n",
                             elapsed);
            }
            if (settledFrames >= 60 || timedOut) {
                bgfxContext.requestCapture(config.screenshot.path);
                framesUntilExit = 3;
            }
        } else if (framesUntilExit-- == 0) {
            quitRequested = true;
        }
    }

    if (!pendingCapture.empty()) {
        bgfxContext.requestCapture(pendingCapture);
        pendingCapture.clear();
    }
    bgfxContext.submitCapture();
    bgfxContext.finishFrame(bgfx::frame());

    {
        std::lock_guard<std::mutex> lock(mutex);
        cameraSnapshot = camera.getView();
    }

    // Frame cap (only meaningful without vsync, which already paces frames).
    if (!config.display.vsync && config.display.maxFps > 0) {
        std::this_thread::sleep_until(now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                                std::chrono::duration<double>(1.0 / config.display.maxFps)));
    }

    if (!loggedRootTile && tileset && tileset->getRootTile()) {
        loggedRootTile = true;
        std::printf("[Tileset] Root tile loaded; streaming geometry...\n");
        std::fflush(stdout);
    }

    return true;
}

// Picks on the flat map (2D and Columbus view): the cursor's ray is cast into
// map coordinates, the terrain under it is found by intersecting that ray with
// the plane at the (exaggerated) height of the ground, a few times over, and
// the tile and entity picks are made where it lands.
PickResult GlobeViewer::Impl::pickAtMap(double mouseX, double mouseY, uint32_t viewportW, uint32_t viewportH) {
    const SceneMode mode        = camera.getSceneMode();
    const double heightScale    = mode == SceneMode::Scene2D ? 0.0 : 1.0;
    const double worldWidth     = projection.worldWidth();
    const double exaggeration   = std::max(0.0, config.scene.terrainExaggeration);
    const double relativeHeight = config.scene.terrainExaggerationRelativeHeight;
    const auto exaggerate       = [&](double h) { return relativeHeight + (h - relativeHeight) * exaggeration; };

    glm::dvec3 origin, direction;
    camera.screenToRayMap(mouseX, mouseY, viewportW, viewportH, origin, direction);

    // Height of the tiles at a longitude / latitude (radians), if any are loaded.
    const auto groundAt = [&](double lonRad, double latRad) -> std::optional<double> {
        if (lastRenderedTiles.empty()) {
            return std::nullopt;
        }
        constexpr double kTop = 12000.0;
        const glm::dvec3 start = projection.ellipsoid().cartographicToCartesian(
            CesiumGeospatial::Cartographic(lonRad, latRad, kTop));
        const auto distance =
            TilePicker::castRay(start, -projection.ellipsoid().geodeticSurfaceNormal(start), lastRenderedTiles);
        return distance ? std::optional<double>(kTop - *distance) : std::nullopt;
    };

    PickResult result;
    double planeZ = exaggerate(camera.getGroundHeight()) * heightScale;
    glm::dvec3 point(0.0);
    bool found = false;
    for (int iteration = 0; iteration < 6 && std::abs(direction.z) > 1e-9; ++iteration) {
        const double t = (planeZ - origin.z) / direction.z;
        if (!(t > 0.0)) {
            found = false;
            break;
        }
        point = origin + direction * t;
        found = true;
        if (mode == SceneMode::Scene2D) {
            break;
        }
        glm::dvec3 wrapped = point;
        wrapped.x -= worldWidth * std::round(point.x / worldWidth);
        const CesiumGeospatial::Cartographic carto = projection.unproject(wrapped);
        const double h = groundAt(carto.longitude, carto.latitude).value_or(0.0);
        const double next = exaggerate(h) * heightScale;
        if (std::abs(next - planeZ) < 0.01) {
            planeZ = next;
            break;
        }
        planeZ = next;
    }
    // The world copy the cursor is on: bring everything back to the first one.
    const double shift = found ? -worldWidth * std::round(point.x / worldWidth) : 0.0;

    if (found) {
        glm::dvec3 wrapped = point;
        wrapped.x += shift;
        const CesiumGeospatial::Cartographic carto = projection.unproject(wrapped);
        // A vertical ray through the spot: which tile, which feature.
        constexpr double kTop = 12000.0;
        const glm::dvec3 start = projection.ellipsoid().cartographicToCartesian(
            CesiumGeospatial::Cartographic(carto.longitude, carto.latitude, kTop));
        result = TilePicker::pickRay(start, -projection.ellipsoid().geodeticSurfaceNormal(start), lastRenderedTiles);
    }

    // Entities are tested on the map too: their shapes moved onto it.
    GlobeCamera mapCamera = camera.mapSpaceView();
    std::vector<EntityPickShape> shapes = entityRenderer.pickShapes();
    for (EntityPickShape& shape : shapes) {
        for (glm::dvec3& p : shape.points) {
            const auto carto = projection.ellipsoid().cartesianToCartographic(p);
            if (!carto) {
                continue;
            }
            glm::dvec3 map = projection.project(*carto);
            map.z          = exaggerate(carto->height) * heightScale;
            // The copy of the world nearest to where the cursor points.
            map.x += worldWidth * std::round((point.x - map.x) / worldWidth);
            p = map;
        }
    }
    const auto hit = EntityPicker::pick(mapCamera, mouseX, mouseY, viewportW, viewportH, shapes);
    if (!hit) {
        return result;
    }
    const double tileDistance = found && result.hit && result.hitGeometry ? glm::length(point - origin)
                                                                           : std::numeric_limits<double>::infinity();
    if (hit->distanceMeters > tileDistance * 1.002 + 2.0) {
        return result;
    }
    result.hit         = true;
    result.hitGeometry = true;
    result.pTile       = nullptr;
    result.featureId   = -1;
    {
        const CesiumGeospatial::Cartographic carto = projection.unproject(hit->positionEcef);
        const double height = heightScale > 0.0 && exaggeration > 0.0
                                  ? relativeHeight + (hit->positionEcef.z / heightScale - relativeHeight) / exaggeration
                                  : groundAt(carto.longitude, carto.latitude).value_or(0.0);
        result.positionEcef = projection.ellipsoid().cartographicToCartesian(
            CesiumGeospatial::Cartographic(carto.longitude, carto.latitude, height));
        result.longitudeDeg = std::remainder(carto.longitude, 2.0 * 3.14159265358979323846) / kDegToRad;
        result.latitudeDeg  = carto.latitude / kDegToRad;
        result.heightMeters = height;
    }
    result.entityId = hit->id;
    result.metadata.clear();
    if (const auto entity = entityManager.getEntity(hit->id)) {
        result.entityName = entity->name;
        result.metadata   = entity->properties;
        if (!entity->description.empty()) {
            result.metadata.emplace_back("description", entity->description);
        }
    }
    return result;
}

PickResult GlobeViewer::Impl::pickAt(double mouseX, double mouseY, uint32_t viewportW, uint32_t viewportH) {
    if (camera.getSceneMode() != SceneMode::Scene3D) {
        return pickAtMap(mouseX, mouseY, viewportW, viewportH);
    }
    PickResult result = TilePicker::pick(camera, mouseX, mouseY, viewportW, viewportH, lastRenderedTiles);
    const auto hit = EntityPicker::pick(camera, mouseX, mouseY, viewportW, viewportH, entityRenderer.pickShapes());
    if (!hit) {
        return result;
    }
    // An entity behind the terrain / tiles is not under the cursor.
    const double tileDistance = result.hit && result.hitGeometry
                                    ? glm::length(result.positionEcef - camera.getPositionEcef())
                                    : std::numeric_limits<double>::infinity();
    if (hit->distanceMeters > tileDistance * 1.002 + 2.0) {
        return result;
    }
    result.hit         = true;
    result.hitGeometry = true;
    result.pTile       = nullptr;
    result.featureId   = -1;
    result.positionEcef = hit->positionEcef;
    const LonLatHeight position = vectormath::fromEcef(hit->positionEcef);
    result.longitudeDeg = position.lonDeg;
    result.latitudeDeg  = position.latDeg;
    result.heightMeters = position.heightMeters;
    result.entityId     = hit->id;
    result.metadata.clear();
    if (const auto entity = entityManager.getEntity(hit->id)) {
        result.entityName = entity->name;
        result.metadata   = entity->properties;
        if (!entity->description.empty()) {
            result.metadata.emplace_back("description", entity->description);
        }
    }
    return result;
}

void GlobeViewer::Impl::publishPick(const PickResult& result) {
    std::function<void(const PickResult&)> callback;
    {
        std::lock_guard<std::mutex> lock(mutex);
        sharedLastPick = result;
        callback       = pickCallback;
    }
    if (callback) {
        callback(result);
    }
}

void GlobeViewer::Impl::shutdown() {
    if (!initialized) {
        return;
    }
    initialized = false;

    // Destroy the tileset and drain async destruction BEFORE bgfx::shutdown().
    destroyTileset();
    adaptiveQuality.reset();

    advanced.shutdown();
    postProcess.shutdown();
    shadows.shutdown();
    analysisRenderer.shutdown();
    ocean.shutdown();
    if (bgfx::isValid(depthProgram)) {
        bgfx::destroy(depthProgram);
        depthProgram = BGFX_INVALID_HANDLE;
    }
    if (bgfx::isValid(uHdrParams)) {
        bgfx::destroy(uHdrParams);
        uHdrParams = BGFX_INVALID_HANDLE;
    }
    entityRenderer.shutdown();
    pRendererResources->shutdownGpuResources();
    skyRenderer.shutdown();

    auto destroyUniform = [](bgfx::UniformHandle& h) {
        if (bgfx::isValid(h)) {
            bgfx::destroy(h);
            h = BGFX_INVALID_HANDLE;
        }
    };
    sceneUniforms.destroy();
    destroyUniform(uUndergroundFade);
    destroyUniform(uUndergroundColor);
    destroyUniform(uGlobeFade);
    destroyUniform(uGlobeParams);
    destroyUniform(uMapOffset);
    destroyUniform(uMaterialFlags);
    destroyUniform(uUvSets2);
    destroyUniform(uUvSets);
    destroyUniform(uTexOcc);
    destroyUniform(uCameraUp);
    destroyUniform(uOverlayFlags);
    destroyUniform(uSunColorAmbient);
    destroyUniform(uSunDirIntensity);
    destroyUniform(uEmissiveFactor);
    destroyUniform(uPbrFactors);
    destroyUniform(uBaseColorFactor);
    destroyUniform(uTexEmis);
    destroyUniform(uTexNorm);
    destroyUniform(uTexMR);
    destroyUniform(uTexColor);

    if (bgfx::isValid(tileProgram)) {
        bgfx::destroy(tileProgram);
        tileProgram = BGFX_INVALID_HANDLE;
    }
    pRendererResources.reset();
    bgfxContext.shutdown();
}

GlobeViewer::GlobeViewer(GlobeViewerConfig config, std::shared_ptr<Window> window)
    : _impl(std::make_unique<Impl>(std::move(config), std::move(window))) {}

GlobeViewer::~GlobeViewer() { shutdown(); }

bool GlobeViewer::initialize() {
    std::lock_guard<std::mutex> lifecycle(_impl->lifecycleMutex);
    if (_impl->initialized) {
        return true;
    }
    _impl->renderThread.store(std::this_thread::get_id());
    if (_impl->config.handleQuitSignals) {
        std::signal(SIGINT, onQuitSignal);
        std::signal(SIGTERM, onQuitSignal);
    }
    if (!_impl->initialize()) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(_impl->mutex);
        _impl->cameraSnapshot = _impl->camera.getView();
    }
    _impl->initialized = true;
    return true;
}

bool GlobeViewer::renderFrame() {
    if (!_impl->initialized) {
        return false;
    }
    _impl->renderThread.store(std::this_thread::get_id());
    _impl->inFrame = true;
    const bool keepRunning = _impl->renderFrame();
    _impl->inFrame = false;
    return keepRunning;
}

int GlobeViewer::run() {
    if (!initialize()) {
        return 1;
    }
    while (renderFrame()) {
    }
    shutdown();
    return 0;
}

void GlobeViewer::shutdown() {
    std::lock_guard<std::mutex> lifecycle(_impl->lifecycleMutex);
    _impl->shutdown();
}

void GlobeViewer::requestQuit() noexcept { _impl->quitRequested.store(true); }

bool GlobeViewer::isInitialized() const noexcept { return _impl->initialized; }

GlobeViewerConfig GlobeViewer::config() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    return _impl->config;
}

// Shared by every setter. `mutate` edits a copy of the newest settings
// (queued ones included, so changes from several threads compose).
//   - Not initialized: stored directly.
//   - On the render thread between frames: applied now.
//   - Any other thread: queued, applied at the start of the next frame.
bool GlobeViewer::change(const std::function<void(GlobeViewerConfig&)>& mutate) {
    std::unique_lock<std::mutex> lifecycle(_impl->lifecycleMutex);
    if (!_impl->initialized) {
        std::lock_guard<std::mutex> lock(_impl->mutex);
        mutate(_impl->config);
        return true;
    }
    lifecycle.unlock();

    const bool onRenderThread =
        _impl->renderThread.load() == std::this_thread::get_id() && !_impl->inFrame.load();
    GlobeViewerConfig next;
    {
        std::lock_guard<std::mutex> lock(_impl->mutex);
        next = _impl->pendingConfig ? *_impl->pendingConfig : _impl->config;
        mutate(next);
        if (!onRenderThread) {
            _impl->pendingConfig = std::move(next);
            return true;
        }
        _impl->pendingConfig.reset();
    }
    return _impl->apply(std::move(next));
}

bool GlobeViewer::setConfig(const GlobeViewerConfig& config) {
    return change([&](GlobeViewerConfig& c) { c = config; });
}

bool GlobeViewer::setQuality(const QualitySettings& quality) {
    return change([&](GlobeViewerConfig& c) { c.quality = quality; });
}

bool GlobeViewer::setQualityPreset(QualityPreset preset) {
    return change([&](GlobeViewerConfig& c) { c.applyQualityPreset(preset); });
}

bool GlobeViewer::setHardware(const HardwareSettings& hardware) {
    return change([&](GlobeViewerConfig& c) { c.hardware = hardware; });
}

bool GlobeViewer::setDisplay(const DisplaySettings& display) {
    return change([&](GlobeViewerConfig& c) { c.display = display; });
}

bool GlobeViewer::setSource(const DataSourceSettings& source) {
    return change([&](GlobeViewerConfig& c) { c.source = source; });
}

bool GlobeViewer::setLighting(const LightingSettings& lighting) {
    return change([&](GlobeViewerConfig& c) { c.lighting = lighting; });
}

bool GlobeViewer::setScene(const SceneSettings& scene) {
    return change([&](GlobeViewerConfig& c) { c.scene = scene; });
}

bool GlobeViewer::setImagery(const ImagerySettings& imagery) {
    return change([&](GlobeViewerConfig& c) { c.imagery = imagery; });
}

bool GlobeViewer::setImageryLayerAppearance(size_t layerIndex, const ImageryLayerAppearance& appearance) {
    return change([&](GlobeViewerConfig& c) {
        if (layerIndex < c.imagery.layers.size()) {
            c.imagery.layers[layerIndex].appearance = appearance;
        }
    });
}

bool GlobeViewer::setImagerySplitPosition(float position) {
    return change([&](GlobeViewerConfig& c) { c.imagery.splitPosition = std::clamp(position, 0.0f, 1.0f); });
}

bool GlobeViewer::setStyle(const std::string& json, std::string* error) {
    if (!json.empty()) {
        std::string message;
        if (!Cesium3DTileStyle::fromJson(json, &message)) {
            if (error) {
                *error = message;
            }
            return false;
        }
    }
    return change([&](GlobeViewerConfig& c) { c.style.json = json; });
}

bool GlobeViewer::setStyleSettings(const TilesetStyleSettings& style) {
    return change([&](GlobeViewerConfig& c) { c.style = style; });
}

bool GlobeViewer::setPointCloudSettings(const PointCloudSettings& points) {
    return change([&](GlobeViewerConfig& c) { c.pointCloud = points; });
}

bool GlobeViewer::usesReversedDepth() const noexcept { return _impl->bgfxContext.isReversedZ(); }

bool GlobeViewer::isHeadless() const noexcept { return _impl->bgfxContext.isHeadless(); }

BackendReport GlobeViewer::backendReport() const { return _impl->bgfxContext.backendReport(); }

bool GlobeViewer::setTerrainAnalysis(const TerrainAnalysisSettings& terrain) {
    return change([&](GlobeViewerConfig& c) { c.terrainAnalysis = terrain; });
}

bool GlobeViewer::setViewshed(const ViewshedSettings& viewshed) {
    return change([&](GlobeViewerConfig& c) { c.viewshed = viewshed; });
}

SpatialAnalysis& GlobeViewer::analysis() noexcept { return _impl->spatial; }

LineOfSightResult GlobeViewer::addLineOfSight(
    const LonLatHeight& observer,
    const LonLatHeight& target,
    const std::string& id,
    const LineOfSightStyle& style) {
    const LineOfSightResult result = _impl->spatial.lineOfSight(observer, target);
    _impl->entityManager.removeEntity(id + "/visible");
    _impl->entityManager.removeEntity(id + "/occluded");
    for (Entity& e : SpatialAnalysis::lineOfSightEntities(result, id, style)) {
        _impl->entityManager.addEntity(std::move(e));
    }
    return result;
}

void GlobeViewer::captureFrame(const std::string& pngPath) { _impl->pendingCapture = pngPath; }

bool GlobeViewer::setShadowSettings(const ShadowSettings& shadows) {
    return change([&](GlobeViewerConfig& c) { c.shadows = shadows; });
}

bool GlobeViewer::setOceanSettings(const OceanSettings& ocean) {
    return change([&](GlobeViewerConfig& c) { c.ocean = ocean; });
}

bool GlobeViewer::setAtmosphereSettings(const AtmosphereSettings& atmosphere) {
    return change([&](GlobeViewerConfig& c) { c.atmosphere = atmosphere; });
}

bool GlobeViewer::setCloudSettings(const CloudSettings& clouds) {
    return change([&](GlobeViewerConfig& c) { c.clouds = clouds; });
}

bool GlobeViewer::setNightLightsSettings(const NightLightsSettings& lights) {
    return change([&](GlobeViewerConfig& c) { c.nightLights = lights; });
}

bool GlobeViewer::setPostProcessSettings(const PostProcessSettings& postProcess) {
    return change([&](GlobeViewerConfig& c) { c.postProcess = postProcess; });
}

void GlobeViewer::addPostProcessStage(std::shared_ptr<PostProcessStage> stage) {
    if (!stage) {
        return;
    }
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->postStages.push_back(std::move(stage));
}

bool GlobeViewer::removePostProcessStage(const std::shared_ptr<PostProcessStage>& stage) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    auto& stages = _impl->postStages;
    const auto it = std::find(stages.begin(), stages.end(), stage);
    if (it == stages.end()) {
        return false;
    }
    stages.erase(it);
    return true;
}

void GlobeViewer::clearPostProcessStages() {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->postStages.clear();
}

bool GlobeViewer::setClippingPlanes(const ClippingPlaneCollection& planes) {
    return change([&](GlobeViewerConfig& c) { c.clipping.planes = planes; });
}

bool GlobeViewer::setClippingPolygons(const ClippingPolygonCollection& polygons) {
    return change([&](GlobeViewerConfig& c) { c.clipping.polygons = polygons; });
}

bool GlobeViewer::setSceneMode(SceneMode mode, double morphDurationSeconds) {
    {
        std::lock_guard<std::mutex> lock(_impl->mutex);
        _impl->pendingMorphSeconds = morphDurationSeconds;
    }
    return change([&](GlobeViewerConfig& c) { c.scene.mode = mode; });
}

SceneMode GlobeViewer::sceneMode() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    return _impl->pendingConfig ? _impl->pendingConfig->scene.mode : _impl->config.scene.mode;
}

double GlobeViewer::sceneMorphTime() const { return _impl->morphProgress.load(); }

bool GlobeViewer::setTerrainExaggeration(double scale, double relativeHeightMeters) {
    return change([&](GlobeViewerConfig& c) {
        c.scene.terrainExaggeration               = std::max(0.0, scale);
        c.scene.terrainExaggerationRelativeHeight = relativeHeightMeters;
    });
}

bool GlobeViewer::setGlobeTranslucency(const GlobeTranslucencySettings& translucency) {
    return change([&](GlobeViewerConfig& c) { c.scene.globeTranslucency = translucency; });
}

bool GlobeViewer::setUndergroundInspection(bool enabled) {
    return change([&](GlobeViewerConfig& c) { c.scene.undergroundInspection = enabled; });
}

bool GlobeViewer::setScreenshot(const ScreenshotSettings& screenshot) {
    return change([&](GlobeViewerConfig& c) { c.screenshot = screenshot; });
}

bool GlobeViewer::setControls(const ControlSettings& controls) {
    return change([&](GlobeViewerConfig& c) { c.controls = controls; });
}

bool GlobeViewer::setActionEnabled(ControlAction action, bool enabled) {
    return change([&](GlobeViewerConfig& c) { c.controls.setEnabled(action, enabled); });
}

bool GlobeViewer::bindAction(ControlAction action, std::vector<InputBinding> bindings) {
    return change([&](GlobeViewerConfig& c) { c.controls.bind(action, std::move(bindings)); });
}

GlobeCamera::View GlobeViewer::cameraView() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    return _impl->cameraSnapshot;
}

void GlobeViewer::setCameraView(const GlobeCamera::View& view) {
    if (_impl->renderThread.load() == std::this_thread::get_id() && !_impl->inFrame.load() &&
        _impl->initialized) {
        _impl->camera.setView(view);
        std::lock_guard<std::mutex> lock(_impl->mutex);
        _impl->cameraSnapshot = view;
        // An explicit pose lets go of a tracked entity.
        if (!_impl->trackedShared.empty()) {
            _impl->trackedShared.clear();
            _impl->trackedChanged = true;
        }
        return;
    }
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->pendingView = view;
}

EntityManager& GlobeViewer::entities() noexcept { return _impl->entityManager; }

EntityId GlobeViewer::addEntity(Entity entity) { return _impl->entityManager.addEntity(std::move(entity)); }

bool GlobeViewer::removeEntity(const EntityId& id) { return _impl->entityManager.removeEntity(id); }

void GlobeViewer::clearEntities() { _impl->entityManager.clearEntities(); }

bool GlobeViewer::setEntityVisible(const EntityId& id, bool visible) {
    return _impl->entityManager.setEntityVisible(id, visible);
}

VectorSourceResult GlobeViewer::addVectorSource(const VectorSource& source) {
    VectorSourceResult result = _impl->entityManager.addVectorSource(source);
    if (source.applyClock && result.clock) {
        _impl->clock.setSettings(*result.clock);
    }
    return result;
}

// --- Simulation clock ---------------------------------------------------------

Clock& GlobeViewer::clock() noexcept { return _impl->clock; }
ClockSettings GlobeViewer::clockSettings() const { return _impl->clock.settings(); }
void GlobeViewer::setClockSettings(const ClockSettings& settings) { _impl->clock.setSettings(settings); }
JulianDate GlobeViewer::currentTime() const { return _impl->clock.currentTime(); }
void GlobeViewer::setCurrentTime(const JulianDate& time) { _impl->clock.setCurrentTime(time); }
void GlobeViewer::setClockMultiplier(double multiplier) { _impl->clock.setMultiplier(multiplier); }
void GlobeViewer::setClockRange(ClockRange range) { _impl->clock.setRange(range); }
void GlobeViewer::setShouldAnimate(bool animate) { _impl->clock.setShouldAnimate(animate); }

// --- Tracked entity ---------------------------------------------------------------

void GlobeViewer::setTrackedEntity(const EntityId& id) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->trackedShared  = id;
    _impl->trackedChanged = true;
}

EntityId GlobeViewer::trackedEntity() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    return _impl->trackedShared;
}

size_t GlobeViewer::removeVectorSource(const std::string& layerId) {
    return _impl->entityManager.removeVectorSource(layerId);
}

bool GlobeViewer::setVectorSourceVisible(const std::string& layerId, bool visible) {
    return _impl->entityManager.setVectorSourceVisible(layerId, visible);
}

PickResult GlobeViewer::lastPick() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    return _impl->sharedLastPick;
}

void GlobeViewer::setPickCallback(std::function<void(const PickResult&)> callback) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->pickCallback = std::move(callback);
}

PickResult GlobeViewer::pick(double mouseX, double mouseY) {
    const WindowSize size = _impl->window->size();
    const PickResult result =
        _impl->pickAt(mouseX, mouseY, std::max(1u, size.width), std::max(1u, size.height));
    _impl->lastPick = result;
    _impl->publishPick(result);
    return result;
}

GlobeCamera& GlobeViewer::camera() noexcept { return _impl->camera; }

InputController& GlobeViewer::input() noexcept { return _impl->input; }

}  // namespace cesium_bgfx
