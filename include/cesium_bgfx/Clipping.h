#pragma once

#include <cesium_bgfx/Export.h>

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <vector>

namespace cesium_bgfx {

// ---------------------------------------------------------------------------
// Clipping planes
// ---------------------------------------------------------------------------

// A plane in Hessian normal form: the points p with dot(normal, p) + distance == 0.
// The side the normal points to is the side that is kept (as in CesiumJS).
struct CESIUM_BGFX_API ClippingPlane {
    glm::dvec3 normal{0.0, 0.0, 1.0};
    double distance = 0.0;

    // The plane through `point` whose normal is `normal` (need not be unit length).
    static ClippingPlane fromPointNormal(const glm::dvec3& point, const glm::dvec3& normal);
    // Signed distance of a point from the plane (positive on the kept side).
    double signedDistance(const glm::dvec3& point) const noexcept;
};

// Up to kMaxPlanes planes that cut the globe's tiles away (CesiumJS: ClippingPlaneCollection).
//
//   unionClippingRegions == false (default): a point is clipped only when it is
//     on the clipped side of EVERY plane, so what is kept is the union of the
//     half-spaces the normals point to.
//   unionClippingRegions == true: a point is clipped when it is on the clipped
//     side of ANY plane, so what is kept is the convex region all normals point into.
//
// Planes are given in the frame of `modelMatrix` (identity: world / ECEF).
class CESIUM_BGFX_API ClippingPlaneCollection {
public:
    static constexpr size_t kMaxPlanes = 8;

    std::vector<ClippingPlane> planes;
    // Local frame of the planes -> ECEF. Use an East-North-Up frame to place planes on the ground.
    glm::dmat4 modelMatrix{1.0};
    bool enabled = true;
    bool unionClippingRegions = false;
    // Colour of the band along the cut boundary and its width in meters
    // (0 = no band). Alpha is the band's opacity.
    glm::vec4 edgeColor{1.0f, 1.0f, 1.0f, 1.0f};
    float edgeWidth = 0.0f;

    bool operator==(const ClippingPlaneCollection&) const;

    // True when planes are set, enabled and within the shader's limit.
    bool active() const noexcept { return enabled && !planes.empty(); }

    // Plane i in ECEF.
    ClippingPlane worldPlane(size_t i) const;

    // What the shader evaluates: positive = kept, <= 0 = clipped. The
    // distance of the point (ECEF) from the cut boundary: the smallest
    // plane distance when unionClippingRegions, else the largest.
    double clipDistance(const glm::dvec3& ecef) const;
    bool isClipped(const glm::dvec3& ecef) const { return active() && clipDistance(ecef) <= 0.0; }
    // True when `ecef` is inside the edge band (kept, but within edgeWidth of the cut).
    bool isOnEdge(const glm::dvec3& ecef) const;

    // The planes as the shader wants them: for a position q relative to the
    // eye, dot(xyz, q) + w is the signed distance. The rebasing onto the eye
    // is done here in double precision. At most kMaxPlanes are returned.
    std::vector<glm::vec4> toRelativeToEye(const glm::dvec3& eyeEcef) const;
};

// ---------------------------------------------------------------------------
// Clipping polygons
// ---------------------------------------------------------------------------

// A ring of (longitude, latitude) in degrees (not closed: the last vertex joins the first).
struct CESIUM_BGFX_API ClippingPolygon {
    std::vector<glm::dvec2> ring;
    // Optional holes: areas inside the ring that the polygon does not cover.
    std::vector<std::vector<glm::dvec2>> holes;

    // Even-odd point in polygon in degrees (holes excluded).
    bool contains(double lonDeg, double latDeg) const;
};

// The mask the shader samples: an R8 texture over a rectangle of the local
// East-North tangent plane at `origin`. 255 = inside a polygon.
struct CESIUM_BGFX_API ClippingMask {
    bool valid() const noexcept { return width > 0 && height > 0 && texels.size() == static_cast<size_t>(width) * height; }

    glm::dvec3 origin{0.0};                               // ECEF
    glm::dvec3 east{1, 0, 0}, north{0, 1, 0}, up{0, 0, 1}; // unit vectors at the origin
    // Rectangle in the tangent plane (meters east / north of the origin).
    double minEast = 0.0, minNorth = 0.0, sizeEast = 1.0, sizeNorth = 1.0;
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> texels; // row 0 = minNorth

    // East / north in the mask rectangle, 0..1, of an ECEF point.
    glm::dvec2 maskCoordinate(const glm::dvec3& ecef) const;
    // The mask's value (0 or 255) at an ECEF point; 0 outside the rectangle.
    uint8_t sample(const glm::dvec3& ecef) const;
};

// Polygons that cut a hole through the terrain and 3D tiles (CesiumJS:
// ClippingPolygonCollection), e.g. an excavation, a tunnel portal or one city
// block kept alone (`inverse`). Clipping is a vertical column through the
// polygon, whatever the height. Polygons larger than ~100 km are distorted by
// the tangent plane the mask is drawn in.
class CESIUM_BGFX_API ClippingPolygonCollection {
public:
    std::vector<ClippingPolygon> polygons;
    bool enabled = true;
    // false: the inside of the polygons is clipped. true: only the inside is kept.
    bool inverse = false;

    bool operator==(const ClippingPolygonCollection&) const;
    bool active() const noexcept { return enabled && !polygons.empty(); }

    // Geometry test in degrees, exact (no mask resolution involved).
    bool isClipped(double lonDeg, double latDeg) const;
    bool isClipped(const glm::dvec3& ecef) const;

    // Rasterizes the polygons (with a margin) into at most maxSize x maxSize
    // texels. Invalid (empty) mask when there is nothing to draw.
    ClippingMask buildMask(uint32_t maxSize = 1024) const;
};

} // namespace cesium_bgfx
