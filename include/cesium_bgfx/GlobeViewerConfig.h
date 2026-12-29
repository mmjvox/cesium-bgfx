#pragma once

#include <cesium_bgfx/ControlSettings.h>
#include <cesium_bgfx/Export.h>

#include <bgfx/bgfx.h>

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

    // When true, the viewer replaces the values above with a preset chosen
    // for the detected hardware (see QualityPreset::Auto). Set it back to
    // false, or change a value after applying, to keep manual values.
    bool autoDetect = false;

    AdaptiveQualitySettings adaptive{};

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

// Entities, vector data and labels (see EntityManager).
struct VectorSettings {
    bool operator==(const VectorSettings&) const = default;

    // TrueType font for labels, read when the viewer is initialized. Empty:
    // look for a common system font, else use a built-in bitmap font.
    std::string fontPath{};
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
