#include "EffectsPlanner.h"

#include <algorithm>

namespace cesium_bgfx {

EffectsPlan planEffects(const GlobeViewerConfig& config, const EffectsContext& context) {
    const EffectsQuality& allow = config.quality.effects;
    const int level = std::clamp(context.adaptiveLevel, 0, 3);
    EffectsPlan plan;

    // Shadows: dropped at level 2, soft filtering at level 1.
    if (config.shadows.enabled && allow.shadows && context.globeOnly && level < 2 &&
        context.cameraAltitude <= config.shadows.maxCameraAltitude) {
        plan.shadows = true;
        plan.softShadows = config.shadows.softShadows && allow.softShadows && level < 1;
        plan.shadowCascades = std::clamp<uint32_t>(std::min(config.shadows.cascadeCount, allow.maxShadowCascades), 1, 4);
        plan.shadowResolution = std::clamp<uint32_t>(std::min(config.shadows.resolution, allow.maxShadowResolution), 128, 4096);
    }

    // Post-processing: everything but tone mapping drops with the level.
    plan.postProcess = config.postProcess.enabled && allow.postProcess && context.postProcessSupported && level < 3;
    if (plan.postProcess) {
        plan.fxaa = config.postProcess.fxaa && allow.fxaa;
        plan.bloom = config.postProcess.bloom.enabled && allow.bloom && level < 2;
        plan.ssao = config.postProcess.ssao.enabled && allow.ssao && level < 1 && context.globeOnly;
        plan.depthPass = plan.ssao || context.customStageNeedsDepth;
    }

    plan.physicalAtmosphere = config.atmosphere.physical && allow.physicalAtmosphere && context.globeOnly;
    plan.clouds = config.clouds.enabled && allow.clouds && context.globeOnly;
    plan.cloudShadows = plan.clouds && config.clouds.castShadows && level < 2;
    plan.ocean = config.ocean.enabled && allow.ocean && context.globeOnly;
    plan.nightLights = config.nightLights.enabled && context.globeOnly;
    return plan;
}

} // namespace cesium_bgfx
