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

constexpr double kHalfPi = 0.5 * kPi;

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
    _targetLatRad = std::clamp(view.latitudeDeg * kDegToRad, -maxLatitudeRad(), maxLatitudeRad());
    _targetHeight = view.targetHeightMeters;
    _distanceMeters = std::clamp(view.distanceMeters, _limits.minDistanceMeters, _limits.maxDistanceMeters);
    _headingRad = view.headingDeg * kDegToRad;
    _pitchRad = std::clamp(view.pitchDeg * kDegToRad, minPitchRad(), kMaxPitchRad);
    applyModeConstraints();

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
    if (_mode != SceneMode::Scene3D) {
        // The flat modes: the plane at that height.
        screenToRayMap(mouseX, mouseY, viewportWidth, viewportHeight, origin, direction);
        const double planeHeight = _mode == SceneMode::Scene2D ? 0.0 : heightMeters;
        if (std::abs(direction.z) < 1e-9) {
            return std::nullopt;
        }
        const double t = (planeHeight - origin.z) / direction.z;
        if (!(t > 0.0)) {
            return std::nullopt;
        }
        return origin + direction * t;
    }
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
    const double lat = std::clamp(carto->latitude, -maxLatitudeRad(), maxLatitudeRad());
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
    _pitchRad = std::clamp(std::asin(sinPitch), minPitchRad(), kMaxPitchRad);
    _targetLonRad = lon;
    _targetLatRad = lat;
    _targetHeight = carto->height;
    _distanceMeters = std::clamp(distanceMeters, _limits.minDistanceMeters, _limits.maxDistanceMeters);
    applyModeConstraints();
    recomputePose();
}

void GlobeCamera::setPoseMap(const glm::dvec3& targetMap, const glm::dvec3& forward, double distanceMeters) {
    if (glm::dot(forward, forward) < 1e-12) {
        return;
    }
    const CesiumGeospatial::Cartographic carto = _projection.unproject(targetMap);
    const glm::dvec3 f = glm::normalize(forward);
    const double sinPitch = std::clamp(f.z, -1.0, 1.0);
    // Looking straight up or down leaves the heading undefined: keep it.
    if (std::abs(sinPitch) < 0.999999999) {
        _headingRad = std::remainder(std::atan2(f.x, f.y), 2.0 * kPi);
    }
    _pitchRad = std::clamp(std::asin(sinPitch), minPitchRad(), kMaxPitchRad);
    _targetLonRad = wrapLongitude(carto.longitude);
    _targetLatRad = std::clamp(carto.latitude, -maxLatitudeRad(), maxLatitudeRad());
    _targetHeight = carto.height;
    _distanceMeters = std::clamp(distanceMeters, _limits.minDistanceMeters, _limits.maxDistanceMeters);
    applyModeConstraints();
    recomputePose();
}

double GlobeCamera::minPitchRad() const noexcept {
    return _mode == SceneMode::Scene2D ? -kHalfPi : kMinPitchRad;
}

double GlobeCamera::maxLatitudeRad() const noexcept {
    return _mode == SceneMode::Scene3D ? kMaxLatRad : std::min(kMaxLatRad, _projection.maxLatitude());
}

// 2D looks straight down at a map without relief.
void GlobeCamera::applyModeConstraints() noexcept {
    if (_mode == SceneMode::Scene2D) {
        _pitchRad = -kHalfPi;
        _targetHeight = 0.0;
    }
}

void GlobeCamera::setMapProjection(const MapProjection& projection) {
    _projection = projection;
    setView(getView());
}

void GlobeCamera::setSceneMode(SceneMode mode, double tweenSeconds) {
    if (mode == _mode) {
        return;
    }
    _mode = mode;
    const View now = getView();
    View wanted    = now;
    if (mode == SceneMode::Scene2D) {
        wanted.pitchDeg           = -90.0;
        wanted.targetHeightMeters = 0.0;
    }
    if (mode != SceneMode::Scene3D) {
        wanted.latitudeDeg = std::clamp(wanted.latitudeDeg, -maxLatitudeRad() * kRadToDeg, maxLatitudeRad() * kRadToDeg);
    }
    _flight.reset();
    if (tweenSeconds > 0.0 && (wanted.pitchDeg != now.pitchDeg || wanted.targetHeightMeters != now.targetHeightMeters ||
                               wanted.latitudeDeg != now.latitudeDeg)) {
        // Keep the old pose for now (the constraints of the new mode would snap
        // it) and glide into the new one.
        const SceneMode target = _mode;
        _mode                  = SceneMode::Scene3D;
        setView(now);
        _mode = target;
        _flight = Flight{now, wanted, tweenSeconds, 0.0};
        _flight->modeTween = true;
    } else {
        setView(wanted);
    }
}

CesiumGeospatial::Cartographic GlobeCamera::getEyeCartographic() const noexcept {
    if (_mode == SceneMode::Scene3D) {
        const auto carto = CesiumGeospatial::Ellipsoid::WGS84.cartesianToCartographic(_positionEcef);
        return carto ? *carto : CesiumGeospatial::Cartographic(0.0, 0.0, 0.0);
    }
    return _projection.unproject(_mapPos);
}

