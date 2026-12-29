#include "OceanState.h"

#include <glm/gtc/type_ptr.hpp>

#include <cmath>

namespace cesium_bgfx {

namespace {

constexpr double kTwoPi = 6.283185307179586;
constexpr double kFoamFrequency = 0.55;
constexpr double kFoamPeriod = 512.0;

// Must match oceanWaveNormal in shaders/ocean.sh.
struct Wave {
    glm::dvec3 direction;
    double wavelength;
};

const std::array<Wave, 6>& waves() {
    static const std::array<Wave, 6> kWaves = {{
        {glm::normalize(glm::dvec3(0.82, 0.31, 0.48)), 130.0},
        {glm::normalize(glm::dvec3(-0.35, 0.74, 0.57)), 61.0},
        {glm::normalize(glm::dvec3(0.21, -0.61, 0.76)), 27.0},
        {glm::normalize(glm::dvec3(-0.78, -0.25, 0.57)), 12.0},
        {glm::normalize(glm::dvec3(0.55, 0.12, -0.83)), 5.5},
        {glm::normalize(glm::dvec3(-0.12, 0.93, 0.35)), 2.6},
    }};
    return kWaves;
}

double positiveMod(double x, double m) {
    const double r = std::fmod(x, m);
    return r < 0.0 ? r + m : r;
}

} // namespace

std::array<float, 6> oceanWavePhases(const glm::dvec3& eyeEcef, double seconds, float speed) {
    std::array<float, 6> phases{};
    for (size_t i = 0; i < 6; ++i) {
        const Wave& w = waves()[i];
        const double k = kTwoPi / w.wavelength;
        const double omega = std::sqrt(9.81 * k); // deep-water dispersion
        phases[i] = static_cast<float>(positiveMod(k * glm::dot(w.direction, eyeEcef) - omega * seconds * speed, kTwoPi));
    }
    return phases;
}

glm::vec3 oceanFoamOffset(const glm::dvec3& eyeEcef) {
    return glm::vec3(static_cast<float>(positiveMod(eyeEcef.x * kFoamFrequency, kFoamPeriod)),
                     static_cast<float>(positiveMod(eyeEcef.y * kFoamFrequency, kFoamPeriod)),
                     static_cast<float>(positiveMod(eyeEcef.z * kFoamFrequency, kFoamPeriod)));
}

bool OceanState::init() {
    _uPhase0 = bgfx::createUniform("u_oceanPhase0", bgfx::UniformType::Vec4);
    _uPhase1 = bgfx::createUniform("u_oceanPhase1", bgfx::UniformType::Vec4);
    _uParams = bgfx::createUniform("u_oceanParams", bgfx::UniformType::Vec4);
    _uShallow = bgfx::createUniform("u_oceanShallow", bgfx::UniformType::Vec4);
    _uDeep = bgfx::createUniform("u_oceanDeep", bgfx::UniformType::Vec4);
    _uFoam = bgfx::createUniform("u_oceanFoam", bgfx::UniformType::Vec4);
    _uWater = bgfx::createUniform("u_waterParams", bgfx::UniformType::Vec4);
    _sMask = bgfx::createUniform("s_texWaterMask", bgfx::UniformType::Sampler);
    return bgfx::isValid(_uWater);
}

void OceanState::shutdown() {
    for (bgfx::UniformHandle* u : {&_uPhase0, &_uPhase1, &_uParams, &_uShallow, &_uDeep, &_uFoam, &_uWater, &_sMask}) {
        if (bgfx::isValid(*u)) {
            bgfx::destroy(*u);
            *u = BGFX_INVALID_HANDLE;
        }
    }
}

void OceanState::beginFrame(const OceanSettings& settings, bool enabled, const glm::dvec3& eyeEcef, double seconds) {
    _enabled = enabled;
    _settings = settings;
    if (!enabled) {
        return;
    }
    const auto p = oceanWavePhases(eyeEcef, seconds, settings.waveSpeed);
    _phase0 = glm::vec4(p[0], p[1], p[2], p[3]);
    _phase1 = glm::vec4(p[4], p[5], 0.0f, 0.0f);
    _foam = glm::vec4(oceanFoamOffset(eyeEcef), static_cast<float>(std::fmod(seconds * settings.waveSpeed, 1000.0)));
}

void OceanState::bind(const BgfxPrimitiveRenderResource& prim, bgfx::TextureHandle maskTexture,
                      bgfx::TextureHandle whiteFallback, bool globeSurface) const {
    // x: what the terrain says about the tile; y: procedural coastline; z: sea
    // level; w: ocean on (only for the globe's own tiles).
    const bool on = _enabled && globeSurface;
    const float mode = (on && _settings.useWaterMask) ? static_cast<float>(prim.waterMode) : 0.0f;
    const glm::vec4 water(mode, (on && _settings.proceduralCoastline) ? 1.0f : 0.0f,
                          static_cast<float>(_settings.seaLevel), on ? 1.0f : 0.0f);
    bgfx::setUniform(_uWater, glm::value_ptr(water));
    bgfx::setTexture(11, _sMask, (on && mode > 2.5f && bgfx::isValid(maskTexture)) ? maskTexture : whiteFallback);
    if (!on) {
        return;
    }
    const glm::vec4 params(_settings.waveAmplitude, _settings.foam, _settings.reflectionStrength,
                           _settings.specularStrength);
    const auto linear = [](float c) { return std::pow(std::max(c, 0.0f), 2.2f); };
    const glm::vec4 shallow(linear(_settings.shallowColor[0]), linear(_settings.shallowColor[1]),
                            linear(_settings.shallowColor[2]), 0.0f);
    const glm::vec4 deep(linear(_settings.deepColor[0]), linear(_settings.deepColor[1]), linear(_settings.deepColor[2]),
                         static_cast<float>(_settings.seaLevel));
    bgfx::setUniform(_uPhase0, glm::value_ptr(_phase0));
    bgfx::setUniform(_uPhase1, glm::value_ptr(_phase1));
    bgfx::setUniform(_uParams, glm::value_ptr(params));
    bgfx::setUniform(_uShallow, glm::value_ptr(shallow));
    bgfx::setUniform(_uDeep, glm::value_ptr(deep));
    bgfx::setUniform(_uFoam, glm::value_ptr(_foam));
}

} // namespace cesium_bgfx
