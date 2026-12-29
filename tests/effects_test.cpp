// Phase 7 maths without a GPU: cascaded shadow map fitting, the effects plan
// (quality preset, adaptive shedding), the adaptive controller's effect shedding,
// Fabric packing and the ocean wave phases.
#include "EffectsPlanner.h"
#include "OceanState.h"
#include "ShadowCascades.h"

#include <cesium_bgfx/AdaptiveQuality.h>
#include <cesium_bgfx/Fabric.h>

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

constexpr double kEarth = 6378137.0;

CascadeFitInput lookingNorthEast() {
    CascadeFitInput in;
    in.eyeEcef = glm::dvec3(kEarth + 800.0, 1200.0, 300.0);
    // Up is +x (away from the Earth); look along +y, tilted down.
    in.forward = glm::normalize(glm::dvec3(-0.3, 0.9, 0.2));
    in.up = glm::normalize(glm::dvec3(0.9, 0.3, 0.1));
    in.right = glm::normalize(glm::cross(in.forward, in.up));
    in.up = glm::cross(in.right, in.forward);
    in.verticalFovRad = 1.0;
    in.aspect = 16.0 / 9.0;
    in.nearPlane = 2.0;
    in.farPlane = 80000.0;
    in.toSun = glm::normalize(glm::dvec3(0.6, -0.4, 0.7));
    in.settings.maxDistance = 12000.0;
    in.cascadeCount = 4;
    in.resolution = 1024;
    return in;
}

void testSplits() {
    const auto splits = cascadeSplits(1.0, 1000.0, 4, 0.75);
    check(splits[0] > 1.0 && splits[0] < splits[1] && splits[1] < splits[2] && splits[2] < splits[3], "splits increase");
    check(std::abs(splits[3] - 1000.0) < 1e-9, "the last split is the far plane");
    const auto uniform = cascadeSplits(1.0, 101.0, 4, 0.0);
    check(std::abs(uniform[0] - 26.0) < 1e-9 && std::abs(uniform[1] - 51.0) < 1e-9, "lambda 0 splits evenly");
    const auto one = cascadeSplits(1.0, 50.0, 1, 0.5);
    check(std::abs(one[0] - 50.0) < 1e-9, "one cascade spans everything");
}

// Every point of the camera frustum inside a cascade's slice must be in the cascade's
// shadow map: x, y in [-1, 1] and depth in [0, 1].
void testCascadesCoverTheFrustum() {
    const CascadeFitInput in = lookingNorthEast();
    const CascadeSet set = fitCascades(in);
    check(set.count == 4, "four cascades");
    const double tanY = std::tan(in.verticalFovRad * 0.5);
    const double tanX = tanY * in.aspect;
    double sliceNear = in.nearPlane;
    for (uint32_t c = 0; c < set.count; ++c) {
        const ShadowCascade& cascade = set.cascades[c];
        const double sliceFar = cascade.splitFar;
        check(sliceFar > sliceNear, "cascade " + std::to_string(c) + " has a positive extent");
        bool inside = true;
        for (const double d : {sliceNear, sliceFar, 0.5 * (sliceNear + sliceFar)}) {
            for (const double sx : {-1.0, 0.0, 1.0}) {
                for (const double sy : {-1.0, 0.0, 1.0}) {
                    const glm::dvec3 p = in.forward * d + in.right * (sx * tanX * d) + in.up * (sy * tanY * d);
                    const double x = glm::dot(glm::dvec3(cascade.rowX), p) + cascade.rowX.w;
                    const double y = glm::dot(glm::dvec3(cascade.rowY), p) + cascade.rowY.w;
                    const double z = glm::dot(glm::dvec3(cascade.rowZ), p) + cascade.rowZ.w;
                    inside = inside && std::abs(x) <= 1.0005 && std::abs(y) <= 1.0005 && z >= -1e-4 && z <= 1.0001;
                }
            }
        }
        check(inside, "cascade " + std::to_string(c) + " contains its slice of the frustum");
        check(cascade.texelSize > 0.0f && cascade.invDepthRange > 0.0f, "cascade has a positive texel size and depth range");
        if (c > 0) {
            check(cascade.texelSize > set.cascades[c - 1].texelSize, "farther cascades are coarser");
        }
        sliceNear = sliceFar;
    }
    check(std::abs(set.cascades[3].splitFar - in.settings.maxDistance) < 1.0, "the last cascade ends at the maximum distance");
}

