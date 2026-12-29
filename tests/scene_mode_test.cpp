// Scene modes (3D / 2D / Columbus view), map projections and the morph between
// them: projection round trips, the morph factors, and how the camera and its
// mouse controls behave on the flat map. No window or GPU needed.
#include <cesium_bgfx/ControlSettings.h>
#include <cesium_bgfx/GlobeCamera.h>
#include <cesium_bgfx/GlobeViewerConfig.h>
#include <cesium_bgfx/InputController.h>
#include <cesium_bgfx/MapProjection.h>
#include <cesium_bgfx/SceneMorph.h>
#include <cesium_bgfx/SceneView.h>

#include <CesiumGeospatial/Ellipsoid.h>

#include <glm/geometric.hpp>

#include <cmath>
#include <cstdio>
#include <random>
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

constexpr double kPi      = 3.14159265358979323846;
constexpr double kDeg     = kPi / 180.0;
constexpr uint32_t kWidth = 1000;
constexpr uint32_t kHeight = 800;
constexpr double kFrame   = 1.0 / 60.0;
const double kA           = CesiumGeospatial::Ellipsoid::WGS84.getMaximumRadius();

bool near(double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; }
bool nearVec(const glm::dvec3& a, const glm::dvec3& b, double tolerance) { return glm::length(a - b) <= tolerance; }

const MapProjectionType kProjections[] = {MapProjectionType::Geographic, MapProjectionType::WebMercator};
const char* nameOf(MapProjectionType t) { return t == MapProjectionType::Geographic ? "Geographic" : "WebMercator"; }

