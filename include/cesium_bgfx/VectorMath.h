#pragma once

#include <cesium_bgfx/Entity.h>
#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/GlobeCamera.h>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

// Geometry helpers behind the entity renderer; public so they can be tested
// without a GPU.
namespace cesium_bgfx::vectormath {

// WGS84 geodetic <-> ECEF.
CESIUM_BGFX_API glm::dvec3 toEcef(const LonLatHeight& position);
CESIUM_BGFX_API LonLatHeight fromEcef(const glm::dvec3& ecef);
// Unit surface normal (up) of the ellipsoid at the position.
CESIUM_BGFX_API glm::dvec3 surfaceNormal(double lonDeg, double latDeg);

// Relative-to-Eye: the subtraction is done in double precision, and only the
// small difference is narrowed to float. This is what keeps geometry stable
// to the millimetre while the camera is a few metres from it, thousands of
// kilometres from the Earth's centre.
CESIUM_BGFX_API glm::vec3 toRte(const glm::dvec3& ecef, const glm::dvec3& eyeEcef);

// A polygon turned into triangles. Vertices are (lon, lat) in degrees;
// longitudes are unwrapped around the first vertex so that polygons crossing
// the antimeridian stay in one piece (they may leave [-180, 180]).
struct CESIUM_BGFX_API Triangulation {
    std::vector<glm::dvec2> vertices;
    std::vector<uint32_t> indices; // 3 per triangle, counter-clockwise in (lon, lat)
};

// Ear clipping with hole bridging. rings[0] is the outer boundary, the rest
// are holes; the orientation of the input does not matter and a repeated
// closing vertex is dropped. Returns an empty result for degenerate input.
CESIUM_BGFX_API Triangulation triangulatePolygon(const std::vector<std::vector<glm::dvec2>>& rings);

// Splits every triangle edge longer than `maxEdgeMeters` (ground distance) at
// its midpoint, without cracks, so that large triangles can follow the
// curvature of the Earth or the terrain. Stops at `maxVertices` vertices.
CESIUM_BGFX_API void subdivideTriangles(Triangulation& triangulation, double maxEdgeMeters, size_t maxVertices);

// Inserts positions so that no segment is longer than `maxSegmentMeters`
// (interpolating longitude, latitude and height), using at most `maxPoints`.
CESIUM_BGFX_API std::vector<LonLatHeight> densifyPath(
    const std::vector<LonLatHeight>& path,
    double maxSegmentMeters,
    size_t maxPoints,
    bool closed = false);

// Pixel position (origin top-left) of an ECEF point, or false if it is behind
// the camera. `depth` receives the distance along the view direction.
CESIUM_BGFX_API bool projectToPixels(
    const GlobeCamera& camera,
    const glm::dvec3& ecef,
    uint32_t viewportWidth,
    uint32_t viewportHeight,
    glm::dvec2& pixel,
    double* depth = nullptr);

// Shortest distance in pixels from `p` to the segment a-b.
CESIUM_BGFX_API double distanceToSegment(const glm::dvec2& p, const glm::dvec2& a, const glm::dvec2& b);

} // namespace cesium_bgfx::vectormath
