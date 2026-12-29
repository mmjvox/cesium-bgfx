#include <cesium_bgfx/GlobeCamera.h>

#include <CesiumGeometry/IntersectionTests.h>
#include <CesiumGeometry/Ray.h>
#include <CesiumGeospatial/Cartographic.h>
#include <CesiumGeospatial/GlobeTransforms.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace cesium_bgfx {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;

constexpr double kMinPitchRad = -89.0 * kDegToRad;
constexpr double kMaxPitchRad = 89.0 * kDegToRad;
// Tilting (orbiting) cannot lift the view above this; looking can.
constexpr double kMaxTiltPitchRad = -2.0 * kDegToRad;
constexpr double kMaxLatRad = 89.5 * kDegToRad;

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
    _distanceMeters = std::clamp(view.distanceMeters, _limits.minDistanceMeters, _limits.maxDistanceMeters);
    _headingRad = view.headingDeg * kDegToRad;
    _pitchRad = std::clamp(view.pitchDeg * kDegToRad, kMinPitchRad, kMaxPitchRad);

    recomputePose();
}

GlobeCamera::View GlobeCamera::getView() const noexcept {
    return {_targetLonRad * kRadToDeg, _targetLatRad * kRadToDeg, _targetHeight,
            _distanceMeters,           _headingRad * kRadToDeg,   _pitchRad * kRadToDeg};
}

GlobeCamera::View GlobeCamera::homeView() const noexcept {
    return {_initLonDeg, _initLatDeg, _initHeight, _initDist, _initHeadingDeg, _initPitchDeg};
}

void GlobeCamera::setLimits(const Limits& limits) {
    _limits = limits;
    _limits.minDistanceMeters = std::max(0.01, _limits.minDistanceMeters);
    _limits.maxDistanceMeters = std::max(_limits.minDistanceMeters, _limits.maxDistanceMeters);
    const double clamped = std::clamp(_distanceMeters, _limits.minDistanceMeters, _limits.maxDistanceMeters);
    if (clamped != _distanceMeters) {
        _distanceMeters = clamped;
        recomputePose();
    }
}

glm::dvec3 GlobeCamera::targetEcef() const {
    return CesiumGeospatial::Ellipsoid::WGS84.cartographicToCartesian(
        CesiumGeospatial::Cartographic(_targetLonRad, _targetLatRad, _targetHeight));
}

std::optional<glm::dvec3> GlobeCamera::pickEllipsoid(
    double mouseX,
    double mouseY,
    uint32_t viewportWidth,
    uint32_t viewportHeight,
    double heightMeters) const noexcept {
    glm::dvec3 origin(0.0);
    glm::dvec3 direction(0.0, 0.0, -1.0);
    screenToRay(mouseX, mouseY, viewportWidth, viewportHeight, origin, direction);

    const glm::dvec3 radii = CesiumGeospatial::Ellipsoid::WGS84.getRadii() + glm::dvec3(heightMeters);
    if (radii.x <= 0.0 || radii.y <= 0.0 || radii.z <= 0.0) {
        return std::nullopt;
    }
    const std::optional<glm::dvec2> hit =
        CesiumGeometry::IntersectionTests::rayEllipsoid(CesiumGeometry::Ray(origin, direction), radii);
    if (!hit || hit->x < 0.0) {
        return std::nullopt;
    }
    return origin + direction * hit->x;
}

void GlobeCamera::setPose(const glm::dvec3& targetPos, const glm::dvec3& forward, double distanceMeters) {
    const auto& ellipsoid = CesiumGeospatial::Ellipsoid::WGS84;
    const auto carto = ellipsoid.cartesianToCartographic(targetPos);
    if (!carto || glm::dot(forward, forward) < 1e-12) {
        return;
    }
    const double lat = std::clamp(carto->latitude, -kMaxLatRad, kMaxLatRad);
    const double lon = wrapLongitude(carto->longitude);

    const glm::dvec3 anchor =
        ellipsoid.cartographicToCartesian(CesiumGeospatial::Cartographic(lon, lat, carto->height));
    const glm::dmat4 enuToEcef = CesiumGeospatial::GlobeTransforms::eastNorthUpToFixedFrame(anchor, ellipsoid);
    const glm::dvec3 east = glm::dvec3(enuToEcef[0]);
    const glm::dvec3 north = glm::dvec3(enuToEcef[1]);
    const glm::dvec3 up = glm::dvec3(enuToEcef[2]);

    const glm::dvec3 f = glm::normalize(forward);
    const double sinPitch = std::clamp(glm::dot(f, up), -1.0, 1.0);
    // Looking straight up or down leaves the heading undefined: keep it.
    if (std::abs(sinPitch) < 0.999999999) {
        _headingRad = std::remainder(std::atan2(glm::dot(f, east), glm::dot(f, north)), 2.0 * kPi);
    }
    _pitchRad = std::clamp(std::asin(sinPitch), kMinPitchRad, kMaxPitchRad);
    _targetLonRad = lon;
    _targetLatRad = lat;
    _targetHeight = carto->height;
    _distanceMeters = std::clamp(distanceMeters, _limits.minDistanceMeters, _limits.maxDistanceMeters);
    recomputePose();
}