// ---------------------------------------------------------------------------
// Projections
// ---------------------------------------------------------------------------
void projectionTests() {
    std::mt19937 rng(1234);
    for (const MapProjectionType type : kProjections) {
        const MapProjection projection(type);
        const std::string tag = std::string(" (") + nameOf(type) + ")";
        const double maxLat   = projection.maxLatitude();

        // (lon, lat, height) -> map -> (lon, lat, height), also with ECEF in between.
        std::uniform_real_distribution<double> lonDist(-kPi, kPi);
        std::uniform_real_distribution<double> latDist(-maxLat * 0.999, maxLat * 0.999);
        std::uniform_real_distribution<double> heightDist(-11000.0, 9000.0);
        double worstAngle = 0.0, worstHeight = 0.0, worstEcef = 0.0;
        for (int i = 0; i < 2000; ++i) {
            const CesiumGeospatial::Cartographic c(lonDist(rng), latDist(rng), heightDist(rng));
            const glm::dvec3 map = projection.project(c);
            const CesiumGeospatial::Cartographic back = projection.unproject(map);
            worstAngle  = std::max({worstAngle, std::abs(back.longitude - c.longitude), std::abs(back.latitude - c.latitude)});
            worstHeight = std::max(worstHeight, std::abs(back.height - c.height));
            check(near(map.z, c.height, 1e-9), "projection keeps the height as z" + tag);

            const glm::dvec3 ecef = CesiumGeospatial::Ellipsoid::WGS84.cartographicToCartesian(c);
            worstEcef = std::max(worstEcef, glm::length(projection.unprojectToEcef(projection.projectEcef(ecef)) - ecef));
        }
        check(worstAngle < 1e-12, "lon/lat round trip" + tag + " worst " + std::to_string(worstAngle));
        check(worstHeight < 1e-6, "height round trip" + tag);
        check(worstEcef < 1e-4, "ECEF round trip" + tag + " worst " + std::to_string(worstEcef));

        // Known values.
        const glm::dvec3 origin = projection.project(0.0, 0.0, 123.0);
        check(nearVec(origin, glm::dvec3(0.0, 0.0, 123.0), 1e-9), "(0, 0) is the map's origin" + tag);
        const glm::dvec3 east = projection.project(kPi, 0.0, 0.0);
        check(near(east.x, kPi * kA, 1e-6) && near(projection.worldWidth(), 2.0 * kPi * kA, 1e-6),
              "x = longitude * a; the world is 2 PI a wide" + tag);
        check(projection.project(10.0 * kDeg, 0.0, 0.0).x > 0.0 && projection.project(0.0, 10.0 * kDeg, 0.0).y > 0.0,
              "x grows east, y north" + tag);

        // Latitude beyond the projection's limit is clamped, not wrapped or NaN.
        const glm::dvec3 beyond = projection.project(0.0, 89.9 * kDeg, 0.0);
        const glm::dvec3 limit  = projection.project(0.0, maxLat, 0.0);
        check(std::isfinite(beyond.y) && (type == MapProjectionType::WebMercator ? near(beyond.y, limit.y, 1e-6) : beyond.y > 0.0),
              "latitude limit" + tag);
    }

    // Web Mercator's limit makes the map square: the textbook +-85.0511 degrees.
    const MapProjection mercator(MapProjectionType::WebMercator);
    check(near(mercator.maxLatitude() / kDeg, 85.0511287798, 1e-6), "Web Mercator maximum latitude");
    check(near(mercator.project(0.0, mercator.maxLatitude(), 0.0).y, kPi * kA, 1e-3), "Web Mercator map is square");
    check(near(mercator.scaleAtLatitude(60.0 * kDeg), 2.0, 1e-9), "Mercator scale at 60 degrees is 2");
    check(near(mercator.scaleAtLatitude(0.0), 1.0, 1e-12), "Mercator scale at the equator is 1");

    // Renderer axes: map (x, y, z) -> (z, x, y), and back.
    const glm::dvec3 m(3.0, 5.0, 7.0);
    check(nearVec(mapToRenderAxes(m), glm::dvec3(7.0, 3.0, 5.0), 0.0), "map -> render axes");
    check(nearVec(renderToMapAxes(mapToRenderAxes(m)), m, 0.0), "render axes round trip");
    // At (0, 0) the map axes in renderer order are the ECEF axes (up = X, east = Y, north = Z).
    const MapProjection geographic;
    const glm::dvec3 ecef = CesiumGeospatial::Ellipsoid::WGS84.cartographicToCartesian(
        CesiumGeospatial::Cartographic(1e-6, 1e-6, 100.0));
    const glm::dvec3 render = mapToRenderAxes(geographic.project(1e-6, 1e-6, 100.0));
    check(ecef.x > kA && render.x > 0.0 && ecef.y > 0.0 && render.y > 0.0 && ecef.z > 0.0 && render.z > 0.0,
          "map axes in renderer order point where ECEF's do at (0, 0)");

    // Relative-to-eye precision: a point a meter from the eye, far from the origin
    // of the map. The way the renderer does it (double offset, then float) is
    // exact to well under a millimeter; a float absolute coordinate is off by meters.
    for (const MapProjectionType type : kProjections) {
        const MapProjection projection(type);
        const glm::dvec3 eye = projection.project(170.0 * kDeg, 60.0 * kDeg, 1500.0);
        const glm::dvec3 target = eye + glm::dvec3(1.0, -0.5, 0.25);
        const float rte      = static_cast<float>(target.x - eye.x);
        const float absolute = static_cast<float>(target.x) - static_cast<float>(eye.x);
        check(near(rte, 1.0, 1e-6), std::string("RTE offset on the map is exact (") + nameOf(type) + ")");
        check(std::abs(absolute - 1.0) > 0.05, std::string("(a float absolute coordinate would jitter) (") + nameOf(type) + ")");
    }
}

