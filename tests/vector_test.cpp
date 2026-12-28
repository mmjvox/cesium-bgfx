// Vector data without a window or GPU: GeoJSON / KML / CZML loading, polygon
// triangulation, ECEF -> relative-to-eye math, the entity store and entity
// picking.
#include <cesium_bgfx/EntityManager.h>
#include <cesium_bgfx/EntityPicker.h>
#include <cesium_bgfx/GlobeCamera.h>
#include <cesium_bgfx/VectorLoaders.h>
#include <cesium_bgfx/VectorMath.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <thread>

using namespace cesium_bgfx;

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

bool near(double a, double b, double eps = 1e-6) { return std::abs(a - b) <= eps; }
bool nearColor(const Color& c, float r, float g, float b, float a, float eps = 1.5e-2f) {
    return std::abs(c.r - r) < eps && std::abs(c.g - g) < eps && std::abs(c.b - b) < eps && std::abs(c.a - a) < eps;
}

const Entity* find(const VectorLoadResult& r, const std::string& name) {
    for (const Entity& e : r.entities) {
        if (e.name == name) {
            return &e;
        }
    }
    return nullptr;
}

std::string property(const Entity& e, const std::string& key) {
    for (const auto& [k, v] : e.properties) {
        if (k == key) {
            return v;
        }
    }
    return "<missing>";
}

// ---- GeoJSON ----------------------------------------------------------------

void testGeoJson() {
    const char* text = R"({
      "type": "FeatureCollection",
      "features": [
        {"type": "Feature", "id": "p1",
         "properties": {"title": "Cafe", "marker-color": "#ff0000", "seats": 12, "open": true, "tags": ["a", "b"]},
         "geometry": {"type": "Point", "coordinates": [10.5, 20.25, 30]}},
        {"type": "Feature",
         "properties": {"name": "Road", "stroke": "#00ff00", "stroke-width": 5, "stroke-opacity": 0.5},
         "geometry": {"type": "LineString", "coordinates": [[0, 0], [1, 0], [1, 1]]}},
        {"type": "Feature",
         "properties": {"name": "Park", "fill": "#0000ff", "fill-opacity": 0.25, "stroke": "#ffffff"},
         "geometry": {"type": "Polygon", "coordinates": [
            [[0,0],[10,0],[10,10],[0,10],[0,0]],
            [[2,2],[4,2],[4,4],[2,4],[2,2]]]}},
        {"type": "Feature", "properties": {"name": "Multi"},
         "geometry": {"type": "MultiPoint", "coordinates": [[1,1],[2,2],[3,3]]}},
        {"type": "Feature", "properties": {"name": "Lines"},
         "geometry": {"type": "MultiLineString", "coordinates": [[[0,0],[1,1]],[[2,2],[3,3]]]}},
        {"type": "Feature", "properties": {"name": "Islands"},
         "geometry": {"type": "MultiPolygon", "coordinates": [
            [[[0,0],[1,0],[1,1],[0,0]]], [[[5,5],[6,5],[6,6],[5,5]]]]}},
        {"type": "Feature", "properties": {"name": "Collection"},
         "geometry": {"type": "GeometryCollection", "geometries": [
            {"type": "Point", "coordinates": [7, 7]},
            {"type": "LineString", "coordinates": [[7,7],[8,8]]}]}}
      ]})";
    VectorStyleDefaults defaults;
    defaults.heightMode = HeightMode::ClampToGround;
    const VectorLoadResult r = loadGeoJson(text, defaults);
    check(r.ok(), "geojson: parses without errors");
    // 1 + 1 + 1 + 3 + 2 + 2 + 2
    check(r.entities.size() == 12, "geojson: 12 entities, got " + std::to_string(r.entities.size()));

    const Entity* cafe = find(r, "Cafe");
    check(cafe != nullptr, "geojson: point entity found by title");
    if (cafe) {
        check(near(cafe->position.value.lonDeg, 10.5) && near(cafe->position.value.latDeg, 20.25) &&
                  near(cafe->position.value.heightMeters, 30.0),
              "geojson: point position incl. altitude");
        check(cafe->billboard && nearColor(cafe->billboard->color, 1, 0, 0, 1), "geojson: marker-color");
        check(cafe->billboard && cafe->billboard->heightMode == HeightMode::ClampToGround, "geojson: default height mode");
        check(cafe->label && cafe->label->text == "Cafe", "geojson: label from title");
        check(property(*cafe, "seats") == "12", "geojson: numeric property kept");
        check(property(*cafe, "open") == "true", "geojson: bool property kept");
        check(property(*cafe, "tags") == "[a,b]", "geojson: array property kept: " + property(*cafe, "tags"));
        check(property(*cafe, "id") == "p1", "geojson: feature id kept");
    }
    const Entity* road = find(r, "Road");
    check(road && road->polyline && road->polyline->positions.size() == 3, "geojson: line string");
    if (road && road->polyline) {
        check(nearColor(road->polyline->color, 0, 1, 0, 1) && near(road->polyline->widthPixels, 5.0), "geojson: stroke style");
        check(near(road->polyline->opacity, 0.5), "geojson: stroke-opacity");
    }
    const Entity* park = find(r, "Park");
    check(park && park->polygon && park->polygon->rings.size() == 2, "geojson: polygon with a hole");
    if (park && park->polygon) {
        check(nearColor(park->polygon->fillColor, 0, 0, 1, 0.25f), "geojson: fill + fill-opacity");
        check(nearColor(park->polygon->outlineColor, 1, 1, 1, 1), "geojson: polygon stroke");
    }
    check(find(r, "Multi") != nullptr, "geojson: multipoint entity");
    int islands = 0;
    for (const Entity& e : r.entities) {
        islands += (e.name == "Islands" && e.polygon) ? 1 : 0;
    }
    check(islands == 2, "geojson: multipolygon -> 2 polygons");
    std::set<std::string> ids;
    for (const Entity& e : r.entities) {
        ids.insert(e.id);
    }
    check(ids.size() == r.entities.size(), "geojson: entity ids are unique");

    const VectorLoadResult bad = loadGeoJson("{\"type\": \"Nonsense\"", {});
    check(!bad.ok() && bad.entities.empty(), "geojson: malformed input reports an error");
}

