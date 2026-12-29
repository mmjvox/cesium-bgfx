#pragma once

#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/MapProjection.h>

namespace cesium_bgfx {

// The time-dependent part of changing the scene mode: how far the scene has
// morphed between the 3D globe and the flat map, and how far the map's relief
// has been flattened (2D shows no height).
//
// Two numbers describe every frame, both in [0, 1]:
//
//   globeBlend()  0 = the 3D globe (ECEF), 1 = the flat map. Each vertex is
//                 placed at mix(ecefPosition, mapPosition, globeBlend()).
//   heightScale() 1 = heights as they are (3D, Columbus view), 0 = flat (2D).
//
//   Scene3D        globeBlend 0, heightScale 1
//   ColumbusView   globeBlend 1, heightScale 1
//   Scene2D        globeBlend 1, heightScale 0
//
// setMode() starts a transition from wherever the scene is now (also while
// another one is running, so there are no jumps); update() advances it.
// morphTime() is the progress of the running transition in [0, 1], eased.
class CESIUM_BGFX_API SceneMorph {
public:
    explicit SceneMorph(SceneMode mode = SceneMode::Scene3D) noexcept;

    // Starts morphing to `mode` over `durationSeconds`; 0 (or less) switches at
    // once. Setting the mode the scene is already in (or morphing to) is a no-op.
    void setMode(SceneMode mode, double durationSeconds) noexcept;
    // Advances the transition. Negative or NaN time steps are ignored.
    void update(double deltaSeconds) noexcept;

    // The mode being morphed to (the current mode once settled).
    SceneMode mode() const noexcept { return _mode; }
    // The mode the running transition started from (== mode() when settled).
    SceneMode fromMode() const noexcept { return _from; }
    bool isMorphing() const noexcept { return _elapsed < _duration; }
    // Eased progress of the running transition: 0 at its start, 1 when it has
    // finished (and always 1 while settled).
    double morphTime() const noexcept;

    double globeBlend() const noexcept;
    double heightScale() const noexcept;

    // The two numbers of a settled mode.
    static double globeBlendOf(SceneMode mode) noexcept;
    static double heightScaleOf(SceneMode mode) noexcept;

private:
    SceneMode _mode;
    SceneMode _from;
    double _fromBlend;
    double _fromHeight;
    double _duration = 0.0;
    double _elapsed = 0.0;
};

} // namespace cesium_bgfx
