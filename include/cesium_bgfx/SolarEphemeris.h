#pragma once

#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/JulianDate.h>

#include <glm/vec3.hpp>

namespace cesium_bgfx {

// Low-precision solar ephemeris (Astronomical Almanac, ~0.01 degree, 1950-2050)
// good for lighting and sky rendering.

// Unit vector from the Earth's centre toward the Sun in the Earth-fixed frame
// (ECEF), at the given time.
CESIUM_BGFX_API glm::dvec3 sunDirectionEcef(const JulianDate& time) noexcept;

// Unit vector toward the Sun in the inertial (equatorial J2000-ish) frame.
CESIUM_BGFX_API glm::dvec3 sunDirectionInertial(const JulianDate& time) noexcept;

// Greenwich mean sidereal time, radians in [0, 2*pi): the angle that turns the
// inertial frame into the Earth-fixed one.
CESIUM_BGFX_API double greenwichSiderealTimeRadians(const JulianDate& time) noexcept;

// Where the Sun is straight overhead.
struct SubsolarPoint {
    double longitudeDeg = 0.0;
    double latitudeDeg = 0.0;
};
CESIUM_BGFX_API SubsolarPoint subsolarPoint(const JulianDate& time) noexcept;

} // namespace cesium_bgfx
