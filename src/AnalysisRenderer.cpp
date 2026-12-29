#include "AnalysisRenderer.h"

#include <cesium_bgfx/VectorMath.h>

#include <glm/gtc/type_ptr.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace cesium_bgfx {

namespace {

constexpr double kPi = 3.14159265358979323846;

// Axes (right, up, forward) of the six cube faces: +x -x +y -y +z -z. Must match shaders/analysis.sh.
struct FaceAxes {
    glm::vec3 right, up, forward;
};
const FaceAxes kFaces[6] = {
    {{0, 1, 0}, {0, 0, 1}, {1, 0, 0}},   {{0, -1, 0}, {0, 0, 1}, {-1, 0, 0}}, {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
    {{1, 0, 0}, {0, 0, 1}, {0, -1, 0}},  {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}},   {{1, 0, 0}, {0, -1, 0}, {0, 0, -1}},
};

glm::vec4 rgb(const Color& c) {
    return glm::vec4(c.r, c.g, c.b, c.a);
}

} // namespace

std::vector<ColorRampStop> AnalysisRenderer::defaultRamp(TerrainShadingMode mode) {
    if (mode == TerrainShadingMode::Slope) {
        return {{0.0f, {0.10f, 0.65f, 0.20f}}, {10.0f, {0.75f, 0.85f, 0.20f}}, {25.0f, {0.98f, 0.75f, 0.15f}},
                {40.0f, {0.92f, 0.30f, 0.10f}}, {60.0f, {0.55f, 0.05f, 0.30f}}, {90.0f, {0.20f, 0.0f, 0.35f}}};
    }
    return {{0.0f, {0.10f, 0.30f, 0.70f}}, {100.0f, {0.15f, 0.65f, 0.30f}}, {500.0f, {0.85f, 0.85f, 0.25f}},
            {1500.0f, {0.75f, 0.40f, 0.15f}}, {3000.0f, {0.55f, 0.30f, 0.25f}}, {5000.0f, {1.0f, 1.0f, 1.0f}}};
}

bool AnalysisRenderer::init(BgfxContext& context) {
    _context = &context;
    _initialized = true;
    _program = context.loadProgram("vs_viewshed", "fs_viewshed");
    _sViewshed = bgfx::createUniform("s_viewshed", bgfx::UniformType::Sampler);
    _uMode = bgfx::createUniform("u_anMode", bgfx::UniformType::Vec4);
    _uMisc = bgfx::createUniform("u_anMisc", bgfx::UniformType::Vec4);
    _uEye = bgfx::createUniform("u_anEye", bgfx::UniformType::Vec4);
    _uContour = bgfx::createUniform("u_anContour", bgfx::UniformType::Vec4);
    _uRamp = bgfx::createUniform("u_anRamp", bgfx::UniformType::Vec4, 8);
    _uVsParams = bgfx::createUniform("u_vsParams", bgfx::UniformType::Vec4);
    _uVsObs = bgfx::createUniform("u_vsObs", bgfx::UniformType::Vec4);
    _uVsBias = bgfx::createUniform("u_vsBias", bgfx::UniformType::Vec4);
    _uVsAxes = bgfx::createUniform("u_vsAxes", bgfx::UniformType::Vec4, 3);
    _uVsVisible = bgfx::createUniform("u_vsVisible", bgfx::UniformType::Vec4);
    _uVsOccluded = bgfx::createUniform("u_vsOccluded", bgfx::UniformType::Vec4);
    _uCasterRows = bgfx::createUniform("u_vsCasterRows", bgfx::UniformType::Vec4, 3);
    _uCasterParams = bgfx::createUniform("u_vsCasterParams", bgfx::UniformType::Vec4);
    return true;
}

void AnalysisRenderer::destroyTarget() {
    if (bgfx::isValid(_fb)) {
        bgfx::destroy(_fb);
        _fb = BGFX_INVALID_HANDLE;
    }
    _resolution = 0;
}

