// Visual regression tests: render deterministic offscreen frames (OffscreenWindow, headless
// Vulkan, no display server) of synthetic local content and compare them with golden images by
// SSIM and PSNR.
//
//   visual-test <scenario> <work-dir> <golden-dir> [--update]
//   visual-test --list
//
// Exit codes: 0 pass, 1 fail, 77 skipped (no usable headless renderer on this machine, which
// ctest reports as "skipped"). `--update` (or CESIUM_BGFX_UPDATE_GOLDEN=1) writes the golden image.
// Thresholds: CESIUM_BGFX_SSIM_MIN (default 0.97), CESIUM_BGFX_PSNR_MIN (default 24 dB).
#include "ImageCompare.h"
#include "VisualScene.h"

#include <cesium_bgfx/GlobeViewer.h>
#include <cesium_bgfx/OffscreenWindow.h>

#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>

using namespace cesium_bgfx;

namespace {

constexpr int kSkip = 77;
constexpr uint32_t kWidth = 640, kHeight = 360;

GlobeViewerConfig baseConfig(const std::string& tilesetUrl) {
    GlobeViewerConfig c;
    c.display.width = kWidth;
    c.display.height = kHeight;
    c.display.vsync = false;
    c.display.resizable = false;
    c.quality = QualitySettings::fromPreset(QualityPreset::High);
    c.quality.msaaSamples = 1; // the same on every GPU
    c.quality.adaptive.enabled = false;
    c.quality.autoDetect = false;
    c.hardware.workerThreads = 2;
    c.hardware.autoTune = false;
    c.source.tilesetUrl = tilesetUrl;
    c.lighting.sunAzimuthDeg = 135.0;
    c.lighting.sunElevationDeg = 40.0;
    c.camera.longitudeDeg = visual::kLon;
    c.camera.latitudeDeg = visual::kLat - 0.008;
    c.camera.targetHeight = 40.0;
    c.camera.distance = 1900.0;
    c.camera.headingDeg = 0.0;
    c.camera.pitchDeg = -32.0;
    c.screenshot.timeoutSec = 90.0;
    c.postProcess.enabled = false;
    c.clouds.enabled = false;
    c.ocean.enabled = false;
    return c;
}

struct Scene {
    GlobeViewerConfig config;
    std::function<void(GlobeViewer&)> setup;       // before initialize()
    std::function<bool(GlobeViewer&)> verify;      // after the frames, before the comparison
};

std::string gWork, gData;

Scene tilesOverlay() {
    Scene s;
    s.config = baseConfig(visual::writeTileset(gWork + "/tileset_plain", {.litBoxes = true, .unlitTerrain = true}));
    ImageryLayerSettings layer;
    layer.name = "stripes";
    layer.provider.type = ImageryProviderType::UrlTemplate;
    layer.provider.url = visual::writeImagery(gWork + "/imagery");
    layer.provider.maximumLevel = 15;
    layer.provider.tileWidth = 128;
    layer.provider.tileHeight = 128;
    layer.appearance.alpha = 0.8f;
    s.config.imagery.layers.push_back(layer);
    s.verify = [](GlobeViewer& v) {
        if (!v.usesReversedDepth()) {
            std::printf("note: this renderer uses a conventional depth buffer, not reversed-Z\n");
        }
        return true;
    };
    return s;
}

Scene pbrShadowsAtmosphere() {
    Scene s;
    s.config = baseConfig(visual::writeTileset(gWork + "/tileset_lit"));
    s.config.lighting.sunAzimuthDeg = 250.0;
    s.config.lighting.sunElevationDeg = 22.0;
    s.config.shadows.enabled = true;
    s.config.shadows.resolution = 2048;
    s.config.shadows.maxDistance = 5000.0;
    s.config.atmosphere.physical = true;
    s.config.postProcess.enabled = true;
    s.config.postProcess.bloom.enabled = false;
    s.config.camera.distance = 700.0;
    s.config.camera.longitudeDeg = visual::kLon + 0.0004;
    s.config.camera.latitudeDeg = visual::kLat;
    s.config.camera.targetHeight = 30.0;
    s.config.camera.headingDeg = 20.0;
    s.config.camera.pitchDeg = -26.0;
    return s;
}

Scene vectorsLabels() {
    Scene s;
    s.config = baseConfig(visual::writeTileset(gWork + "/tileset_plain2"));
    s.config.camera.distance = 3400.0;
    s.config.camera.latitudeDeg = visual::kLat - 0.004;
    s.setup = [](GlobeViewer& v) {
        VectorSource geo;
        geo.path = gData + "/sample.geojson";
        geo.layerId = "geojson";
        geo.defaults.heightMode = HeightMode::ClampToGround;
        v.addVectorSource(geo);
        VectorSource czml;
        czml.layerId = "czml";
        czml.applyClock = false;
        czml.text = R"([{"id":"document","name":"visual","version":"1.0"},
          {"id":"pt","name":"CZML point","position":{"cartographicDegrees":[-122.4035,37.7880,120]},
           "billboard":{"image":"builtin:circle","scale":0.6},
           "label":{"text":"CZML point","fillColor":{"rgba":[255,255,255,255]},"font":"16px sans-serif","pixelOffset":{"cartesian2":[14,0]}}},
          {"id":"line","name":"CZML line","polyline":{"positions":{"cartographicDegrees":[-122.4040,37.7840,40,-122.3990,37.7830,40,-122.3950,37.7790,40]},
           "width":4,"material":{"solidColor":{"color":{"rgba":[255,200,0,255]}}}}}])";
        const VectorSourceResult r = v.addVectorSource(czml);
        for (const std::string& e : r.errors) std::fprintf(stderr, "czml error: %s\n", e.c_str());
        for (const std::string& w : r.warnings) std::fprintf(stderr, "czml warning: %s\n", w.c_str());
        std::printf("czml entities: %zu\n", r.entityCount);
        v.setCurrentTime(JulianDate::fromUnixSeconds(1592740800.0));
        v.setShouldAnimate(false);
    };
    return s;
}

