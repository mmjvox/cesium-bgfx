#pragma once

#include <cesium_bgfx/GlobeViewerConfig.h>
#include <cesium_bgfx/Export.h>
#include <bgfx/bgfx.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace cesium_bgfx {

class Window;

/// The offscreen render target of a headless context (see OffscreenWindow), or an
/// invalid handle when drawing into a window. Every view that draws "to the screen"
/// uses it as its frame buffer.
CESIUM_BGFX_API bgfx::FrameBufferHandle outputFrameBuffer() noexcept;

/// What the active bgfx backend offers, as far as this library cares. The
/// conventions differ between backends and the renderers adapt to them (see
/// docs/BACKENDS.md): clip-space depth range, texture origin, and limits.
struct BackendReport {
    std::string rendererName;
    bgfx::RendererType::Enum rendererType = bgfx::RendererType::Noop;
    /// Clip-space depth runs -1..1 (OpenGL family) rather than 0..1 (D3D, Vulkan, Metal).
    bool homogeneousDepth = false;
    /// Texture / frame buffer origin is the bottom-left corner (OpenGL family).
    bool originBottomLeft = false;
    uint32_t maxTextureSamplers = 0;
    uint32_t maxTextureSize = 0;
    uint32_t maxFrameBufferAttachments = 0;
    /// R32F render targets (shadow cascades, viewshed cube).
    bool float32RenderTarget = false;
    /// D32F depth buffers (reversed-Z).
    bool float32Depth = false;
    /// The texture sampler slots the shaders use (0 .. requiredSamplerSlots - 1).
    static constexpr uint32_t requiredSamplerSlots = 16;
    /// True if every hard requirement is met; `problems` lists what is missing.
    bool supported = true;
    std::vector<std::string> problems;
};

class CESIUM_BGFX_API BgfxContext {
public:
    BgfxContext();
    ~BgfxContext();

    BgfxContext(const BgfxContext&) = delete;
    BgfxContext& operator=(const BgfxContext&) = delete;

    // Initializes bgfx to draw into `window` (which must outlive the context)
    // from the display, quality and hardware sections of the config.
    bool init(const GlobeViewerConfig& config, Window& window);

    void shutdown();

    void handleResizeIfNeeded();

    // Applies vsync here and passes title, resizable, fullscreen, monitor and
    // size on to the window (maxFps is read by the caller's frame loop).
    void applyDisplay(const DisplaySettings& display);

    // Changes MSAA (clamped to GPU support) and anisotropic filtering after
    // init. Resets the swap chain.
    void reconfigure(uint32_t msaaSamples, bool anisotropicFiltering);

    Window* getWindow() const noexcept { return _window; }
    uint32_t getWidth() const noexcept { return _width; }
    uint32_t getHeight() const noexcept { return _height; }
    bool isInitialized() const noexcept { return _bgfxInitialized; }
    // True when rendering into an offscreen back buffer (the window had no native handle).
    bool isHeadless() const noexcept { return _headless; }
    // Effective MSAA sample count of the back buffer (1 = off).
    uint32_t getMsaaSamples() const noexcept { return _msaaSamples; }

    // Depth format of the back buffer: D32F when the backend and GPU support it
    // (then depth is reversed), else D24S8.
    bgfx::TextureFormat::Enum getDepthFormat() const noexcept { return _swapChain.formatDepthStencil; }
    // True when depth is reversed: the projection maps near -> 1 and far -> 0
    // (see GlobeCamera::getProjectionMatrix), depth is cleared to 0 and the
    // depth test passes on greater values.
    bool isReversedZ() const noexcept { return _reversedZ; }
    // Depth test state flag for the active depth convention: "closer wins".
    // `inclusive` also passes equal depth (LEQUAL / GEQUAL).
    uint64_t depthTestState(bool inclusive = false) const noexcept {
        return depthTestStateFor(_reversedZ, inclusive);
    }
    static constexpr uint64_t depthTestStateFor(bool reversedZ, bool inclusive = false) noexcept {
        return reversedZ ? (inclusive ? BGFX_STATE_DEPTH_TEST_GEQUAL : BGFX_STATE_DEPTH_TEST_GREATER)
                         : (inclusive ? BGFX_STATE_DEPTH_TEST_LEQUAL : BGFX_STATE_DEPTH_TEST_LESS);
    }
    // Value the depth buffer is cleared to ("infinitely far").
    static constexpr float clearDepthFor(bool reversedZ) noexcept { return reversedZ ? 0.0f : 1.0f; }

    /// Capabilities of the active backend (after init()); see BackendReport.
    BackendReport backendReport() const;

    /// The offscreen render target when headless (isHeadless()), else invalid.
    bgfx::FrameBufferHandle outputTarget() const noexcept { return _output; }
    /// Writes the next completed frame to a PNG: the back buffer of a window
    /// (bgfx screenshot), or the offscreen target when headless. The file exists
    /// once finishFrame() has seen the frame that holds it.
    void requestCapture(const std::string& pngPath);
    /// Call just before bgfx::frame(): queues the read-back of a requested capture.
    void submitCapture();
    /// Call right after bgfx::frame() with its result: writes finished captures.
    void finishFrame(uint32_t frameNumber);
    /// A capture is waiting to be written.
    bool capturePending() const noexcept { return !_capturePath.empty() || _captureFrame != 0; }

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
    void applyViewClear();
    bool createOutputTarget();
    void destroyOutputTarget();
    bgfx::ShaderHandle loadShader(const std::string& filePath) const;
    std::string getShaderSubdir() const;

    std::string _shaderDirectory;
    DisplaySettings _display{};
    Window* _window = nullptr;
    uint32_t _width = 0;
    uint32_t _height = 0;
    // Device-global flags only. Per-surface flags such as MSAA live on
    // _swapChain.flags: bgfx::reset ignores them in its flags argument.
    uint32_t _resetFlags = 0;
    uint32_t _msaaSamples = 1;
    bgfx::SwapChain _swapChain{};
    bool _reversedZ = false;
    bool _bgfxInitialized = false;
    bool _headless = false;
    bgfx::FrameBufferHandle _output = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle _readback = BGFX_INVALID_HANDLE;
    std::string _capturePath;
    std::vector<uint8_t> _captureData;
    uint32_t _captureFrame = 0; // frame number that holds the read-back data (0 = none)
    std::string _captureFile;
};

} // namespace cesium_bgfx
