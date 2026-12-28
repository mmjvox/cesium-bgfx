#include <cesium_bgfx/GlobeCamera.h>

#include <CesiumGeospatial/Cartographic.h>
#include <CesiumGeospatial/GlobeTransforms.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

namespace cesium_bgfx {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;

constexpr double kMinDistanceMeters = 5.0;
constexpr double kMaxDistanceMeters = 40000000.0; // 40,000 km
constexpr double kMinPitchRad = -89.0 * kDegToRad;
constexpr double kMaxPitchRad = -2.0 * kDegToRad;
constexpr double kMaxLatRad = 89.5 * kDegToRad;

void mouseButtonCallback(GLFWwindow* window, int button, int action, int mods) {
    if (auto* cam = static_cast<GlobeCamera*>(glfwGetWindowUserPointer(window))) {
        cam->onMouseButton(button, action, mods);
    }
}

void cursorPosCallback(GLFWwindow* window, double x, double y) {
    if (auto* cam = static_cast<GlobeCamera*>(glfwGetWindowUserPointer(window))) {
        cam->onCursorPos(x, y);
    }
}

void scrollCallback(GLFWwindow* window, double /*xOffset*/, double yOffset) {
    if (auto* cam = static_cast<GlobeCamera*>(glfwGetWindowUserPointer(window))) {
        cam->onScroll(yOffset);
    }
}

double wrapLongitude(double lonRad) {
    return std::remainder(lonRad, 2.0 * kPi);
}

} // namespace

GlobeCamera::GlobeCamera() {
    setTarget(_initLonDeg, _initLatDeg, _initHeight, _initDist, _initHeadingDeg, _initPitchDeg);
}

void GlobeCamera::setTarget(
    double longitudeDeg,
    double latitudeDeg,
    double targetHeightMeters,
    double distanceMeters,
    double headingDeg,
    double pitchDeg) {
    _initLonDeg = longitudeDeg;
    _initLatDeg = latitudeDeg;
    _initHeight = targetHeightMeters;
    _initDist = distanceMeters;
    _initHeadingDeg = headingDeg;
    _initPitchDeg = pitchDeg;

    setView({longitudeDeg, latitudeDeg, targetHeightMeters, distanceMeters, headingDeg, pitchDeg});
}

void GlobeCamera::setView(const View& view) {
    _targetLonRad = wrapLongitude(view.longitudeDeg * kDegToRad);
    _targetLatRad = std::clamp(view.latitudeDeg * kDegToRad, -kMaxLatRad, kMaxLatRad);
    _targetHeight = view.targetHeightMeters;
    _distanceMeters = std::clamp(view.distanceMeters, kMinDistanceMeters, kMaxDistanceMeters);
    _headingRad = view.headingDeg * kDegToRad;
    _pitchRad = std::clamp(view.pitchDeg * kDegToRad, kMinPitchRad, kMaxPitchRad);

    recomputePose();
}

GlobeCamera::View GlobeCamera::getView() const noexcept {
    return {_targetLonRad * kRadToDeg, _targetLatRad * kRadToDeg, _targetHeight,
            _distanceMeters,           _headingRad * kRadToDeg,   _pitchRad * kRadToDeg};
}

void GlobeCamera::attachToWindow(GLFWwindow* window) {
    glfwSetWindowUserPointer(window, this);
    glfwSetMouseButtonCallback(window, mouseButtonCallback);
    glfwSetCursorPosCallback(window, cursorPosCallback);
    glfwSetScrollCallback(window, scrollCallback);
}

void GlobeCamera::onMouseButton(int button, int action, int mods) {
    const bool pressed = (action == GLFW_PRESS);
    if (button == GLFW_MOUSE_BUTTON_LEFT) {
        if (pressed && (mods & GLFW_MOD_SHIFT)) {
            _orbiting = true;
            _panning = false;
        } else {
            _panning = pressed;
            if (!pressed) {
                _orbiting = false;
            }
        }
    } else if (button == GLFW_MOUSE_BUTTON_RIGHT || button == GLFW_MOUSE_BUTTON_MIDDLE) {
        _orbiting = pressed;
    }

    if (!pressed) {
        _hasLastMouse = false;
    }
}

void GlobeCamera::onCursorPos(double x, double y) {
    if (!_hasLastMouse) {
        _lastMouseX = x;
        _lastMouseY = y;
        _hasLastMouse = true;
        return;
    }

    const double dx = x - _lastMouseX;
    const double dy = y - _lastMouseY;
    _lastMouseX = x;
    _lastMouseY = y;

    if (_orbiting) {
        constexpr double kOrbitSensitivity = 0.005;
        _headingRad += dx * kOrbitSensitivity;
        _pitchRad = std::clamp(_pitchRad - dy * kOrbitSensitivity, kMinPitchRad, kMaxPitchRad);
        recomputePose();
    } else if (_panning) {
        // Scale pan angular speed by camera distance relative to Earth's radius so dragging
        // feels consistent from orbital altitude down to street level.
        const double earthRadius = CesiumGeospatial::Ellipsoid::WGS84.getMaximumRadius();
        const double angularScale = (_distanceMeters / earthRadius) * 0.0018;

        // The ground follows the cursor: drag right moves the camera left,
        // drag down moves it forward.
        moveTarget(-dx * angularScale, dy * angularScale);
        recomputePose();
    }
}

