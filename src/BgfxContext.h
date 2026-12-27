#pragma once

#include <bgfx/bgfx.h>

#include <cstdint>
#include <string>

struct GLFWwindow;

namespace cesium_bgfx {

class BgfxContext {
public:
    BgfxContext() = default;
    ~BgfxContext();

    BgfxContext(const BgfxContext&) = delete;
    BgfxContext& operator=(const BgfxContext&) = delete;

    bool init(
        uint32_t width,
        uint32_t height,
        const std::string& title,
        bgfx::RendererType::Enum rendererType = bgfx::RendererType::Count,
        uint32_t msaaSamples = 16);

    void shutdown();

    void handleResizeIfNeeded();

    GLFWwindow* getWindow() const noexcept { return _window; }
    uint32_t getWidth() const noexcept { return _width; }
    uint32_t getHeight() const noexcept { return _height; }
    bool isInitialized() const noexcept { return _bgfxInitialized; }
    // Effective MSAA sample count of the back buffer (1 = off).
    uint32_t getMsaaSamples() const noexcept { return _msaaSamples; }

    // Loads compiled vertex & fragment shader pair from CESIUM_BGFX_SHADER_DIR
    // matching the active bgfx renderer backend.
    bgfx::ProgramHandle loadProgram(
        const std::string& vsName,
        const std::string& fsName) const;

private:
    bgfx::ShaderHandle loadShader(const std::string& filePath) const;
    std::string getShaderSubdir() const;

    GLFWwindow* _window = nullptr;
    uint32_t _width = 0;
    uint32_t _height = 0;
    // Device-global flags only. Per-surface flags such as MSAA live on
    // _swapChain.flags: bgfx::reset ignores them in its flags argument.
    uint32_t _resetFlags = BGFX_RESET_VSYNC | BGFX_RESET_MAXANISOTROPY;
    uint32_t _msaaSamples = 1;
    bgfx::SwapChain _swapChain{};
    bool _bgfxInitialized = false;
};

} // namespace cesium_bgfx