// ---------------------------------------------------------------------------
// Morph
// ---------------------------------------------------------------------------
void morphTests() {
    // Settled modes.
    for (const SceneMode mode : {SceneMode::Scene3D, SceneMode::Scene2D, SceneMode::ColumbusView}) {
        const SceneMorph morph(mode);
        check(!morph.isMorphing() && morph.morphTime() == 1.0, "a new morph is settled");
        check(morph.globeBlend() == SceneMorph::globeBlendOf(mode) && morph.heightScale() == SceneMorph::heightScaleOf(mode),
              "settled factors");
    }
    check(SceneMorph::globeBlendOf(SceneMode::Scene3D) == 0.0 && SceneMorph::globeBlendOf(SceneMode::Scene2D) == 1.0 &&
              SceneMorph::globeBlendOf(SceneMode::ColumbusView) == 1.0,
          "the globe is 0, the maps 1");
    check(SceneMorph::heightScaleOf(SceneMode::Scene2D) == 0.0 && SceneMorph::heightScaleOf(SceneMode::ColumbusView) == 1.0 &&
              SceneMorph::heightScaleOf(SceneMode::Scene3D) == 1.0,
          "only 2D is flat");

    // One transition: monotonic, from 0 to 1, eased, and it lands exactly.
    {
        SceneMorph morph(SceneMode::Scene3D);
        morph.setMode(SceneMode::Scene2D, 2.0);
        check(morph.isMorphing() && morph.mode() == SceneMode::Scene2D && morph.fromMode() == SceneMode::Scene3D,
              "morphing from 3D to 2D");
        check(morph.morphTime() == 0.0 && morph.globeBlend() == 0.0 && morph.heightScale() == 1.0, "starts where it was");
        double lastBlend = 0.0, lastHeight = 1.0, lastTime = 0.0;
        bool monotonic = true;
        for (int i = 0; i < 200; ++i) {
            morph.update(0.01);
            monotonic = monotonic && morph.globeBlend() >= lastBlend && morph.heightScale() <= lastHeight &&
                        morph.morphTime() >= lastTime;
            lastBlend  = morph.globeBlend();
            lastHeight = morph.heightScale();
            lastTime   = morph.morphTime();
        }
        check(monotonic, "factors move monotonically");
        check(!morph.isMorphing() && morph.morphTime() == 1.0 && morph.globeBlend() == 1.0 && morph.heightScale() == 0.0,
              "lands exactly on 2D");
        check(morph.fromMode() == SceneMode::Scene2D, "settled: no transition source left");
    }
    // Easing: slow at both ends, half way at half time.
    {
        SceneMorph morph(SceneMode::Scene3D);
        morph.setMode(SceneMode::ColumbusView, 1.0);
        morph.update(0.5);
        check(near(morph.globeBlend(), 0.5, 1e-12), "half way at half the time");
        SceneMorph start(SceneMode::Scene3D);
        start.setMode(SceneMode::ColumbusView, 1.0);
        start.update(0.05);
        check(start.globeBlend() < 0.05, "eased in");
    }
    // 2D <-> Columbus changes only the height scale.
    {
        SceneMorph morph(SceneMode::Scene2D);
        morph.setMode(SceneMode::ColumbusView, 1.0);
        morph.update(0.5);
        check(morph.globeBlend() == 1.0 && near(morph.heightScale(), 0.5, 1e-12), "2D to Columbus keeps the map, raises the relief");
    }
    // Immediate switch, no-op switch, interruption without a jump.
    {
        SceneMorph morph(SceneMode::Scene3D);
        morph.setMode(SceneMode::Scene2D, 0.0);
        check(!morph.isMorphing() && morph.globeBlend() == 1.0 && morph.mode() == SceneMode::Scene2D, "zero duration switches at once");
        morph.setMode(SceneMode::Scene2D, 5.0);
        check(!morph.isMorphing(), "setting the current mode does nothing");
        morph.setMode(SceneMode::Scene3D, -1.0);
        check(!morph.isMorphing() && morph.globeBlend() == 0.0, "a negative duration switches at once");

        morph.setMode(SceneMode::Scene2D, 2.0);
        morph.update(0.7);
        const double blend = morph.globeBlend(), height = morph.heightScale();
        morph.setMode(SceneMode::Scene3D, 2.0); // turn around
        check(near(morph.globeBlend(), blend, 1e-12) && near(morph.heightScale(), height, 1e-12), "interrupting does not jump");
        morph.update(0.01);
        check(morph.globeBlend() < blend, "and heads back");
        morph.update(5.0);
        check(morph.globeBlend() == 0.0 && morph.heightScale() == 1.0 && morph.mode() == SceneMode::Scene3D, "arrives");
    }
    // Garbage time steps are ignored.
    {
        SceneMorph morph(SceneMode::Scene3D);
        morph.setMode(SceneMode::Scene2D, 1.0);
        morph.update(-1.0);
        morph.update(std::nan(""));
        morph.update(0.0);
        check(morph.morphTime() == 0.0, "negative, NaN and zero time steps do nothing");
    }
    // Fuzz: whatever happens, every factor stays in [0, 1].
    {
        std::mt19937 rng(99);
        std::uniform_int_distribution<int> modePick(0, 2), action(0, 3);
        std::uniform_real_distribution<double> duration(-1.0, 4.0), step(-0.2, 1.5);
        SceneMorph morph;
        bool bounded = true;
        for (int i = 0; i < 20000; ++i) {
            if (action(rng) == 0) {
                morph.setMode(static_cast<SceneMode>(modePick(rng)), duration(rng));
            } else {
                morph.update(step(rng));
            }
            for (const double v : {morph.morphTime(), morph.globeBlend(), morph.heightScale()}) {
                bounded = bounded && v >= 0.0 && v <= 1.0 && std::isfinite(v);
            }
        }
        check(bounded, "morphTime, globeBlend and heightScale stay in [0, 1]");
    }
}

