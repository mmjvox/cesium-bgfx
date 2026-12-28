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
    GlobeViewerConfig& config() noexcept;
    GlobeCamera& camera() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace cesium_bgfx
