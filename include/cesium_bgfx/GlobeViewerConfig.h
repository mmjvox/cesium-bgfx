#pragma once

#include <cesium_bgfx/Cesium3DTileStyle.h>
#include <cesium_bgfx/Clipping.h>
#include <cesium_bgfx/ControlSettings.h>
#include <cesium_bgfx/ImageryLayers.h>
#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/MapProjection.h>
#include <cesium_bgfx/SpatialAnalysis.h>

#include <bgfx/bgfx.h>

#include <array>
#include <cstdint>
#include <string>

namespace cesium_bgfx {

// ---------------------------------------------------------------------------
// Quality: how much visual detail to ask for. Pick a preset, then override any
// individual value if needed.
// ---------------------------------------------------------------------------
enum class QualityPreset {
    Low,    // weak GPUs / slow links: coarse LOD, no MSAA
    Medium, // balanced
    High,   // default: sharp tiles, 16x MSAA (clamped to GPU support)
    Ultra,  // finest LOD, largest overlay textures; heavy on GPU and network
    // Pick Low / Medium / High from the detected GPU, display size, CPU and RAM
    // when the viewer starts, then keep the frame rate on target by adapting
    // the screen-space error at run time. Never selects Ultra.
    Auto
};

// Which visual effects a quality level may draw, and how finely.
struct EffectsQuality {
    bool operator==(const EffectsQuality&) const = default;

    bool shadows = true;
    bool softShadows = true;
    uint32_t maxShadowCascades = 3;
    uint32_t maxShadowResolution = 2048; // texels per cascade side
    bool physicalAtmosphere = true;
    bool clouds = true;
    bool ocean = true;
    // The HDR post-processing chain as a whole, and its parts.
    bool postProcess = true;
    bool fxaa = true;
    bool bloom = true;
    bool ssao = false;
};

// Run-time adaptation of detail to the measured frame rate. Only the
// screen-space error is adapted: it can change every frame at no cost, unlike
// MSAA, which needs a swap chain reset.
struct AdaptiveQualitySettings {
    bool operator==(const AdaptiveQualitySettings&) const = default;

    bool enabled = false;
    // Frame rate to hold. 0 = the monitor's refresh rate, clamped to 30-144.
    double targetFps = 0.0;
    // Upper bound for the screen-space error. The lower bound is the quality
    // section's maximumScreenSpaceError.
    double maxScreenSpaceError = 48.0;
    // When even the coarsest screen-space error misses the target frame rate,
    // switch visual effects off step by step (SSAO and soft shadows, then bloom
    // and shadows, then post-processing) and back on when there is headroom.
    bool adaptEffects = true;
};

struct CESIUM_BGFX_API QualitySettings {
    bool operator==(const QualitySettings&) const = default;

    // Screen-space error in pixels that triggers refinement. Lower = sharper,
    // more data. cesium-native and CesiumJS default to 16.
    double maximumScreenSpaceError = 8.0;

    // Back-buffer MSAA samples requested (1, 2, 4, 8, 16). The highest count
    // the GPU supports at or below this value is used.
    uint32_t msaaSamples = 16;

    bool anisotropicFiltering = true;

    // Raster overlay detail: screen-space error per imagery texel and the
    // largest overlay texture (also clamped to the GPU limit).
    double overlayMaximumScreenSpaceError = 1.0;
    int32_t overlayMaximumTextureSize = 4096;

    // How many descendants may load before an ancestor is shown instead.
    uint32_t loadingDescendantLimit = 40;

    /// When true (the default), a tile is never replaced by its children until all of them are
    /// ready to draw, so moving the camera cannot open holes (the black background showing
    /// through, as there is no globe surface behind the tiles) where finer tiles are still
    /// loading; the coarser tile stays visible instead. Refinement can take a little longer.
    bool forbidHoles = true;

    // When true, the viewer replaces the values above with a preset chosen
    // for the detected hardware (see QualityPreset::Auto). Set it back to
    // false, or change a value after applying, to keep manual values.
    bool autoDetect = false;

    AdaptiveQualitySettings adaptive{};

    // What the preset allows of the visual effects below (shadows, post-
    // processing, ...). An effect is drawn only if its own section is enabled
    // (GlobeViewerConfig::shadows, ::postProcess, ...) AND the preset allows it, so a
    // Low preset keeps a scene cheap whatever the sections say.
    EffectsQuality effects{};

