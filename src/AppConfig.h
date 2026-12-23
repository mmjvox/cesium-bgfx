#pragma once

#include <bgfx/bgfx.h>

#include <cstdint>
#include <string>

namespace cesium_bgfx {

struct AppConfig {
    // Window settings
    uint32_t windowWidth  = 1280;
    uint32_t windowHeight = 720;
    std::string windowTitle = "cesium-bgfx — Phase 2";

    // Renderer backend (bgfx::RendererType::Count = auto-select)
    bgfx::RendererType::Enum rendererType = bgfx::RendererType::Count;

    // Tileset source:
    // If tilesetUrl is non-empty, load directly from URL (HTTP/HTTPS or file://).
    // Otherwise, load from Cesium ion using ionAssetId + ionAccessToken.
    std::string tilesetUrl{};
    int64_t ionAssetId = 2275207; // Default: Google Photorealistic 3D Tiles on Cesium ion
    std::string ionAccessToken{};

    // Optional Raster Overlay (Imagery Draping)
    // Set overlayIonAssetId > 0 (e.g. 2 = Bing Maps Aerial, 3954 = Sentinel-2)
    // or overlayTmsUrl to drape satellite imagery on terrain / 3D Tiles.
    int64_t overlayIonAssetId = 0;
    std::string overlayTmsUrl{};

    // Directional Sun Lighting (local ENU azimuth/elevation in degrees)
    double sunAzimuthDeg   = 135.0; // SE
    double sunElevationDeg = 42.0;
    float  sunIntensity    = 3.2f;
    float  ambientStrength = 0.45f;
    float  fogDensity      = 1.0e-5f;

    // Initial camera target (WGS84 degrees & meters)
    double initialLongitudeDeg = -122.4194; // San Francisco
    double initialLatitudeDeg  = 37.7749;
    double initialTargetHeight = 0.0;
    double initialDistance     = 15000.0;   // 15 km altitude/range
    double initialHeadingDeg   = 0.0;
    double initialPitchDeg     = -45.0;     // Looking down 45 degrees

    // Tileset streaming options
    double maximumScreenSpaceError = 16.0;
    uint32_t workerThreads = 0; // 0 = auto (std::thread::hardware_concurrency)
};

} // namespace cesium_bgfx
