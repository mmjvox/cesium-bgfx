#include "SkyRenderer.h"

#include <glm/gtc/type_ptr.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>

namespace cesium_bgfx {

namespace {

struct SkyVertex {
    float x, y, z;
};

} // namespace

SkyRenderer::~SkyRenderer() {
    shutdown();
}

bool SkyRenderer::init(const BgfxContext& context) {
    _program = context.loadProgram("vs_sky", "fs_sky");
    if (!bgfx::isValid(_program)) {
        return false;
    }

    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .end();

    // Fullscreen triangle in NDC
    static constexpr SkyVertex kFullscreenTri[3] = {
        {-1.0f, -1.0f, 0.0f},
        { 3.0f, -1.0f, 0.0f},
        {-1.0f,  3.0f, 0.0f},
    };
    _vbh = bgfx::createVertexBuffer(
        bgfx::copy(kFullscreenTri, sizeof(kFullscreenTri)),
        layout);

    _uSkyForward = bgfx::createUniform("u_skyForward", bgfx::UniformType::Vec4);
    _uSkyRight   = bgfx::createUniform("u_skyRight",   bgfx::UniformType::Vec4);
    _uSkyUp      = bgfx::createUniform("u_skyUp",      bgfx::UniformType::Vec4);
    _uSkyLocalUp = bgfx::createUniform("u_skyLocalUp", bgfx::UniformType::Vec4);
    _uSkySunDir  = bgfx::createUniform("u_skySunDir",  bgfx::UniformType::Vec4);

    return bgfx::isValid(_vbh);
}

void SkyRenderer::shutdown() {
    auto destroyUniform = [](bgfx::UniformHandle& h) {
        if (bgfx::isValid(h)) {
            bgfx::destroy(h);
            h = BGFX_INVALID_HANDLE;
        }
    };
    destroyUniform(_uSkyForward);
    destroyUniform(_uSkyRight);
    destroyUniform(_uSkyUp);
    destroyUniform(_uSkyLocalUp);
    destroyUniform(_uSkySunDir);

    if (bgfx::isValid(_vbh)) {
        bgfx::destroy(_vbh);
        _vbh = BGFX_INVALID_HANDLE;
    }
    if (bgfx::isValid(_program)) {
        bgfx::destroy(_program);
        _program = BGFX_INVALID_HANDLE;
    }
}

void SkyRenderer::render(
    bgfx::ViewId viewId,
    const GlobeCamera& camera,
    uint32_t viewportWidth,
    uint32_t viewportHeight,
    const glm::vec3& sunDirectionEcef) const {
    if (!bgfx::isValid(_program) || !bgfx::isValid(_vbh)) {
        return;
    }

    const double w = static_cast<double>(std::max(1u, viewportWidth));
    const double h = static_cast<double>(std::max(1u, viewportHeight));
    const double aspect = w / h;
    const double tanHalfFovY = std::tan(camera.getVerticalFovRad() * 0.5);
    const double tanHalfFovX = tanHalfFovY * aspect;

    const glm::vec3 forward(camera.getForwardEcef());
    const glm::vec3 right(camera.getRightEcef());
    const glm::vec3 up(camera.getUpEcef());
    const glm::vec3 localUp(camera.getLocalUpEcef());

    const glm::vec4 uForward(forward, 0.0f);
    const glm::vec4 uRight(right, static_cast<float>(tanHalfFovX));
    const glm::vec4 uUp(up, static_cast<float>(tanHalfFovY));
    const glm::vec4 uLocalUp(localUp, static_cast<float>(camera.getAltitudeMeters()));
    const float originBottomLeft = bgfx::getCaps()->originBottomLeft ? 1.0f : 0.0f;
    const glm::vec4 uSun(sunDirectionEcef, originBottomLeft);

    bgfx::setUniform(_uSkyForward, glm::value_ptr(uForward));
    bgfx::setUniform(_uSkyRight,   glm::value_ptr(uRight));
    bgfx::setUniform(_uSkyUp,      glm::value_ptr(uUp));
    bgfx::setUniform(_uSkyLocalUp, glm::value_ptr(uLocalUp));
    bgfx::setUniform(_uSkySunDir,  glm::value_ptr(uSun));

    bgfx::setVertexBuffer(0, _vbh);
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
    bgfx::submit(viewId, _program);
}

} // namespace cesium_bgfx
