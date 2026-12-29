#include <cesium_bgfx/SpatialAnalysis.h>

#include <cesium_bgfx/VectorMath.h>

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace cesium_bgfx {

namespace {

constexpr double kDeg2Rad = 3.14159265358979323846 / 180.0;
constexpr double kA = 6378137.0;
constexpr double kF = 1.0 / 298.257223563;
constexpr double kB = kA * (1.0 - kF);
constexpr double kE2 = kF * (2.0 - kF);

double haversineMeters(double lon1, double lat1, double lon2, double lat2) {
    const double r = (2.0 * kA + kB) / 3.0;
    const double dLat = (lat2 - lat1) * kDeg2Rad;
    const double dLon = (lon2 - lon1) * kDeg2Rad;
    const double h = std::sin(dLat / 2) * std::sin(dLat / 2) +
                     std::cos(lat1 * kDeg2Rad) * std::cos(lat2 * kDeg2Rad) * std::sin(dLon / 2) * std::sin(dLon / 2);
    return 2.0 * r * std::asin(std::min(1.0, std::sqrt(h)));
}

// Authalic sphere: sin(beta) = q(phi) / q(pole).
double authalicSin(double phi) {
    const double e = std::sqrt(kE2);
    const auto q = [&](double p) {
        const double s = std::sin(p);
        return (1.0 - kE2) * (s / (1.0 - kE2 * s * s) - (1.0 / (2.0 * e)) * std::log((1.0 - e * s) / (1.0 + e * s)));
    };
    return q(phi) / q(3.14159265358979323846 / 2.0);
}

glm::dvec3 authalicUnit(const LonLatHeight& p) {
    const double sb = std::clamp(authalicSin(p.latDeg * kDeg2Rad), -1.0, 1.0);
    const double cb = std::sqrt(1.0 - sb * sb);
    const double lon = p.lonDeg * kDeg2Rad;
    return {cb * std::cos(lon), cb * std::sin(lon), sb};
}

double triangleArea(const glm::dvec3& a, const glm::dvec3& b, const glm::dvec3& c) {
    return 0.5 * glm::length(glm::cross(b - a, c - a));
}

} // namespace

void SpatialAnalysis::setSurface(HeightSampler heightSampler, RayCaster rayCaster) {
    _heights = std::move(heightSampler);
    _rays = std::move(rayCaster);
}

double SpatialAnalysis::geodesicDistance(double lon1Deg, double lat1Deg, double lon2Deg, double lat2Deg) {
    if (lon1Deg == lon2Deg && lat1Deg == lat2Deg) {
        return 0.0;
    }
    // Vincenty's inverse formula.
    const double U1 = std::atan((1.0 - kF) * std::tan(lat1Deg * kDeg2Rad));
    const double U2 = std::atan((1.0 - kF) * std::tan(lat2Deg * kDeg2Rad));
    const double L = (lon2Deg - lon1Deg) * kDeg2Rad;
    const double sinU1 = std::sin(U1), cosU1 = std::cos(U1), sinU2 = std::sin(U2), cosU2 = std::cos(U2);
    double lambda = L, sinSigma = 0, cosSigma = 0, sigma = 0, cos2Alpha = 0, cos2SigmaM = 0;
    bool converged = false;
    for (int i = 0; i < 200; ++i) {
        const double sinL = std::sin(lambda), cosL = std::cos(lambda);
        sinSigma = std::sqrt((cosU2 * sinL) * (cosU2 * sinL) +
                             (cosU1 * sinU2 - sinU1 * cosU2 * cosL) * (cosU1 * sinU2 - sinU1 * cosU2 * cosL));
        if (sinSigma == 0.0) {
            return 0.0;
        }
        cosSigma = sinU1 * sinU2 + cosU1 * cosU2 * cosL;
        sigma = std::atan2(sinSigma, cosSigma);
        const double sinAlpha = cosU1 * cosU2 * sinL / sinSigma;
        cos2Alpha = 1.0 - sinAlpha * sinAlpha;
        cos2SigmaM = cos2Alpha != 0.0 ? cosSigma - 2.0 * sinU1 * sinU2 / cos2Alpha : 0.0;
        const double C = kF / 16.0 * cos2Alpha * (4.0 + kF * (4.0 - 3.0 * cos2Alpha));
        const double previous = lambda;
        lambda = L + (1.0 - C) * kF * sinAlpha *
                         (sigma + C * sinSigma * (cos2SigmaM + C * cosSigma * (-1.0 + 2.0 * cos2SigmaM * cos2SigmaM)));
        if (std::abs(lambda - previous) < 1e-12) {
            converged = true;
            break;
        }
    }
    if (!converged) {
        return haversineMeters(lon1Deg, lat1Deg, lon2Deg, lat2Deg); // nearly antipodal
    }
    const double u2 = cos2Alpha * (kA * kA - kB * kB) / (kB * kB);
    const double A = 1.0 + u2 / 16384.0 * (4096.0 + u2 * (-768.0 + u2 * (320.0 - 175.0 * u2)));
    const double B = u2 / 1024.0 * (256.0 + u2 * (-128.0 + u2 * (74.0 - 47.0 * u2)));
    const double dSigma =
        B * sinSigma *
        (cos2SigmaM + B / 4.0 * (cosSigma * (-1.0 + 2.0 * cos2SigmaM * cos2SigmaM) -
                                  B / 6.0 * cos2SigmaM * (-3.0 + 4.0 * sinSigma * sinSigma) *
                                      (-3.0 + 4.0 * cos2SigmaM * cos2SigmaM)));
    return kB * A * (sigma - dSigma);
}

DistanceMeasurement SpatialAnalysis::measureDistance(const LonLatHeight& a, const LonLatHeight& b) {
    DistanceMeasurement m;
    const glm::dvec3 pa = vectormath::toEcef(a);
    const glm::dvec3 pb = vectormath::toEcef(b);
    m.straightMeters = glm::length(pb - pa);
    m.geodesicMeters = geodesicDistance(a.lonDeg, a.latDeg, b.lonDeg, b.latDeg);
    m.verticalMeters = b.heightMeters - a.heightMeters;
    // Horizontal plane at the lower point.
    const LonLatHeight& low = a.heightMeters <= b.heightMeters ? a : b;
    const glm::dvec3 up = vectormath::surfaceNormal(low.lonDeg, low.latDeg);
    const glm::dvec3 d = pb - pa;
    const glm::dvec3 horizontal = d - up * glm::dot(d, up);
    m.horizontalMeters = glm::length(horizontal);
    return m;
}

double SpatialAnalysis::polygonAreaGeodesic(const std::vector<LonLatHeight>& ring) {
    std::vector<glm::dvec3> v;
    v.reserve(ring.size());
    for (const LonLatHeight& p : ring) {
        v.push_back(authalicUnit(p));
    }
    if (v.size() > 1 && glm::length(v.front() - v.back()) < 1e-15) {
        v.pop_back();
    }
    if (v.size() < 3) {
        return 0.0;
    }
    double excess = 0.0;
    for (size_t i = 1; i + 1 < v.size(); ++i) {
        const glm::dvec3 &a = v[0], &b = v[i], &c = v[i + 1];
        const double numerator = glm::dot(a, glm::cross(b, c));
        const double denominator = 1.0 + glm::dot(a, b) + glm::dot(b, c) + glm::dot(c, a);
        excess += 2.0 * std::atan2(numerator, denominator);
    }
    const double radiusSquared = kA * kA * 0.5 * (1.0 + (1.0 - kE2) / (2.0 * std::sqrt(kE2)) *
                                                             std::log((1.0 + std::sqrt(kE2)) / (1.0 - std::sqrt(kE2))));
    return std::abs(excess) * radiusSquared;
}

double SpatialAnalysis::polygonArea3D(
    const std::vector<std::vector<LonLatHeight>>& rings,
    const HeightSampler& clampTo,
    double maxEdgeMeters) {
    if (rings.empty()) {
        return 0.0;
    }
    std::vector<std::vector<glm::dvec2>> flat;
    for (const auto& ring : rings) {
        std::vector<glm::dvec2> r;
        for (const LonLatHeight& p : ring) {
            r.emplace_back(p.lonDeg, p.latDeg);
        }
        flat.push_back(std::move(r));
    }
    vectormath::Triangulation t = vectormath::triangulatePolygon(flat);
    if (t.indices.empty()) {
        return 0.0;
    }
    if (clampTo) {
        vectormath::subdivideTriangles(t, maxEdgeMeters, 200000);
    }
    // Heights: from the sampler, else the mean height of the input positions
    // (interpolated: nearest input vertex).
    std::vector<glm::dvec3> ecef(t.vertices.size());
    for (size_t i = 0; i < t.vertices.size(); ++i) {
        double lon = t.vertices[i].x;
        if (lon > 180.0) lon -= 360.0;
        if (lon < -180.0) lon += 360.0;
        double h = 0.0;
        std::optional<double> sampled;
        if (clampTo) {
            sampled = clampTo(lon, t.vertices[i].y);
        }
        if (sampled) {
            h = *sampled;
        } else {
            double best = 1e300;
            for (const auto& ring : rings) {
                for (const LonLatHeight& p : ring) {
                    const double d = (p.lonDeg - lon) * (p.lonDeg - lon) + (p.latDeg - t.vertices[i].y) * (p.latDeg - t.vertices[i].y);
                    if (d < best) {
                        best = d;
                        h = p.heightMeters;
                    }
                }
            }
        }
        ecef[i] = vectormath::toEcef({lon, t.vertices[i].y, h});
    }
    double area = 0.0;
    for (size_t i = 0; i + 2 < t.indices.size(); i += 3) {
        area += triangleArea(ecef[t.indices[i]], ecef[t.indices[i + 1]], ecef[t.indices[i + 2]]);
    }
    return area;
}

double SpatialAnalysis::polylineLength3D(const std::vector<LonLatHeight>& path) {
    double total = 0.0;
    for (size_t i = 1; i < path.size(); ++i) {
        total += glm::length(vectormath::toEcef(path[i]) - vectormath::toEcef(path[i - 1]));
    }
    return total;
}

std::optional<double> SpatialAnalysis::surfaceHeight(double lonDeg, double latDeg) const {
    return _heights ? _heights(lonDeg, latDeg) : std::nullopt;
}

std::optional<double> SpatialAnalysis::heightAboveTerrain(const LonLatHeight& position) const {
    const auto h = surfaceHeight(position.lonDeg, position.latDeg);
    if (!h) {
        return std::nullopt;
    }
    return position.heightMeters - *h;
}

double SpatialAnalysis::polylineDistanceClamped(const std::vector<LonLatHeight>& path, double maxSegmentMeters) const {
    std::vector<LonLatHeight> dense = vectormath::densifyPath(path, std::max(0.5, maxSegmentMeters), 200000);
    for (LonLatHeight& p : dense) {
        if (const auto h = surfaceHeight(p.lonDeg, p.latDeg)) {
            p.heightMeters = *h;
        }
    }
    return polylineLength3D(dense);
}

LineOfSightResult SpatialAnalysis::lineOfSight(const LonLatHeight& observer, const LonLatHeight& target) const {
    LineOfSightResult r;
    r.observerEcef = vectormath::toEcef(observer);
    r.targetEcef = vectormath::toEcef(target);
    const glm::dvec3 d = r.targetEcef - r.observerEcef;
    r.totalMeters = glm::length(d);
    r.visibleMeters = r.totalMeters;
    if (r.totalMeters < 1e-6 || !_rays) {
        return r;
    }
    const glm::dvec3 dir = d / r.totalMeters;
    // Stop a hair short of the target so a target lying on the surface is visible.
    const double slack = std::min(0.5, 0.001 * r.totalMeters);
    const auto hit = _rays(r.observerEcef, dir);
    if (hit && *hit < r.totalMeters - slack) {
        r.visible = false;
        r.visibleMeters = *hit;
        r.obstructionEcef = r.observerEcef + dir * *hit;
        r.obstruction = vectormath::fromEcef(*r.obstructionEcef);
    }
    return r;
}

std::vector<Entity> SpatialAnalysis::lineOfSightEntities(
    const LineOfSightResult& result,
    const std::string& idPrefix,
    const LineOfSightStyle& style) {
    const auto line = [&](const std::string& id, const glm::dvec3& a, const glm::dvec3& b, const Color& color) {
        Entity e;
        e.id = id;
        e.name = id;
        PolylineGraphics p;
        p.positions = {vectormath::fromEcef(a), vectormath::fromEcef(b)};
        p.color = color;
        p.widthPixels = style.widthPixels;
        e.polyline = p;
        return e;
    };
    std::vector<Entity> out;
    if (result.visible) {
        out.push_back(line(idPrefix + "/visible", result.observerEcef, result.targetEcef, style.visibleColor));
    } else {
        out.push_back(line(idPrefix + "/visible", result.observerEcef, *result.obstructionEcef, style.visibleColor));
        out.push_back(line(idPrefix + "/occluded", *result.obstructionEcef, result.targetEcef, style.occludedColor));
    }
    return out;
}

} // namespace cesium_bgfx
