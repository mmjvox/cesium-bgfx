#include <cesium_bgfx/ControlSettings.h>

#include <utility>

namespace cesium_bgfx {

namespace {

std::vector<InputBinding> defaultBindings(ControlAction action) {
    using B = InputBinding;
    switch (action) {
        case ControlAction::Spin:
            return {B::mouse(MouseButton::Left), B::touch(TouchGesture::Drag)};
        case ControlAction::Zoom:
            return {B::mouse(MouseButton::Right), B::wheel(), B::touch(TouchGesture::Pinch)};
        case ControlAction::Tilt:
            return {B::mouse(MouseButton::Middle), B::mouse(MouseButton::Left, Mod::Ctrl),
                    B::mouse(MouseButton::Right, Mod::Ctrl), B::touch(TouchGesture::TwoFingerDrag)};
        case ControlAction::Look:
            return {B::mouse(MouseButton::Left, Mod::Shift)};
        case ControlAction::Twist:
            return {B::touch(TouchGesture::Twist)};
        case ControlAction::MoveForward:
            return {B::key(Key::W), B::key(Key::Up)};
        case ControlAction::MoveBackward:
            return {B::key(Key::S), B::key(Key::Down)};
        case ControlAction::MoveLeft:
            return {B::key(Key::A), B::key(Key::Left)};
        case ControlAction::MoveRight:
            return {B::key(Key::D), B::key(Key::Right)};
        case ControlAction::ZoomIn:
            return {B::key(Key::E)};
        case ControlAction::ZoomOut:
            return {B::key(Key::Q)};
        case ControlAction::ResetView:
            return {B::key(Key::R)};
        case ControlAction::FlyTo:
            return {B::doubleClick(MouseButton::Left), B::touch(TouchGesture::DoubleTap)};
        case ControlAction::Pick:
            return {B::click(MouseButton::Left), B::key(Key::P), B::touch(TouchGesture::Tap)};
        case ControlAction::SunAzimuthDecrease:
            return {B::key(Key::LeftBracket)};
        case ControlAction::SunAzimuthIncrease:
            return {B::key(Key::RightBracket)};
        case ControlAction::SunElevationDecrease:
            return {B::key(Key::Minus)};
        case ControlAction::SunElevationIncrease:
            return {B::key(Key::Equal)};
        case ControlAction::ToggleFullscreen:
            return {B::key(Key::F)};
        case ControlAction::ToggleVsync:
            return {B::key(Key::V)};
        case ControlAction::ToggleDiskCache:
            return {B::key(Key::C)};
        case ControlAction::QualityAuto:
            return {B::key(Key::Num0)};
        case ControlAction::QualityLow:
            return {B::key(Key::Num1)};
        case ControlAction::QualityMedium:
            return {B::key(Key::Num2)};
        case ControlAction::QualityHigh:
            return {B::key(Key::Num3)};
        case ControlAction::QualityUltra:
            return {B::key(Key::Num4)};
        case ControlAction::SceneMode3D:
            return {B::key(Key::F1)};
        case ControlAction::SceneMode2D:
            return {B::key(Key::F2)};
        case ControlAction::SceneModeColumbus:
            return {B::key(Key::F3)};
        case ControlAction::ClockTogglePlay:
            return {B::key(Key::Space)};
        case ControlAction::ClockFaster:
            return {B::key(Key::Period)};
        case ControlAction::ClockSlower:
            return {B::key(Key::Comma)};
        case ControlAction::ClockReverse:
            return {B::key(Key::Backslash)};
        case ControlAction::ToggleTracking:
            return {B::key(Key::T)};
        case ControlAction::Quit:
            return {B::key(Key::Escape)};
        case ControlAction::Count:
            break;
    }
    return {};
}

std::string keyName(int code) {
    if (code >= static_cast<int>(Key::A) && code <= static_cast<int>(Key::Z)) {
        return std::string(1, static_cast<char>(code));
    }
    if (code >= static_cast<int>(Key::Num0) && code <= static_cast<int>(Key::Num9)) {
        return std::string(1, static_cast<char>(code));
    }
    if (code >= static_cast<int>(Key::F1) && code <= static_cast<int>(Key::F12)) {
        return "F" + std::to_string(code - static_cast<int>(Key::F1) + 1);
    }
    switch (static_cast<Key>(code)) {
        case Key::Space: return "Space";
        case Key::Apostrophe: return "'";
        case Key::Comma: return ",";
        case Key::Minus: return "-";
        case Key::Period: return ".";
        case Key::Slash: return "/";
        case Key::Semicolon: return ";";
        case Key::Equal: return "=";
        case Key::LeftBracket: return "[";
        case Key::Backslash: return "\\";
        case Key::RightBracket: return "]";
        case Key::GraveAccent: return "`";
        case Key::Escape: return "Esc";
        case Key::Enter: return "Enter";
        case Key::Tab: return "Tab";
        case Key::Backspace: return "Backspace";
        case Key::Insert: return "Insert";
        case Key::Delete: return "Delete";
        case Key::Right: return "Right";
        case Key::Left: return "Left";
        case Key::Down: return "Down";
        case Key::Up: return "Up";
        case Key::PageUp: return "PageUp";
        case Key::PageDown: return "PageDown";
        case Key::Home: return "Home";
        case Key::End: return "End";
        case Key::LeftShift: return "LShift";
        case Key::LeftControl: return "LCtrl";
        case Key::LeftAlt: return "LAlt";
        case Key::RightShift: return "RShift";
        case Key::RightControl: return "RCtrl";
        case Key::RightAlt: return "RAlt";
        default: return "Key" + std::to_string(code);
    }
}

const char* buttonName(int code) {
    switch (static_cast<MouseButton>(code)) {
        case MouseButton::Left: return "Left";
        case MouseButton::Right: return "Right";
        case MouseButton::Middle: return "Middle";
    }
    return "Button";
}

} // namespace

ControlSettings::ControlSettings() {
    for (std::size_t i = 0; i < kControlActionCount; ++i) {
        actions[i].bindings = defaultBindings(static_cast<ControlAction>(i));
    }
}

ControlSettings& ControlSettings::setEnabled(ControlAction action, bool isEnabled) {
    (*this)[action].enabled = isEnabled;
    return *this;
}

ControlSettings& ControlSettings::bind(ControlAction action, std::vector<InputBinding> bindings) {
    (*this)[action].bindings = std::move(bindings);
    return *this;
}

ControlSettings& ControlSettings::addBinding(ControlAction action, const InputBinding& binding) {
    (*this)[action].bindings.push_back(binding);
    return *this;
}

ControlSettings& ControlSettings::unbind(ControlAction action) {
    (*this)[action].bindings.clear();
    return *this;
}

ControlSettings& ControlSettings::reset(ControlAction action) {
    (*this)[action] = ActionControl{true, defaultBindings(action)};
    return *this;
}

ControlSettings& ControlSettings::resetAll() {
    *this = ControlSettings();
    return *this;
}

const char* actionName(ControlAction action) noexcept {
    switch (action) {
        case ControlAction::Spin: return "Spin";
        case ControlAction::Zoom: return "Zoom";
        case ControlAction::Tilt: return "Tilt";
        case ControlAction::Look: return "Look";
        case ControlAction::Twist: return "Twist";
        case ControlAction::MoveForward: return "MoveForward";
        case ControlAction::MoveBackward: return "MoveBackward";
        case ControlAction::MoveLeft: return "MoveLeft";
        case ControlAction::MoveRight: return "MoveRight";
        case ControlAction::ZoomIn: return "ZoomIn";
        case ControlAction::ZoomOut: return "ZoomOut";
        case ControlAction::ResetView: return "ResetView";
        case ControlAction::FlyTo: return "FlyTo";
        case ControlAction::Pick: return "Pick";
        case ControlAction::SunAzimuthDecrease: return "SunAzimuthDecrease";
        case ControlAction::SunAzimuthIncrease: return "SunAzimuthIncrease";
        case ControlAction::SunElevationDecrease: return "SunElevationDecrease";
        case ControlAction::SunElevationIncrease: return "SunElevationIncrease";
        case ControlAction::ToggleFullscreen: return "ToggleFullscreen";
        case ControlAction::ToggleVsync: return "ToggleVsync";
        case ControlAction::ToggleDiskCache: return "ToggleDiskCache";
        case ControlAction::QualityAuto: return "QualityAuto";
        case ControlAction::QualityLow: return "QualityLow";
        case ControlAction::QualityMedium: return "QualityMedium";
        case ControlAction::QualityHigh: return "QualityHigh";
        case ControlAction::QualityUltra: return "QualityUltra";
        case ControlAction::SceneMode3D: return "SceneMode3D";
        case ControlAction::SceneMode2D: return "SceneMode2D";
        case ControlAction::SceneModeColumbus: return "SceneModeColumbus";
        case ControlAction::ClockTogglePlay: return "ClockTogglePlay";
        case ControlAction::ClockFaster: return "ClockFaster";
        case ControlAction::ClockSlower: return "ClockSlower";
        case ControlAction::ClockReverse: return "ClockReverse";
        case ControlAction::ToggleTracking: return "ToggleTracking";
        case ControlAction::Quit: return "Quit";
        case ControlAction::Count: break;
    }
    return "";
}

std::string toString(const InputBinding& binding) {
    std::string text;
    if (binding.modifiers & Mod::Ctrl) {
        text += "Ctrl + ";
    }
    if (binding.modifiers & Mod::Shift) {
        text += "Shift + ";
    }
    if (binding.modifiers & Mod::Alt) {
        text += "Alt + ";
    }
    switch (binding.kind) {
        case InputBinding::Kind::None: return "";
        case InputBinding::Kind::Mouse: return text + buttonName(binding.code) + " drag";
        case InputBinding::Kind::Wheel: return text + "Wheel";
        case InputBinding::Kind::Key: return text + keyName(binding.code);
        case InputBinding::Kind::MouseClick: return text + buttonName(binding.code) + " click";
        case InputBinding::Kind::MouseDoubleClick: return text + buttonName(binding.code) + " double-click";
        case InputBinding::Kind::Touch:
            switch (static_cast<TouchGesture>(binding.code)) {
                case TouchGesture::Drag: return "Touch drag";
                case TouchGesture::Pinch: return "Pinch";
                case TouchGesture::TwoFingerDrag: return "Two-finger drag";
                case TouchGesture::Twist: return "Twist";
                case TouchGesture::Tap: return "Tap";
                case TouchGesture::DoubleTap: return "Double tap";
            }
            return "Touch";
    }
    return text;
}

std::string describe(const ControlSettings& controls, ControlAction action) {
    const ActionControl& control = controls[action];
    std::string text;
    if (!control.enabled) {
        return text;
    }
    for (const InputBinding& binding : control.bindings) {
        const std::string part = toString(binding);
        if (!part.empty()) {
            text += (text.empty() ? "" : ", ") + part;
        }
    }
    return text;
}

} // namespace cesium_bgfx
