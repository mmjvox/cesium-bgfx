#pragma once

#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/MapProjection.h>
#include <Cesium3DTilesSelection/ViewState.h>
#include <CesiumGeospatial/Ellipsoid.h>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <cstdint>
#include <optional>

namespace cesium_bgfx {

// Double-precision WGS84 globe camera that orbits a look-at point. Provides the
// motions behind the mouse controls (spin, zoom toward a point, tilt, look,
// fly-to) and produces Relative-to-Eye (RTE) view matrices and altitude-adaptive
// near/far planes. It does not read input itself: see InputController.
class CESIUM_BGFX_API GlobeCamera {
public:
    GlobeCamera();

    void setTarget(
        double longitudeDeg,
        double latitudeDeg,
        double targetHeightMeters,
        double distanceMeters,
        double headingDeg,
        double pitchDeg);

    // A camera pose (target point plus orbit around it).
    struct View {
        double longitudeDeg = 0.0;
        double latitudeDeg = 0.0;
        double targetHeightMeters = 0.0;
        double distanceMeters = 0.0;
        double headingDeg = 0.0;
        double pitchDeg = 0.0;
    };

    // Moves the camera without changing the pose ResetView returns to.
    void setView(const View& view);
    View getView() const noexcept;
    // The pose set by setTarget(): where ResetView flies back to.
    View homeView() const noexcept;

    // Limits and collision handling (set from ControlSettings).
    struct Limits {
        double minDistanceMeters = 5.0;
        double maxDistanceMeters = 40000000.0;
        bool collisionDetection = true;
        double collisionClearanceMeters = 2.0;
        double collisionCheckHeightMeters = 15000.0;
    };
    void setLimits(const Limits& limits);
    const Limits& getLimits() const noexcept { return _limits; }

    // --- Scene mode -----------------------------------------------------------
    // The camera's pose is always kept as a look-at point (longitude, latitude,
    // height), an orbit distance, a heading and a pitch, whatever the scene
    // mode. In the flat modes that same pose is read in map coordinates (see
    // getMapPose()) while the 3D (ECEF) pose stays available for choosing and
    // picking tiles. The mode changes how the motions below behave:
    //
    //   Scene3D        as before.
    //   ColumbusView   a flat map with 3D relief. Spinning slides the map (planar
    //                  pan), tilting and looking work as on the globe, and the
    //                  camera keeps above the ground at its map position.
    //   Scene2D        straight down on a flat map: panning, zooming (the orbit
    //                  distance is the zoom) and twisting (heading). Pitch and
    //                  target height are locked to -90 degrees and 0.
    //
    // World points used by pickEllipsoid(), zoom(), orbit() and grab() are in
    // the space of the current mode: ECEF in 3D, map coordinates (x east, y
    // north, z height) in the flat modes.
    void setMapProjection(const MapProjection& projection);
    const MapProjection& getMapProjection() const noexcept { return _projection; }
    // `tweenSeconds` > 0 turns the pose gradually into the one the mode needs
    // (2D: looking straight down at height 0) instead of jumping.
    void setSceneMode(SceneMode mode, double tweenSeconds = 0.0);
    SceneMode getSceneMode() const noexcept { return _mode; }

    // The pose in map coordinates (x east, y north, z height, meters).
    struct MapPose {
        glm::dvec3 position{0.0};
        glm::dvec3 forward{0.0, 0.0, -1.0};
        glm::dvec3 up{0.0, 1.0, 0.0};
    };
    // Valid in every mode (the pose the flat modes would show).
    MapPose getMapPose() const noexcept { return {_mapPos, _mapForward, _mapUp}; }
    // Height of the camera above the map plane, and near / far planes for the
    // flat modes (the 3D ones are getAltitudeMeters() / getNearPlane() / ...).
    double getMapAltitudeMeters() const noexcept { return _mapAltitude; }
    double getMapNearPlane() const noexcept { return _mapNear; }
    double getMapFarPlane() const noexcept { return _mapFar; }
    // The camera position as longitude / latitude / height (radians, meters) in
    // the current mode: in the flat modes where the map position unprojects to.
    CesiumGeospatial::Cartographic getEyeCartographic() const noexcept;
    // A copy whose pose getters (getPositionEcef(), getForwardEcef(), getUpEcef(),
    // screenToRay(), ...) answer in map coordinates: what the picking code that
    // works on world points needs to pick on the flat map.
    GlobeCamera mapSpaceView() const;
    // Ray through a pixel in map coordinates (see getMapPose()).
    void screenToRayMap(
        double mouseX,
        double mouseY,
        uint32_t viewportWidth,
        uint32_t viewportHeight,
        glm::dvec3& outOrigin,
        glm::dvec3& outDirection) const noexcept;

