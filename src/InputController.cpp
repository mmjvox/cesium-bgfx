#include <cesium_bgfx/InputController.h>

#include <CesiumGeospatial/Ellipsoid.h>

#include <glm/geometric.hpp>

#include <algorithm>
#include <bitset>
#include <cmath>
#include <optional>
#include <vector>

namespace cesium_bgfx {

namespace {

constexpr std::size_t kKeyCount = 512;

constexpr double kClickSlopPixels = 4.0;
constexpr double kDoubleClickSeconds = 0.35;
constexpr double kTiltRadiansPerPixel = 0.005;
constexpr double kWheelLogStep = 0.18;        // distance factor per wheel notch: exp(-0.18)
constexpr double kZoomDragLogPerPixel = 0.005;
constexpr double kKeyPanRate = 0.6;           // fraction of an Earth radius per second, at that distance
constexpr double kKeyZoomRate = 1.5;          // e-folds of distance per second
constexpr double kVelocityBlend = 0.6;        // weight of the newest frame in the drag velocity
constexpr int kTouchButton = -2;              // gestureButton of a one-finger drag
constexpr double kTouchSlopPixels = 10.0;
constexpr double kPinchDecidePixels = 8.0;    // finger movement that decides what a two-finger gesture is
constexpr double kBothFingersPixels = 4.0;    // both fingers must move this far before the gesture is classified...
constexpr double kOneFingerFarPixels = 48.0;  // ...unless one of them has moved this far
constexpr double kTwistEnablePixels = 28.0;   // rotation (as arc length) needed to turn on twist during a pinch
constexpr double kTapSeconds = 0.3;
constexpr double kDoubleTapSeconds = 0.35;
constexpr double kDoubleTapDistance = 30.0;
constexpr double kPi = 3.14159265358979323846;

enum class Gesture { None, Spin, Zoom, Tilt, Look };

ControlAction actionOf(Gesture gesture) {
    switch (gesture) {
        case Gesture::Spin: return ControlAction::Spin;
        case Gesture::Zoom: return ControlAction::Zoom;
        case Gesture::Tilt: return ControlAction::Tilt;
        case Gesture::Look: return ControlAction::Look;
        case Gesture::None: break;
    }
    return ControlAction::Count;
}

// CesiumJS: velocity falls off as exp(-tau t) with tau = (1 - inertia) * 25.
double decayRate(double inertia) { return (1.0 - std::clamp(inertia, 0.0, 0.999)) * 25.0; }

// Distance travelled while a velocity decays for dt seconds.
double glideStep(double velocity, double tau, double dt) { return velocity * (1.0 - std::exp(-tau * dt)) / tau; }

// The modifier a modifier key itself stands for (0 for other keys).
uint8_t ownModifier(int code) {
    switch (static_cast<Key>(code)) {
        case Key::LeftShift:
        case Key::RightShift: return Mod::Shift;
        case Key::LeftControl:
        case Key::RightControl: return Mod::Ctrl;
        case Key::LeftAlt:
        case Key::RightAlt: return Mod::Alt;
        default: return 0;
    }
}

} // namespace

struct InputController::State {
    explicit State(GlobeCamera& cam) : camera(cam) { applyLimits(); }

    GlobeCamera& camera;
    ControlSettings settings;

    uint32_t viewportWidth = 1;
    uint32_t viewportHeight = 1;
    double clock = 0.0;
    double lastDelta = 1.0 / 60.0;
    PointerHook pointerHook;
    bool hookDragging = false;

    // Devices.
    double x = 0.0;
    double y = 0.0;
    bool hasCursor = false;
    std::bitset<kKeyCount> keys;
    bool mouseDown[3] = {};
    struct Press {
        double x = 0.0;
        double y = 0.0;
        uint8_t modifiers = 0;
        bool moved = false;
    };
    Press press[3];
    int lastClickButton = -1;
    double lastClickTime = -1e9;
    double lastClickX = 0.0;
    double lastClickY = 0.0;
    std::bitset<kControlActionCount> triggered;