GlobeCamera GlobeCamera::mapSpaceView() const {
    GlobeCamera view = *this;
    view._positionEcef = _mapPos;
    view._forwardEcef  = _mapForward;
    view._upEcef       = _mapUp;
    return view;
}

void GlobeCamera::screenToRayMap(
    double mouseX,
    double mouseY,
    uint32_t viewportWidth,
    uint32_t viewportHeight,
    glm::dvec3& outOrigin,
    glm::dvec3& outDirection) const noexcept {
    const double w = static_cast<double>(std::max(1u, viewportWidth));
    const double h = static_cast<double>(std::max(1u, viewportHeight));
    const double ndcX = (2.0 * mouseX / w) - 1.0;
    const double ndcY = 1.0 - (2.0 * mouseY / h);
    const double tanHalfFovY = std::tan(_verticalFovRad * 0.5);
    const double tanHalfFovX = tanHalfFovY * (w / h);
    const glm::dvec3 right = glm::normalize(glm::cross(_mapForward, _mapUp));
    outOrigin = _mapPos;
    outDirection = glm::normalize(_mapForward + right * (ndcX * tanHalfFovX) + _mapUp * (ndcY * tanHalfFovY));
}

void GlobeCamera::rotateAboutGlobe(const glm::dvec3& axis, double angleRad) {
    if (_tracking || angleRad == 0.0 || glm::dot(axis, axis) < 1e-12) {
        return;
    }
    const glm::dquat rotation = glm::angleAxis(angleRad, glm::normalize(axis));
    setPose(rotation * targetEcef(), rotation * _forwardEcef, _distanceMeters);
}

glm::dvec3 GlobeCamera::grab(const glm::dvec3& grabbed, const glm::dvec3& now) {
    if (_tracking) {
        return glm::dvec3(0.0);
    }
    if (_mode != SceneMode::Scene3D) {
        glm::dvec3 motion = grabbed - now;
        motion.z = 0.0;
        applyGrabMotion(motion);
        return motion;
    }
    // Turn the globe so the grabbed point is back under the cursor.
    const glm::dvec3 axis = glm::cross(now, grabbed);
    const double sine = glm::length(axis);
    const double angle = std::atan2(sine, glm::dot(now, grabbed));
    if (!(sine > 1e-12) || !(angle > 0.0)) {
        return glm::dvec3(0.0);
    }
    rotateAboutGlobe(axis, angle);
    return axis / sine * angle;
}

void GlobeCamera::applyGrabMotion(const glm::dvec3& motion) {
    if (_tracking) {
        return;
    }
    const double length = glm::length(motion);
    if (!(length > 0.0)) {
        return;
    }
    if (_mode == SceneMode::Scene3D) {
        rotateAboutGlobe(motion / length, length);
        return;
    }
    const glm::dvec3 target = _projection.project(_targetLonRad, _targetLatRad, _targetHeight);
    setPoseMap(target + glm::dvec3(motion.x, motion.y, 0.0), _mapForward, _distanceMeters);
}

void GlobeCamera::rotateViewMap(
    const glm::dvec3& pivot,
    double deltaHeadingRad,
    double deltaPitchRad,
    double pitchCeilingRad) {
    const glm::dvec3 up(0.0, 0.0, 1.0);
    glm::dvec3 position = _mapPos;
    glm::dvec3 forward = _mapForward;

    if (deltaHeadingRad != 0.0) {
        const glm::dquat turn = glm::angleAxis(-deltaHeadingRad, up);
        position = pivot + turn * (position - pivot);
        forward = turn * forward;
        if (_mode == SceneMode::Scene2D) {
            // Looking straight down has no heading to read back from the
            // direction, so turn it here.
            _headingRad = std::remainder(_headingRad + deltaHeadingRad, 2.0 * kPi);
        }
    }

    if (deltaPitchRad != 0.0 && _mode != SceneMode::Scene2D) {
        glm::dvec3 right = glm::cross(forward, up);
        const double length = glm::length(right);
        if (length > 1e-9) {
            right /= length;
            const double current = std::asin(std::clamp(forward.z, -1.0, 1.0));
            const double ceiling = std::max(pitchCeilingRad, current);
            const double wanted = std::clamp(current + deltaPitchRad, kMinPitchRad, ceiling);
            const glm::dquat tilt = glm::angleAxis(wanted - current, right);
            position = pivot + tilt * (position - pivot);
            forward = tilt * forward;
        }
    }

    setPoseMap(position + forward * _distanceMeters, forward, _distanceMeters);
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
    if (_mode != SceneMode::Scene3D) {
        const glm::dvec3 target = _projection.project(_targetLonRad, _targetLatRad, _targetHeight);
        rotateViewMap(_tracking ? target : pivot.value_or(target), deltaHeadingRad, deltaPitchRad, kMaxTiltPitchRad);
        return;
    }
    // A tracked target is the only thing to orbit.
    rotateView(_tracking ? targetEcef() : pivot.value_or(targetEcef()), deltaHeadingRad, deltaPitchRad, kMaxTiltPitchRad);
}