    // --- Surface knowledge, fed by the viewer from the loaded tiles ---------
    // Height (m above the ellipsoid) of the surface around the view centre.
    // Grabbing and zooming toward a pixel intersect the ray with the ellipsoid
    // raised by this much.
    void setGroundHeight(double heightMeters) noexcept { _groundHeight = heightMeters; }
    double getGroundHeight() const noexcept { return _groundHeight; }
    // Height of the surface straight below the camera, if known. The camera is
    // kept above it when collision detection is on.
    // Moves the camera (and its look-at point) by `deltaEcef`, keeping its
    // orientation. Used to push it back out of terrain it has moved into.
    void translate(const glm::dvec3& deltaEcef);
    void setSurfaceHeightBelow(std::optional<double> heightMeters) noexcept { _surfaceHeightBelow = heightMeters; }
    // The camera is below the surface it was told about (see above): only
    // possible with collision detection off.
    bool isUnderground() const noexcept {
        if (!_surfaceHeightBelow) {
            return false;
        }
        return (_mode == SceneMode::Scene3D ? _eyeHeight : _mapPos.z) < *_surfaceHeightBelow;
    }

    // Point where the ray through a pixel meets the ellipsoid raised by
    // `heightMeters` (ECEF), or, in the flat modes, the plane at that height
    // (map coordinates; in 2D always the plane at 0). Nothing if it misses.
    std::optional<glm::dvec3> pickEllipsoid(
        double mouseX,
        double mouseY,
        uint32_t viewportWidth,
        uint32_t viewportHeight,
        double heightMeters) const noexcept;

    // --- Motions (each applies at once) -------------------------------------
    // Turns the whole camera about the Earth's centre: spinning the globe.
    // (3D only; in the flat modes use grab() / applyGrabMotion().)
    void rotateAboutGlobe(const glm::dvec3& axis, double angleRad);
    // Drags the world so the point `grabbed` (from pickEllipsoid()) ends up
    // where `now` is. Returns the motion made: a rotation vector (axis x angle)
    // on the globe, a translation of the map in the flat modes. Feeding it
    // (scaled) to applyGrabMotion() repeats the move, for inertia.
    glm::dvec3 grab(const glm::dvec3& grabbed, const glm::dvec3& now);
    void applyGrabMotion(const glm::dvec3& motion);
    // Orbits around `pivot` (default: the look-at point). A positive heading
    // change turns the view clockwise seen from above; a positive pitch change
    // raises the view direction. Cannot tilt above the horizon.
    void orbit(const std::optional<glm::dvec3>& pivot, double deltaHeadingRad, double deltaPitchRad);
    // Turns the view in place. Same signs as orbit().
    void look(double deltaHeadingRad, double deltaPitchRad);
    // Moves toward (factor < 1) or away from (factor > 1) `toward`, or the
    // look-at point if empty, scaling the orbit distance by `factor`.
    void zoom(const std::optional<glm::dvec3>& toward, double factor);
    // Slides the look-at point along the ground, relative to the heading.
    // Arguments are angles (radians of arc on the globe).
    void panGround(double right, double forward);

    // --- Tracking a moving point ---------------------------------------------
    // While tracking, the look-at point follows `updateTracking`'s target and
    // the camera keeps its orbit (distance, heading, pitch) in the target's
    // local East-North-Up frame, so it travels with the target and turns with
    // the curvature of the Earth. Orbiting and zooming stay available but act
    // on the target itself; panning, spinning the globe and looking about are
    // disabled (looking about orbits instead).
    //
    // beginTracking() flies the camera over to the target in `flightSeconds`
    // (0: jump); keep calling updateTracking() every frame, before update().
    void beginTracking(const glm::dvec3& targetEcef, double flightSeconds);
    void updateTracking(const glm::dvec3& targetEcef);
    void endTracking() noexcept { _tracking = false; }
    bool isTracking() const noexcept { return _tracking; }

    // --- Animation ----------------------------------------------------------
    // Smoothly moves to `view`; 0 seconds jumps. Any new flyTo replaces it.
    void flyTo(const View& view, double durationSeconds);
    void cancelFlight() noexcept { _flight.reset(); }
    bool isFlying() const noexcept { return _flight.has_value(); }

    // Advances the flight and keeps the camera above the surface.
    void update(double deltaTimeSeconds);

    // Double-precision ECEF pose
    const glm::dvec3& getPositionEcef() const noexcept { return _positionEcef; }
    const glm::dvec3& getForwardEcef() const noexcept { return _forwardEcef; }
    const glm::dvec3& getUpEcef() const noexcept { return _upEcef; }
    glm::dvec3 getRightEcef() const noexcept;
    glm::dvec3 getLocalUpEcef() const noexcept;

    // Screen pixel (x, y) -> double-precision ECEF ray
    void screenToRay(
        double mouseX,
        double mouseY,
        uint32_t viewportWidth,
        uint32_t viewportHeight,
        glm::dvec3& outOriginEcef,
        glm::dvec3& outDirectionEcef) const noexcept;

