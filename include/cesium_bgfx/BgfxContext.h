#pragma once

#include <cesium_bgfx/GlobeViewerConfig.h>
#include <cesium_bgfx/Export.h>
#include <bgfx/bgfx.h>

#include <cstdint>
#include <string>
#include <utility>

struct GLFWwindow;

namespace cesium_bgfx {

class CESIUM_BGFX_API BgfxContext {
public:
    BgfxContext();
    ~BgfxContext();

    BgfxContext(const BgfxContext&) = delete;
    BgfxContext& operator=(const BgfxContext&) = delete;

    // Creates the window and initializes bgfx from the display, quality and
    // hardware sections of the config.
    bool init(const GlobeViewerConfig& config);

    void shutdown();

    void handleResizeIfNeeded();

    // Applies title, resizable, vsync, fullscreen, monitor and size to the
    // running window (maxFps is read by the caller's frame loop). The window
    // is not recreated.
    void applyDisplay(const DisplaySettings& display);

    // Changes MSAA (clamped to GPU support) and anisotropic filtering after
    // init. Resets the swap chain.
    void reconfigure(uint32_t msaaSamples, bool anisotropicFiltering);

    GLFWwindow* getWindow() const noexcept { return _window; }
    uint32_t getWidth() const noexcept { return _width; }
    uint32_t getHeight() const noexcept { return _height; }
    bool isInitialized() const noexcept { return _bgfxInitialized; }
    // Effective MSAA sample count of the back buffer (1 = off).
    uint32_t getMsaaSamples() const noexcept { return _msaaSamples; }

    // Directory holding the compiled shaders (one subdirectory per backend:
    // glsl, spirv, dx11, metal). Defaults to the directory the library was
    // built with; call before loadProgram() to relocate the shaders.
    void setShaderDirectory(std::string directory) { _shaderDirectory = std::move(directory); }
    const std::string& getShaderDirectory() const noexcept { return _shaderDirectory; }

    // Loads compiled vertex & fragment shader pair from the shader directory
    // matching the active bgfx renderer backend.
    bgfx::ProgramHandle loadProgram(
        const std::string& vsName,
        const std::string& fsName) const;

private:
    bgfx::ShaderHandle loadShader(const std::string& filePath) const;
    std::string getShaderSubdir() const;

    std::string _shaderDirectory;
    DisplaySettings _display{};
    int _windowedX = 100;
    int _windowedY = 100;
    GLFWwindow* _window = nullptr;
    uint32_t _width = 0;
    uint32_t _height = 0;
    // Device-global flags only. Per-surface flags such as MSAA live on
    // _swapChain.flags: bgfx::reset ignores them in its flags argument.
    uint32_t _resetFlags = 0;
    uint32_t _msaaSamples = 1;
    bgfx::SwapChain _swapChain{};
    bool _bgfxInitialized = false;
};

} // namespace cesium_bgfx
