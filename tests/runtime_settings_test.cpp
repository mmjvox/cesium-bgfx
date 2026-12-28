// Drives a live GlobeViewer through every kind of run-time settings change.
// Needs a window and a GPU (and CESIUM_ION_TOKEN for real tiles), so ctest
// does not run it. Exit code 0 = every step passed.
#include "SdlWindow.h"

#include <cesium_bgfx/GlobeViewer.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>

using namespace cesium_bgfx;

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    std::printf("  [%s] %s\n", condition ? "ok" : "FAIL", what);
    if (!condition) {
        ++failures;
    }
}

bool frames(GlobeViewer& viewer, int count) {
    for (int i = 0; i < count; ++i) {
        if (!viewer.renderFrame()) {
            return false;
        }
    }
    return true;
}

} // namespace

int main() {
    GlobeViewerConfig config;
    config.display.width = 960;
    config.display.height = 540;
    config.display.vsync = false;
    config.display.maxFps = 120;
    if (const char* token = std::getenv("CESIUM_ION_TOKEN")) {
        config.source.ionAccessToken = token;
    }
    config.quality.maximumScreenSpaceError = 16.0;

    auto window = SdlWindow::create(config.display);
    if (!window) {
        return 1;
    }
    GlobeViewer viewer(config, window);
    if (!viewer.initialize()) {
        std::fprintf(stderr, "initialize failed\n");
        return 1;
    }
    check(frames(viewer, 120), "initial frames");

    std::printf("quality presets\n");
    check(viewer.setQualityPreset(QualityPreset::Low), "Low applied");
    check(viewer.config().quality.maximumScreenSpaceError == 32.0 && viewer.config().quality.msaaSamples == 1,
          "Low values stored");
    check(frames(viewer, 30), "frames after Low");
    check(viewer.setQualityPreset(QualityPreset::Ultra), "Ultra applied");
    check(frames(viewer, 30), "frames after Ultra");
    check(viewer.setQualityPreset(QualityPreset::Auto), "Auto applied");
    check(!viewer.config().quality.autoDetect, "Auto resolved to concrete values");
    check(frames(viewer, 30), "frames after Auto");

    std::printf("individual quality values\n");
    QualitySettings quality = viewer.config().quality;
    quality.maximumScreenSpaceError = 12.0;
    quality.msaaSamples = 2;
    quality.anisotropicFiltering = false;
    quality.adaptive.enabled = false;
    check(viewer.setQuality(quality), "setQuality");
    check(viewer.config().quality.maximumScreenSpaceError == 12.0, "SSE stored");
    check(frames(viewer, 30), "frames after setQuality");

    std::printf("lighting\n");
    LightingSettings lighting = viewer.config().lighting;
    lighting.sunElevationDeg = 70.0;
    check(viewer.setLighting(lighting), "setLighting");
    check(viewer.config().lighting.sunElevationDeg == 70.0, "lighting stored");
    check(frames(viewer, 10), "frames after lighting");

    std::printf("hardware limits\n");
    HardwareSettings hw = viewer.config().hardware;
    hw.workerThreads = 2;
    hw.maximumSimultaneousTileLoads = 8;
    hw.maximumCachedBytes = 256LL * 1024 * 1024;
    check(viewer.setHardware(hw), "shrink threads / loads / cache");
    check(viewer.config().hardware.maximumSimultaneousTileLoads == 8 &&
              viewer.config().hardware.maximumCachedBytes == 256LL * 1024 * 1024 &&
              viewer.config().hardware.workerThreads == 2,
          "explicit hardware values are kept (not overridden by auto-tune)");
    check(frames(viewer, 60), "frames with 2 threads");
    hw.workerThreads = 8;
    check(viewer.setHardware(hw), "grow threads");
    check(frames(viewer, 60), "frames with 8 threads");

    std::printf("disk cache (re-creates the tileset)\n");
    hw.diskCache.enabled = true;
    hw.diskCache.path = (std::filesystem::temp_directory_path() / "cesium-bgfx-runtime-test.db").string();
    check(viewer.setHardware(hw), "enable disk cache");
    check(frames(viewer, 60), "frames with disk cache");
    hw.diskCache.enabled = false;
    check(viewer.setHardware(hw), "disable disk cache");
    check(frames(viewer, 30), "frames without disk cache");

    std::printf("source (re-creates the tileset)\n");
    DataSourceSettings source = viewer.config().source;
    source.ionAssetId = 96188; // Cesium OSM Buildings
    check(viewer.setSource(source), "switch ion asset");
    check(frames(viewer, 60), "frames on the new asset");
    source.overlayIonAssetId = 2; // Bing Maps Aerial
    check(viewer.setSource(source), "add an overlay");
    check(frames(viewer, 60), "frames with overlay");
    source.overlayIonAssetId = 0;
    check(viewer.setSource(source), "remove the overlay");
    check(frames(viewer, 30), "frames without overlay");
    source.ionAssetId = 2275207;
    check(viewer.setSource(source), "back to Google 3D Tiles");

    std::printf("display\n");
    DisplaySettings display = viewer.config().display;
    display.width = 1280;
    display.height = 720;
    display.title = "runtime test";
    display.vsync = true;
    check(viewer.setDisplay(display), "resize / vsync / title");
    check(frames(viewer, 30), "frames after resize");
    display.fullscreen = true;
    display.width = 0;
    display.height = 0;
    check(viewer.setDisplay(display), "fullscreen on");
    check(frames(viewer, 30), "frames in fullscreen");
    display.fullscreen = false;
    display.width = 960;
    display.height = 540;
    check(viewer.setDisplay(display), "fullscreen off");
    check(frames(viewer, 30), "frames back in a window");

    std::printf("renderer restart\n");
    const GlobeCamera::View before = viewer.camera().getView();
    hw = viewer.config().hardware;
    hw.rendererType = bgfx::RendererType::OpenGL;
    check(viewer.setHardware(hw), "switch renderer to OpenGL");
    check(viewer.isInitialized(), "viewer survived the restart");
    check(frames(viewer, 60), "frames on OpenGL");
    const GlobeCamera::View after = viewer.camera().getView();
    check(before.longitudeDeg == after.longitudeDeg && before.distanceMeters == after.distanceMeters,
          "camera kept across the restart");

    std::printf("screenshot at the end\n");
    const std::string png = (std::filesystem::temp_directory_path() / "cesium-bgfx-runtime-test.png").string();
    std::filesystem::remove(png);
    ScreenshotSettings shot;
    shot.path = png;
    shot.timeoutSec = 30.0;
    check(viewer.setScreenshot(shot), "arm screenshot");
    int guard = 0;
    while (viewer.renderFrame() && ++guard < 100000) {
    }
    check(std::filesystem::exists(png), "screenshot written");

    viewer.shutdown();
    std::printf(failures == 0 ? "ALL PASSED\n" : "%d FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