    double getAltitudeMeters() const noexcept { return _altitudeMeters; }
    double getNearPlane() const noexcept { return _nearPlane; }
    double getFarPlane() const noexcept { return _farPlane; }
    double getVerticalFovRad() const noexcept { return _verticalFovRad; }

    double getTargetLongitudeDeg() const noexcept;
    double getTargetLatitudeDeg() const noexcept;
    double getDistanceMeters() const noexcept { return _distanceMeters; }

    // Pure rotation view matrix (eye at origin) for Relative-to-Eye rendering.
    glm::mat4 getViewMatrixRte() const noexcept;

    // Right-handed perspective projection matching bgfx's clip-space depth
    // convention. With `reversedZ` the near plane maps to depth 1 and the far
    // plane to depth 0 (see makePerspective).
    glm::mat4 getProjectionMatrix(
        uint32_t viewportWidth,
        uint32_t viewportHeight,
        bool homogeneousDepth,
        bool reversedZ = false) const noexcept;

    // Builds a right-handed perspective matrix (eye looks down -Z) in double
    // precision. `homogeneousDepth` selects the NDC depth range ([-1, 1] for
    // OpenGL without clip control, else [0, 1]). With `reversedZ` the near plane
    // maps to the far end of that range and the far plane to the near end, which
    // together with a float depth buffer, a clear to 0 and a GEQUAL depth test
    // spreads precision evenly over the whole view distance.
    static glm::dmat4 makePerspective(
        double verticalFovRad,
        double aspect,
        double nearPlane,
        double farPlane,
        bool homogeneousDepth,
        bool reversedZ) noexcept;

    // Build a Cesium ViewState in double precision for Tileset traversal.
    Cesium3DTilesSelection::ViewState createCesiumViewState(
        uint32_t viewportWidth,
        uint32_t viewportHeight) const;

private:
    void moveTarget(double right, double forward);
    glm::dvec3 targetEcef() const;
    // Sets the pose from a look-at point, a view direction and a distance.
    void setPose(const glm::dvec3& targetEcef, const glm::dvec3& forwardEcef, double distanceMeters);
    // The same in map coordinates.
    void setPoseMap(const glm::dvec3& targetMap, const glm::dvec3& forwardMap, double distanceMeters);
    void rotateViewMap(const glm::dvec3& pivot, double deltaHeadingRad, double deltaPitchRad, double pitchCeilingRad);
    void applyModeConstraints() noexcept;
    double minPitchRad() const noexcept;
    double maxLatitudeRad() const noexcept;
    void rotateView(const glm::dvec3& pivot, double deltaHeadingRad, double deltaPitchRad, double pitchCeilingRad);
    void applyCollision();
    void recomputePose();
    void updateNearFarPlanes();

    // Target on/near WGS84 ellipsoid (radians / meters)
    double _targetLonRad = 0.0;
    double _targetLatRad = 0.0;
    double _targetHeight = 0.0;

    // Orbit parameters in local ENU frame around target
    double _distanceMeters = 15000.0;
    double _headingRad = 0.0;    // 0 = looking North, +PI/2 = looking East
    double _pitchRad = -0.7854;  // Negative = looking downward (-45 deg)

    double _verticalFovRad = 1.0471975512; // 60 degrees

    // Cached ECEF camera basis (double precision)
    glm::dvec3 _positionEcef{0.0};
    glm::dvec3 _forwardEcef{0.0, 0.0, -1.0};
    glm::dvec3 _upEcef{0.0, 1.0, 0.0};

    double _altitudeMeters = 15000.0;
    double _eyeHeight = 15000.0; // above the ellipsoid, may be negative
    double _nearPlane = 1.0;
    double _farPlane = 1000000.0;

    // The same pose in map coordinates.
    SceneMode _mode = SceneMode::Scene3D;
    MapProjection _projection{};
    glm::dvec3 _mapPos{0.0};
    glm::dvec3 _mapForward{0.0, 0.0, -1.0};
    glm::dvec3 _mapUp{0.0, 1.0, 0.0};
    double _mapAltitude = 15000.0;
    double _mapNear = 1.0;
    double _mapFar = 1000000.0;

    // Initial state for ResetView
    double _initLonDeg = -122.4194;
    double _initLatDeg = 37.7749;
    double _initHeight = 0.0;
    double _initDist = 15000.0;
    double _initHeadingDeg = 0.0;
    double _initPitchDeg = -45.0;

    Limits _limits{};
    double _groundHeight = 0.0;
    std::optional<double> _surfaceHeightBelow;

    struct Flight {
        View from;
        View to;
        double duration = 1.0;
        double elapsed = 0.0;
        bool modeTween = false; // turning into the pose a scene mode needs
    };
    std::optional<Flight> _flight;
    bool _tracking = false;
};

} // namespace cesium_bgfx
