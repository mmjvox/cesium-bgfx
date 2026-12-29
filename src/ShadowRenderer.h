#pragma once

// Cascaded shadow maps of the Sun. Owns the shadow atlas (all cascades side by
// side in one R32F target), fits the cascades each frame and sets the uniforms
// the receivers (shaders/shadow.sh) read. Render thread only. Private.

#include <cesium_bgfx/BgfxContext.h>
#include <cesium_bgfx/GlobeViewerConfig.h>

#include "EffectsPlanner.h"
#include "ShadowCascades.h"

#include <bgfx/bgfx.h>

namespace cesium_bgfx {

class ShadowRenderer {
public:
    // View ids: one that clears the atlas, then one per cascade.
    static constexpr bgfx::ViewId kClearView = 8;
    static constexpr bgfx::ViewId kFirstCascadeView = 9;

    bool init(BgfxContext& context);
    // Destroys the atlas, uniforms and program. Safe to call twice.
    void shutdown();
    bool supported() const noexcept { return _supported; }

    // Fits the cascades and prepares the atlas (recreated when its size changes).
    // Returns true if shadows are drawn this frame; otherwise the receivers see
    // everything lit.
    bool beginFrame(const EffectsPlan& plan, const ShadowSettings& settings, const CascadeFitInput& fit);

    bool active() const noexcept { return _active; }
    uint32_t cascadeCount() const noexcept { return _cascades.count; }
    const CascadeSet& cascades() const noexcept { return _cascades; }
    static bgfx::ViewId cascadeView(uint32_t i) noexcept { return static_cast<bgfx::ViewId>(kFirstCascadeView + i); }
    bgfx::ProgramHandle casterProgram() const noexcept { return _program; }

    // Per caster draw (after the vertex / index buffers and transform are set).
    void bindCaster(uint32_t cascade) const;
    // Per receiving draw: the shadow uniforms and the atlas (a white texture when
    // there are no shadows, with the shadow parameters switching them off).
    void bindReceiver(bgfx::TextureHandle whiteFallback) const;
    // Uniform state of the caster pass.
    uint64_t casterState() const noexcept;

    size_t frameBufferCount() const noexcept { return bgfx::isValid(_fb) ? 1 : 0; }
    uint32_t atlasWidth() const noexcept { return _atlasWidth; }

private:
    void destroyAtlas();

    BgfxContext* _context = nullptr;
    bool _initialized = false;
    bool _supported = false;
    bool _active = false;

    bgfx::ProgramHandle _program = BGFX_INVALID_HANDLE;
    bgfx::FrameBufferHandle _fb = BGFX_INVALID_HANDLE;
    uint32_t _resolution = 0;
    uint32_t _cascadeSlots = 0;
    uint32_t _atlasWidth = 0;

    bgfx::UniformHandle _sShadow = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uParams = BGFX_INVALID_HANDLE, _uAtlas = BGFX_INVALID_HANDLE, _uSun = BGFX_INVALID_HANDLE,
                        _uForward = BGFX_INVALID_HANDLE, _uSplits = BGFX_INVALID_HANDLE, _uInfo = BGFX_INVALID_HANDLE,
                        _uRows = BGFX_INVALID_HANDLE, _uCasterRows = BGFX_INVALID_HANDLE,
                        _uCasterParams = BGFX_INVALID_HANDLE;

    // This frame.
    CascadeSet _cascades{};
    bool _soft = true;
    ShadowSettings _settings{};
    glm::vec3 _forward{0.0f, 0.0f, -1.0f};
    glm::vec3 _toSun{0.0f, 0.0f, 1.0f};
};

} // namespace cesium_bgfx
