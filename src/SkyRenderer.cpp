#include <cesium_bgfx/SkyRenderer.h>

#include <CesiumImage/ImageAsset.h>
#include <CesiumImage/ImageDecoder.h>

#include <glm/gtc/type_ptr.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <span>
#include <vector>

namespace cesium_bgfx {

namespace {

struct SkyVertex {
    float x, y, z;
};

// WGS84: the atmosphere lives in "scaled space", ECEF with z multiplied by a / b,
// where the Earth is a sphere of radius a (see shaders/atmosphere.sh).
constexpr double kEquatorialRadius = 6378137.0;
constexpr double kFlattening = 6378137.0 / 6356752.314245;

} // namespace

SkyRenderer::~SkyRenderer() {
    shutdown();
}

bool SkyRenderer::init(const BgfxContext& context) {
    _program = context.loadProgram("vs_sky", "fs_sky");
    if (!bgfx::isValid(_program)) {
        return false;
    }
    _cloudProgram = context.loadProgram("vs_sky", "fs_clouds"); // optional
    _reversedZ = context.isReversedZ();
    _depthTest = context.depthTestState();
    _homogeneousDepth = bgfx::getCaps()->homogeneousDepth;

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
    _uAtmoCam    = bgfx::createUniform("u_atmoCam",    bgfx::UniformType::Vec4);
    _uAtmoParams = bgfx::createUniform("u_atmoParams", bgfx::UniformType::Vec4);
    _uAtmoSun    = bgfx::createUniform("u_atmoSun",    bgfx::UniformType::Vec4);
    _uAtmoShell  = bgfx::createUniform("u_atmoShell",  bgfx::UniformType::Vec4);
    _uCloudA     = bgfx::createUniform("u_cloudA",     bgfx::UniformType::Vec4);
    _uCloudB     = bgfx::createUniform("u_cloudB",     bgfx::UniformType::Vec4);
    _uCloudC     = bgfx::createUniform("u_cloudC",     bgfx::UniformType::Vec4);
    _uCloudView  = bgfx::createUniform("u_cloudView",  bgfx::UniformType::Vec4);
    _uSurfaceFx  = bgfx::createUniform("u_surfaceFx",  bgfx::UniformType::Vec4);
    _uEyeEcef    = bgfx::createUniform("u_eyeEcef",    bgfx::UniformType::Vec4);
    _sCloudTex   = bgfx::createUniform("s_cloudTex",   bgfx::UniformType::Sampler);
    _sNightLights = bgfx::createUniform("s_texNightLights", bgfx::UniformType::Sampler);

    return bgfx::isValid(_vbh);
}

void SkyRenderer::destroyTexture(bgfx::TextureHandle& texture, std::string& path) {
    if (bgfx::isValid(texture)) {
        bgfx::destroy(texture);
        texture = BGFX_INVALID_HANDLE;
    }
    path.clear();
}

void SkyRenderer::shutdown() {
    auto destroyUniform = [](bgfx::UniformHandle& h) {
        if (bgfx::isValid(h)) {
            bgfx::destroy(h);
            h = BGFX_INVALID_HANDLE;
        }
    };
    for (bgfx::UniformHandle* u : {&_uSkyForward, &_uSkyRight, &_uSkyUp, &_uSkyLocalUp, &_uSkySunDir, &_uAtmoCam,
                                   &_uAtmoParams, &_uAtmoSun, &_uAtmoShell, &_uCloudA, &_uCloudB, &_uCloudC,
                                   &_uCloudView, &_uSurfaceFx, &_uEyeEcef, &_sCloudTex, &_sNightLights}) {
        destroyUniform(*u);
    }
    destroyTexture(_cloudTexture, _cloudTexturePath);
    destroyTexture(_nightLightsTexture, _nightLightsPath);

    if (bgfx::isValid(_vbh)) {
        bgfx::destroy(_vbh);
        _vbh = BGFX_INVALID_HANDLE;
    }
    for (bgfx::ProgramHandle* p : {&_program, &_cloudProgram}) {
        if (bgfx::isValid(*p)) {
            bgfx::destroy(*p);
            *p = BGFX_INVALID_HANDLE;
        }
    }
}

bgfx::TextureHandle SkyRenderer::loadEquirect(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::fprintf(stderr, "[Environment] Cannot read image '%s'\n", path.c_str());
        return BGFX_INVALID_HANDLE;
    }
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    auto decoded = CesiumImage::ImageDecoder::readImage(
        std::span<const std::byte>(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size()), {});
    const auto& image = decoded.pImage;
    if (!image || image->width <= 0 || image->height <= 0 || image->bytesPerChannel != 1 || image->channels < 1 ||
        image->channels > 4 || image->compressedPixelFormat != CesiumImage::GpuCompressedPixelFormat::NONE ||
        image->width > 16384 || image->height > 16384) {
        std::fprintf(stderr, "[Environment] Cannot use image '%s'\n", path.c_str());
        return BGFX_INVALID_HANDLE;
    }
    const size_t pixels = static_cast<size_t>(image->width) * static_cast<size_t>(image->height);
    const size_t channels = static_cast<size_t>(image->channels);
    const bgfx::Memory* memory = bgfx::alloc(static_cast<uint32_t>(pixels * 4));
    for (size_t i = 0; i < pixels; ++i) {
        const auto* src = reinterpret_cast<const uint8_t*>(image->pixelData.data()) + i * channels;
        uint8_t* dst = memory->data + i * 4;
        dst[0] = src[0];
        dst[1] = channels >= 3 ? src[1] : src[0];
        dst[2] = channels >= 3 ? src[2] : src[0];
        dst[3] = channels == 4 ? src[3] : (channels == 2 ? src[1] : 255);
    }
    // Wrap around the date line, clamp at the poles.
    return bgfx::createTexture2D(static_cast<uint16_t>(image->width), static_cast<uint16_t>(image->height), false, 1,
                                 bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_V_CLAMP, memory);
}

