#include "ShadowRenderer.h"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>

namespace cesium_bgfx {

bool ShadowRenderer::init(BgfxContext& context) {
    _context = &context;
    _initialized = true;
    _program = context.loadProgram("vs_shadow", "fs_shadow");

    _sShadow = bgfx::createUniform("s_shadowMap", bgfx::UniformType::Sampler);
    _uParams = bgfx::createUniform("u_shadowParams", bgfx::UniformType::Vec4);
    _uAtlas = bgfx::createUniform("u_shadowAtlas", bgfx::UniformType::Vec4);
    _uSun = bgfx::createUniform("u_shadowSun", bgfx::UniformType::Vec4);
    _uForward = bgfx::createUniform("u_shadowForward", bgfx::UniformType::Vec4);
    _uSplits = bgfx::createUniform("u_shadowSplits", bgfx::UniformType::Vec4);
    _uInfo = bgfx::createUniform("u_shadowInfo", bgfx::UniformType::Vec4, 4);
    _uRows = bgfx::createUniform("u_shadowRows", bgfx::UniformType::Vec4, 12);
    _uCasterRows = bgfx::createUniform("u_casterRows", bgfx::UniformType::Vec4, 3);
    _uCasterParams = bgfx::createUniform("u_casterParams", bgfx::UniformType::Vec4);

    const bgfx::Caps* caps = bgfx::getCaps();
    const uint32_t fb = BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER;
    _supported = bgfx::isValid(_program) && (caps->formats[bgfx::TextureFormat::R32F] & fb) &&
                 (caps->formats[context.getDepthFormat()] & fb);
    return true;
}

void ShadowRenderer::destroyAtlas() {
    if (bgfx::isValid(_fb)) {
        bgfx::destroy(_fb); // also destroys the atlas and its depth buffer
        _fb = BGFX_INVALID_HANDLE;
    }
    _resolution = 0;
    _cascadeSlots = 0;
    _atlasWidth = 0;
}

void ShadowRenderer::shutdown() {
    if (!_initialized) {
        return;
    }
    destroyAtlas();
    for (bgfx::UniformHandle* u : {&_sShadow, &_uParams, &_uAtlas, &_uSun, &_uForward, &_uSplits, &_uInfo, &_uRows,
                                   &_uCasterRows, &_uCasterParams}) {
        if (bgfx::isValid(*u)) {
            bgfx::destroy(*u);
            *u = BGFX_INVALID_HANDLE;
        }
    }
    if (bgfx::isValid(_program)) {
        bgfx::destroy(_program);
        _program = BGFX_INVALID_HANDLE;
    }
    _initialized = false;
    _supported = false;
    _active = false;
}

bool ShadowRenderer::beginFrame(const EffectsPlan& plan, const ShadowSettings& settings, const CascadeFitInput& fitIn) {
    _active = false;
    if (!_initialized || !_supported || !plan.shadows) {
        return false;
    }
    const uint32_t count = std::clamp<uint32_t>(plan.shadowCascades, 1, 4);
    const uint32_t resolution = std::clamp<uint32_t>(plan.shadowResolution, 128, 4096);

    // One atlas for all cascades, side by side. Recreated when the layout changes.
    const uint32_t width = resolution * count;
    if (!bgfx::isValid(_fb) || _resolution != resolution || _cascadeSlots != count) {
        destroyAtlas();
        if (width > bgfx::getCaps()->limits.maxTextureSize) {
            return false;
        }
        const uint64_t sampler = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_MIN_POINT |
                                 BGFX_SAMPLER_MAG_POINT | BGFX_SAMPLER_MIP_POINT;
        bgfx::TextureHandle textures[2] = {
            bgfx::createTexture2D(static_cast<uint16_t>(width), static_cast<uint16_t>(resolution), false, 1,
                                  bgfx::TextureFormat::R32F, BGFX_TEXTURE_RT | sampler),
            bgfx::createTexture2D(static_cast<uint16_t>(width), static_cast<uint16_t>(resolution), false, 1,
                                  _context->getDepthFormat(), BGFX_TEXTURE_RT_WRITE_ONLY),
        };
        if (!bgfx::isValid(textures[0]) || !bgfx::isValid(textures[1])) {
            for (bgfx::TextureHandle t : textures) {
                if (bgfx::isValid(t)) {
                    bgfx::destroy(t);
                }
            }
            return false;
        }
        _fb = bgfx::createFrameBuffer(2, textures, true);
        if (!bgfx::isValid(_fb)) {
            bgfx::destroy(textures[0]);
            bgfx::destroy(textures[1]);
            return false;
        }
        _resolution = resolution;
        _cascadeSlots = count;
        _atlasWidth = width;
    }

    CascadeFitInput fit = fitIn;
    fit.cascadeCount = count;
    fit.resolution = resolution;
    fit.settings = settings;
    _cascades = fitCascades(fit);
    _soft = plan.softShadows;
    _settings = settings;
    _forward = glm::vec3(fit.forward);
    _toSun = glm::vec3(fit.toSun);

    // The atlas is cleared to "far" (1.0) by the first view, each cascade then
    // draws into its own part.
    const uint16_t atlasW = static_cast<uint16_t>(width);
    const uint16_t res = static_cast<uint16_t>(resolution);
    bgfx::setViewFrameBuffer(kClearView, _fb);
    bgfx::setViewRect(kClearView, 0, 0, atlasW, res);
    bgfx::setViewClear(kClearView, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0xffffffff, 1.0f, 0);
    bgfx::touch(kClearView);
    for (uint32_t i = 0; i < count; ++i) {
        const bgfx::ViewId view = cascadeView(i);
        bgfx::setViewFrameBuffer(view, _fb);
        bgfx::setViewRect(view, static_cast<uint16_t>(i * resolution), 0, res, res);
        bgfx::setViewClear(view, BGFX_CLEAR_NONE);
    }
    _active = true;
    return true;
}

uint64_t ShadowRenderer::casterState() const noexcept {
    return BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS;
}

void ShadowRenderer::bindCaster(uint32_t cascade) const {
    const ShadowCascade& c = _cascades.cascades[std::min(cascade, 3u)];
    const glm::vec4 rows[3] = {c.rowX, c.rowY, c.rowZ};
    bgfx::setUniform(_uCasterRows, glm::value_ptr(rows[0]), 3);
    const glm::vec4 params(bgfx::getCaps()->homogeneousDepth ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
    bgfx::setUniform(_uCasterParams, glm::value_ptr(params));
}

void ShadowRenderer::bindReceiver(bgfx::TextureHandle whiteFallback) const {
    if (!_active || !bgfx::isValid(_fb)) {
        const glm::vec4 off(0.0f);
        const glm::vec4 atlas(1.0f, 0.0f, 0.0f, 1.0f);
        bgfx::setUniform(_uParams, glm::value_ptr(off));
        bgfx::setUniform(_uAtlas, glm::value_ptr(atlas));
        bgfx::setTexture(9, _sShadow, whiteFallback);
        return;
    }
    const glm::vec4 params(1.0f, _soft ? 1.0f : 0.0f, _settings.bias, _settings.normalBias);
    const glm::vec4 atlas(static_cast<float>(_cascades.count), std::clamp(_settings.cascadeBlend, 0.0f, 0.5f),
                          bgfx::getCaps()->originBottomLeft ? 0.0f : 1.0f, 1.0f / static_cast<float>(_resolution));
    const glm::vec4 sun(_toSun, 0.0f);
    const glm::vec4 forward(_forward, std::clamp(_settings.strength, 0.0f, 1.0f));
    glm::vec4 splits(1.0e30f);
    glm::vec4 info[4] = {glm::vec4(1.0f), glm::vec4(1.0f), glm::vec4(1.0f), glm::vec4(1.0f)};
    glm::vec4 rows[12];
    for (uint32_t i = 0; i < 4; ++i) {
        const ShadowCascade& c = _cascades.cascades[std::min(i, _cascades.count - 1)];
        splits[static_cast<int>(i)] = i < _cascades.count ? c.splitFar : _cascades.cascades[_cascades.count - 1].splitFar;
        info[i] = glm::vec4(c.texelSize, c.invDepthRange, 0.0f, 0.0f);
        rows[i * 3] = c.rowX;
        rows[i * 3 + 1] = c.rowY;
        rows[i * 3 + 2] = c.rowZ;
    }
    bgfx::setUniform(_uParams, glm::value_ptr(params));
    bgfx::setUniform(_uAtlas, glm::value_ptr(atlas));
    bgfx::setUniform(_uSun, glm::value_ptr(sun));
    bgfx::setUniform(_uForward, glm::value_ptr(forward));
    bgfx::setUniform(_uSplits, glm::value_ptr(splits));
    bgfx::setUniform(_uInfo, glm::value_ptr(info[0]), 4);
    bgfx::setUniform(_uRows, glm::value_ptr(rows[0]), 12);
    bgfx::setTexture(9, _sShadow, bgfx::getTexture(_fb, 0));
}

} // namespace cesium_bgfx
