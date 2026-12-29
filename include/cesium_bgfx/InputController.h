#pragma once

#include <cesium_bgfx/ControlSettings.h>
#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/GlobeCamera.h>

#include <cstdint>
#include <functional>
#include <memory>

namespace cesium_bgfx {

// Turns keyboard and mouse input into camera motion and action triggers
// according to ControlSettings, the way CesiumJS's ScreenSpaceCameraController
// does: dragging grabs the globe, zooming goes toward the cursor, movements
// keep gliding after release (inertia), and so on.
//
// It knows nothing about windows: the Window implementation forwards its
// events to the on*() functions. GlobeViewer owns one (GlobeViewer::input());
// used on its own, also call setViewport() and update() every frame. Not
// thread-safe: use it from the thread that handles the window's events.
class CESIUM_BGFX_API InputController {
public:
    explicit InputController(GlobeCamera& camera);
    ~InputController();

    InputController(const InputController&) = delete;
    InputController& operator=(const InputController&) = delete;

    // Applies new bindings and feel. Cancels a drag or glide in progress.
    void setSettings(const ControlSettings& settings);
    const ControlSettings& settings() const noexcept;

    // Size of the window in the units of the cursor position (window
    // coordinates, which differ from framebuffer pixels on HiDPI screens).
    void setViewport(uint32_t width, uint32_t height) noexcept;

    // Window events. Positions are window coordinates, origin top left. The
    // modifiers of a mouse press are Mod:: flags. Key repeats are ignored.
    // Call onFocusLost() when the window loses focus so no key stays "held".
    void onMouseButton(MouseButton button, bool pressed, uint8_t modifiers);
    void onCursorPos(double x, double y);
    void onScroll(double yOffset);
    void onKey(Key key, bool pressed);
    void onFocusLost();

    // Touch: one call per finger event. `fingerId` identifies a finger from
    // down to up; positions are window coordinates. Touch gestures are
    // recognised from these (see TouchGesture); a window that also turns
    // touches into mouse events should switch that off.
    void onFingerDown(int64_t fingerId, double x, double y);
    void onFingerMove(int64_t fingerId, double x, double y);
    void onFingerUp(int64_t fingerId);

    // Advances the camera one frame: held keys, inertia, flights, collision.
    void update(double deltaSeconds);

    // True once for each trigger of a one-shot action (Pick, FlyTo, the
    // toggles, ...). ResetView is handled internally.
    bool consume(ControlAction action);
    // True while a held action's input is down (the sun keys, camera keys).
    bool isActive(ControlAction action) const;

    // A hook that sees the left mouse button and the cursor before the camera does
    // (used for the imagery split divider). It is called with Down / Up on the left
    // button, and with Move on every cursor move; returning true takes the Down
    // (the camera ignores that press) or, for Move and Up, says the hook is in a
    // drag it owns. Positions are window coordinates.
    enum class PointerEvent : uint8_t { Down, Move, Up };
    using PointerHook = std::function<bool(PointerEvent event, double x, double y)>;
    void setPointerHook(PointerHook hook);

    // Last known cursor position, window coordinates.
    double cursorX() const noexcept;
    double cursorY() const noexcept;

private:
    struct State;
    std::unique_ptr<State> _s;
};

} // namespace cesium_bgfx
