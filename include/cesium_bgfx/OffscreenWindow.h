#pragma once

#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/Window.h>

namespace cesium_bgfx {

/// A Window without any window system: the viewer renders into an offscreen
/// back buffer of a fixed size. Needs no display server, which makes it the
/// window for CI, servers, screenshots and visual regression tests.
///
/// bgfx supports a surface-less back buffer on Vulkan (any Vulkan device,
/// including software ones such as lavapipe); with the default renderer type
/// the viewer selects Vulkan. Other renderers fail to initialise (see
/// BgfxContext::init), except Noop, which draws nothing.
/// GlobeViewer::captureFrame() or ScreenshotSettings read the pixels back.
class CESIUM_BGFX_API OffscreenWindow final : public Window {
public:
    OffscreenWindow(uint32_t width, uint32_t height) : _width(width), _height(height) {}

    /// Null handle: bgfx renders headless.
    NativeWindowHandle nativeHandle() const override { return {}; }
    WindowSize size() const override { return {_width, _height, _width, _height}; }
    bool pumpEvents(InputController&) override { return true; }

    /// Changes the size of the back buffer (applied by the next frame).
    void resize(uint32_t width, uint32_t height) {
        _width = width;
        _height = height;
    }

private:
    uint32_t _width;
    uint32_t _height;
};

} // namespace cesium_bgfx