void SkyRenderer::setFrame(const AtmosphereFrame& frame, const GlobeCamera& camera, const glm::vec3& sunDirectionEcef) {
    const AtmosphereSettings& a = frame.atmosphere;
    const glm::dvec3 camera3 = camera.getPositionEcef();
    _eyeEcef = glm::vec4(static_cast<float>(camera3.x), static_cast<float>(camera3.y), static_cast<float>(camera3.z), 0.0f);
    _atmoCam = glm::vec4(static_cast<float>(camera3.x), static_cast<float>(camera3.y),
                         static_cast<float>(camera3.z * kFlattening), static_cast<float>(kEquatorialRadius));
    _atmoParams = glm::vec4(frame.physical ? 1.0f : 0.0f, a.rayleighScale, a.mieScale,
                            std::clamp(a.mieAnisotropy, -0.95f, 0.95f));
    _atmoSun = glm::vec4(glm::normalize(sunDirectionEcef), a.sunRadiance);
    _atmoShell = glm::vec4(static_cast<float>(std::max(a.thickness, 1000.0)), 0.0f, 0.0f, 0.0f);

    // Clouds.
    const CloudSettings& c = frame.cloudSettings;
    _clouds = frame.clouds && bgfx::isValid(_cloudProgram);
    if (frame.clouds && c.texturePath != _cloudTexturePath) {
        destroyTexture(_cloudTexture, _cloudTexturePath);
        _cloudTexturePath = c.texturePath;
        if (!c.texturePath.empty()) {
            _cloudTexture = loadEquirect(c.texturePath);
        }
    }
    const double wind = c.windSpeed * frame.cloudWindSeconds;
    // The pattern drifts along a fixed direction of the Earth-fixed frame.
    const glm::vec3 drift = glm::normalize(glm::vec3(-0.6f, 0.8f, 0.0f)) * static_cast<float>(std::fmod(wind, 4.0e6));
    const double feature = 12000.0 * std::max(c.scale, 0.05f);
    _cloudA = glm::vec4(_clouds ? 1.0f : 0.0f, std::clamp(c.coverage, 0.0f, 1.0f), static_cast<float>(c.altitude),
                        static_cast<float>(std::max(c.thickness, 100.0)));
    _cloudB = glm::vec4(drift, static_cast<float>(1.0 / feature));
    _cloudC = glm::vec4(std::clamp(c.opacity, 0.0f, 1.0f), bgfx::isValid(_cloudTexture) ? 1.0f : 0.0f,
                        (_clouds && frame.cloudShadows) ? 1.0f : 0.0f, 0.65f);

    // Night lights.
    const NightLightsSettings& n = frame.nightLightSettings;
    if (frame.nightLights && n.texturePath != _nightLightsPath) {
        destroyTexture(_nightLightsTexture, _nightLightsPath);
        _nightLightsPath = n.texturePath;
        if (!n.texturePath.empty()) {
            _nightLightsTexture = loadEquirect(n.texturePath);
        }
    }
    const bool lights = frame.nightLights && (bgfx::isValid(_nightLightsTexture) || n.texturePath.empty());
    _surfaceFx = glm::vec4(1.0f, lights ? 1.0f : 0.0f, n.intensity, bgfx::isValid(_nightLightsTexture) ? 0.0f : 1.0f);
}