// ---------------------------------------------------------------------------
// Camera on the flat map
// ---------------------------------------------------------------------------
struct Rig {
    GlobeCamera camera;
    InputController input{camera};
    ControlSettings controls;

    Rig(SceneMode mode, MapProjectionType projection, double headingDeg, double pitchDeg, double distance,
        double longitude, double latitude) {
        camera.setMapProjection(MapProjection(projection));
        camera.setSceneMode(mode, 0.0);
        camera.setTarget(longitude, latitude, 0.0, distance, headingDeg, pitchDeg);
        controls.inertiaSpin = 0.0;
        controls.inertiaZoom = 0.0;
        input.setSettings(controls);
        input.setViewport(kWidth, kHeight);
        input.onCursorPos(500.0, 400.0);
    }
    void drag(MouseButton button, double dx, double dy, uint8_t mods = Mod::None, int steps = 8) {
        input.onMouseButton(button, true, mods);
        for (int i = 0; i < steps; ++i) {
            cursorX += dx / steps;
            cursorY += dy / steps;
            input.onCursorPos(cursorX, cursorY);
            input.update(kFrame);
        }
        input.onMouseButton(button, false, mods);
    }
    double cursorX = 500.0;
    double cursorY = 400.0;
};

void cameraTests() {
    for (const MapProjectionType type : kProjections) {
        const std::string tag = std::string(" (") + nameOf(type) + ")";
        const MapProjection projection(type);

        // ---- 2D: straight down, the orbit distance is the zoom ------------------------
        {
            GlobeCamera camera;
            camera.setMapProjection(projection);
            camera.setSceneMode(SceneMode::Scene2D, 0.0);
            camera.setTarget(10.0, 40.0, 500.0, 2000000.0, 30.0, -45.0);
            const GlobeCamera::View view = camera.getView();
            check(view.pitchDeg == -90.0 && view.targetHeightMeters == 0.0, "2D: pitch locked to -90, height to 0" + tag);
            const GlobeCamera::MapPose pose = camera.getMapPose();
            const glm::dvec3 target = projection.project(10.0 * kDeg, 40.0 * kDeg, 0.0);
            check(nearVec(pose.position, target + glm::dvec3(0.0, 0.0, 2000000.0), 1e-3), "2D: the eye is straight above the target" + tag);
            check(nearVec(pose.forward, glm::dvec3(0.0, 0.0, -1.0), 1e-9), "2D: looking straight down" + tag);
            // Heading 30: the top of the screen points 30 degrees east of north.
            check(nearVec(pose.up, glm::dvec3(std::sin(30.0 * kDeg), std::cos(30.0 * kDeg), 0.0), 1e-9), "2D: heading turns the map" + tag);

            // The ray through the middle of the screen hits the target; the ones
            // off-centre hit a flat plane at the distances the field of view says.
            glm::dvec3 origin, direction;
            camera.screenToRayMap(kWidth * 0.5, kHeight * 0.5, kWidth, kHeight, origin, direction);
            check(nearVec(direction, glm::dvec3(0.0, 0.0, -1.0), 1e-9), "2D: centre ray is vertical" + tag);
            const auto top = camera.pickEllipsoid(kWidth * 0.5, 0.0, kWidth, kHeight, 123.0);
            check(top && near(top->z, 0.0, 1e-9), "2D: picks the plane at 0, whatever height is asked" + tag);
            const double halfHeight = 2000000.0 * std::tan(camera.getVerticalFovRad() * 0.5);
            check(top && near(glm::length(glm::dvec2(*top) - glm::dvec2(target)), halfHeight, 1e-3 * halfHeight),
                  "2D: the top edge of the screen is half the field of view away" + tag);

            // Pan, twist, zoom.
            Rig rig(SceneMode::Scene2D, type, 0.0, -45.0, 500000.0, 10.0, 40.0);
            const double startLon = rig.camera.getTargetLongitudeDeg();
            rig.drag(MouseButton::Left, -100.0, 0.0);
            check(rig.camera.getTargetLongitudeDeg() > startLon, "2D: dragging left pans the map east" + tag);
            check(near(rig.camera.getTargetLatitudeDeg(), 40.0, 1e-6), "2D: a horizontal drag keeps the latitude" + tag);
            check(rig.camera.getView().pitchDeg == -90.0, "2D: panning keeps looking down" + tag);

            Rig twist(SceneMode::Scene2D, type, 0.0, -45.0, 500000.0, 10.0, 40.0);
            twist.drag(MouseButton::Middle, 120.0, 60.0);
            check(std::abs(twist.camera.getView().headingDeg) > 1.0, "2D: the tilt gesture twists the map" + tag);
            check(twist.camera.getView().pitchDeg == -90.0, "2D: and cannot tilt it" + tag);

            Rig zoom(SceneMode::Scene2D, type, 0.0, -45.0, 500000.0, 10.0, 40.0);
            zoom.input.onScroll(3.0);
            zoom.input.update(kFrame);
            check(zoom.camera.getDistanceMeters() < 500000.0, "2D: scrolling zooms in" + tag);
            const double limit = 40000000.0;
            for (int i = 0; i < 200; ++i) {
                zoom.camera.zoom(std::nullopt, 1.5);
            }
            check(zoom.camera.getDistanceMeters() <= limit + 1e-6, "2D: zoom out is limited" + tag);
        }

        // ---- The grabbed point stays under the cursor ------------------------------------
        for (const SceneMode mode : {SceneMode::Scene2D, SceneMode::ColumbusView}) {
            const double pitch = mode == SceneMode::Scene2D ? -90.0 : -50.0;
            Rig rig(mode, type, 25.0, pitch, 30000.0, -122.4, 37.8);
            rig.cursorX = 640.0;
            rig.cursorY = 310.0;
            rig.input.onCursorPos(rig.cursorX, rig.cursorY);
            const auto grabbed = rig.camera.pickEllipsoid(rig.cursorX, rig.cursorY, kWidth, kHeight, 0.0);
            check(grabbed.has_value(), "grab point exists" + tag);
            rig.drag(MouseButton::Left, -170.0, 95.0, Mod::None, 14);
            const auto after = rig.camera.pickEllipsoid(rig.cursorX, rig.cursorY, kWidth, kHeight, 0.0);
            check(grabbed && after && glm::length(*grabbed - *after) < 1.0,
                  std::string("grabbed point stays under the cursor in ") + (mode == SceneMode::Scene2D ? "2D" : "Columbus view") + tag);
        }

        // ---- Columbus view: relief, tilt, orbit --------------------------------------------
        {
            Rig rig(SceneMode::ColumbusView, type, 0.0, -45.0, 20000.0, 10.0, 20.0);
            const GlobeCamera::MapPose pose = rig.camera.getMapPose();
            check(near(pose.forward.z, std::sin(-45.0 * kDeg), 1e-9) && near(pose.forward.y, std::cos(45.0 * kDeg), 1e-9),
                  "Columbus: looks north, down at 45 degrees" + tag);
            check(near(pose.position.z, 20000.0 * std::sin(45.0 * kDeg), 1e-6), "Columbus: eye height from the orbit" + tag);
            const CesiumGeospatial::Cartographic eye = rig.camera.getEyeCartographic();
            check(near(eye.height, pose.position.z, 1e-6) && eye.latitude < 20.0 * kDeg, "Columbus: the eye is south of the target" + tag);

            const double pitchBefore = rig.camera.getView().pitchDeg;
            rig.drag(MouseButton::Middle, 40.0, -50.0);
            check(rig.camera.getView().pitchDeg != pitchBefore, "Columbus: tilt drag changes the pitch" + tag);
            check(rig.camera.getView().pitchDeg <= -2.0 + 1e-6, "Columbus: tilting cannot lift the view above the horizon" + tag);
            check(std::abs(rig.camera.getView().headingDeg) > 0.5, "Columbus: and turns it" + tag);

            // Orbiting around a point keeps that point where it is.
            Rig orbit(SceneMode::ColumbusView, type, 0.0, -45.0, 20000.0, 10.0, 20.0);
            const auto pivot = orbit.camera.pickEllipsoid(600.0, 300.0, kWidth, kHeight, 0.0);
            orbit.camera.orbit(pivot, 0.4, 0.1);
            const glm::dvec3 pivotScreen = [&] {
                // Distance from the camera to the pivot is unchanged by an orbit.
                return orbit.camera.getMapPose().position - *pivot;
            }();
            Rig reference(SceneMode::ColumbusView, type, 0.0, -45.0, 20000.0, 10.0, 20.0);
            check(near(glm::length(pivotScreen), glm::length(reference.camera.getMapPose().position - *pivot), 1e-3),
                  "Columbus: orbit keeps the distance to the pivot" + tag);

            // Wrapping and limits: panning east over the antimeridian.
            Rig wrap(SceneMode::ColumbusView, type, 0.0, -60.0, 20000.0, 179.9, 10.0);
            wrap.camera.panGround(0.1 * kDeg * 2.0, 0.0);
            check(wrap.camera.getTargetLongitudeDeg() < 0.0 && wrap.camera.getTargetLongitudeDeg() > -180.0 - 1e-9,
                  "panning over the antimeridian wraps the longitude" + tag);
        }
        {
            // The poles: the map has none.
            Rig rig(SceneMode::ColumbusView, type, 0.0, -60.0, 10000.0, 0.0, 80.0);
            rig.camera.panGround(0.0, 1.0);
            check(rig.camera.getTargetLatitudeDeg() <= projection.maxLatitude() / kDeg + 1e-9,
                  "panning stops at the map's latitude limit" + tag);
        }

        // ---- Collision on the map -----------------------------------------------------------
        {
            Rig rig(SceneMode::ColumbusView, type, 0.0, -45.0, 2000.0, 10.0, 20.0);
            rig.camera.setLimits({5.0, 40000000.0, true, 2.0, 15000.0});
            rig.camera.setSurfaceHeightBelow(1500.0); // a hill taller than the eye is high
            rig.camera.update(kFrame);
            check(rig.camera.getMapPose().position.z >= 1502.0 - 1e-6, "Columbus: the camera is lifted above the ground" + tag);
            check(!rig.camera.isUnderground(), "Columbus: not underground after the lift" + tag);

            Rig free(SceneMode::ColumbusView, type, 0.0, -45.0, 2000.0, 10.0, 20.0);
            free.camera.setLimits({5.0, 40000000.0, false, 2.0, 15000.0});
            free.camera.setSurfaceHeightBelow(1500.0);
            const double before = free.camera.getMapPose().position.z;
            free.camera.update(kFrame);
            check(near(free.camera.getMapPose().position.z, before, 1e-9), "collision off: the camera stays where it is" + tag);
            check(free.camera.isUnderground(), "collision off: the camera is underground, and knows" + tag);
            free.camera.setSurfaceHeightBelow(std::nullopt);
            check(!free.camera.isUnderground(), "no known surface: not underground" + tag);

            Rig flat(SceneMode::Scene2D, type, 0.0, -90.0, 2000.0, 10.0, 20.0);
            flat.camera.setSurfaceHeightBelow(5000.0);
            flat.camera.update(kFrame);
            check(near(flat.camera.getDistanceMeters(), 2000.0, 1e-9), "2D: nothing to collide with" + tag);
        }
    }

    // ---- Changing the mode glides the camera into the pose the mode needs ---------------------
    {
        GlobeCamera camera;
        camera.setTarget(10.0, 20.0, 800.0, 30000.0, 40.0, -35.0);
        camera.setSceneMode(SceneMode::Scene2D, 1.0);
        check(camera.getSceneMode() == SceneMode::Scene2D, "the new mode applies at once");
        check(near(camera.getView().pitchDeg, -35.0, 1e-9), "the pose has not jumped");
        camera.update(0.5);
        const double halfway = camera.getView().pitchDeg;
        check(halfway < -35.0 && halfway > -90.0, "glides towards looking down");
        camera.update(0.6);
        check(camera.getView().pitchDeg == -90.0 && camera.getView().targetHeightMeters == 0.0, "arrives looking straight down");
        check(near(camera.getView().headingDeg, 40.0, 1e-9) && near(camera.getTargetLongitudeDeg(), 10.0, 1e-9),
              "heading and place are kept");
        camera.setSceneMode(SceneMode::ColumbusView, 1.0);
        camera.orbit(std::nullopt, 0.0, 0.5);
        check(camera.getView().pitchDeg > -90.0, "leaving 2D unlocks the pitch");
        camera.setSceneMode(SceneMode::Scene3D, 0.0);
        check(camera.getSceneMode() == SceneMode::Scene3D, "back to 3D");
    }
    {
        GlobeCamera camera;
        camera.setTarget(10.0, 20.0, 0.0, 30000.0, 0.0, -60.0);
        camera.setSceneMode(SceneMode::Scene2D, 0.0);
        check(camera.getView().pitchDeg == -90.0, "zero tween: snaps");
        camera.flyTo({20.0, 30.0, 4000.0, 100000.0, 10.0, -20.0}, 0.0);
        check(camera.getView().pitchDeg == -90.0 && camera.getView().targetHeightMeters == 0.0, "2D keeps its constraints through a fly-to");
    }

    // ---- Tile selection on a map ------------------------------------------------------------------
    {
        GlobeCamera globe;
        globe.setTarget(10.0, 60.0, 0.0, 10000.0, 0.0, -45.0);
        GlobeCamera map;
        map.setMapProjection(MapProjection(MapProjectionType::WebMercator));
        map.setSceneMode(SceneMode::ColumbusView, 0.0);
        map.setTarget(10.0, 60.0, 0.0, 10000.0, 0.0, -45.0);
        const auto globeState = globe.createCesiumViewState(1000, 800);
        const auto mapState   = map.createCesiumViewState(1000, 800);
        const glm::dvec3 target = CesiumGeospatial::Ellipsoid::WGS84.cartographicToCartesian(
            CesiumGeospatial::Cartographic(10.0 * kDeg, 60.0 * kDeg, 0.0));
        const double ratio = glm::length(mapState.getPosition() - target) / glm::length(globeState.getPosition() - target);
        check(near(ratio, 0.5, 1e-6), "Mercator at 60 degrees: tiles are chosen as if twice as close");
    }
}

