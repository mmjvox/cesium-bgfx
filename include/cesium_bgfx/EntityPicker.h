#pragma once

#include <cesium_bgfx/Entity.h>
#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/GlobeCamera.h>

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <optional>
#include <vector>

namespace cesium_bgfx {

// What the picker tests: a simplified, CPU-side copy of what an entity draws.
// The renderer produces these (in ECEF, double precision) as it builds
// geometry, which keeps picking independent of the GPU and testable.
struct CESIUM_BGFX_API EntityPickShape {
    enum class Kind {
        Point,     // billboard / label: a screen-space rectangle at an anchor
        Polyline,  // a line of the given pixel width
        Triangles, // filled polygon surface
        Sphere,    // model: a bounding sphere
    };

    EntityId id;
    Kind kind = Kind::Triangles;
    bool active = true; // false: currently not drawn (hidden, decluttered, ...)

    std::vector<glm::dvec3> points; // ECEF. Point: the anchor; Polyline: vertices; Sphere: the centre
    std::vector<uint32_t> indices;  // Triangles: 3 per triangle into `points`
    glm::vec4 rect{0.0f};           // Point: left, bottom, right, top in pixels from the anchor (y up), at scale 1
    float scale = 1.0f;             // Point: current size multiplier
    float widthPixels = 2.0f;       // Polyline
    double radius = 0.0;            // Sphere (metres)
};

struct CESIUM_BGFX_API EntityPickHit {
    EntityId id;
    EntityPickShape::Kind kind = EntityPickShape::Kind::Point;
    double distanceMeters = 0.0; // camera to the hit
    glm::dvec3 positionEcef{0.0};
};

class CESIUM_BGFX_API EntityPicker {
public:
    // The entity under the cursor. Points beat lines and models, which beat
    // filled polygons; within a kind the nearest wins. `tolerancePixels` widens
    // lines and points to make thin things easy to hit. Occlusion by terrain is
    // not tested here: compare `distanceMeters` with a tile pick.
    static std::optional<EntityPickHit> pick(
        const GlobeCamera& camera,
        double mouseX,
        double mouseY,
        uint32_t viewportWidth,
        uint32_t viewportHeight,
        const std::vector<EntityPickShape>& shapes,
        double tolerancePixels = 4.0);
};

} // namespace cesium_bgfx
