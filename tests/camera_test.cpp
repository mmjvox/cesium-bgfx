// Camera motions, mouse/keyboard bindings, inertia and remapping, driven
// through InputController's event functions. No window or GPU needed.
#include <cesium_bgfx/ControlSettings.h>
#include <cesium_bgfx/GlobeCamera.h>
#include <cesium_bgfx/InputController.h>

#include <CesiumGeospatial/Ellipsoid.h>

#include <glm/geometric.hpp>

#include <cmath>
#include <cstdio>
#include <string>

using namespace cesium_bgfx;

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

constexpr uint32_t kWidth = 1000;
constexpr uint32_t kHeight = 800;
constexpr double kFrame = 1.0 / 60.0;

// A camera, its controller, and a cursor in the middle of the window.
struct Rig {
    GlobeCamera camera;
    InputController input{camera};
    ControlSettings controls;

    explicit Rig(double headingDeg = 0.0, double pitchDeg = -60.0, double distance = 10000.0,
                 double longitude = 10.0, double latitude = 20.0) {
        camera.setTarget(longitude, latitude, 0.0, distance, headingDeg, pitchDeg);
        controls.flyToDuration = 1.0;
        input.setSettings(controls);
        input.setViewport(kWidth, kHeight);
        input.onCursorPos(500.0, 400.0);
    }

    void apply() { input.setSettings(controls); }
    void frames(int count) {
        for (int i = 0; i < count; ++i) {
            input.update(kFrame);
        }
    }
    void cursor(double x, double y) { input.onCursorPos(x, y); }
    // Drags in steps, one frame per step.
    void drag(MouseButton button, double dx, double dy, uint8_t mods = Mod::None, int steps = 5) {
        input.onMouseButton(button, true, mods);
        for (int i = 0; i < steps; ++i) {
            input.onCursorPos(cursorX + dx / steps, cursorY + dy / steps);
            cursorX += dx / steps;
            cursorY += dy / steps;
            input.update(kFrame);
        }
        input.onMouseButton(button, false, mods);
    }
    void click(MouseButton button = MouseButton::Left) {
        input.onMouseButton(button, true, 0);
        input.onMouseButton(button, false, 0);
    }
    void tap(Key key) {
        input.onKey(key, true);
        input.onKey(key, false);
    }
    double cursorX = 500.0;
    double cursorY = 400.0;
};

double moved(const glm::dvec3& a, const glm::dvec3& b) { return glm::length(a - b); }

bool near(double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; }

// ---------------------------------------------------------------------------
void spinTests() {
    // The ground follows the cursor whatever direction the camera faces.
    for (const double heading : {0.0, 90.0, 180.0, 270.0, 45.0}) {
        for (const bool horizontal : {true, false}) {
            Rig rig(heading, -89.0);
            const glm::dvec3 before = rig.camera.getPositionEcef();
            const glm::dvec3 screenRight = rig.camera.getRightEcef();
            const glm::dvec3 screenUp = rig.camera.getUpEcef();
            rig.controls.inertiaSpin = 0.0;
            rig.apply();
            rig.drag(MouseButton::Left, horizontal ? 50.0 : 0.0, horizontal ? 0.0 : 50.0);
            const glm::dvec3 delta = rig.camera.getPositionEcef() - before;
            const double right = glm::dot(delta, screenRight);
            const double forward = glm::dot(delta, screenUp);
            const std::string tag = " (heading " + std::to_string(static_cast<int>(heading)) + ")";
            if (horizontal) {
                check(right < 0.0 && std::abs(forward) < 0.05 * -right, "drag right moves camera left" + tag);
            } else {
                check(forward > 0.0 && std::abs(right) < 0.05 * forward, "drag down moves camera forward" + tag);
            }
        }
    }

    // The grabbed point stays exactly under the cursor.
    {
        Rig rig(30.0, -50.0, 20000.0);
        rig.controls.inertiaSpin = 0.0;
        rig.apply();
        rig.cursorX = 620.0;
        rig.cursorY = 300.0;
        rig.cursor(rig.cursorX, rig.cursorY);
        const auto grabbed = rig.camera.pickEllipsoid(620.0, 300.0, kWidth, kHeight, 0.0);
        check(grabbed.has_value(), "grab point exists");
        rig.drag(MouseButton::Left, -140.0, 90.0, Mod::None, 12);
        const auto after = rig.camera.pickEllipsoid(rig.cursorX, rig.cursorY, kWidth, kHeight, 0.0);
        check(grabbed && after && moved(*grabbed, *after) < 5.0, "grabbed point stays under the cursor");
    }

    // Spinning from orbit works too.
    {
        Rig rig(0.0, -89.0, 20000000.0);
        rig.controls.inertiaSpin = 0.0;
        rig.apply();
        const double lon = rig.camera.getTargetLongitudeDeg();
        rig.drag(MouseButton::Left, 100.0, 0.0);
        check(rig.camera.getTargetLongitudeDeg() < lon, "spin from orbit moves the globe");
    }

    // Inertia: keeps gliding after release, then stops; none when 0.
    for (const double inertia : {0.9, 0.0}) {
        Rig rig(0.0, -60.0, 20000.0);
        rig.controls.inertiaSpin = inertia;
        rig.apply();
        rig.drag(MouseButton::Left, 80.0, 40.0, Mod::None, 10);
        const glm::dvec3 released = rig.camera.getPositionEcef();
        rig.frames(10);
        const double glided = moved(released, rig.camera.getPositionEcef());
        rig.frames(600);
        const glm::dvec3 settled = rig.camera.getPositionEcef();
        rig.frames(60);
        check(moved(settled, rig.camera.getPositionEcef()) < 1e-3, "glide settles");
        if (inertia > 0.0) {
            check(glided > 1.0, "spin inertia glides after release");
        } else {
            check(glided < 1e-6, "no inertia when inertiaSpin is 0");
        }
    }

    // Holding still before releasing cancels the glide.
    {
        Rig rig(0.0, -60.0, 20000.0);
        rig.input.onMouseButton(MouseButton::Left, true, 0);
        for (int i = 0; i < 5; ++i) {
            rig.cursorX += 10.0;
            rig.cursor(rig.cursorX, rig.cursorY);
            rig.frames(1);
        }
        rig.frames(20);
        rig.input.onMouseButton(MouseButton::Left, false, 0);
        const glm::dvec3 released = rig.camera.getPositionEcef();
        rig.frames(30);
        check(moved(released, rig.camera.getPositionEcef()) < 1.0, "no glide after holding still");
    }
}

