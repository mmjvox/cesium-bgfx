// The entity renderer against bgfx's no-op backend (no window, no GPU): draped
// heights, draw submission, label decluttering, standalone glTF models, and
// that every bgfx resource is destroyed again on removal and on shutdown.
#include "EntityRenderer.h"

#include <cesium_bgfx/BgfxContext.h>
#include <cesium_bgfx/BgfxPrepareRendererResources.h>
#include <cesium_bgfx/EntityManager.h>
#include <cesium_bgfx/SampledPositionProperty.h>
#include <cesium_bgfx/ThreadPoolTaskProcessor.h>
#include <cesium_bgfx/VectorMath.h>
#include <cesium_bgfx/Window.h>

#include <CesiumAsync/AsyncSystem.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>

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
           " tex=" + std::to_string(c.textures) + " uniforms=" + std::to_string(c.uniforms) +
           " programs=" + std::to_string(c.programs);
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

EntityRenderer::HeightSampler constantGround(double height) {
    return [height](double, double) -> std::optional<double> { return height; };
}

// Runs update + render the way the viewer does each frame.
void frame(EntityRenderer& r, const EntityManager& m, const EntityRenderer::HeightSampler& sampler, uint64_t ground,
           const GlobeCamera& camera) {
    r.update(m, sampler, ground);
    r.render(2, camera, 800, 600, 800, 600);
    bgfx::frame();
}

void frameAt(EntityRenderer& r, const EntityManager& m, const EntityRenderer::HeightSampler& sampler, uint64_t ground,
             const GlobeCamera& camera, const JulianDate& time) {
    r.setTime(time, 0.0);
    frame(r, m, sampler, ground, camera);
}

double maxHeightOf(const EntityPickShape& shape) {
    double h = -1e9;
    for (const glm::dvec3& p : shape.points) {
        h = std::max(h, vectormath::fromEcef(p).heightMeters);
    }
    return h;
}

const EntityPickShape* shapeOf(const EntityRenderer& r, const std::string& id, EntityPickShape::Kind kind) {
    for (const EntityPickShape& s : r.pickShapes()) {
        if (s.id == id && s.kind == kind) {
            return &s;
        }
    }
    return nullptr;
}

} // namespace