    static QualitySettings fromPreset(QualityPreset preset) noexcept;
};

// ---------------------------------------------------------------------------
// Hardware: how much CPU, memory, disk and which GPU the library may use.
// ---------------------------------------------------------------------------
struct DiskCacheSettings {
    bool operator==(const DiskCacheSettings&) const = default;

    bool enabled = false;
    // SQLite database file. Empty = "<system temp dir>/cesium-bgfx-cache.db".
    std::string path{};
    // Entries kept after pruning (each entry is one HTTP response).
    uint64_t maxItems = 16384;
};

struct HardwareSettings {
    bool operator==(const HardwareSettings&) const = default;

    // --- CPU ---
    // Worker threads for decoding and parsing. 0 = auto (cores - 1, min 2).
    uint32_t workerThreads = 0;
    // Tile requests in flight at once. Raise on fast links, lower on slow ones.
    uint32_t maximumSimultaneousTileLoads = 32;

    // When true, the viewer sizes maximumSimultaneousTileLoads and
    // maximumCachedBytes from the CPU core count and available RAM at start-up.
    bool autoTune = false;

    // --- Memory ---
    // Budget for tiles kept in RAM/VRAM before unloading unused ones.
    int64_t maximumCachedBytes = 1024LL * 1024 * 1024;

    // --- Disk ---
    // Persistent HTTP cache so revisited areas load without the network.
    DiskCacheSettings diskCache{};

    // --- GPU ---
    // Renderer backend (Count = auto-select).
    bgfx::RendererType::Enum rendererType = bgfx::RendererType::Count;
    // Pick a specific GPU on multi-GPU machines by PCI id (0 = any). Vendors:
    // 0x10DE NVIDIA, 0x1002 AMD, 0x8086 Intel, 0x106B Apple.
    uint16_t gpuVendorId = 0;
    uint16_t gpuDeviceId = 0;
};

// ---------------------------------------------------------------------------
// Display: window / screen target.
// ---------------------------------------------------------------------------
struct DisplaySettings {
    bool operator==(const DisplaySettings&) const = default;

    std::string title = "cesium-bgfx";

    // Window size in screen coordinates. In fullscreen this is the requested
    // video mode; 0 x 0 keeps the monitor's current resolution.
    uint32_t width = 1920;
    uint32_t height = 1080;

    bool fullscreen = false;
    // Monitor for fullscreen: index into the connected monitors, -1 = primary.
    int32_t monitorIndex = -1;
    bool resizable = true;

    bool vsync = true;
    // Frame rate cap when vsync is off. 0 = unlimited.
    uint32_t maxFps = 0;

    // The text overlay with the statistics, key help and picked entity. Off hides it; the data
    // providers' attribution (Google, Cesium ion), which they require on screen, is still drawn.
    bool hud = true;
};

// ---------------------------------------------------------------------------
// Content
// ---------------------------------------------------------------------------
struct DataSourceSettings {
    bool operator==(const DataSourceSettings&) const = default;

    // If tilesetUrl is non-empty, load directly from URL (HTTP/HTTPS or file://).
    // Otherwise, load from Cesium ion using ionAssetId + ionAccessToken.
    std::string tilesetUrl{};
    int64_t ionAssetId = 2275207; // Google Photorealistic 3D Tiles on Cesium ion
    std::string ionAccessToken{};

    // Optional raster overlay (imagery draping): a Cesium ion asset (e.g.
    // 2 = Bing Maps Aerial, 3954 = Sentinel-2) or a TMS URL.
    int64_t overlayIonAssetId = 0;
    std::string overlayTmsUrl{};
};

struct LightingSettings {
    bool operator==(const LightingSettings&) const = default;

    // Sun direction in the camera's local ENU frame, degrees.
    double sunAzimuthDeg = 135.0; // SE
    double sunElevationDeg = 42.0;
    float sunIntensity = 3.2f;
    float ambientStrength = 0.45f;
    float fogDensity = 1.0e-5f;
    // Take the Sun's position from the simulation clock (solar ephemeris)
    // instead of the azimuth / elevation above: sky and tile lighting then
    // follow the time of day and the season of GlobeViewer's clock. The
    // azimuth / elevation controls are ignored while this is on.
    bool sunFromClock = false;
};

struct CameraSettings {
    bool operator==(const CameraSettings&) const = default;