void AnalysisRenderer::shutdown() {
    if (!_initialized) {
        return;
    }
    destroyTarget();
    for (bgfx::UniformHandle* u : {&_sViewshed, &_uMode, &_uMisc, &_uEye, &_uContour, &_uRamp, &_uVsParams, &_uVsObs,
                                   &_uVsBias, &_uVsAxes, &_uVsVisible, &_uVsOccluded, &_uCasterRows, &_uCasterParams}) {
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
    _viewshedActive = false;
}

bool AnalysisRenderer::beginFrame(const glm::dvec3& eyeEcef, const std::optional<glm::dvec3>& observerEcef) {
    _viewshedActive = false;
    _eye = eyeEcef;
    const LonLatHeight eye = vectormath::fromEcef(eyeEcef);
    _cameraHeight = eye.heightMeters;
    {
        // Gaussian radius of curvature at the camera's latitude.
        const double e2 = 0.00669437999014;
        const double s = std::sin(eye.latDeg * kPi / 180.0);
        const double w = std::sqrt(1.0 - e2 * s * s);
        const double n = 6378137.0 / w;
        const double m = 6378137.0 * (1.0 - e2) / (w * w * w);
        _radius = std::sqrt(m * n);
    }
    if (!_initialized || !_viewshed.enabled || !observerEcef || !bgfx::isValid(_program)) {
        return false;
    }
    const bgfx::Caps* caps = bgfx::getCaps();
    const uint32_t fbCap = BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER;
    if (!(caps->formats[bgfx::TextureFormat::R32F] & fbCap) || !(caps->formats[_context->getDepthFormat()] & fbCap)) {
        return false;
    }
    const uint32_t resolution = std::clamp<uint32_t>(
        std::min<uint32_t>(_viewshed.resolution, caps->limits.maxTextureSize / 6), 64, 4096);
    if (!bgfx::isValid(_fb) || resolution != _resolution) {
        destroyTarget();
        const uint64_t sampler = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_MIN_POINT |
                                 BGFX_SAMPLER_MAG_POINT | BGFX_SAMPLER_MIP_POINT;
        bgfx::TextureHandle textures[2] = {
            bgfx::createTexture2D(static_cast<uint16_t>(resolution * 6), static_cast<uint16_t>(resolution), false, 1,
                                  bgfx::TextureFormat::R32F, BGFX_TEXTURE_RT | sampler),
            bgfx::createTexture2D(static_cast<uint16_t>(resolution * 6), static_cast<uint16_t>(resolution), false, 1,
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
    }

    _observerRte = glm::vec3(*observerEcef - eyeEcef);
    // Looking direction in the observer's local east-north-up frame.
    const LonLatHeight o = vectormath::fromEcef(*observerEcef);
    const glm::dvec3 up = vectormath::surfaceNormal(o.lonDeg, o.latDeg);
    glm::dvec3 east = glm::cross(glm::dvec3(0, 0, 1), up);
    east = glm::length(east) > 1e-9 ? glm::normalize(east) : glm::dvec3(1, 0, 0);
    const glm::dvec3 north = glm::cross(up, east);
    const double h = _viewshed.headingDeg * kPi / 180.0, p = _viewshed.pitchDeg * kPi / 180.0;
    const glm::dvec3 forward = glm::normalize(std::cos(p) * (std::sin(h) * east + std::cos(h) * north) + std::sin(p) * up);
    glm::dvec3 right = glm::cross(forward, up);
    right = glm::length(right) > 1e-9 ? glm::normalize(right) : east;
    const glm::dvec3 camUp = glm::cross(right, forward);
    _axes[0] = glm::vec3(forward);
    _axes[1] = glm::vec3(right);
    _axes[2] = glm::vec3(camUp);
    _near = static_cast<float>(std::clamp(_viewshed.maxDistanceMeters * 1e-4, 0.5, 20.0));

    const uint16_t atlasW = static_cast<uint16_t>(_resolution * 6);
    const uint16_t res = static_cast<uint16_t>(_resolution);
    bgfx::setViewFrameBuffer(kClearView, _fb);
    bgfx::setViewRect(kClearView, 0, 0, atlasW, res);
    bgfx::setViewClear(kClearView, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0xffffffff, 1.0f, 0);
    bgfx::touch(kClearView);
    for (uint32_t i = 0; i < 6; ++i) {
        bgfx::setViewFrameBuffer(faceView(i), _fb);
        bgfx::setViewRect(faceView(i), static_cast<uint16_t>(i * _resolution), 0, res, res);
        bgfx::setViewClear(faceView(i), BGFX_CLEAR_NONE);
    }
    _viewshedActive = true;
    return true;
}

uint64_t AnalysisRenderer::casterState() const noexcept {
    // Both sides are drawn: the winding is mirrored on some faces.
    return BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS;
}

void AnalysisRenderer::bindCaster(uint32_t face) const {
    const FaceAxes& f = kFaces[std::min(face, 5u)];
    const glm::vec4 rows[3] = {glm::vec4(f.right, -glm::dot(f.right, _observerRte)),
                               glm::vec4(f.up, -glm::dot(f.up, _observerRte)),
                               glm::vec4(f.forward, -glm::dot(f.forward, _observerRte))};
    bgfx::setUniform(_uCasterRows, glm::value_ptr(rows[0]), 3);
    const glm::vec4 params(_near, static_cast<float>(_viewshed.maxDistanceMeters * 1.8),
                           bgfx::getCaps()->homogeneousDepth ? 1.0f : 0.0f, static_cast<float>(_viewshed.maxDistanceMeters));
    bgfx::setUniform(_uCasterParams, glm::value_ptr(params));
}

void AnalysisRenderer::bindReceiver(bgfx::TextureHandle whiteFallback, bool applies) const {
    glm::vec4 mode(0.0f), misc(0.0f), contour(0.0f);
    glm::vec4 ramp[8] = {};
    if (applies && terrainActive()) {
        const std::vector<ColorRampStop> stops =
            _terrain.ramp.empty() ? defaultRamp(_terrain.mode) : _terrain.ramp;
        const size_t count = std::min<size_t>(stops.size(), 8);
        for (size_t i = 0; i < count; ++i) {
            ramp[i] = glm::vec4(stops[i].color.r, stops[i].color.g, stops[i].color.b, stops[i].value);
        }
        mode = glm::vec4(static_cast<float>(static_cast<int>(_terrain.mode)), _terrain.opacity,
                         static_cast<float>(std::max(0.0, _terrain.contourIntervalMeters)),
                         static_cast<float>(std::max(0, _terrain.contourIndexEvery)));
        misc = glm::vec4(static_cast<float>(count), _terrain.contourWidthPixels, static_cast<float>(_cameraHeight),
                         static_cast<float>(_radius));
        contour = glm::vec4(_terrain.contourColor.r, _terrain.contourColor.g, _terrain.contourColor.b, 1.0f);
    }
    const glm::vec4 eye(glm::vec3(_eye), 0.0f);
    bgfx::setUniform(_uMode, glm::value_ptr(mode));
    bgfx::setUniform(_uMisc, glm::value_ptr(misc));
    bgfx::setUniform(_uEye, glm::value_ptr(eye));
    bgfx::setUniform(_uContour, glm::value_ptr(contour));
    bgfx::setUniform(_uRamp, glm::value_ptr(ramp[0]), 8);

    if (!(applies && _viewshedActive && bgfx::isValid(_fb))) {
        const glm::vec4 off(0.0f), far(0.0f, 1.0f, 0.0f, 0.0f);
        bgfx::setUniform(_uVsParams, glm::value_ptr(off));
        bgfx::setUniform(_uVsObs, glm::value_ptr(off));
        bgfx::setUniform(_uVsBias, glm::value_ptr(far));
        const glm::vec4 axes[3] = {glm::vec4(0, 0, 1, 0), glm::vec4(1, 0, 0, 0), glm::vec4(0, 1, 0, 0)};
        bgfx::setUniform(_uVsAxes, glm::value_ptr(axes[0]), 3);
        bgfx::setUniform(_uVsVisible, glm::value_ptr(off));
        bgfx::setUniform(_uVsOccluded, glm::value_ptr(off));
        bgfx::setTexture(13, _sViewshed, whiteFallback);
        return;
    }
    const ViewshedSettings& v = _viewshed;
    const glm::vec4 params(1.0f, static_cast<float>(v.maxDistanceMeters),
                           bgfx::getCaps()->originBottomLeft ? 0.0f : 1.0f, v.opacity);
    const glm::vec4 obs(_observerRte, v.biasFraction);
    const float halfH = v.horizontalFovDeg >= 359.9 ? 10.0f : static_cast<float>(v.horizontalFovDeg * kPi / 360.0);
    const float halfV = v.verticalFovDeg >= 179.9 ? 10.0f : static_cast<float>(v.verticalFovDeg * kPi / 360.0);
    const glm::vec4 bias(v.biasMeters, halfH, halfV, 1.0f / static_cast<float>(_resolution));
    const glm::vec4 axes[3] = {glm::vec4(_axes[0], 0.0f), glm::vec4(_axes[1], 0.0f), glm::vec4(_axes[2], 0.0f)};
    const glm::vec4 visible = rgb(v.visibleColor), occluded = rgb(v.occludedColor);
    bgfx::setUniform(_uVsParams, glm::value_ptr(params));
    bgfx::setUniform(_uVsObs, glm::value_ptr(obs));
    bgfx::setUniform(_uVsBias, glm::value_ptr(bias));
    bgfx::setUniform(_uVsAxes, glm::value_ptr(axes[0]), 3);
    bgfx::setUniform(_uVsVisible, glm::value_ptr(visible));
    bgfx::setUniform(_uVsOccluded, glm::value_ptr(occluded));
    bgfx::setTexture(13, _sViewshed, bgfx::getTexture(_fb, 0));
}

} // namespace cesium_bgfx