void configTests() {
    GlobeViewerConfig a, b;
    check(a == b, "default configs are equal");
    check(a.scene.mode == SceneMode::Scene3D && a.scene.terrainExaggeration == 1.0 &&
              a.scene.terrainExaggerationRelativeHeight == 0.0 && !a.scene.globeTranslucency.blended() &&
              !a.scene.undergroundInspection,
          "scene defaults leave the viewer as it was");
    b.scene.mode = SceneMode::ColumbusView;
    check(!(a == b), "the scene mode is part of the configuration");
    b = a;
    b.scene.terrainExaggeration = 2.0;
    check(!(a == b), "so is the exaggeration");
    b = a;
    b.scene.globeTranslucency.undergroundColor = {0.0f, 0.0f, 0.0f, 0.5f};
    check(b.scene.globeTranslucency.blended() && !(a == b), "an underground colour makes the globe blended");

    SceneView scene;
    scene.exaggeration                = 3.0;
    scene.exaggerationRelativeHeight = 100.0;
    check(near(scene.exaggerate(100.0), 100.0, 1e-12) && near(scene.exaggerate(200.0), 400.0, 1e-12) &&
              near(scene.exaggerate(0.0), -200.0, 1e-12),
          "exaggeration scales about the reference height");
    scene.exaggeration = 1.0;
    check(near(scene.exaggerate(1234.5), 1234.5, 1e-12), "exaggeration 1 changes nothing");
    scene.globeBlend = 0.0;
    check(scene.showsGlobe() && !scene.showsMap() && !scene.mapDominates(), "SceneView: the globe");
    scene.globeBlend = 0.5;
    check(scene.showsGlobe() && scene.showsMap() && scene.mapDominates(), "SceneView: half way");
    scene.globeBlend = 1.0;
    check(!scene.showsGlobe() && scene.showsMap(), "SceneView: the map");
}

} // namespace

int main() {
    projectionTests();
    morphTests();
    cameraTests();
    configTests();
    if (failures == 0) {
        std::printf("scene mode tests passed\n");
    }
    return failures == 0 ? 0 : 1;
}
