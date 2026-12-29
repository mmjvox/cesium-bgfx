#include <cesium_bgfx/Clipping.h>

#include <CesiumGeospatial/Cartographic.h>
#include <CesiumGeospatial/Ellipsoid.h>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace cesium_bgfx {

namespace {

constexpr double kPi = 3.14159265358979323846;

double wrapDegrees(double d) {
    d = std::fmod(d + 180.0, 360.0);
    if (d < 0.0) {
        d += 360.0;
    }
    return d - 180.0;
}

glm::dvec3 toEcefDegrees(double lonDeg, double latDeg) {
    return CesiumGeospatial::Ellipsoid::WGS84.cartographicToCartesian(
        CesiumGeospatial::Cartographic::fromDegrees(lonDeg, latDeg, 0.0));
}

} // namespace

// ===========================================================================
// ClippingPlane / ClippingPlaneCollection
// ===========================================================================

ClippingPlane ClippingPlane::fromPointNormal(const glm::dvec3& point, const glm::dvec3& normal) {
    const double len = glm::length(normal);
    ClippingPlane plane;
    plane.normal = len > 0.0 ? normal / len : glm::dvec3(0.0, 0.0, 1.0);
    plane.distance = -glm::dot(plane.normal, point);
    return plane;
}

double ClippingPlane::signedDistance(const glm::dvec3& point) const noexcept {
    return glm::dot(normal, point) + distance;
}

bool ClippingPlaneCollection::operator==(const ClippingPlaneCollection& o) const {
    if (planes.size() != o.planes.size() || modelMatrix != o.modelMatrix || enabled != o.enabled ||
        unionClippingRegions != o.unionClippingRegions || edgeColor != o.edgeColor || edgeWidth != o.edgeWidth) {
        return false;
    }
    for (size_t i = 0; i < planes.size(); ++i) {
        if (planes[i].normal != o.planes[i].normal || planes[i].distance != o.planes[i].distance) {
            return false;
        }
    }
    return true;
}

ClippingPlane ClippingPlaneCollection::worldPlane(size_t i) const {
    const ClippingPlane& local = planes.at(i);
    // A point on the plane, moved by the matrix; the normal by the inverse transpose.
    const glm::dvec3 point = glm::dvec3(modelMatrix * glm::dvec4(-local.distance * local.normal, 1.0));
    const glm::dvec3 normal = glm::normalize(glm::dmat3(glm::inverseTranspose(modelMatrix)) * local.normal);
    return ClippingPlane::fromPointNormal(point, normal);
}

double ClippingPlaneCollection::clipDistance(const glm::dvec3& ecef) const {
    if (planes.empty()) {
        return std::numeric_limits<double>::infinity();
    }
    double result = unionClippingRegions ? std::numeric_limits<double>::infinity() : -std::numeric_limits<double>::infinity();
    const size_t count = std::min(planes.size(), kMaxPlanes);
    for (size_t i = 0; i < count; ++i) {
        const double d = worldPlane(i).signedDistance(ecef);
        result = unionClippingRegions ? std::min(result, d) : std::max(result, d);
    }
    return result;
}

bool ClippingPlaneCollection::isOnEdge(const glm::dvec3& ecef) const {
    if (!active() || edgeWidth <= 0.0f) {
        return false;
    }
    const double d = clipDistance(ecef);
    return d > 0.0 && d < static_cast<double>(edgeWidth);
}

std::vector<glm::vec4> ClippingPlaneCollection::toRelativeToEye(const glm::dvec3& eyeEcef) const {
    std::vector<glm::vec4> out;
    const size_t count = std::min(planes.size(), kMaxPlanes);
    out.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const ClippingPlane p = worldPlane(i);
        // n.(q + eye) + d = n.q + (d + n.eye)
        out.emplace_back(glm::vec4(glm::vec3(p.normal), static_cast<float>(p.distance + glm::dot(p.normal, eyeEcef))));
    }
    return out;
}

// ===========================================================================
// Clipping polygons
// ===========================================================================