// ---- KML --------------------------------------------------------------------

void testKml() {
    const char* text = R"(<?xml version="1.0" encoding="UTF-8"?>
<kml xmlns="http://www.opengis.net/kml/2.2"><Document><name>Doc</name>
  <Style id="lineStyle"><LineStyle><color>ff0000ff</color><width>4</width></LineStyle></Style>
  <Style id="polyStyle"><PolyStyle><color>7f00ff00</color><outline>0</outline></PolyStyle></Style>
  <Style id="iconStyle"><IconStyle><color>ffff0000</color><scale>1.5</scale></IconStyle>
         <LabelStyle><color>ff00ffff</color><scale>2</scale></LabelStyle></Style>
  <StyleMap id="map"><Pair><key>normal</key><styleUrl>#lineStyle</styleUrl></Pair>
                     <Pair><key>highlight</key><styleUrl>#polyStyle</styleUrl></Pair></StyleMap>
  <Folder id="f1"><name>Places</name>
    <Placemark id="pm1"><name>Tower &amp; Co</name><description><![CDATA[<b>tall</b>]]></description>
      <styleUrl>#iconStyle</styleUrl>
      <ExtendedData><Data name="height"><value>324</value></Data></ExtendedData>
      <Point><altitudeMode>absolute</altitudeMode><coordinates>2.2945,48.8584,330</coordinates></Point></Placemark>
    <Placemark><name>Walk</name><styleUrl>#map</styleUrl>
      <LineString><tessellate>1</tessellate><coordinates>
         2.0,48.0,0 2.1,48.1,0
         2.2,48.2,0</coordinates></LineString></Placemark>
    <Folder><name>Inner</name>
      <Placemark><name>Lake</name>
        <Style><PolyStyle><color>ffff0000</color></PolyStyle><LineStyle><color>ff00ff00</color><width>2</width></LineStyle></Style>
        <Polygon><altitudeMode>relativeToGround</altitudeMode>
          <outerBoundaryIs><LinearRing><coordinates>0,0,5 10,0,5 10,10,5 0,10,5 0,0,5</coordinates></LinearRing></outerBoundaryIs>
          <innerBoundaryIs><LinearRing><coordinates>2,2,5 4,2,5 4,4,5 2,4,5 2,2,5</coordinates></LinearRing></innerBoundaryIs>
        </Polygon></Placemark>
    </Folder>
  </Folder>
  <Placemark><name>Multi</name><MultiGeometry>
      <Point><coordinates>1,1</coordinates></Point>
      <LineString><coordinates>1,1 2,2</coordinates></LineString></MultiGeometry></Placemark>
</Document></kml>)";
    const VectorLoadResult r = loadKml(text, {});
    check(r.ok(), "kml: parses without errors");
    const Entity* tower = find(r, "Tower & Co");
    check(tower != nullptr, "kml: placemark with an entity in the name");
    if (tower) {
        check(near(tower->position.value.lonDeg, 2.2945) && near(tower->position.value.heightMeters, 330.0), "kml: point position");
        check(tower->billboard && tower->billboard->heightMode == HeightMode::Absolute, "kml: altitudeMode absolute");
        check(tower->billboard && nearColor(tower->billboard->color, 0, 0, 1, 1), "kml: IconStyle colour is aabbggrr");
        check(tower->billboard && near(tower->billboard->scale, 1.5), "kml: IconStyle scale");
        check(tower->label && nearColor(tower->label->color, 1, 1, 0, 1), "kml: LabelStyle colour");
        check(property(*tower, "height") == "324", "kml: ExtendedData");
        check(tower->description == "<b>tall</b>", "kml: CDATA description");
        check(tower->parent == "f1", "kml: folder is the parent: " + tower->parent);
    }
    const Entity* walk = find(r, "Walk");
    check(walk && walk->polyline && walk->polyline->positions.size() == 3, "kml: linestring coordinates");
    if (walk && walk->polyline) {
        check(nearColor(walk->polyline->color, 1, 0, 0, 1) && near(walk->polyline->widthPixels, 4.0),
              "kml: StyleMap normal -> LineStyle");
        check(walk->polyline->heightMode == HeightMode::ClampToGround, "kml: default altitudeMode is clampToGround");
    }
    const Entity* lake = find(r, "Lake");
    check(lake && lake->polygon && lake->polygon->rings.size() == 2, "kml: polygon with inner boundary");
    if (lake && lake->polygon) {
        check(nearColor(lake->polygon->fillColor, 0, 0, 1, 1), "kml: inline PolyStyle");
        check(nearColor(lake->polygon->outlineColor, 0, 1, 0, 1), "kml: inline LineStyle on polygon");
        check(lake->polygon->heightMode == HeightMode::RelativeToGround, "kml: relativeToGround");
        check(near(lake->polygon->rings[0][0].heightMeters, 5.0), "kml: polygon altitude");
        const Entity* inner = nullptr;
        for (const Entity& e : r.entities) {
            if (e.name == "Inner") {
                inner = &e;
            }
        }
        check(inner && lake->parent == inner->id, "kml: nested folder hierarchy");
        check(inner && inner->parent == "f1", "kml: folder parent chain");
    }
    int multi = 0;
    for (const Entity& e : r.entities) {
        multi += e.name == "Multi" ? 1 : 0;
    }
    check(multi == 2, "kml: MultiGeometry -> one entity per geometry");

    const VectorLoadResult styled = loadKml(R"(<kml><Placemark><name>x</name>
        <Style><PolyStyle><fill>0</fill></PolyStyle></Style>
        <Polygon><outerBoundaryIs><LinearRing><coordinates>0,0 1,0 1,1 0,0</coordinates></LinearRing></outerBoundaryIs></Polygon>
        </Placemark></kml>)", {});
    check(styled.entities.size() == 1 && styled.entities[0].polygon && !styled.entities[0].polygon->fill, "kml: PolyStyle fill 0");

    check(!loadKml("<notkml/>", {}).ok(), "kml: wrong root element is an error");
    check(!loadKml("", {}).ok(), "kml: empty input is an error");
}

