#pragma once

// Fitting of cascaded shadow maps to the camera frustum, in double precision
// relative to the eye. Pure maths, no GPU. Private to the library.

#include <cesium_bgfx/GlobeViewerConfig.h>

#include <glm/glm.hpp>

#include <array>
#include <cstdint>

namespace cesium_bgfx {

struct CascadeFitInput {
    glm::dvec3 eyeEcef{0.0};
    glm::dvec3 forward{0.0, 0.0, -1.0}; // camera axes in ECEF
    glm::dvec3 right{1.0, 0.0, 0.0};
    glm::dvec3 up{0.0, 1.0, 0.0};
    double verticalFovRad = 1.0;
    double aspect = 1.0;
    double nearPlane = 1.0;
    double farPlane = 1.0e6;
    glm::dvec3 toSun{0.0, 0.0, 1.0}; // unit vector towards the Sun (ECEF)
    ShadowSettings settings{};
    uint32_t cascadeCount = 3;       // after the quality limits
    uint32_t resolution = 1024;
};

// One cascade. The light matrix has three rows applied to a point P relative to
// the eye: x_ndc = dot(rowX.xyz, P) + rowX.w (same for y), and depth in 0..1
// (0 = nearest the Sun) = dot(rowZ.xyz, P) + rowZ.w.
struct ShadowCascade {
    glm::vec4 rowX{0.0f};
    glm::vec4 rowY{0.0f};
    glm::vec4 rowZ{0.0f};
    float splitFar = 0.0f;       // far edge, metres along the view direction
    float texelSize = 1.0f;      // metres per shadow-map texel
    float invDepthRange = 1.0f;  // 1 / (depth range in metres)
    double radius = 1.0;         // bounding sphere radius (m)
};

struct CascadeSet {
    uint32_t count = 0;
    std::array<ShadowCascade, 4> cascades{};
};

// The split distances (far edge of each cascade) of the practical split scheme
// (Zhang et al.): a blend of uniform and logarithmic by `lambda`.
std::array<double, 4> cascadeSplits(double nearPlane, double farPlane, uint32_t count, double lambda);

// Fits `count` cascades: each is the bounding sphere of its slice of the frustum
// (so it does not change as the camera turns), its centre snapped to the texel grid
// in Earth-fixed coordinates (so the shadows do not shimmer as the camera moves).
CascadeSet fitCascades(const CascadeFitInput& input);

} // namespace cesium_bgfx