    // Initial target (WGS84 degrees and meters) and view.
    double longitudeDeg = -122.4194; // San Francisco
    double latitudeDeg = 37.7749;
    double targetHeight = 0.0;
    double distance = 15000.0; // meters from the target
    double headingDeg = 0.0;
    double pitchDeg = -45.0; // negative = looking down
};

struct ScreenshotSettings {
    bool operator==(const ScreenshotSettings&) const = default;

    // If set, write a PNG once all visible tiles have loaded, then exit. Used
    // for reproducible quality comparisons.
    std::string path{};
    double timeoutSec = 150.0;
};

// An alpha that depends on the distance to the camera: `nearAlpha` up to
// `nearMeters`, `farAlpha` from `farMeters`, linear in between (CesiumJS's
// NearFarScalar). Equal alphas make it a constant.
struct NearFarAlpha {
    bool operator==(const NearFarAlpha&) const = default;

    double nearMeters = 0.0;
    double farMeters = 1.0;
    float nearAlpha = 1.0f;
    float farAlpha = 1.0f;
};

// The globe's own tiles (the main tileset: terrain, or Google's 3D Tiles) seen
// through a translucent surface, and what the underside looks like from
// underground. Entities and 3D models are never made translucent. To look at
// pipes, tunnels or sampled paths below ground, also turn collision detection off
// (ControlSettings::enableCollisionDetection, or SceneSettings::undergroundInspection).
struct GlobeTranslucencySettings {
    bool operator==(const GlobeTranslucencySettings&) const = default;

    // Draw the globe blended instead of opaque. Off: it is opaque, and only
    // `undergroundColor` can change that.
    bool enabled = false;
    // Alpha of the surface seen from above.
    float frontFaceAlpha = 1.0f;
    // Alpha of the surface seen from below while the camera is above ground (the
    // far side of the Earth through a translucent globe). 0 hides it.
    float backFaceAlpha = 0.0f;
    // Scales both alphas with the distance to the camera (e.g. fade the globe
    // out as the camera comes close). Constant by default.
    NearFarAlpha alphaByDistance{};
    // Colour of the globe's underside when the camera is below the surface. An
    // alpha of 0 leaves it invisible (back faces are culled).
    std::array<float, 4> undergroundColor{0.0f, 0.0f, 0.0f, 0.0f};
    // Scales undergroundColor's alpha with the distance to the camera.
    NearFarAlpha undergroundAlphaByDistance{};

    // The globe is drawn blended and double-sided.
    bool blended() const noexcept { return enabled || undergroundColor[3] > 0.0f; }
};

// How the globe is shown: 3D, 2D or Columbus view, the map projection of the
// flat ones, vertical exaggeration and underground viewing.
struct SceneSettings {
    bool operator==(const SceneSettings&) const = default;

    // Scene mode at start-up, and what GlobeViewer::setSceneMode() changes.
    SceneMode mode = SceneMode::Scene3D;
    // Projection of the 2D and Columbus view maps. Changing it restarts the
    // graphics (every loaded tile is placed on the map when it is prepared).
    MapProjectionType projection = MapProjectionType::Geographic;
    // Seconds a scene mode change morphs over (setSceneMode's default).
    double morphDurationSeconds = 2.0;

    // Scales heights above `terrainExaggerationRelativeHeight` (meters above the
    // ellipsoid) in the vertex shaders: terrain, tiles, entities and models.
    // 1 = true heights; 0 flattens everything onto the reference height.
    double terrainExaggeration = 1.0;
    double terrainExaggerationRelativeHeight = 0.0;

    GlobeTranslucencySettings globeTranslucency{};

    // For inspecting what is below the surface: the camera may go underground
    // (collision detection is off, whatever ControlSettings say). Combine with
    // globeTranslucency to see subsurface pipes, tunnels and entities.
    bool undergroundInspection = false;
};

// Entities, vector data and labels (see EntityManager).
struct VectorSettings {
    bool operator==(const VectorSettings&) const = default;

    // TrueType font for labels, read when the viewer is initialized. Empty:
    // look for a common system font, else use a built-in bitmap font.
    std::string fontPath{};
};

// ---------------------------------------------------------------------------
// 3D Tiles styling, point clouds, clipping
// ---------------------------------------------------------------------------

// A 3D Tiles style (Cesium3DTileStyle JSON) applied to the main tileset. Changing
// it re-evaluates the features and updates a lookup texture; tiles are not reloaded.
struct TilesetStyleSettings {
    bool operator==(const TilesetStyleSettings&) const = default;

