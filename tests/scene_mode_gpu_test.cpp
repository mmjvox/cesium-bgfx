// Scene modes on bgfx's no-op backend (no window, no GPU): every kind of draw
// (tiles' and standalone models' map streams, vector chunks, paths, particles)
// submits in 3D, Columbus view, 2D (once per visible copy of the world) and
// half way through a morph, and every bgfx resource is freed again.
#include "EntityRenderer.h"

#include <cesium_bgfx/BgfxContext.h>
#include <cesium_bgfx/BgfxPrepareRendererResources.h>
#include <cesium_bgfx/EntityManager.h>
#include <cesium_bgfx/SampledPositionProperty.h>
#include <cesium_bgfx/SceneMorph.h>
#include <cesium_bgfx/SceneView.h>
#include <cesium_bgfx/ThreadPoolTaskProcessor.h>
#include <cesium_bgfx/Window.h>

#include <CesiumAsync/AsyncSystem.h>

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
    uint16_t vertexBuffers, indexBuffers, textures, uniforms, programs;
    bool operator==(const Counts&) const = default;
};

Counts counts() {
    bgfx::frame();
    bgfx::frame();
    const bgfx::Stats* s = bgfx::getStats();
    return {s->numVertexBuffers, s->numIndexBuffers, s->numTextures, s->numUniforms, s->numPrograms};
}

std::string describe(const Counts& c) {
    return "vb=" + std::to_string(c.vertexBuffers) + " ib=" + std::to_string(c.indexBuffers) +
           " tex=" + std::to_string(c.textures) + " uniforms=" + std::to_string(c.uniforms);
}

// A binary glTF with one 10 m triangle.
void writeTriangleGlb(const std::string& path) {
    std::string json =
        R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
        R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],"buffers":[{"byteLength":42}],)"
        R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36,"target":34962},{"buffer":0,"byteOffset":36,"byteLength":6,"target":34963}],)"
        R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[10,10,0]},)"
        R"({"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}]})";
    while (json.size() % 4 != 0) {
        json += ' ';
    }
    const float positions[9] = {0, 0, 0, 10, 0, 0, 0, 10, 0};
    const uint16_t indices[3] = {0, 1, 2};
    std::string bin(44, '\0');
    std::memcpy(bin.data(), positions, sizeof(positions));
    std::memcpy(bin.data() + 36, indices, sizeof(indices));
    const auto u32 = [](uint32_t v) { return std::string(reinterpret_cast<const char*>(&v), 4); };
    std::string out = "glTF" + u32(2) + u32(static_cast<uint32_t>(12 + 8 + json.size() + 8 + bin.size()));
    out += u32(static_cast<uint32_t>(json.size())) + "JSON" + json;
    out += u32(static_cast<uint32_t>(bin.size())) + std::string("BIN\0", 4) + bin;
    std::ofstream(path, std::ios::binary) << out;
}

Entity base(const std::string& id, double lon, double lat) {
    Entity e;
    e.id             = id;
    e.name           = id;
    e.position.value = {lon, lat, 0.0};
    return e;
}

SceneView sceneFor(SceneMode mode, const GlobeCamera& camera, const MapProjection& projection) {
    SceneView scene;
    scene.mode        = mode;
    scene.projection  = projection;
    scene.globeBlend  = SceneMorph::globeBlendOf(mode);
    scene.heightScale = SceneMorph::heightScaleOf(mode);
    scene.eyeEcef     = camera.getPositionEcef();
    scene.eyeMap      = camera.getMapPose().position;
    scene.nearPlane   = scene.showsMap() ? camera.getMapNearPlane() : camera.getNearPlane();
    return scene;
}

} // namespace

