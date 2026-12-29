#include <cesium_bgfx/SampledPositionProperty.h>

#include <cesium_bgfx/VectorMath.h>

#include <CesiumGeospatial/Ellipsoid.h>

#include <algorithm>
#include <cmath>

namespace cesium_bgfx {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;
} // namespace

SampledPositionProperty::SampledPositionProperty(PositionSpace space) : _space(space) {}

void SampledPositionProperty::addSampleEcef(const JulianDate& time, const glm::dvec3& ecef) {
    if (_space == PositionSpace::Ecef) {
        _samples.addSample(time, ecef);
    } else {
        const auto c = CesiumGeospatial::Ellipsoid::WGS84.cartesianToCartographic(ecef);
        if (c) {
            addSampleCartographic(time, {c->longitude * kRadToDeg, c->latitude * kRadToDeg, c->height});
        }
    }
}

void SampledPositionProperty::addSampleEcef(const JulianDate& time, const glm::dvec3& ecef, const glm::dvec3& velocity) {
    if (_space == PositionSpace::Ecef) {
        _samples.addSample(time, ecef, velocity);
    } else {
        addSampleEcef(time, ecef);
    }
}

void SampledPositionProperty::addSampleCartographic(const JulianDate& time, const LonLatHeight& p) {
    if (_space == PositionSpace::Cartographic) {
        double lon = p.lonDeg;
        if (!_samples.empty()) {
            // Unwrap relative to the sample just before (or after) in time.
            const double x = time.secondsDifference(_samples.epoch());
            const auto& times = _samples.times();
            const auto it = std::lower_bound(times.begin(), times.end(), x);
            const size_t i = static_cast<size_t>(it - times.begin());
            const double ref = i > 0 ? _samples.values()[i - 1].x : _samples.values()[0].x;
            lon = ref + std::remainder(lon - ref, 360.0);
        }
        _samples.addSample(time, glm::dvec3(lon, p.latDeg, p.heightMeters));
    } else {
        _samples.addSample(time, vectormath::toEcef(p));
    }
}

std::optional<glm::dvec3> SampledPositionProperty::evaluateEcef(const JulianDate& time) const noexcept {
    const auto v = _samples.evaluate(time);
    if (!v) {
        return std::nullopt;
    }
    if (_space == PositionSpace::Ecef) {
        return v;
    }
    return vectormath::toEcef({v->x, v->y, v->z});
}

std::optional<glm::dvec3> SampledPositionProperty::evaluateEcefSeconds(double x) const noexcept {
    const auto v = _samples.evaluateSeconds(x);
    if (!v) {
        return std::nullopt;
    }
    return _space == PositionSpace::Ecef ? v : std::optional<glm::dvec3>(vectormath::toEcef({v->x, v->y, v->z}));
}

std::optional<LonLatHeight> SampledPositionProperty::evaluateCartographic(const JulianDate& time) const noexcept {
    const auto v = _samples.evaluate(time);
    if (!v) {
        return std::nullopt;
    }
    if (_space == PositionSpace::Cartographic) {
        return LonLatHeight{std::remainder(v->x, 360.0), v->y, v->z};
    }
    const auto c = CesiumGeospatial::Ellipsoid::WGS84.cartesianToCartographic(*v);
    if (!c) {
        return std::nullopt;
    }
    return LonLatHeight{c->longitude * kRadToDeg, c->latitude * kRadToDeg, c->height};
}

std::optional<glm::dvec3> SampledPositionProperty::velocityEcef(const JulianDate& time, double step) const noexcept {
    if (_space == PositionSpace::Ecef) {
        return _samples.derivative(time, step);
    }
    const auto mid = evaluateEcef(time);
    if (!mid) {
        return std::nullopt;
    }
    const auto a = evaluateEcef(time.addSeconds(-step));
    const auto b = evaluateEcef(time.addSeconds(step));
    if (a && b) {
        return (*b - *a) / (2.0 * step);
    }
    if (b) {
        return (*b - *mid) / step;
    }
    if (a) {
        return (*mid - *a) / step;
    }
    return std::nullopt;
}

// ---- quaternion ---------------------------------------------------------------

void SampledQuaternionProperty::addSample(const JulianDate& time, const glm::dquat& rotation) {
    if (_times.empty()) {
        _epoch = time;
    }
    const double x = time.secondsDifference(_epoch);
    const auto it = std::lower_bound(_times.begin(), _times.end(), x);
    const size_t i = static_cast<size_t>(it - _times.begin());
    const glm::dquat q = glm::normalize(rotation);
    if (it != _times.end() && *it == x) {
        _values[i] = q;
        return;
    }
    _times.insert(it, x);
    _values.insert(_values.begin() + static_cast<std::ptrdiff_t>(i), q);
}