// ---- CZML -------------------------------------------------------------------

void testCzml() {
    const char* text = R"([
      {"id": "document", "name": "demo", "version": "1.0"},
      {"id": "ship", "name": "Ship", "description": "a ship",
       "position": {"cartographicDegrees": [-75.0, 40.0, 100.0]},
       "billboard": {"image": "builtin:circle", "scale": 2.0, "color": {"rgba": [255, 0, 0, 128]},
                     "horizontalOrigin": "LEFT", "verticalOrigin": "TOP", "pixelOffset": {"cartesian2": [3, 4]}},
       "label": {"text": "Ship!", "font": "12pt Lucida Console", "fillColor": {"rgbaf": [0, 1, 0, 1]},
                 "outlineWidth": 3, "heightReference": "CLAMP_TO_GROUND"},
       "model": {"gltf": "ship.glb", "scale": 3},
       "properties": {"crew": {"number": 5}, "flag": "NL"}},
      {"id": "ship", "billboard": {"scale": 4.0}},
      {"id": "path", "name": "Path",
       "polyline": {"positions": {"cartographicDegrees": [0,0,0, 1,1,0, 2,0,0]}, "width": 6, "clampToGround": true,
                    "material": {"polylineGlow": {"color": {"rgba": [0, 0, 255, 255]}, "glowPower": 0.5}}}},
      {"id": "dashed", "polyline": {"positions": {"cartographicDegrees": [0,0,0, 1,1,0]},
                    "material": {"polylineDash": {"color": {"rgba": [255, 255, 0, 255]}, "dashLength": 20}}}},
      {"id": "area", "name": "Area",
       "polygon": {"positions": {"cartographicDegrees": [0,0,0, 4,0,0, 4,4,0, 0,4,0]},
                   "material": {"solidColor": {"color": {"rgba": [255, 255, 255, 100]}}},
                   "outline": true, "outlineColor": {"rgba": [0, 0, 0, 255]}}},
      {"id": "moving", "name": "Moving", "availability": "2020-01-01T00:00:00Z/2020-01-02T00:00:00Z",
       "position": {"epoch": "2020-01-01T00:00:00Z", "interpolationAlgorithm": "LAGRANGE", "interpolationDegree": 2,
                    "cartographicDegrees": [0, 10.0, 20.0, 0.0,  60, 11.0, 21.0, 50.0,  120, 12.0, 22.0, 0.0]}},
      {"id": "ecef", "name": "Ecef", "position": {"cartesian": [6378137.0, 0.0, 0.0]},
       "billboard": {"image": "builtin:square"}}
    ])";
    const VectorLoadResult r = loadCzml(text, {});
    check(r.ok(), "czml: parses without errors");
    check(r.entities.size() == 6, "czml: 6 entities (document packet skipped, ship merged), got " + std::to_string(r.entities.size()));

    const Entity* ship = find(r, "Ship");
    check(ship != nullptr, "czml: ship found");
    if (ship) {
        check(ship->id == "ship" && ship->description == "a ship", "czml: id and description");
        check(near(ship->position.value.lonDeg, -75.0) && near(ship->position.value.heightMeters, 100.0), "czml: static position");
        check(!ship->position.isSampled(), "czml: static position has no samples");
        check(ship->billboard && near(ship->billboard->scale, 4.0), "czml: later packet updates the same entity");
        check(ship->billboard && ship->billboard->image == "builtin:circle", "czml: merged packet keeps earlier fields");
        check(ship->billboard && nearColor(ship->billboard->color, 1, 0, 0, 128.0f / 255.0f), "czml: rgba colour");
        check(ship->billboard && ship->billboard->horizontal == HorizontalAnchor::Left &&
                  ship->billboard->vertical == VerticalAnchor::Top,
              "czml: billboard origins");
        check(ship->billboard && near(ship->billboard->pixelOffset.x, 3) && near(ship->billboard->pixelOffset.y, 4), "czml: pixelOffset");
        check(ship->label && ship->label->text == "Ship!" && nearColor(ship->label->color, 0, 1, 0, 1), "czml: label");
        check(ship->label && near(ship->label->fontSizePixels, 16.0, 1e-3), "czml: 12pt font -> 16px");
        check(ship->label && ship->label->heightMode == HeightMode::ClampToGround, "czml: heightReference");
        check(ship->model && ship->model->uri == "ship.glb" && near(ship->model->scale, 3.0), "czml: model");
        check(property(*ship, "crew") == "5" && property(*ship, "flag") == "NL", "czml: properties");
    }
    const Entity* path = find(r, "Path");
    check(path && path->polyline && path->polyline->positions.size() == 3, "czml: polyline positions");
    if (path && path->polyline) {
        check(path->polyline->style == LineStyle::Glow && path->polyline->glowPower > 0.0f, "czml: polylineGlow material");
        check(path->polyline->heightMode == HeightMode::ClampToGround && near(path->polyline->widthPixels, 6.0), "czml: width + clampToGround");
        check(nearColor(path->polyline->color, 0, 0, 1, 1), "czml: material colour");
    }
    for (const Entity& e : r.entities) {
        if (e.id == "dashed") {
            check(e.polyline && e.polyline->style == LineStyle::Dashed && near(e.polyline->dashLengthPixels, 20.0), "czml: polylineDash");
        }
    }
    const Entity* area = find(r, "Area");
    check(area && area->polygon && area->polygon->rings[0].size() == 4 && area->polygon->outline, "czml: polygon");
    check(area && area->polygon && nearColor(area->polygon->fillColor, 1, 1, 1, 100.0f / 255.0f), "czml: polygon material");

    const Entity* moving = find(r, "Moving");
    check(moving && moving->position.isSampled() && moving->position.samples.size() == 3, "czml: sampled position keeps its samples");
    if (moving && moving->position.isSampled()) {
        check(near(moving->position.samples[1].seconds, 60.0) && near(moving->position.samples[1].value.lonDeg, 11.0) &&
                  near(moving->position.samples[1].value.heightMeters, 50.0),
              "czml: sample time and value");
        check(moving->position.epoch == "2020-01-01T00:00:00Z" && moving->position.interpolationAlgorithm == "LAGRANGE" &&
                  moving->position.interpolationDegree == 2,
              "czml: epoch and interpolation kept for a clock");
        check(near(moving->position.value.lonDeg, 10.0), "czml: entity starts at the first sample");
        check(moving->availability == "2020-01-01T00:00:00Z/2020-01-02T00:00:00Z", "czml: availability");
    }
    const Entity* ecef = find(r, "Ecef");
    check(ecef && near(ecef->position.value.lonDeg, 0.0, 1e-9) && near(ecef->position.value.latDeg, 0.0, 1e-9) &&
              near(ecef->position.value.heightMeters, 0.0, 1e-3),
          "czml: cartesian position -> geodetic");

    check(!loadCzml("{\"id\": 1}", {}).ok(), "czml: not an array is an error");
    check(!loadCzml("[{", {}).ok(), "czml: malformed JSON is an error");
}