void zoomTests() {
    // Wheel zoom goes toward the point under the cursor.
    {
        Rig rig(20.0, -55.0, 10000.0);
        rig.controls.inertiaZoom = 0.0;
        rig.apply();
        rig.cursor(700.0, 250.0);
        const auto point = rig.camera.pickEllipsoid(700.0, 250.0, kWidth, kHeight, 0.0);
        const double distance = rig.camera.getDistanceMeters();
        rig.input.onScroll(3.0);
        const auto after = rig.camera.pickEllipsoid(700.0, 250.0, kWidth, kHeight, 0.0);
        check(rig.camera.getDistanceMeters() < distance * 0.7, "wheel zooms in");
        check(point && after && moved(*point, *after) < 5.0, "zoom keeps the cursor point in place (off by " + std::to_string(point && after ? moved(*point, *after) : -1.0) + " m)");
        rig.input.onScroll(-3.0);
        check(near(rig.camera.getDistanceMeters(), distance, distance * 1e-6), "zoom out undoes zoom in");
    }

    // Without zoomToCursor the centre stays put.
    {
        Rig rig(0.0, -55.0, 10000.0);
        rig.controls.inertiaZoom = 0.0;
        rig.controls.zoomToCursor = false;
        rig.apply();
        rig.cursor(800.0, 100.0);
        const double lon = rig.camera.getTargetLongitudeDeg();
        const double lat = rig.camera.getTargetLatitudeDeg();
        rig.input.onScroll(2.0);
        check(near(rig.camera.getTargetLongitudeDeg(), lon, 1e-9) &&
                  near(rig.camera.getTargetLatitudeDeg(), lat, 1e-9),
              "zoomToCursor off zooms to the centre");
    }

    // Wheel inertia glides and accumulates to the same total.
    {
        Rig rig(0.0, -55.0, 10000.0);
        rig.input.onScroll(1.0);
        const double first = rig.camera.getDistanceMeters();
        check(first == 10000.0, "wheel with inertia starts gliding on the next frame");
        rig.frames(200);
        check(near(rig.camera.getDistanceMeters(), 10000.0 * std::exp(-0.18), 5.0), "wheel glide covers one notch");
    }

    // Right drag zooms: up zooms in, down out; invertible.
    {
        Rig rig(0.0, -55.0, 10000.0);
        rig.controls.inertiaZoom = 0.0;
        rig.apply();
        rig.drag(MouseButton::Right, 0.0, -100.0);
        check(rig.camera.getDistanceMeters() < 10000.0, "right drag up zooms in");
        Rig out(0.0, -55.0, 10000.0);
        out.controls.inertiaZoom = 0.0;
        out.apply();
        out.drag(MouseButton::Right, 0.0, 100.0);
        check(out.camera.getDistanceMeters() > 10000.0, "right drag down zooms out");
        Rig inv(0.0, -55.0, 10000.0);
        inv.controls.inertiaZoom = 0.0;
        inv.controls.invertZoomDrag = true;
        inv.apply();
        inv.drag(MouseButton::Right, 0.0, 100.0);
        check(inv.camera.getDistanceMeters() < 10000.0, "invertZoomDrag flips the drag");
    }

    // Distance limits.
    {
        Rig rig(0.0, -55.0, 100.0);
        rig.controls.inertiaZoom = 0.0;
        rig.controls.minimumZoomDistance = 50.0;
        rig.controls.maximumZoomDistance = 500.0;
        rig.apply();
        for (int i = 0; i < 20; ++i) {
            rig.input.onScroll(3.0);
        }
        check(rig.camera.getDistanceMeters() >= 50.0 - 1e-9, "minimum zoom distance");
        for (int i = 0; i < 40; ++i) {
            rig.input.onScroll(-3.0);
        }
        check(rig.camera.getDistanceMeters() <= 500.0 + 1e-9, "maximum zoom distance");
    }
}