    // Style JSON, e.g. {"color": "${Height} > 50 ? color('red') : color('white')"}.
    // Empty = no style. An invalid style is reported on stderr and ignored.
    std::string json{};
    StyleColorBlendMode colorBlendMode = StyleColorBlendMode::Highlight;
    float colorBlendAmount = 0.5f; // StyleColorBlendMode::Mix
};

// Eye-dome lighting: a screen-space pass that darkens points that have nearer
// neighbours, so the depth of a point cloud and its silhouettes read clearly.
struct EyeDomeLightingSettings {
    bool operator==(const EyeDomeLightingSettings&) const = default;

    bool enabled = true;
    float strength = 1.0f; // 0 = none
    float radius = 1.0f;   // neighbour distance in pixels
};

// How point clouds (3D Tiles `pnts`, glTF POINTS primitives) are drawn. Point sizes
// need OpenGL: other backends draw one-pixel points (a bgfx limitation).
struct PointCloudSettings {
    bool operator==(const PointCloudSettings&) const = default;

    // Size in pixels without attenuation; with it, the reference for the style's pointSize.
    float pointSize = 3.0f;
    // Grow points as the camera approaches so neighbours keep touching, from the
    // estimated spacing of each tile's points.
    bool attenuation = true;
    float attenuationScale = 1.0f; // multiplies the spacing in pixels
    float minimumPointSize = 1.0f;
    float maximumPointSize = 24.0f;
    // Light points that have normals (two-sided diffuse + ambient).
    bool lighting = true;
    EyeDomeLightingSettings eyeDomeLighting{};
};

struct ClippingSettings {
    bool operator==(const ClippingSettings&) const = default;

    ClippingPlaneCollection planes{};
    ClippingPolygonCollection polygons{};
};

// ---------------------------------------------------------------------------
// Visual effects: shadows, ocean, atmosphere, clouds, night lights, post-FX
// ---------------------------------------------------------------------------

// Cascaded shadow maps of the Sun, fitted to the camera frustum in
// double-precision eye-relative space. Only drawn on the 3D globe, below
// `maxCameraAltitude`.
struct ShadowSettings {
    bool operator==(const ShadowSettings&) const = default;

    bool enabled = false;
    bool softShadows = true;  // filtered (rotated 3x3 PCF); off: bilinear 2x2 PCF
    uint32_t cascadeCount = 3; // 1-4
    uint32_t resolution = 1024; // texels per cascade side (256-4096)
    // The shadows reach this far from the camera (m); the last cascade ends there.
    double maxDistance = 15000.0;
    // 0 = even splits, 1 = logarithmic splits.
    double splitLambda = 0.75;
    // Receiver bias in shadow-map texels (scaled by the slope of the surface) and
    // the offset along the normal, in texels.
    float bias = 1.5f;
    float normalBias = 1.0f;
    // Fraction of a cascade that fades into the next one.
    float cascadeBlend = 0.1f;
    // How dark the shadow is (0 = invisible, 1 = ambient light only).
    float strength = 1.0f;
    // Casters between the Sun and the visible volume reach this far (m).
    double casterExtension = 4000.0;
    // No shadows above this camera altitude (m).
    double maxCameraAltitude = 150000.0;
};

// Animated ocean on water. Water comes from the terrain's water mask
// (Cesium World Terrain: request it with `useWaterMask`), and/or from a
// procedural coastline: everything below `seaLevel` (m above the ellipsoid).
struct OceanSettings {
    bool operator==(const OceanSettings&) const = default;

    bool enabled = false;
    bool useWaterMask = true;
    bool proceduralCoastline = false;
    double seaLevel = 0.0;
    float waveAmplitude = 1.0f;  // strength of the wave normals
    float waveSpeed = 1.0f;
    float foam = 0.6f;           // shoreline and crest foam, 0 = none
    float reflectionStrength = 1.0f;
    float specularStrength = 1.0f;
    std::array<float, 3> shallowColor{0.05f, 0.35f, 0.38f};
    std::array<float, 3> deepColor{0.01f, 0.07f, 0.17f};
};

// Rayleigh + Mie single scattering: the sky, the glow of twilight and of the
// limb seen from orbit, and the haze over distant tiles (aerial perspective).
struct AtmosphereSettings {
    bool operator==(const AtmosphereSettings&) const = default;

