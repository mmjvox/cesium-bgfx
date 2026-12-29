// Shadow maps, the post-processing chain, the sky / clouds and the ocean on bgfx's
// no-op backend: they initialize with every shader, run frames, survive a window
// resize and toggling, and free every framebuffer, texture, uniform and program.
#include "EffectsPlanner.h"
#include "OceanState.h"
#include "PostProcess.h"
#include "ShadowRenderer.h"

#include <cesium_bgfx/BgfxContext.h>
#include <cesium_bgfx/PostProcessStage.h>
#include <cesium_bgfx/SkyRenderer.h>
#include <cesium_bgfx/Window.h>

#include <cstdio>
#include <memory>
#include <string>

using namespace cesium_bgfx;

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

class StubWindow final : public Window {
public:
    NativeWindowHandle nativeHandle() const override {
        static int dummy = 0;
        return {NativeWindowHandle::Kind::Default, &dummy, nullptr};
    }
    WindowSize size() const override { return {800, 600, 800, 600}; }
    bool pumpEvents(InputController&) override { return true; }
};

struct Counts {
    uint16_t textures, uniforms, programs, frameBuffers;
    bool operator==(const Counts&) const = default;
};

Counts counts() {
    bgfx::frame();
    bgfx::frame();
    const bgfx::Stats* s = bgfx::getStats();
    return {s->numTextures, s->numUniforms, s->numPrograms, s->numFrameBuffers};
}

std::string describe(const Counts& c) {
    return "tex " + std::to_string(c.textures) + ", uniforms " + std::to_string(c.uniforms) + ", programs " +
           std::to_string(c.programs) + ", fb " + std::to_string(c.frameBuffers);
}

} // namespace

int main() {
    GlobeViewerConfig config;
    config.hardware.rendererType = bgfx::RendererType::Noop;
    config.display.vsync = false;
    StubWindow window;
    BgfxContext context;
    if (!context.init(config, window)) {
        std::fprintf(stderr, "bgfx (noop) failed to initialize\n");
        return 1;
    }
    const Counts baseline = counts();

    {
        ShadowRenderer shadows;
        PostProcess post;
        OceanState ocean;
        SkyRenderer sky;
        check(shadows.init(context), "the shadow renderer initializes (its shaders load)");
        check(post.init(context), "the post-processing chain initializes (all its shaders load)");
        check(ocean.init(), "the ocean uniforms are created");
        check(sky.init(context), "the sky renderer initializes (atmosphere and cloud shaders load)");

        GlobeViewerConfig cfg = config;
        cfg.shadows.enabled = true;
        cfg.postProcess.enabled = true;
        cfg.postProcess.ssao.enabled = true;
        cfg.atmosphere.physical = true;
        cfg.clouds.enabled = true;
        cfg.ocean.enabled = true;
        cfg.applyQualityPreset(QualityPreset::Ultra);

        auto nightVision = PostProcessStage::nightVision();
        auto edges = PostProcessStage::edgeDetection();
        const std::vector<std::shared_ptr<PostProcessStage>> stages = {nightVision, edges};
        const std::vector<bgfx::ViewId> sceneViews = {0, 1, 2, 4, SkyRenderer::kCloudView};

        const auto runFrame = [&](uint32_t width, uint32_t height, const EffectsPlan& plan) {
            for (const bgfx::ViewId v : sceneViews) {
                bgfx::setViewRect(v, 0, 0, static_cast<uint16_t>(width), static_cast<uint16_t>(height));
            }
            CascadeFitInput fit;
            fit.eyeEcef = {6378137.0 + 500.0, 0.0, 0.0};
            fit.forward = {0.0, 1.0, 0.0};
            fit.up = {1.0, 0.0, 0.0};
            fit.right = {0.0, 0.0, -1.0};
            fit.verticalFovRad = 1.0;
            fit.aspect = static_cast<double>(width) / height;
            fit.nearPlane = 1.0;
            fit.farPlane = 50000.0;
            fit.toSun = {0.5, 0.5, 0.7};
            fit.cascadeCount = plan.shadowCascades;
            fit.resolution = plan.shadowResolution;
            shadows.beginFrame(plan, cfg.shadows, fit);
            PostProcess::Frame frame;
            frame.width = width;
            frame.height = height;
            post.beginFrame(plan, cfg.postProcess, stages, frame, sceneViews, 0);
            bgfx::touch(0);
            for (uint32_t c = 0; shadows.active() && c < shadows.cascadeCount(); ++c) {
                bgfx::touch(ShadowRenderer::cascadeView(c));
            }
            post.endFrame();
            if (!post.active()) {
                post.releaseSceneViews(sceneViews);
            }
            bgfx::frame();
        };

        EffectsContext ctx;
        const EffectsPlan full = planEffects(cfg, ctx);
        check(full.shadows && full.postProcess && full.ssao, "the plan of an Ultra config has everything");
        runFrame(800, 600, full);
        check(shadows.supported() && post.supported(), "the no-op backend supports shadows and the HDR chain");
        check(shadows.active(), "shadows are active");
        check(post.active(), "the post-processing chain is active");
        check(post.frameBufferCount() >= 5, "the chain creates its targets: " + std::to_string(post.frameBufferCount()));
        check(shadows.frameBufferCount() == 1, "the shadow atlas is one framebuffer");
        check(post.hdrParams().x == 1.0f, "the shaders are told to write linear light");

        // Resize: the targets are recreated, none is left over.
        const size_t fbBefore = post.frameBufferCount();
        runFrame(1024, 768, full);
        check(post.frameBufferCount() == fbBefore, "a resize recreates the framebuffers, it does not add any");
        runFrame(1024, 768, full);
        runFrame(320, 200, full);

        // A smaller shadow resolution and fewer cascades recreate the atlas.
        EffectsPlan small = full;
        small.shadowCascades = 2;
        small.shadowResolution = 512;
        runFrame(320, 200, small);
        check(shadows.frameBufferCount() == 1 && shadows.cascadeCount() == 2, "the atlas follows the plan");

        // Everything off: the scene goes straight to the back buffer.
        runFrame(320, 200, EffectsPlan{});
        check(!post.active() && !shadows.active(), "nothing is drawn when the plan is empty");
        check(post.hdrParams().x == 0.0f, "LDR mode tells the shaders to tone map themselves");

        // Back on, then shut down while everything is alive.
        runFrame(640, 480, full);
        check(post.active() && shadows.active(), "effects come back");

        ocean.beginFrame(cfg.ocean, true, {6378137.0, 0.0, 0.0}, 3.0);
        check(ocean.enabled(), "the ocean is enabled for the frame");

        post.shutdown();
        shadows.shutdown();
        ocean.shutdown();
        post.shutdown();
        shadows.shutdown();
        ocean.shutdown();
        sky.shutdown();
        check(post.frameBufferCount() == 0 && shadows.frameBufferCount() == 0, "shutdown destroys every framebuffer");
    }

    const Counts after = counts();
    check(after == baseline, "every bgfx resource is freed (" + describe(after) + " / " + describe(baseline) + ")");

    context.shutdown();
    if (failures == 0) {
        std::printf("effects-gpu-test: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