    // Touch.
    struct Finger {
        int64_t id = 0;
        double x = 0.0;
        double y = 0.0;
        double startX = 0.0;
        double startY = 0.0;
        double downTime = 0.0;
        bool moved = false;
    };
    std::vector<Finger> fingers;
    bool multiTouchSeen = false; // a second finger went down since the first
    bool twoFingers = false;
    double pinchDistance = 0.0;
    double pinchAngle = 0.0;
    double pinchX = 0.0;
    double pinchY = 0.0;
    // A two-finger gesture is classified by its first movement so that a pinch does not also tilt or
    // rotate the view (and a two-finger drag does not zoom): Undecided until the fingers have moved
    // kPinchDecidePixels, then Pinch (zoom, plus twist once it is clearly deliberate) or Drag (tilt).
    enum class TwoFingerMode { Undecided, Pinch, Drag };
    TwoFingerMode twoFingerMode = TwoFingerMode::Undecided;
    double accPinch = 0.0;  // pixels the fingers moved apart or together
    double accTwist = 0.0;  // pixels of arc the fingers turned around their midpoint
    double accDrag = 0.0;   // pixels the midpoint moved
    bool twistOn = false;
    double startAx = 0.0, startAy = 0.0, startBx = 0.0, startBy = 0.0; // the fingers when the gesture began
    std::optional<glm::dvec3> touchPivot;
    double lastTapTime = -1e9;
    double lastTapX = 0.0;
    double lastTapY = 0.0;

    // The drag in progress.
    Gesture gesture = Gesture::None;
    int gestureButton = -1;
    std::optional<glm::dvec3> point; // the grabbed / zoom / pivot point
    double groundHeight = 0.0;       // ground height the point was found with

    // Movement this frame, and the smoothed velocity (per second) it implies.
    glm::dvec3 accumRotation{0.0};
    double accumHeading = 0.0;
    double accumPitch = 0.0;
    double accumZoom = 0.0;
    glm::dvec3 rotationVelocity{0.0};
    double headingVelocity = 0.0;
    double pitchVelocity = 0.0;
    double zoomVelocity = 0.0; // ln(distance factor) per second
    std::optional<glm::dvec3> zoomPoint;

    // What keeps gliding after the button was released.
    Gesture glide = Gesture::None;
    std::optional<glm::dvec3> glidePoint;

    // ---- helpers ------------------------------------------------------
    void applyLimits() {
        GlobeCamera::Limits limits;
        limits.minDistanceMeters = settings.minimumZoomDistance;
        limits.maxDistanceMeters = settings.maximumZoomDistance;
        limits.collisionDetection = settings.enableCollisionDetection;
        limits.collisionClearanceMeters = settings.collisionClearance;
        limits.collisionCheckHeightMeters = settings.collisionCheckHeight;
        camera.setLimits(limits);
    }

    bool actionOn(ControlAction action) const { return settings.enabled && settings[action].enabled; }

    uint8_t modifiers() const {
        uint8_t mods = 0;
        if (keys[static_cast<int>(Key::LeftShift)] || keys[static_cast<int>(Key::RightShift)]) {
            mods |= Mod::Shift;
        }
        if (keys[static_cast<int>(Key::LeftControl)] || keys[static_cast<int>(Key::RightControl)]) {
            mods |= Mod::Ctrl;
        }
        if (keys[static_cast<int>(Key::LeftAlt)] || keys[static_cast<int>(Key::RightAlt)]) {
            mods |= Mod::Alt;
        }
        return mods;
    }

    bool bindingHeld(const InputBinding& binding) const {
        if (binding.kind == InputBinding::Kind::Key) {
            if (binding.code < 0 || binding.code >= static_cast<int>(kKeyCount) || !keys[binding.code]) {
                return false;
            }
            return static_cast<uint8_t>(modifiers() & ~ownModifier(binding.code)) == binding.modifiers;
        }
        if (binding.kind == InputBinding::Kind::Mouse) {
            return binding.code >= 0 && binding.code <= 2 && mouseDown[binding.code] &&
                   modifiers() == binding.modifiers;
        }
        return false;
    }

