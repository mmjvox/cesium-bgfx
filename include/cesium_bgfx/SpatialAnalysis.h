#pragma once

#include <cesium_bgfx/Entity.h>
#include <cesium_bgfx/Export.h>

#include <glm/vec3.hpp>

#include <functional>
#include <optional>
#include <vector>

namespace cesium_bgfx {

/// @file
/// Spatial analysis: measurements, line of sight, and the settings of the GPU
/// analyses (terrain shading modes and viewshed) drawn by GlobeViewer.

/// Height of the surface (metres above the WGS84 ellipsoid) at a position, or
/// nothing where no terrain / tile is loaded.
using HeightSampler = std::function<std::optional<double>(double lonDeg, double latDeg)>;

/// Distance along a ray (ECEF origin and unit direction) to the nearest loaded
/// surface, or nothing if the ray hits none.
using RayCaster = std::function<std::optional<double>(const glm::dvec3& originEcef, const glm::dvec3& directionEcef)>;

/// Result of SpatialAnalysis::measureDistance().
struct DistanceMeasurement {
    /// Straight line through space between the two points (metres).
    double straightMeters = 0.0;
    /// Distance along the WGS84 surface between the two ground positions
    /// (geodesic, Vincenty), ignoring height.
    double geodesicMeters = 0.0;
    /// Straight-line distance expressed as horizontal component: the length of
    /// the chord's projection on the local horizontal plane at the lower point.
    double horizontalMeters = 0.0;
    /// Height difference b - a measured along the local vertical (signed).
    double verticalMeters = 0.0;
};

/// Result of SpatialAnalysis::lineOfSight().
struct LineOfSightResult {
    /// True if nothing blocks the segment.
    bool visible = true;
    glm::dvec3 observerEcef{0.0};
    glm::dvec3 targetEcef{0.0};
    /// Where the segment first meets the surface (set when not visible).
    std::optional<glm::dvec3> obstructionEcef;
    LonLatHeight obstruction{};
    /// Length of the segment, and of the part before the obstruction.
    double totalMeters = 0.0;
    double visibleMeters = 0.0;
};

/// Colours of the entities LineOfSightResult is drawn with.
struct LineOfSightStyle {
    Color visibleColor{0.1f, 0.9f, 0.2f, 1.0f};
    Color occludedColor{0.95f, 0.15f, 0.1f, 1.0f};
    float widthPixels = 3.0f;
};

/// Measurements and visibility queries against the loaded surface.
///
/// The static functions are pure geometry. The instance functions use the
/// surface set with setSurface(); GlobeViewer::analysis() returns an instance
/// bound to the tiles it renders (render thread only).
class CESIUM_BGFX_API SpatialAnalysis {
public:
    SpatialAnalysis() = default;

    /// Binds the surface used by clamped measurements and line of sight.
    void setSurface(HeightSampler heightSampler, RayCaster rayCaster);
    bool hasSurface() const noexcept { return static_cast<bool>(_heights) && static_cast<bool>(_rays); }

    // --- Pure geometry ----------------------------------------------------
    /// Straight, geodesic, horizontal and vertical distance between two points.
    static DistanceMeasurement measureDistance(const LonLatHeight& a, const LonLatHeight& b);
    /// Length of the geodesic between two ground positions on WGS84 (metres).
    static double geodesicDistance(double lon1Deg, double lat1Deg, double lon2Deg, double lat2Deg);
    /// Area (m^2) of a polygon on the WGS84 surface. `ring` is the boundary
    /// (first position need not be repeated). Uses an equal-area mapping of the
    /// ellipsoid; edges are great circles on that mapping, accurate to ~0.1 %
    /// for edges up to a few hundred kilometres.
    static double polygonAreaGeodesic(const std::vector<LonLatHeight>& ring);
    /// 3D area (m^2): the sum of the triangle areas of the polygon (holes
    /// allowed, rings[0] is the outer boundary) in ECEF at the positions'
    /// heights. With a sampler, the polygon is subdivided to `maxEdgeMeters`
    /// and its vertices are draped onto the surface (area of the terrain).
    static double polygonArea3D(
        const std::vector<std::vector<LonLatHeight>>& rings,
        const HeightSampler& clampTo = {},
        double maxEdgeMeters = 50.0);
    /// Length of a path through space (sum of the straight segments).
    static double polylineLength3D(const std::vector<LonLatHeight>& path);

