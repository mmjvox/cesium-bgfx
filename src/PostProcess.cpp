#include "PostProcess.h"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace cesium_bgfx {

// ===========================================================================
// PostProcessStage
// ===========================================================================

PostProcessStage::PostProcessStage(std::string name, std::string fragmentShader)
    : _name(std::move(name)), _fragmentShader(std::move(fragmentShader)) {}

PostProcessStage::~PostProcessStage() = default;

std::shared_ptr<PostProcessStage> PostProcessStage::nightVision() {
    auto stage = std::make_shared<PostProcessStage>("nightVision", "pp_nightvision");
    stage->setParameter(0, glm::vec4(3.0f, 0.12f, 0.8f, 0.0f));
    return stage;
}

std::shared_ptr<PostProcessStage> PostProcessStage::thermal() {
    auto stage = std::make_shared<PostProcessStage>("thermal", "pp_thermal");
    stage->setParameter(0, glm::vec4(1.4f, 0.0f, 0.0f, 0.0f));
    return stage;
}

std::shared_ptr<PostProcessStage> PostProcessStage::edgeDetection() {
    auto stage = std::make_shared<PostProcessStage>("edgeDetection", "pp_edges");
    stage->setUsesDepth(true);
    stage->setParameter(0, glm::vec4(1.0f, 0.12f, 0.0f, 0.0f));
    stage->setParameter(1, glm::vec4(1.0f, 1.0f, 1.0f, 0.0f));
    return stage;
}

void PostProcessStage::setEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(_mutex);
    _enabled = enabled;
}
bool PostProcessStage::enabled() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _enabled;
}
void PostProcessStage::setUsesDepth(bool usesDepth) {
    std::lock_guard<std::mutex> lock(_mutex);
    _usesDepth = usesDepth;
}
bool PostProcessStage::usesDepth() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _usesDepth;
}
void PostProcessStage::setParameter(size_t index, const glm::vec4& value) {
    if (index >= _parameters.size()) {
        return;
    }
    std::lock_guard<std::mutex> lock(_mutex);
    _parameters[index] = value;
}
glm::vec4 PostProcessStage::parameter(size_t index) const {
    if (index >= _parameters.size()) {
        return glm::vec4(0.0f);
    }
    std::lock_guard<std::mutex> lock(_mutex);
    return _parameters[index];
}
void PostProcessStage::setProgram(bgfx::ProgramHandle program) {
    std::lock_guard<std::mutex> lock(_mutex);
    _program = program;
}
bgfx::ProgramHandle PostProcessStage::program() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _program;
}

// ===========================================================================
// PostProcess
// ===========================================================================

namespace {

struct ScreenVertex {
    float x, y, z;
};

constexpr uint64_t kLinearSampler = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
constexpr uint64_t kPointSampler = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_MIN_POINT |
                                   BGFX_SAMPLER_MAG_POINT | BGFX_SAMPLER_MIP_POINT;

uint64_t msaaTextureFlag(uint32_t samples) {
    switch (samples) {
        case 2: return BGFX_TEXTURE_RT_MSAA_X2;
        case 4: return BGFX_TEXTURE_RT_MSAA_X4;
        case 8: return BGFX_TEXTURE_RT_MSAA_X8;
        case 16: return BGFX_TEXTURE_RT_MSAA_X16;
        default: return BGFX_TEXTURE_RT;
    }
}

float toneMapperId(ToneMapper mapper) {
    switch (mapper) {
        case ToneMapper::None: return 0.0f;
        case ToneMapper::Reinhard: return 1.0f;
        case ToneMapper::ACES: return 2.0f;
        case ToneMapper::Filmic: return 3.0f;
    }
    return 2.0f;
}

} // namespace

