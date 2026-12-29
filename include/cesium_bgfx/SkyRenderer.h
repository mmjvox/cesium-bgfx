#pragma once

#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/BgfxContext.h>
#include <cesium_bgfx/GlobeCamera.h>
#include <cesium_bgfx/GlobeViewerConfig.h>

#include <bgfx/bgfx.h>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <string>

namespace cesium_bgfx {

// What the atmosphere, the clouds and the night lights look like this frame.
struct CESIUM_BGFX_API AtmosphereFrame {
    bool physical = false;      // Rayleigh + Mie scattering instead of the simple gradient
    AtmosphereSettings atmosphere{};
    bool clouds = false;
    bool cloudShadows = false;
    CloudSettings cloudSettings{};
    double cloudWindSeconds = 0.0; // drives the drift of the clouds
    bool nightLights = false;
    NightLightsSettings nightLightSettings{};
};

class CESIUM_BGFX_API SkyRenderer {
public:
    // The view the clouds are drawn into (depth-tested against the scene).
    static constexpr bgfx::ViewId kCloudView = 6;

    SkyRenderer() = default;
    ~SkyRenderer();

    SkyRenderer(const SkyRenderer&) = delete;
    SkyRenderer& operator=(const SkyRenderer&) = delete;

    bool init(const BgfxContext& context);
    // Destroys programs, uniforms, buffers and textures. Safe to call twice.
    void shutdown();

    // Sets up the atmosphere / cloud / night-light state for this frame (and loads
    // the optional equirectangular images when their paths change).
    void setFrame(const AtmosphereFrame& frame, const GlobeCamera& camera, const glm::vec3& sunDirectionEcef);

    // Per draw of the tiles: the uniforms of the atmosphere, clouds and night
    // lights, and the two images they sample (slots 10 and 12).
    void bindEnvironment(bgfx::TextureHandle whiteFallback, bool globeSurface = true) const;

    // The night-lights texture: whether the image given in the settings is loaded.
    bool hasNightLightsTexture() const noexcept { return bgfx::isValid(_nightLightsTexture); }
    bool hasCloudTexture() const noexcept { return bgfx::isValid(_cloudTexture); }

    void render(
        bgfx::ViewId viewId,
        const GlobeCamera& camera,
        uint32_t viewportWidth,
        uint32_t viewportHeight,
        const glm::vec3& sunDirectionEcef) const;

    // The cloud layer (blended over the scene, after it). No-op if clouds are off.
    void renderClouds(
        bgfx::ViewId viewId,
        const GlobeCamera& camera,
        uint32_t viewportWidth,
        uint32_t viewportHeight) const;

private:
    void setSkyUniforms(const GlobeCamera& camera, uint32_t viewportWidth, uint32_t viewportHeight,
                        const glm::vec3& sunDirectionEcef) const;
    bgfx::TextureHandle loadEquirect(const std::string& path);
    void destroyTexture(bgfx::TextureHandle& texture, std::string& path);

    bgfx::ProgramHandle _program = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle _cloudProgram = BGFX_INVALID_HANDLE;
    bgfx::VertexBufferHandle _vbh = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uSkyForward = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uSkyRight   = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uSkyUp      = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uSkyLocalUp = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uSkySunDir  = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uAtmoCam = BGFX_INVALID_HANDLE, _uAtmoParams = BGFX_INVALID_HANDLE,
                        _uAtmoSun = BGFX_INVALID_HANDLE, _uAtmoShell = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uCloudA = BGFX_INVALID_HANDLE, _uCloudB = BGFX_INVALID_HANDLE,
                        _uCloudC = BGFX_INVALID_HANDLE, _uCloudView = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uSurfaceFx = BGFX_INVALID_HANDLE, _uEyeEcef = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _sCloudTex = BGFX_INVALID_HANDLE, _sNightLights = BGFX_INVALID_HANDLE;

    bgfx::TextureHandle _cloudTexture = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle _nightLightsTexture = BGFX_INVALID_HANDLE;
    std::string _cloudTexturePath;
    std::string _nightLightsPath;

    // This frame's uniform values.
    glm::vec4 _atmoCam{0.0f}, _atmoParams{0.0f}, _atmoSun{0.0f, 0.0f, 1.0f, 0.0f}, _atmoShell{60000.0f, 0, 0, 0};
    glm::vec4 _cloudA{0.0f}, _cloudB{0.0f}, _cloudC{0.0f};
    glm::vec4 _surfaceFx{0.0f}; // y: night lights on, z: intensity, w: procedural
    glm::vec4 _eyeEcef{0.0f};
    bool _clouds = false;
    bool _homogeneousDepth = true;
    bool _reversedZ = false;
    uint64_t _depthTest = 0;
};

} // namespace cesium_bgfx
