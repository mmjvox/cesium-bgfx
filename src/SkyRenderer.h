#pragma once

#include "BgfxContext.h"
#include "GlobeCamera.h"

#include <bgfx/bgfx.h>
#include <glm/vec3.hpp>

#include <cstdint>

namespace cesium_bgfx {

class SkyRenderer {
public:
    SkyRenderer() = default;
    ~SkyRenderer();

    SkyRenderer(const SkyRenderer&) = delete;
    SkyRenderer& operator=(const SkyRenderer&) = delete;

    bool init(const BgfxContext& context);
    void shutdown();

    void render(
        bgfx::ViewId viewId,
        const GlobeCamera& camera,
        uint32_t viewportWidth,
        uint32_t viewportHeight,
        const glm::vec3& sunDirectionEcef) const;

private:
    bgfx::ProgramHandle _program = BGFX_INVALID_HANDLE;
    bgfx::VertexBufferHandle _vbh = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uSkyForward = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uSkyRight   = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uSkyUp      = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uSkyLocalUp = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uSkySunDir  = BGFX_INVALID_HANDLE;
};

} // namespace cesium_bgfx