bool PostProcess::init(BgfxContext& context) {
    _context = &context;
    _initialized = true;

    _bright = context.loadProgram("vs_post", "fs_pp_bright");
    _down = context.loadProgram("vs_post", "fs_pp_down");
    _up = context.loadProgram("vs_post", "fs_pp_up");
    _ssao = context.loadProgram("vs_post", "fs_pp_ssao");
    _ssaoBlur = context.loadProgram("vs_post", "fs_pp_ssao_blur");
    _composite = context.loadProgram("vs_post", "fs_pp_composite");
    _fxaa = context.loadProgram("vs_post", "fs_pp_fxaa");
    _copy = context.loadProgram("vs_post", "fs_pp_copy");

    bgfx::VertexLayout layout;
    layout.begin().add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float).end();
    static constexpr ScreenVertex kTriangle[3] = {{-1.0f, -1.0f, 0.0f}, {3.0f, -1.0f, 0.0f}, {-1.0f, 3.0f, 0.0f}};
    _triangle = bgfx::createVertexBuffer(bgfx::copy(kTriangle, sizeof(kTriangle)), layout);

    _sColor = bgfx::createUniform("s_ppColor", bgfx::UniformType::Sampler);
    _sAux = bgfx::createUniform("s_ppAux", bgfx::UniformType::Sampler);
    _sAux2 = bgfx::createUniform("s_ppAux2", bgfx::UniformType::Sampler);
    _uTexel = bgfx::createUniform("u_ppTexel", bgfx::UniformType::Vec4);
    _uA = bgfx::createUniform("u_ppA", bgfx::UniformType::Vec4);
    _uB = bgfx::createUniform("u_ppB", bgfx::UniformType::Vec4);
    _uFlip = bgfx::createUniform("u_ppFlipV", bgfx::UniformType::Vec4);
    _uUser = bgfx::createUniform("u_ppUser", bgfx::UniformType::Vec4, 4);
    _uTime = bgfx::createUniform("u_ppTime", bgfx::UniformType::Vec4);

    // Placeholders for inputs a pass does not use.
    const uint32_t whitePixel = 0xffffffffu;
    _white = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8,
                                   BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_MIN_POINT |
                                       BGFX_SAMPLER_MAG_POINT,
                                   bgfx::copy(&whitePixel, sizeof(whitePixel)));
    const uint32_t blackPixel = 0u;
    _blackDepth = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8,
                                        BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_MIN_POINT |
                                            BGFX_SAMPLER_MAG_POINT,
                                        bgfx::copy(&blackPixel, sizeof(blackPixel)));

    const bgfx::Caps* caps = bgfx::getCaps();
    const uint32_t fb = BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER;
    const auto renderable = [&](bgfx::TextureFormat::Enum f) { return (caps->formats[f] & fb) != 0; };
    _supported = bgfx::isValid(_composite) && bgfx::isValid(_copy) && bgfx::isValid(_triangle) &&
                 bgfx::isValid(_white) && renderable(bgfx::TextureFormat::RGBA16F) &&
                 renderable(bgfx::TextureFormat::RGBA8) && renderable(context.getDepthFormat());
    return true;
}

void PostProcess::destroyTarget(Target& target) {
    if (bgfx::isValid(target.fb)) {
        bgfx::destroy(target.fb); // also destroys its textures
        target.fb = BGFX_INVALID_HANDLE;
    }
    target.width = target.height = 0;
}

void PostProcess::destroyTargets() {
    destroyTarget(_hdr);
    destroyTarget(_depth);
    for (Target& t : _ao) {
        destroyTarget(t);
    }
    for (Target& t : _bloomDown) {
        destroyTarget(t);
    }
    for (Target& t : _ldr) {
        destroyTarget(t);
    }
    _width = _height = 0;
    _targetSamples = 0;
    _bloomLevels = 0;
}

void PostProcess::shutdown() {
    if (!_initialized) {
        return;
    }
    destroyTargets();
    for (auto& [name, program] : _stagePrograms) {
        if (bgfx::isValid(program)) {
            bgfx::destroy(program);
        }
    }
    _stagePrograms.clear();
    for (bgfx::ProgramHandle* p : {&_bright, &_down, &_up, &_ssao, &_ssaoBlur, &_composite, &_fxaa, &_copy}) {
        if (bgfx::isValid(*p)) {
            bgfx::destroy(*p);
            *p = BGFX_INVALID_HANDLE;
        }
    }
    for (bgfx::UniformHandle* u : {&_sColor, &_sAux, &_sAux2, &_uTexel, &_uA, &_uB, &_uFlip, &_uUser, &_uTime}) {
        if (bgfx::isValid(*u)) {
            bgfx::destroy(*u);
            *u = BGFX_INVALID_HANDLE;
        }
    }
    for (bgfx::TextureHandle* t : {&_white, &_blackDepth}) {
        if (bgfx::isValid(*t)) {
            bgfx::destroy(*t);
            *t = BGFX_INVALID_HANDLE;
        }
    }
    if (bgfx::isValid(_triangle)) {
        bgfx::destroy(_triangle);
        _triangle = BGFX_INVALID_HANDLE;
    }
    _initialized = false;
    _supported = false;
    _active = false;
}

