#include <cesium_bgfx/GlobeCamera.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <glm/geometric.hpp>

#include <cmath>
#include <cstdio>

namespace {

int failures = 0;

void check(bool condition, const char* what, double heading) {
    if (!condition) {
        std::fprintf(stderr, "FAIL (heading %.0f): %s\n", heading, what);
        ++failures;
    }
}

// Drag the mouse and report how the camera moved along its own screen axes.
void drag(double headingDeg, double dx, double dy, double& right, double& forward) {
    cesium_bgfx::GlobeCamera camera;
    camera.setTarget(10.0, 20.0, 0.0, 10000.0, headingDeg, -89.0);
    const glm::dvec3 before = camera.getPositionEcef();
    const glm::dvec3 screenRight = camera.getRightEcef();
    const glm::dvec3 screenUp = camera.getUpEcef();

    camera.onMouseButton(GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
    camera.onCursorPos(100.0, 100.0);
    camera.onCursorPos(100.0 + dx, 100.0 + dy);

    const glm::dvec3 moved = camera.getPositionEcef() - before;
    right = glm::dot(moved, screenRight);
    forward = glm::dot(moved, screenUp);
}

} // namespace

int main() {
    // The ground must follow the cursor whatever direction the camera faces.
    for (const double heading : {0.0, 90.0, 180.0, 270.0, 45.0}) {
        double right = 0.0;
        double forward = 0.0;
        drag(heading, 50.0, 0.0, right, forward);
        check(right < 0.0 && std::abs(forward) < 0.05 * -right, "drag right", heading);
        drag(heading, 0.0, 50.0, right, forward);
        check(forward > 0.0 && std::abs(right) < 0.05 * forward, "drag down", heading);
    }

    cesium_bgfx::GlobeCamera camera;

    camera.setTarget(540.0, 0.0, 0.0, 1000.0, 0.0, -45.0);
    check(std::abs(std::abs(camera.getTargetLongitudeDeg()) - 180.0) < 1e-6, "longitude wrap", 0.0);

    // Near ground level, tall mountains ~300 km away must still be inside the frustum.
    camera.setTarget(0.0, 0.0, 0.0, 5.0, 0.0, -2.0);
    check(camera.getFarPlane() > 300000.0, "far plane at ground level", 0.0);

    if (failures == 0) {
        std::printf("camera tests passed\n");
    }
    return failures == 0 ? 0 : 1;
}