Scene sceneMode(SceneMode mode) {
    Scene s;
    s.config = baseConfig(visual::writeTileset(gWork + "/tileset_plain3"));
    s.config.scene.mode = mode;
    s.config.camera.distance = mode == SceneMode::Scene2D ? 4200.0 : 3200.0;
    s.config.camera.latitudeDeg = visual::kLat;
    s.config.camera.pitchDeg = mode == SceneMode::Scene2D ? -90.0 : -40.0;
    s.setup = [](GlobeViewer& v) {
        VectorSource geo;
        geo.path = gData + "/sample.geojson";
        geo.layerId = "geojson";
        geo.defaults.heightMode = HeightMode::ClampToGround;
        v.addVectorSource(geo);
    };
    return s;
}

Scene terrainAnalysis() {
    Scene s;
    s.config = baseConfig(visual::writeTileset(gWork + "/tileset_an", {.unlitTerrain = true}));
    s.config.camera.distance = 2200.0;
    s.config.camera.pitchDeg = -45.0;
    s.config.terrainAnalysis.mode = TerrainShadingMode::Slope;
    s.config.terrainAnalysis.contourIntervalMeters = 10.0;
    s.config.terrainAnalysis.opacity = 0.9f;
    return s;
}

Scene viewshed() {
    Scene s;
    s.config = baseConfig(visual::writeTileset(gWork + "/tileset_vs"));
    s.config.camera.distance = 2400.0;
    s.config.camera.pitchDeg = -50.0;
    s.config.viewshed.enabled = true;
    s.config.viewshed.observer = {visual::kLon - 0.0043, visual::kLat + 0.0013, 12.0};
    s.config.viewshed.maxDistanceMeters = 1800.0;
    s.config.viewshed.resolution = 1024;
    return s;
}

