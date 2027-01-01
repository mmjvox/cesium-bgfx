// A small control window for the desktop viewer: paste a Cesium ion token and load it, pick the
// quality and scene mode, move the camera, run the clock. It mirrors the panel of the Android example.
//
// It is a second SDL window drawn with Dear ImGui through SDL's *software* renderer, so it never
// touches the graphics context bgfx uses for the viewer. The viewer's window wrapper forwards the
// events of the panel window to handleEvent(); the application calls frame() once per viewer frame.
#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <memory>
#include <string>

namespace cesium_bgfx {
class GlobeViewer;
}

namespace cesium_bgfx {
struct GlobeViewerConfig;
}

class ViewerPanel {
public:
    // Applies what the panel remembered from the last run (quality preset, scene mode, HUD) to `config`,
    // before the viewer is created. Does nothing if there is no saved state.
    static void applySavedSettings(cesium_bgfx::GlobeViewerConfig& config);

    // Returns null if the window cannot be created. `mainWindowId` is the viewer's window (keys the
    // panel sends are addressed to it). `token` and `assetId` pre-fill the fields.
    static std::unique_ptr<ViewerPanel> create(cesium_bgfx::GlobeViewer& viewer, SDL_WindowID mainWindowId,
                                               const std::string& token, int64_t assetId);
    ~ViewerPanel();

    // Offers an SDL event; true if it belonged to the panel window and was consumed. F10 in the viewer
    // window shows or hides the panel (the event is not consumed).
    bool handleEvent(const SDL_Event& event);

    // Draws the panel (throttled) and applies what was clicked. Call on the thread of the viewer loop.
    void frame();

    // Draws the panel now and writes it to a BMP file (for tests and documentation). False on failure.
    bool saveImage(const std::string& bmpPath);

private:
    struct Impl;
    explicit ViewerPanel(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> _impl;
};
