#include "BgfxContext.h"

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

#include <cstdio>
#include <fstream>
#include <vector>

namespace cesium_bgfx {

namespace {

void glfwErrorCallback(int error, const char* description) {
    std::fprintf(stderr, "[GLFW Error %d] %s\n", error, description);
}

} // namespace

BgfxContext::~BgfxContext() {
    shutdown();
}

bool BgfxContext::init(
    uint32_t width,
    uint32_t height,
    const std::string& title,
    bgfx::RendererType::Enum rendererType) {

    glfwSetErrorCallback(glfwErrorCallback);

    if (!glfwInit()) {
        std::fprintf(stderr, "Failed to initialize GLFW.\n");
        return false;
    }

    // bgfx manages its own graphics context (OpenGL / Vulkan / Metal / D3D11).
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);

    _window = glfwCreateWindow(
        static_cast<int>(width),
        static_cast<int>(height),
        title.c_str(),
        nullptr,
        nullptr);
    if (!_window) {
        std::fprintf(stderr, "Failed to create GLFW window.\n");
        glfwTerminate();
        return false;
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
    init.type = rendererType;
    init.vendorId = BGFX_PCI_ID_NONE;
    init.reset = _resetFlags;

    _swapChain = bgfx::SwapChain{};
    _swapChain.width = _width;
    _swapChain.height = _height;
    // A default-constructed SwapChain has no depth buffer, which silently turns
    // every depth test off. Ask for one explicitly.
    _swapChain.formatDepthStencil = bgfx::TextureFormat::D24S8;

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
        "Initialized bgfx renderer: %s (%ux%u)\n",
        bgfx::getRendererName(bgfx::getRendererType()),
        _width,
        _height);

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

    const std::string baseDir = std::string(CESIUM_BGFX_SHADER_DIR) + "/" + getShaderSubdir() + "/";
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
