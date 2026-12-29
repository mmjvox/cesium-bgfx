#pragma once

// The HDR post-processing chain: an offscreen RGBA16F + depth target the scene is
// drawn into, then full-screen passes (SSAO, bloom, tone mapping + gamma, custom
// stages, FXAA) that end in the back buffer. Render thread only. Private to the
// library.

#include <cesium_bgfx/BgfxContext.h>
#include <cesium_bgfx/GlobeViewerConfig.h>
#include <cesium_bgfx/PostProcessStage.h>

#include "EffectsPlanner.h"

#include <bgfx/bgfx.h>
#include <glm/mat4x4.hpp>

#include <memory>
#include <vector>

namespace cesium_bgfx {

class PostProcess {
public:
    // View ids. Scene views use 0-6 (see GlobeViewer.cpp), shadow cascades 8-12.
    static constexpr bgfx::ViewId kDepthView = 14;      // eye-depth pre-pass for SSAO / stages
    static constexpr bgfx::ViewId kFirstPassView = 16;  // the chain: up to 48 passes
    static constexpr bgfx::ViewId kLastPassView = 63;
    static constexpr bgfx::ViewId kOverlayView = 64;    // drawn on top of the result (split divider)

    bool init(BgfxContext& context);
    // Destroys every framebuffer, texture, program and uniform. Safe to call twice.
    void shutdown();
    bool supported() const noexcept { return _supported; }

    struct Frame {
        uint32_t width = 1;
        uint32_t height = 1;
        glm::mat4 view{1.0f};
        glm::mat4 proj{1.0f};
        double verticalFovRad = 1.0;
        double seconds = 0.0; // for the custom stages
        uint32_t frameIndex = 0;
    };

    // Prepares the targets for this frame (recreated when the size or the MSAA
    // level changed) and points the scene views at the HDR target. Returns false
    // if the chain is off or could not be set up: the scene then goes to the
    // back buffer as before.
    bool beginFrame(const EffectsPlan& plan, const PostProcessSettings& settings,
                    const std::vector<std::shared_ptr<PostProcessStage>>& stages, const Frame& frame,
                    const std::vector<bgfx::ViewId>& sceneViews, bgfx::ViewId clearView);
    // After the scene has been submitted: queues the passes.
    void endFrame();
    // The scene views go back to the back buffer.
    void releaseSceneViews(const std::vector<bgfx::ViewId>& sceneViews);

    bool active() const noexcept { return _active; }
    // View of the eye-depth pre-pass, and whether it runs this frame.
    bool depthPassActive() const noexcept { return _active && _depthPass; }
    // Uniform values for u_hdrParams (see shaders/hdr.sh): HDR flag, tone mapper,
    // exposure, gamma. Valid whether the chain is active or not.
    glm::vec4 hdrParams() const noexcept { return _hdrParams; }

    // The scene is drawn into this many MSAA samples.
    uint32_t sceneSamples() const noexcept { return _samples; }
    // Live framebuffers, for leak checks.
    size_t frameBufferCount() const noexcept;

private:
    struct Target {
        bgfx::FrameBufferHandle fb = BGFX_INVALID_HANDLE;
        uint16_t width = 0;
        uint16_t height = 0;
    };

    bool ensureTargets(uint32_t width, uint32_t height);
    void destroyTargets();
    bool createTarget(Target& target, uint16_t width, uint16_t height, bgfx::TextureFormat::Enum format, uint64_t flags,
                      bool withDepth = false);
    void destroyTarget(Target& target);
    bgfx::TextureHandle texture(const Target& target) const;
    // One full-screen pass.
    void pass(bgfx::ProgramHandle program, bgfx::FrameBufferHandle target, uint16_t width, uint16_t height,
              uint64_t state);
    bgfx::ViewId nextView();

    BgfxContext* _context = nullptr;
    bool _initialized = false;
    bool _supported = false;
    bool _active = false;
    bool _depthPass = false;
    uint32_t _samples = 1;
    glm::vec4 _hdrParams{0.0f, 2.0f, 1.0f, 2.2f};

    // Plan of this frame.
    EffectsPlan _plan{};
    PostProcessSettings _settings{};
    std::vector<std::shared_ptr<PostProcessStage>> _stages;
    Frame _frame{};
    bgfx::ViewId _view = kFirstPassView;

    // Targets.
    uint32_t _width = 0;
    uint32_t _height = 0;
    uint32_t _targetSamples = 0;
    Target _hdr;          // RGBA16F + depth (MSAA like the back buffer)
    Target _depth;        // R32F eye depth + depth
    Target _ao[2];        // RGBA8, full size: occlusion and its blur
    static constexpr uint32_t kMaxBloomLevels = 6;
    Target _bloomDown[kMaxBloomLevels]; // RGBA16F, 1/2, 1/4, ...
    uint32_t _bloomLevels = 0;
    Target _ldr[2];       // RGBA8: tone-mapped image, ping-pong for the stages

    // Programs and uniforms.
    bgfx::VertexBufferHandle _triangle = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle _bright = BGFX_INVALID_HANDLE, _down = BGFX_INVALID_HANDLE, _up = BGFX_INVALID_HANDLE,
                        _ssao = BGFX_INVALID_HANDLE, _ssaoBlur = BGFX_INVALID_HANDLE,
                        _composite = BGFX_INVALID_HANDLE, _fxaa = BGFX_INVALID_HANDLE, _copy = BGFX_INVALID_HANDLE;
    std::vector<std::pair<std::string, bgfx::ProgramHandle>> _stagePrograms;
    bgfx::UniformHandle _sColor = BGFX_INVALID_HANDLE, _sAux = BGFX_INVALID_HANDLE, _sAux2 = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle _uTexel = BGFX_INVALID_HANDLE, _uA = BGFX_INVALID_HANDLE, _uB = BGFX_INVALID_HANDLE,
                        _uFlip = BGFX_INVALID_HANDLE, _uUser = BGFX_INVALID_HANDLE, _uTime = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle _white = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle _blackDepth = BGFX_INVALID_HANDLE;

    bgfx::ProgramHandle stageProgram(const PostProcessStage& stage);
};

} // namespace cesium_bgfx
