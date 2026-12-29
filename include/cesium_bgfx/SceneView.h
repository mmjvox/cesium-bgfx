#pragma once

#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/MapProjection.h>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <vector>

namespace cesium_bgfx {

// How one frame is put on screen: the 3D globe, the flat map, or a blend of the
// two, plus terrain exaggeration. Built by the viewer every frame and handed to
// everything that draws; the default is the plain 3D globe.
//
// Every vertex has a globe position (ECEF) and a map position (x east, y north,
// z height); both are taken relative to their own eye, `eyeEcef` and `eyeMap`,
// and mixed with `globeBlend`. Heights are scaled by `exaggeration` about
// `exaggerationRelativeHeight`, and on the map additionally by `heightScale`
// (0 flattens it, for 2D).
struct CESIUM_BGFX_API SceneView {
    SceneMode mode = SceneMode::Scene3D;
    MapProjection projection{};

    double globeBlend = 0.0;  // 0 = globe, 1 = flat map
    double heightScale = 1.0; // 1 = relief, 0 = flat
    double exaggeration = 1.0;
    double exaggerationRelativeHeight = 0.0;

    glm::dvec3 eyeEcef{0.0};
    glm::dvec3 eyeMap{0.0};
    // Near plane (m) of the projection in use (the globe's and the map's blended).
    double nearPlane = 1.0;

    // x offsets (meters) at which the map is drawn: the 2D map repeats every
    // world width, so one frame can show a few copies of it.
    std::vector<double> wrapOffsets{0.0};

    bool showsMap() const noexcept { return globeBlend > 0.0; }
    bool showsGlobe() const noexcept { return globeBlend < 1.0; }
    // Mostly the map: what to use where a single answer is needed (picking
    // geometry on screen, distances, hiding labels behind the horizon).
    bool mapDominates() const noexcept { return globeBlend >= 0.5; }

    // Height after exaggeration.
    double exaggerate(double height) const noexcept {
        return exaggerationRelativeHeight + (height - exaggerationRelativeHeight) * exaggeration;
    }
};

} // namespace cesium_bgfx