// ---- Math ---------------------------------------------------------------------

double triangleAreaSum(const vectormath::Triangulation& t) {
    double sum = 0.0;
    for (size_t i = 0; i + 2 < t.indices.size(); i += 3) {
        const glm::dvec2& a = t.vertices[t.indices[i]];
        const glm::dvec2& b = t.vertices[t.indices[i + 1]];
        const glm::dvec2& c = t.vertices[t.indices[i + 2]];
        sum += 0.5 * ((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
    }
    return sum;
}

bool allCounterClockwise(const vectormath::Triangulation& t) {
    for (size_t i = 0; i + 2 < t.indices.size(); i += 3) {
        const glm::dvec2& a = t.vertices[t.indices[i]];
        const glm::dvec2& b = t.vertices[t.indices[i + 1]];
        const glm::dvec2& c = t.vertices[t.indices[i + 2]];
        if ((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x) <= 0.0) {
            return false;
        }
    }
    return true;
}

void testTriangulation() {
    using vectormath::triangulatePolygon;
    {
        const auto t = triangulatePolygon({{{0, 0}, {10, 0}, {10, 10}, {0, 10}}});
        check(t.indices.size() == 6 && near(triangleAreaSum(t), 100.0, 1e-9) && allCounterClockwise(t), "triangulate: square");
    }
    {
        // Clockwise input and a repeated closing vertex give the same result.
        const auto t = triangulatePolygon({{{0, 0}, {0, 10}, {10, 10}, {10, 0}, {0, 0}}});
        check(t.indices.size() == 6 && near(triangleAreaSum(t), 100.0, 1e-9) && allCounterClockwise(t), "triangulate: clockwise, closed ring");
    }
    {
        // L shape (concave): area 3.
        const auto t = triangulatePolygon({{{0, 0}, {2, 0}, {2, 1}, {1, 1}, {1, 2}, {0, 2}}});
        check(t.indices.size() == 12 && near(triangleAreaSum(t), 3.0, 1e-9) && allCounterClockwise(t), "triangulate: concave L");
    }
    {
        // Square with a square hole.
        const auto t = triangulatePolygon({{{0, 0}, {10, 0}, {10, 10}, {0, 10}}, {{3, 3}, {3, 6}, {6, 6}, {6, 3}}});
        check(near(triangleAreaSum(t), 91.0, 1e-9) && allCounterClockwise(t), "triangulate: hole area = outer - hole, got " + std::to_string(triangleAreaSum(t)));
        // 8 corners + 2 bridge duplicates = 10 vertices -> 8 triangles.
        check(t.indices.size() == 24, "triangulate: hole bridged into one polygon (8 triangles), got " + std::to_string(t.indices.size() / 3));
    }
    {
        // Two holes.
        const auto t = triangulatePolygon({{{0, 0}, {20, 0}, {20, 10}, {0, 10}},
                                           {{2, 2}, {2, 8}, {8, 8}, {8, 2}},
                                           {{12, 2}, {12, 8}, {18, 8}, {18, 2}}});
        check(near(triangleAreaSum(t), 200.0 - 36.0 - 36.0, 1e-9) && allCounterClockwise(t), "triangulate: two holes");
    }
    {
        // Crossing the antimeridian: lon 170 .. -170 is a 20 degree wide polygon.
        const auto t = triangulatePolygon({{{170, 0}, {-170, 0}, {-170, 10}, {170, 10}}});
        check(near(triangleAreaSum(t), 200.0, 1e-9) && allCounterClockwise(t), "triangulate: antimeridian, area " + std::to_string(triangleAreaSum(t)));
    }
    {
        // A star-like concave polygon with many ears.
        std::vector<glm::dvec2> star;
        for (int i = 0; i < 20; ++i) {
            const double a = i * 3.14159265358979323846 / 10.0;
            const double r = (i % 2 == 0) ? 10.0 : 4.0;
            star.emplace_back(r * std::cos(a), r * std::sin(a));
        }
        const auto t = triangulatePolygon({star});
        double polygonArea = 0.0;
        for (size_t i = 0; i < star.size(); ++i) {
            const auto& a = star[i];
            const auto& b = star[(i + 1) % star.size()];
            polygonArea += 0.5 * (a.x * b.y - b.x * a.y);
        }
        check(t.indices.size() == 3 * 18 && near(triangleAreaSum(t), polygonArea, 1e-6), "triangulate: star polygon");
    }
    check(triangulatePolygon({}).indices.empty(), "triangulate: no rings");
    check(triangulatePolygon({{{0, 0}, {1, 1}}}).indices.empty(), "triangulate: fewer than 3 points");
    check(triangulatePolygon({{{0, 0}, {1, 1}, {2, 2}}}).indices.empty(), "triangulate: collinear points");

    // Subdivision: long edges are split without cracks and without changing the area.
    {
        auto t = triangulatePolygon({{{0, 0}, {1, 0}, {1, 1}, {0, 1}}});
        const double before = triangleAreaSum(t);
        vectormath::subdivideTriangles(t, 20000.0, 100000);
        check(t.vertices.size() > 4 && near(triangleAreaSum(t), before, 1e-9) && allCounterClockwise(t), "subdivide: area preserved");
        double longest = 0.0;
        for (size_t i = 0; i + 2 < t.indices.size(); i += 3) {
            for (int e = 0; e < 3; ++e) {
                const glm::dvec2 a = t.vertices[t.indices[i + static_cast<size_t>(e)]];
                const glm::dvec2 b = t.vertices[t.indices[i + static_cast<size_t>((e + 1) % 3)]];
                const double dx = (b.x - a.x) * std::cos((a.y + b.y) * 0.5 * 3.14159265358979 / 180.0);
                longest = std::max(longest, std::hypot(dx, b.y - a.y) * 111320.0);
            }
        }
        check(longest <= 20000.0 * 1.0001, "subdivide: no edge longer than the limit, longest " + std::to_string(longest));

        // Crack-free: every interior edge is shared by exactly two triangles, in opposite directions.
        std::map<std::pair<uint32_t, uint32_t>, int> directed;
        for (size_t i = 0; i + 2 < t.indices.size(); i += 3) {
            for (size_t e = 0; e < 3; ++e) {
                ++directed[{t.indices[i + e], t.indices[i + (e + 1) % 3]}];
            }
        }
        int boundary = 0;
        bool consistent = true;
        for (const auto& [edge, count] : directed) {
            consistent = consistent && count == 1;
            if (directed.count({edge.second, edge.first}) == 0) {
                ++boundary;
            }
        }
        // The boundary of the square: 1 degree = ~111 km, halved three times to get under 20 km.
        check(consistent, "subdivide: no duplicated directed edges (no T-junction overlap)");
        check(boundary == 4 * 8, "subdivide: only the outline is open (4 sides x 8 pieces), got " + std::to_string(boundary));

        auto small = triangulatePolygon({{{0, 0}, {1, 0}, {1, 1}, {0, 1}}});
        vectormath::subdivideTriangles(small, 20000.0, 30);
        check(small.vertices.size() <= 30, "subdivide: respects the vertex budget");
    }
}

void testEcefAndRte() {
    using namespace vectormath;
    const LonLatHeight places[] = {{0, 0, 0}, {-122.4194, 37.7749, 15.0}, {139.69, 35.68, 1234.5}, {10, -80, -50}, {180, 0, 1e6}};
    for (const LonLatHeight& p : places) {
        const LonLatHeight back = fromEcef(toEcef(p));
        const bool lonOk = near(std::fmod(std::abs(back.lonDeg - p.lonDeg), 360.0), 0.0, 1e-8);
        check(lonOk && near(back.latDeg, p.latDeg, 1e-8) && near(back.heightMeters, p.heightMeters, 1e-5), "ecef: round trip");
    }
    check(near(glm::length(toEcef({0, 0, 0})), 6378137.0, 1e-6), "ecef: equator radius");
    check(near(glm::length(toEcef({0, 90, 0})), 6356752.314245, 1e-3), "ecef: polar radius");
    const glm::dvec3 up = surfaceNormal(0, 0);
    check(near(up.x, 1.0) && near(up.y, 0.0) && near(up.z, 0.0), "ecef: surface normal at (0, 0)");

    // RTE: a point 0.123 m beside the eye, far from the Earth's centre. Narrowing the
    // absolute coordinates to float first loses decimetres; the subtraction in double does not.
    const glm::dvec3 eye = toEcef({-122.4194, 37.7749, 20.0});
    const glm::dvec3 offset(0.123, -0.456, 0.789);
    const glm::dvec3 point = eye + offset;
    const glm::vec3 rte    = toRte(point, eye);
    check(near(rte.x, offset.x, 1e-6) && near(rte.y, offset.y, 1e-6) && near(rte.z, offset.z, 1e-6), "rte: millimetre accuracy next to the eye");
    const glm::vec3 naive = glm::vec3(point) - glm::vec3(eye);
    const double naiveError = glm::length(glm::dvec3(naive) - offset);
    check(naiveError > 0.05, "rte: (sanity) float-then-subtract is visibly worse, error " + std::to_string(naiveError));
    // A kilometre away it is still sub-millimetre.
    const glm::dvec3 far = eye + glm::dvec3(1000.123456, 0, 0);
    check(near(toRte(far, eye).x, 1000.123456, 1e-4), "rte: 1 km away");

    // Densify.
    const std::vector<LonLatHeight> line = {{0, 0, 0}, {1, 0, 100}};
    const auto dense = densifyPath(line, 10000.0, 100000);
    bool spaced = dense.size() > 10;
    for (size_t i = 0; i + 1 < dense.size(); ++i) {
        spaced = spaced && glm::length(toEcef(dense[i + 1]) - toEcef(dense[i])) <= 10000.0 * 1.001;
    }
    check(spaced && near(dense.front().lonDeg, 0.0) && near(dense.back().lonDeg, 1.0) && near(dense.back().heightMeters, 100.0), "densify: spacing and end points");
    check(near(dense[dense.size() / 2].heightMeters, 100.0 * static_cast<double>(dense.size() / 2) / static_cast<double>(dense.size() - 1), 1e-6), "densify: heights interpolate");
    check(densifyPath(line, 1.0, 50).size() <= 52, "densify: point budget");
    const auto wrapped = densifyPath({{179.5, 0, 0}, {-179.5, 0, 0}}, 20000.0, 1000);
    bool wrapOk = true;
    for (const auto& p : wrapped) {
        wrapOk = wrapOk && std::abs(std::abs(p.lonDeg) - 180.0) <= 0.5001 + 1e-9 + (std::abs(p.lonDeg) > 180.0 ? 1.0 : 0.0);
    }
    check(wrapOk && wrapped.size() > 3, "densify: crosses the antimeridian the short way");
    const auto closedLoop = densifyPath({{0, 0, 0}, {1, 0, 0}, {1, 1, 0}}, 1e9, 100, true);
    check(closedLoop.size() == 3, "densify: closed loop keeps 3 points and adds no closing duplicate");
}

// ---- Entities ---------------------------------------------------------------------

Entity pointEntity(const std::string& id, double lon, double lat) {
    Entity e;
    e.id = id;
    e.name = id;
    e.position.value = {lon, lat, 0.0};
    e.billboard = BillboardGraphics{};
    return e;
}

void testEntityManager() {
    EntityManager m;
    check(m.size() == 0 && m.version() == 0, "manager: starts empty");
    const EntityId a = m.addEntity(pointEntity("a", 1, 1));
    const EntityId generated = m.addEntity(pointEntity("", 2, 2));
    check(a == "a" && !generated.empty() && generated != a, "manager: ids, generated when empty");
    check(m.size() == 2 && m.contains("a"), "manager: add");
    const uint64_t v1 = m.version();
    check(v1 > 0, "manager: version moves");

    check(m.updateEntity("a", [](Entity& e) { e.billboard->scale = 3.0f; e.id = "ignored"; }), "manager: update");
    check(m.getEntity("a") && near(m.getEntity("a")->billboard->scale, 3.0) && m.getEntity("a")->id == "a", "manager: update keeps the id");
    check(!m.updateEntity("zzz", [](Entity&) {}), "manager: update of a missing entity");
    check(m.version() > v1, "manager: update bumps the version");

    const auto before = m.snapshot();
    check(m.setEntityVisible("a", false), "manager: visibility");
    const auto after = m.snapshot();
    bool visibleFlag = true;
    uint64_t revBefore = 0, revAfter = 0;
    for (const auto& i : before) { if (i.id == "a") { revBefore = i.revision; } }
    for (const auto& i : after) { if (i.id == "a") { visibleFlag = i.visible; revAfter = i.revision; } }
    check(!visibleFlag && revAfter > revBefore, "manager: hidden entity and a new revision in the snapshot");
    check(before.size() == 2 && before[0].entity != nullptr, "manager: an old snapshot is unaffected by later changes");

    check(m.removeEntity("a") && !m.contains("a") && !m.removeEntity("a"), "manager: remove");

    // Vector sources / layers.
    VectorSource source;
    source.text = R"({"type":"FeatureCollection","features":[
        {"type":"Feature","properties":{"name":"one"},"geometry":{"type":"Point","coordinates":[1,2]}},
        {"type":"Feature","properties":{"name":"two"},"geometry":{"type":"LineString","coordinates":[[1,2],[3,4]]}}]})";
    source.format  = VectorFormat::GeoJson;
    source.layerId = "roads";
    const VectorSourceResult added = m.addVectorSource(source);
    check(added.ok() && added.entityCount == 2 && added.layerId == "roads", "manager: addVectorSource");
    check(m.size() == 3 && m.vectorSources().size() == 1, "manager: layer entities added");
    check(m.isVectorSourceVisible("roads") && m.setVectorSourceVisible("roads", false) && !m.isVectorSourceVisible("roads"), "manager: layer visibility");
    int hidden = 0;
    for (const auto& i : m.snapshot()) {
        hidden += (!i.visible) ? 1 : 0;
    }
    check(hidden == 2, "manager: layer visibility hides its entities, got " + std::to_string(hidden));
    check(!m.setVectorSourceVisible("nope", true), "manager: visibility of an unknown layer");
    check(m.updateVectorSource("roads", [](Entity& e) { e.show = true; if (e.polyline) { e.polyline->widthPixels = 9; } }) == 2, "manager: restyle a layer");

    const VectorSourceResult second = m.addVectorSource(source); // same layer id: replaces
    check(second.entityCount == 2 && m.size() == 3, "manager: adding a layer again replaces it");
    VectorSource other = source;
    other.layerId      = "more";
    m.addVectorSource(other);
    check(m.size() == 5 && m.vectorSources().size() == 2, "manager: two layers side by side (ids do not clash)");
    check(m.removeVectorSource("roads") == 2 && m.size() == 3, "manager: removeVectorSource");

    VectorSource missing;
    missing.path = "/definitely/not/here.geojson";
    const VectorSourceResult miss = m.addVectorSource(missing);
    check(!miss.ok() && miss.entityCount == 0, "manager: unreadable file reports an error");

    m.clearEntities();
    check(m.size() == 0 && m.vectorSources().empty(), "manager: clear");

    // Concurrent use.
    std::atomic<int> added2{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < 200; ++i) {
                const EntityId id = m.addEntity(pointEntity("", t, i % 80));
                added2.fetch_add(1);
                (void)m.snapshot();
                if (i % 3 == 0) {
                    m.removeEntity(id);
                    added2.fetch_sub(1);
                }
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    check(static_cast<int>(m.size()) == added2.load(), "manager: concurrent add / remove / snapshot");
}

