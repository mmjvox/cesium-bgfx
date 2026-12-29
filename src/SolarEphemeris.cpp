#include <cesium_bgfx/SolarEphemeris.h>

#include <glm/geometric.hpp>

#include <cmath>

namespace cesium_bgfx {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180.0;
constexpr double kJ2000 = 2451545.0;
} // namespace

glm::dvec3 sunDirectionInertial(const JulianDate& time) noexcept {
    // Days since J2000. The ~1 minute difference between UT and TT moves the
    // Sun by less than 0.001 degree, so the UTC-based date is used throughout.
    const double n = time.toJulianDayUtc() - kJ2000;
    const double meanLongitude = std::fmod(280.460 + 0.9856474 * n, 360.0) * kDeg;
    const double meanAnomaly = std::fmod(357.528 + 0.9856003 * n, 360.0) * kDeg;
    const double lambda = meanLongitude + (1.915 * std::sin(meanAnomaly) + 0.020 * std::sin(2.0 * meanAnomaly)) * kDeg;
    const double obliquity = (23.439 - 0.0000004 * n) * kDeg;
    return glm::dvec3(std::cos(lambda), std::cos(obliquity) * std::sin(lambda), std::sin(obliquity) * std::sin(lambda));
}

double greenwichSiderealTimeRadians(const JulianDate& time) noexcept {
    const double d = time.toJulianDayUtc() - kJ2000;
    const double hours = 18.697374558 + 24.06570982441908 * d;
    double angle = std::fmod(hours * 15.0 * kDeg, 2.0 * kPi);
    if (angle < 0.0) {
        angle += 2.0 * kPi;
    }
    return angle;
}

glm::dvec3 sunDirectionEcef(const JulianDate& time) noexcept {
    const glm::dvec3 eci = sunDirectionInertial(time);
    const double g = greenwichSiderealTimeRadians(time);
    const double c = std::cos(g), s = std::sin(g);
    // Rotate by -GMST about +Z.
    return glm::normalize(glm::dvec3(c * eci.x + s * eci.y, -s * eci.x + c * eci.y, eci.z));
}

SubsolarPoint subsolarPoint(const JulianDate& time) noexcept {
    const glm::dvec3 d = sunDirectionEcef(time);
    SubsolarPoint p;
    p.longitudeDeg = std::atan2(d.y, d.x) / kDeg;
    p.latitudeDeg = std::asin(std::fmax(-1.0, std::fmin(1.0, d.z))) / kDeg;
    return p;
}

} // namespace cesium_bgfx
