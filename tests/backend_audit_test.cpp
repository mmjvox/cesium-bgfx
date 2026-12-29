// What the headless renderer reports, and that the backend conventions the shaders adapt to
// (clip depth range, texture origin) match the backend. Skips (77) without a headless-capable device.
#include <cesium_bgfx/BgfxContext.h>
#include <cesium_bgfx/OffscreenWindow.h>

#include <cstdio>

using namespace cesium_bgfx;

int main() {
    GlobeViewerConfig config;
    config.display.vsync = false;
    OffscreenWindow window(320, 200);
    BgfxContext context;
    if (!context.init(config, window)) {
        std::fprintf(stderr, "SKIP: no headless device\n");
        return 77;
    }
    int failures = 0;
    const auto check = [&](bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "FAIL: %s\n", what);
            ++failures;
        }
    };
    const BackendReport r = context.backendReport();
    std::printf("renderer %s: homogeneousDepth=%d originBottomLeft=%d samplers=%u maxTexture=%u attachments=%u R32F-RT=%d D32F=%d\n",
                r.rendererName.c_str(), r.homogeneousDepth, r.originBottomLeft, r.maxTextureSamplers, r.maxTextureSize,
                r.maxFrameBufferAttachments, r.float32RenderTarget, r.float32Depth);
    for (const std::string& p : r.problems) {
        std::fprintf(stderr, "problem: %s\n", p.c_str());
    }
    check(context.isHeadless(), "the context is headless");
    check(bgfx::isValid(context.outputTarget()), "an offscreen target exists");
    check(r.supported, "the backend meets the requirements");
    check(r.rendererType == bgfx::RendererType::Vulkan || r.rendererType == bgfx::RendererType::Metal ||
              r.rendererType == bgfx::RendererType::Direct3D11 || r.rendererType == bgfx::RendererType::Direct3D12,
          "headless uses Vulkan, Metal or Direct3D");
    // Vulkan: depth 0..1, origin top-left. The shaders and projections read these flags.
    check(!r.homogeneousDepth && !r.originBottomLeft, "Vulkan / Metal / Direct3D conventions (depth 0..1, origin top-left)");
    check(context.isReversedZ() == (context.getDepthFormat() == bgfx::TextureFormat::D32F), "reversed-Z follows the depth format");
    check(context.getWidth() == 320 && context.getHeight() == 200, "target size");
    window.resize(400, 240);
    context.handleResizeIfNeeded();
    check(context.getWidth() == 400 && bgfx::isValid(context.outputTarget()), "the target follows a resize");
    context.shutdown();
    std::printf(failures ? "backend_audit: FAILED\n" : "backend_audit: ok\n");
    return failures ? 1 : 0;
}