    bool held(ControlAction action) const {
        if (!actionOn(action)) {
            return false;
        }
        for (const InputBinding& binding : settings[action].bindings) {
            if (bindingHeld(binding)) {
                return true;
            }
        }
        return false;
    }

    // Marks every enabled action that has a binding of this exact form.
    void fire(InputBinding::Kind kind, int code, uint8_t mods) {
        for (std::size_t i = 0; i < kControlActionCount; ++i) {
            const auto action = static_cast<ControlAction>(i);
            if (!actionOn(action)) {
                continue;
            }
            for (const InputBinding& binding : settings[action].bindings) {
                if (binding.kind == kind && binding.code == code && binding.modifiers == mods) {
                    triggered.set(i);
                    break;
                }
            }
        }
    }

    std::optional<glm::dvec3> groundAt(double px, double py, double height) const {
        return camera.pickEllipsoid(px, py, viewportWidth, viewportHeight, height);
    }

    Gesture gestureFor(int button, uint8_t mods) const {
        for (const Gesture candidate : {Gesture::Look, Gesture::Tilt, Gesture::Zoom, Gesture::Spin}) {
            const ControlAction action = actionOf(candidate);
            if (!actionOn(action)) {
                continue;
            }
            for (const InputBinding& binding : settings[action].bindings) {
                if (binding.kind == InputBinding::Kind::Mouse && binding.code == button &&
                    binding.modifiers == mods) {
                    return candidate;
                }
            }
        }
        return Gesture::None;
    }

    bool touchBound(ControlAction action, TouchGesture gesture) const {
        if (!actionOn(action)) {
            return false;
        }
        for (const InputBinding& binding : settings[action].bindings) {
            if (binding.kind == InputBinding::Kind::Touch && binding.code == static_cast<int>(gesture)) {
                return true;
            }
        }
        return false;
    }

    Gesture gestureForTouchDrag() const {
        for (const Gesture candidate : {Gesture::Look, Gesture::Tilt, Gesture::Zoom, Gesture::Spin}) {
            if (touchBound(actionOf(candidate), TouchGesture::Drag)) {
                return candidate;
            }
        }
        return Gesture::None;
    }

    void clearMotion() {
        accumRotation = glm::dvec3(0.0);
        accumHeading = accumPitch = accumZoom = 0.0;
        rotationVelocity = glm::dvec3(0.0);
        headingVelocity = pitchVelocity = zoomVelocity = 0.0;
        glide = Gesture::None;
        point.reset();
        zoomPoint.reset();
        glidePoint.reset();
    }

    void beginGesture(Gesture next, int button) {
        camera.cancelFlight();
        clearMotion();
        gesture = next;
        gestureButton = button;
        groundHeight = camera.getGroundHeight();
        switch (next) {
            case Gesture::Spin:
            case Gesture::Tilt:
                point = groundAt(x, y, groundHeight);
                break;
            case Gesture::Zoom:
                if (settings.zoomToCursor) {
                    point = groundAt(x, y, groundHeight);
                }
                break;
            default:
                break;
        }
    }

    // Folds this frame's movement into the smoothed velocity.
    void blendVelocity(double dt) {
        if (dt > 0.0 && gesture != Gesture::None) {
            const double a = kVelocityBlend;
            rotationVelocity = rotationVelocity * (1.0 - a) + accumRotation / dt * a;
            headingVelocity = headingVelocity * (1.0 - a) + accumHeading / dt * a;
            pitchVelocity = pitchVelocity * (1.0 - a) + accumPitch / dt * a;
            zoomVelocity = zoomVelocity * (1.0 - a) + accumZoom / dt * a;
        }
        accumRotation = glm::dvec3(0.0);
        accumHeading = accumPitch = accumZoom = 0.0;
    }

