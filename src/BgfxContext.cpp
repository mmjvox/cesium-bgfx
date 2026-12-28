#include <cesium_bgfx/BgfxContext.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#elif defined(__APPLE__)
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3native.h>
#else
#define GLFW_EXPOSE_NATIVE_X11
#if defined(GLFW_VERSION_MINOR) && (GLFW_VERSION_MINOR >= 4)
#define GLFW_EXPOSE_NATIVE_WAYLAND
#endif
#include <GLFW/glfw3native.h>
#endif

#include <bimg/bimg.h>
#include <bx/file.h>

#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <vector>

namespace cesium_bgfx {

namespace {

void glfwErrorCallback(int error, const char* description) {
    std::fprintf(stderr, "[GLFW Error %d] %s\n", error, description);
}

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

// Wayland gives clients no window position.
void getWindowPos(GLFWwindow* window, int& x, int& y) {
#if defined(GLFW_VERSION_MINOR) && (GLFW_VERSION_MINOR >= 4)
    if (glfwGetPlatform() == GLFW_PLATFORM_WAYLAND) {
        return;
    }
#endif
    glfwGetWindowPos(window, &x, &y);
}

GLFWmonitor* pickMonitor(int32_t index) {
    int count = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&count);
    if (index >= 0 && index < count) {
        return monitors[index];
    }
    if (index >= 0) {
        std::fprintf(stderr, "Monitor %d not found; using the primary monitor.\n", index);
    }
    return glfwGetPrimaryMonitor();
}

} // namespace

BgfxContext::BgfxContext() : _shaderDirectory(CESIUM_BGFX_DEFAULT_SHADER_DIR) {}

BgfxContext::~BgfxContext() {
    shutdown();
}

bool BgfxContext::init(const GlobeViewerConfig& config) {
    const DisplaySettings& display = config.display;
    const uint32_t msaaSamples = config.quality.msaaSamples;
    uint32_t width = display.width;
    uint32_t height = display.height;

    _resetFlags = 0;
    if (display.vsync) {
        _resetFlags |= BGFX_RESET_VSYNC;
    }
    if (config.quality.anisotropicFiltering) {
        _resetFlags |= BGFX_RESET_MAXANISOTROPY;
    }

    glfwSetErrorCallback(glfwErrorCallback);

    if (!glfwInit()) {
        std::fprintf(stderr, "Failed to initialize GLFW.\n");
        return false;
    }

    // bgfx manages its own graphics context (OpenGL / Vulkan / Metal / D3D11).
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, display.resizable ? GLFW_TRUE : GLFW_FALSE);

    GLFWmonitor* monitor = nullptr;
    if (display.fullscreen) {
        monitor = pickMonitor(display.monitorIndex);
        if (monitor) {
            const GLFWvidmode* mode = glfwGetVideoMode(monitor);
            if (mode && (width == 0 || height == 0)) {
                width = static_cast<uint32_t>(mode->width);
                height = static_cast<uint32_t>(mode->height);
            }
            if (mode) {
                glfwWindowHint(GLFW_REFRESH_RATE, mode->refreshRate);
            }
        } else {
            std::fprintf(stderr, "No monitor available for fullscreen; using a window.\n");
        }
    }
    if (width == 0 || height == 0) {
        width = 1920;
        height = 1080;
    }

    _window = glfwCreateWindow(
        static_cast<int>(width),
        static_cast<int>(height),
        display.title.c_str(),
        monitor,
        nullptr);
    if (!_window) {
        std::fprintf(stderr, "Failed to create GLFW window.\n");
        glfwTerminate();
        return false;
    }

    _display = display;
    if (!display.fullscreen) {
        getWindowPos(_window, _windowedX, _windowedY);
    }

    int fbWidth = 0;
    int fbHeight = 0;
    glfwGetFramebufferSize(_window, &fbWidth, &fbHeight);
    _width = fbWidth > 0 ? static_cast<uint32_t>(fbWidth) : width;
    _height = fbHeight > 0 ? static_cast<uint32_t>(fbHeight) : height;

    // Run bgfx in single-threaded mode on the main thread to avoid
    // window-system thread affinity issues (especially with X11/OpenGL).
    bgfx::renderFrame();

    bgfx::Init init{};
    init.type = config.hardware.rendererType;
    init.vendorId = config.hardware.gpuVendorId != 0 ? config.hardware.gpuVendorId : BGFX_PCI_ID_NONE;
    init.deviceId = config.hardware.gpuDeviceId;
    init.reset = _resetFlags;
    init.callback = &gScreenshotCallback;

    _swapChain = bgfx::SwapChain{};
    _swapChain.width = _width;
    _swapChain.height = _height;
    // A default-constructed SwapChain has no depth buffer, which silently turns
    // every depth test off. Ask for one explicitly.
    _swapChain.formatDepthStencil = bgfx::TextureFormat::D24S8;
    // Start at 4x, which every supported backend handles; raised after init
    // once the device capabilities are known.
    _msaaSamples = msaaSamples >= 4 ? 4 : msaaSamples;
    _swapChain.flags = msaaSwapChainFlag(_msaaSamples);

#if defined(_WIN32)
    _swapChain.nwh = glfwGetWin32Window(_window);
#elif defined(__APPLE__)
    _swapChain.nwh = glfwGetCocoaWindow(_window);
#else
#if defined(GLFW_VERSION_MINOR) && (GLFW_VERSION_MINOR >= 4)
    if (glfwGetPlatform() == GLFW_PLATFORM_WAYLAND) {
        init.platformData.type = bgfx::NativeWindowHandleType::Wayland;
        _swapChain.ndt = glfwGetWaylandDisplay();
        _swapChain.nwh = glfwGetWaylandWindow(_window);
    } else