std::optional<glm::dquat> SampledQuaternionProperty::evaluate(const JulianDate& time) const noexcept {
    if (_times.empty() || !_availability.isAvailableAt(time)) {
        return std::nullopt;
    }
    const double x = time.secondsDifference(_epoch);
    const detail::Bracket b = detail::locate(_times, x, _before, std::numeric_limits<double>::infinity(), _after,
                                             std::numeric_limits<double>::infinity());
    switch (b.kind) {
    case detail::Bracket::Kind::Outside:
        return std::nullopt;
    case detail::Bracket::Kind::Before:
        return _values.front();
    case detail::Bracket::Kind::After:
        return _values.back();
    case detail::Bracket::Kind::Inside:
        break;
    }
    if (_times.size() == 1) {
        return _values.front();
    }
    const double f = (x - _times[b.index]) / (_times[b.index + 1] - _times[b.index]);
    return glm::normalize(glm::slerp(_values[b.index], _values[b.index + 1], f));
}

// ---- orientation helpers --------------------------------------------------------

glm::dmat3 enuBasisAt(const glm::dvec3& ecef) noexcept {
    const glm::dvec3 up = CesiumGeospatial::Ellipsoid::WGS84.geodeticSurfaceNormal(ecef);
    glm::dvec3 east(-ecef.y, ecef.x, 0.0);
    if (glm::dot(east, east) < 1e-12) { // at a pole
        east = glm::dvec3(0.0, 1.0, 0.0);
    }
    east = glm::normalize(east);
    const glm::dvec3 north = glm::cross(up, east);
    return glm::dmat3(east, north, up);
}

glm::dquat headingPitchRollToEnu(double h, double p, double r) noexcept {
    // Matches the model transform of ModelGraphics: Rz(-heading) Rx(pitch) Ry(roll).
    return glm::angleAxis(-h * kDegToRad, glm::dvec3(0, 0, 1)) * glm::angleAxis(p * kDegToRad, glm::dvec3(1, 0, 0)) *
           glm::angleAxis(r * kDegToRad, glm::dvec3(0, 1, 0));
}

std::optional<HeadingPitchRoll> headingPitchFromVelocity(
    const glm::dvec3& position, const glm::dvec3& velocity, double minSpeed) noexcept {
    if (glm::dot(velocity, velocity) < minSpeed * minSpeed) {
        return std::nullopt;
    }
    const glm::dmat3 enu = enuBasisAt(position);
    const glm::dvec3 v = glm::transpose(enu) * velocity; // east, north, up
    HeadingPitchRoll hpr;
    hpr.headingDeg = std::atan2(v.x, v.y) * kRadToDeg;
    hpr.pitchDeg = std::atan2(v.z, std::hypot(v.x, v.y)) * kRadToDeg;
    return hpr;
}

glm::dquat bodyQuaternionToEnu(const glm::dquat& bodyToEcef, const glm::dvec3& ecef) noexcept {
    // Body frame: x forward, y left, z up. Model frame: x right, y forward, z up.
    // body = (model.y, -model.x, model.z), i.e. a rotation of -90 degrees about z.
    const glm::dquat modelToBody = glm::angleAxis(-0.5 * kPi, glm::dvec3(0, 0, 1));
    const glm::dquat modelToEcef = bodyToEcef * modelToBody;
    const glm::dquat enuToEcef = glm::quat_cast(enuBasisAt(ecef));
    return glm::normalize(glm::conjugate(enuToEcef) * modelToEcef);
}

VelocityOrientationProperty::VelocityOrientationProperty(std::shared_ptr<const SampledPositionProperty> position)
    : _position(std::move(position)) {}

std::optional<HeadingPitchRoll> VelocityOrientationProperty::evaluate(const JulianDate& time) const noexcept {
    if (!_position) {
        return std::nullopt;
    }
    const auto p = _position->evaluateEcef(time);
    const auto v = _position->velocityEcef(time);
    if (!p || !v) {
        return std::nullopt;
    }
    return headingPitchFromVelocity(*p, *v);
}

std::optional<glm::dquat> VelocityOrientationProperty::evaluateEnu(const JulianDate& time) const noexcept {
    const auto hpr = evaluate(time);
    if (!hpr) {
        return std::nullopt;
    }
    return headingPitchRollToEnu(hpr->headingDeg, hpr->pitchDeg, hpr->rollDeg);
}

} // namespace cesium_bgfx