    void endGesture(bool allowGlide) {
        if (gesture == Gesture::None) {
            return;
        }
        blendVelocity(lastDelta);
        const Gesture ended = gesture;
        gesture = Gesture::None;
        gestureButton = -1;

        const bool spinGlide = allowGlide && settings.inertiaSpin > 0.0;
        switch (ended) {
            case Gesture::Spin:
                if (spinGlide && point) {
                    glide = Gesture::Spin;
                }
                break;
            case Gesture::Tilt:
            case Gesture::Look:
                if (spinGlide) {
                    glide = ended;
                    glidePoint = point;
                }
                break;
            case Gesture::Zoom:
                if (allowGlide && settings.inertiaZoom > 0.0) {
                    zoomPoint = point;
                } else {
                    zoomVelocity = 0.0;
                }
                break;
            case Gesture::None:
                break;
        }
        if (glide == Gesture::None) {
            rotationVelocity = glm::dvec3(0.0);
            headingVelocity = pitchVelocity = 0.0;
        }
        point.reset();
    }

    void dragMove(double dx, double dy) {
        switch (gesture) {
            case Gesture::Spin: {
                const std::optional<glm::dvec3> now = point ? groundAt(x, y, groundHeight) : std::nullopt;
                if (point && now) {
                    // Drag the world so the grabbed point is back under the
                    // cursor: turn the globe, or slide the flat map.
                    accumRotation += camera.grab(*point, *now);
                } else if (!point) {
                    // Grabbed empty space: slide along the ground instead.
                    const double earthRadius = CesiumGeospatial::Ellipsoid::WGS84.getMaximumRadius();
                    const double scale = camera.getDistanceMeters() / earthRadius * 0.0018;
                    camera.panGround(-dx * scale, dy * scale);
                }
                break;
            }
            case Gesture::Zoom: {
                const double sign = settings.invertZoomDrag ? -1.0 : 1.0;
                const double step = dy * kZoomDragLogPerPixel * settings.zoomSensitivity * sign;
                camera.zoom(point, std::exp(step));
                accumZoom += step;
                break;
            }
            case Gesture::Tilt: {
                const double k = kTiltRadiansPerPixel * settings.tiltSensitivity;
                camera.orbit(point, dx * k, -dy * k);
                accumHeading += dx * k;
                accumPitch += -dy * k;
                break;
            }
            case Gesture::Look: {
                // The view follows the cursor like a grabbed picture.
                const double perPixel =
                    camera.getVerticalFovRad() / static_cast<double>(std::max(1u, viewportHeight));
                const double k = perPixel * settings.lookSensitivity;
                camera.look(-dx * k, dy * k);
                accumHeading += -dx * k;
                accumPitch += dy * k;
                break;
            }
            case Gesture::None:
                break;
        }
    }

    void stepGlide(double dt) {
        const double tau = decayRate(settings.inertiaSpin);
        const double decay = std::exp(-tau * dt);
        const double k = (1.0 - decay) / tau;
        switch (glide) {
            case Gesture::Spin: {
                // Radians on the globe, meters on a flat map.
                const double unit = camera.getSceneMode() == SceneMode::Scene3D
                                        ? 1.0
                                        : CesiumGeospatial::Ellipsoid::WGS84.getMaximumRadius();
                const double speed = glm::length(rotationVelocity);
                if (speed / tau < 1e-8 * unit) {
                    glide = Gesture::None;
                    break;
                }
                camera.applyGrabMotion(rotationVelocity * k);
                rotationVelocity *= decay;
                break;
            }
            case Gesture::Tilt:
            case Gesture::Look: {
                if (std::hypot(headingVelocity, pitchVelocity) / tau < 1e-5) {
                    glide = Gesture::None;
                    break;
                }
                if (glide == Gesture::Tilt) {
                    camera.orbit(glidePoint, headingVelocity * k, pitchVelocity * k);
                } else {
                    camera.look(headingVelocity * k, pitchVelocity * k);
                }
                headingVelocity *= decay;
                pitchVelocity *= decay;
                break;
            }
            default:
                glide = Gesture::None;
                break;
        }
    }

    void stepZoomGlide(double dt) {
        const double tau = decayRate(settings.inertiaZoom);
        if (std::abs(zoomVelocity) / tau < 1e-4) {
            zoomVelocity = 0.0;
            return;
        }
        camera.zoom(zoomPoint, std::exp(glideStep(zoomVelocity, tau, dt)));
        zoomVelocity *= std::exp(-tau * dt);
    }