void tiltAndLookTests() {
    // Middle drag tilts: up raises the view, right turns it clockwise.
    {
        Rig rig(0.0, -60.0, 10000.0);
        rig.controls.inertiaSpin = 0.0;
        rig.apply();
        const GlobeCamera::View before = rig.camera.getView();
        rig.drag(MouseButton::Middle, 0.0, -60.0);
        check(rig.camera.getView().pitchDeg > before.pitchDeg + 5.0, "tilt up raises the pitch");
        rig.drag(MouseButton::Middle, 60.0, 0.0);
        check(rig.camera.getView().headingDeg > before.headingDeg + 5.0, "tilt right increases the heading");
    }
    // Ctrl + left drag tilts too, and does not spin.
    {
        Rig rig(0.0, -60.0, 10000.0);
        rig.controls.inertiaSpin = 0.0;
        rig.apply();
        rig.input.onKey(Key::LeftControl, true);
        const double pitch = rig.camera.getView().pitchDeg;
        rig.drag(MouseButton::Left, 0.0, -60.0, Mod::Ctrl);
        rig.input.onKey(Key::LeftControl, false);
        check(rig.camera.getView().pitchDeg > pitch + 5.0, "Ctrl + left drag tilts");
    }
    // Tilting cannot go above the horizon.
    {
        Rig rig(0.0, -60.0, 10000.0);
        rig.controls.inertiaSpin = 0.0;
        rig.apply();
        rig.drag(MouseButton::Middle, 0.0, -2000.0, Mod::None, 40);
        check(rig.camera.getView().pitchDeg <= -1.9, "tilt stops at the horizon");
    }
    // Shift + left drag looks: the camera stays, the view turns like a grabbed picture.
    {
        Rig rig(0.0, -30.0, 10000.0);
        rig.controls.inertiaSpin = 0.0;
        rig.apply();
        const glm::dvec3 position = rig.camera.getPositionEcef();
        const GlobeCamera::View before = rig.camera.getView();
        rig.input.onKey(Key::LeftShift, true);
        rig.drag(MouseButton::Left, 100.0, 0.0, Mod::Shift);
        check(moved(position, rig.camera.getPositionEcef()) < 1e-3, "look keeps the camera in place");
        check(rig.camera.getView().headingDeg < before.headingDeg - 1.0, "look right turns the view left");
        rig.drag(MouseButton::Left, 0.0, 400.0, Mod::Shift, 20);
        rig.input.onKey(Key::LeftShift, false);
        check(rig.camera.getView().pitchDeg > before.pitchDeg + 5.0, "look can raise the view above tilt's limit");
        check(moved(position, rig.camera.getPositionEcef()) < 1e-3, "look still keeps the camera in place");
    }
}