// ---- Picking ---------------------------------------------------------------------

void testPicking() {
    GlobeCamera camera;
    camera.setTarget(10.0, 20.0, 0.0, 5000.0, 0.0, -90.0); // straight down onto (10, 20)
    constexpr uint32_t W = 1000, H = 800;
    const glm::dvec3 target = vectormath::toEcef({10.0, 20.0, 0.0});

    glm::dvec2 px;
    check(vectormath::projectToPixels(camera, target, W, H, px) && near(px.x, 500.0, 0.5) && near(px.y, 400.0, 0.5),
          "pick: the look-at point projects to the screen centre");
    check(!vectormath::projectToPixels(camera, camera.getPositionEcef() - camera.getForwardEcef() * 10.0, W, H, px), "pick: behind the camera");

    EntityPickShape point;
    point.id = "marker";
    point.kind = EntityPickShape::Kind::Point;
    point.points = {target};
    point.rect = glm::vec4(-10, 0, 10, 30); // 20 x 30 px, bottom centre at the anchor

    EntityPickShape line;
    line.id = "road";
    line.kind = EntityPickShape::Kind::Polyline;
    line.widthPixels = 4.0f;
    {
        // A line 200 px to the right of the centre, running up the screen.
        glm::dvec3 a = target + camera.getRightEcef() * 0.0;
        const double metersPerPixel = 2.0 * 5000.0 * std::tan(camera.getVerticalFovRad() * 0.5) / static_cast<double>(H);
        a += camera.getRightEcef() * (200.0 * metersPerPixel);
        line.points = {a - camera.getUpEcef() * 1000.0, a + camera.getUpEcef() * 1000.0};
    }

    EntityPickShape area;
    area.id = "area";
    area.kind = EntityPickShape::Kind::Triangles;
    {
        const glm::dvec3 r = camera.getRightEcef() * 300.0, u = camera.getUpEcef() * 300.0;
        const glm::dvec3 c = target + camera.getRightEcef() * 0.0 - camera.getUpEcef() * 0.0;
        area.points  = {c - r - u, c + r - u, c + r + u, c - r + u};
        area.indices = {0, 1, 2, 0, 2, 3};
    }

    EntityPickShape ball;
    ball.id = "model";
    ball.kind = EntityPickShape::Kind::Sphere;
    ball.points = {target + camera.getRightEcef() * 600.0};
    ball.radius = 50.0;

    const std::vector<EntityPickShape> shapes = {area, line, point, ball};

    // Centre: the marker (a point) beats the polygon under it. The marker rect spans y 370..400.
    auto hit = EntityPicker::pick(camera, 500, 385, W, H, shapes);
    check(hit && hit->id == "marker" && hit->kind == EntityPickShape::Kind::Point, "pick: point beats polygon");
    hit = EntityPicker::pick(camera, 500, 430, W, H, shapes);
    check(hit && hit->id == "area", "pick: below the marker rect only the polygon is hit");
    hit = EntityPicker::pick(camera, 700, 300, W, H, shapes);
    check(hit && hit->id == "road", "pick: line within tolerance");
    hit = EntityPicker::pick(camera, 760, 300, W, H, shapes);
    check(!hit || hit->id != "road", "pick: line missed far away");
    hit = EntityPicker::pick(camera, 500 - 400, 400, W, H, shapes);
    check(!hit, "pick: empty space");

    auto inactive = shapes;
    inactive[2].active = false;
    hit = EntityPicker::pick(camera, 500, 385, W, H, inactive);
    check(hit && hit->id == "area", "pick: inactive (hidden / decluttered) shapes are skipped");

    auto scaled = shapes;
    scaled[2].scale = 3.0f; // now 60 x 90 px
    hit = EntityPicker::pick(camera, 520, 330, W, H, scaled);
    check(hit && hit->id == "marker", "pick: point rectangle follows its scale");

    // The sphere: its centre is 600 m right of the target.
    const double pxPerMeter = static_cast<double>(H) / (2.0 * 5000.0 * std::tan(camera.getVerticalFovRad() * 0.5));
    hit = EntityPicker::pick(camera, 500 + 600.0 * pxPerMeter, 400, W, H, {ball});
    check(hit && hit->id == "model" && hit->kind == EntityPickShape::Kind::Sphere, "pick: model bounding sphere");

    hit = EntityPicker::pick(camera, 500, 430, W, H, {area});
    check(hit && hit->distanceMeters > 4000.0 && hit->distanceMeters < 5100.0, "pick: distance is camera to hit");
    check(EntityPicker::pick(camera, 500, 430, W, H, {}) == std::nullopt, "pick: no shapes");
}

} // namespace

int main() {
    testGeoJson();
    testKml();
    testCzml();
    testTriangulation();
    testEcefAndRte();
    testEntityManager();
    testPicking();
    if (failures == 0) {
        std::printf("vector-test: all checks passed\n");
        return 0;
    }
    std::fprintf(stderr, "vector-test: %d check(s) failed\n", failures);
    return 1;
}