size_t PostProcess::frameBufferCount() const noexcept {
    size_t n = 0;
    const auto count = [&](const Target& t) { n += bgfx::isValid(t.fb) ? 1 : 0; };
    count(_hdr);
    count(_depth);
    for (const Target& t : _ao) count(t);
    for (const Target& t : _bloomDown) count(t);
    for (const Target& t : _ldr) count(t);
    return n;
}

bool PostProcess::createTarget(Target& target, uint16_t width, uint16_t height, bgfx::TextureFormat::Enum format,
                               uint64_t flags, bool withDepth) {
    destroyTarget(target);
    bgfx::TextureHandle textures[2] = {BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE};
    textures[0] = bgfx::createTexture2D(width, height, false, 1, format, BGFX_TEXTURE_RT | kLinearSampler | flags);
    uint8_t count = 1;
    if (withDepth) {
        // Depth is only written; a multisampled colour target needs a matching depth.
        const uint64_t msaa = (flags & BGFX_TEXTURE_RT_MSAA_MASK);
        textures[1] = bgfx::createTexture2D(width, height, false, 1, _context->getDepthFormat(),
                                            BGFX_TEXTURE_RT_WRITE_ONLY | msaa);
        count = 2;
    }
    bool ok = true;
    for (uint8_t i = 0; i < count; ++i) {
        ok = ok && bgfx::isValid(textures[i]);
    }
    if (!ok) {
        for (uint8_t i = 0; i < count; ++i) {
            if (bgfx::isValid(textures[i])) {
                bgfx::destroy(textures[i]);
            }
        }
        return false;
    }
    target.fb = bgfx::createFrameBuffer(count, textures, true);
    if (!bgfx::isValid(target.fb)) {
        for (uint8_t i = 0; i < count; ++i) {
            bgfx::destroy(textures[i]);
        }
        return false;
    }
    target.width = width;
    target.height = height;
    return true;
}

bgfx::TextureHandle PostProcess::texture(const Target& target) const {
    bgfx::TextureHandle none = BGFX_INVALID_HANDLE;
    return bgfx::isValid(target.fb) ? bgfx::getTexture(target.fb, 0) : none;
}

bool PostProcess::ensureTargets(uint32_t width, uint32_t height) {
    // The scene is multisampled like the back buffer, at most 4x: an RGBA16F target
    // at 16x costs hundreds of megabytes, and FXAA takes over from there.
    const uint32_t samples = std::min<uint32_t>(_context->getMsaaSamples(), 4);
    const uint32_t levels = _plan.bloom ? std::clamp<uint32_t>(_settings.bloom.levels, 2, kMaxBloomLevels) : 0;
    const bool resized = width != _width || height != _height || samples != _targetSamples;
    if (resized) {
        destroyTargets(); // every target follows the window size
    }
    _width = width;
    _height = height;
    _targetSamples = samples;
    _samples = samples;
    const uint16_t w = static_cast<uint16_t>(width);
    const uint16_t h = static_cast<uint16_t>(height);

    if (!bgfx::isValid(_hdr.fb) &&
        !createTarget(_hdr, w, h, bgfx::TextureFormat::RGBA16F, msaaTextureFlag(samples), true)) {
        return false;
    }
    if (_plan.depthPass && !bgfx::isValid(_depth.fb)) {
        const bgfx::Caps* caps = bgfx::getCaps();
        if (!(caps->formats[bgfx::TextureFormat::R32F] & BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER) ||
            !createTarget(_depth, w, h, bgfx::TextureFormat::R32F, kPointSampler, true)) {
            _plan.depthPass = false;
            _plan.ssao = false;
        }
    }
    if (_plan.ssao) {
        for (Target& t : _ao) {
            if (!bgfx::isValid(t.fb) && !createTarget(t, w, h, bgfx::TextureFormat::RGBA8, 0)) {
                _plan.ssao = false;
            }
        }
    }
    if (levels > 0 && _bloomLevels != levels) {
        for (Target& t : _bloomDown) {
            destroyTarget(t);
        }
        _bloomLevels = 0;
        uint32_t lw = width, lh = height;
        bool ok = true;
        for (uint32_t i = 0; i < levels && ok; ++i) {
            lw = std::max(lw / 2, 1u);
            lh = std::max(lh / 2, 1u);
            ok = createTarget(_bloomDown[i], static_cast<uint16_t>(lw), static_cast<uint16_t>(lh),
                              bgfx::TextureFormat::RGBA16F, 0);
            if (ok) {
                _bloomLevels = i + 1;
            }
        }
        if (_bloomLevels < 2) {
            _plan.bloom = false;
        }
    } else if (levels == 0) {
        // keep the chain allocated; it is simply not run
    }
    if (_plan.bloom && _bloomLevels < 2) {
        _plan.bloom = false;
    }
    // Tone-mapped image(s): needed when a stage or FXAA follows the composite.
    const bool needLdr = _plan.fxaa || !_stages.empty();
    if (needLdr) {
        const size_t wanted = (_stages.size() >= 2 || (_stages.size() == 1 && _plan.fxaa)) ? 2 : 1;
        for (size_t i = 0; i < wanted; ++i) {
            if (!bgfx::isValid(_ldr[i].fb) && !createTarget(_ldr[i], w, h, bgfx::TextureFormat::RGBA8, 0)) {
                return false;
            }
        }
    }
    return true;
}

