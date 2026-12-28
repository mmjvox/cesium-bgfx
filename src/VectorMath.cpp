#include <cesium_bgfx/VectorMath.h>

#include <CesiumGeospatial/Cartographic.h>
#include <CesiumGeospatial/Ellipsoid.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <unordered_map>

namespace cesium_bgfx::vectormath {

namespace {

constexpr double kPi       = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kMetersPerDegree = 111320.0;

double wrapNear(double lon, double reference) {
    while (lon - reference > 180.0) {
        lon -= 360.0;
    }
    while (lon - reference < -180.0) {
        lon += 360.0;
    }
    return lon;
}

double cross(const glm::dvec2& o, const glm::dvec2& a, const glm::dvec2& b) {
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

double signedArea(const std::vector<glm::dvec2>& pts, const std::vector<uint32_t>& ring) {
    double area = 0.0;
    for (size_t i = 0; i < ring.size(); ++i) {
        const glm::dvec2& a = pts[ring[i]];
        const glm::dvec2& b = pts[ring[(i + 1) % ring.size()]];
        area += a.x * b.y - b.x * a.y;
    }
    return area * 0.5;
}

// Proper crossing of segments (shared end points do not count).
bool segmentsCross(const glm::dvec2& a, const glm::dvec2& b, const glm::dvec2& c, const glm::dvec2& d) {
    const double d1 = cross(a, b, c);
    const double d2 = cross(a, b, d);
    const double d3 = cross(c, d, a);
    const double d4 = cross(c, d, b);
    return ((d1 > 0.0 && d2 < 0.0) || (d1 < 0.0 && d2 > 0.0)) && ((d3 > 0.0 && d4 < 0.0) || (d3 < 0.0 && d4 > 0.0));
}

bool samePoint(const glm::dvec2& a, const glm::dvec2& b) { return a.x == b.x && a.y == b.y; }

bool pointInTriangle(const glm::dvec2& p, const glm::dvec2& a, const glm::dvec2& b, const glm::dvec2& c) {
    return cross(a, b, p) >= 0.0 && cross(b, c, p) >= 0.0 && cross(c, a, p) >= 0.0;
}

} // namespace

glm::dvec3 toEcef(const LonLatHeight& p) {
    return CesiumGeospatial::Ellipsoid::WGS84.cartographicToCartesian(
        CesiumGeospatial::Cartographic(p.lonDeg * kDegToRad, p.latDeg * kDegToRad, p.heightMeters));
}

LonLatHeight fromEcef(const glm::dvec3& ecef) {
    const auto c = CesiumGeospatial::Ellipsoid::WGS84.cartesianToCartographic(ecef);
    if (!c) {
        return {};
    }
    return {c->longitude / kDegToRad, c->latitude / kDegToRad, c->height};
}

glm::dvec3 surfaceNormal(double lonDeg, double latDeg) {
    const double lon = lonDeg * kDegToRad;
    const double lat = latDeg * kDegToRad;
    // The ellipsoid normal at a point on the surface, via the geodetic form.
    return glm::dvec3(std::cos(lat) * std::cos(lon), std::cos(lat) * std::sin(lon), std::sin(lat));
}

glm::vec3 toRte(const glm::dvec3& ecef, const glm::dvec3& eyeEcef) {
    return glm::vec3(ecef - eyeEcef);
}

Triangulation triangulatePolygon(const std::vector<std::vector<glm::dvec2>>& inputRings) {
    Triangulation out;
    if (inputRings.empty() || inputRings[0].size() < 3) {
        return out;
    }

    const double refLon = inputRings[0][0].x;
    double sumLat       = 0.0;
    for (const glm::dvec2& p : inputRings[0]) {
        sumLat += p.y;
    }
    const double lonScale = std::max(0.01, std::cos(sumLat / static_cast<double>(inputRings[0].size()) * kDegToRad));

    // Vertices (degrees, unwrapped) and a planar copy (lon scaled by cos(lat))
    // in which the geometry is done.
    std::vector<glm::dvec2> planar;
    std::vector<std::vector<uint32_t>> rings;
    for (const auto& input : inputRings) {
        std::vector<uint32_t> ring;
        for (size_t i = 0; i < input.size(); ++i) {
            const glm::dvec2 p(wrapNear(input[i].x, refLon), input[i].y);
            if (!ring.empty() && samePoint(out.vertices[ring.back()], p)) {
                continue;
            }
            ring.push_back(static_cast<uint32_t>(out.vertices.size()));
            out.vertices.push_back(p);
            planar.emplace_back(p.x * lonScale, p.y);
        }
        while (ring.size() > 1 && samePoint(out.vertices[ring.front()], out.vertices[ring.back()])) {
            ring.pop_back();
        }
        if (ring.size() < 3) {
            if (&input == &inputRings[0]) {
                return {};
            }
            continue; // a degenerate hole is ignored
        }
        rings.push_back(std::move(ring));
    }

    // Outer ring counter-clockwise, holes clockwise.
    for (size_t r = 0; r < rings.size(); ++r) {
        const bool ccw = signedArea(planar, rings[r]) > 0.0;
        if (ccw != (r == 0)) {
            std::reverse(rings[r].begin(), rings[r].end());
        }
    }

    // Bridge each hole into the outer ring, right-most hole first.
    std::vector<uint32_t> poly = rings[0];
    std::vector<size_t> holeOrder;
    for (size_t r = 1; r < rings.size(); ++r) {
        holeOrder.push_back(r);
    }
    const auto maxX = [&](size_t r) {
        double m = -std::numeric_limits<double>::max();
        for (uint32_t i : rings[r]) {
            m = std::max(m, planar[i].x);
        }
        return m;
    };
    std::sort(holeOrder.begin(), holeOrder.end(), [&](size_t a, size_t b) { return maxX(a) > maxX(b); });

    for (size_t h = 0; h < holeOrder.size(); ++h) {
        const std::vector<uint32_t>& hole = rings[holeOrder[h]];
        // Hole vertex with the largest x.
        size_t mi = 0;
        for (size_t i = 1; i < hole.size(); ++i) {
            if (planar[hole[i]].x > planar[hole[mi]].x) {
                mi = i;
            }
        }
        const glm::dvec2& m = planar[hole[mi]];

        // Nearest polygon vertex that M sees: the bridge may not cross any
        // edge of the polygon or of the holes still to be merged.
        std::vector<size_t> candidates(poly.size());
        std::iota(candidates.begin(), candidates.end(), 0);
        std::sort(candidates.begin(), candidates.end(), [&](size_t a, size_t b) {
            const glm::dvec2 da = planar[poly[a]] - m;
            const glm::dvec2 db = planar[poly[b]] - m;
            return da.x * da.x + da.y * da.y < db.x * db.x + db.y * db.y;
        });
        const auto crossesRing = [&](const std::vector<uint32_t>& ring, const glm::dvec2& v) {
            for (size_t i = 0; i < ring.size(); ++i) {
                const glm::dvec2& a = planar[ring[i]];
                const glm::dvec2& b = planar[ring[(i + 1) % ring.size()]];
                if (segmentsCross(m, v, a, b)) {
                    return true;
                }
            }
            return false;
        };
        size_t best = candidates.empty() ? 0 : candidates[0];
        for (size_t c : candidates) {
            const glm::dvec2& v = planar[poly[c]];
            bool blocked        = crossesRing(poly, v);
            for (size_t k = h; k < holeOrder.size() && !blocked; ++k) {
                blocked = crossesRing(rings[holeOrder[k]], v);
            }
            if (!blocked) {
                best = c;
                break;
            }
        }

        std::vector<uint32_t> merged;
        merged.reserve(poly.size() + hole.size() + 2);
        for (size_t i = 0; i <= best; ++i) {
            merged.push_back(poly[i]);
        }
        for (size_t k = 0; k <= hole.size(); ++k) {
            merged.push_back(hole[(mi + k) % hole.size()]);
        }
        merged.push_back(poly[best]);
        for (size_t i = best + 1; i < poly.size(); ++i) {
            merged.push_back(poly[i]);
        }
        poly = std::move(merged);
    }

    // Ear clipping on a circular list.
    const size_t n = poly.size();
    std::vector<size_t> next(n), prev(n);
    for (size_t i = 0; i < n; ++i) {
        next[i] = (i + 1) % n;
        prev[i] = (i + n - 1) % n;
    }
    size_t remaining = n;
    size_t cur       = 0;
    size_t guard     = 0;
    const auto isEar = [&](size_t i) {
        const glm::dvec2& a = planar[poly[prev[i]]];
        const glm::dvec2& b = planar[poly[i]];
        const glm::dvec2& c = planar[poly[next[i]]];
        if (cross(a, b, c) <= 0.0) {
            return false; // reflex or flat
        }
        for (size_t k = next[next[i]]; k != prev[i]; k = next[k]) {
            const glm::dvec2& p = planar[poly[k]];
            if (samePoint(p, a) || samePoint(p, b) || samePoint(p, c)) {
                continue; // bridge duplicates
            }
            if (pointInTriangle(p, a, b, c)) {
                return false;
            }
        }
        return true;
    };
    while (remaining > 3) {
        bool clipped = false;
        size_t i     = cur;
        for (size_t tries = 0; tries < remaining; ++tries, i = next[i]) {
            if (isEar(i)) {
                out.indices.push_back(poly[prev[i]]);
                out.indices.push_back(poly[i]);
                out.indices.push_back(poly[next[i]]);
                next[prev[i]] = next[i];
                prev[next[i]] = prev[i];
                cur           = next[i];
                --remaining;
                clipped = true;
                break;
            }
        }
        if (!clipped) {
            // Degenerate / self-touching input: drop a vertex to make progress.
            if (++guard > n) {
                break;
            }
            next[prev[cur]] = next[cur];
            prev[next[cur]] = prev[cur];
            cur             = next[cur];
            --remaining;
        }
    }
    if (remaining == 3) {
        const size_t a = cur, b = next[cur], c = next[next[cur]];
        if (cross(planar[poly[a]], planar[poly[b]], planar[poly[c]]) > 0.0) {
            out.indices.push_back(poly[a]);
            out.indices.push_back(poly[b]);
            out.indices.push_back(poly[c]);
        }
    }
    return out;
}

void subdivideTriangles(Triangulation& tri, double maxEdgeMeters, size_t maxVertices) {
    if (maxEdgeMeters <= 0.0) {
        return;
    }
    const auto edgeMeters = [&](uint32_t a, uint32_t b) {
        const glm::dvec2& p = tri.vertices[a];
        const glm::dvec2& q = tri.vertices[b];
        const double midLat = (p.y + q.y) * 0.5 * kDegToRad;
        const double dx     = (q.x - p.x) * std::cos(midLat);
        const double dy     = q.y - p.y;
        return std::sqrt(dx * dx + dy * dy) * kMetersPerDegree;
    };
    const auto key = [](uint32_t a, uint32_t b) {
        return (static_cast<uint64_t>(std::min(a, b)) << 32) | std::max(a, b);
    };

    for (int pass = 0; pass < 16; ++pass) {
        std::unordered_map<uint64_t, uint32_t> mids; // edge -> new vertex index (filled below)
        std::vector<uint64_t> toSplit;
        for (size_t t = 0; t + 2 < tri.indices.size(); t += 3) {
            for (int e = 0; e < 3; ++e) {
                const uint32_t a = tri.indices[t + static_cast<size_t>(e)];
                const uint32_t b = tri.indices[t + static_cast<size_t>((e + 1) % 3)];
                const uint64_t k = key(a, b);
                if (mids.count(k) == 0 && edgeMeters(a, b) > maxEdgeMeters) {
                    mids[k] = 0;
                    toSplit.push_back(k);
                }
            }
        }
        if (toSplit.empty() || tri.vertices.size() + toSplit.size() > maxVertices) {
            return;
        }
        for (uint64_t k : toSplit) {
            const uint32_t a = static_cast<uint32_t>(k >> 32);
            const uint32_t b = static_cast<uint32_t>(k & 0xffffffffu);
            mids[k]          = static_cast<uint32_t>(tri.vertices.size());
            tri.vertices.push_back((tri.vertices[a] + tri.vertices[b]) * 0.5);
        }

        std::vector<uint32_t> out;
        out.reserve(tri.indices.size() * 2);
        const auto emit = [&](uint32_t a, uint32_t b, uint32_t c) {
            out.push_back(a);
            out.push_back(b);
            out.push_back(c);
        };
        for (size_t t = 0; t + 2 < tri.indices.size(); t += 3) {
            const uint32_t v[3] = {tri.indices[t], tri.indices[t + 1], tri.indices[t + 2]};
            uint32_t m[3]; // midpoint of edge v[i] -> v[i+1], or ~0u
            int count = 0;
            for (int e = 0; e < 3; ++e) {
                const auto it = mids.find(key(v[e], v[(e + 1) % 3]));
                m[e]          = it != mids.end() ? it->second : ~0u;
                count += m[e] != ~0u ? 1 : 0;
            }
            if (count == 0) {
                emit(v[0], v[1], v[2]);
            } else if (count == 3) {
                emit(v[0], m[0], m[2]);
                emit(m[0], v[1], m[1]);
                emit(m[2], m[1], v[2]);
                emit(m[0], m[1], m[2]);
            } else if (count == 1) {
                const int e = m[0] != ~0u ? 0 : (m[1] != ~0u ? 1 : 2);
                const uint32_t a = v[e], b = v[(e + 1) % 3], c = v[(e + 2) % 3];
                emit(a, m[e], c);
                emit(m[e], b, c);
            } else {
                // Two split edges: the unsplit one is e0.
                const int e = m[0] == ~0u ? 0 : (m[1] == ~0u ? 1 : 2);
                const uint32_t a = v[e], b = v[(e + 1) % 3], c = v[(e + 2) % 3];
                const uint32_t mb = m[(e + 1) % 3]; // between b and c
                const uint32_t mc = m[(e + 2) % 3]; // between c and a
                emit(a, b, mb);
                emit(a, mb, mc);
                emit(mc, mb, c);
            }
        }
        tri.indices = std::move(out);
    }
}

std::vector<LonLatHeight> densifyPath(
    const std::vector<LonLatHeight>& path,
    double maxSegmentMeters,
    size_t maxPoints,
    bool closed) {
    std::vector<LonLatHeight> out;
    if (path.empty()) {
        return out;
    }
    const size_t segments = closed ? path.size() : path.size() - 1;
    const auto lengthOf   = [&](size_t i) {
        const LonLatHeight& a = path[i];
        const LonLatHeight& b = path[(i + 1) % path.size()];
        return glm::length(toEcef(a) - toEcef({wrapNear(b.lonDeg, a.lonDeg), b.latDeg, b.heightMeters}));
    };
    double total = 0.0;
    std::vector<double> lengths(segments);
    for (size_t i = 0; i < segments; ++i) {
        lengths[i] = lengthOf(i);
        total += lengths[i];
    }
    // Widen the spacing if the budget would be exceeded.
    double spacing = std::max(maxSegmentMeters, 1e-3);
    if (maxPoints > path.size() && total / spacing > static_cast<double>(maxPoints - path.size())) {
        spacing = total / static_cast<double>(maxPoints - path.size());
    }
    for (size_t i = 0; i < segments; ++i) {
        const LonLatHeight& a = path[i];
        const LonLatHeight& b = path[(i + 1) % path.size()];
        const double lonB     = wrapNear(b.lonDeg, a.lonDeg);
        const size_t pieces   = std::max<size_t>(1, static_cast<size_t>(std::ceil(lengths[i] / spacing)));
        for (size_t k = 0; k < pieces; ++k) {
            const double t = static_cast<double>(k) / static_cast<double>(pieces);
            out.push_back({a.lonDeg + (lonB - a.lonDeg) * t, a.latDeg + (b.latDeg - a.latDeg) * t,
                           a.heightMeters + (b.heightMeters - a.heightMeters) * t});
        }
    }
    if (!closed) {
        out.push_back(path.back());
    }
    return out;
}

bool projectToPixels(
    const GlobeCamera& camera,
    const glm::dvec3& ecef,
    uint32_t viewportWidth,
    uint32_t viewportHeight,
    glm::dvec2& pixel,
    double* depth) {
    const glm::dvec3 v = ecef - camera.getPositionEcef();
    const double z     = glm::dot(v, camera.getForwardEcef());
    if (z <= 1e-6) {
        return false;
    }
    const double w          = static_cast<double>(std::max(1u, viewportWidth));
    const double h          = static_cast<double>(std::max(1u, viewportHeight));
    const double tanHalfY   = std::tan(camera.getVerticalFovRad() * 0.5);
    const double tanHalfX   = tanHalfY * (w / h);
    const double ndcX       = glm::dot(v, camera.getRightEcef()) / (z * tanHalfX);
    const double ndcY       = glm::dot(v, camera.getUpEcef()) / (z * tanHalfY);
    pixel                   = glm::dvec2((ndcX * 0.5 + 0.5) * w, (0.5 - ndcY * 0.5) * h);
    if (depth) {
        *depth = z;
    }
    return true;
}

double distanceToSegment(const glm::dvec2& p, const glm::dvec2& a, const glm::dvec2& b) {
    const glm::dvec2 ab = b - a;
    const double len2   = glm::dot(ab, ab);
    const double t      = len2 > 0.0 ? std::clamp(glm::dot(p - a, ab) / len2, 0.0, 1.0) : 0.0;
    return glm::length(p - (a + ab * t));
}

} // namespace cesium_bgfx::vectormath