    bool physical = false; // off: the simple gradient sky and exponential haze
    float rayleighScale = 1.0f;
    float mieScale = 1.0f;
    float mieAnisotropy = 0.76f;
    float sunRadiance = 22.0f;
    // Height of the atmosphere shell in meters.
    double thickness = 60000.0;
};

// A layer of clouds around the Earth.
struct CloudSettings {
    bool operator==(const CloudSettings&) const = default;

    bool enabled = false;
    float coverage = 0.5f;
    float opacity = 0.9f;
    double altitude = 6000.0;  // base of the layer, m
    double thickness = 1800.0;
    float scale = 1.0f;        // feature size multiplier
    double windSpeed = 12.0;   // m/s the pattern drifts (in a fixed Earth-fixed direction)
    bool castShadows = true;   // soft cloud shadows on the terrain
    // Optional equirectangular image (PNG/JPEG, white = cloud) instead of the
    // procedural clouds; it modulates the procedural density when set.
    std::string texturePath{};
};

// Lights of cities on the night side.
struct NightLightsSettings {
    bool operator==(const NightLightsSettings&) const = default;

    bool enabled = false;
    float intensity = 1.0f;
    // Equirectangular image of the lights (PNG/JPEG). Empty: a procedural
    // scatter of lights over land (needs the water mask or `ocean.seaLevel` to
    // keep them off the sea).
    std::string texturePath{};
};

enum class ToneMapper { None, Reinhard, ACES, Filmic };

struct BloomSettings {
    bool operator==(const BloomSettings&) const = default;

    bool enabled = true;
    float threshold = 1.0f;   // HDR luminance where bloom starts
    float softKnee = 0.5f;
    float intensity = 0.25f;
    uint32_t levels = 5;      // blur mip chain length (2-6)
};

struct SsaoSettings {
    bool operator==(const SsaoSettings&) const = default;

    bool enabled = false;
    float radius = 4.0f;      // meters
    float intensity = 1.0f;
    float bias = 0.05f;       // meters
    uint32_t samples = 12;    // 4-32
    float maxDistance = 20000.0f; // no occlusion beyond this distance (m)
};

// Rendering into an HDR (RGBA16F) target followed by a chain of full-screen passes:
// SSAO, bloom, tone mapping + gamma, any custom stages, then FXAA.
struct PostProcessSettings {
    bool operator==(const PostProcessSettings&) const = default;

    bool enabled = false;
    bool fxaa = true;
    BloomSettings bloom{};
    SsaoSettings ssao{};
    ToneMapper toneMapper = ToneMapper::ACES;
    float exposure = 1.0f;
    float gamma = 2.2f;
};

// ---------------------------------------------------------------------------
// Everything GlobeViewer needs.
// ---------------------------------------------------------------------------
struct GlobeViewerConfig {
    DisplaySettings display{};
    QualitySettings quality{};
    HardwareSettings hardware{};
    DataSourceSettings source{};
    LightingSettings lighting{};
    CameraSettings camera{};
    ScreenshotSettings screenshot{};
    VectorSettings vector{};
    SceneSettings scene{};

    // Imagery layers draped on the main tileset (see ImageryLayers.h); the legacy
    // source.overlay* settings, if set, form a first layer below them.
    ImagerySettings imagery{};
    TilesetStyleSettings style{};
    PointCloudSettings pointCloud{};
    ClippingSettings clipping{};

    ShadowSettings shadows{};
    OceanSettings ocean{};
    AtmosphereSettings atmosphere{};
    CloudSettings clouds{};
    NightLightsSettings nightLights{};
    PostProcessSettings postProcess{};

    // Terrain shading modes / contours and the viewshed (see SpatialAnalysis.h).
    TerrainAnalysisSettings terrainAnalysis{};
    ViewshedSettings viewshed{};

    // Keyboard and mouse: what each input does, and how the camera feels.
    // Defaults follow CesiumJS. Every action can be disabled or remapped, also
    // while running (GlobeViewer::setControls).
    ControlSettings controls{};

    // Install SIGINT / SIGTERM handlers that make GlobeViewer exit cleanly.
    bool handleQuitSignals = false;

    bool operator==(const GlobeViewerConfig&) const = default;

    // Replaces `quality` with a preset (and returns *this for chaining).
    // QualityPreset::Auto also turns on hardware.autoTune.
    GlobeViewerConfig& applyQualityPreset(QualityPreset preset) noexcept {
        quality = QualitySettings::fromPreset(preset);
        hardware.autoTune = (preset == QualityPreset::Auto);
        return *this;
    }
};

} // namespace cesium_bgfx
