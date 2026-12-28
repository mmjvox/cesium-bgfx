// Command-line front end for the cesium-bgfx library: parses arguments into an
// GlobeViewerConfig and hands it to GlobeViewer.
#include "SdlWindow.h"

#include <cesium_bgfx/GlobeViewer.h>

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <type_traits>

namespace {

void printUsage(const char* argv0) {
    std::printf(
        "Usage: %s [options]\n"
        "Content:\n"
        "  --url <tileset_url>         Load 3D Tileset directly from HTTP(S) or file:// URL\n"
        "  --ion-asset <id>            Cesium ion Asset ID (default: 2275207)\n"
        "  --ion-token <token>         Cesium ion Access Token (or set CESIUM_ION_TOKEN env var)\n"
        "  --overlay-ion <id>          Drape a Cesium ion Raster Overlay (e.g. 2 = Bing Aerial)\n"
        "  --overlay-tms <url>         Drape a TMS Raster Overlay from URL\n"
        "Camera and lighting:\n"
        "  --lon <deg> --lat <deg>     Initial target (default: -122.4194, 37.7749)\n"
        "  --dist <meters>             Initial camera distance (default: 15000)\n"
        "  --heading <deg>             Initial heading, 0 = north (default: 0)\n"
        "  --pitch <deg>               Initial pitch, negative = down (default: -45)\n"
        "  --sun-az <deg>              Sun azimuth (default: 135)\n"
        "  --sun-el <deg>              Sun elevation (default: 42)\n"
        "Quality (--quality is applied first; the others override it):\n"
        "  --quality <low|medium|high|ultra|auto>  Preset (default: high). auto picks by GPU,\n"
        "                              display, CPU and RAM, then adapts to the frame rate.\n"
        "  --target-fps <n>            Frame rate the adaptive mode holds (default: monitor refresh)\n"
        "  --no-adaptive               Keep the screen-space error fixed\n"
        "  --sse <pixels>              Max screen-space error; lower = sharper\n"
        "  --msaa <1|2|4|8|16>         Max MSAA samples (clamped to GPU support)\n"
        "  --no-aniso                  Disable anisotropic filtering\n"
        "Hardware:\n"
        "  --threads <n>               Worker threads (default: auto)\n"
        "  --loads <n>                 Simultaneous tile requests (default: 32)\n"
        "  --cache-mb <n>              Tile cache budget in MB (default: 1024)\n"
        "  --disk-cache [path]         Persistent HTTP cache (default path: temp dir)\n"
        "  --renderer <gl|vk|mtl|d3d11> Force bgfx backend\n"
        "  --gpu-vendor <nvidia|amd|intel|apple|0xID>  Prefer a GPU vendor\n"
        "Display:\n"
        "  --width <px> --height <px>  Window size / fullscreen video mode (default: 1920x1080)\n"
        "  --fullscreen                Fullscreen; without --width/--height uses native resolution\n"
        "  --monitor <index>           Monitor for fullscreen (default: primary)\n"
        "  --no-vsync                  Disable vsync\n"
        "  --max-fps <n>               Frame cap when vsync is off\n"
        "Other:\n"
        "  --screenshot <file.png>     Save a PNG once visible tiles finish loading, then exit\n"
        "  --screenshot-timeout <sec>  Capture anyway after this long (default: 150)\n"
        "  --help                      Show this help message\n",
        argv0);
}

enum class ParseResult { Run, Exit, Error };

// Whole-string numeric parsing: rejects trailing junk, overflow, inf and nan.
template <typename T>
bool parseNumber(const std::string& text, T& out) {
    T value{};
    const char* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc() || ptr != end) {
        return false;
    }
    if constexpr (std::is_floating_point_v<T>) {
        if (!std::isfinite(value)) {
            return false;
        }
    }
    out = value;
    return true;
}