void GlobeCamera::look(double deltaHeadingRad, double deltaPitchRad) {
    if (_mode != SceneMode::Scene3D) {
        if (_mode == SceneMode::Scene2D) {
            // Nothing to look at but the map: turn it.
            orbit(std::nullopt, deltaHeadingRad, 0.0);
        } else if (_tracking) {
            orbit(std::nullopt, deltaHeadingRad, deltaPitchRad);
        } else {
            rotateViewMap(_mapPos, deltaHeadingRad, deltaPitchRad, kMaxPitchRad);
        }
        return;
    }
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

    const bool flat = _mode != SceneMode::Scene3D;
    const glm::dvec3 forwardDir = flat ? _mapForward : _forwardEcef;
    glm::dvec3 position = flat ? _mapPos : _positionEcef;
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
        position += forwardDir * (distance * fraction);
    }
    const double newDistance = distance * (1.0 - fraction);
    if (flat) {
        setPoseMap(position + forwardDir * newDistance, forwardDir, newDistance);
        return;
    }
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
        if (flight.modeTween) {
            // The pose glides into what the new mode needs; no constraint
            // applies until it has arrived.
            const SceneMode mode = _mode;
            _mode                = SceneMode::Scene3D;
            setView(view);
            _mode = mode;
            if (t >= 1.0) {
                setView(view);
            }
        } else {
            setView(view);
        }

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
    if (_mode == SceneMode::Scene2D) {
        return; // looking straight down at a flat map: nothing to collide with
    }
    if (_mode == SceneMode::ColumbusView) {
        if (!_limits.collisionDetection || !_surfaceHeightBelow || _mapAltitude > _limits.collisionCheckHeightMeters) {
            return;
        }
        const double required = *_surfaceHeightBelow + _limits.collisionClearanceMeters;
        if (_mapPos.z >= required) {
            return;
        }
        // Lifting the camera is lifting its look-at point by as much.
        _targetHeight += required - _mapPos.z;
        recomputePose();
        return;
    }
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
    if (_mode != SceneMode::Scene3D) {
        // Angles of arc become meters on the map.
        const double radius = CesiumGeospatial::Ellipsoid::WGS84.getMaximumRadius();
        glm::dvec3 target = _projection.project(_targetLonRad, _targetLatRad, _targetHeight);
        target.x += east * radius;
        target.y += north * radius;
        const CesiumGeospatial::Cartographic carto = _projection.unproject(target);
        _targetLonRad = wrapLongitude(carto.longitude);
        _targetLatRad = std::clamp(carto.latitude, -maxLatitudeRad(), maxLatitudeRad());
        return;
    }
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

    // The same pose on the map: the target projected, the same angles around it
    // with east, north and up now being the map's x, y and z.
    const glm::dvec3 forwardMap(forwardEnu.x, forwardEnu.y, forwardEnu.z);
    _mapForward = glm::normalize(forwardMap);
    _mapUp = glm::normalize(glm::cross(rightEnu, forwardMap));
    _mapPos = _projection.project(_targetLonRad, _targetLatRad, _targetHeight) - _mapForward * _distanceMeters;

    updateNearFarPlanes();
}

void GlobeCamera::updateNearFarPlanes() {
    const auto& ellipsoid = CesiumGeospatial::Ellipsoid::WGS84;
    const auto carto = ellipsoid.cartesianToCartographic(_positionEcef);
    _altitudeMeters = carto ? std::max(1.0, carto->height) : _distanceMeters;
    _eyeHeight = carto ? carto->height : _distanceMeters;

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

    // The flat map has no horizon: the far plane only has to reach the farthest
    // ground worth drawing. Looking straight down (2D) everything is about one
    // orbit distance away.
    _mapAltitude = std::max(1.0, _mapPos.z);
    if (_mode == SceneMode::Scene2D) {
        _mapAltitude = std::max(1.0, _distanceMeters);
        _mapNear = std::max(0.5, _distanceMeters * 0.05);
        _mapFar = std::max(_mapNear * 100.0, _distanceMeters * 20.0);
    } else {
        _mapNear = std::clamp(_mapAltitude * 0.01, 0.5, 100000.0);
        _mapFar = std::clamp(std::max(_mapAltitude * 400.0, _mapNear * 10000.0), 10000.0, 100000000.0);
    }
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

    // On a map everything looks 1 / cos(latitude) larger than on the globe at the
    // same orbit distance, so choose tiles as if the camera were that much
    // closer to the look-at point.
    glm::dvec3 position = _positionEcef;
    if (_mode != SceneMode::Scene3D) {
        const double scale = _projection.scaleAtLatitude(_targetLatRad);
        position = targetEcef() - _forwardEcef * (_distanceMeters / scale);
    }

    return Cesium3DTilesSelection::ViewState(
        position,
        _forwardEcef,
        _upEcef,
        glm::dvec2(w, h),
        horizontalFovRad,
        _verticalFovRad,
        CesiumGeospatial::Ellipsoid::WGS84);
}

} // namespace cesium_bgfx