void GlobeCamera::onScroll(double yOffset) {
    // Exponential zoom factor for smooth traversal across 7 orders of magnitude.
    const double zoomFactor = std::exp(-yOffset * 0.18);
    _distanceMeters = std::clamp(_distanceMeters * zoomFactor, kMinDistanceMeters, kMaxDistanceMeters);
    recomputePose();
}

void GlobeCamera::update(
    GLFWwindow* window,
    double deltaTimeSeconds,
    uint32_t /*viewportWidth*/,
    uint32_t /*viewportHeight*/) {
    if (!window) {
        return;
    }

    bool changed = false;
    const double earthRadius = CesiumGeospatial::Ellipsoid::WGS84.getMaximumRadius();
    const double panSpeed = (_distanceMeters / earthRadius) * 0.6 * deltaTimeSeconds;

    double moveForward = 0.0;
    double moveRight = 0.0;
    if (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_UP) == GLFW_PRESS) {
        moveForward += 1.0;
    }
    if (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_DOWN) == GLFW_PRESS) {
        moveForward -= 1.0;
    }
    if (glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_RIGHT) == GLFW_PRESS) {
        moveRight += 1.0;
    }
    if (glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_LEFT) == GLFW_PRESS) {
        moveRight -= 1.0;
    }

    if (moveForward != 0.0 || moveRight != 0.0) {
        moveTarget(moveRight * panSpeed, moveForward * panSpeed);
        changed = true;
    }

    if (glfwGetKey(window, GLFW_KEY_Q) == GLFW_PRESS) {
        _distanceMeters = std::clamp(
            _distanceMeters * std::exp(1.5 * deltaTimeSeconds),
            kMinDistanceMeters,
            kMaxDistanceMeters);
        changed = true;
    }
    if (glfwGetKey(window, GLFW_KEY_E) == GLFW_PRESS) {
        _distanceMeters = std::clamp(
            _distanceMeters * std::exp(-1.5 * deltaTimeSeconds),
            kMinDistanceMeters,
            kMaxDistanceMeters);
        changed = true;
    }
    if (glfwGetKey(window, GLFW_KEY_R) == GLFW_PRESS) {
        setTarget(_initLonDeg, _initLatDeg, _initHeight, _initDist, _initHeadingDeg, _initPitchDeg);
        return;
    }

    if (changed) {
        recomputePose();
    }
}

void GlobeCamera::moveTarget(double right, double forward) {
    const double cosH = std::cos(_headingRad);
    const double sinH = std::sin(_headingRad);
    const double north = forward * cosH - right * sinH;
    const double east = forward * sinH + right * cosH;
    const double cosLat = std::max(0.05, std::cos(_targetLatRad));
    _targetLatRad = std::clamp(_targetLatRad + north, -kMaxLatRad, kMaxLatRad);
    _targetLonRad = wrapLongitude(_targetLonRad + east / cosLat);
}

void GlobeCamera::recomputePose() {
    const auto& ellipsoid = CesiumGeospatial::Ellipsoid::WGS84;
    const CesiumGeospatial::Cartographic targetCarto(_targetLonRad, _targetLatRad, _targetHeight);
    const glm::dvec3 targetEcef = ellipsoid.cartographicToCartesian(targetCarto);

    // Local East-North-Up (ENU) basis at target point on the WGS84 ellipsoid.
    const glm::dmat4 enuToEcef =
        CesiumGeospatial::GlobeTransforms::eastNorthUpToFixedFrame(targetEcef, ellipsoid);
    const glm::dvec3 east  = glm::dvec3(enuToEcef[0]);
    const glm::dvec3 north = glm::dvec3(enuToEcef[1]);
    const glm::dvec3 up    = glm::dvec3(enuToEcef[2]);

    // Forward direction in ENU (heading=0 -> North, pitch<0 -> looking down at target).
    const double cosP = std::cos(_pitchRad);
    const double sinP = std::sin(_pitchRad);
    const double cosH = std::cos(_headingRad);
    const double sinH = std::sin(_headingRad);

    const glm::dvec3 forwardEnu(
        sinH * cosP,  // East
        cosH * cosP,  // North
        sinP);        // Up (negative when looking down)

    const glm::dvec3 rightEnu(
        cosH,         // East
        -sinH,        // North
        0.0);         // Up

    const glm::dvec3 upEnu = glm::normalize(glm::cross(rightEnu, forwardEnu));

    _forwardEcef = glm::normalize(
        east * forwardEnu.x + north * forwardEnu.y + up * forwardEnu.z);
    _upEcef = glm::normalize(
        east * upEnu.x + north * upEnu.y + up * upEnu.z);

    // Place camera at distance behind target along -forward.
    _positionEcef = targetEcef - _forwardEcef * _distanceMeters;

    updateNearFarPlanes();
}

