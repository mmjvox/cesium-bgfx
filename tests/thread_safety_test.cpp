// Stress test: several threads change settings and read state while the render
// thread draws frames. Needs a window and a GPU, so ctest does not run it.
// Exit code 0 = no crash, no hang, and the final state matches the last
// queued changes.
#include "SdlWindow.h"

#include <cesium_bgfx/GlobeViewer.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

using namespace cesium_bgfx;
using namespace std::chrono_literals;

int main() {
    GlobeViewerConfig config;
    config.display.width = 800;
    config.display.height = 450;
    config.display.vsync = false;
    config.display.maxFps = 240;
    config.controls.enabled = false;
    if (const char* token = std::getenv("CESIUM_ION_TOKEN")) {
        config.source.ionAccessToken = token;
    }

    auto window = SdlWindow::create(config.display);
    if (!window) {
        return 1;
    }
    GlobeViewer viewer(config, window);

    // Setters before initialize() must be safe too.
    LightingSettings early = viewer.config().lighting;
    early.sunIntensity = 2.5f;
    viewer.setLighting(early);

    if (!viewer.initialize()) {
        std::fprintf(stderr, "initialize failed\n");
        return 1;
    }

    std::atomic<bool> stop{false};
    std::atomic<long> calls{0};
    std::vector<std::thread> workers;

    // Lighting + camera writers/readers.
    workers.emplace_back([&] {
        double a = 0.0;
        while (!stop) {
            LightingSettings l = viewer.config().lighting;
            l.sunAzimuthDeg = a += 3.0;
            viewer.setLighting(l);
            GlobeCamera::View v = viewer.cameraView();
            v.headingDeg = a;
            viewer.setCameraView(v);
            ++calls;
            std::this_thread::sleep_for(1ms);
        }
    });
    // Quality writers.
    workers.emplace_back([&] {
        int i = 0;
        while (!stop) {
            QualitySettings q = viewer.config().quality;
            q.maximumScreenSpaceError = 8.0 + (i++ % 16);
            q.adaptive.enabled = false;
            viewer.setQuality(q);
            ++calls;
            std::this_thread::sleep_for(3ms);
        }
    });
    // Hardware + display writers (thread pool resize, vsync, FPS cap).
    workers.emplace_back([&] {
        uint32_t i = 0;
        while (!stop) {
            HardwareSettings h = viewer.config().hardware;
            h.workerThreads = 2 + (i % 6);
            h.maximumSimultaneousTileLoads = 8 + (i % 24);
            viewer.setHardware(h);
            DisplaySettings d = viewer.config().display;
            d.vsync = (i % 4) == 0;
            d.maxFps = 120 + (i % 3) * 60;
            viewer.setDisplay(d);
            ++i;
            ++calls;
            std::this_thread::sleep_for(7ms);
        }
    });
    // Pure reader.
    workers.emplace_back([&] {
        while (!stop) {
            (void)viewer.config();
            (void)viewer.cameraView();
            (void)viewer.isInitialized();
            ++calls;
        }
    });

    // Render thread.
    const auto end = std::chrono::steady_clock::now() + 15s;
    long frames = 0;
    while (std::chrono::steady_clock::now() < end) {
        if (!viewer.renderFrame()) {
            std::fprintf(stderr, "renderFrame stopped early\n");
            stop = true;
            for (auto& t : workers) t.join();
            return 1;
        }
        ++frames;
    }
    stop = true;
    for (auto& t : workers) {
        t.join();
    }

    // Final, ordered changes from another thread must win.
    std::thread([&] {
        LightingSettings l = viewer.config().lighting;
        l.sunIntensity = 4.25f;
        viewer.setLighting(l);
        QualitySettings q = viewer.config().quality;
        q.maximumScreenSpaceError = 21.0;
        viewer.setQuality(q);
    }).join();
    for (int i = 0; i < 5; ++i) {
        viewer.renderFrame();
    }
    const GlobeViewerConfig finalConfig = viewer.config();
    const bool ok = finalConfig.lighting.sunIntensity == 4.25f &&
                    finalConfig.quality.maximumScreenSpaceError == 21.0;

    viewer.shutdown();
    std::printf("%ld frames, %ld setter/getter calls, final state %s\n", frames, calls.load(),
                ok ? "correct" : "WRONG");
    return ok ? 0 : 1;
}
