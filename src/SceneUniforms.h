#pragma once

// The uniforms every scene-mode-aware vertex shader reads (shaders/scene_mode.sh).
// Private to the library.

#include <cesium_bgfx/SceneView.h>

#include <bgfx/bgfx.h>
#include <glm/gtc/type_ptr.hpp>
#include <glm/vec4.hpp>

namespace cesium_bgfx {

class SceneUniforms {
public:
    void create() {
        _params = bgfx::createUniform("u_sceneParams0", bgfx::UniformType::Vec4);
        _eye    = bgfx::createUniform("u_mapEye", bgfx::UniformType::Vec4);
    }
    void destroy() {
        for (bgfx::UniformHandle* u : {&_params, &_eye}) {
            if (bgfx::isValid(*u)) {
                bgfx::destroy(*u);
                *u = BGFX_INVALID_HANDLE;
            }
        }
    }
    bool valid() const noexcept { return bgfx::isValid(_params); }

    // Per draw call (bgfx keeps uniforms per draw).
    void set(const SceneView& scene) const {
        const glm::vec4 params(static_cast<float>(scene.globeBlend), static_cast<float>(scene.heightScale),
                               static_cast<float>(scene.exaggeration), static_cast<float>(scene.exaggerationRelativeHeight));
        const glm::vec4 eye(0.0f, 0.0f, static_cast<float>(scene.eyeMap.z), 0.0f);
        bgfx::setUniform(_params, glm::value_ptr(params));
        bgfx::setUniform(_eye, glm::value_ptr(eye));
    }

private:
    bgfx::UniformHandle _params = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _eye    = BGFX_INVALID_HANDLE;
};

} // namespace cesium_bgfx
