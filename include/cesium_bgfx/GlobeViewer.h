#pragma once

#include <cesium_bgfx/GlobeViewerConfig.h>
#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/GlobeCamera.h>

#include <functional>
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
    //   lighting, camera view, FPS cap ... applied at once
    //   quality: screen-space error, descendant limit ... on the live tileset
    //            MSAA, anisotropy, vsync, fullscreen, size, title ... on the live window
    //            overlay detail ... overlay is re-created
    //   hardware: threads, tile loads, cache budget ... on the live pools
    //             disk cache ... tileset is re-created (tiles reload from the cache)
    //             renderer / GPU ... graphics are restarted (new window)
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
    // Arms (or, with an empty path, cancels) a screenshot-and-exit.
    bool setScreenshot(const ScreenshotSettings& screenshot);

    // Camera pose: a snapshot taken at the end of the last frame, and a
    // request applied at the start of the next one. Both work from any thread.
    GlobeCamera::View cameraView() const;
    void setCameraView(const GlobeCamera::View& view);

    // The live camera. Render thread only.
    GlobeCamera& camera() noexcept;

private:
    bool change(const std::function<void(GlobeViewerConfig&)>& mutate);

    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace cesium_bgfx