// The shadow map's texel grid is fixed to the Earth: moving the camera by less
// than a texel must not change where a world point falls within its texel.
void testTexelSnapping() {
    CascadeFitInput a = lookingNorthEast();
    CascadeFitInput b = a;
    b.eyeEcef += glm::dvec3(0.7, 1.9, -0.4);
    const CascadeSet sa = fitCascades(a);
    const CascadeSet sb = fitCascades(b);
    const glm::dvec3 world = a.eyeEcef + glm::dvec3(35.0, 120.0, 8.0);
    for (uint32_t c = 0; c < sa.count; ++c) {
        const auto texel = [&](const CascadeSet& s, const CascadeFitInput& in, int axis) {
            const glm::dvec3 p = world - in.eyeEcef;
            const glm::vec4 row = axis == 0 ? s.cascades[c].rowX : s.cascades[c].rowY;
            const double ndc = glm::dot(glm::dvec3(row), p) + row.w;
            return (ndc * 0.5 + 0.5) * 1024.0;
        };
        for (int axis = 0; axis < 2; ++axis) {
            const double ta = texel(sa, a, axis);
            const double tb = texel(sb, b, axis);
            // Same texel grid: the positions differ by a whole number of texels.
            const double diff = ta - tb;
            check(std::abs(diff - std::round(diff)) < 2e-3,
                  "cascade " + std::to_string(c) + " axis " + std::to_string(axis) + " is snapped to the texel grid");
        }
    }
}

void testPlanner() {
    GlobeViewerConfig config;
    config.shadows.enabled = true;
    config.shadows.cascadeCount = 4;
    config.shadows.resolution = 4096;
    config.postProcess.enabled = true;
    config.postProcess.ssao.enabled = true;
    config.atmosphere.physical = true;
    config.clouds.enabled = true;
    config.ocean.enabled = true;
    config.applyQualityPreset(QualityPreset::Ultra);
    EffectsContext ctx;
    EffectsPlan plan = planEffects(config, ctx);
    check(plan.shadows && plan.softShadows && plan.shadowCascades == 4 && plan.shadowResolution == 2048,
          "Ultra: soft shadows, 4 cascades, resolution capped at 2048");
    check(plan.postProcess && plan.fxaa && plan.bloom && plan.ssao && plan.depthPass, "Ultra: the full post chain");
    check(plan.physicalAtmosphere && plan.clouds && plan.ocean, "Ultra: atmosphere, clouds, ocean");

    config.applyQualityPreset(QualityPreset::Low);
    plan = planEffects(config, ctx);
    check(!plan.any(), "Low: nothing is drawn whatever the sections ask");

    config.applyQualityPreset(QualityPreset::Medium);
    plan = planEffects(config, ctx);
    check(plan.shadows && !plan.softShadows && plan.shadowCascades == 2 && plan.shadowResolution == 1024,
          "Medium: hard shadows, 2 cascades, 1024");
    check(plan.postProcess && plan.fxaa && plan.bloom && !plan.ssao, "Medium: FXAA and bloom, no SSAO");

    config.applyQualityPreset(QualityPreset::Ultra);
    ctx.adaptiveLevel = 1;
    plan = planEffects(config, ctx);
    check(plan.shadows && !plan.softShadows && !plan.ssao && plan.bloom, "shed level 1 drops SSAO and soft shadows");
    ctx.adaptiveLevel = 2;
    plan = planEffects(config, ctx);
    check(!plan.shadows && !plan.bloom && plan.postProcess && plan.fxaa, "shed level 2 drops shadows and bloom");
    ctx.adaptiveLevel = 3;
    plan = planEffects(config, ctx);
    check(!plan.postProcess && !plan.fxaa && !plan.ssao, "shed level 3 drops the post-processing chain");

    ctx.adaptiveLevel = 0;
    ctx.cameraAltitude = 1.0e7;
    check(!planEffects(config, ctx).shadows, "no shadows from orbit");
    ctx.cameraAltitude = 100.0;
    ctx.globeOnly = false;
    plan = planEffects(config, ctx);
    check(!plan.shadows && !plan.ocean && !plan.clouds && !plan.ssao && plan.postProcess,
          "on the flat map: post-processing only");
    ctx.globeOnly = true;
    ctx.postProcessSupported = false;
    check(!planEffects(config, ctx).postProcess, "no post-processing when the backend cannot do it");

    config = GlobeViewerConfig{};
    check(!planEffects(config, EffectsContext{}).any(), "the default config draws no effects");
}

double runFrames(AdaptiveQualityController& c, double frameSeconds, double seconds) {
    double sse = c.screenSpaceError();
    for (double t = 0.0; t < seconds; t += frameSeconds) {
        sse = c.update(frameSeconds);
    }
    return sse;
}

void testAdaptiveEffects() {
    AdaptiveQualitySettings settings;
    settings.enabled = true;
    settings.maxScreenSpaceError = 48.0;
    AdaptiveQualityController c(settings, 8.0, 60.0);
    check(c.effectsLevel() == 0, "starts with every effect");
    runFrames(c, 1.0 / 20.0, 1.0);
    check(c.effectsLevel() == 0 && c.screenSpaceError() > 8.0, "not active: slow frames coarsen the tiles, nothing is shed");

    AdaptiveQualityController d(settings, 8.0, 60.0);
    d.setEffectsAdaptive(true);
    runFrames(d, 1.0 / 20.0, 1.05);
    check(d.effectsLevel() == 1 && d.screenSpaceError() == 8.0, "slow: an effect is shed first, tiles stay sharp");
    runFrames(d, 1.0 / 20.0, 2.1);
    check(d.effectsLevel() == 3, "keeps shedding up to the maximum level");
    check(d.screenSpaceError() == 8.0, "tiles are untouched while effects can still be shed");
    runFrames(d, 1.0 / 20.0, 1.05);
    check(d.screenSpaceError() > 8.0, "then the screen-space error grows");

    // Back to a good frame rate: the effects return (after a probing delay).
    runFrames(d, 1.0 / 60.0, 200.0);
    check(d.screenSpaceError() == 8.0, "tiles sharpen again");
    check(d.effectsLevel() < 3, "effects come back when there is headroom");

    AdaptiveQualitySettings off = settings;
    off.adaptEffects = false;
    AdaptiveQualityController e(off, 8.0, 60.0);
    e.setEffectsAdaptive(true);
    runFrames(e, 1.0 / 20.0, 3.0);
    check(e.effectsLevel() == 0, "adaptEffects = false keeps the effects");

    d.setEffectsAdaptive(false);
    check(d.effectsLevel() == 0, "turning it off restores the effects");
}

