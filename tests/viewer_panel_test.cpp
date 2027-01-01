// Draws the desktop viewer's control panel with SDL's dummy video driver (no display needed) and
// checks that something was drawn; optionally keeps the image (argv[1] = BMP path).
#include "SdlWindow.h"
#include "ViewerPanel.h"

#include <cesium_bgfx/GlobeViewer.h>
#include <cesium_bgfx/OffscreenWindow.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>

static int failures = 0;
static void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

int main(int argc, char** argv) {
    SDL_setenv_unsafe("SDL_VIDEODRIVER", "dummy", 1);
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::printf("SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    // Keep the test away from the user's own saved panel state.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "cesium_bgfx_panel_test";
    std::filesystem::remove_all(dir);
    SDL_setenv_unsafe("XDG_CONFIG_HOME", dir.string().c_str(), 1);

    cesium_bgfx::GlobeViewerConfig config;
    auto window = std::make_shared<cesium_bgfx::OffscreenWindow>(64, 64);
    cesium_bgfx::GlobeViewer viewer(config, window); // not initialized: the panel only needs the object

    auto panel = ViewerPanel::create(viewer, 12345, "sample-token-value", 0);
    check(panel != nullptr, "the panel window and renderer are created");
    if (!panel) {
        return 1;
    }

    const std::string path = argc > 1 ? argv[1] : "viewer_panel.bmp";
    check(panel->saveImage(path), "the panel renders to an image");

    SDL_Surface* image = SDL_LoadBMP(path.c_str());
    check(image != nullptr, "the image can be read back");
    if (image) {
        SDL_Surface* rgba = SDL_ConvertSurface(image, SDL_PIXELFORMAT_RGBA32);
        std::set<uint32_t> colors;
        if (rgba) {
            const auto* pixels = static_cast<const uint32_t*>(rgba->pixels);
            for (int y = 0; y < rgba->h; ++y) {
                for (int x = 0; x < rgba->w; ++x) {
                    colors.insert(pixels[y * (rgba->pitch / 4) + x]);
                }
            }
            SDL_DestroySurface(rgba);
        }
        std::printf("distinct colours: %zu (image %dx%d)\n", colors.size(), image->w, image->h);
        check(colors.size() >= 5, "background, buttons and text were drawn (several distinct colours)");
        SDL_DestroySurface(image);
    }

    // The panel writes its state when it is drawn...
    const std::filesystem::path conf = dir / "cesium-bgfx" / "viewer-panel.conf";
    check(std::filesystem::exists(conf), "the panel state is saved when the panel is drawn");

    // ...and the next start gets it back.
    {
        std::ofstream out(conf, std::ios::trunc);
        out << "quality=3\nsceneMode=2\nhud=0\n";
    }
    cesium_bgfx::GlobeViewerConfig restored;
    ViewerPanel::applySavedSettings(restored);
    check(restored.scene.mode == cesium_bgfx::SceneMode::ColumbusView, "the scene mode is restored");
    check(!restored.display.hud, "the HUD setting is restored");
    cesium_bgfx::GlobeViewerConfig high;
    high.applyQualityPreset(cesium_bgfx::QualityPreset::High);
    check(restored.quality.msaaSamples == high.quality.msaaSamples, "the quality preset is restored");

    // Events of other windows are not the panel's.
    SDL_Event other{};
    other.type = SDL_EVENT_MOUSE_MOTION;
    other.motion.windowID = 999;
    check(!panel->handleEvent(other), "events for other windows are left alone");

    panel.reset();
    std::filesystem::remove_all(dir);
    SDL_Quit();
    if (failures == 0) {
        std::printf("viewer panel test passed\n");
    }
    return failures == 0 ? 0 : 1;
}
