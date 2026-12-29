#pragma once

#include <cesium_bgfx/Entity.h>
#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/JulianDate.h>
#include <cesium_bgfx/SampledProperty.h>

#include <glm/gtc/quaternion.hpp>
#include <glm/mat3x3.hpp>
#include <glm/vec3.hpp>

#include <memory>
#include <optional>
#include <vector>

namespace cesium_bgfx {

// The space samples are stored and interpolated in.
enum class PositionSpace {
    // Earth-fixed Cartesian metres (what CZML interpolates in): right for
    // orbits and long flights.
    Ecef,
    // Longitude / latitude (degrees) and height (m): right for short, slow
    // tracks that follow the ellipsoid (a ship, a car). Longitudes are
    // unwrapped across the antimeridian as samples are added.
    Cartographic,
};

// A position over time (WGS84). Share it read-only once built.
class CESIUM_BGFX_API SampledPositionProperty {
public:
    explicit SampledPositionProperty(PositionSpace space = PositionSpace::Ecef);

    PositionSpace space() const noexcept { return _space; }

    void addSampleEcef(const JulianDate& time, const glm::dvec3& ecef);
    // With a velocity (m/s, ECEF) for Hermite interpolation. Only valid in
    // PositionSpace::Ecef.
    void addSampleEcef(const JulianDate& time, const glm::dvec3& ecef, const glm::dvec3& velocityEcef);
    void addSampleCartographic(const JulianDate& time, const LonLatHeight& position);

    void setInterpolation(InterpolationAlgorithm algorithm, int degree = 1) { _samples.setInterpolation(algorithm, degree); }
    void setExtrapolation(ExtrapolationType before, ExtrapolationType after) { _samples.setExtrapolation(before, after); }
    void setExtrapolationDuration(double before, double after) { _samples.setExtrapolationDuration(before, after); }
    void setAvailability(TimeIntervalCollection availability) { _samples.setAvailability(std::move(availability)); }
    const TimeIntervalCollection& availability() const noexcept { return _samples.availability(); }
    InterpolationAlgorithm algorithm() const noexcept { return _samples.algorithm(); }
    int degree() const noexcept { return _samples.degree(); }

    size_t size() const noexcept { return _samples.size(); }
    bool empty() const noexcept { return _samples.empty(); }
    JulianDate firstTime() const noexcept { return _samples.firstTime(); }
    JulianDate lastTime() const noexcept { return _samples.lastTime(); }
    // Time of the i-th sample.
    JulianDate sampleTime(size_t i) const noexcept { return _samples.epoch().addSeconds(_samples.times()[i]); }

    // Reference time that sample times are measured from internally.
    const JulianDate& epoch() const noexcept { return _samples.epoch(); }
    // Position `seconds` after epoch(): the allocation-free fast path for
    // evaluating many closely spaced times (availability is not checked).
    std::optional<glm::dvec3> evaluateEcefSeconds(double secondsAfterEpoch) const noexcept;

    // Position at `time`, if it has one (see SampledProperty::evaluate).
    std::optional<glm::dvec3> evaluateEcef(const JulianDate& time) const noexcept;
    std::optional<LonLatHeight> evaluateCartographic(const JulianDate& time) const noexcept;
    // Velocity in m/s (ECEF), by differencing the interpolant.
    std::optional<glm::dvec3> velocityEcef(const JulianDate& time, double stepSeconds = 0.5) const noexcept;

private:
    PositionSpace _space;
    SampledProperty<glm::dvec3> _samples; // ECEF metres, or (lon deg, lat deg, height m)
    glm::dvec3 _lastSample{0.0};
};

// An orientation over time, spherically interpolated (slerp). The unit
// quaternion rotates the entity's body frame (x forward, y left, z up) into the
// Earth-fixed frame, as in CZML "unitQuaternion". Extrapolation is limited to
// None and Hold.
class CESIUM_BGFX_API SampledQuaternionProperty {
public:
    void addSample(const JulianDate& time, const glm::dquat& rotation);
    void setExtrapolation(ExtrapolationType before, ExtrapolationType after) noexcept {
        _before = before == ExtrapolationType::Extrapolate ? ExtrapolationType::Hold : before;
        _after = after == ExtrapolationType::Extrapolate ? ExtrapolationType::Hold : after;
    }
    void setAvailability(TimeIntervalCollection availability) { _availability = std::move(availability); }
    size_t size() const noexcept { return _times.size(); }
    std::optional<glm::dquat> evaluate(const JulianDate& time) const noexcept;

private:
    ExtrapolationType _before = ExtrapolationType::Hold;
    ExtrapolationType _after = ExtrapolationType::Hold;
    TimeIntervalCollection _availability;
    JulianDate _epoch;
    std::vector<double> _times;
    std::vector<glm::dquat> _values;
};

// ---- Orientation helpers (local East-North-Up frames) ----------------------

// Columns east, north, up (in ECEF) at an ECEF position.
CESIUM_BGFX_API glm::dmat3 enuBasisAt(const glm::dvec3& ecef) noexcept;

// Rotation of a model whose forward axis is north at heading 0 into the local
// East-North-Up frame: heading clockwise from north seen from above, pitch
// raises the nose, roll lowers the right side (degrees).
CESIUM_BGFX_API glm::dquat headingPitchRollToEnu(double headingDeg, double pitchDeg, double rollDeg) noexcept;

struct HeadingPitchRoll {
    double headingDeg = 0.0;
    double pitchDeg = 0.0;
    double rollDeg = 0.0;
};

// Heading and pitch of a velocity given in ECEF at an ECEF position (roll 0).
// Nothing if the speed is below `minSpeed` m/s.
CESIUM_BGFX_API std::optional<HeadingPitchRoll> headingPitchFromVelocity(
    const glm::dvec3& positionEcef, const glm::dvec3& velocityEcef, double minSpeed = 1.0e-3) noexcept;

// A CZML-style body quaternion (body x forward, y left, z up, to ECEF) as the
// rotation of a north-forward model into the East-North-Up frame at `ecef`.
CESIUM_BGFX_API glm::dquat bodyQuaternionToEnu(const glm::dquat& bodyToEcef, const glm::dvec3& ecef) noexcept;

// Heading / pitch (roll 0) that make an entity face along its path.
class CESIUM_BGFX_API VelocityOrientationProperty {
public:
    explicit VelocityOrientationProperty(std::shared_ptr<const SampledPositionProperty> position);

    std::optional<HeadingPitchRoll> evaluate(const JulianDate& time) const noexcept;
    // The same as a rotation into the local East-North-Up frame.
    std::optional<glm::dquat> evaluateEnu(const JulianDate& time) const noexcept;

private:
    std::shared_ptr<const SampledPositionProperty> _position;
};

} // namespace cesium_bgfx
