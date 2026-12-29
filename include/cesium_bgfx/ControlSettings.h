#pragma once

#include <cesium_bgfx/Export.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cesium_bgfx {

// ---------------------------------------------------------------------------
// Inputs
// ---------------------------------------------------------------------------
enum class MouseButton : uint8_t { Left = 0, Right = 1, Middle = 2 };

// Modifier keys held together with a key or button (combine with |).
struct Mod {
    static constexpr uint8_t None  = 0;
    static constexpr uint8_t Shift = 1;
    static constexpr uint8_t Ctrl  = 2;
    static constexpr uint8_t Alt   = 4;
};

// Keyboard keys. The values are fixed (letters and digits are
// their ASCII codes) and do not depend on any windowing library.
enum class Key : int {
    Unknown = -1,
    Space = 32, Apostrophe = 39, Comma = 44, Minus = 45, Period = 46, Slash = 47,
    Num0 = 48, Num1, Num2, Num3, Num4, Num5, Num6, Num7, Num8, Num9,
    Semicolon = 59, Equal = 61,
    A = 65, B, C, D, E, F, G, H, I, J, K, L, M, N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
    LeftBracket = 91, Backslash = 92, RightBracket = 93, GraveAccent = 96,
    Escape = 256, Enter = 257, Tab = 258, Backspace = 259, Insert = 260, Delete = 261,
    Right = 262, Left = 263, Down = 264, Up = 265,
    PageUp = 266, PageDown = 267, Home = 268, End = 269,
    F1 = 290, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    LeftShift = 340, LeftControl = 341, LeftAlt = 342,
    RightShift = 344, RightControl = 345, RightAlt = 346
};

// Touch gestures (InputBinding::touch).
enum class TouchGesture : uint8_t {
    Drag,          // one finger moving
    Pinch,         // two fingers moving apart or together
    TwoFingerDrag, // two fingers moving in the same direction
    Twist,         // two fingers turning around each other
    Tap,
    DoubleTap
};

// One way to trigger an action. Modifiers must match exactly: a binding for
// plain left drag does not fire while Ctrl is held (like CesiumJS).
//
//   Mouse            a button held down and dragged. Camera drag actions.
//   Wheel            the scroll wheel. Zoom only.
//   Key              a key held down / pressed.
//   MouseClick       a button pressed and released without moving.
//   MouseDoubleClick two such clicks in quick succession.
//   Touch            a touch gesture (modifiers are ignored).
//
// Each action uses the kinds that make sense for it (see ControlAction); a
// binding of another kind is ignored.
struct InputBinding {
    enum class Kind : uint8_t { None, Mouse, Wheel, Key, MouseClick, MouseDoubleClick, Touch };

    Kind kind = Kind::None;
    uint8_t modifiers = Mod::None;
    int code = 0; // MouseButton or Key, depending on kind

    static InputBinding mouse(MouseButton button, uint8_t modifiers = Mod::None) noexcept {
        return {Kind::Mouse, modifiers, static_cast<int>(button)};
    }
    static InputBinding wheel(uint8_t modifiers = Mod::None) noexcept { return {Kind::Wheel, modifiers, 0}; }
    static InputBinding key(Key key, uint8_t modifiers = Mod::None) noexcept {
        return {Kind::Key, modifiers, static_cast<int>(key)};
    }
    static InputBinding click(MouseButton button, uint8_t modifiers = Mod::None) noexcept {
        return {Kind::MouseClick, modifiers, static_cast<int>(button)};
    }
    static InputBinding doubleClick(MouseButton button, uint8_t modifiers = Mod::None) noexcept {
        return {Kind::MouseDoubleClick, modifiers, static_cast<int>(button)};
    }
    static InputBinding touch(TouchGesture gesture) noexcept {
        return {Kind::Touch, Mod::None, static_cast<int>(gesture)};
    }

    bool operator==(const InputBinding&) const = default;
};

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------
enum class ControlAction : uint8_t {
    // Camera drags, as in CesiumJS: Mouse bindings (Zoom also accepts Wheel)
    // and Touch bindings.
    Spin,  // grab the globe and turn it under the cursor / finger (touch: Drag)
    Zoom,  // dolly toward the point under the cursor (touch: Pinch)
    Tilt,  // orbit around the point under the cursor: sideways turns, up/down
           // tilts (touch: TwoFingerDrag, which only tilts)
    Look,  // turn the camera in place (free look)
    Twist, // turn the view around the point between two fingers (touch: Twist)

    // Camera keys (Key bindings, held down). Not part of CesiumJS.
    MoveForward,
    MoveBackward,
    MoveLeft,
    MoveRight,
    ZoomIn,
    ZoomOut,

    // Camera one-shots (Key / MouseClick / MouseDoubleClick / Tap bindings).
    ResetView, // fly back to the initial view (CesiumJS "Home")
    FlyTo,     // fly to the point under the cursor and move closer to it
    Pick,      // print the feature under the cursor

    // Lighting (Key bindings, held down).
    SunAzimuthDecrease,
    SunAzimuthIncrease,
    SunElevationDecrease,
    SunElevationIncrease,

