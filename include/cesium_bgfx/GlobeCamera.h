#pragma once

#include <cesium_bgfx/Export.h>
#include <Cesium3DTilesSelection/ViewState.h>
#include <CesiumGeospatial/Ellipsoid.h>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

struct GLFWwindow;

namespace cesium_bgfx {

// Double-precision WGS84 globe camera with smooth orbit, pan, and exponential zoom.
// Produces Relative-to-Eye (RTE) view matrices and altitude-adaptive near/far planes.
class CESIUM_BGFX_API GlobeCamera {
public:
    GlobeCamera();

    void setTarget(
        double longitudeDeg,
        double latitudeDeg,
        double targetHeightMeters,
        double distanceMeters,
        double headingDeg,
        double pitchDeg);

    // A camera pose (target point plus orbit around it).
    struct View {
        double longitudeDeg = 0.0;
        double latitudeDeg = 0.0;
        double targetHeightMeters = 0.0;
        double distanceMeters = 0.0;
        double headingDeg = 0.0;
        double pitchDeg = 0.0;
    };

    // Moves the camera without changing the pose the 'R' key resets to.
    void setView(const View& view);
    View getView() const noexcept;

    void attachToWindow(GLFWwindow* window);

    // Process continuous keyboard input and update camera ECEF pose.
    void update(GLFWwindow* window, double deltaTimeSeconds, uint32_t viewportWidth, uint32_t viewportHeight);

    // Double-precision ECEF pose
    const glm::dvec3& getPositionEcef() const noexcept { return _positionEcef; }
    const glm::dvec3& getForwardEcef() const noexcept { return _forwardEcef; }
    const glm::dvec3& getUpEcef() const noexcept { return _upEcef; }
    glm::dvec3 getRightEcef() const noexcept;
    glm::dvec3 getLocalUpEcef() const noexcept;

    // Screen pixel (x, y) -> double-precision ECEF ray
    void screenToRay(
        double mouseX,
        double mouseY,
        uint32_t viewportWidth,
        uint32_t viewportHeight,
        glm::dvec3& outOriginEcef,
        glm::dvec3& outDirectionEcef) const noexcept;

    double getAltitudeMeters() const noexcept { return _altitudeMeters; }
    double getNearPlane() const noexcept { return _nearPlane; }
    double getFarPlane() const noexcept { return _farPlane; }
    double getVerticalFovRad() const noexcept { return _verticalFovRad; }

    double getTargetLongitudeDeg() const noexcept;
    double getTargetLatitudeDeg() const noexcept;
    double getDistanceMeters() const noexcept { return _distanceMeters; }

    // Pure rotation view matrix (eye at origin) for Relative-to-Eye rendering.
    glm::mat4 getViewMatrixRte() const noexcept;

    // Right-handed perspective projection matching bgfx's clip-space depth convention.
    glm::mat4 getProjectionMatrix(
        uint32_t viewportWidth,
        uint32_t viewportHeight,
        bool homogeneousDepth) const noexcept;

    // Build a Cesium ViewState in double precision for Tileset traversal.
    Cesium3DTilesSelection::ViewState createCesiumViewState(
        uint32_t viewportWidth,
        uint32_t viewportHeight) const;

    // Input handlers (invoked by GLFW callbacks)
    void onMouseButton(int button, int action, int mods);
    void onCursorPos(double x, double y);
    void onScroll(double yOffset);

private:
    // Slide the target along the ground, relative to the current heading.
    // Arguments are angles (radians of arc on the globe).
    void moveTarget(double right, double forward);
    void recomputePose();
    void updateNearFarPlanes();

    // Target on/near WGS84 ellipsoid (radians / meters)
    double _targetLonRad = 0.0;
    double _targetLatRad = 0.0;
    double _targetHeight = 0.0;

    // Orbit parameters in local ENU frame around target
    double _distanceMeters = 15000.0;
    double _headingRad = 0.0;    // 0 = looking North, +PI/2 = looking East
    double _pitchRad = -0.7854;  // Negative = looking downward (-45 deg)

    double _verticalFovRad = 1.0471975512; // 60 degrees

    // Cached ECEF camera basis (double precision)
    glm::dvec3 _positionEcef{0.0};
    glm::dvec3 _forwardEcef{0.0, 0.0, -1.0};
    glm::dvec3 _upEcef{0.0, 1.0, 0.0};

    double _altitudeMeters = 15000.0;
    double _nearPlane = 1.0;
    double _farPlane = 1000000.0;

    // Initial state for reset ('R' key)
    double _initLonDeg = -122.4194;
    double _initLatDeg = 37.7749;
    double _initHeight = 0.0;
    double _initDist = 15000.0;
    double _initHeadingDeg = 0.0;
    double _initPitchDeg = -45.0;

    // Mouse interaction state
    bool _panning = false;
    bool _orbiting = false;
    double _lastMouseX = 0.0;
    double _lastMouseY = 0.0;
    bool _hasLastMouse = false;
};

} // namespace cesium_bgfx