int main(int argc, char** argv) {
    const std::string glbPath = (argc > 1 ? std::string(argv[1]) : std::string(".")) + "/scene_mode_gpu_test_triangle.glb";
    writeTriangleGlb(glbPath);

    GlobeViewerConfig config;
    config.hardware.rendererType = bgfx::RendererType::Noop;
    config.display.vsync         = false;
    StubWindow window;
    BgfxContext context;
    if (!context.init(config, window)) {
        std::fprintf(stderr, "bgfx (noop) failed to initialize\n");
        return 1;
    }

    auto taskProcessor = std::make_shared<ThreadPoolTaskProcessor>(1);
    CesiumAsync::AsyncSystem async(taskProcessor);
    const MapProjection projection(MapProjectionType::WebMercator);
    BgfxPrepareRendererResources prepare;
    prepare.setMapProjection(projection);
    prepare.initGpuResources();
    check(prepare.mapProjection().type() == MapProjectionType::WebMercator, "the preparer keeps the projection");
    const Counts baseline = counts();

    GlobeCamera camera;
    camera.setMapProjection(projection);
    camera.setTarget(10.0, 20.0, 0.0, 3000.0, 0.0, -60.0);

    {
        EntityRenderer renderer;
        check(renderer.init(context, prepare, async, ""), "renderer initializes");
        EntityManager manager;

        Entity line = base("line", 10.0, 20.0);
        PolylineGraphics pl;
        pl.positions  = {{10.0, 20.0, 0}, {10.01, 20.0, 0}, {10.01, 20.01, 0}};
        pl.heightMode = HeightMode::Absolute;
        line.polyline = pl;

        Entity area = base("area", 10.0, 20.0);
        PolygonGraphics pg;
        pg.rings      = {{{10.0, 20.0, 5}, {10.01, 20.0, 5}, {10.01, 20.01, 5}, {10.0, 20.01, 5}}};
        pg.heightMode = HeightMode::Absolute;
        area.polygon  = pg;

        Entity marker = base("marker", 10.0, 20.0);
        marker.billboard             = BillboardGraphics{};
        marker.billboard->heightMode = HeightMode::Absolute;
        marker.label                 = LabelGraphics{};
        marker.label->text           = "Marker";
        marker.label->heightMode     = HeightMode::Absolute;

        Entity ship = base("ship", 10.002, 20.002);
        ModelGraphics mg;
        mg.uri        = glbPath;
        mg.heightMode = HeightMode::Absolute;
        ship.model    = mg;

        const JulianDate t0 = *JulianDate::parseIso8601("2024-01-01T00:00:00Z");
        auto track = std::make_shared<SampledPositionProperty>();
        track->addSampleCartographic(t0, {10.0, 20.0, 1000.0});
        track->addSampleCartographic(t0.addSeconds(100.0), {10.1, 20.0, 1000.0});
        Entity plane = base("plane", 10.0, 20.0);
        plane.positionProperty = track;
        PathGraphics path;
        path.trailTimeSeconds  = 60.0;
        path.leadTimeSeconds   = 30.0;
        path.resolutionSeconds = 10.0;
        plane.path = path;
        ParticleSystemGraphics smoke;
        smoke.emissionRate       = 50.0;
        smoke.lifetimeMaxSeconds = 3.0;
        plane.particleSystem     = smoke;

        manager.addEntities({line, area, marker, ship, plane});
        const auto sampler = [](double, double) -> std::optional<double> { return 0.0; };
        const auto frame   = [&](const SceneView& scene) {
            renderer.setTime(t0.addSeconds(50.0), 0.0);
            renderer.update(manager, sampler, 1);
            renderer.render(2, camera, 800, 600, 800, 600, scene);
            bgfx::frame();
        };

        const SceneView globe = sceneFor(SceneMode::Scene3D, camera, projection);
        frame(globe);
        frame(globe);
        check(renderer.stats().entities == 5 && renderer.stats().pending == 0, "all entities built");
        const uint32_t globeDraws = renderer.stats().drawCalls;
        check(globeDraws >= 7 && renderer.stats().paths == 1 && renderer.stats().particleSystems == 1,
              "3D: draws, a path and a particle system: " + std::to_string(globeDraws));
        check(renderer.modelCount() == 1, "model prepared");

        // The model's primitive has a map stream, placed where the model is.
        {
            const BgfxTileRenderResources* model = renderer.modelsToDraw().empty() ? nullptr : renderer.modelsToDraw()[0];
            check(model && !model->primitives.empty() && bgfx::isValid(model->primitives[0].mapVbh),
                  "a standalone model has a map vertex buffer");
            if (model && !model->primitives.empty()) {
                const BgfxPrimitiveRenderResource& prim = model->primitives[0];
                const glm::dvec3 expected = projection.projectEcef(glm::dvec3(prim.modelToEcef[3]));
                check(std::abs(prim.mapOrigin.x - expected.x) < 1e-6 && std::abs(prim.mapOrigin.y - expected.y) < 1e-6,
                      "its map origin is the projected position of the model");
            }
        }

        const SceneView columbus = sceneFor(SceneMode::ColumbusView, camera, projection);
        frame(columbus);
        check(renderer.stats().drawCalls == globeDraws, "Columbus view draws what the globe does: " +
                                                            std::to_string(renderer.stats().drawCalls) + " vs " + std::to_string(globeDraws));

        SceneView flat = sceneFor(SceneMode::Scene2D, camera, projection);
        frame(flat);
        check(renderer.stats().drawCalls == globeDraws, "2D with one world: the same draws");
        flat.wrapOffsets = {-projection.worldWidth(), 0.0, projection.worldWidth()};
        frame(flat);
        check(renderer.stats().drawCalls == 3 * globeDraws, "2D with three visible worlds: three times the draws: " +
                                                                std::to_string(renderer.stats().drawCalls));
        check(renderer.stats().paths == 1 && renderer.stats().particleSystems == 1, "paths and particles are drawn on the map too");

        SceneView morphing = sceneFor(SceneMode::ColumbusView, camera, projection);
        morphing.globeBlend  = 0.5;
        morphing.heightScale = 0.5;
        frame(morphing);
        check(renderer.stats().drawCalls == globeDraws, "half way through a morph: the same draws");

        SceneView exaggerated = columbus;
        exaggerated.exaggeration = 4.0;
        exaggerated.exaggerationRelativeHeight = 100.0;
        frame(exaggerated);
        check(renderer.stats().drawCalls == globeDraws, "exaggeration changes no draw");

        // Labels and billboards are tested for visibility on the map too.
        bool markerActive = false;
        for (const EntityPickShape& s : renderer.pickShapes()) {
            markerActive = markerActive || (s.id == "marker" && s.active);
        }
        check(markerActive, "a billboard in front of the 2D / Columbus camera is not hidden");

        // ---- Nothing leaks across modes ---------------------------------------------------------
        manager.clearEntities();
        frame(globe);
        frame(flat);
        frame(globe);
        const Counts after = counts();
        manager.addEntities({line});
        frame(columbus);
        manager.clearEntities();
        frame(columbus);
        check(counts() == after, "clearing entities frees every buffer, map streams included: " + describe(counts()) + " vs " + describe(after));
    }
    check(counts().vertexBuffers == baseline.vertexBuffers && counts().indexBuffers == baseline.indexBuffers,
          "the renderer's shutdown frees its buffers: " + describe(counts()) + " vs " + describe(baseline));

    prepare.shutdownGpuResources();
    context.shutdown();
    if (failures == 0) {
        std::printf("scene mode gpu tests passed\n");
    }
    return failures == 0 ? 0 : 1;
}
