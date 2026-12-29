#pragma once

#include <cesium_bgfx/Export.h>

#include <CesiumGeospatial/Cartographic.h>
#include <CesiumGeospatial/Ellipsoid.h>

#include <glm/vec3.hpp>

namespace cesium_bgfx {

// How the globe is shown.
enum class SceneMode {
    Scene3D,      // the 3D globe (ECEF)
    Scene2D,      // flat map seen from straight above (planar pan / zoom / twist)
    ColumbusView, // flat map with 3D relief (2.5D); tilting and orbiting allowed
};

// Map projection used by the 2D and Columbus view scene modes.
enum class MapProjectionType {
    Geographic, // equirectangular: x = longitude * a, y = latitude * a
    WebMercator // EPSG:3857: latitude limited to about +-85.05 degrees
};

// Converts between WGS84 (longitude, latitude, height) and the projected map
// coordinates the flat scene modes work in, all in double precision:
//
//     x = east, y = north (both in meters, from the projection)
//     z = height above the ellipsoid (meters, not changed by the projection)
//
// A thin wrapper over CesiumGeospatial::GeographicProjection /
// WebMercatorProjection that adds the pieces the viewer needs: the width of
// the (wrapping) world, the latitude limit, and ECEF conversions.
class CESIUM_BGFX_API MapProjection {
public:
    explicit MapProjection(
        MapProjectionType type = MapProjectionType::Geographic,
        const CesiumGeospatial::Ellipsoid& ellipsoid = CesiumGeospatial::Ellipsoid::WGS84) noexcept;

    MapProjectionType type() const noexcept { return _type; }
    const CesiumGeospatial::Ellipsoid& ellipsoid() const noexcept { return _ellipsoid; }

    // (longitude, latitude, height) -> map coordinates. Latitudes beyond
    // maxLatitude() are clamped (they have no place on a Web Mercator map).
    glm::dvec3 project(const CesiumGeospatial::Cartographic& cartographic) const noexcept;
    glm::dvec3 project(double longitudeRad, double latitudeRad, double heightMeters) const noexcept;
    // Map coordinates -> (longitude, latitude, height). Longitude is not
    // wrapped: x beyond +-worldWidth()/2 comes back as a longitude beyond +-PI.
    CesiumGeospatial::Cartographic unproject(const glm::dvec3& map) const noexcept;

    // ECEF <-> map coordinates (through the ellipsoid).
    glm::dvec3 projectEcef(const glm::dvec3& ecef) const noexcept;
    glm::dvec3 unprojectToEcef(const glm::dvec3& map) const noexcept;

    // Distance in x that makes one trip around the world (2 * PI * a).
    double worldWidth() const noexcept { return 2.0 * 3.14159265358979323846 * _semiMajor; }
    // Largest |latitude| (radians) that is projected as is.
    double maxLatitude() const noexcept { return _maxLatitude; }
    // How much larger than the ground (meters per meter) the map draws things
    // at this latitude: 1 / cos(latitude) for Web Mercator (conformal), and
    // the same along x for Geographic. Floored near the poles.
    double scaleAtLatitude(double latitudeRad) const noexcept;

private:
    MapProjectionType _type;
    CesiumGeospatial::Ellipsoid _ellipsoid;
    double _semiMajor;
    double _maxLatitude;
};

// The flat scene modes keep their map coordinates (x east, y north, z up) in the
// renderer's world axes as (z, x, y), the way CesiumJS does it. At longitude 0,
// latitude 0 these are exactly the ECEF axes (up = +X, east = +Y, north = +Z),
// so the 3D globe and the map can be blended point by point.
inline glm::dvec3 mapToRenderAxes(const glm::dvec3& map) noexcept { return {map.z, map.x, map.y}; }
inline glm::dvec3 renderToMapAxes(const glm::dvec3& render) noexcept { return {render.y, render.z, render.x}; }

} // namespace cesium_bgfx