void SkyRenderer::bindEnvironment(bgfx::TextureHandle whiteFallback, bool globeSurface) const {
    bgfx::setUniform(_uAtmoCam, glm::value_ptr(_atmoCam));
    bgfx::setUniform(_uAtmoParams, glm::value_ptr(_atmoParams));
    bgfx::setUniform(_uAtmoSun, glm::value_ptr(_atmoSun));
    bgfx::setUniform(_uAtmoShell, glm::value_ptr(_atmoShell));
    bgfx::setUniform(_uCloudA, glm::value_ptr(_cloudA));
    bgfx::setUniform(_uCloudB, glm::value_ptr(_cloudB));
    bgfx::setUniform(_uCloudC, glm::value_ptr(_cloudC));
    glm::vec4 surface = _surfaceFx;
    surface.x = globeSurface ? 1.0f : 0.0f;
    bgfx::setUniform(_uSurfaceFx, glm::value_ptr(surface));
    bgfx::setUniform(_uEyeEcef, glm::value_ptr(_eyeEcef));
    bgfx::setTexture(12, _sCloudTex, bgfx::isValid(_cloudTexture) ? _cloudTexture : whiteFallback);
    bgfx::setTexture(10, _sNightLights, bgfx::isValid(_nightLightsTexture) ? _nightLightsTexture : whiteFallback);
}

void SkyRenderer::setSkyUniforms(const GlobeCamera& camera, uint32_t viewportWidth, uint32_t viewportHeight,
                                 const glm::vec3& sunDirectionEcef) const {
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
    const glm::vec4 uSun(sunDirectionEcef, 0.0f);

    bgfx::setUniform(_uSkyForward, glm::value_ptr(uForward));
    bgfx::setUniform(_uSkyRight,   glm::value_ptr(uRight));
    bgfx::setUniform(_uSkyUp,      glm::value_ptr(uUp));
    bgfx::setUniform(_uSkyLocalUp, glm::value_ptr(uLocalUp));
    bgfx::setUniform(_uSkySunDir,  glm::value_ptr(uSun));
    bgfx::setUniform(_uAtmoCam, glm::value_ptr(_atmoCam));
    bgfx::setUniform(_uAtmoParams, glm::value_ptr(_atmoParams));
    bgfx::setUniform(_uAtmoSun, glm::value_ptr(_atmoSun));
    bgfx::setUniform(_uAtmoShell, glm::value_ptr(_atmoShell));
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
    setSkyUniforms(camera, viewportWidth, viewportHeight, sunDirectionEcef);
    bgfx::setVertexBuffer(0, _vbh);
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
    bgfx::submit(viewId, _program);
}

void SkyRenderer::renderClouds(
    bgfx::ViewId viewId,
    const GlobeCamera& camera,
    uint32_t viewportWidth,
    uint32_t viewportHeight) const {
    if (!_clouds || !bgfx::isValid(_cloudProgram) || !bgfx::isValid(_vbh)) {
        return;
    }
    setSkyUniforms(camera, viewportWidth, viewportHeight, glm::vec3(_atmoSun));
    bgfx::setUniform(_uCloudA, glm::value_ptr(_cloudA));
    bgfx::setUniform(_uCloudB, glm::value_ptr(_cloudB));
    bgfx::setUniform(_uCloudC, glm::value_ptr(_cloudC));
    const glm::vec4 view(_homogeneousDepth ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
    bgfx::setUniform(_uCloudView, glm::value_ptr(view));
    bgfx::TextureHandle none = BGFX_INVALID_HANDLE;
    bgfx::setTexture(12, _sCloudTex, bgfx::isValid(_cloudTexture) ? _cloudTexture : none);
    bgfx::setVertexBuffer(0, _vbh);
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | _depthTest | BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));
    bgfx::submit(viewId, _cloudProgram);
}

} // namespace cesium_bgfx