void bindingTests() {
    // Disabling an action stops it; re-enabling brings it back.
    {
        Rig rig;
        rig.controls.setEnabled(ControlAction::Spin, false);
        rig.apply();
        const glm::dvec3 before = rig.camera.getPositionEcef();
        rig.drag(MouseButton::Left, 80.0, 0.0);
        rig.frames(30);
        check(moved(before, rig.camera.getPositionEcef()) < 1e-6, "disabled Spin does nothing");
        rig.controls.setEnabled(ControlAction::Spin, true);
        rig.apply();
        rig.drag(MouseButton::Left, 80.0, 0.0);
        check(moved(before, rig.camera.getPositionEcef()) > 1.0, "re-enabled Spin works");
    }

    // Remap: spin on the right button; the left button then does nothing.
    {
        Rig rig;
        rig.controls.bind(ControlAction::Zoom, {});
        rig.controls.bind(ControlAction::Spin, {InputBinding::mouse(MouseButton::Right)});
        rig.controls.inertiaSpin = 0.0;
        rig.apply();
        const glm::dvec3 before = rig.camera.getPositionEcef();
        rig.drag(MouseButton::Left, 80.0, 0.0);
        check(moved(before, rig.camera.getPositionEcef()) < 1e-6, "left drag is unbound after remapping");
        rig.drag(MouseButton::Right, 80.0, 0.0);
        check(moved(before, rig.camera.getPositionEcef()) > 1.0, "right drag spins after remapping");
    }

    // Modifiers must match exactly: Shift + left is Look, not Spin.
    {
        Rig rig(0.0, -30.0, 10000.0);
        rig.controls.inertiaSpin = 0.0;
        rig.apply();
        rig.input.onKey(Key::LeftShift, true);
        const glm::dvec3 before = rig.camera.getPositionEcef();
        rig.drag(MouseButton::Left, 80.0, 0.0, Mod::Shift);
        rig.input.onKey(Key::LeftShift, false);
        check(moved(before, rig.camera.getPositionEcef()) < 1e-3, "Shift + left does not spin");
        // Same button with an unlisted modifier does nothing at all.
        rig.input.onKey(Key::LeftAlt, true);
        const GlobeCamera::View view = rig.camera.getView();
        rig.drag(MouseButton::Left, 80.0, 0.0, Mod::Alt);
        rig.input.onKey(Key::LeftAlt, false);
        check(moved(before, rig.camera.getPositionEcef()) < 1e-3 &&
                  near(view.headingDeg, rig.camera.getView().headingDeg, 1e-9),
              "an unbound modifier combination does nothing");
    }

    // Wheel needs its binding; a modifier can be required.
    {
        Rig rig;
        rig.controls.inertiaZoom = 0.0;
        rig.controls.bind(ControlAction::Zoom, {InputBinding::wheel(Mod::Ctrl)});
        rig.apply();
        rig.input.onScroll(2.0);
        check(rig.camera.getDistanceMeters() == 10000.0, "plain wheel ignored when Ctrl + wheel is bound");
        rig.input.onKey(Key::LeftControl, true);
        rig.input.onScroll(2.0);
        rig.input.onKey(Key::LeftControl, false);
        check(rig.camera.getDistanceMeters() < 10000.0, "Ctrl + wheel zooms");
    }

    // Keys: held movement, remapped; releasing stops it.
    {
        Rig rig(0.0, -89.0, 10000.0);
        const glm::dvec3 before = rig.camera.getPositionEcef();
        rig.input.onKey(Key::W, true);
        rig.frames(30);
        rig.input.onKey(Key::W, false);
        const glm::dvec3 after = rig.camera.getPositionEcef();
        check(moved(before, after) > 10.0, "W moves the camera");
        rig.frames(30);
        check(moved(after, rig.camera.getPositionEcef()) < 1e-9, "releasing W stops");
        rig.controls.bind(ControlAction::MoveForward, {InputBinding::key(Key::I)});
        rig.apply();
        rig.input.onKey(Key::W, true);
        rig.frames(30);
        rig.input.onKey(Key::W, false);
        check(moved(after, rig.camera.getPositionEcef()) < 1e-9, "W is unbound after remapping");
        rig.input.onKey(Key::I, true);
        rig.frames(30);
        rig.input.onKey(Key::I, false);
        check(moved(after, rig.camera.getPositionEcef()) > 10.0, "I moves after remapping");
    }

    // Held-key actions report through isActive().
    {
        Rig rig;
        check(!rig.input.isActive(ControlAction::SunAzimuthIncrease), "sun key idle");
        rig.input.onKey(Key::RightBracket, true);
        check(rig.input.isActive(ControlAction::SunAzimuthIncrease), "sun key held");
        rig.controls.setEnabled(ControlAction::SunAzimuthIncrease, false);
        rig.apply();
        check(!rig.input.isActive(ControlAction::SunAzimuthIncrease), "disabled sun key not active");
    }

    // One-shot actions fire once per press.
    {
        Rig rig;
        check(!rig.input.consume(ControlAction::Pick), "nothing picked yet");
        rig.tap(Key::P);
        check(rig.input.consume(ControlAction::Pick), "P picks");
        check(!rig.input.consume(ControlAction::Pick), "pick is consumed once");
        rig.click();
        check(rig.input.consume(ControlAction::Pick), "a click picks");
        rig.drag(MouseButton::Left, 30.0, 0.0);
        check(!rig.input.consume(ControlAction::Pick), "a drag does not pick");

        rig.tap(Key::F);
        check(rig.input.consume(ControlAction::ToggleFullscreen), "F toggles fullscreen");
        rig.input.onKey(Key::V, true);
        rig.input.onKey(Key::V, true); // auto-repeat
        rig.input.onKey(Key::V, false);
        check(rig.input.consume(ControlAction::ToggleVsync) && !rig.input.consume(ControlAction::ToggleVsync),
              "key repeat fires once");

        rig.controls.setEnabled(ControlAction::Pick, false);
        rig.apply();
        rig.tap(Key::P);
        rig.click();
        check(!rig.input.consume(ControlAction::Pick), "disabled Pick never fires");
    }

    // Double click needs two quick clicks in place.
    {
        Rig rig;
        rig.click();
        rig.frames(5);
        rig.click();
        check(rig.input.consume(ControlAction::FlyTo), "double click flies to");
        rig.click();
        rig.frames(60);
        rig.click();
        check(!rig.input.consume(ControlAction::FlyTo), "slow clicks are not a double click");
        rig.frames(60);
        rig.click();
        rig.input.onCursorPos(560.0, 400.0);
        rig.click();
        check(!rig.input.consume(ControlAction::FlyTo), "clicks apart are not a double click");
    }

    // Master switch.
    {
        Rig rig;
        rig.controls.enabled = false;
        rig.apply();
        const glm::dvec3 before = rig.camera.getPositionEcef();
        rig.drag(MouseButton::Left, 80.0, 0.0);
        rig.input.onScroll(3.0);
        rig.tap(Key::P);
        rig.tap(Key::Escape);
        rig.frames(10);
        check(moved(before, rig.camera.getPositionEcef()) < 1e-9 && !rig.input.consume(ControlAction::Pick) &&
                  !rig.input.consume(ControlAction::Quit),
              "controls.enabled = false ignores all input");
    }

    // Defaults can be restored.
    {
        ControlSettings controls;
        controls.unbind(ControlAction::Tilt).setEnabled(ControlAction::Look, false);
        controls.reset(ControlAction::Tilt);
        check(controls[ControlAction::Tilt].bindings.size() == 4, "reset restores one action's bindings");
        controls.resetAll();
        check(controls == ControlSettings(), "resetAll restores everything");
    }
}