bgfx::ViewId PostProcess::nextView() {
    return _view <= kLastPassView ? _view++ : kLastPassView;
}

void PostProcess::pass(bgfx::ProgramHandle program, bgfx::FrameBufferHandle target, uint16_t width, uint16_t height,
                       uint64_t state) {
    const bgfx::ViewId view = nextView();
    bgfx::setViewFrameBuffer(view, target);
    bgfx::setViewRect(view, 0, 0, width, height);
    bgfx::setViewClear(view, BGFX_CLEAR_NONE);
    const glm::vec4 flip(bgfx::getCaps()->originBottomLeft ? 0.0f : 1.0f, 0.0f, 0.0f, 0.0f);
    bgfx::setUniform(_uFlip, glm::value_ptr(flip));
    bgfx::setVertexBuffer(0, _triangle);
    bgfx::setState(state);
    bgfx::submit(view, program);
}

bgfx::ProgramHandle PostProcess::stageProgram(const PostProcessStage& stage) {
    if (bgfx::isValid(stage.program())) {
        return stage.program();
    }
    for (const auto& [name, program] : _stagePrograms) {
        if (name == stage.fragmentShader()) {
            return program;
        }
    }
    bgfx::ProgramHandle program = _context->loadProgram("vs_post", "fs_" + stage.fragmentShader());
    if (!bgfx::isValid(program)) {
        std::fprintf(stderr, "Post-process stage '%s': shader fs_%s not found\n", stage.name().c_str(),
                     stage.fragmentShader().c_str());
    }
    _stagePrograms.emplace_back(stage.fragmentShader(), program); // an invalid handle is remembered too
    return program;
}

bool PostProcess::beginFrame(const EffectsPlan& plan, const PostProcessSettings& settings,
                             const std::vector<std::shared_ptr<PostProcessStage>>& stages, const Frame& frame,
                             const std::vector<bgfx::ViewId>& sceneViews, bgfx::ViewId clearView) {
    _plan = plan;
    _settings = settings;
    _frame = frame;
    _view = kFirstPassView;
    _active = false;
    _depthPass = false;

    // Stages that will run.
    _stages.clear();
    bool stageNeedsDepth = false;
    for (const auto& stage : stages) {
        if (stage && stage->enabled()) {
            _stages.push_back(stage);
            stageNeedsDepth = stageNeedsDepth || stage->usesDepth();
        }
    }
    _plan.depthPass = _plan.depthPass || (stageNeedsDepth && _plan.postProcess);

    _hdrParams = glm::vec4(0.0f, 2.0f, 1.0f, 2.2f);
    if (!_initialized || !_supported || !_plan.postProcess || frame.width < 8 || frame.height < 8 ||
        frame.width > 16384 || frame.height > 16384) {
        return false;
    }
    if (!ensureTargets(frame.width, frame.height)) {
        return false;
    }
    _active = true;
    _depthPass = _plan.depthPass && bgfx::isValid(_depth.fb);
    _hdrParams = glm::vec4(1.0f, toneMapperId(settings.toneMapper), std::max(settings.exposure, 0.0f),
                           std::max(settings.gamma, 0.1f));

    // The scene goes to the HDR target. The first view clears it.
    for (const bgfx::ViewId view : sceneViews) {
        bgfx::setViewFrameBuffer(view, _hdr.fb);
    }
    (void)clearView;
    if (_depthPass) {
        bgfx::setViewFrameBuffer(kDepthView, _depth.fb);
        bgfx::setViewRect(kDepthView, 0, 0, static_cast<uint16_t>(frame.width), static_cast<uint16_t>(frame.height));
        bgfx::setViewTransform(kDepthView, glm::value_ptr(frame.view), glm::value_ptr(frame.proj));
        bgfx::setViewClear(kDepthView, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x00000000,
                           BgfxContext::clearDepthFor(_context->isReversedZ()), 0);
        bgfx::touch(kDepthView);
    }
    return true;
}

