#pragma once

// Decides which visual effects are drawn this frame: what the sections of the
// config ask for, what the quality preset allows, and what the adaptive
// controller has shed. Pure logic, no GPU. Private to the library.

#include <cesium_bgfx/GlobeViewerConfig.h>

#include <cstdint>

namespace cesium_bgfx {

struct EffectsPlan {
    bool shadows = false;
    bool softShadows = false;
    uint32_t shadowCascades = 0;
    uint32_t shadowResolution = 0;

    bool postProcess = false;
    bool fxaa = false;
    bool bloom = false;
    bool ssao = false;
    // Some custom stage needs the eye-depth buffer.
    bool depthPass = false;

    bool physicalAtmosphere = false;
    bool clouds = false;
    bool cloudShadows = false;
    bool ocean = false;
    bool nightLights = false;

    bool any() const noexcept { return shadows || postProcess || physicalAtmosphere || clouds || ocean || nightLights; }
    // The effects that cost frame time, which the adaptive controller sheds.
    bool anySheddable() const noexcept { return shadows || postProcess; }
};

struct EffectsContext {
    // 0..AdaptiveQualityController::kMaxEffectsLevel
    int adaptiveLevel = 0;
    double cameraAltitude = 0.0;
    // The 3D globe (not 2D / Columbus view / a morph): shadows, atmosphere, clouds and
    // the ocean are drawn on the globe only.
    bool globeOnly = true;
    // Whether the render backend could create what the effects need.
    bool postProcessSupported = true;
    bool customStageNeedsDepth = false;
};

EffectsPlan planEffects(const GlobeViewerConfig& config, const EffectsContext& context);

} // namespace cesium_bgfx