#endif
    {
        init.platformData.type = bgfx::NativeWindowHandleType::Default;
        _swapChain.ndt = glfwGetX11Display();
        _swapChain.nwh = reinterpret_cast<void*>(
            static_cast<uintptr_t>(glfwGetX11Window(_window)));
    }
#endif
    init.swapChain = _swapChain;

    if (!bgfx::init(init)) {
        std::fprintf(stderr, "Failed to initialize bgfx.\n");
        glfwDestroyWindow(_window);
        _window = nullptr;
        glfwTerminate();
        return false;
    }

    _bgfxInitialized = true;

    const uint32_t bestMsaa = pickMsaaSamples(msaaSamples, _swapChain.formatDepthStencil);
    if (bestMsaa != _msaaSamples) {
        _msaaSamples = bestMsaa;
        _swapChain.flags = msaaSwapChainFlag(_msaaSamples);
        bgfx::reset(_resetFlags, &_swapChain);
    }

    bgfx::setDebug(BGFX_DEBUG_TEXT);
    bgfx::setViewClear(
        0,
        BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH,
        0x0b1020ff, // Deep space blue-black
        1.0f,
        0);
    bgfx::setViewRect(0, 0, 0, static_cast<uint16_t>(_width), static_cast<uint16_t>(_height));
    bgfx::setViewMode(0, bgfx::ViewMode::Sequential);

    std::printf(
        "Initialized bgfx renderer: %s (%ux%u, %ux MSAA, max anisotropy)\n",
        bgfx::getRendererName(bgfx::getRendererType()),
        _width,
        _height,
        _msaaSamples);

    return true;
}

void BgfxContext::shutdown() {
    if (_bgfxInitialized) {
        bgfx::shutdown();
        _bgfxInitialized = false;
    }
    if (_window) {
        glfwDestroyWindow(_window);
        _window = nullptr;
        glfwTerminate();
    }
}

void BgfxContext::applyDisplay(const DisplaySettings& d) {
    if (!_window) {
        _display = d;
        return;
    }
    if (d.title != _display.title) {
        glfwSetWindowTitle(_window, d.title.c_str());
    }
    if (d.resizable != _display.resizable) {
        glfwSetWindowAttrib(_window, GLFW_RESIZABLE, d.resizable ? GLFW_TRUE : GLFW_FALSE);
    }
    if (d.vsync != _display.vsync) {
        if (d.vsync) {
            _resetFlags |= BGFX_RESET_VSYNC;
        } else {
            _resetFlags &= ~static_cast<uint32_t>(BGFX_RESET_VSYNC);
        }
        if (_bgfxInitialized) {
            bgfx::reset(_resetFlags, &_swapChain);
            bgfx::setViewRect(0, 0, 0, static_cast<uint16_t>(_width), static_cast<uint16_t>(_height));
            bgfx::setViewMode(0, bgfx::ViewMode::Sequential);
        }
    }

    const bool sizeChanged = d.width != _display.width || d.height != _display.height;
    const bool modeChanged =
        d.fullscreen != _display.fullscreen ||
        (d.fullscreen && (d.monitorIndex != _display.monitorIndex || sizeChanged)) ||
        (!d.fullscreen && sizeChanged);
    if (modeChanged) {
        if (d.fullscreen) {
            if (!_display.fullscreen) {
                getWindowPos(_window, _windowedX, _windowedY);
            }
            if (GLFWmonitor* monitor = pickMonitor(d.monitorIndex)) {
                const GLFWvidmode* mode = glfwGetVideoMode(monitor);
                const int w = d.width != 0 ? static_cast<int>(d.width) : (mode ? mode->width : 1920);
                const int h = d.height != 0 ? static_cast<int>(d.height) : (mode ? mode->height : 1080);
                glfwSetWindowMonitor(_window, monitor, 0, 0, w, h, mode ? mode->refreshRate : GLFW_DONT_CARE);
            }
        } else {
            const int w = d.width != 0 ? static_cast<int>(d.width) : 1920;
            const int h = d.height != 0 ? static_cast<int>(d.height) : 1080;
            if (_display.fullscreen) {
                glfwSetWindowMonitor(_window, nullptr, _windowedX, _windowedY, w, h, GLFW_DONT_CARE);
            } else {
                glfwSetWindowSize(_window, w, h);
            }
        }
    }
    _display = d;
    // The new framebuffer size is picked up by handleResizeIfNeeded().
}

void BgfxContext::reconfigure(uint32_t msaaSamples, bool anisotropicFiltering) {
    if (!_bgfxInitialized) {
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

    int fbWidth = 0;
    int fbHeight = 0;
    glfwGetFramebufferSize(_window, &fbWidth, &fbHeight);

    if (fbWidth <= 0 || fbHeight <= 0) {
        return;
    }

    const auto newWidth = static_cast<uint32_t>(fbWidth);
    const auto newHeight = static_cast<uint32_t>(fbHeight);

    if (newWidth != _width || newHeight != _height) {
        _width = newWidth;
        _height = newHeight;
        _swapChain.width = _width;
        _swapChain.height = _height;
        bgfx::reset(_resetFlags, &_swapChain);
        bgfx::setViewRect(0, 0, 0, static_cast<uint16_t>(_width), static_cast<uint16_t>(_height));
        bgfx::setViewMode(0, bgfx::ViewMode::Sequential);
    }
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