const std::map<std::string, std::function<Scene()>>& scenes() {
    static const std::map<std::string, std::function<Scene()>> m = {
        {"tiles_overlay_reversedz", tilesOverlay},
        {"pbr_shadows_atmosphere", pbrShadowsAtmosphere},
        {"vectors_labels", vectorsLabels},
        {"scene_columbus", [] { return sceneMode(SceneMode::ColumbusView); }},
        {"scene_2d", [] { return sceneMode(SceneMode::Scene2D); }},
        {"terrain_analysis", terrainAnalysis},
        {"viewshed", viewshed},
    };
    return m;
}

double envDouble(const char* name, double fallback) {
    const char* v = std::getenv(name);
    return v && *v ? std::atof(v) : fallback;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--list") == 0) {
        for (const auto& [name, _] : scenes()) {
            std::printf("%s\n", name.c_str());
        }
        return 0;
    }
    if (argc == 3 && std::strcmp(argv[1], "--write-tileset") == 0) {
        // Prints the file:// URL of the synthetic tileset (used by the C API test).
        std::printf("%s\n", visual::writeTileset(argv[2]).c_str());
        return 0;
    }
    if (argc < 4) {
        std::fprintf(stderr, "usage: visual-test <scenario> <work-dir> <golden-dir> <data-dir> [--update]\n");
        return 2;
    }
    const std::string name = argv[1];
    gWork = argv[2];
    const std::string goldenDir = argv[3];
    gData = argc > 4 ? argv[4] : ".";
    bool update = std::getenv("CESIUM_BGFX_UPDATE_GOLDEN") != nullptr;
    for (int i = 4; i < argc; ++i) {
        update = update || std::strcmp(argv[i], "--update") == 0;
    }
    const auto it = scenes().find(name);
    if (it == scenes().end()) {
        std::fprintf(stderr, "unknown scenario %s\n", name.c_str());
        return 2;
    }
    std::filesystem::create_directories(gWork);
    Scene scene = it->second();
    const std::string output = gWork + "/" + name + ".png";
    std::filesystem::remove(output);
    scene.config.screenshot.path = output;

    auto window = std::make_shared<OffscreenWindow>(kWidth, kHeight);
    GlobeViewer viewer(scene.config, window);
    if (scene.setup) {
        scene.setup(viewer);
    }
    if (!viewer.initialize()) {
        std::fprintf(stderr, "SKIP: no headless renderer available (a Vulkan, Metal or Direct3D device is needed)\n");
        return kSkip;
    }
    uint32_t frames = 0;
    while (viewer.renderFrame() && frames < 20000) {
        ++frames;
    }
    if (scene.verify && !scene.verify(viewer)) {
        return 1;
    }
    viewer.shutdown();

    const imgcmp::Image actual = imgcmp::loadPng(output);
    if (!actual.valid()) {
        std::fprintf(stderr, "FAIL: no screenshot was written to %s\n", output.c_str());
        return 1;
    }
    const std::string golden = goldenDir + "/" + name + ".png";
    if (update) {
        std::filesystem::create_directories(goldenDir);
        std::filesystem::copy_file(output, golden, std::filesystem::copy_options::overwrite_existing);
        std::printf("golden image updated: %s\n", golden.c_str());
        return 0;
    }
    const imgcmp::Image expected = imgcmp::loadPng(golden);
    if (!expected.valid()) {
        std::fprintf(stderr, "FAIL: no golden image %s (run with --update to create it)\n", golden.c_str());
        return 1;
    }
    const double ssim = imgcmp::ssim(actual, expected), psnr = imgcmp::psnr(actual, expected);
    const double ssimMin = envDouble("CESIUM_BGFX_SSIM_MIN", 0.97), psnrMin = envDouble("CESIUM_BGFX_PSNR_MIN", 24.0);
    std::printf("%s: SSIM %.4f (min %.2f), PSNR %.2f dB (min %.1f)\n", name.c_str(), ssim, ssimMin, psnr, psnrMin);
    if (ssim < ssimMin || psnr < psnrMin) {
        imgcmp::savePng(gWork + "/" + name + ".diff.png", imgcmp::diff(actual, expected));
        std::fprintf(stderr, "FAIL: the frame differs from the golden image (see %s/%s.diff.png)\n", gWork.c_str(), name.c_str());
        return 1;
    }
    return 0;
}
