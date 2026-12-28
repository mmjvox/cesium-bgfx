#pragma once

#include <cesium_bgfx/GlobeViewerConfig.h>
#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/GlobeCamera.h>

#include <memory>

namespace cesium_bgfx {

// High-level entry point: owns the window, bgfx, the 3D Tiles streaming
// pipeline, sky, camera and HUD. Minimal use:
//
//     cesium_bgfx::GlobeViewerConfig config;
//     config.tilesetUrl = "https://example.com/tileset.json";
//     return cesium_bgfx::GlobeViewer(config).run();
//
// For an application-owned loop, call initialize(), then renderFrame() until
// it returns false, then shutdown() (also done by the destructor).
class CESIUM_BGFX_API GlobeViewer {
public:
    explicit GlobeViewer(GlobeViewerConfig config = {});
    ~GlobeViewer();

    GlobeViewer(const GlobeViewer&) = delete;
    GlobeViewer& operator=(const GlobeViewer&) = delete;

    // Creates the window and all GPU/streaming resources. Returns false (after
    // printing the reason to stderr) on failure.
    bool initialize();

    // Polls input and renders one frame. Returns false once the viewer should
    // close (window closed, Esc, requestQuit(), or screenshot taken).
    bool renderFrame();

    // initialize() if needed, loop renderFrame(), shutdown().
    // Returns a process exit code: 0 on success, 1 if initialization failed.
    int run();

    // Releases everything. Safe to call more than once.
    void shutdown();

    // Thread- and signal-safe request to leave the loop.
    void requestQuit() noexcept;

    bool isInitialized() const noexcept;
    GlobeCamera& camera() noexcept;

    // --- Settings ---------------------------------------------------------
    // The current settings. After QualityPreset::Auto or hardware.autoTune
    // this holds the values that were chosen. Read-only: change settings with
    // the setters below, which apply them immediately. Call them from the
    // thread that calls renderFrame(), between frames. Before initialize()
    // they just store the values.
    //
    // Each setter changes only what differs from the current settings:
    //   lighting, camera view, FPS cap ... applied at once
    //   quality: screen-space error, descendant limit ... on the live tileset
    //            MSAA, anisotropy, vsync, fullscreen, size, title ... on the live window
    //            overlay detail ... overlay is re-created
    //   hardware: threads, tile loads, cache budget ... on the live pools
    //             disk cache ... tileset is re-created (tiles reload from the cache)
    //             renderer / GPU ... graphics are restarted (new window)
    //   source: tileset or overlay ... tileset / overlay is re-created
    // Return false only if restarting the graphics failed; the viewer is then
    // closed.
    const GlobeViewerConfig& config() const noexcept;
    bool setConfig(const GlobeViewerConfig& config);
    bool setQuality(const QualitySettings& quality);
    bool setQualityPreset(QualityPreset preset);
    bool setHardware(const HardwareSettings& hardware);
    bool setDisplay(const DisplaySettings& display);
    bool setSource(const DataSourceSettings& source);
    bool setLighting(const LightingSettings& lighting);
    // Arms (or, with an empty path, cancels) a screenshot-and-exit.
    bool setScreenshot(const ScreenshotSettings& screenshot);

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace cesium_bgfx
