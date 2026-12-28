#pragma once

#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/GlobeViewerConfig.h>

#include <cstdint>

namespace cesium_bgfx {

class InputController;

// What bgfx needs to draw into a window.
struct NativeWindowHandle {
    enum class Kind {
        Default, // Windows, macOS, X11
        Wayland
    };
    Kind kind = Kind::Default;
    // HWND (Windows), NSWindow* (macOS), the X11 Window id (X11) or
    // wl_surface* (Wayland).
    void* window = nullptr;
    // Display* (X11) or wl_display* (Wayland); null on Windows and macOS.
    void* display = nullptr;
};

struct WindowSize {
    // In the units of mouse positions (window coordinates).
    uint32_t width = 0;
    uint32_t height = 0;
    // In pixels; larger than the window size on HiDPI screens.
    uint32_t framebufferWidth = 0;
    uint32_t framebufferHeight = 0;
};

// The window the viewer draws into. The library does not create windows or
// depend on a windowing library: the application implements this interface on
// top of SDL, Qt, a native window, ... and passes it to GlobeViewer.
// The tests contain an SDL3 implementation (tests/SdlWindow.h).
//
// Every function is called on the thread that calls GlobeViewer::renderFrame().
class CESIUM_BGFX_API Window {
public:
    virtual ~Window() = default;

    virtual NativeWindowHandle nativeHandle() const = 0;
    virtual WindowSize size() const = 0;

    // Refresh rate in Hz of the display the window is on, or 0 if unknown.
    // Used as the default frame-rate target of the adaptive quality mode.
    virtual double refreshRate() const { return 0.0; }

    // Handles pending window-system events once per frame: forward mouse,
    // keyboard and focus events to `input` (see InputController::on*()).
    // Returns false once the user asked to close the window.
    virtual bool pumpEvents(InputController& input) = 0;

    // The display settings changed while running (title, resizable,
    // fullscreen, monitor, size). Apply what differs between the two; vsync
    // and the frame cap are handled by the viewer. The window is not
    // recreated, and the framebuffer size is read again afterwards.
    virtual void applyDisplay(const DisplaySettings& previous, const DisplaySettings& next) {
        (void)previous;
        (void)next;
    }
};

} // namespace cesium_bgfx