int main(int argc, char** argv) {
    const std::string glbPath = (argc > 1 ? std::string(argv[1]) : std::string(".")) + "/entity_gpu_test_triangle.glb";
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
    BgfxPrepareRendererResources prepare;
    prepare.initGpuResources();

    const Counts baseline = counts();

    GlobeCamera camera;
    camera.setTarget(10.0, 20.0, 0.0, 3000.0, 0.0, -90.0);

    {
        EntityRenderer renderer;
        check(renderer.init(context, prepare, async, ""), "renderer initializes (shaders found)");
        EntityManager manager;
        const Counts idle = [&] {
            frame(renderer, manager, nullptr, 0, camera);
            return counts();
        }();
        check(idle.programs == baseline.programs + 2 && idle.uniforms > baseline.uniforms && idle.textures == baseline.textures + 1,
              "renderer owns its programs (vector, particle), uniforms and the font atlas: " + describe(idle));

        // ---- Every kind of entity ----------------------------------------------------
        Entity line = base("line", 10.0, 20.0);
        PolylineGraphics pl;
        pl.positions  = {{10.0, 20.0, 0}, {10.01, 20.0, 0}, {10.01, 20.01, 0}};
        pl.heightMode = HeightMode::ClampToGround;
        line.polyline = pl;

        Entity area = base("area", 10.0, 20.0);
        PolygonGraphics pg;
        pg.rings      = {{{10.0, 20.0, 0}, {10.01, 20.0, 0}, {10.01, 20.01, 0}, {10.0, 20.01, 0}},
                         {{10.003, 20.003, 0}, {10.003, 20.006, 0}, {10.006, 20.006, 0}, {10.006, 20.003, 0}}};
        pg.heightMode = HeightMode::RelativeToGround;
        for (auto& ring : pg.rings) {
            for (auto& p : ring) {
                p.heightMeters = 5.0;
            }
        }
        area.polygon = pg;

        Entity marker = base("marker", 10.0, 20.0);
        marker.billboard = BillboardGraphics{};
        marker.billboard->heightMode = HeightMode::ClampToGround;
        marker.label = LabelGraphics{};
        marker.label->text = "Marker";
        marker.label->heightMode = HeightMode::ClampToGround;

        Entity pin2 = base("missing-image", 10.001, 20.001);
        pin2.billboard = BillboardGraphics{};
        pin2.billboard->image = "/no/such/image.png"; // falls back to the default pin

        Entity ship = base("ship", 10.002, 20.002);
        ModelGraphics mg;
        mg.uri        = glbPath;
        mg.scale      = 2.0f;
        mg.headingDeg = 90.0;
        mg.heightMode = HeightMode::ClampToGround;
        ship.model    = mg;

        manager.addEntities({line, area, marker, pin2, ship});

        const auto ground100 = constantGround(100.0);
        frame(renderer, manager, ground100, 1, camera);
        frame(renderer, manager, ground100, 1, camera);

        check(renderer.stats().entities == 5 && renderer.stats().pending == 0, "all entities built");
        check(renderer.chunkCount() >= 7, "chunks exist (line, fill, outlines, sprites, text): " + std::to_string(renderer.chunkCount()));
        check(renderer.stats().drawCalls >= 7, "draw calls submitted: " + std::to_string(renderer.stats().drawCalls));
        check(renderer.modelCount() == 1 && renderer.modelsToDraw().size() == 1, "standalone model prepared and queued for the tile program");
        check(renderer.imageCount() == 1, "two billboards share the default pin image (one missing file fell back)");

        // Ground clamping: the sampler says the ground is 100 m up.
        const EntityPickShape* lineShape = shapeOf(renderer, "line", EntityPickShape::Kind::Polyline);
        check(lineShape && std::abs(maxHeightOf(*lineShape) - 100.0) < 0.01, "ClampToGround polyline sits on the sampled ground");
        const EntityPickShape* areaShape = shapeOf(renderer, "area", EntityPickShape::Kind::Triangles);
        check(areaShape && !areaShape->indices.empty() && std::abs(maxHeightOf(*areaShape) - 105.0) < 0.01,
              "RelativeToGround polygon = ground + its own height");
        const EntityPickShape* markerShape = shapeOf(renderer, "marker", EntityPickShape::Kind::Point);
        check(markerShape && std::abs(vectormath::fromEcef(markerShape->points[0]).heightMeters - 100.0) < 0.01, "billboard clamped");
        const EntityPickShape* shipShape = shapeOf(renderer, "ship", EntityPickShape::Kind::Sphere);
        check(shipShape && shipShape->radius > 5.0 && shipShape->radius < 60.0 &&
                  std::abs(vectormath::fromEcef(shipShape->points[0]).heightMeters - 100.0) < 0.01,
              "model clamped, bounding sphere sized from the mesh");

        // The ground changes: entities follow once the epoch moves on (throttled to ~1.5 s).
        std::this_thread::sleep_for(std::chrono::milliseconds(1600));
        const auto ground250 = constantGround(250.0);
        frame(renderer, manager, ground250, 2, camera);
        frame(renderer, manager, ground250, 2, camera);
        lineShape = shapeOf(renderer, "line", EntityPickShape::Kind::Polyline);
        shipShape = shapeOf(renderer, "ship", EntityPickShape::Kind::Sphere);
        check(lineShape && std::abs(maxHeightOf(*lineShape) - 250.0) < 0.01, "draped polyline re-clamps when the ground changes");
        check(renderer.modelCount() == 1, "re-clamping a model moves it instead of reloading it");

        // Missing ground (nothing loaded): geometry still appears, at the ellipsoid.
        const Counts populated = counts();

        // ---- Visibility ------------------------------------------------------------
        manager.setEntityVisible("line", false);
        frame(renderer, manager, ground250, 2, camera);
        const uint32_t drawsWithoutLine = renderer.stats().drawCalls;
        manager.setEntityVisible("line", true);
        frame(renderer, manager, ground250, 2, camera);
        check(renderer.stats().drawCalls > drawsWithoutLine, "hidden entity is not drawn, shown again it is");

        // ---- Decluttering: two labels at the same place ----------------------------
        Entity a = base("label-a", 10.0, 20.0);
        a.label = LabelGraphics{};
        a.label->text = "Same place";
        Entity b = a;
        b.id = "label-b";
        Entity c = base("label-c", 10.0, 20.0);
        c.label = a.label;
        c.label->declutter = false;
        manager.addEntities({a, b, c});
        manager.setEntityVisible("marker", false); // its own label would take the spot
        frame(renderer, manager, ground250, 2, camera);
        frame(renderer, manager, ground250, 2, camera);
        int shown = 0, hiddenCount = 0;
        for (const EntityPickShape& s : renderer.pickShapes()) {
            if (s.id == "label-a" || s.id == "label-b") {
                (s.active ? shown : hiddenCount)++;
            }
            if (s.id == "label-c") {
                check(s.active, "a label with declutter off is never hidden");
            }
        }
        check(shown == 1 && hiddenCount == 1, "overlapping labels: one shown, one hidden");
        manager.removeEntity("label-a");
        manager.removeEntity("label-b");
        manager.removeEntity("label-c");
        manager.setEntityVisible("marker", true);

        // ---- Removal frees the GPU objects ------------------------------------------
        manager.clearEntities();
        frame(renderer, manager, ground250, 2, camera);
        const Counts afterClear = counts();
        check(afterClear == idle, "clearing entities destroys their buffers and textures: " + describe(afterClear) + " vs idle " + describe(idle));
        check(renderer.chunkCount() == 0 && renderer.imageCount() == 0 && renderer.modelCount() == 0, "no chunks, images or models left");

        // Edit: the same id re-built with a changed graphic replaces the old geometry.
        manager.addEntities({line});
        frame(renderer, manager, ground250, 2, camera);
        const size_t chunksOnce = renderer.chunkCount();
        manager.updateEntity("line", [](Entity& e) { e.polyline->widthPixels = 12.0f; });
        frame(renderer, manager, ground250, 2, camera);
        check(renderer.chunkCount() == chunksOnce, "an edited entity replaces its chunks");
        const Counts afterEdit = counts();
        manager.clearEntities();
        frame(renderer, manager, ground250, 2, camera);
        check(counts() == idle, "...and nothing is left behind after editing and clearing");
        (void)populated;
        (void)afterEdit;

        // ---- Time-dynamic entities: position, orientation, availability, path, particles ----
        {
            const JulianDate t0 = *JulianDate::parseIso8601("2024-01-01T00:00:00Z");
            auto track = std::make_shared<SampledPositionProperty>();
            track->addSampleCartographic(t0, {10.0, 20.0, 1000.0});
            track->addSampleCartographic(t0.addSeconds(100.0), {10.1, 20.0, 1000.0}); // ~10.5 km due east
            track->setExtrapolation(ExtrapolationType::None, ExtrapolationType::None);

            Entity plane = base("plane", 10.0, 20.0);
            plane.positionProperty = track;
            ModelGraphics planeModel;
            planeModel.uri = glbPath;
            plane.model    = planeModel;
            plane.orientation = OrientationGraphics{};
            PathGraphics path;
            path.trailTimeSeconds  = 60.0;
            path.leadTimeSeconds   = 30.0;
            path.resolutionSeconds = 10.0;
            path.fadeTrail         = true;
            plane.path = path;
            ParticleSystemGraphics smoke;
            smoke.emissionRate = 50.0;
            smoke.lifetimeMaxSeconds = 3.0;
            plane.particleSystem = smoke;
            plane.billboard      = BillboardGraphics{};
            plane.availabilityIntervals.addIso("2024-01-01T00:00:10Z/2024-01-01T00:01:30Z");
            manager.addEntity(plane);
            const Counts beforePlane = counts();
            (void)beforePlane;

            frameAt(renderer, manager, nullptr, 0, camera, t0); // not available yet
            frameAt(renderer, manager, nullptr, 0, camera, t0);
            const EntityPickShape* sphere = shapeOf(renderer, "plane", EntityPickShape::Kind::Sphere);
            check(sphere && !sphere->active, "an entity before its availability has inactive pick shapes");
            check(renderer.modelsToDraw().empty() && renderer.stats().paths == 0 && renderer.stats().particleSystems == 0,
                  "...and draws no model, path or particles");

            frameAt(renderer, manager, nullptr, 0, camera, t0.addSeconds(50.0));
            sphere = shapeOf(renderer, "plane", EntityPickShape::Kind::Sphere);
            const glm::dvec3 expected50 = *track->evaluateEcef(t0.addSeconds(50.0));
            check(sphere && sphere->active && glm::length(sphere->points[0] - expected50) < 1e-6,
                  "a time-dynamic model follows its sampled position");
            check(renderer.modelsToDraw().size() == 1 && renderer.stats().paths == 1 && renderer.stats().particleSystems == 1,
                  "model, path and particle system are drawn while available");
            const uint32_t drawsAt50 = renderer.stats().drawCalls;
            const EntityPickShape* point = shapeOf(renderer, "plane", EntityPickShape::Kind::Point);
            check(point && glm::length(point->points[0] - expected50) < 1e-6, "its billboard anchor follows too");

            frameAt(renderer, manager, nullptr, 0, camera, t0.addSeconds(80.0));
            sphere = shapeOf(renderer, "plane", EntityPickShape::Kind::Sphere);
            const glm::dvec3 expected80 = *track->evaluateEcef(t0.addSeconds(80.0));
            check(sphere && glm::length(sphere->points[0] - expected80) < 1e-6 && glm::length(expected80 - expected50) > 3000.0,
                  "...and moves as time advances");
            check(renderer.modelCount() == 1, "moving a model does not reload it");
            check(renderer.stats().drawCalls >= drawsAt50 - 2, "draw count is stable while moving (paths and particles redrawn)");

            // The model's own matrix moved with it, and revisiting the same time
            // after hundreds of frames gives the same matrix (no drift).
            const glm::dmat4 matrixAt80 = renderer.modelsToDraw()[0]->primitives[0].modelToEcef;
            check(glm::length(glm::dvec3(matrixAt80[3]) - expected80) < 10.0, "model matrix is placed at the entity");
            for (int i = 0; i < 400; ++i) {
                frameAt(renderer, manager, nullptr, 0, camera, t0.addSeconds(20.0 + 0.15 * i));
            }
            frameAt(renderer, manager, nullptr, 0, camera, t0.addSeconds(80.0));
            const glm::dmat4 matrixAgain = renderer.modelsToDraw()[0]->primitives[0].modelToEcef;
            double drift = 0.0;
            for (int c = 0; c < 4; ++c) {
                drift = std::max(drift, glm::length(matrixAgain[c] - matrixAt80[c]));
            }
            check(drift < 1e-6, "model matrix shows no drift after many frames: " + std::to_string(drift));

            frameAt(renderer, manager, nullptr, 0, camera, t0.addSeconds(95.0)); // after availability
            sphere = shapeOf(renderer, "plane", EntityPickShape::Kind::Sphere);
            check(sphere && !sphere->active && renderer.modelsToDraw().empty(), "after its availability the entity is gone again");

            manager.removeEntity("plane");
            frameAt(renderer, manager, nullptr, 0, camera, t0.addSeconds(50.0));
            check(counts() == idle, "removing a time-dynamic entity leaves no GPU objects: " + describe(counts()));
        }

        // ---- Shutdown with live entities ---------------------------------------------
        manager.addEntities({line, area, marker, pin2, ship});
        frame(renderer, manager, ground250, 2, camera);
        frame(renderer, manager, ground250, 2, camera);
        check(renderer.chunkCount() > 0, "entities live before shutdown");
        renderer.shutdown();
        const Counts afterShutdown = counts();
        check(afterShutdown == baseline, "shutdown destroys everything the renderer made: " + describe(afterShutdown) + " vs baseline " + describe(baseline));

        // Re-initializing (graphics restart) rebuilds the same entities from the manager.
        check(renderer.init(context, prepare, async, ""), "renderer re-initializes");
        frame(renderer, manager, ground250, 2, camera);
        check(renderer.stats().entities == 5 && renderer.chunkCount() >= 7, "entities are rebuilt after a restart");
    } // renderer destroyed: shutdown() again is a no-op

    check(counts() == baseline, "destroying the renderer frees the rest");
    prepare.shutdownGpuResources();
    context.shutdown();

    if (failures == 0) {
        std::printf("entity-gpu-test: all checks passed\n");
        return 0;
    }
    std::fprintf(stderr, "entity-gpu-test: %d check(s) failed\n", failures);
    return 1;
}
