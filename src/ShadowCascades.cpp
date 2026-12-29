#include "ShadowCascades.h"

#include <algorithm>
#include <cmath>

namespace cesium_bgfx {

std::array<double, 4> cascadeSplits(double nearPlane, double farPlane, uint32_t count, double lambda) {
    std::array<double, 4> splits{farPlane, farPlane, farPlane, farPlane};
    count = std::clamp<uint32_t>(count, 1, 4);
    nearPlane = std::max(nearPlane, 1e-3);
    farPlane = std::max(farPlane, nearPlane * 1.001);
    lambda = std::clamp(lambda, 0.0, 1.0);
    for (uint32_t i = 0; i < count; ++i) {
        const double f = static_cast<double>(i + 1) / static_cast<double>(count);
        const double logarithmic = nearPlane * std::pow(farPlane / nearPlane, f);
        const double uniform = nearPlane + (farPlane - nearPlane) * f;
        splits[i] = lambda * logarithmic + (1.0 - lambda) * uniform;
    }
    splits[count - 1] = farPlane;
    for (uint32_t i = count; i < 4; ++i) {
        splits[i] = farPlane;
    }
    return splits;
}

CascadeSet fitCascades(const CascadeFitInput& in) {
    CascadeSet set;
    set.count = std::clamp<uint32_t>(in.cascadeCount, 1, 4);
    const uint32_t resolution = std::max<uint32_t>(in.resolution, 16);

    const double nearPlane = std::max(in.nearPlane, 0.1);
    const double farPlane = std::max(std::min(in.farPlane, in.settings.maxDistance), nearPlane * 1.01);
    const std::array<double, 4> splits = cascadeSplits(nearPlane, farPlane, set.count, in.settings.splitLambda);

    // The light's axes. U and V are arbitrary but fixed for a given Sun direction.
    const glm::dvec3 L = glm::normalize(in.toSun);
    const glm::dvec3 helper = std::abs(L.z) < 0.95 ? glm::dvec3(0.0, 0.0, 1.0) : glm::dvec3(1.0, 0.0, 0.0);
    const glm::dvec3 U = glm::normalize(glm::cross(helper, L));
    const glm::dvec3 V = glm::cross(L, U);

    const double tanY = std::tan(in.verticalFovRad * 0.5);
    const double tanX = tanY * in.aspect;
    const double eyeU = glm::dot(in.eyeEcef, U);
    const double eyeV = glm::dot(in.eyeEcef, V);

    double sliceNear = nearPlane;
    for (uint32_t i = 0; i < set.count; ++i) {
        const double a = sliceNear;
        const double b = std::max(splits[i], a * 1.0001);
        sliceNear = b;

        // Smallest sphere around the slice with its centre on the view axis.
        const double ta = tanX * tanX + tanY * tanY;
        double centre = (b * b - a * a + ta * (b * b - a * a)) / (2.0 * (b - a));
        centre = std::min(centre, b);
        const double dFar = std::sqrt((b - centre) * (b - centre) + ta * b * b);
        const double dNear = std::sqrt((centre - a) * (centre - a) + ta * a * a);
        double radius = std::max(dFar, dNear);
        // A stable radius: the same for every camera orientation, rounded up so it
        // does not change with tiny field-of-view changes.
        radius = std::ceil(radius * 16.0) / 16.0;

        const glm::dvec3 C = in.forward * centre; // relative to the eye

        // Snap the centre to the texel grid, in Earth-fixed coordinates.
        const double texel = 2.0 * radius / static_cast<double>(resolution);
        const double cu = std::floor((glm::dot(C, U) + eyeU) / texel) * texel;
        const double cv = std::floor((glm::dot(C, V) + eyeV) / texel) * texel;

        const double zHigh = radius + in.settings.casterExtension; // towards the Sun
        const double zLow = -radius;
        const double range = zHigh - zLow;
        const double cl = glm::dot(C, L);

        ShadowCascade& c = set.cascades[i];
        c.rowX = glm::vec4(glm::vec3(U / radius), static_cast<float>((eyeU - cu) / radius));
        c.rowY = glm::vec4(glm::vec3(V / radius), static_cast<float>((eyeV - cv) / radius));
        // depth = (zHigh - dot(P - C, L)) / range
        c.rowZ = glm::vec4(glm::vec3(-L / range), static_cast<float>((zHigh + cl) / range));
        c.splitFar = static_cast<float>(b);
        c.texelSize = static_cast<float>(texel);
        c.invDepthRange = static_cast<float>(1.0 / range);
        c.radius = radius;
    }
    return set;
}

} // namespace cesium_bgfx
