// Command-line front end for the cesium-bgfx library: parses arguments into an
// GlobeViewerConfig and hands it to GlobeViewer.
#include "SdlWindow.h"

#ifdef CESIUM_BGFX_VIEWER_PANEL
#include "ViewerPanel.h"
#endif

#ifdef __ANDROID__
#include <SDL3/SDL_main.h>
#include <dirent.h>
#include <sys/stat.h>
#endif

#include <cesium_bgfx/OffscreenWindow.h>

#include <cesium_bgfx/GlobeViewer.h>
#include <cesium_bgfx/VectorMath.h>

#include <charconv>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <optional>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

// Render without a window or display (needs --screenshot to see the result).
bool gOffscreen = false;
bool gNoPanel = false;
// Test aid: after the scene has loaded, pan the camera by itself like a mouse drag and save frames
// into this directory (works with a real window too, unlike --screenshot which stops at the first one).
std::string gDragTestDir;

void printUsage(const char* argv0) {
    std::printf(
        "Usage: %s [options]\n"
        "Content:\n"
        "  --url <tileset_url>         Load 3D Tileset directly from HTTP(S) or file:// URL\n"
        "  --ion-asset <id>            Cesium ion Asset ID (default: 2275207)\n"
        "  --ion-token <token>         Cesium ion Access Token (or set CESIUM_ION_TOKEN env var)\n"
        "  --overlay-ion <id>          Drape a Cesium ion Raster Overlay (e.g. 2 = Bing Aerial)\n"
        "  --overlay-tms <url>         Drape a TMS Raster Overlay from URL\n"
        "  --imagery-osm               Add an OpenStreetMap imagery layer\n"
        "  --imagery-xyz <template>    Add an XYZ imagery layer ({z}/{x}/{y})\n"
        "  --imagery-arcgis <url>      Add an ArcGIS MapServer imagery layer\n"
        "  --imagery-wms <url> <layers>  Add a WMS imagery layer (use --wms-layers for the names)\n"
        "  --split <left|right>        Draw the last added imagery layer on one side of a draggable divider\n"
        "  --style <json|@file>        3D Tiles style (Cesium3DTileStyle JSON)\n"
        "  --clip-height <m>           Clip everything below this height (a clipping plane)\n"
        "Camera and lighting:\n"
        "  --lon <deg> --lat <deg>     Initial target (default: -122.4194, 37.7749)\n"
        "  --dist <meters>             Initial camera distance (default: 15000)\n"
        "  --heading <deg>             Initial heading, 0 = north (default: 0)\n"
        "  --pitch <deg>               Initial pitch, negative = down (default: -45)\n"
        "  --sun-az <deg>              Sun azimuth (default: 135)\n"
        "  --sun-el <deg>              Sun elevation (default: 42)\n"
        "Scene:\n"
        "  --mode <3d|2d|columbus>     Scene mode at start (default: 3d). F1 / F2 / F3 switch while running.\n"
        "  --projection <geographic|mercator>  Map projection of 2D / Columbus view (default: geographic)\n"
        "  --morph <sec>               Seconds a scene mode change morphs over (default: 2)\n"
        "  --exaggeration <x>          Terrain exaggeration (default: 1)\n"
        "  --exaggeration-height <m>   Height the exaggeration scales about (default: 0)\n"
        "  --globe-alpha <0..1>        Draw the globe translucent (front face alpha) to see below it\n"
        "  --underground               Let the camera go underground (no collision detection) and\n"
        "                              show the surface's underside in a dark colour\n"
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
        "  --renderer <gl|vk|mtl|d3d11|d3d12> Force bgfx backend\n"
        "  --gpu-vendor <nvidia|amd|intel|apple|0xID>  Prefer a GPU vendor\n"
        "Display:\n"
        "  --width <px> --height <px>  Window size / fullscreen video mode (default: 1920x1080)\n"
        "  --fullscreen                Fullscreen; without --width/--height uses native resolution\n"
        "  --monitor <index>           Monitor for fullscreen (default: primary)\n"
        "  --no-vsync                  Disable vsync\n"
        "  --no-hud                    Hide the text overlay (the data credits stay)\n"
        "  --max-fps <n>               Frame cap when vsync is off\n"
        "Vector data (may be repeated; all are drawn together):\n"
        "  --geojson <file>            Load a GeoJSON file\n"
        "  --kml <file>                Load a KML file\n"
        "  --czml <file>               Load a CZML file\n"
        "  --clamp                     Drape loaded vector data onto the terrain / tiles\n"
        "  --model <file.glb>          Place a glTF model at the camera target (see --model-scale)\n"
        "  --model-scale <s>           Scale of --model (default: 1)\n"
        "  --font <file.ttf>           Font for labels (default: a system font)\n"
        "Time-dynamic data (try tests/data/aircraft.czml or satellite.czml; a CZML clock starts the simulation):\n"
        "  --time <iso8601>            Set the simulation time, e.g. 2024-06-01T18:10:00Z\n"
        "  --multiplier <x>            Simulation seconds per real second (negative = backwards, 0 = paused)\n"
        "  --paused                    Start with the clock stopped\n"
        "  --sun-from-clock            Light the globe from the Sun's position at the simulation time\n"
        "  --track <entity-id>         Camera follows this entity (its id in the file, e.g. 'aircraft')\n"
        "  --exhaust                   Attach an exhaust / smoke trail particle system to the tracked entity\n"
        "                              (default: the first time-dynamic entity)\n"
        "  --smoke                     A static smoke plume (particle system) at the camera target\n"
        "  Space = play / pause, . and , = faster / slower, \\ = reverse, T = follow the last picked entity.\n"
        "  Click an object with the pick button to print its id and properties.\n"
        "Other:\n"
        "  --allow-holes               Refine faster, but let holes show while finer tiles load (default: coarser tiles stay until all children are ready)\n"
        "  --no-panel                  Do not open the control window (token, quality, scene, camera, clock; F10 hides it)\n"
        "  --offscreen                 Render without a window or display (Vulkan / Metal / Direct3D); use with --screenshot\n"
        "  --screenshot <file.png>     Save a PNG once visible tiles finish loading, then exit\n"
        "  --screenshot-timeout <sec>  Capture anyway after this long (default: 150)\n"
        "  --help                      Show this help message\n",
        argv0);
}