    // --- Against the bound surface ----------------------------------------
    /// Height of the surface at a position (nothing if not loaded).
    std::optional<double> surfaceHeight(double lonDeg, double latDeg) const;
    /// Height of a position above the surface below it (negative: underground).
    std::optional<double> heightAboveTerrain(const LonLatHeight& position) const;
    /// Length of a path draped onto the surface: it is densified to segments of
    /// at most `maxSegmentMeters`, each point is put on the terrain (or kept at
    /// its own height where none is loaded), and the 3D segments are summed.
    double polylineDistanceClamped(const std::vector<LonLatHeight>& path, double maxSegmentMeters = 25.0) const;
    /// Whether the target can be seen from the observer: casts a ray against
    /// the rendered tiles.
    LineOfSightResult lineOfSight(const LonLatHeight& observer, const LonLatHeight& target) const;
    /// The entities that draw a result: a green polyline up to the obstruction
    /// and a red one beyond it (one green polyline when visible).
    static std::vector<Entity> lineOfSightEntities(
        const LineOfSightResult& result,
        const std::string& idPrefix = "los",
        const LineOfSightStyle& style = {});

private:
    HeightSampler _heights;
    RayCaster _rays;
};

// ---------------------------------------------------------------------------
// GPU analyses (GlobeViewer::setTerrainAnalysis / setViewshed)
// ---------------------------------------------------------------------------

/// How the surface of the globe and of tiles is coloured.
enum class TerrainShadingMode {
    None,
    /// Colour ramp by height above the ellipsoid.
    Elevation,
    /// Colour ramp by slope angle (0 = flat, 90 = vertical), from the face normal.
    Slope,
    /// Colour wheel by compass direction the surface faces (flat areas stay grey).
    Aspect,
};

/// One stop of a colour ramp.
struct ColorRampStop {
    bool operator==(const ColorRampStop&) const = default;

    float value = 0.0f; ///< metres (Elevation) or degrees (Slope)
    Color color{};
};

struct TerrainAnalysisSettings {
    bool operator==(const TerrainAnalysisSettings&) const = default;

    TerrainShadingMode mode = TerrainShadingMode::None;
    /// Up to 8 stops in increasing order. Empty = a default ramp for the mode.
    std::vector<ColorRampStop> ramp;
    /// How much of the analysis colour replaces the surface colour (0..1).
    float opacity = 0.85f;
    /// Contour lines: drawn over any mode (also with mode None) every
    /// `contourInterval` metres of height; 0 = off.
    double contourIntervalMeters = 0.0;
    /// Every n-th line is drawn thicker ("index contour"); 0 or 1 = none.
    int contourIndexEvery = 5;
    Color contourColor{0.05f, 0.05f, 0.05f, 1.0f};
    float contourWidthPixels = 1.5f;
};

struct ViewshedSettings {
    bool operator==(const ViewshedSettings&) const = default;

    bool enabled = false;
    LonLatHeight observer{};
    /// The observer's height is added to the terrain below it.
    bool observerRelativeToGround = true;
    /// Farthest distance analysed (m). Beyond it, nothing is coloured.
    double maxDistanceMeters = 5000.0;
    /// Looking direction and field of view (degrees). 360 x 180 = all around.
    double headingDeg = 0.0;
    double pitchDeg = 0.0;
    double horizontalFovDeg = 360.0;
    double verticalFovDeg = 180.0;
    Color visibleColor{0.1f, 0.85f, 0.2f, 1.0f};
    Color occludedColor{0.9f, 0.1f, 0.1f, 1.0f};
    float opacity = 0.55f;
    /// Resolution of one cube face of the depth map.
    uint32_t resolution = 1024;
    /// Depth bias as a fraction of the distance, plus a constant (m).
    float biasFraction = 0.002f;
    float biasMeters = 0.5f;
};

} // namespace cesium_bgfx
