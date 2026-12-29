// Clipping planes (union / intersection semantics, model matrix, relative-to-eye
// packing, edge band) and clipping polygons (containment, holes, antimeridian,
// mask rasterization), plus imagery layer URL helpers. No GPU.
#include <cesium_bgfx/Clipping.h>
#include <cesium_bgfx/ImageryLayers.h>
#include <cesium_bgfx/VectorMath.h>

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstdio>
#include <string>

using namespace cesium_bgfx;

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

bool near(double a, double b, double eps = 1e-9) { return std::fabs(a - b) < eps; }

glm::dvec3 ecef(double lon, double lat, double h = 0.0) { return vectormath::toEcef({lon, lat, h}); }

} // namespace

int main() {
    // --- plane basics -------------------------------------------------------------
    {
        const ClippingPlane p = ClippingPlane::fromPointNormal({0, 0, 5}, {0, 0, 2});
        check(near(glm::length(p.normal), 1.0), "normal is normalized");
        check(near(p.signedDistance({1, 2, 5}), 0.0), "point on the plane");
        check(near(p.signedDistance({0, 0, 8}), 3.0), "distance on the normal side is positive");
        check(near(p.signedDistance({0, 0, 1}), -4.0), "distance behind the plane is negative");
    }

    // --- collection semantics --------------------------------------------------------
    {
        // Two planes: keep x > 0 (normal +x) and keep y > 0 (normal +y).
        ClippingPlaneCollection c;
        c.planes = {ClippingPlane::fromPointNormal({0, 0, 0}, {1, 0, 0}), ClippingPlane::fromPointNormal({0, 0, 0}, {0, 1, 0})};
        check(c.active(), "collection with planes is active");

        // Default (intersection of clipped regions): clipped only if behind BOTH planes.
        check(!c.isClipped({1, 1, 0}), "kept in front of both");
        check(!c.isClipped({1, -1, 0}), "kept in front of one plane");
        check(!c.isClipped({-1, 1, 0}), "kept in front of the other plane");
        check(c.isClipped({-1, -1, 0}), "clipped behind both");

        // Union: clipped behind ANY plane.
        c.unionClippingRegions = true;
        check(!c.isClipped({1, 1, 0}), "union: kept in front of both");
        check(c.isClipped({1, -1, 0}), "union: clipped behind one");
        check(c.isClipped({-1, 1, 0}), "union: clipped behind the other");
        check(c.isClipped({-1, -1, 0}), "union: clipped behind both");

        c.enabled = false;
        check(!c.active() && !c.isClipped({-1, -1, 0}), "a disabled collection clips nothing");
        c.enabled = true;
        c.planes.clear();
        check(!c.active() && !c.isClipped({-1, -1, 0}), "an empty collection clips nothing");
    }

    // --- model matrix -----------------------------------------------------------------
    {
        // The plane z = 0 in a frame translated by (0, 0, 100) is z = 100 in the world.
        ClippingPlaneCollection c;
        c.planes = {ClippingPlane::fromPointNormal({0, 0, 0}, {0, 0, 1})};
        c.modelMatrix = glm::translate(glm::dmat4(1.0), glm::dvec3(0, 0, 100));
        const ClippingPlane w = c.worldPlane(0);
        check(near(w.signedDistance({5, 5, 100}), 0.0), "translated plane passes through the new point");
        check(c.isClipped({0, 0, 99}) && !c.isClipped({0, 0, 101}), "translated plane clips below z = 100");

        // Rotating the frame by 90 degrees about y turns +z into +x.
        c.modelMatrix = glm::rotate(glm::dmat4(1.0), glm::radians(90.0), glm::dvec3(0, 1, 0));
        const ClippingPlane r = c.worldPlane(0);
        check(near(r.normal.x, 1.0, 1e-12) && near(r.normal.z, 0.0, 1e-12), "rotated normal");

        // Non-uniform scale: the normal uses the inverse transpose, so it stays unit length and perpendicular.
        c.planes = {ClippingPlane::fromPointNormal({0, 0, 0}, glm::normalize(glm::dvec3(1, 1, 0)))};
        c.modelMatrix = glm::scale(glm::dmat4(1.0), glm::dvec3(2, 1, 1));
        const ClippingPlane s = c.worldPlane(0);
        check(near(glm::length(s.normal), 1.0), "scaled plane normal is unit length");
        check(near(s.signedDistance({0, 0, 0}), 0.0), "plane through the origin stays through it");
        // A direction in the plane (1, -1, 0) becomes (2, -1, 0): still perpendicular to the new normal.
        check(near(glm::dot(s.normal, glm::dvec3(2, -1, 0)), 0.0, 1e-12), "in-plane direction stays in the plane");
    }

    // --- relative-to-eye packing keeps precision far from the origin -----------------
    {
        const glm::dvec3 eye = ecef(-122.4194, 37.7749, 100.0);
        const glm::dvec3 up = vectormath::surfaceNormal(-122.4194, 37.7749);
        // A horizontal plane 3 metres above the eye, keeping what is above it.
        ClippingPlaneCollection c;
        c.planes = {ClippingPlane::fromPointNormal(eye + up * 3.0, up)};
        const auto rte = c.toRelativeToEye(eye);
        check(rte.size() == 1, "one plane packed");
        // dot(xyz, q) + w at q = 0 (the eye) must be -3 m.
        check(std::fabs(rte[0].w + 3.0f) < 1e-3f, "plane distance at the eye is exact in float after RTE rebasing");
        const glm::vec3 above = glm::vec3(up * 10.0);
        check(std::fabs(glm::dot(glm::vec3(rte[0]), above) + rte[0].w - 7.0f) < 1e-3f, "distance 10 m up is 7 m from the plane");

        // Many planes are capped to the shader's limit.
        ClippingPlaneCollection many;
        for (int i = 0; i < 20; ++i) {
            many.planes.push_back(ClippingPlane::fromPointNormal({0, 0, double(i)}, {0, 0, 1}));
        }
        check(many.toRelativeToEye({0, 0, 0}).size() == ClippingPlaneCollection::kMaxPlanes, "capped to kMaxPlanes");
    }

    // --- edge band ---------------------------------------------------------------------
    {
        ClippingPlaneCollection c;
        c.planes = {ClippingPlane::fromPointNormal({0, 0, 0}, {0, 0, 1})};
        c.edgeWidth = 2.0f;
        check(c.isOnEdge({0, 0, 1.0}), "inside the band");
        check(!c.isOnEdge({0, 0, 3.0}), "beyond the band");
        check(!c.isOnEdge({0, 0, -1.0}), "clipped side is not the band");
        c.edgeWidth = 0.0f;
        check(!c.isOnEdge({0, 0, 1.0}), "no band without a width");
    }

    // --- equality ------------------------------------------------------------------------
    {
        ClippingPlaneCollection a, b;
        a.planes = {ClippingPlane::fromPointNormal({0, 0, 1}, {0, 0, 1})};
        b.planes = a.planes;
        check(a == b, "equal collections");
        b.edgeWidth = 1.0f;
        check(!(a == b), "different edge width");
    }

    // --- polygons: containment ---------------------------------------------------------
    ClippingPolygon square;
    square.ring = {{10.0, 10.0}, {10.1, 10.0}, {10.1, 10.1}, {10.0, 10.1}};
    {
        check(square.contains(10.05, 10.05), "inside the square");
        check(!square.contains(10.2, 10.05), "outside the square (east)");
        check(!square.contains(10.05, 9.9), "outside the square (south)");

        ClippingPolygon donut = square;
        donut.holes = {{{10.04, 10.04}, {10.06, 10.04}, {10.06, 10.06}, {10.04, 10.06}}};
        check(donut.contains(10.02, 10.02), "in the ring part of the donut");
        check(!donut.contains(10.05, 10.05), "in the hole");

        // Winding does not matter.
        ClippingPolygon cw;
        cw.ring = {square.ring.rbegin(), square.ring.rend()};
        check(cw.contains(10.05, 10.05) && !cw.contains(11, 11), "clockwise ring");

        // Crossing the antimeridian.
        ClippingPolygon wrap;
        wrap.ring = {{179.9, 0.0}, {-179.9, 0.0}, {-179.9, 0.1}, {179.9, 0.1}};
        check(wrap.contains(179.95, 0.05) && wrap.contains(-179.95, 0.05), "polygon across the antimeridian");
        check(!wrap.contains(0.0, 0.05) && !wrap.contains(179.0, 0.05), "far from the antimeridian polygon");

        ClippingPolygon degenerate;
        degenerate.ring = {{0, 0}, {1, 1}};
        check(!degenerate.contains(0.5, 0.5), "two vertices enclose nothing");
    }

    // --- polygon collection -------------------------------------------------------------
    {
        ClippingPolygonCollection c;
        c.polygons = {square};
        check(c.active(), "collection is active");
        check(c.isClipped(10.05, 10.05) && !c.isClipped(11.0, 10.05), "the inside is clipped by default");
        check(c.isClipped(ecef(10.05, 10.05, 500.0)) && !c.isClipped(ecef(10.5, 10.05, 0.0)),
              "clipping is a column through the polygon, whatever the height");
        c.inverse = true;
        check(!c.isClipped(10.05, 10.05) && c.isClipped(11.0, 10.05), "inverse keeps only the inside");
        c.enabled = false;
        check(!c.isClipped(11.0, 10.05), "disabled clips nothing");

        ClippingPolygonCollection two;
        two.polygons = {square, ClippingPolygon{{{20, 20}, {20.1, 20}, {20.1, 20.1}, {20, 20.1}}, {}}};
        check(two.isClipped(10.05, 10.05) && two.isClipped(20.05, 20.05) && !two.isClipped(15, 15), "union of polygons");

        ClippingPolygonCollection same = two;
        check(same == two, "equal polygon collections");
        same.inverse = true;
        check(!(same == two), "inverse differs");
    }

    // --- mask rasterization ----------------------------------------------------------------
    {
        ClippingPolygonCollection c;
        c.polygons = {square};
        const ClippingMask mask = c.buildMask(256);
        check(mask.valid(), "mask is valid");
        check(mask.width <= 256 && mask.height <= 256, "mask respects the size limit");
        check(mask.sample(ecef(10.05, 10.05)) == 255, "inside the polygon is set");
        check(mask.sample(ecef(10.2, 10.05)) == 0, "outside the polygon is clear");
        check(mask.sample(ecef(10.05, 9.9)) == 0, "south of the polygon is clear");
        // The mask agrees with the exact test almost everywhere.
        int disagreements = 0, total = 0;
        for (double lon = 9.98; lon <= 10.12; lon += 0.004) {
            for (double lat = 9.98; lat <= 10.12; lat += 0.004) {
                ++total;
                const bool exact = square.contains(lon, lat);
                const bool masked = mask.sample(ecef(lon, lat)) != 0;
                disagreements += exact != masked;
            }
        }
        check(disagreements * 20 < total, "mask matches the geometry (disagreement: " + std::to_string(disagreements) + "/" + std::to_string(total) + ")");

        // A hole stays clear.
        ClippingPolygon donut = square;
        donut.holes = {{{10.04, 10.04}, {10.06, 10.04}, {10.06, 10.06}, {10.04, 10.06}}};
        ClippingPolygonCollection d;
        d.polygons = {donut};
        const ClippingMask dm = d.buildMask(256);
        check(dm.sample(ecef(10.05, 10.05)) == 0 && dm.sample(ecef(10.02, 10.02)) == 255, "holes are clear in the mask");

        // Coordinates: the centre of the polygon is near the middle of the rectangle.
        const glm::dvec2 centre = mask.maskCoordinate(ecef(10.05, 10.05));
        check(centre.x > 0.4 && centre.x < 0.6 && centre.y > 0.4 && centre.y < 0.6, "polygon centre maps to the middle of the mask");

        // East is +x, north is +y.
        check(mask.maskCoordinate(ecef(10.09, 10.05)).x > centre.x, "east increases x");
        check(mask.maskCoordinate(ecef(10.05, 10.09)).y > centre.y, "north increases y");

        ClippingPolygonCollection empty;
        check(!empty.buildMask().valid(), "no polygons, no mask");
        check(!empty.active() && !empty.isClipped(0.0, 0.0), "empty collection clips nothing");
    }

    // --- imagery layer helpers ------------------------------------------------------------------
    {
        ImageryProviderSettings osm;
        osm.type = ImageryProviderType::OpenStreetMap;
        check(imageryUrlTemplate(osm) == "https://tile.openstreetmap.org/{z}/{x}/{y}.png", "OpenStreetMap default template");
        osm.url = "https://tiles.example.com/{z}/{x}/{y}.png";
        check(imageryUrlTemplate(osm) == osm.url, "OpenStreetMap with a custom server");

        ImageryProviderSettings arc;
        arc.type = ImageryProviderType::ArcGisMapServer;
        arc.url = "https://services.arcgisonline.com/arcgis/rest/services/World_Imagery/MapServer/";
        check(imageryUrlTemplate(arc) ==
                  "https://services.arcgisonline.com/arcgis/rest/services/World_Imagery/MapServer/tile/{z}/{y}/{x}",
              "ArcGIS MapServer tile endpoint");
        arc.url.clear();
        check(imageryUrlTemplate(arc).empty(), "ArcGIS without a url has no template");

        ImageryProviderSettings xyz;
        xyz.type = ImageryProviderType::UrlTemplate;
        xyz.url = "https://{s}.example.com/{z}/{x}/{y}.png";
        check(imageryUrlTemplate(xyz) == xyz.url, "XYZ template is used as is");

        ImageryProviderSettings wms;
        wms.type = ImageryProviderType::WebMapService;
        check(imageryUrlTemplate(wms).empty(), "WMS is not a template provider");
        wms.url = "https://example.com/wms";
        wms.layers = "roads,labels";
        const std::string url = wmsGetMapUrl(wms, 1, 0, 0);
        check(url.find("https://example.com/wms?service=WMS") == 0, "WMS url starts with the endpoint");
        check(url.find("layers=roads,labels") != std::string::npos, "WMS layers");
        check(url.find("crs=EPSG:3857") != std::string::npos, "WMS 1.3 uses crs");
        check(url.find("bbox=-20037508.342789,0.000000,0.000000,20037508.342789") != std::string::npos, "WMS bbox of tile 1/0/0");
        wms.version = "1.1.1";
        check(wmsGetMapUrl(wms, 0, 0, 0).find("srs=EPSG:3857") != std::string::npos, "WMS 1.1.1 uses srs");
        wms.url = "https://example.com/wms?map=a.map";
        check(wmsGetMapUrl(wms, 0, 0, 0).find("a.map&service=WMS") != std::string::npos, "WMS endpoint that already has a query");

        ImagerySettings settings;
        ImagerySettings other;
        check(settings == other, "default imagery settings compare equal");
        settings.layers.push_back({"roads", wms, {}});
        check(!(settings == other), "adding a layer changes the settings");
        ImageryLayerAppearance a;
        check(a.show && a.alpha == 1.0f && a.brightness == 1.0f && a.contrast == 1.0f && a.hue == 0.0f &&
                  a.saturation == 1.0f && a.gamma == 1.0f && a.splitDirection == ImagerySplitDirection::None,
              "neutral appearance by default");
    }

    if (failures == 0) {
        std::printf("clipping-test: all checks passed\n");
        return 0;
    }
    std::fprintf(stderr, "clipping-test: %d failure(s)\n", failures);
    return 1;
}