void GlobeCamera::updateNearFarPlanes() {
    const auto& ellipsoid = CesiumGeospatial::Ellipsoid::WGS84;
    const auto carto = ellipsoid.cartesianToCartographic(_positionEcef);
    _altitudeMeters = carto ? std::max(1.0, carto->height) : _distanceMeters;

    // Adaptive near plane: small enough to avoid clipping nearby geometry,
    // large enough at orbital heights to preserve 24-bit depth buffer precision.
    _nearPlane = std::clamp(_altitudeMeters * 0.01, 0.5, 100000.0);

    // Horizon distance to WGS84 ellipsoid + generous margin for high mountains / far tiles.
    const double r = ellipsoid.getMaximumRadius();
    const double horizon = std::sqrt(
        std::max(0.0, (r + _altitudeMeters) * (r + _altitudeMeters) - r * r));
    // Mountains remain visible well beyond the ellipsoid horizon: add the
    // distance at which a 9 km peak drops below it.
    constexpr double kMaxTerrainHeight = 9000.0;
    const double peakHorizon = std::sqrt(2.0 * r * kMaxTerrainHeight);
    _farPlane = std::clamp(
        std::max(horizon + peakHorizon, _nearPlane * 10000.0),
        10000.0,
        100000000.0);
}

double GlobeCamera::getTargetLongitudeDeg() const noexcept {
    return _targetLonRad * kRadToDeg;
}

double GlobeCamera::getTargetLatitudeDeg() const noexcept {
    return _targetLatRad * kRadToDeg;
}

glm::dvec3 GlobeCamera::getRightEcef() const noexcept {
    return glm::normalize(glm::cross(_forwardEcef, _upEcef));
}

glm::dvec3 GlobeCamera::getLocalUpEcef() const noexcept {
    return CesiumGeospatial::Ellipsoid::WGS84.geodeticSurfaceNormal(_positionEcef);
}

void GlobeCamera::screenToRay(
    double mouseX,
    double mouseY,
    uint32_t viewportWidth,
    uint32_t viewportHeight,
    glm::dvec3& outOriginEcef,
    glm::dvec3& outDirectionEcef) const noexcept {
    const double w = static_cast<double>(std::max(1u, viewportWidth));
    const double h = static_cast<double>(std::max(1u, viewportHeight));
    const double aspect = w / h;

    // NDC in [-1, 1] with +Y pointing up
    const double ndcX = (2.0 * mouseX / w) - 1.0;
    const double ndcY = 1.0 - (2.0 * mouseY / h);

    const double tanHalfFovY = std::tan(_verticalFovRad * 0.5);
    const double tanHalfFovX = tanHalfFovY * aspect;

    const glm::dvec3 right = getRightEcef();
    outOriginEcef = _positionEcef;
    outDirectionEcef = glm::normalize(
        _forwardEcef + right * (ndcX * tanHalfFovX) + _upEcef * (ndcY * tanHalfFovY));
}

glm::mat4 GlobeCamera::getViewMatrixRte() const noexcept {
    // Eye is at (0,0,0) in Relative-to-Eye space; only orientation is stored here.
    const glm::dmat4 viewRte = glm::lookAtRH(
        glm::dvec3(0.0),
        _forwardEcef,
        _upEcef);
    return glm::mat4(viewRte);
}

glm::mat4 GlobeCamera::getProjectionMatrix(
    uint32_t viewportWidth,
    uint32_t viewportHeight,
    bool homogeneousDepth) const noexcept {
    const double aspect =
        (viewportHeight > 0)
            ? (static_cast<double>(viewportWidth) / static_cast<double>(viewportHeight))
            : 1.0;

    const glm::dmat4 proj = homogeneousDepth
        ? glm::perspectiveRH_NO(_verticalFovRad, aspect, _nearPlane, _farPlane)
        : glm::perspectiveRH_ZO(_verticalFovRad, aspect, _nearPlane, _farPlane);

    return glm::mat4(proj);
}

Cesium3DTilesSelection::ViewState GlobeCamera::createCesiumViewState(
    uint32_t viewportWidth,
    uint32_t viewportHeight) const {
    const double w = static_cast<double>(std::max(1u, viewportWidth));
    const double h = static_cast<double>(std::max(1u, viewportHeight));
    const double aspect = w / h;
    const double horizontalFovRad = 2.0 * std::atan(std::tan(_verticalFovRad * 0.5) * aspect);

    return Cesium3DTilesSelection::ViewState(
        _positionEcef,
        _forwardEcef,
        _upEcef,
        glm::dvec2(w, h),
        horizontalFovRad,
        _verticalFovRad,
        CesiumGeospatial::Ellipsoid::WGS84);
}

} // namespace cesium_bgfx