void touchTests() {
    // One finger spins like the left mouse button.
    {
        Rig rig(0.0, -89.0);
        rig.controls.inertiaSpin = 0.0;
        rig.apply();
        const glm::dvec3 before = rig.camera.getPositionEcef();
        const glm::dvec3 screenRight = rig.camera.getRightEcef();
        rig.input.onFingerDown(1, 500.0, 400.0);
        for (int i = 1; i <= 5; ++i) {
            rig.input.onFingerMove(1, 500.0 + 10.0 * i, 400.0);
            rig.frames(1);
        }
        rig.input.onFingerUp(1);
        check(glm::dot(rig.camera.getPositionEcef() - before, screenRight) < -1.0, "one-finger drag spins the globe");
    }
    // ... and glides after release.
    {
        Rig rig(0.0, -60.0, 20000.0);
        rig.input.onFingerDown(1, 500.0, 400.0);
        for (int i = 1; i <= 8; ++i) {
            rig.input.onFingerMove(1, 500.0 + 10.0 * i, 400.0 + 4.0 * i);
            rig.frames(1);
        }
        rig.input.onFingerUp(1);
        const glm::dvec3 released = rig.camera.getPositionEcef();
        rig.frames(10);
        check(moved(released, rig.camera.getPositionEcef()) > 1.0, "touch drag glides after release");
    }
    // Pinch: spreading zooms in, pinching zooms out; the point between the fingers stays put.
    {
        Rig rig(10.0, -55.0, 10000.0);
        const auto point = rig.camera.pickEllipsoid(550.0, 400.0, kWidth, kHeight, 0.0);
        rig.input.onFingerDown(1, 500.0, 400.0);
        rig.input.onFingerDown(2, 600.0, 400.0);
        rig.input.onFingerMove(2, 700.0, 400.0); // spread: 100 -> 200 px
        check(rig.camera.getDistanceMeters() < 6000.0 && rig.camera.getDistanceMeters() > 4000.0, "spreading zooms in");
        const auto after = rig.camera.pickEllipsoid(550.0, 400.0, kWidth, kHeight, 0.0);
        check(point && after && moved(*point, *after) < 5.0, "pinch zooms toward the fingers");
        rig.input.onFingerMove(2, 600.0, 400.0); // back
        check(near(rig.camera.getDistanceMeters(), 10000.0, 5.0), "pinching back restores the distance");
        rig.input.onFingerUp(2);
        rig.input.onFingerUp(1);
    }
    // Two fingers moving together tilt; moving up raises the view.
    {
        Rig rig(0.0, -60.0, 10000.0);
        const double pitch = rig.camera.getView().pitchDeg;
        const double heading = rig.camera.getView().headingDeg;
        rig.input.onFingerDown(1, 450.0, 400.0);
        rig.input.onFingerDown(2, 550.0, 400.0);
        rig.input.onFingerMove(1, 450.0, 340.0);
        rig.input.onFingerMove(2, 550.0, 340.0);
        check(rig.camera.getView().pitchDeg > pitch + 5.0, "two fingers up raise the pitch");
        check(near(rig.camera.getView().headingDeg, heading, 0.1), "tilting does not turn the heading");
        rig.input.onFingerUp(1);
        rig.input.onFingerUp(2);
    }
    // Twisting turns the view; clockwise fingers turn the scene clockwise
    // (the heading decreases).
    {
        Rig rig(0.0, -60.0, 10000.0);
        const double heading = rig.camera.getView().headingDeg;
        rig.input.onFingerDown(1, 450.0, 400.0);
        rig.input.onFingerDown(2, 550.0, 400.0);
        // Clockwise on screen (y down): the right finger goes down, the left one up.
        rig.input.onFingerMove(2, 546.0, 430.0);
        rig.input.onFingerMove(1, 454.0, 370.0);
        check(rig.camera.getView().headingDeg < heading - 5.0, "twist turns the view");
        rig.input.onFingerUp(1);
        rig.input.onFingerUp(2);
    }
    // A pinch whose fingers drift a little neither tilts nor turns the view: only the zoom applies.
    {
        Rig rig(0.0, -60.0, 10000.0);
        const double pitch = rig.camera.getView().pitchDeg;
        const double heading = rig.camera.getView().headingDeg;
        rig.input.onFingerDown(1, 500.0, 400.0);
        rig.input.onFingerDown(2, 600.0, 400.0);
        // Spread 100 -> 200 px while the hand drifts down and the fingers rotate a few degrees.
        rig.input.onFingerMove(2, 690.0, 415.0);
        rig.input.onFingerMove(1, 495.0, 395.0);
        rig.input.onFingerMove(2, 700.0, 420.0);
        rig.input.onFingerMove(1, 490.0, 398.0);
        check(rig.camera.getDistanceMeters() < 7000.0, "a drifting pinch still zooms");
        check(near(rig.camera.getView().pitchDeg, pitch, 0.5), "a pinch does not tilt");
        check(near(rig.camera.getView().headingDeg, heading, 0.5), "a pinch does not turn the view");
        rig.input.onFingerUp(1);
        rig.input.onFingerUp(2);
    }
    // A two-finger drag tilts without zooming, even though the fingers move one at a time.
    {
        Rig rig(0.0, -60.0, 10000.0);
        rig.input.onFingerDown(1, 450.0, 400.0);
        rig.input.onFingerDown(2, 550.0, 400.0);
        for (int i = 1; i <= 6; ++i) {
            rig.input.onFingerMove(1, 450.0, 400.0 - 10.0 * i);
            rig.input.onFingerMove(2, 550.0, 400.0 - 10.0 * i);
        }
        check(near(rig.camera.getDistanceMeters(), 10000.0, 5.0), "a two-finger drag does not zoom");
        rig.input.onFingerUp(1);
        rig.input.onFingerUp(2);
    }
    // Taps.
    {
        Rig rig;
        rig.input.onFingerDown(1, 300.0, 300.0);
        rig.frames(3);
        rig.input.onFingerUp(1);
        check(rig.input.consume(ControlAction::Pick), "tap picks");
        check(!rig.input.consume(ControlAction::FlyTo), "a single tap does not fly");
        rig.frames(5);
        rig.input.onFingerDown(1, 302.0, 301.0);
        rig.input.onFingerUp(1);
        check(rig.input.consume(ControlAction::FlyTo), "double tap flies to");
        rig.input.consume(ControlAction::Pick); // each tap of the pair picks
        rig.input.onFingerDown(1, 300.0, 300.0);
        rig.input.onFingerMove(1, 360.0, 300.0);
        rig.input.onFingerUp(1);
        check(!rig.input.consume(ControlAction::Pick), "a drag is not a tap");
        rig.input.onFingerDown(1, 300.0, 300.0);
        rig.frames(30);
        rig.input.onFingerUp(1);
        check(!rig.input.consume(ControlAction::Pick), "a long press is not a tap");
        rig.input.onFingerDown(1, 300.0, 300.0);
        rig.input.onFingerDown(2, 400.0, 300.0);
        rig.input.onFingerUp(2);
        rig.input.onFingerUp(1);
        check(!rig.input.consume(ControlAction::Pick), "a two-finger touch is not a tap");
    }
    // Bindings: disable and remap touch gestures.
    {
        Rig rig;
        rig.controls.setEnabled(ControlAction::Zoom, false);
        rig.apply();
        rig.input.onFingerDown(1, 500.0, 400.0);
        rig.input.onFingerDown(2, 600.0, 400.0);
        rig.input.onFingerMove(2, 700.0, 400.0);
        check(rig.camera.getDistanceMeters() == 10000.0, "disabled Zoom ignores pinch");
        rig.input.onFingerUp(1);
        rig.input.onFingerUp(2);

        Rig remap;
        remap.controls.unbind(ControlAction::Spin);
        remap.controls.bind(ControlAction::Tilt, {InputBinding::touch(TouchGesture::Drag)});
        remap.controls.inertiaSpin = 0.0;
        remap.apply();
        const glm::dvec3 before = remap.camera.getPositionEcef();
        const double pitch = remap.camera.getView().pitchDeg;
        remap.input.onFingerDown(1, 500.0, 400.0);
        remap.input.onFingerMove(1, 500.0, 340.0);
        remap.input.onFingerUp(1);
        check(remap.camera.getView().pitchDeg > pitch + 5.0, "one-finger drag remapped to Tilt");
        (void)before;

        Rig off;
        off.controls.enabled = false;
        off.apply();
        off.input.onFingerDown(1, 500.0, 400.0);
        off.input.onFingerMove(1, 580.0, 400.0);
        off.input.onFingerUp(1);
        off.input.onFingerDown(1, 300.0, 300.0);
        off.input.onFingerUp(1);
        check(moved(off.camera.getPositionEcef(), Rig().camera.getPositionEcef()) < 1e-6 &&
                  !off.input.consume(ControlAction::Pick),
              "controls.enabled = false ignores touch");
    }
    check(toString(InputBinding::touch(TouchGesture::Pinch)) == "Pinch", "toString touch");
}