enum class ParseResult { Run, Exit, Error };

// What the command line asks for beyond GlobeViewerConfig.
struct VectorArgs {
    std::vector<std::pair<cesium_bgfx::VectorFormat, std::string>> sources;
    bool clamp = false;
    bool cameraGiven = false;
    std::string model;
    double modelScale = 1.0;
    // Time-dynamic simulation
    std::string time;
    std::optional<double> multiplier;
    bool paused = false;
    bool sunFromClock = false;
    std::string track;
    bool exhaust = false;
    bool smoke = false;
};

// Whole-string numeric parsing: rejects trailing junk, overflow, inf and nan.
template <typename T>
bool parseNumber(const std::string& text, T& out) {
    T value{};
    if constexpr (std::is_floating_point_v<T>) {
        // Floating-point std::from_chars is missing from some libc++ versions (Apple's).
        if (text.empty() || std::isspace(static_cast<unsigned char>(text[0]))) {
            return false;
        }
        errno = 0;
        char* stop = nullptr;
        const double parsed = std::strtod(text.c_str(), &stop);
        if (errno != 0 || stop != text.c_str() + text.size() || !std::isfinite(parsed)) {
            return false;
        }
        value = static_cast<T>(parsed);
    } else {
        const char* end = text.data() + text.size();
        const auto [ptr, ec] = std::from_chars(text.data(), end, value);
        if (ec != std::errc() || ptr != end) {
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
    } else if (name == "d3d12" || name == "dx12") {
        out = bgfx::RendererType::Direct3D12;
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

ParseResult parseArgs(int argc, char** argv, cesium_bgfx::GlobeViewerConfig& config, VectorArgs& vector) {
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
        if (arg == "--no-hud") {
            display.hud = false;
            continue;
        }
        if (arg == "--no-vsync") {
            display.vsync = false;
            continue;
        }
        if (arg == "--no-panel") {
            gNoPanel = true;
            continue;
        }
        if (arg == "--offscreen") {
            gOffscreen = true;
            continue;
        }
        if (arg == "--drag-test" && i + 1 < argc) {
            gDragTestDir = argv[++i];
            continue;
        }
        if (arg == "--underground") {
            config.scene.undergroundInspection = true;
            config.scene.globeTranslucency.undergroundColor = {0.06f, 0.05f, 0.04f, 0.92f};
            continue;
        }
        if (arg == "--clamp") {
            vector.clamp = true;
            continue;
        }
        if (arg == "--paused") {
            vector.paused = true;
            continue;
        }
        if (arg == "--sun-from-clock") {
            config.lighting.sunFromClock = true;
            continue;
        }
        if (arg == "--imagery-osm") {
            cesium_bgfx::ImageryLayerSettings layer;
            layer.name = "osm";
            layer.provider.type = cesium_bgfx::ImageryProviderType::OpenStreetMap;
            config.imagery.layers.push_back(std::move(layer));
            continue;
        }
        if (arg == "--exhaust") {
            vector.exhaust = true;
            continue;
        }
        if (arg == "--smoke") {
            vector.smoke = true;
            continue;
        }
        if (arg == "--allow-holes") {
            quality.forbidHoles = false;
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
        } else if (arg == "--imagery-xyz" || arg == "--imagery-arcgis" || arg == "--imagery-wms") {
            cesium_bgfx::ImageryLayerSettings layer;
            layer.name = arg.substr(2);
            if (arg == "--imagery-xyz") {
                layer.provider.type = cesium_bgfx::ImageryProviderType::UrlTemplate;
                layer.provider.url = value;
            } else if (arg == "--imagery-arcgis") {
                layer.provider.type = cesium_bgfx::ImageryProviderType::ArcGisMapServer;
                layer.provider.url = value;
            } else {
                layer.provider.type = cesium_bgfx::ImageryProviderType::WebMapService;
                layer.provider.url = value;
                layer.provider.layers = i + 1 < argc ? argv[++i] : "";
            }
            config.imagery.layers.push_back(std::move(layer));
        } else if (arg == "--split") {
            if (config.imagery.layers.empty()) {
                ok = false;
            } else {
                config.imagery.layers.back().appearance.splitDirection =
                    value == "right" ? cesium_bgfx::ImagerySplitDirection::Right : cesium_bgfx::ImagerySplitDirection::Left;
            }
        } else if (arg == "--style") {
            if (!value.empty() && value[0] == '@') {
                std::ifstream in(value.substr(1));
                config.style.json.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            } else {
                config.style.json = value;
            }
        } else if (arg == "--clip-height") {
            double height = 0.0;
            ok = parseNumber(value, height);
            if (ok) {
                // Keep what is above `height` metres on the ellipsoid, at the camera's target.
                const glm::dvec3 up = cesium_bgfx::vectormath::surfaceNormal(config.camera.longitudeDeg, config.camera.latitudeDeg);
                const glm::dvec3 p = cesium_bgfx::vectormath::toEcef({config.camera.longitudeDeg, config.camera.latitudeDeg, height});
                config.clipping.planes.planes = {cesium_bgfx::ClippingPlane::fromPointNormal(p, up)};
                config.clipping.planes.edgeWidth = 1.0f;
                config.clipping.planes.edgeColor = {1.0f, 0.6f, 0.1f, 1.0f};
            }
        } else if (arg == "--sun-az") {
            ok = parseNumber(value, config.lighting.sunAzimuthDeg);
        } else if (arg == "--sun-el") {
            ok = parseNumber(value, config.lighting.sunElevationDeg);
        } else if (arg == "--geojson") {
            vector.sources.emplace_back(cesium_bgfx::VectorFormat::GeoJson, value);
        } else if (arg == "--kml") {
            vector.sources.emplace_back(cesium_bgfx::VectorFormat::Kml, value);
        } else if (arg == "--czml") {
            vector.sources.emplace_back(cesium_bgfx::VectorFormat::Czml, value);
        } else if (arg == "--model") {
            vector.model = value;
        } else if (arg == "--model-scale") {
            ok = parseNumber(value, vector.modelScale) && vector.modelScale > 0.0;
        } else if (arg == "--time") {
            vector.time = value;
        } else if (arg == "--multiplier") {
            double m = 0.0;
            ok = parseNumber(value, m);
            vector.multiplier = m;
        } else if (arg == "--track") {
            vector.track = value;
        } else if (arg == "--font") {
            config.vector.fontPath = value;
        } else if (arg == "--lon") {
            ok = parseNumber(value, config.camera.longitudeDeg);
            vector.cameraGiven = true;
        } else if (arg == "--lat") {
            ok = parseNumber(value, config.camera.latitudeDeg);
            vector.cameraGiven = true;
        } else if (arg == "--dist") {
            ok = parseNumber(value, config.camera.distance);
            vector.cameraGiven = true;
        } else if (arg == "--heading") {
            ok = parseNumber(value, config.camera.headingDeg);
        } else if (arg == "--pitch") {
            ok = parseNumber(value, config.camera.pitchDeg);
        } else if (arg == "--mode") {
            if (value == "3d") {
                config.scene.mode = cesium_bgfx::SceneMode::Scene3D;
            } else if (value == "2d") {
                config.scene.mode = cesium_bgfx::SceneMode::Scene2D;
            } else if (value == "columbus") {
                config.scene.mode = cesium_bgfx::SceneMode::ColumbusView;
            } else {
                ok = false;
            }
        } else if (arg == "--projection") {
            if (value == "geographic") {
                config.scene.projection = cesium_bgfx::MapProjectionType::Geographic;
            } else if (value == "mercator") {
                config.scene.projection = cesium_bgfx::MapProjectionType::WebMercator;
            } else {
                ok = false;
            }
        } else if (arg == "--morph") {
            ok = parseNumber(value, config.scene.morphDurationSeconds) && config.scene.morphDurationSeconds >= 0.0;
        } else if (arg == "--exaggeration") {
            ok = parseNumber(value, config.scene.terrainExaggeration) && config.scene.terrainExaggeration >= 0.0;
        } else if (arg == "--exaggeration-height") {
            ok = parseNumber(value, config.scene.terrainExaggerationRelativeHeight);
        } else if (arg == "--globe-alpha") {
            ok = parseNumber(value, config.scene.globeTranslucency.frontFaceAlpha) &&
                 config.scene.globeTranslucency.frontFaceAlpha >= 0.0f && config.scene.globeTranslucency.frontFaceAlpha <= 1.0f;
            config.scene.globeTranslucency.enabled = true;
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

// Loads the --geojson / --kml / --czml files and --model into the viewer, and
// (unless the camera was set explicitly) frames the data.
bool loadVectorData(cesium_bgfx::GlobeViewer& viewer, cesium_bgfx::GlobeViewerConfig& config, const VectorArgs& args) {
    using namespace cesium_bgfx;
    double minLon = 1e9, maxLon = -1e9, minLat = 1e9, maxLat = -1e9;
    size_t total = 0;
    const auto include = [&](const LonLatHeight& p) {
        minLon = std::min(minLon, p.lonDeg);
        maxLon = std::max(maxLon, p.lonDeg);
        minLat = std::min(minLat, p.latDeg);
        maxLat = std::max(maxLat, p.latDeg);
    };

    for (const auto& [format, path] : args.sources) {
        VectorSource source;
        source.format = format;
        source.path   = path;
        if (args.clamp) {
            source.defaults.heightMode = HeightMode::ClampToGround;
        }
        const VectorSourceResult result = viewer.addVectorSource(source);
        for (const std::string& warning : result.warnings) {
            std::fprintf(stderr, "%s: warning: %s\n", path.c_str(), warning.c_str());
        }
        for (const std::string& error : result.errors) {
            std::fprintf(stderr, "%s: error: %s\n", path.c_str(), error.c_str());
        }
        if (!result.ok() && result.entityCount == 0) {
            return false;
        }
        std::printf("Loaded %zu entities from %s (layer '%s')\n", result.entityCount, path.c_str(), result.layerId.c_str());
        total += result.entityCount;
    }
    if (args.clamp) {
        // KML / CZML carry their own height modes; --clamp drapes everything.
        for (const std::string& layer : viewer.entities().vectorSources()) {
            viewer.entities().updateVectorSource(layer, [](Entity& e) {
                if (e.billboard) { e.billboard->heightMode = HeightMode::ClampToGround; }
                if (e.label) { e.label->heightMode = HeightMode::ClampToGround; }
                if (e.polyline) { e.polyline->heightMode = HeightMode::ClampToGround; }
                if (e.polygon) { e.polygon->heightMode = HeightMode::ClampToGround; }
                if (e.model) { e.model->heightMode = HeightMode::ClampToGround; }
            });
        }
    }
    if (!args.model.empty()) {
        Entity e;
        e.id   = "model";
        e.name = args.model;
        e.position.value = {config.camera.longitudeDeg, config.camera.latitudeDeg, 0.0};
        ModelGraphics model;
        model.uri        = args.model;
        model.scale      = static_cast<float>(args.modelScale);
        model.heightMode = args.clamp ? HeightMode::ClampToGround : HeightMode::Absolute;
        e.model          = model;
        viewer.addEntity(std::move(e));
        ++total;
    }

    // ---- Time-dynamic simulation: clock, tracked entity, particle systems ----------------
    const auto resolveId = [&](const std::string& wanted) -> EntityId {
        for (const EntityId& id : viewer.entities().entityIds()) {
            if (id == wanted || (id.size() > wanted.size() && id.compare(id.size() - wanted.size(), wanted.size(), wanted) == 0 &&
                                 id[id.size() - wanted.size() - 1] == '/')) {
                return id;
            }
        }
        return {};
    };
    if (!args.time.empty()) {
        const auto time = JulianDate::parseIso8601(args.time);
        if (!time) {
            std::fprintf(stderr, "--time: '%s' is not an ISO 8601 date\n", args.time.c_str());
            return false;
        }
        viewer.setCurrentTime(*time);
    }
    if (args.multiplier) {
        viewer.setClockMultiplier(*args.multiplier);
    }
    if (args.paused) {
        viewer.setShouldAnimate(false);
    } else if (!args.time.empty() || args.multiplier) {
        viewer.setShouldAnimate(true);
    }
    EntityId tracked;
    if (!args.track.empty()) {
        tracked = resolveId(args.track);
        if (tracked.empty()) {
            std::fprintf(stderr, "--track: no entity '%s'\n", args.track.c_str());
            return false;
        }
        viewer.setTrackedEntity(tracked);
    }
    if (args.exhaust) {
        EntityId target = tracked;
        for (const auto& item : viewer.entities().snapshot()) {
            if (target.empty() && item.entity->positionProperty) {
                target = item.id;
            }
        }
        if (target.empty()) {
            std::fprintf(stderr, "--exhaust: no time-dynamic entity to attach to\n");
            return false;
        }
        // Grey smoke that rises a little, thins out and is left behind as the entity flies on.
        viewer.entities().updateEntity(target, [](Entity& e) {
            ParticleSystemGraphics smoke;
            smoke.emissionRate        = 120.0;
            smoke.lifetimeMinSeconds  = 3.0;
            smoke.lifetimeMaxSeconds  = 6.0;
            smoke.startColor          = Color(0.9f, 0.9f, 0.9f, 0.55f);
            smoke.endColor            = Color(0.5f, 0.5f, 0.55f, 0.0f);
            smoke.startSizeMeters     = 8.0f;
            smoke.endSizeMeters       = 90.0f;
            smoke.speedMinMetersPerSecond = 0.5;
            smoke.speedMaxMetersPerSecond = 4.0;
            smoke.coneHalfAngleDeg    = 25.0;
            smoke.gravity             = {0.0, 0.0, 0.4};
            smoke.wind                = {4.0, 0.0, 0.0};
            smoke.emitterHalfExtent   = {3.0, 3.0, 1.0};
            e.particleSystem          = smoke;
        });
        std::printf("Exhaust particles attached to '%s'\n", target.c_str());
    }
    if (args.smoke) {
        Entity e;
        e.id   = "smoke";
        e.name = "Smoke plume";
        e.position.value = {config.camera.longitudeDeg, config.camera.latitudeDeg, 0.0};
        ParticleSystemGraphics smoke;
        smoke.emissionRate        = 60.0;
        smoke.lifetimeMinSeconds  = 6.0;
        smoke.lifetimeMaxSeconds  = 12.0;
        smoke.startColor          = Color(0.25f, 0.25f, 0.27f, 0.7f);
        smoke.endColor            = Color(0.6f, 0.6f, 0.62f, 0.0f);
        smoke.startSizeMeters     = 12.0f;
        smoke.endSizeMeters       = 160.0f;
        smoke.speedMinMetersPerSecond = 6.0;
        smoke.speedMaxMetersPerSecond = 14.0;
        smoke.coneHalfAngleDeg    = 12.0;
        smoke.gravity             = {0.0, 0.0, 0.5};
        smoke.wind                = {6.0, 1.0, 0.0};
        smoke.timeSource          = ParticleTimeSource::Wall; // keeps burning while the clock is paused
        smoke.heightMode          = args.clamp ? HeightMode::ClampToGround : HeightMode::Absolute;
        e.particleSystem          = smoke;
        viewer.addEntity(std::move(e));
        ++total;
    }

    // (An explicit camera pose would let go of a tracked entity, so tracking skips the framing.)
    if (!args.cameraGiven && tracked.empty() && total > 0) {
        for (const auto& item : viewer.entities().snapshot()) {
            const Entity& e = *item.entity;
            if (e.billboard || e.label || e.model) {
                include(e.position.value);
            }
            if (e.polyline) {
                for (const auto& p : e.polyline->positions) { include(p); }
            }
            if (e.polygon && !e.polygon->rings.empty()) {
                for (const auto& p : e.polygon->rings[0]) { include(p); }
            }
        }
        if (minLon <= maxLon) {
            const double lat0   = 0.5 * (minLat + maxLat);
            const double width  = (maxLon - minLon) * 111320.0 * std::cos(lat0 * 3.14159265358979 / 180.0);
            const double height = (maxLat - minLat) * 110574.0;
            GlobeCamera::View view;
            view.longitudeDeg = 0.5 * (minLon + maxLon);
            view.latitudeDeg  = lat0;
            view.distanceMeters = std::max(300.0, 1.6 * std::max(width, height));
            view.pitchDeg     = -60.0;
            config.camera.longitudeDeg = view.longitudeDeg;
            config.camera.latitudeDeg  = view.latitudeDeg;
            config.camera.distance     = view.distanceMeters;
            config.camera.pitchDeg     = view.pitchDeg;
            viewer.setCameraView(view);
        }
    }
    return true;
}

// Warm up (load the scene), then drive the real input path with synthetic mouse events: a left drag
// (spin), a right drag (zoom) and a middle drag (tilt), repeated, saving frames along the way.
int runDragTest(cesium_bgfx::GlobeViewer& viewer, const std::string& dir) {
    if (!viewer.initialize()) {
        return 1;
    }
    for (int i = 0; i < 1200 && viewer.renderFrame(); ++i) {
    }
    using cesium_bgfx::MouseButton;
    auto& input = viewer.input();
    const double cx = static_cast<double>(viewer.config().display.width) / 2.0, cy = static_cast<double>(viewer.config().display.height) / 2.0;
    int shot = 0;
    const auto frames = [&](int n, bool capture) {
        for (int f = 0; f < n; ++f) {
            viewer.renderFrame();
        }
        if (capture) {
            char name[512];
            std::snprintf(name, sizeof name, "%s/drag%03d.png", dir.c_str(), shot++);
            viewer.captureFrame(name);
            for (int f = 0; f < 3; ++f) {
                viewer.renderFrame();
            }
        }
    };
    const auto drag = [&](MouseButton button, double dx, double dy, int steps) {
        input.onCursorPos(cx, cy);
        input.onMouseButton(button, true, 0);
        for (int i = 1; i <= steps; ++i) {
            input.onCursorPos(cx + dx * i / steps, cy + dy * i / steps);
            frames(1, i % 3 == 0);
        }
        input.onMouseButton(button, false, 0);
    };
    for (int round = 0; round < 6; ++round) {
        drag(MouseButton::Left, 300.0, 60.0, 30);   // spin
        drag(MouseButton::Right, 0.0, -80.0, 15);   // zoom in
        drag(MouseButton::Middle, 0.0, 70.0, 15);   // tilt
        drag(MouseButton::Left, -300.0, -40.0, 30);
        drag(MouseButton::Right, 0.0, 120.0, 15);   // zoom out
        frames(60, true);
    }
    viewer.shutdown();
    return 0;
}

#ifdef __ANDROID__
namespace {

void makeDirs(const std::string& path) {
    for (size_t i = 1; i < path.size(); ++i) {
        if (path[i] == '/') {
            ::mkdir(path.substr(0, i).c_str(), 0755);
        }
    }
    ::mkdir(path.c_str(), 0755);
}

// Unpacks the files listed in assets/manifest.txt (shaders and sample data) into the app's
// private storage, since bgfx and the loaders read plain files.
void unpackAssets(const std::string& dest) {
    size_t size = 0;
    char* manifest = static_cast<char*>(SDL_LoadFile("manifest.txt", &size));
    if (!manifest) {
        std::fprintf(stderr, "manifest.txt missing from the APK assets\n");
        return;
    }
    std::string text(manifest, size);
    SDL_free(manifest);
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) {
            end = text.size();
        }
        const std::string name = text.substr(pos, end - pos);
        pos = end + 1;
        if (name.empty()) {
            continue;
        }
        size_t fileSize = 0;
        void* data = SDL_LoadFile(name.c_str(), &fileSize);
        if (!data) {
            std::fprintf(stderr, "asset missing: %s\n", name.c_str());
            continue;
        }
        const std::string out = dest + "/" + name;
        makeDirs(out.substr(0, out.rfind('/')));
        if (FILE* f = std::fopen(out.c_str(), "wb")) {
            std::fwrite(data, 1, fileSize, f);
            std::fclose(f);
        }
        SDL_free(data);
    }
}

// There is no command line on Android: options come from args.txt (see androidArgs below). "@DATA@" expands to the unpacked
// sample data directory.
std::vector<std::string> androidArgs() {
    const std::string root = SDL_GetAndroidInternalStoragePath();
    // stdout/stderr go nowhere on Android: keep them in a file (adb pull) to see what the viewer says.
    if (const char* ext = SDL_GetAndroidExternalStoragePath()) {
        const std::string log = std::string(ext) + "/viewer.log";
        std::freopen(log.c_str(), "w", stdout);
        std::freopen(log.c_str(), "a", stderr);
        std::setvbuf(stdout, nullptr, _IOLBF, 0);
        std::setvbuf(stderr, nullptr, _IOLBF, 0);
    }
    unpackAssets(root);
    setenv("CESIUM_BGFX_SHADER_DIR", (root + "/shaders").c_str(), 1);

    // curl needs one PEM file; Android keeps one file per CA in a hashed directory.
    const std::string caFile = root + "/cacert.pem";
    if (FILE* out = std::fopen(caFile.c_str(), "wb")) {
        for (const char* dir : {"/apex/com.android.conscrypt/cacerts", "/system/etc/security/cacerts"}) {
            if (DIR* d = ::opendir(dir)) {
                while (const dirent* e = ::readdir(d)) {
                    if (e->d_name[0] == '.') {
                        continue;
                    }
                    if (std::ifstream in(std::string(dir) + "/" + e->d_name, std::ios::binary); in) {
                        const std::string pem((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                        std::fwrite(pem.data(), 1, pem.size(), out);
                        std::fputc('\n', out);
                    }
                }
                ::closedir(d);
                break;
            }
        }
        std::fclose(out);
        setenv("CESIUM_BGFX_CA_FILE", caFile.c_str(), 1);
    }

    // Options: the app's own args.txt (written by the in-app panel) wins, then the one in the
    // external files directory (adb push), else a default.
    std::string text = "--renderer vk --quality low --msaa 1";
    std::vector<std::string> candidates{root + "/args.txt"};
    if (const char* ext = SDL_GetAndroidExternalStoragePath()) {
        candidates.push_back(std::string(ext) + "/args.txt");
    }
    for (const std::string& path : candidates) {
        if (std::ifstream in(path); in) {
            text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            break;
        }
    }
    std::vector<std::string> args{"cesium-bgfx-viewer"};
    std::string cur;
    auto flush = [&] {
        if (!cur.empty()) {
            for (size_t at; (at = cur.find("@DATA@")) != std::string::npos;) {
                cur.replace(at, 6, root + "/tests/data");
            }
            args.push_back(cur);
            cur.clear();
        }
    };
    for (char c : text) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            flush();
        } else {
            cur += c;
        }
    }
    flush();
    return args;
}

} // namespace
#endif

int main(int argc, char** argv) {
#ifdef __ANDROID__
    std::vector<std::string> androidArgStrings = androidArgs();
    std::vector<char*> androidArgv;
    for (auto& a : androidArgStrings) {
        androidArgv.push_back(a.data());
    }
    androidArgv.push_back(nullptr);
    argc = static_cast<int>(androidArgStrings.size());
    argv = androidArgv.data();
#endif
    cesium_bgfx::GlobeViewerConfig config;
    config.handleQuitSignals = true;
#if defined(CESIUM_BGFX_VIEWER_PANEL) && !defined(__ANDROID__)
    // Started without options: come back the way the control window was left (quality, scene mode, HUD).
    if (argc <= 1) {
        ViewerPanel::applySavedSettings(config);
    }
#endif

    VectorArgs vectorArgs;
    const ParseResult parsed = parseArgs(argc, argv, config, vectorArgs);
    if (parsed != ParseResult::Run) {
        return parsed == ParseResult::Exit ? 0 : 2;
    }

    std::shared_ptr<cesium_bgfx::Window> window;
    std::shared_ptr<SdlWindow> sdlWindow;
    if (gOffscreen) {
        if (config.screenshot.path.empty()) {
            std::fprintf(stderr, "--offscreen draws nothing to look at: add --screenshot <file.png>\n");
            return 2;
        }
        window = std::make_shared<cesium_bgfx::OffscreenWindow>(config.display.width, config.display.height);
    } else {
        sdlWindow = SdlWindow::create(config.display);
        window = sdlWindow;
    }
    if (!window) {
        return 1;
    }
    cesium_bgfx::GlobeViewer viewer(config, window);
    if (!loadVectorData(viewer, config, vectorArgs)) {
        return 2;
    }
    if (!gDragTestDir.empty()) {
        return runDragTest(viewer, gDragTestDir);
    }
#if defined(CESIUM_BGFX_VIEWER_PANEL) && !defined(__ANDROID__)
    // The control window (token, quality, scene, camera, clock). Not for screenshots or headless runs.
    if (sdlWindow && !gNoPanel && config.screenshot.path.empty()) {
        if (auto panel = ViewerPanel::create(viewer, sdlWindow->windowId(), config.source.ionAccessToken,
                                             config.source.ionAssetId)) {
            sdlWindow->setEventHook([p = panel.get()](const SDL_Event& event) { return p->handleEvent(event); });
            if (!viewer.initialize()) {
                sdlWindow->setEventHook(nullptr);
                return 1;
            }
            while (viewer.renderFrame()) {
                panel->frame();
            }
            viewer.shutdown();
            sdlWindow->setEventHook(nullptr);
            return 0;
        }
    }
#endif
    return viewer.run();
}
