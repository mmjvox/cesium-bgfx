// The advanced renderer (3D Tiles style lookup, clipping, imagery layer state,
// point clouds, eye-dome lighting, divider) on bgfx's no-op backend: it initializes
// with every shader, takes every kind of setting, submits point and tile draws and
// a full frame of post passes, and frees every bgfx resource again.
#include "AdvancedRenderer.h"

#include <cesium_bgfx/BgfxContext.h>
#include <cesium_bgfx/BgfxPrepareRendererResources.h>
#include <cesium_bgfx/ThreadPoolTaskProcessor.h>
#include <cesium_bgfx/Window.h>

#include <CesiumAsync/AsyncSystem.h>
#include <CesiumGltfReader/GltfReader.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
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
    uint16_t vertexBuffers, indexBuffers, textures, uniforms, programs, frameBuffers;
    bool operator==(const Counts&) const = default;
};

Counts counts() {
    bgfx::frame();
    bgfx::frame();
    const bgfx::Stats* s = bgfx::getStats();
    return {s->numVertexBuffers, s->numIndexBuffers, s->numTextures, s->numUniforms, s->numPrograms, s->numFrameBuffers};
}

// A binary glTF with 4 points (mode POINTS) or one triangle.
void writeGlb(const std::string& path, bool points) {
    std::string json = std::string(R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)") +
                       R"("meshes":[{"primitives":[{"attributes":{"POSITION":0})" + (points ? R"(,"mode":0)" : R"(,"indices":1)") +
                       R"(}]}],"buffers":[{"byteLength":)" + (points ? "48" : "42") + R"(}],)" +
                       R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":)" + (points ? "48" : "36") + R"(,"target":34962})" +
                       (points ? "" : R"(,{"buffer":0,"byteOffset":36,"byteLength":6,"target":34963})") + R"(],)" +
                       R"("accessors":[{"bufferView":0,"componentType":5126,"count":)" + (points ? "4" : "3") +
                       R"(,"type":"VEC3","min":[0,0,0],"max":[10,10,0]})" +
                       (points ? "" : R"(,{"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"})") + "]}";
    while (json.size() % 4 != 0) {
        json += ' ';
    }
    const float positions[12] = {0, 0, 0, 10, 0, 0, 0, 10, 0, 10, 10, 0};
    const uint16_t indices[3] = {0, 1, 2};
    std::string bin(points ? 48 : 44, '\0');
    std::memcpy(bin.data(), positions, points ? 48 : 36);
    if (!points) {
        std::memcpy(bin.data() + 36, indices, sizeof(indices));
    }
    const auto u32 = [](uint32_t v) { return std::string(reinterpret_cast<const char*>(&v), 4); };
    std::string out = "glTF" + u32(2) + u32(static_cast<uint32_t>(12 + 8 + json.size() + 8 + bin.size()));
    out += u32(static_cast<uint32_t>(json.size())) + "JSON" + json;
    out += u32(static_cast<uint32_t>(bin.size())) + std::string("BIN\0", 4) + bin;
    std::ofstream(path, std::ios::binary) << out;
}

