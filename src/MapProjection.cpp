#include <cesium_bgfx/MapProjection.h>

#include <CesiumGeospatial/GeographicProjection.h>
#include <CesiumGeospatial/WebMercatorProjection.h>

#include <algorithm>
#include <cmath>

namespace cesium_bgfx {

namespace {
constexpr double kHalfPi = 1.57079632679489661923;
}

MapProjection::MapProjection(MapProjectionType type, const CesiumGeospatial::Ellipsoid& ellipsoid) noexcept
    : _type(type),
      _ellipsoid(ellipsoid),
      _semiMajor(ellipsoid.getMaximumRadius()),
      // The poles themselves are a degenerate place for both maps.
      _maxLatitude(type == MapProjectionType::WebMercator ? CesiumGeospatial::WebMercatorProjection::MAXIMUM_LATITUDE
                                                          : kHalfPi) {}

glm::dvec3 MapProjection::project(const CesiumGeospatial::Cartographic& c) const noexcept {
    return project(c.longitude, c.latitude, c.height);
}

glm::dvec3 MapProjection::project(double longitudeRad, double latitudeRad, double heightMeters) const noexcept {
    const double lat = std::clamp(latitudeRad, -_maxLatitude, _maxLatitude);
    const CesiumGeospatial::Cartographic carto(longitudeRad, lat, heightMeters);
    if (_type == MapProjectionType::WebMercator) {
        return CesiumGeospatial::WebMercatorProjection(_ellipsoid).project(carto);
    }
    return CesiumGeospatial::GeographicProjection(_ellipsoid).project(carto);
}

CesiumGeospatial::Cartographic MapProjection::unproject(const glm::dvec3& map) const noexcept {
    CesiumGeospatial::Cartographic carto =
        _type == MapProjectionType::WebMercator ? CesiumGeospatial::WebMercatorProjection(_ellipsoid).unproject(map)
                                                : CesiumGeospatial::GeographicProjection(_ellipsoid).unproject(map);
    carto.latitude = std::clamp(carto.latitude, -_maxLatitude, _maxLatitude);
    return carto;
}

glm::dvec3 MapProjection::projectEcef(const glm::dvec3& ecef) const noexcept {
    const auto carto = _ellipsoid.cartesianToCartographic(ecef);
    return carto ? project(*carto) : glm::dvec3(0.0);
}

glm::dvec3 MapProjection::unprojectToEcef(const glm::dvec3& map) const noexcept {
    return _ellipsoid.cartographicToCartesian(unproject(map));
}

double MapProjection::scaleAtLatitude(double latitudeRad) const noexcept {
    return 1.0 / std::max(0.05, std::cos(std::clamp(latitudeRad, -_maxLatitude, _maxLatitude)));
}

} // namespace cesium_bgfx