void PostProcess::releaseSceneViews(const std::vector<bgfx::ViewId>& sceneViews) {
    bgfx::FrameBufferHandle none = outputFrameBuffer();
    for (const bgfx::ViewId view : sceneViews) {
        bgfx::setViewFrameBuffer(view, none);
    }
    bgfx::setViewFrameBuffer(kDepthView, none);
}

void PostProcess::endFrame() {
    if (!_active) {
        return;
    }
    const uint16_t w = static_cast<uint16_t>(_frame.width);
    const uint16_t h = static_cast<uint16_t>(_frame.height);
    const glm::vec2 invFull(1.0f / static_cast<float>(w), 1.0f / static_cast<float>(h));
    const uint64_t kWriteRgb = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A;

    // --- SSAO -------------------------------------------------------------
    bool haveAo = false;
    if (_plan.ssao && _depthPass && bgfx::isValid(_ssao) && bgfx::isValid(_ssaoBlur) && bgfx::isValid(_ao[0].fb) &&
        bgfx::isValid(_ao[1].fb)) {
        const SsaoSettings& s = _settings.ssao;
        const float tanY = static_cast<float>(std::tan(_frame.verticalFovRad * 0.5));
        const float aspect = static_cast<float>(w) / static_cast<float>(h);
        const glm::vec4 texel(invFull.x, invFull.y, invFull.x, invFull.y);
        const glm::vec4 a(tanY * aspect, tanY, std::max(s.radius, 0.01f), std::max(s.bias, 0.0f));
        const glm::vec4 b(s.intensity, static_cast<float>(s.samples), s.maxDistance, 0.0f);
        bgfx::setUniform(_uTexel, glm::value_ptr(texel));
        bgfx::setUniform(_uA, glm::value_ptr(a));
        bgfx::setUniform(_uB, glm::value_ptr(b));
        bgfx::setTexture(0, _sColor, _white, kPointSampler);
        bgfx::setTexture(1, _sAux, texture(_depth), kPointSampler);
        pass(_ssao, _ao[0].fb, w, h, kWriteRgb);

        bgfx::setUniform(_uTexel, glm::value_ptr(texel));
        bgfx::setTexture(0, _sColor, texture(_ao[0]), kPointSampler);
        bgfx::setTexture(1, _sAux, texture(_depth), kPointSampler);
        pass(_ssaoBlur, _ao[1].fb, w, h, kWriteRgb);
        haveAo = true;
    }

    // --- Bloom ------------------------------------------------------------
    bool haveBloom = false;
    if (_plan.bloom && _bloomLevels >= 2 && bgfx::isValid(_bright) && bgfx::isValid(_down) && bgfx::isValid(_up)) {
        const BloomSettings& bl = _settings.bloom;
        {
            const glm::vec4 a(bl.threshold, std::max(bl.softKnee * bl.threshold, 1e-3f), 0.0f, 0.0f);
            bgfx::setUniform(_uA, glm::value_ptr(a));
            bgfx::setTexture(0, _sColor, texture(_hdr), kLinearSampler);
            pass(_bright, _bloomDown[0].fb, _bloomDown[0].width, _bloomDown[0].height, kWriteRgb);
        }
        for (uint32_t i = 1; i < _bloomLevels; ++i) {
            const glm::vec4 texel(1.0f / _bloomDown[i - 1].width, 1.0f / _bloomDown[i - 1].height, 0.0f, 0.0f);
            bgfx::setUniform(_uTexel, glm::value_ptr(texel));
            bgfx::setTexture(0, _sColor, texture(_bloomDown[i - 1]), kLinearSampler);
            pass(_down, _bloomDown[i].fb, _bloomDown[i].width, _bloomDown[i].height, kWriteRgb);
        }
        for (uint32_t i = _bloomLevels - 1; i > 0; --i) {
            const Target& src = _bloomDown[i];
            const glm::vec4 texel(1.0f / src.width, 1.0f / src.height, 0.0f, 0.0f);
            const glm::vec4 a(1.0f, 0.0f, 0.0f, 0.0f);
            bgfx::setUniform(_uTexel, glm::value_ptr(texel));
            bgfx::setUniform(_uA, glm::value_ptr(a));
            bgfx::setTexture(0, _sColor, texture(src), kLinearSampler);
            pass(_up, _bloomDown[i - 1].fb, _bloomDown[i - 1].width, _bloomDown[i - 1].height,
                 kWriteRgb | BGFX_STATE_BLEND_ADD);
        }
        haveBloom = true;
    }

    // --- Composite: occlusion, bloom, exposure, tone mapping, gamma --------
    const bool useFxaa = _plan.fxaa && bgfx::isValid(_fxaa);
    // The custom stages that can run.
    std::vector<std::pair<const PostProcessStage*, bgfx::ProgramHandle>> runnable;
    for (const auto& stage : _stages) {
        const bgfx::ProgramHandle program = stageProgram(*stage);
        if (bgfx::isValid(program)) {
            runnable.emplace_back(stage.get(), program);
        }
    }
    const bool needLdr = useFxaa || !runnable.empty();
    int current = 0; // which _ldr holds the image
    {
        const glm::vec4 a(std::max(_settings.exposure, 0.0f), std::max(_settings.gamma, 0.1f),
                          _settings.bloom.intensity, 1.0f);
        const glm::vec4 b(toneMapperId(_settings.toneMapper), haveAo ? 1.0f : 0.0f, haveBloom ? 1.0f : 0.0f, 0.0f);
        bgfx::setUniform(_uA, glm::value_ptr(a));
        bgfx::setUniform(_uB, glm::value_ptr(b));
        bgfx::setTexture(0, _sColor, texture(_hdr), kLinearSampler);
        bgfx::setTexture(1, _sAux, haveAo ? texture(_ao[1]) : _white, kLinearSampler);
        bgfx::setTexture(2, _sAux2, haveBloom ? texture(_bloomDown[0]) : _white, kLinearSampler);
        bgfx::FrameBufferHandle none = outputFrameBuffer();
        const bgfx::FrameBufferHandle target = needLdr ? _ldr[0].fb : none;
        pass(_composite, target, w, h, kWriteRgb);
    }

    // --- Custom stages: ping-pong between the two tone-mapped images ----------
    bgfx::FrameBufferHandle noFb = outputFrameBuffer();
    const glm::vec4 texel(invFull.x, invFull.y, invFull.x, invFull.y);
    const glm::vec4 time(static_cast<float>(_frame.seconds), static_cast<float>(w), static_cast<float>(h),
                         static_cast<float>(_frame.frameIndex));
    for (size_t i = 0; i < runnable.size(); ++i) {
        const PostProcessStage& stage = *runnable[i].first;
        const bool last = (i + 1 == runnable.size()) && !useFxaa;
        const int next = 1 - current;
        const glm::vec4 user[4] = {stage.parameter(0), stage.parameter(1), stage.parameter(2), stage.parameter(3)};
        bgfx::setUniform(_uTexel, glm::value_ptr(texel));
        bgfx::setUniform(_uTime, glm::value_ptr(time));
        bgfx::setUniform(_uUser, glm::value_ptr(user[0]), 4);
        bgfx::setTexture(0, _sColor, texture(_ldr[current]), kLinearSampler);
        bgfx::setTexture(1, _sAux, (_depthPass && stage.usesDepth()) ? texture(_depth) : _blackDepth, kPointSampler);
        if (last) {
            pass(runnable[i].second, noFb, static_cast<uint16_t>(_context->getWidth()),
                 static_cast<uint16_t>(_context->getHeight()), kWriteRgb);
        } else {
            pass(runnable[i].second, _ldr[next].fb, w, h, kWriteRgb);
            current = next;
        }
    }

    // --- FXAA, or a plain copy into the back buffer ------------------------
    if (useFxaa) {
        bgfx::setUniform(_uTexel, glm::value_ptr(texel));
        bgfx::setTexture(0, _sColor, texture(_ldr[current]), kLinearSampler);
        pass(_fxaa, noFb, static_cast<uint16_t>(_context->getWidth()),
             static_cast<uint16_t>(_context->getHeight()), kWriteRgb);
    } else if (needLdr && runnable.empty()) {
        bgfx::setTexture(0, _sColor, texture(_ldr[current]), kLinearSampler);
        pass(_copy, noFb, static_cast<uint16_t>(_context->getWidth()),
             static_cast<uint16_t>(_context->getHeight()), kWriteRgb);
    }
}

} // namespace cesium_bgfx