bool parseRenderer(const std::string& name, bgfx::RendererType::Enum& out) {
    if (name == "gl" || name == "opengl") {
        out = bgfx::RendererType::OpenGL;
    } else if (name == "vk" || name == "vulkan") {
        out = bgfx::RendererType::Vulkan;
    } else if (name == "mtl" || name == "metal") {
        out = bgfx::RendererType::Metal;
    } else if (name == "d3d11" || name == "dx11") {
        out = bgfx::RendererType::Direct3D11;
    } else {
        return false;
    }
    return true;
}

bool parseQuality(const std::string& name, cesium_bgfx::QualityPreset& out) {
    using cesium_bgfx::QualityPreset;
    if (name == "low") {
        out = QualityPreset::Low;
    } else if (name == "medium") {
        out = QualityPreset::Medium;
    } else if (name == "high") {
        out = QualityPreset::High;
    } else if (name == "ultra") {
        out = QualityPreset::Ultra;
    } else if (name == "auto") {
        out = QualityPreset::Auto;
    } else {
        return false;
    }
    return true;
}

bool parseGpuVendor(const std::string& name, uint16_t& out) {
    if (name == "nvidia") {
        out = 0x10DE;
    } else if (name == "amd") {
        out = 0x1002;
    } else if (name == "intel") {
        out = 0x8086;
    } else if (name == "apple") {
        out = 0x106B;
    } else if (name.size() > 2 && name[0] == '0' && (name[1] == 'x' || name[1] == 'X')) {
        unsigned value = 0;
        const char* end = name.data() + name.size();
        const auto [ptr, ec] = std::from_chars(name.data() + 2, end, value, 16);
        if (ec != std::errc() || ptr != end || value > 0xFFFF) {
            return false;
        }
        out = static_cast<uint16_t>(value);
    } else {
        return false;
    }
    return true;
}

bool isPowerOfTwo(uint32_t v) { return v >= 1 && (v & (v - 1)) == 0; }

