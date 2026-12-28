// Command-line front end for the cesium-bgfx library: parses arguments into an
// AppConfig and hands it to GlobeViewer.
#include <cesium_bgfx/GlobeViewer.h>

#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <type_traits>

namespace {

void printUsage(const char* argv0) {
    std::printf(
        "Usage: %s [options]\n"
        "Options:\n"
        "  --url <tileset_url>         Load 3D Tileset directly from HTTP(S) or file:// URL\n"
        "  --ion-asset <id>            Cesium ion Asset ID (default: 2275207)\n"
        "  --ion-token <token>         Cesium ion Access Token (or set CESIUM_ION_TOKEN env var)\n"
        "  --overlay-ion <id>          Drape a Cesium ion Raster Overlay (e.g. 2 = Bing Aerial)\n"
        "  --overlay-tms <url>         Drape a TMS Raster Overlay from URL\n"
        "  --sun-az <deg>              Sun azimuth in degrees (default: 135)\n"
        "  --sun-el <deg>              Sun elevation in degrees (default: 42)\n"
        "  --lon <deg>                 Initial target longitude in degrees (default: -122.4194)\n"
        "  --lat <deg>                 Initial target latitude in degrees  (default: 37.7749)\n"
        "  --dist <meters>             Initial camera distance in meters   (default: 15000)\n"
        "  --heading <deg>             Initial camera heading, 0 = north (default: 0)\n"
        "  --pitch <deg>               Initial camera pitch, negative = down (default: -45)\n"
        "  --screenshot <file.png>     Save a PNG once visible tiles finish loading, then exit\n"
        "  --screenshot-timeout <sec>  Capture anyway after this long (default: 150)\n"
        "  --sse <pixels>              Max screen-space error; lower = sharper (default: 8)\n"
        "  --msaa <1|2|4|8|16>         Max MSAA samples (default: 16, clamped to GPU support)\n"
        "  --renderer <gl|vk|mtl|d3d11> Force bgfx backend renderer\n"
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

ParseResult parseArgs(int argc, char** argv, cesium_bgfx::AppConfig& config) {
    if (const char* envToken = std::getenv("CESIUM_ION_TOKEN")) {
        config.ionAccessToken = envToken;
    }

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return ParseResult::Exit;
        }

        const bool known =
            arg == "--url" || arg == "--ion-asset" || arg == "--ion-token" ||
            arg == "--overlay-ion" || arg == "--overlay-tms" || arg == "--sun-az" ||
            arg == "--sun-el" || arg == "--lon" || arg == "--lat" ||
            arg == "--dist" || arg == "--heading" || arg == "--pitch" ||
            arg == "--screenshot" || arg == "--screenshot-timeout" || arg == "--sse" || arg == "--msaa" ||
            arg == "--renderer";
        if (!known) {
            std::fprintf(stderr, "Unknown argument: %s\n", arg.c_str());
            printUsage(argv[0]);
            return ParseResult::Error;
        }
        if (i + 1 >= argc) {
            std::fprintf(stderr, "Missing value for %s\n", arg.c_str());
            return ParseResult::Error;
        }
        const std::string value = argv[++i];

        bool ok = true;
        if (arg == "--url") {
            config.tilesetUrl = value;
        } else if (arg == "--ion-asset") {
            ok = parseNumber(value, config.ionAssetId);
        } else if (arg == "--ion-token") {
            config.ionAccessToken = value;
        } else if (arg == "--overlay-ion") {
            ok = parseNumber(value, config.overlayIonAssetId);
        } else if (arg == "--overlay-tms") {
            config.overlayTmsUrl = value;
        } else if (arg == "--sun-az") {
            ok = parseNumber(value, config.sunAzimuthDeg);
        } else if (arg == "--sun-el") {
            ok = parseNumber(value, config.sunElevationDeg);
        } else if (arg == "--lon") {
            ok = parseNumber(value, config.initialLongitudeDeg);
        } else if (arg == "--lat") {
            ok = parseNumber(value, config.initialLatitudeDeg);
        } else if (arg == "--dist") {
            ok = parseNumber(value, config.initialDistance);
        } else if (arg == "--heading") {
            ok = parseNumber(value, config.initialHeadingDeg);
        } else if (arg == "--pitch") {
            ok = parseNumber(value, config.initialPitchDeg);
        } else if (arg == "--screenshot") {
            config.screenshotPath = value;
        } else if (arg == "--screenshot-timeout") {
            ok = parseNumber(value, config.screenshotTimeoutSec) && config.screenshotTimeoutSec > 0.0;
        } else if (arg == "--sse") {
            ok = parseNumber(value, config.maximumScreenSpaceError) &&
                 config.maximumScreenSpaceError > 0.0;
        } else if (arg == "--msaa") {
            ok = parseNumber(value, config.msaaSamples) && config.msaaSamples >= 1 &&
                 config.msaaSamples <= 16 &&
                 (config.msaaSamples & (config.msaaSamples - 1)) == 0;
        } else {
            ok = parseRenderer(value, config.rendererType);
        }
        if (!ok) {
            std::fprintf(stderr, "Invalid value for %s: '%s'\n", arg.c_str(), value.c_str());
            return ParseResult::Error;
        }
    }

    return ParseResult::Run;
}

} // namespace

int main(int argc, char** argv) {
    cesium_bgfx::AppConfig config;
    config.handleQuitSignals = true;

    const ParseResult parsed = parseArgs(argc, argv, config);
    if (parsed != ParseResult::Run) {
        return parsed == ParseResult::Exit ? 0 : 2;
    }

    return cesium_bgfx::GlobeViewer(config).run();
}
