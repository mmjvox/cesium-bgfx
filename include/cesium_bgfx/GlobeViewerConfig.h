#pragma once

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
    Ultra   // finest LOD, largest overlay textures; heavy on GPU and network
};

struct CESIUM_BGFX_API QualitySettings {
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

    static QualitySettings fromPreset(QualityPreset preset) noexcept;
};

// ---------------------------------------------------------------------------
// Hardware: how much CPU, memory, disk and which GPU the library may use.
// ---------------------------------------------------------------------------
struct DiskCacheSettings {
    bool enabled = false;
    // SQLite database file. Empty = "<system temp dir>/cesium-bgfx-cache.db".
    std::string path{};
    // Entries kept after pruning (each entry is one HTTP response).
    uint64_t maxItems = 16384;
};

struct HardwareSettings {
    // --- CPU ---
    // Worker threads for decoding and parsing. 0 = auto (cores - 1, min 2).
    uint32_t workerThreads = 0;
    // Tile requests in flight at once. Raise on fast links, lower on slow ones.
    uint32_t maximumSimultaneousTileLoads = 32;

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
    // Sun direction in the camera's local ENU frame, degrees.
    double sunAzimuthDeg = 135.0; // SE
    double sunElevationDeg = 42.0;
    float sunIntensity = 3.2f;
    float ambientStrength = 0.45f;
    float fogDensity = 1.0e-5f;
};

struct CameraSettings {
    // Initial target (WGS84 degrees and meters) and view.
    double longitudeDeg = -122.4194; // San Francisco
    double latitudeDeg = 37.7749;
    double targetHeight = 0.0;
    double distance = 15000.0; // meters from the target
    double headingDeg = 0.0;
    double pitchDeg = -45.0; // negative = looking down
};

struct ScreenshotSettings {
    // If set, write a PNG once all visible tiles have loaded, then exit. Used
    // for reproducible quality comparisons.
    std::string path{};
    double timeoutSec = 150.0;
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

    // Install SIGINT / SIGTERM handlers that make GlobeViewer exit cleanly.
    bool handleQuitSignals = false;

    // Replaces `quality` with a preset (and returns *this for chaining).
    GlobeViewerConfig& applyQualityPreset(QualityPreset preset) noexcept {
        quality = QualitySettings::fromPreset(preset);
        return *this;
    }
};

} // namespace cesium_bgfx