void GlobeCamera::rotateAboutGlobe(const glm::dvec3& axis, double angleRad) {
    if (_tracking || angleRad == 0.0 || glm::dot(axis, axis) < 1e-12) {
        return;
    }
    const glm::dquat rotation = glm::angleAxis(angleRad, glm::normalize(axis));
    setPose(rotation * targetEcef(), rotation * _forwardEcef, _distanceMeters);
}

void GlobeCamera::rotateView(
    const glm::dvec3& pivot,
    double deltaHeadingRad,
    double deltaPitchRad,
    double pitchCeilingRad) {
    const auto& ellipsoid = CesiumGeospatial::Ellipsoid::WGS84;
    glm::dvec3 position = _positionEcef;
    glm::dvec3 forward = _forwardEcef;

    if (deltaHeadingRad != 0.0) {
        // Clockwise seen from above is a negative turn about "up".
        const glm::dquat turn = glm::angleAxis(-deltaHeadingRad, ellipsoid.geodeticSurfaceNormal(pivot));
        position = pivot + turn * (position - pivot);
        forward = turn * forward;
    }

    if (deltaPitchRad != 0.0) {
        const glm::dvec3 up = ellipsoid.geodeticSurfaceNormal(position + forward * _distanceMeters);
        glm::dvec3 right = glm::cross(forward, up);
        const double length = glm::length(right);
        if (length > 1e-9) {
            right /= length;
            const double current = std::asin(std::clamp(glm::dot(forward, up), -1.0, 1.0));
            // Already past the ceiling (after looking up): may only come back down.
            const double ceiling = std::max(pitchCeilingRad, current);
            const double wanted = std::clamp(current + deltaPitchRad, kMinPitchRad, ceiling);
            const glm::dquat tilt = glm::angleAxis(wanted - current, right);
            position = pivot + tilt * (position - pivot);
            forward = tilt * forward;
        }
    }

    setPose(position + forward * _distanceMeters, forward, _distanceMeters);
}

void GlobeCamera::orbit(const std::optional<glm::dvec3>& pivot, double deltaHeadingRad, double deltaPitchRad) {
    // A tracked target is the only thing to orbit.
    rotateView(_tracking ? targetEcef() : pivot.value_or(targetEcef()), deltaHeadingRad, deltaPitchRad, kMaxTiltPitchRad);
}

void GlobeCamera::look(double deltaHeadingRad, double deltaPitchRad) {
    if (_tracking) {
        rotateView(targetEcef(), deltaHeadingRad, deltaPitchRad, kMaxTiltPitchRad);
        return;
    }
    rotateView(_positionEcef, deltaHeadingRad, deltaPitchRad, kMaxPitchRad);
}

void GlobeCamera::zoom(const std::optional<glm::dvec3>& toward, double factor) {
    if (!(factor > 0.0)) {
        return;
    }
    const double distance = _distanceMeters;
    double fraction = 1.0 - std::clamp(distance * factor, _limits.minDistanceMeters, _limits.maxDistanceMeters) / distance;

    glm::dvec3 position = _positionEcef;
    if (toward && !_tracking) {
        const glm::dvec3 toPoint = *toward - position;
        const double length = glm::length(toPoint);
        if (length > 1e-6) {
            if (fraction > 0.0) {
                // Stop short of the point.
                fraction = std::min(fraction, std::max(0.0, length - _limits.minDistanceMeters) / length);
            }
            position += toPoint * fraction;
        }
    } else {
        position += _forwardEcef * (distance * fraction);
    }
    const double newDistance = distance * (1.0 - fraction);
    setPose(position + _forwardEcef * newDistance, _forwardEcef, newDistance);
}

void GlobeCamera::panGround(double right, double forward) {
    if (_tracking) {
        return;
    }
    moveTarget(right, forward);
    recomputePose();
}

void GlobeCamera::flyTo(const View& view, double durationSeconds) {
    if (!(durationSeconds > 0.0)) {
        _flight.reset();
        setView(view);
        return;
    }
    _flight = Flight{getView(), view, durationSeconds, 0.0};
}