void flightTests() {
    // ResetView flies home over flyToDuration.
    {
        Rig rig;
        rig.controls.inertiaSpin = 0.0;
        rig.apply();
        rig.drag(MouseButton::Left, 200.0, 100.0);
        rig.input.onScroll(4.0);
        rig.frames(5);
        check(moved(rig.camera.getPositionEcef(), Rig().camera.getPositionEcef()) > 100.0, "camera moved away from home");
        rig.tap(Key::R);
        rig.frames(2);
        check(rig.camera.isFlying(), "R starts a flight");
        rig.frames(80);
        check(!rig.camera.isFlying(), "the flight ends");
        check(moved(rig.camera.getPositionEcef(), Rig().camera.getPositionEcef()) < 1.0, "R returns to the home view");
    }
    // User input cancels a flight.
    {
        Rig rig;
        rig.camera.flyTo({50.0, 40.0, 0.0, 5000.0, 90.0, -30.0}, 5.0);
        rig.frames(10);
        check(rig.camera.isFlying(), "flying");
        rig.drag(MouseButton::Left, 20.0, 0.0);
        check(!rig.camera.isFlying(), "dragging cancels the flight");
    }
    // A flight takes the short way round the antimeridian.
    {
        GlobeCamera camera;
        camera.setTarget(170.0, 0.0, 0.0, 1000.0, 0.0, -45.0);
        camera.flyTo({-170.0, 0.0, 0.0, 1000.0, 0.0, -45.0}, 1.0);
        camera.update(0.5);
        check(std::abs(std::abs(camera.getTargetLongitudeDeg()) - 180.0) < 1.0, "flight crosses the antimeridian");
        camera.update(1.0);
        check(near(camera.getTargetLongitudeDeg(), -170.0, 1e-6), "flight ends at the target");
    }
    // flyTo(0) jumps.
    {
        GlobeCamera camera;
        camera.flyTo({15.0, 25.0, 0.0, 3000.0, 10.0, -40.0}, 0.0);
        check(!camera.isFlying() && near(camera.getTargetLongitudeDeg(), 15.0, 1e-9), "zero duration jumps");
    }
}