ParseResult parseArgs(int argc, char** argv, cesium_bgfx::GlobeViewerConfig& config) {
    using cesium_bgfx::QualityPreset;

    if (const char* envToken = std::getenv("CESIUM_ION_TOKEN")) {
        config.source.ionAccessToken = envToken;
    }

    // The preset replaces the whole quality section, so apply it before any
    // individual override, whatever the argument order.
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--quality") {
            QualityPreset preset{};
            if (!parseQuality(argv[i + 1], preset)) {
                std::fprintf(stderr, "Invalid value for --quality: '%s'\n", argv[i + 1]);
                return ParseResult::Error;
            }
            config.applyQualityPreset(preset);
        }
    }

    auto& display = config.display;
    auto& quality = config.quality;
    auto& hw = config.hardware;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return ParseResult::Exit;
        }

        // Flags without a value.
        if (arg == "--fullscreen") {
            display.fullscreen = true;
            continue;
        }
        if (arg == "--no-adaptive") {
            quality.adaptive.enabled = false;
            continue;
        }
        if (arg == "--no-vsync") {
            display.vsync = false;
            continue;
        }
        if (arg == "--no-aniso") {
            quality.anisotropicFiltering = false;
            quality.autoDetect = false;
            continue;
        }
        if (arg == "--disk-cache") {
            hw.diskCache.enabled = true;
            // Optional path: the next argument unless it is another option.
            if (i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) {
                hw.diskCache.path = argv[++i];
            }
            continue;
        }

        if (i + 1 >= argc) {
            std::fprintf(stderr, "Missing value for %s\n", arg.c_str());
            return ParseResult::Error;
        }
        const std::string value = argv[++i];

        bool ok = true;
        if (arg == "--url") {
            config.source.tilesetUrl = value;
        } else if (arg == "--ion-asset") {
            ok = parseNumber(value, config.source.ionAssetId);
        } else if (arg == "--ion-token") {
            config.source.ionAccessToken = value;
        } else if (arg == "--overlay-ion") {
            ok = parseNumber(value, config.source.overlayIonAssetId);
        } else if (arg == "--overlay-tms") {
            config.source.overlayTmsUrl = value;
        } else if (arg == "--sun-az") {
            ok = parseNumber(value, config.lighting.sunAzimuthDeg);
        } else if (arg == "--sun-el") {
            ok = parseNumber(value, config.lighting.sunElevationDeg);
        } else if (arg == "--lon") {
            ok = parseNumber(value, config.camera.longitudeDeg);
        } else if (arg == "--lat") {
            ok = parseNumber(value, config.camera.latitudeDeg);
        } else if (arg == "--dist") {
            ok = parseNumber(value, config.camera.distance);
        } else if (arg == "--heading") {
            ok = parseNumber(value, config.camera.headingDeg);
        } else if (arg == "--pitch") {
            ok = parseNumber(value, config.camera.pitchDeg);
        } else if (arg == "--screenshot") {
            config.screenshot.path = value;
        } else if (arg == "--screenshot-timeout") {
            ok = parseNumber(value, config.screenshot.timeoutSec) && config.screenshot.timeoutSec > 0.0;
        } else if (arg == "--quality") {
            // handled above
        } else if (arg == "--target-fps") {
            ok = parseNumber(value, quality.adaptive.targetFps) && quality.adaptive.targetFps > 0.0;
            quality.adaptive.enabled = true;
        } else if (arg == "--sse") {
            ok = parseNumber(value, quality.maximumScreenSpaceError) && quality.maximumScreenSpaceError > 0.0;
            quality.autoDetect = false; // an explicit value beats auto-detection
        } else if (arg == "--msaa") {
            ok = parseNumber(value, quality.msaaSamples) && quality.msaaSamples <= 16 &&
                 isPowerOfTwo(quality.msaaSamples);
            quality.autoDetect = false;
        } else if (arg == "--threads") {
            ok = parseNumber(value, hw.workerThreads);
        } else if (arg == "--loads") {
            ok = parseNumber(value, hw.maximumSimultaneousTileLoads) && hw.maximumSimultaneousTileLoads > 0;
            hw.autoTune = false;
        } else if (arg == "--cache-mb") {
            int64_t mb = 0;
            ok = parseNumber(value, mb) && mb > 0 && mb <= (INT64_MAX >> 20);
            hw.maximumCachedBytes = mb * 1024 * 1024;
            hw.autoTune = false;
        } else if (arg == "--renderer") {
            ok = parseRenderer(value, hw.rendererType);
        } else if (arg == "--gpu-vendor") {
            ok = parseGpuVendor(value, hw.gpuVendorId);
        } else if (arg == "--width") {
            ok = parseNumber(value, display.width) && display.width > 0;
        } else if (arg == "--height") {
            ok = parseNumber(value, display.height) && display.height > 0;
        } else if (arg == "--monitor") {
            ok = parseNumber(value, display.monitorIndex) && display.monitorIndex >= 0;
        } else if (arg == "--max-fps") {
            ok = parseNumber(value, display.maxFps);
        } else {
            std::fprintf(stderr, "Unknown argument: %s\n", arg.c_str());
            printUsage(argv[0]);
            return ParseResult::Error;
        }
        if (!ok) {
            std::fprintf(stderr, "Invalid value for %s: '%s'\n", arg.c_str(), value.c_str());
            return ParseResult::Error;
        }
    }

    // Fullscreen without an explicit size: use the monitor's native resolution.
    if (display.fullscreen) {
        bool sizeGiven = false;
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            sizeGiven = sizeGiven || a == "--width" || a == "--height";
        }
        if (!sizeGiven) {
            display.width = 0;
            display.height = 0;
        }
    }

    return ParseResult::Run;
}

} // namespace

int main(int argc, char** argv) {
    cesium_bgfx::GlobeViewerConfig config;
    config.handleQuitSignals = true;

    const ParseResult parsed = parseArgs(argc, argv, config);
    if (parsed != ParseResult::Run) {
        return parsed == ParseResult::Exit ? 0 : 2;
    }

    auto window = SdlWindow::create(config.display);
    if (!window) {
        return 1;
    }
    return cesium_bgfx::GlobeViewer(config, window).run();
}