    void stepKeys(double dt) {
        const auto axis = [this](ControlAction positive, ControlAction negative) {
            return (held(positive) ? 1.0 : 0.0) - (held(negative) ? 1.0 : 0.0);
        };
        const double forward = axis(ControlAction::MoveForward, ControlAction::MoveBackward);
        const double right = axis(ControlAction::MoveRight, ControlAction::MoveLeft);
        const double out = axis(ControlAction::ZoomOut, ControlAction::ZoomIn);

        if (forward != 0.0 || right != 0.0) {
            camera.cancelFlight();
            const double earthRadius = CesiumGeospatial::Ellipsoid::WGS84.getMaximumRadius();
            const double speed = camera.getDistanceMeters() / earthRadius * kKeyPanRate * dt * settings.keyboardSpeed;
            camera.panGround(right * speed, forward * speed);
        }
        if (out != 0.0) {
            camera.cancelFlight();
            camera.zoom(std::nullopt, std::exp(out * kKeyZoomRate * dt * settings.keyboardSpeed));
        }
    }
};

InputController::InputController(GlobeCamera& camera) : _s(std::make_unique<State>(camera)) {}

InputController::~InputController() = default;

void InputController::setSettings(const ControlSettings& settings) {
    State& s = *_s;
    s.settings = settings;
    s.applyLimits();
    s.endGesture(false);
    s.clearMotion();
    s.triggered.reset();
}

const ControlSettings& InputController::settings() const noexcept { return _s->settings; }

void InputController::setViewport(uint32_t width, uint32_t height) noexcept {
    _s->viewportWidth = std::max(1u, width);
    _s->viewportHeight = std::max(1u, height);
}

void InputController::onMouseButton(MouseButton button, bool pressed, uint8_t modifiers) {
    State& s = *_s;
    const int index = static_cast<int>(button);
    if (index < 0 || index > 2) {
        return;
    }

    if (button == MouseButton::Left && s.pointerHook) {
        if (pressed) {
            if (s.pointerHook(PointerEvent::Down, s.x, s.y)) {
                s.hookDragging = true;
                return;
            }
        } else if (s.hookDragging) {
            s.hookDragging = false;
            s.pointerHook(PointerEvent::Up, s.x, s.y);
            return;
        }
    }

    if (pressed) {
        s.mouseDown[index] = true;
        s.press[index] = {s.x, s.y, modifiers, false};
        if (s.settings.enabled && s.gesture == Gesture::None) {
            const Gesture next = s.gestureFor(index, modifiers);
            if (next != Gesture::None) {
                s.beginGesture(next, index);
            }
        }
        return;
    }

    if (!s.mouseDown[index]) {
        return;
    }
    s.mouseDown[index] = false;
    if (s.gesture != Gesture::None && s.gestureButton == index) {
        s.endGesture(true);
    }
    if (!s.settings.enabled || s.press[index].moved) {
        s.lastClickButton = -1;
        return;
    }

    // A click: pressed and released in place.
    const uint8_t mods = s.press[index].modifiers;
    s.fire(InputBinding::Kind::MouseClick, index, mods);
    const bool second = s.lastClickButton == index && s.clock - s.lastClickTime <= kDoubleClickSeconds &&
                        std::hypot(s.x - s.lastClickX, s.y - s.lastClickY) <= kClickSlopPixels;
    if (second) {
        s.fire(InputBinding::Kind::MouseDoubleClick, index, mods);
        s.lastClickButton = -1;
    } else {
        s.lastClickButton = index;
        s.lastClickTime = s.clock;
        s.lastClickX = s.x;
        s.lastClickY = s.y;
    }
}

void InputController::setPointerHook(PointerHook hook) {
    _s->pointerHook = std::move(hook);
    _s->hookDragging = false;
}

void InputController::onCursorPos(double x, double y) {
    State& s = *_s;
    if (!s.hasCursor) {
        s.x = x;
        s.y = y;
        s.hasCursor = true;
        return;
    }
    const double dx = x - s.x;
    const double dy = y - s.y;
    s.x = x;
    s.y = y;
    if (s.pointerHook) {
        const bool owned = s.pointerHook(PointerEvent::Move, x, y);
        if (owned && s.hookDragging) {
            return;
        }
    }
    for (int i = 0; i < 3; ++i) {
        if (s.mouseDown[i] && !s.press[i].moved &&
            std::hypot(x - s.press[i].x, y - s.press[i].y) > kClickSlopPixels) {
            s.press[i].moved = true;
        }
    }
    if (s.settings.enabled && s.gesture != Gesture::None) {
        s.dragMove(dx, dy);
    }
}

void InputController::onScroll(double yOffset) {
    State& s = *_s;
    if (yOffset == 0.0 || !s.actionOn(ControlAction::Zoom) || s.gesture != Gesture::None) {
        return;
    }
    const uint8_t mods = s.modifiers();
    bool bound = false;
    for (const InputBinding& binding : s.settings[ControlAction::Zoom].bindings) {
        if (binding.kind == InputBinding::Kind::Wheel && binding.modifiers == mods) {
            bound = true;
            break;
        }
    }
    if (!bound) {
        return;
    }

    s.camera.cancelFlight();
    const std::optional<glm::dvec3> toward =
        s.settings.zoomToCursor ? s.groundAt(s.x, s.y, s.camera.getGroundHeight()) : std::nullopt;
    const double step = -yOffset * kWheelLogStep * s.settings.zoomSensitivity;
    if (s.settings.inertiaZoom <= 0.0) {
        s.camera.zoom(toward, std::exp(step));
        return;
    }
    // An impulse that glides for exactly `step` in total.
    s.zoomPoint = toward;
    s.zoomVelocity += step * decayRate(s.settings.inertiaZoom);
}

void InputController::onKey(Key key, bool pressed) {
    State& s = *_s;
    const int code = static_cast<int>(key);
    if (code < 0 || code >= static_cast<int>(kKeyCount)) {
        return;
    }
    if (!pressed) {
        s.keys[code] = false;
        return;
    }
    if (s.keys[code]) {
        return; // auto-repeat
    }
    const uint8_t mods = static_cast<uint8_t>(s.modifiers() & ~ownModifier(code));
    s.keys[code] = true;
    if (s.settings.enabled) {
        s.fire(InputBinding::Kind::Key, code, mods);
    }
}

void InputController::onFocusLost() {
    State& s = *_s;
    s.fingers.clear();
    s.twoFingers = false;
    s.multiTouchSeen = false;
    s.keys.reset();
    for (bool& down : s.mouseDown) {
        down = false;
    }
    s.endGesture(false);
}

void InputController::onFingerDown(int64_t fingerId, double x, double y) {
    State& s = *_s;
    s.fingers.push_back({fingerId, x, y, x, y, s.clock, false});
    if (!s.settings.enabled) {
        return;
    }
    s.x = x;
    s.y = y;
    s.hasCursor = true;

    if (s.fingers.size() == 1) {
        s.multiTouchSeen = false;
        const Gesture next = s.gestureForTouchDrag();
        if (next != Gesture::None && s.gesture == Gesture::None) {
            s.beginGesture(next, kTouchButton);
        }
        return;
    }

    s.multiTouchSeen = true;
    if (s.gesture != Gesture::None && s.gestureButton == kTouchButton) {
        // A second finger ends the one-finger drag.
        s.endGesture(false);
    }
    if (s.fingers.size() == 2 && s.gesture == Gesture::None) {
        s.camera.cancelFlight();
        s.clearMotion();
        const State::Finger& a = s.fingers[0];
        const State::Finger& b = s.fingers[1];
        s.pinchDistance = std::hypot(b.x - a.x, b.y - a.y);
        s.pinchAngle = std::atan2(b.y - a.y, b.x - a.x);
        s.pinchX = (a.x + b.x) * 0.5;
        s.pinchY = (a.y + b.y) * 0.5;
        s.touchPivot = s.groundAt(s.pinchX, s.pinchY, s.camera.getGroundHeight());
        s.twoFingers = true;
        s.twoFingerMode = State::TwoFingerMode::Undecided;
        s.accPinch = s.accTwist = s.accDrag = 0.0;
        s.twistOn = false;
        s.startAx = a.x;
        s.startAy = a.y;
        s.startBx = b.x;
        s.startBy = b.y;
    }
}

void InputController::onFingerMove(int64_t fingerId, double x, double y) {
    State& s = *_s;
    std::size_t index = s.fingers.size();
    for (std::size_t i = 0; i < s.fingers.size(); ++i) {
        if (s.fingers[i].id == fingerId) {
            index = i;
        }
    }
    if (index == s.fingers.size()) {
        return;
    }
    State::Finger& finger = s.fingers[index];
    const double dx = x - finger.x;
    const double dy = y - finger.y;
    finger.x = x;
    finger.y = y;
    if (!finger.moved && std::hypot(x - finger.startX, y - finger.startY) > kTouchSlopPixels) {
        finger.moved = true;
    }
    if (!s.settings.enabled) {
        return;
    }

    if (s.fingers.size() == 1 && s.gesture != Gesture::None && s.gestureButton == kTouchButton) {
        s.x = x;
        s.y = y;
        s.dragMove(dx, dy);
        return;
    }
    if (!s.twoFingers || s.fingers.size() < 2 || index > 1) {
        return;
    }

    const State::Finger& a = s.fingers[0];
    const State::Finger& b = s.fingers[1];
    const double distance = std::hypot(b.x - a.x, b.y - a.y);
    const double angle = std::atan2(b.y - a.y, b.x - a.x);
    const double cx = (a.x + b.x) * 0.5;
    const double cy = (a.y + b.y) * 0.5;
    s.x = cx;
    s.y = cy;

    // Classify the gesture from the total movement since it began. The baselines (pinchDistance, ...)
    // stay at the start while undecided, so nothing is lost once it is decided.
    bool justDecided = false;
    if (s.twoFingerMode == State::TwoFingerMode::Undecided) {
        const double turn = std::remainder(angle - s.pinchAngle, 2.0 * kPi);
        s.accPinch = std::abs(distance - s.pinchDistance);
        s.accTwist = std::abs(turn) * 0.5 * distance;
        s.accDrag = std::hypot(cx - s.pinchX, cy - s.pinchY);
        if (std::max({s.accPinch, s.accTwist, s.accDrag}) < kPinchDecidePixels) {
            return;
        }
        // Fingers arrive one event at a time. With only one finger moved, a twist and a drag look the
        // same, so wait for both to move (or one to move far, which is a pinch).
        const double movedA = std::hypot(a.x - s.startAx, a.y - s.startAy);
        const double movedB = std::hypot(b.x - s.startBx, b.y - s.startBy);
        if (std::min(movedA, movedB) < kBothFingersPixels && std::max(movedA, movedB) < kOneFingerFarPixels) {
            return;
        }
        // Fingers are reported one at a time, so a drag looks half like a twist after the first finger
        // has moved: a moving midpoint wins unless pinch or twist is clearly larger. A real pinch or
        // twist keeps the midpoint nearly still.
        s.twoFingerMode = s.accDrag >= 0.8 * std::max(s.accPinch, s.accTwist) ? State::TwoFingerMode::Drag
                                                                                : State::TwoFingerMode::Pinch;
        justDecided = true;
    }

    if (s.twoFingerMode == State::TwoFingerMode::Pinch) {
        if (s.touchBound(ControlAction::Zoom, TouchGesture::Pinch) && distance > 1.0 && s.pinchDistance > 1.0) {
            // Spreading the fingers brings the view closer.
            const double factor = std::pow(s.pinchDistance / distance, s.settings.zoomSensitivity);
            s.camera.zoom(s.settings.zoomToCursor ? s.touchPivot : std::nullopt, factor);
        }
        // Rotation while pinching is usually an accident of the fingers: it only turns on once it
        // is clearly deliberate, then stays on for the rest of the gesture.
        const double turn = std::remainder(angle - s.pinchAngle, 2.0 * kPi);
        if (!justDecided) {
            s.accTwist += std::abs(turn) * 0.5 * distance;
        }
        if (!s.twistOn && s.accTwist > kTwistEnablePixels) {
            s.twistOn = true;
        }
        if (s.twistOn && s.touchBound(ControlAction::Twist, TouchGesture::Twist)) {
            // The scene turns with the fingers, so the camera turns the other way.
            s.camera.orbit(s.touchPivot, -turn, 0.0);
        }
    } else if (s.touchBound(ControlAction::Tilt, TouchGesture::TwoFingerDrag)) {
        const double k = kTiltRadiansPerPixel * s.settings.tiltSensitivity;
        s.camera.orbit(s.touchPivot, 0.0, -(cy - s.pinchY) * k);
    }
    s.pinchDistance = distance;
    s.pinchAngle = angle;
    s.pinchX = cx;
    s.pinchY = cy;
}

void InputController::onFingerUp(int64_t fingerId) {
    State& s = *_s;
    std::size_t index = s.fingers.size();
    for (std::size_t i = 0; i < s.fingers.size(); ++i) {
        if (s.fingers[i].id == fingerId) {
            index = i;
        }
    }
    if (index == s.fingers.size()) {
        return;
    }
    const State::Finger lifted = s.fingers[index];
    const bool alone = s.fingers.size() == 1 && !s.multiTouchSeen;
    s.fingers.erase(s.fingers.begin() + static_cast<std::ptrdiff_t>(index));

    if (s.gesture != Gesture::None && s.gestureButton == kTouchButton) {
        s.endGesture(true);
    }
    if (s.fingers.size() < 2) {
        s.twoFingers = false;
        s.touchPivot.reset();
    }
    if (s.fingers.empty()) {
        s.multiTouchSeen = false;
    }
    if (!s.settings.enabled || !alone || lifted.moved || s.clock - lifted.downTime > kTapSeconds) {
        return;
    }

    s.x = lifted.x;
    s.y = lifted.y;
    s.fire(InputBinding::Kind::Touch, static_cast<int>(TouchGesture::Tap), 0);
    if (s.clock - s.lastTapTime <= kDoubleTapSeconds &&
        std::hypot(lifted.x - s.lastTapX, lifted.y - s.lastTapY) <= kDoubleTapDistance) {
        s.fire(InputBinding::Kind::Touch, static_cast<int>(TouchGesture::DoubleTap), 0);
        s.lastTapTime = -1e9;
    } else {
        s.lastTapTime = s.clock;
        s.lastTapX = lifted.x;
        s.lastTapY = lifted.y;
    }
}

void InputController::update(double deltaSeconds) {
    State& s = *_s;
    const double dt = std::max(0.0, deltaSeconds);
    s.clock += dt;
    if (dt > 0.0) {
        s.lastDelta = dt;
    }

    if (s.settings.enabled) {
        if (s.triggered[static_cast<std::size_t>(ControlAction::ResetView)]) {
            s.triggered.reset(static_cast<std::size_t>(ControlAction::ResetView));
            s.clearMotion();
            s.camera.flyTo(s.camera.homeView(), s.settings.flyToDuration);
        }

        if (s.gesture != Gesture::None) {
            s.blendVelocity(dt);
        } else if (s.glide != Gesture::None && dt > 0.0) {
            s.stepGlide(dt);
        }
        if (s.gesture != Gesture::Zoom && s.zoomVelocity != 0.0 && dt > 0.0) {
            s.stepZoomGlide(dt);
        }
        s.stepKeys(dt);
    }
    s.camera.update(dt);
}

bool InputController::consume(ControlAction action) {
    const std::size_t index = static_cast<std::size_t>(action);
    if (index >= kControlActionCount || !_s->triggered[index]) {
        return false;
    }
    _s->triggered.reset(index);
    return true;
}

bool InputController::isActive(ControlAction action) const { return _s->held(action); }

double InputController::cursorX() const noexcept { return _s->x; }

double InputController::cursorY() const noexcept { return _s->y; }

} // namespace cesium_bgfx