void collisionTests() {
    GlobeCamera camera;
    camera.setTarget(10.0, 20.0, 0.0, 200.0, 0.0, -10.0);
    const double altitude = camera.getAltitudeMeters();
    check(altitude < 100.0, "test camera starts low");

    camera.setSurfaceHeightBelow(100.0);
    camera.update(kFrame);
    const auto carto = CesiumGeospatial::Ellipsoid::WGS84.cartesianToCartographic(camera.getPositionEcef());
    check(carto && carto->height >= 100.0 + camera.getLimits().collisionClearanceMeters - 1e-6,
          "camera is lifted above the surface");

    // Off: no change.
    GlobeCamera other;
    other.setTarget(10.0, 20.0, 0.0, 200.0, 0.0, -10.0);
    GlobeCamera::Limits limits = other.getLimits();
    limits.collisionDetection = false;
    other.setLimits(limits);
    other.setSurfaceHeightBelow(100.0);
    other.update(kFrame);
    check(near(other.getAltitudeMeters(), altitude, 1e-6), "collision detection can be turned off");

    // Not checked above collisionCheckHeight.
    GlobeCamera high;
    high.setTarget(10.0, 20.0, 0.0, 50000.0, 0.0, -80.0);
    const double highAltitude = high.getAltitudeMeters();
    high.setSurfaceHeightBelow(60000.0);
    high.update(kFrame);
    check(near(high.getAltitudeMeters(), highAltitude, 1e-6), "no collision check above collisionCheckHeight");
}

