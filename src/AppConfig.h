#pragma once

#include <bgfx/bgfx.h>

#include <cstdint>
#include <string>

namespace cesium_bgfx {

struct AppConfig {
    // Window settings
    uint32_t windowWidth  = 1280;
    uint32_t windowHeight = 720;
    std::string windowTitle = "cesium-bgfx — Phase 1 MVP";

    // Renderer backend (bgfx::RendererType::Count = auto-select)
    bgfx::RendererType::Enum rendererType = bgfx::RendererType::Count;

    // Tileset source:
    // If tilesetUrl is non-empty, load directly from URL (HTTP/HTTPS or file://).
    // Otherwise, load from Cesium ion using ionAssetId + ionAccessToken.
    std::string tilesetUrl{};
    int64_t ionAssetId = 2275207; // Default: Google Photorealistic 3D Tiles on Cesium ion
    std::string ionAccessToken{};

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
