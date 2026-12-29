#pragma once

// The uniforms of the animated ocean (shaders/ocean.sh, fs_tile.sc): the wave
// phases, reduced in double precision so the sea stays put on the Earth as the
// camera moves, and the per-tile water mask. Private to the library.

#include <cesium_bgfx/BgfxPrepareRendererResources.h>
#include <cesium_bgfx/GlobeViewerConfig.h>

#include <bgfx/bgfx.h>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>

namespace cesium_bgfx {

// The phase offsets of the six waves for an eye position (ECEF) and a time:
// k * dot(direction, eye) - omega * t, modulo 2 pi. Exposed for tests.
std::array<float, 6> oceanWavePhases(const glm::dvec3& eyeEcef, double seconds, float speed);
// The offset of the foam noise: eye * frequency modulo the noise period.
glm::vec3 oceanFoamOffset(const glm::dvec3& eyeEcef);

class OceanState {
public:
    bool init();
    // Destroys the uniforms. Safe to call twice.
    void shutdown();

    void beginFrame(const OceanSettings& settings, bool enabled, const glm::dvec3& eyeEcef, double seconds);
    bool enabled() const noexcept { return _enabled; }
    // Per tile draw: the water uniforms and the mask texture (slot 11).
    void bind(const BgfxPrimitiveRenderResource& prim, bgfx::TextureHandle maskTexture,
              bgfx::TextureHandle whiteFallback, bool globeSurface) const;

private:
    bool _enabled = false;
    OceanSettings _settings{};
    glm::vec4 _phase0{0.0f}, _phase1{0.0f}, _foam{0.0f};
    bgfx::UniformHandle _uPhase0 = BGFX_INVALID_HANDLE, _uPhase1 = BGFX_INVALID_HANDLE,
                        _uParams = BGFX_INVALID_HANDLE, _uShallow = BGFX_INVALID_HANDLE, _uDeep = BGFX_INVALID_HANDLE,
                        _uFoam = BGFX_INVALID_HANDLE, _uWater = BGFX_INVALID_HANDLE, _sMask = BGFX_INVALID_HANDLE;
};

} // namespace cesium_bgfx