namespace {

bool ringContains(const std::vector<glm::dvec2>& ring, double lonDeg, double latDeg) {
    // Unwrap the longitudes along the ring so that a ring across the antimeridian is one piece,
    // then test the point at its three equivalent longitudes (-360, 0, +360 degrees).
    const size_t n = ring.size();
    std::vector<double> x(n);
    x[0] = wrapDegrees(ring[0].x - lonDeg);
    for (size_t i = 1; i < n; ++i) {
        x[i] = x[i - 1] + wrapDegrees(ring[i].x - ring[i - 1].x);
    }
    for (const double shift : {0.0, -360.0, 360.0}) {
        bool inside = false;
        for (size_t i = 0, j = n - 1; i < n; j = i++) {
            const double yi = ring[i].y - latDeg;
            const double yj = ring[j].y - latDeg;
            if ((yi > 0.0) != (yj > 0.0)) {
                const double xCross = x[j] + (0.0 - yj) * (x[i] - x[j]) / (yi - yj) + shift;
                if (xCross > 0.0) {
                    inside = !inside;
                }
            }
        }
        if (inside) {
            return true;
        }
    }
    return false;
}

} // namespace

bool ClippingPolygon::contains(double lonDeg, double latDeg) const {
    if (ring.size() < 3 || !ringContains(ring, lonDeg, latDeg)) {
        return false;
    }
    for (const auto& hole : holes) {
        if (hole.size() >= 3 && ringContains(hole, lonDeg, latDeg)) {
            return false;
        }
    }
    return true;
}

bool ClippingPolygonCollection::operator==(const ClippingPolygonCollection& o) const {
    if (enabled != o.enabled || inverse != o.inverse || polygons.size() != o.polygons.size()) {
        return false;
    }
    for (size_t i = 0; i < polygons.size(); ++i) {
        if (polygons[i].ring != o.polygons[i].ring || polygons[i].holes != o.polygons[i].holes) {
            return false;
        }
    }
    return true;
}

bool ClippingPolygonCollection::isClipped(double lonDeg, double latDeg) const {
    if (!active()) {
        return false;
    }
    bool inside = false;
    for (const ClippingPolygon& polygon : polygons) {
        if (polygon.contains(lonDeg, latDeg)) {
            inside = true;
            break;
        }
    }
    return inverse ? !inside : inside;
}

bool ClippingPolygonCollection::isClipped(const glm::dvec3& ecef) const {
    if (!active()) {
        return false;
    }
    const auto carto = CesiumGeospatial::Ellipsoid::WGS84.cartesianToCartographic(ecef);
    if (!carto) {
        return false;
    }
    return isClipped(carto->longitude * 180.0 / kPi, carto->latitude * 180.0 / kPi);
}

glm::dvec2 ClippingMask::maskCoordinate(const glm::dvec3& ecef) const {
    const glm::dvec3 d = ecef - origin;
    return glm::dvec2((glm::dot(d, east) - minEast) / sizeEast, (glm::dot(d, north) - minNorth) / sizeNorth);
}

uint8_t ClippingMask::sample(const glm::dvec3& ecef) const {
    if (!valid()) {
        return 0;
    }
    const glm::dvec2 uv = maskCoordinate(ecef);
    if (uv.x < 0.0 || uv.x >= 1.0 || uv.y < 0.0 || uv.y >= 1.0) {
        return 0;
    }
    const uint32_t x = std::min(width - 1, static_cast<uint32_t>(uv.x * width));
    const uint32_t y = std::min(height - 1, static_cast<uint32_t>(uv.y * height));
    return texels[static_cast<size_t>(y) * width + x];
}

