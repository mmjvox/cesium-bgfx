#pragma once

#include <cesium_bgfx/Clock.h>
#include <cesium_bgfx/Entity.h>
#include <cesium_bgfx/Export.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cesium_bgfx {

enum class VectorFormat { Auto, GeoJson, Kml, Czml };

// Look given to features that carry no style of their own.
struct VectorStyleDefaults {
    HeightMode heightMode = HeightMode::Absolute;
    Color stroke{1.0f, 0.85f, 0.1f, 1.0f};
    float strokeWidth = 2.0f;
    Color fill{1.0f, 0.85f, 0.1f, 0.35f};
    Color marker{1.0f, 0.85f, 0.1f, 1.0f};
    // Points get a label from their "name" / "title" property.
    bool labelPoints = true;
};

struct VectorLoadResult {
    std::vector<Entity> entities;
    // CZML only: the clock of the "document" packet (interval, current time,
    // multiplier, range), if it has one.
    std::optional<ClockSettings> clock;
    std::vector<std::string> errors;
    std::vector<std::string> warnings;

    bool ok() const noexcept { return errors.empty(); }
};

// GeoJSON: Point, MultiPoint, LineString, MultiLineString, Polygon,
// MultiPolygon, GeometryCollection, Feature, FeatureCollection. Understood
// properties (simplestyle): stroke, stroke-width, stroke-opacity, fill,
// fill-opacity, marker-color, title / name, description. Every property is
// also kept for picking.
CESIUM_BGFX_API VectorLoadResult loadGeoJson(std::string_view text, const VectorStyleDefaults& defaults = {});

// KML core subset: Document / Folder (-> `Entity::parent`), Placemark with
// Point, LineString, Polygon (incl. inner boundaries) and MultiGeometry;
// Style / StyleMap (normal) with LineStyle, PolyStyle, IconStyle, LabelStyle,
// referenced by styleUrl or inline; ExtendedData; altitudeMode.
CESIUM_BGFX_API VectorLoadResult loadKml(std::string_view text, const VectorStyleDefaults& defaults = {});

// CZML core subset: packets with id, name, description, parent, availability,
// position (cartographicDegrees / cartographicRadians / cartesian /
// cartesianVelocity, constant or time-tagged by "epoch" or ISO 8601 strings,
// with LINEAR / LAGRANGE / HERMITE interpolation and forward / backward
// extrapolation), orientation (unitQuaternion, velocityReference), path,
// polyline, polygon, billboard, label and model; and the "document" packet's
// clock (VectorLoadResult::clock). A sampled position becomes
// `Entity::positionProperty` (evaluated against the clock by the viewer) and is
// also kept in `Entity::position.samples`; `Entity::position.value` is the
// first sample.
CESIUM_BGFX_API VectorLoadResult loadCzml(std::string_view text, const VectorStyleDefaults& defaults = {});

// Guesses the format from a file name, else from the text.
CESIUM_BGFX_API VectorFormat detectVectorFormat(std::string_view fileName, std::string_view text);

CESIUM_BGFX_API VectorLoadResult loadVector(
    VectorFormat format,
    std::string_view text,
    const VectorStyleDefaults& defaults = {});

// Reads a file and loads it. Format Auto = detectVectorFormat.
CESIUM_BGFX_API VectorLoadResult loadVectorFile(
    const std::string& path,
    VectorFormat format = VectorFormat::Auto,
    const VectorStyleDefaults& defaults = {});

// "#rgb", "#rrggbb", "#rrggbbaa" or a CSS colour name. Returns false if not
// understood (`out` is untouched).
CESIUM_BGFX_API bool parseColor(std::string_view text, Color& out);

} // namespace cesium_bgfx
