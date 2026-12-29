// Measurements and line of sight (no GPU).
#include <cesium_bgfx/SpatialAnalysis.h>
#include <cesium_bgfx/VectorMath.h>

#include <cmath>
#include <cstdio>

using namespace cesium_bgfx;

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}
bool near(double a, double b, double tol) { return std::abs(a - b) <= tol; }
} // namespace

int main() {
    // Geodesic distance: published Vincenty / Karney values.
    // Flinders Peak -> Buninyong (Vincenty's own example): 54972.271 m.
    check(near(SpatialAnalysis::geodesicDistance(144.42486788888889, -37.95103341666667, 143.92649552777777, -37.65282113888889), 54972.271, 0.01),
          "Vincenty example (Flinders Peak - Buninyong)");
    // One degree of longitude on the equator: a * pi / 180.
    check(near(SpatialAnalysis::geodesicDistance(0, 0, 1, 0), 111319.4908, 0.01), "1 degree on the equator");
    // One degree of latitude at the equator: 110574.3886 m.
    check(near(SpatialAnalysis::geodesicDistance(0, 0, 0, 1), 110574.3886, 0.01), "1 degree of latitude");
    check(SpatialAnalysis::geodesicDistance(10, 20, 10, 20) == 0.0, "zero distance");
    // Nearly antipodal falls back instead of failing: roughly half the circumference.
    check(SpatialAnalysis::geodesicDistance(0, 0, 179.9, 0.1) > 19.9e6, "near-antipodal distance");

    // 3D components.
    const DistanceMeasurement m = SpatialAnalysis::measureDistance({10, 45, 0}, {10, 45, 100});
    check(near(m.straightMeters, 100.0, 1e-6) && near(m.verticalMeters, 100.0, 1e-9) && m.horizontalMeters < 1e-6 &&
              near(m.geodesicMeters, 0.0, 1e-9),
          "a vertical segment is all vertical");
    const DistanceMeasurement n = SpatialAnalysis::measureDistance({10, 45, 0}, {10.01, 45, 0});
    check(n.verticalMeters == 0.0 && near(n.straightMeters, n.geodesicMeters, 0.01) &&
              near(n.horizontalMeters, n.straightMeters, 0.01),
          "a horizontal segment: the chord is the chord and the arc agree to a millimetre " + std::to_string(n.straightMeters) + " " +
              std::to_string(n.geodesicMeters) + " " + std::to_string(n.horizontalMeters));

    // Areas. A 1 x 1 degree cell on the equator: 12308.8 km^2 (ellipsoid).
    const std::vector<LonLatHeight> cell = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
    const double area = SpatialAnalysis::polygonAreaGeodesic(cell);
    check(near(area, 12308.78e6, 12308.78e6 * 0.002), "1x1 degree cell area: " + std::to_string(area));
    // Orientation does not matter.
    const std::vector<LonLatHeight> reversed(cell.rbegin(), cell.rend());
    check(near(SpatialAnalysis::polygonAreaGeodesic(reversed), area, 1e-3), "area is independent of winding");
    // A 100 m square (small polygon): close to 10000 m^2 in both the geodesic and the 3D version.
    const double dLon = 100.0 / (111319.49 * std::cos(45.0 * 3.14159265358979 / 180.0)), dLat = 100.0 / 111132.0;
    const std::vector<LonLatHeight> sq = {{10, 45, 0}, {10 + dLon, 45, 0}, {10 + dLon, 45 + dLat, 0}, {10, 45 + dLat, 0}};
    check(near(SpatialAnalysis::polygonAreaGeodesic(sq), 10000.0, 60.0), "100 m square, geodesic");
    check(near(SpatialAnalysis::polygonArea3D({sq}), 10000.0, 60.0), "100 m square, 3D");
    // Draped on a 30 degree slope the 3D area grows by 1 / cos(30).
    const HeightSampler slope = [&](double lon, double) -> std::optional<double> {
        return (lon - 10.0) / dLon * 100.0 * std::tan(30.0 * 3.14159265358979 / 180.0);
    };
    const double sloped = SpatialAnalysis::polygonArea3D({sq}, slope, 10.0);
    check(near(sloped, 10000.0 / std::cos(30.0 * 3.14159265358979 / 180.0), 150.0), "draped area on a slope: " + std::to_string(sloped));
    check(SpatialAnalysis::polygonAreaGeodesic({{0, 0, 0}, {1, 0, 0}}) == 0.0, "a degenerate polygon has no area");
    // A hole is subtracted.
    const double ring = SpatialAnalysis::polygonArea3D({sq, {{10 + dLon * 0.25, 45 + dLat * 0.25, 0}, {10 + dLon * 0.75, 45 + dLat * 0.25, 0}, {10 + dLon * 0.75, 45 + dLat * 0.75, 0}, {10 + dLon * 0.25, 45 + dLat * 0.75, 0}}});
    check(near(ring, 7500.0, 60.0), "polygon with a hole: " + std::to_string(ring));

    // Polylines.
    const std::vector<LonLatHeight> path = {{10, 45, 0}, {10, 45, 30}, {10, 45, 30}};
    check(near(SpatialAnalysis::polylineLength3D(path), 30.0, 1e-6), "polyline length");

    // Against a flat surface at 100 m and a wall at x = 300 m east of the origin.
    SpatialAnalysis sa;
    const LonLatHeight origin{10, 45, 100};
    const glm::dvec3 eastDir = [&] {
        const glm::dvec3 up = vectormath::surfaceNormal(10, 45);
        return glm::normalize(glm::cross(glm::dvec3(0, 0, 1), up));
    }();
    const glm::dvec3 originEcef = vectormath::toEcef(origin);
    sa.setSurface(
        [](double, double) -> std::optional<double> { return 100.0; },
        [&](const glm::dvec3& o, const glm::dvec3& d) -> std::optional<double> {
            // The wall: the plane through originEcef + 300 east, normal east.
            const double denom = glm::dot(d, eastDir);
            if (std::abs(denom) < 1e-9) return std::nullopt;
            const double t = glm::dot(originEcef + eastDir * 300.0 - o, eastDir) / denom;
            return t > 0 ? std::optional<double>(t) : std::nullopt;
        });
    check(near(*sa.heightAboveTerrain({10, 45, 130}), 30.0, 1e-9), "height above terrain");
    const std::vector<LonLatHeight> flat = {{10, 45, 0}, {10.002, 45, 0}};
    check(near(sa.polylineDistanceClamped(flat, 20.0), SpatialAnalysis::geodesicDistance(10, 45, 10.002, 45), 0.5),
          "clamped polyline on flat ground");
    const glm::dvec3 nearTarget = originEcef + eastDir * 200.0, farTarget = originEcef + eastDir * 500.0;
    const LineOfSightResult visible = sa.lineOfSight(origin, vectormath::fromEcef(nearTarget));
    check(visible.visible && near(visible.visibleMeters, 200.0, 0.01), "target in front of the wall is visible");
    const LineOfSightResult hidden = sa.lineOfSight(origin, vectormath::fromEcef(farTarget));
    check(!hidden.visible && near(hidden.visibleMeters, 300.0, 0.01) && hidden.obstructionEcef &&
              near(glm::length(*hidden.obstructionEcef - (originEcef + eastDir * 300.0)), 0.0, 0.01) && near(hidden.totalMeters, 500.0, 0.01),
          "target behind the wall is occluded at 300 m");
    const auto drawn = SpatialAnalysis::lineOfSightEntities(hidden);
    check(drawn.size() == 2 && drawn[0].polyline && drawn[1].polyline && drawn[0].polyline->color.g > drawn[0].polyline->color.r &&
              drawn[1].polyline->color.r > drawn[1].polyline->color.g,
          "green visible and red occluded segments");
    check(SpatialAnalysis::lineOfSightEntities(visible).size() == 1, "a visible target is one green segment");

    std::printf(failures ? "spatial_analysis: FAILED\n" : "spatial_analysis: ok\n");
    return failures ? 1 : 0;
}