ClippingMask ClippingPolygonCollection::buildMask(uint32_t maxSize) const {
    ClippingMask mask;
    maxSize = std::clamp<uint32_t>(maxSize, 16, 4096);

    // Origin: the centre of the polygons' vertices (longitudes unwrapped around the first).
    double firstLon = 0.0;
    bool haveFirst = false;
    double sumLon = 0.0, sumLat = 0.0;
    size_t count = 0;
    for (const ClippingPolygon& p : polygons) {
        for (const glm::dvec2& v : p.ring) {
            if (!haveFirst) {
                firstLon = v.x;
                haveFirst = true;
            }
            sumLon += firstLon + wrapDegrees(v.x - firstLon);
            sumLat += v.y;
            ++count;
        }
    }
    if (count < 3) {
        return mask;
    }
    const double lon0 = sumLon / static_cast<double>(count);
    const double lat0 = std::clamp(sumLat / static_cast<double>(count), -89.9, 89.9);

    const auto& ellipsoid = CesiumGeospatial::Ellipsoid::WGS84;
    mask.origin = toEcefDegrees(lon0, lat0);
    mask.up = ellipsoid.geodeticSurfaceNormal(mask.origin);
    mask.east = glm::normalize(glm::cross(glm::dvec3(0.0, 0.0, 1.0), mask.up));
    mask.north = glm::cross(mask.up, mask.east);

    // Project every ring into the tangent plane (east, north in meters).
    const auto project = [&](const glm::dvec2& lonLat) {
        const glm::dvec3 d = toEcefDegrees(lon0 + wrapDegrees(lonLat.x - lon0), lonLat.y) - mask.origin;
        return glm::dvec2(glm::dot(d, mask.east), glm::dot(d, mask.north));
    };
    struct Projected {
        std::vector<std::vector<glm::dvec2>> rings;
    };
    std::vector<Projected> projected;
    glm::dvec2 lo(std::numeric_limits<double>::max()), hi(std::numeric_limits<double>::lowest());
    for (const ClippingPolygon& polygon : polygons) {
        if (polygon.ring.size() < 3) {
            continue;
        }
        Projected pr;
        const auto add = [&](const std::vector<glm::dvec2>& ring, bool outer) {
            if (ring.size() < 3) {
                return;
            }
            std::vector<glm::dvec2> r;
            r.reserve(ring.size());
            for (const glm::dvec2& v : ring) {
                r.push_back(project(v));
                if (outer) {
                    lo = glm::min(lo, r.back());
                    hi = glm::max(hi, r.back());
                }
            }
            pr.rings.push_back(std::move(r));
        };
        add(polygon.ring, true);
        for (const auto& hole : polygon.holes) {
            add(hole, false);
        }
        projected.push_back(std::move(pr));
    }
    if (projected.empty()) {
        return mask;
    }

    // A margin of a few texels keeps edge samples inside the rectangle.
    glm::dvec2 size = glm::max(hi - lo, glm::dvec2(1e-3));
    const double longest = std::max(size.x, size.y);
    const glm::dvec2 margin = glm::dvec2(longest * 0.02 + 0.5);
    lo -= margin;
    size += margin * 2.0;
    mask.minEast = lo.x;
    mask.minNorth = lo.y;
    mask.sizeEast = size.x;
    mask.sizeNorth = size.y;
    const double scale = static_cast<double>(maxSize) / std::max(size.x, size.y);
    mask.width = std::clamp<uint32_t>(static_cast<uint32_t>(std::ceil(size.x * scale)), 2, maxSize);
    mask.height = std::clamp<uint32_t>(static_cast<uint32_t>(std::ceil(size.y * scale)), 2, maxSize);
    mask.texels.assign(static_cast<size_t>(mask.width) * mask.height, 0);

    // Even-odd scanline fill per polygon (its rings together, so holes cut it), union over polygons.
    std::vector<double> crossings;
    for (const Projected& pr : projected) {
        for (uint32_t y = 0; y < mask.height; ++y) {
            const double north = mask.minNorth + (static_cast<double>(y) + 0.5) / mask.height * mask.sizeNorth;
            crossings.clear();
            for (const auto& ring : pr.rings) {
                for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
                    const glm::dvec2 a = ring[j];
                    const glm::dvec2 b = ring[i];
                    if ((a.y > north) != (b.y > north)) {
                        crossings.push_back(a.x + (north - a.y) * (b.x - a.x) / (b.y - a.y));
                    }
                }
            }
            std::sort(crossings.begin(), crossings.end());
            for (size_t k = 0; k + 1 < crossings.size(); k += 2) {
                const double x0 = (crossings[k] - mask.minEast) / mask.sizeEast * mask.width - 0.5;
                const double x1 = (crossings[k + 1] - mask.minEast) / mask.sizeEast * mask.width - 0.5;
                const int64_t from = std::max<int64_t>(0, static_cast<int64_t>(std::ceil(x0)));
                const int64_t to = std::min<int64_t>(mask.width - 1, static_cast<int64_t>(std::floor(x1)));
                for (int64_t x = from; x <= to; ++x) {
                    mask.texels[static_cast<size_t>(y) * mask.width + static_cast<size_t>(x)] = 255;
                }
            }
        }
    }
    return mask;
}

} // namespace cesium_bgfx