BgfxTileRenderResources* loadModel(BgfxPrepareRendererResources& prepare, CesiumAsync::AsyncSystem& async,
                                   const std::string& path) {
    // Read through cesium-native's glTF reader via the standalone path used by entity models.
    std::ifstream in(path, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CesiumGltfReader::GltfReader reader;
    auto result = reader.readGltf(std::span<const std::byte>(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size()));
    if (!result.model) {
        return nullptr;
    }
    return prepare.prepareStandaloneModel(async, std::move(*result.model), glm::dmat4(1.0));
}

} // namespace

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? std::string(argv[1]) : std::string(".");
    writeGlb(dir + "/advanced_points.glb", true);
    writeGlb(dir + "/advanced_triangle.glb", false);

    GlobeViewerConfig config;
    config.hardware.rendererType = bgfx::RendererType::Noop;
    config.display.vsync = false;
    StubWindow window;
    BgfxContext context;
    if (!context.init(config, window)) {
        std::fprintf(stderr, "bgfx (noop) failed to initialize\n");
        return 1;
    }
    auto taskProcessor = std::make_shared<ThreadPoolTaskProcessor>(1);
    CesiumAsync::AsyncSystem async(taskProcessor);
    BgfxPrepareRendererResources prepare;
    prepare.initGpuResources();
    const Counts baseline = counts();

    BgfxTileRenderResources* points = loadModel(prepare, async, dir + "/advanced_points.glb");
    BgfxTileRenderResources* triangle = loadModel(prepare, async, dir + "/advanced_triangle.glb");
    check(points && points->primitives.size() == 1 && points->primitives[0].topology == PrimitiveTopology::PointList,
          "a POINTS primitive is prepared as a point list");
    check(triangle && triangle->primitives.size() == 1, "a triangle is prepared");
    if (points && !points->primitives.empty()) {
        check(points->primitives[0].pointSpacing > 0.5f && points->primitives[0].pointSpacing < 20.0f,
              "point spacing is estimated from the cloud: " + std::to_string(points->primitives[0].pointSpacing));
        check(points->primitives[0].featureCount == 0, "no property table, no feature cells");
    }

    {
        AdvancedRenderer renderer;
        check(renderer.init(context), "the advanced renderer initializes (all shaders load)");
        check(bgfx::isValid(renderer.pointProgram()), "point program loaded");
        check(!renderer.styleActive(), "no style by default");

        GlobeViewerConfig cfg = config;
        cfg.style.json = R"J({"color": "color('red')", "show": "${h} > 1", "pointSize": "4"})J";
        cfg.clipping.planes.planes = {ClippingPlane::fromPointNormal({0, 0, 0}, {0, 0, 1})};
        cfg.clipping.planes.edgeWidth = 2.0f;
        ClippingPolygon square;
        square.ring = {{10.0, 10.0}, {10.1, 10.0}, {10.1, 10.1}, {10.0, 10.1}};
        cfg.clipping.polygons.polygons = {square};
        cfg.imagery.layers.resize(2);
        cfg.imagery.layers[1].appearance.splitDirection = ImagerySplitDirection::Left;
        renderer.setConfig(cfg);
        check(renderer.styleActive(), "a valid style is active");

        renderer.setLayerAppearances({cfg.imagery.layers[0].appearance, cfg.imagery.layers[1].appearance});

        AdvancedFrame frame;
        frame.eyeEcef = {6378137.0 + 100.0, 0.0, 0.0};
        frame.width = 800;
        frame.height = 600;
        frame.verticalFovRad = 1.0;
        frame.windowWidth = 800;
        frame.homogeneousDepth = bgfx::getCaps()->homogeneousDepth;
        for (const bgfx::ViewId v : {AdvancedRenderer::kPointView, AdvancedRenderer::kEdlView}) {
            bgfx::setViewRect(v, 0, 0, 800, 600);
        }
        renderer.beginFrame(frame);
        check(renderer.dividerVisible(), "a split layer shows the divider");
        const bool edl = renderer.edlActive();

        glm::mat4 model(1.0f);
        if (points) {
            bgfx::setTransform(&model);
            bgfx::setVertexBuffer(0, points->primitives[0].vbh);
            bgfx::setVertexBuffer(1, points->primitives[0].mapVbh);
            renderer.bindPointState(points->primitives[0]);
            bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_Z | BGFX_STATE_PT_POINTS);
            bgfx::submit(renderer.pointView(0), renderer.pointProgram());
            renderer.notePointsDrawn();
        }
        if (triangle) {
            bgfx::setTransform(&model);
            bgfx::setVertexBuffer(0, triangle->primitives[0].vbh);
            bgfx::setVertexBuffer(1, triangle->primitives[0].mapVbh);
            bgfx::setIndexBuffer(triangle->primitives[0].ibh);
            renderer.bindTileState(*triangle, triangle->primitives[0], false, prepare.getFallbackWhiteTexture());
            bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_Z);
            bgfx::submit(0, BGFX_INVALID_HANDLE);
        }
        renderer.endFrame();
        bgfx::frame();
        if (edl) {
            check(bgfx::getStats()->numFrameBuffers >= 1, "eye-dome lighting renders into its own framebuffer");
        }

        // The divider can be dragged.
        check(renderer.onPointer(0, 400.0, 10.0), "pressing on the divider grabs it");
        check(renderer.onPointer(1, 600.0, 10.0) && std::fabs(renderer.splitPosition() - 0.75f) < 1e-4f, "dragging moves it");
        check(renderer.splitDirty() && !renderer.splitDirty(), "the move is reported once");
        check(renderer.onPointer(2, 600.0, 10.0), "releasing ends the drag");
        check(!renderer.onPointer(1, 100.0, 10.0), "moves outside a drag are not taken");
        check(!renderer.onPointer(0, 100.0, 10.0), "pressing elsewhere is not taken");

        // Settings change while running: a new style, removing the polygons and a smaller window.
        cfg.style.json = R"J({"color": "color('blue')"})J";
        cfg.clipping.polygons.polygons.clear();
        renderer.setConfig(cfg);
        cfg.style.json = "{ not json";
        renderer.setConfig(cfg);
        check(!renderer.styleActive(), "an invalid style is not applied");
        frame.width = 640;
        frame.height = 480;
        renderer.beginFrame(frame);
        renderer.endFrame();
        bgfx::frame();

        cfg.pointCloud.eyeDomeLighting.enabled = false;
        renderer.setConfig(cfg);
        renderer.beginFrame(frame);
        check(!renderer.edlActive(), "eye-dome lighting can be switched off");
        renderer.endFrame();
        bgfx::frame();

        renderer.shutdown();
    }

    BgfxPrepareRendererResources::freeStandaloneModel(points);
    BgfxPrepareRendererResources::freeStandaloneModel(triangle);
    const Counts after = counts();
    check(after == baseline, "every bgfx resource is freed (vb " + std::to_string(after.vertexBuffers) + "/" +
                                 std::to_string(baseline.vertexBuffers) + ", tex " + std::to_string(after.textures) + "/" +
                                 std::to_string(baseline.textures) + ", uniforms " + std::to_string(after.uniforms) + "/" +
                                 std::to_string(baseline.uniforms) + ", fb " + std::to_string(after.frameBuffers) + "/" +
                                 std::to_string(baseline.frameBuffers) + ")");

    prepare.shutdownGpuResources();
    context.shutdown();
    if (failures == 0) {
        std::printf("advanced-gpu-test: all checks passed\n");
        return 0;
    }
    std::fprintf(stderr, "advanced-gpu-test: %d failure(s)\n", failures);
    return 1;
}