    // Run-time settings (Key / click bindings).
    ToggleFullscreen,
    ToggleVsync,
    ToggleDiskCache,
    QualityAuto,
    QualityLow,
    QualityMedium,
    QualityHigh,
    QualityUltra,
    // Scene mode (Key bindings, one-shots): morph to the 3D globe, the 2D map
    // or Columbus view (2.5D).
    SceneMode3D,
    SceneMode2D,
    SceneModeColumbus,

    // Simulation clock (Key bindings, one-shots).
    ClockTogglePlay, // pause / resume the clock
    ClockFaster,     // double the multiplier (from 1x when paused or at 0)
    ClockSlower,     // halve the multiplier
    ClockReverse,    // flip the direction of time
    // Camera follows the entity under the cursor / the last picked one; again
    // to let go.
    ToggleTracking,

    Quit,

    Count
};

inline constexpr std::size_t kControlActionCount = static_cast<std::size_t>(ControlAction::Count);

// An action can be switched off without losing its bindings, and bound to any
// number of inputs.
struct ActionControl {
    bool enabled = true;
    std::vector<InputBinding> bindings;

    bool operator==(const ActionControl&) const = default;
};

// ---------------------------------------------------------------------------
// All controls: which action each input triggers, and how the camera feels.
// Defaults follow CesiumJS (ScreenSpaceCameraController):
//
//   left drag                          spin the globe
//   right drag, wheel                  zoom toward the cursor
//   middle drag, Ctrl + left/right     tilt
//   Shift + left drag                  look around
//   double click                       fly to the point (extra)
//
// Touch, as CesiumJS: one finger spins, pinch zooms, two fingers dragging
// together tilt, twisting two fingers turns the view; tap picks and double tap
// flies to the point.
//   R                                  fly home (extra)
//
// plus the viewer's own keys (WASD / arrows, Q E, P or click to pick, the sun,
// F V C, 0-4, Esc). Every action can be disabled or remapped at any time with
// GlobeViewer::setControls().
// ---------------------------------------------------------------------------
struct CESIUM_BGFX_API ControlSettings {
    ControlSettings();

    bool operator==(const ControlSettings&) const = default;

    // Master switch. When false the viewer ignores the keyboard and mouse
    // altogether (including Quit; closing the window still works).
    bool enabled = true;

    std::array<ActionControl, kControlActionCount> actions;

    ActionControl& operator[](ControlAction action) noexcept { return actions[static_cast<std::size_t>(action)]; }
    const ActionControl& operator[](ControlAction action) const noexcept {
        return actions[static_cast<std::size_t>(action)];
    }

    // Chainable helpers.
    ControlSettings& setEnabled(ControlAction action, bool enabled);
    // Replaces the action's bindings.
    ControlSettings& bind(ControlAction action, std::vector<InputBinding> bindings);
    ControlSettings& addBinding(ControlAction action, const InputBinding& binding);
    // Removes every binding (the action stays enabled but nothing triggers it).
    ControlSettings& unbind(ControlAction action);
    // Restores the default bindings and enabled state of one action.
    ControlSettings& reset(ControlAction action);
    // Restores everything, including the values below.
    ControlSettings& resetAll();

    // --- Feel ------------------------------------------------------------
    // Zoom toward the point under the cursor instead of the screen centre.
    bool zoomToCursor = true;
    // Zoom drag: false = dragging up zooms in, true = dragging down zooms in.
    bool invertZoomDrag = false;

    // Multipliers on the built-in speeds (1 = default).
    double zoomSensitivity = 1.0;
    double tiltSensitivity = 1.0;
    double lookSensitivity = 1.0;
    double keyboardSpeed = 1.0; // pan and zoom keys

    // Momentum after releasing a drag or wheel tick, 0 (none) to just below 1
    // (long glide). Same meaning as CesiumJS inertiaSpin / inertiaZoom.
    double inertiaSpin = 0.9; // spin, tilt and look
    double inertiaZoom = 0.8; // zoom drag and wheel

    // Keep the camera above the surface (the loaded 3D tiles). Only checked
    // below collisionCheckHeight (metres above the ellipsoid).
    bool enableCollisionDetection = true;
    double collisionClearance = 2.0;
    double collisionCheckHeight = 15000.0;

    // Limits for the distance between camera and its look-at point.
    double minimumZoomDistance = 5.0;
    double maximumZoomDistance = 40000000.0;

    // Seconds for ResetView and FlyTo. 0 = jump.
    double flyToDuration = 1.5;
};

// Name of an action, e.g. "Spin" or "ToggleFullscreen".
CESIUM_BGFX_API const char* actionName(ControlAction action) noexcept;

// Readable form of a binding, e.g. "Ctrl + Left drag", "Wheel", "R".
CESIUM_BGFX_API std::string toString(const InputBinding& binding);

// All bindings of an action joined by ", ", or "" when disabled or unbound.
CESIUM_BGFX_API std::string describe(const ControlSettings& controls, ControlAction action);

} // namespace cesium_bgfx
