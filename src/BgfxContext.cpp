#include <cstdlib>
#include <cesium_bgfx/BgfxContext.h>

#include <cesium_bgfx/Window.h>

#include <bimg/bimg.h>
#include <bx/file.h>

#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <vector>

namespace cesium_bgfx {

namespace {

// Writes bgfx::requestScreenShot captures as PNG; everything else is default.
struct ScreenshotCallback final : public bgfx::CallbackI {
    void fatal(const char* filePath, uint16_t line, bgfx::Fatal::Enum, const char* str) override {
        std::fprintf(stderr, "[bgfx fatal] %s:%u %s\n", filePath, line, str);
        std::abort();
    }
    void traceVargs(const char*, uint16_t, const char*, va_list) override {}
    void screenShot(
        const char* filePath,
        uint32_t width,
        uint32_t height,
        uint32_t pitch,
        bgfx::TextureFormat::Enum format,
        const void* data,
        uint32_t /*size*/,
        bool yflip) override {
        bx::FileWriter writer;
        bx::Error err;
        if (!bx::open(&writer, filePath, false, &err)) {
            std::fprintf(stderr, "Screenshot: cannot open %s\n", filePath);
            return;
        }
        bimg::imageWritePng(
            &writer,
            width,
            height,
            pitch,
            data,
            static_cast<bimg::TextureFormat::Enum>(format),
            yflip,
            &err);
        bx::close(&writer);
        std::printf("Screenshot written: %s (%ux%u)\n", filePath, width, height);
    }
};

ScreenshotCallback gScreenshotCallback;
bgfx::FrameBufferHandle gOutput = BGFX_INVALID_HANDLE;

uint32_t msaaSwapChainFlag(uint32_t samples) {
    if (samples >= 16) return BGFX_SWAP_CHAIN_MSAA_X16;
    if (samples >= 8)  return BGFX_SWAP_CHAIN_MSAA_X8;
    if (samples >= 4)  return BGFX_SWAP_CHAIN_MSAA_X4;
    if (samples >= 2)  return BGFX_SWAP_CHAIN_MSAA_X2;
    return 0;
}

uint32_t msaaFramebufferCap(uint32_t samples) {
    if (samples >= 16) return BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER_MSAA_X16;
    if (samples >= 8)  return BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER_MSAA_X8;
    if (samples >= 4)  return BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER_MSAA_X4;
    if (samples >= 2)  return BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER_MSAA_X2;
    return 0;
}

// Highest sample count <= requested that both the colour and depth formats of
// the back buffer support as MSAA render targets.
uint32_t pickMsaaSamples(uint32_t requested, bgfx::TextureFormat::Enum depthFormat) {
    const bgfx::Caps* caps = bgfx::getCaps();
    for (uint32_t samples = 16; samples >= 2; samples >>= 1) {
        if (samples > requested) {
            continue;
        }
        const uint32_t cap = msaaFramebufferCap(samples);
        const bool colorOk =
            (caps->formats[bgfx::TextureFormat::BGRA8] & cap) != 0 ||
            (caps->formats[bgfx::TextureFormat::RGBA8] & cap) != 0;
        const bool depthOk = (caps->formats[depthFormat] & cap) != 0;
        if (colorOk && depthOk) {
            return samples;
        }
    }
    return 1;
}

// Whether the back buffer can use a 32-bit float depth buffer on the active
// backend. OpenGL is excluded: its default framebuffer is created by the window
// system, so bgfx cannot ask for a float depth buffer there.
// The float depth format for a window's back buffer. Metal attaches a depth-only format together
// with a separate Stencil8 texture, which some Metal drivers reject ("depth and stencil must have a
// combined pixel format"): there the combined D32FS8 (also 32-bit float depth) is used.
bgfx::TextureFormat::Enum windowFloatDepthFormat() {
    if (bgfx::getRendererType() == bgfx::RendererType::Metal) {
        const bgfx::Caps* caps = bgfx::getCaps();
        if ((caps->formats[bgfx::TextureFormat::D32FS8] & BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER) != 0) {
            return bgfx::TextureFormat::D32FS8;
        }
    }
    return bgfx::TextureFormat::D32F;
}

bool supportsFloatDepth() {
    switch (bgfx::getRendererType()) {
        case bgfx::RendererType::Vulkan:
        case bgfx::RendererType::Direct3D11:
        case bgfx::RendererType::Direct3D12:
        case bgfx::RendererType::Metal:
            break;
        default:
            return false;
    }
    const bgfx::Caps* caps = bgfx::getCaps();
    return (caps->formats[bgfx::TextureFormat::D32F] & BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER) != 0;
}

} // namespace

bgfx::FrameBufferHandle outputFrameBuffer() noexcept { return gOutput; }

BgfxContext::BgfxContext() : _shaderDirectory(CESIUM_BGFX_DEFAULT_SHADER_DIR) {
    // CESIUM_BGFX_SHADER_DIR overrides the compiled-in directory (e.g. an Android app
    // that unpacks its shaders from the APK at start-up).
    if (const char* dir = std::getenv("CESIUM_BGFX_SHADER_DIR"); dir && *dir) {
        _shaderDirectory = dir;
    }
}

BgfxContext::~BgfxContext() {
    shutdown();
}

bool BgfxContext::init(const GlobeViewerConfig& config, Window& window) {
    const DisplaySettings& display = config.display;
    const uint32_t msaaSamples = config.quality.msaaSamples;

    _resetFlags = 0;
    if (display.vsync) {
        _resetFlags |= BGFX_RESET_VSYNC;
    }
    if (config.quality.anisotropicFiltering) {
        _resetFlags |= BGFX_RESET_MAXANISOTROPY;
    }

    _window = &window;
    _display = display;

    const WindowSize size = window.size();
    _width = size.framebufferWidth > 0 ? size.framebufferWidth : (display.width > 0 ? display.width : 1920);
    _height = size.framebufferHeight > 0 ? size.framebufferHeight : (display.height > 0 ? display.height : 1080);

    // Run bgfx in single-threaded mode on the main thread to avoid
    // window-system thread affinity issues (especially with X11/OpenGL).
    bgfx::renderFrame();

    bgfx::Init init{};
    const NativeWindowHandle handle = window.nativeHandle();
    // No native window: render headless into an offscreen back buffer. bgfx
    // supports that on Vulkan (and trivially on Noop).
    _headless = handle.window == nullptr;
    init.type = config.hardware.rendererType;
    if (_headless) {
        if (init.type == bgfx::RendererType::Count) {
#if defined(__APPLE__)
            init.type = bgfx::RendererType::Metal;
#elif defined(_WIN32)
            init.type = bgfx::RendererType::Direct3D11;
#else
            init.type = bgfx::RendererType::Vulkan;
#endif
        }
        if (init.type == bgfx::RendererType::OpenGL || init.type == bgfx::RendererType::OpenGLES) {
            std::fprintf(stderr, "Headless rendering needs a renderer that can run without a window (not OpenGL).\n");
            _window = nullptr;
            return false;
        }
    }
    init.vendorId = config.hardware.gpuVendorId != 0 ? config.hardware.gpuVendorId : BGFX_PCI_ID_NONE;
    init.deviceId = config.hardware.gpuDeviceId;
    init.reset = _resetFlags;
    init.callback = &gScreenshotCallback;

    // Start from bgfx's own swap chain defaults (BGRA8 colour format, two back buffers): a blank
    // SwapChain{} has formatColor == Count, which the Direct3D 11 backend uses to index its format
    // table before it falls back to a supported one, so the window's swap chain fails to be created.
    _swapChain = init.swapChain;
    _swapChain.width = _headless ? 0 : _width;
    _swapChain.height = _headless ? 0 : _height;
    // A default-constructed SwapChain has no depth buffer, which silently turns
    // every depth test off. Ask for one explicitly. D24S8 works everywhere; it is
    // upgraded to D32F below, once the device capabilities are known.
    _swapChain.formatDepthStencil = bgfx::TextureFormat::D24S8;
    // Start at 4x, which every supported backend handles; raised after init
    // once the device capabilities are known.
    // (A headless device has no swap chain: the offscreen target is not multisampled.)
    _msaaSamples = _headless ? 1 : (msaaSamples >= 4 ? 4 : msaaSamples);
    _swapChain.flags = _headless ? 0 : msaaSwapChainFlag(_msaaSamples);

    init.platformData.type = handle.kind == NativeWindowHandle::Kind::Wayland
                                 ? bgfx::NativeWindowHandleType::Wayland
                                 : bgfx::NativeWindowHandleType::Default;
    _swapChain.ndt = handle.display;
    _swapChain.nwh = handle.window;
    init.swapChain = _swapChain;

    if (!bgfx::init(init)) {
        std::fprintf(stderr, "Failed to initialize bgfx.\n");
        _window = nullptr;
        return false;
    }

    _bgfxInitialized = true;

    // A headless request never degrades to the null renderer unless asked for: callers (and tests)
    // must see that there is no usable device.
    if (_headless && bgfx::getRendererType() == bgfx::RendererType::Noop && config.hardware.rendererType != bgfx::RendererType::Noop) {
        std::fprintf(stderr, "No usable renderer for headless rendering on this machine.\n");
        bgfx::shutdown();
        _bgfxInitialized = false;
        _window = nullptr;
        return false;
    }

    if (bgfx::getRendererType() == bgfx::RendererType::Noop && config.hardware.rendererType != bgfx::RendererType::Noop) {
        std::fprintf(stderr,
                     "Warning: no usable graphics device was found, so bgfx fell back to its null renderer: "
                     "nothing will be drawn. (On a virtual machine this usually means there is no GPU "
                     "acceleration: Metal, Vulkan or OpenGL are unavailable.)\n");
    }

    // Reversed-Z with a float depth buffer, unless that would cost MSAA samples.
    _reversedZ = false;
    if (_headless) {
        _swapChain.formatDepthStencil = supportsFloatDepth() ? bgfx::TextureFormat::D32F : bgfx::TextureFormat::D24S8;
        _reversedZ = _swapChain.formatDepthStencil == bgfx::TextureFormat::D32F;
        if (!createOutputTarget()) {
            std::fprintf(stderr, "Failed to create the offscreen render target.\n");
            bgfx::shutdown();
            _bgfxInitialized = false;
            _window = nullptr;
            return false;
        }
    } else {
        uint32_t bestMsaa = pickMsaaSamples(msaaSamples, bgfx::TextureFormat::D24S8);
        const bgfx::TextureFormat::Enum floatDepth = windowFloatDepthFormat();
        if (supportsFloatDepth() && pickMsaaSamples(msaaSamples, floatDepth) >= bestMsaa) {
            _swapChain.formatDepthStencil = floatDepth;
            bestMsaa = pickMsaaSamples(msaaSamples, floatDepth);
            _reversedZ = true;
        }
        if (bestMsaa != _msaaSamples || _reversedZ) {
            _msaaSamples = bestMsaa;
            _swapChain.flags = msaaSwapChainFlag(_msaaSamples);
            bgfx::reset(_resetFlags, &_swapChain);
        }
    }

    // The debug-text HUD cannot be drawn into the headless offscreen target on Qualcomm Adreno: the Vulkan
    // driver crashes creating its pipeline (vkCreateGraphicsPipelines). It works in a window.
    const bgfx::Caps* hudCaps = bgfx::getCaps();
    const bool hudCrashesDriver = _headless && hudCaps && hudCaps->vendorId == BGFX_PCI_ID_QUALCOMM;
    bgfx::setDebug(hudCrashesDriver ? BGFX_DEBUG_NONE : BGFX_DEBUG_TEXT);
    applyViewClear();
    bgfx::setViewRect(0, 0, 0, static_cast<uint16_t>(_width), static_cast<uint16_t>(_height));
    bgfx::setViewMode(0, bgfx::ViewMode::Sequential);
    if (_headless) {
        bgfx::setViewFrameBuffer(0, _output);
    }

    std::printf(
        "Initialized bgfx renderer: %s%s (%ux%u, %ux MSAA, max anisotropy, %s depth)\n",
        bgfx::getRendererName(bgfx::getRendererType()),
        _headless ? " [headless, offscreen target]" : "",
        _width,
        _height,
        _msaaSamples,
        _reversedZ ? "reversed-Z D32F" : "D24S8");

    return true;
}

void BgfxContext::applyViewClear() {
    bgfx::setViewClear(
        0,
        BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH,
        0x0b1020ff, // Deep space blue-black
        clearDepthFor(_reversedZ),
        0);
}

void BgfxContext::shutdown() {
    if (_bgfxInitialized) {
        destroyOutputTarget();
        bgfx::shutdown();
        _bgfxInitialized = false;
    }
    _window = nullptr;
}

void BgfxContext::applyDisplay(const DisplaySettings& d) {
    if (!_window) {
        _display = d;
        return;
    }
    if (d.vsync != _display.vsync) {
        if (d.vsync) {
            _resetFlags |= BGFX_RESET_VSYNC;
        } else {
            _resetFlags &= ~static_cast<uint32_t>(BGFX_RESET_VSYNC);
        }
        if (_bgfxInitialized && !_headless) {
            bgfx::reset(_resetFlags, &_swapChain);
            bgfx::setViewRect(0, 0, 0, static_cast<uint16_t>(_width), static_cast<uint16_t>(_height));
            bgfx::setViewMode(0, bgfx::ViewMode::Sequential);
        }
    }
    _window->applyDisplay(_display, d);
    _display = d;
    // The new framebuffer size is picked up by handleResizeIfNeeded().
}

void BgfxContext::reconfigure(uint32_t msaaSamples, bool anisotropicFiltering) {
    if (!_bgfxInitialized || _headless) {
        return;
    }
    _msaaSamples = pickMsaaSamples(msaaSamples, _swapChain.formatDepthStencil);
    _swapChain.flags = msaaSwapChainFlag(_msaaSamples);
    if (anisotropicFiltering) {
        _resetFlags |= BGFX_RESET_MAXANISOTROPY;
    } else {
        _resetFlags &= ~static_cast<uint32_t>(BGFX_RESET_MAXANISOTROPY);
    }
    bgfx::reset(_resetFlags, &_swapChain);
    bgfx::setViewRect(0, 0, 0, static_cast<uint16_t>(_width), static_cast<uint16_t>(_height));
    bgfx::setViewMode(0, bgfx::ViewMode::Sequential);
}

void BgfxContext::handleResizeIfNeeded() {
    if (!_window || !_bgfxInitialized) {
        return;
    }

    const WindowSize size = _window->size();
    if (size.framebufferWidth == 0 || size.framebufferHeight == 0) {
        return;
    }

    const uint32_t newWidth = size.framebufferWidth;
    const uint32_t newHeight = size.framebufferHeight;

    if (newWidth != _width || newHeight != _height) {
        _width = newWidth;
        _height = newHeight;
        if (_headless) {
            destroyOutputTarget();
            createOutputTarget();
            bgfx::setViewFrameBuffer(0, _output);
            bgfx::setViewRect(0, 0, 0, static_cast<uint16_t>(_width), static_cast<uint16_t>(_height));
            return;
        }
        _swapChain.width = _width;
        _swapChain.height = _height;
        bgfx::reset(_resetFlags, &_swapChain);
        bgfx::setViewRect(0, 0, 0, static_cast<uint16_t>(_width), static_cast<uint16_t>(_height));
        bgfx::setViewMode(0, bgfx::ViewMode::Sequential);
    }
}

BackendReport BgfxContext::backendReport() const {
    BackendReport r;
    if (!_bgfxInitialized) {
        r.supported = false;
        r.problems.push_back("bgfx is not initialised");
        return r;
    }
    const bgfx::Caps* caps = bgfx::getCaps();
    r.rendererType = bgfx::getRendererType();
    r.rendererName = bgfx::getRendererName(r.rendererType);
    r.homogeneousDepth = caps->homogeneousDepth;
    r.originBottomLeft = caps->originBottomLeft;
    r.maxTextureSamplers = caps->limits.maxTextureSamplers;
    r.maxTextureSize = caps->limits.maxTextureSize;
    r.maxFrameBufferAttachments = caps->limits.maxFBAttachments;
    const uint32_t rt = BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER;
    r.float32RenderTarget = (caps->formats[bgfx::TextureFormat::R32F] & rt) != 0;
    r.float32Depth = (caps->formats[bgfx::TextureFormat::D32F] & rt) != 0;
    if (r.rendererType == bgfx::RendererType::Noop) {
        return r; // draws nothing: nothing to require
    }
    const auto require = [&](bool ok, const char* what) {
        if (!ok) {
            r.supported = false;
            r.problems.emplace_back(what);
        }
    };
    require(r.maxTextureSamplers >= BackendReport::requiredSamplerSlots, "fewer than 16 texture sampler slots");
    require(r.maxFrameBufferAttachments >= 2, "fewer than 2 frame buffer attachments");
    require(r.maxTextureSize >= 4096, "maximum texture size below 4096");
    require((caps->formats[bgfx::TextureFormat::RGBA16F] & rt) != 0, "no RGBA16F render targets (HDR post-processing)");
    require((caps->formats[bgfx::TextureFormat::RGBA8] & rt) != 0 || (caps->formats[bgfx::TextureFormat::BGRA8] & rt) != 0,
            "no 8-bit colour render targets");
    // Optional: shadows and the viewshed degrade (they switch off) without R32F targets.
    return r;
}

bool BgfxContext::createOutputTarget() {
    const bgfx::Caps* caps = bgfx::getCaps();
    const uint64_t sampler = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    bgfx::TextureHandle textures[2] = {
        bgfx::createTexture2D(static_cast<uint16_t>(_width), static_cast<uint16_t>(_height), false, 1,
                              bgfx::TextureFormat::BGRA8, BGFX_TEXTURE_RT | sampler),
        bgfx::createTexture2D(static_cast<uint16_t>(_width), static_cast<uint16_t>(_height), false, 1,
                              _swapChain.formatDepthStencil, BGFX_TEXTURE_RT_WRITE_ONLY),
    };
    if (!bgfx::isValid(textures[0]) || !bgfx::isValid(textures[1])) {
        for (bgfx::TextureHandle t : textures) {
            if (bgfx::isValid(t)) {
                bgfx::destroy(t);
            }
        }
        return false;
    }
    _output = bgfx::createFrameBuffer(2, textures, true);
    if (!bgfx::isValid(_output)) {
        bgfx::destroy(textures[0]);
        bgfx::destroy(textures[1]);
        return false;
    }
    gOutput = _output;
    (void)caps;
    {
        _readback = bgfx::createTexture2D(static_cast<uint16_t>(_width), static_cast<uint16_t>(_height), false, 1,
                                          bgfx::TextureFormat::BGRA8,
                                          BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK | BGFX_SAMPLER_MIN_POINT |
                                              BGFX_SAMPLER_MAG_POINT | BGFX_SAMPLER_MIP_POINT);
    }
    return true;
}

void BgfxContext::destroyOutputTarget() {
    if (bgfx::isValid(_readback)) {
        bgfx::destroy(_readback);
        _readback = BGFX_INVALID_HANDLE;
    }
    if (bgfx::isValid(_output)) {
        bgfx::destroy(_output);
        _output = BGFX_INVALID_HANDLE;
    }
    gOutput = BGFX_INVALID_HANDLE;
    _captureFrame = 0;
}

void BgfxContext::requestCapture(const std::string& pngPath) {
    _capturePath = pngPath;
}

void BgfxContext::submitCapture() {
    if (_capturePath.empty() || !_bgfxInitialized) {
        return;
    }
    if (!_headless) {
        bgfx::requestScreenShot(BGFX_INVALID_HANDLE, _capturePath.c_str());
        _capturePath.clear();
        return;
    }
    if (!bgfx::isValid(_readback) || _captureFrame != 0) {
        if (!bgfx::isValid(_readback)) {
            std::fprintf(stderr, "Screenshot: this renderer cannot read back the offscreen target.\n");
            _capturePath.clear();
        }
        return;
    }
    constexpr bgfx::ViewId kBlitView = 100; // after every other view
    bgfx::TextureRegion dst, src;
    dst.init(_readback, 0, 0, static_cast<uint16_t>(_width), static_cast<uint16_t>(_height));
    src.init(bgfx::getTexture(_output, 0), 0, 0, static_cast<uint16_t>(_width), static_cast<uint16_t>(_height));
    bgfx::blit(kBlitView, dst, src);
    _captureData.assign(size_t(_width) * _height * 4, 0);
    bgfx::TextureRegion all;
    all.init(_readback, 0, 0, static_cast<uint16_t>(_width), static_cast<uint16_t>(_height));
    _captureFrame = bgfx::read(all, _captureData.data());
    _captureFile = _capturePath;
    _capturePath.clear();
}

void BgfxContext::finishFrame(uint32_t frameNumber) {
    if (_captureFrame == 0 || frameNumber < _captureFrame) {
        return;
    }
    bx::FileWriter writer;
    bx::Error err;
    if (!bx::open(&writer, _captureFile.c_str(), false, &err)) {
        std::fprintf(stderr, "Screenshot: cannot open %s\n", _captureFile.c_str());
    } else {
        bimg::imageWritePng(&writer, _width, _height, _width * 4, _captureData.data(), bimg::TextureFormat::BGRA8, false, &err);
        bx::close(&writer);
        std::printf("Screenshot written: %s (%ux%u)\n", _captureFile.c_str(), _width, _height);
    }
    _captureFrame = 0;
    _captureData.clear();
}

std::string BgfxContext::getShaderSubdir() const {
    switch (bgfx::getRendererType()) {
        case bgfx::RendererType::Direct3D11:
        case bgfx::RendererType::Direct3D12:
            return "dx11";
        case bgfx::RendererType::Metal:
            return "metal";
        case bgfx::RendererType::Vulkan:
            return "spirv";
        case bgfx::RendererType::OpenGL:
        case bgfx::RendererType::OpenGLES:
        default:
            return "glsl";
    }
}

bgfx::ShaderHandle BgfxContext::loadShader(const std::string& filePath) const {
    std::ifstream file(filePath, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        std::fprintf(stderr, "Failed to open shader binary: %s\n", filePath.c_str());
        return BGFX_INVALID_HANDLE;
    }

    const std::streamsize size = file.tellg();
    if (size <= 0) {
        std::fprintf(stderr, "Shader binary is empty: %s\n", filePath.c_str());
        return BGFX_INVALID_HANDLE;
    }

    file.seekg(0, std::ios::beg);
    const bgfx::Memory* mem = bgfx::alloc(static_cast<uint32_t>(size) + 1);
    if (!file.read(reinterpret_cast<char*>(mem->data), size)) {
        std::fprintf(stderr, "Failed to read shader binary: %s\n", filePath.c_str());
        return BGFX_INVALID_HANDLE;
    }
    mem->data[size] = '\0';

    bgfx::ShaderHandle handle = bgfx::createShader(mem);
    if (bgfx::isValid(handle)) {
        bgfx::setName(handle, filePath.c_str());
    }
    return handle;
}

bgfx::ProgramHandle BgfxContext::loadProgram(
    const std::string& vsName,
    const std::string& fsName) const {

    const std::string baseDir = _shaderDirectory + "/" + getShaderSubdir() + "/";
    bgfx::ShaderHandle vsh = loadShader(baseDir + vsName + ".bin");
    bgfx::ShaderHandle fsh = loadShader(baseDir + fsName + ".bin");

    if (!bgfx::isValid(vsh) || !bgfx::isValid(fsh)) {
        if (bgfx::isValid(vsh)) {
            bgfx::destroy(vsh);
        }
        if (bgfx::isValid(fsh)) {
            bgfx::destroy(fsh);
        }
        return BGFX_INVALID_HANDLE;
    }

    // destroyShaders = true so bgfx cleans up vsh/fsh when program is destroyed
    return bgfx::createProgram(vsh, fsh, true);
}

} // namespace cesium_bgfx