void testFabric() {
    FabricMaterial m = FabricMaterial::checkerboard({1, 0, 0, 1}, {0, 0, 1, 1}, {4, 6});
    m.add(FabricLayer::makeGrid({1, 1, 1, 1}, {3, 5}, 0.1f, 0.25f));
    const FabricPacked p = m.pack();
    check(p.layerCount == 2, "two layers");
    check(p.data[0].x == static_cast<float>(FabricType::Checkerboard) && p.data[0].y == 4.0f && p.data[0].z == 6.0f,
          "checkerboard repeat is packed");
    check(p.data[1] == glm::vec4(1, 0, 0, 1) && p.data[2] == glm::vec4(0, 0, 1, 1), "checkerboard colours are packed");
    check(p.data[4].x == static_cast<float>(FabricType::Grid) && p.data[4].y == 3.0f && p.data[4].z == 5.0f &&
              std::abs(p.data[4].w - 0.1f) < 1e-6f && p.data[7].x == 0.25f,
          "grid line count, thickness and cell alpha are packed");

    FabricMaterial many;
    for (int i = 0; i < 9; ++i) {
        many.add(FabricLayer::makeColor({1, 1, 1, 1}));
    }
    check(many.layers.size() == FabricMaterial::kMaxLayers, "layers beyond the maximum are ignored");

    const FabricPacked img = FabricMaterial::image("a.png", {2, 2}).add(FabricLayer::makeColor({0, 0, 0, 0.5f})).pack();
    check(img.image == "a.png", "the image of an Image layer is reported");

    const FabricPacked dash = FabricMaterial::polylineDash({1, 1, 0, 1}, {0, 0, 0, 0}, 24.0f, 0x0f0f).pack();
    check(dash.data[0].x == static_cast<float>(FabricType::PolylineDash) && dash.data[0].y == 24.0f &&
              dash.data[0].z == static_cast<float>(0x0f0f),
          "dash length and pattern are packed");
    check(FabricMaterial::water() == FabricMaterial::water() && !(FabricMaterial::water() == FabricMaterial::grid({1, 1, 1, 1})),
          "materials compare by value");
    check(FabricMaterial{}.empty(), "a material starts empty");
}

void testOceanPhases() {
    const glm::dvec3 eye(kEarth + 50.0, 1000.0, 2000.0);
    const auto p0 = oceanWavePhases(eye, 10.0, 1.0f);
    // Waves are fixed to the Earth: a point one wavelength along wave 0's direction has the same phase.
    const glm::dvec3 dir0 = glm::normalize(glm::dvec3(0.82, 0.31, 0.48));
    const auto p1 = oceanWavePhases(eye + dir0 * 130.0, 10.0, 1.0f);
    double d = std::abs(p0[0] - p1[0]);
    d = std::min(d, 6.283185307 - d);
    check(d < 5e-3, "the wave pattern repeats every wavelength (phase differs by " + std::to_string(d) + ")");
    const auto later = oceanWavePhases(eye, 10.5, 1.0f);
    check(later[0] != p0[0] && later[5] != p0[5], "the waves travel with time");
    const auto still = oceanWavePhases(eye, 99.0, 0.0f);
    const auto still2 = oceanWavePhases(eye, 5.0, 0.0f);
    check(still == still2, "speed 0 freezes the sea");
    for (float v : p0) {
        check(v >= 0.0f && v < 6.2832f, "phases are reduced to 0..2pi");
    }
    // The foam noise offset is periodic: shifting the eye by exactly the period / frequency changes nothing.
    const glm::vec3 f0 = oceanFoamOffset(eye);
    const glm::vec3 f1 = oceanFoamOffset(eye + glm::dvec3(512.0 / 0.55, 0.0, 0.0));
    check(std::abs(f0.x - f1.x) < 1e-2f || std::abs(std::abs(f0.x - f1.x) - 512.0f) < 1e-2f, "the foam offset is periodic");
}

} // namespace

int main() {
    testSplits();
    testCascadesCoverTheFrustum();
    testTexelSnapping();
    testPlanner();
    testAdaptiveEffects();
    testFabric();
    testOceanPhases();
    if (failures == 0) {
        std::printf("effects-test: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