// Below sea level: no height is assumed for the ground.
void deepPlaceTests() {
    const auto heightOf = [](const GlobeCamera& c) {
        return CesiumGeospatial::Ellipsoid::WGS84.cartesianToCartographic(c.getPositionEcef())->height;
    };

    // Dead Sea shore (-430 m): a camera below the floor is lifted to it...
    GlobeCamera lake;
    lake.setTarget(35.5, 31.5, -460.0, 50.0, 0.0, -10.0);
    check(heightOf(lake) < -430.0, "deep test camera starts under the floor");
    lake.setSurfaceHeightBelow(-430.0);
    lake.update(kFrame);
    check(near(heightOf(lake), -430.0 + lake.getLimits().collisionClearanceMeters, 1e-3),
          "camera is lifted to a floor below sea level");

    // ...and one above it is left alone.
    GlobeCamera above;
    above.setTarget(35.5, 31.5, -400.0, 50.0, 0.0, -10.0);
    const double before = heightOf(above);
    above.setSurfaceHeightBelow(-430.0);
    above.update(kFrame);
    check(near(heightOf(above), before, 1e-6), "camera above a deep floor is not moved");

    // An ocean trench floor at -10900 m.
    GlobeCamera trench;
    trench.setTarget(142.2, 11.3, -10950.0, 30.0, 0.0, -5.0);
    trench.setSurfaceHeightBelow(-10900.0);
    trench.update(kFrame);
    check(heightOf(trench) >= -10900.0 + trench.getLimits().collisionClearanceMeters - 1e-3,
          "camera is kept above a trench floor");

    // translate() moves the camera by the given vector and keeps its orientation.
    GlobeCamera mover;
    mover.setTarget(10.0, 20.0, 100.0, 500.0, 30.0, -20.0);
    const glm::dvec3 start = mover.getPositionEcef();
    const glm::dvec3 forward = mover.getForwardEcef();
    const glm::dvec3 delta = mover.getLocalUpEcef() * 25.0;
    mover.translate(delta);
    check(glm::length(mover.getPositionEcef() - (start + delta)) < 1e-4, "translate moves the camera");
    check(glm::dot(mover.getForwardEcef(), forward) > 0.999999, "translate keeps the heading and pitch");
}

void miscTests() {
    GlobeCamera camera;

    camera.setTarget(540.0, 0.0, 0.0, 1000.0, 0.0, -45.0);
    check(std::abs(std::abs(camera.getTargetLongitudeDeg()) - 180.0) < 1e-6, "longitude wrap");

    // Near ground level, tall mountains ~300 km away must still be inside the frustum.
    camera.setTarget(0.0, 0.0, 0.0, 5.0, 0.0, -2.0);
    check(camera.getFarPlane() > 300000.0, "far plane at ground level");

    // Looking up is allowed with look(); the camera does not move.
    camera.setTarget(0.0, 0.0, 0.0, 1000.0, 0.0, -10.0);
    const glm::dvec3 position = camera.getPositionEcef();
    camera.look(0.0, 0.5);
    check(camera.getView().pitchDeg > 0.0 && moved(position, camera.getPositionEcef()) < 1e-6, "look above the horizon");

    // Rotating about the globe keeps the distance and altitude.
    camera.setTarget(0.0, 0.0, 0.0, 1000.0, 0.0, -45.0);
    const double altitude = camera.getAltitudeMeters();
    camera.rotateAboutGlobe({0.0, 0.0, 1.0}, 0.01);
    check(near(camera.getTargetLongitudeDeg(), 0.01 * 180.0 / 3.14159265358979323846, 1e-6), "rotate about the polar axis");
    check(near(camera.getAltitudeMeters(), altitude, 1.0), "rotation keeps the altitude");

    // Names and descriptions.
    check(std::string(actionName(ControlAction::Spin)) == "Spin", "actionName");
    check(toString(InputBinding::mouse(MouseButton::Left, Mod::Ctrl | Mod::Shift)) == "Ctrl + Shift + Left drag", "toString drag");
    check(toString(InputBinding::key(Key::F5)) == "F5" && toString(InputBinding::wheel()) == "Wheel", "toString key/wheel");
    check(describe(ControlSettings(), ControlAction::Zoom) == "Right drag, Wheel, Pinch", "describe");
    ControlSettings off;
    off.setEnabled(ControlAction::Zoom, false);
    check(describe(off, ControlAction::Zoom).empty(), "describe of a disabled action is empty");
}

} // namespace

int main() {
    spinTests();
    zoomTests();
    tiltAndLookTests();
    bindingTests();
    touchTests();
    flightTests();
    collisionTests();
    deepPlaceTests();
    miscTests();
    if (failures == 0) {
        std::printf("camera tests passed\n");
    }
    return failures == 0 ? 0 : 1;
}