void GlobeCamera::update(double deltaTimeSeconds) {
    if (_flight) {
        Flight& flight = *_flight;
        flight.elapsed += std::max(0.0, deltaTimeSeconds);
        const double t = std::min(1.0, flight.elapsed / flight.duration);
        const double e = t * t * (3.0 - 2.0 * t);

        const View& a = flight.from;
        const View& b = flight.to;
        const auto lerp = [e](double from, double to) { return from + (to - from) * e; };
        const auto shortest = [](double from, double to) { return std::remainder(to - from, 360.0); };

        View view;
        view.longitudeDeg = a.longitudeDeg + shortest(a.longitudeDeg, b.longitudeDeg) * e;
        view.latitudeDeg = lerp(a.latitudeDeg, b.latitudeDeg);
        view.targetHeightMeters = lerp(a.targetHeightMeters, b.targetHeightMeters);
        view.headingDeg = a.headingDeg + shortest(a.headingDeg, b.headingDeg) * e;
        view.pitchDeg = lerp(a.pitchDeg, b.pitchDeg);

        // Long flights climb and descend, like CesiumJS.
        const double dLat = (b.latitudeDeg - a.latitudeDeg) * kDegToRad;
        const double dLon = shortest(a.longitudeDeg, b.longitudeDeg) * kDegToRad;
        const double arc = std::hypot(dLat, dLon * std::cos(0.5 * (a.latitudeDeg + b.latitudeDeg) * kDegToRad)) *
                           CesiumGeospatial::Ellipsoid::WGS84.getMaximumRadius();
        const double logDistance = std::log(std::max(a.distanceMeters, 1e-3)) * (1.0 - e) +
                                   std::log(std::max(b.distanceMeters, 1e-3)) * e;
        view.distanceMeters = std::exp(logDistance) + 0.3 * arc * 4.0 * e * (1.0 - e);
        setView(view);

        if (t >= 1.0) {
            _flight.reset();
        }
    }
    applyCollision();
}

void GlobeCamera::beginTracking(const glm::dvec3& targetEcef, double flightSeconds) {
    const auto carto = CesiumGeospatial::Ellipsoid::WGS84.cartesianToCartographic(targetEcef);
    if (!carto) {
        return;
    }
    _tracking = true;
    View view = getView();
    view.longitudeDeg = carto->longitude / kDegToRad;
    view.latitudeDeg = carto->latitude / kDegToRad;
    view.targetHeightMeters = carto->height;
    flyTo(view, flightSeconds);
}

void GlobeCamera::updateTracking(const glm::dvec3& targetEcef) {
    if (!_tracking) {
        return;
    }
    const auto carto = CesiumGeospatial::Ellipsoid::WGS84.cartesianToCartographic(targetEcef);
    if (!carto) {
        return;
    }
    if (_flight) {
        // Still arriving: aim the flight at where the target is now.
        _flight->to.longitudeDeg = carto->longitude / kDegToRad;
        _flight->to.latitudeDeg = carto->latitude / kDegToRad;
        _flight->to.targetHeightMeters = carto->height;
        return;
    }
    _targetLonRad = wrapLongitude(carto->longitude);
    _targetLatRad = std::clamp(carto->latitude, -kMaxLatRad, kMaxLatRad);
    _targetHeight = carto->height;
    recomputePose();
}

void GlobeCamera::translate(const glm::dvec3& deltaEcef) {
    setPose(targetEcef() + deltaEcef, _forwardEcef, _distanceMeters);
}

void GlobeCamera::applyCollision() {
    if (!_limits.collisionDetection || !_surfaceHeightBelow ||
        _altitudeMeters > _limits.collisionCheckHeightMeters) {
        return;
    }
    const double required = *_surfaceHeightBelow + _limits.collisionClearanceMeters;
    // _altitudeMeters is floored at 1 m; use the real height here.
    const auto carto = CesiumGeospatial::Ellipsoid::WGS84.cartesianToCartographic(_positionEcef);
    if (!carto || carto->height >= required) {
        return;
    }
    const glm::dvec3 lift = getLocalUpEcef() * (required - carto->height);
    setPose(targetEcef() + lift, _forwardEcef, _distanceMeters);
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

glm::dmat4 GlobeCamera::makePerspective(
    double verticalFovRad,
    double aspect,
    double nearPlane,
    double farPlane,
    bool homogeneousDepth,
    bool reversedZ) noexcept {
    const double f = 1.0 / std::tan(verticalFovRad * 0.5);
    const double range = farPlane - nearPlane;

    // Clip z = a * viewZ + b with clip w = -viewZ, so NDC depth = -a - b / viewZ.
    double a;
    double b;
    if (!reversedZ) {
        // near -> lo, far -> hi, where [lo, hi] is the NDC depth range.
        a = homogeneousDepth ? -(farPlane + nearPlane) / range : -farPlane / range;
        b = homogeneousDepth ? -2.0 * farPlane * nearPlane / range : -farPlane * nearPlane / range;
    } else {
        // near -> hi, far -> lo.
        a = homogeneousDepth ? (farPlane + nearPlane) / range : nearPlane / range;
        b = homogeneousDepth ? 2.0 * farPlane * nearPlane / range : farPlane * nearPlane / range;
    }

    glm::dmat4 m(0.0);
    m[0][0] = f / aspect;
    m[1][1] = f;
    m[2][2] = a;
    m[2][3] = -1.0;
    m[3][2] = b;
    return m;
}

glm::mat4 GlobeCamera::getProjectionMatrix(
    uint32_t viewportWidth,
    uint32_t viewportHeight,
    bool homogeneousDepth,
    bool reversedZ) const noexcept {
    const double aspect =
        (viewportHeight > 0)
            ? (static_cast<double>(viewportWidth) / static_cast<double>(viewportHeight))
            : 1.0;

    return glm::mat4(makePerspective(_verticalFovRad, aspect, _nearPlane, _farPlane, homogeneousDepth, reversedZ));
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
