#include <cesium_bgfx/AppConfig.h>
#include <cesium_bgfx/BgfxContext.h>
#include <cesium_bgfx/BgfxPrepareRendererResources.h>
#include <cesium_bgfx/GlobeCamera.h>
#include <cesium_bgfx/SkyRenderer.h>
#include <cesium_bgfx/ThreadPoolTaskProcessor.h>
#include <cesium_bgfx/TilePicker.h>

#include <Cesium3DTilesSelection/Tile.h>
#include <Cesium3DTilesSelection/Tileset.h>
#include <Cesium3DTilesSelection/TilesetExternals.h>
#include <Cesium3DTilesSelection/TilesetOptions.h>
#include <Cesium3DTilesSelection/ViewUpdateResult.h>
#include <CesiumAsync/AsyncSystem.h>
#include <CesiumCurl/CurlAssetAccessor.h>
#include <CesiumGeospatial/Ellipsoid.h>
#include <CesiumGeospatial/GlobeTransforms.h>
#include <CesiumRasterOverlays/IonRasterOverlay.h>
#include <CesiumRasterOverlays/TileMapServiceRasterOverlay.h>
#include <CesiumUtility/CreditSystem.h>

#include <bgfx/bgfx.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <glm/gtc/type_ptr.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr double kDegToRad = 3.14159265358979323846 / 180.0;

// Set by SIGINT / SIGTERM so the render loop can exit and release resources.
volatile std::sig_atomic_t gQuitRequested = 0;

extern "C" void requestQuit(int /*signal*/) {
    gQuitRequested = 1;
}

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

// Credits arrive as HTML snippets; reduce them to plain text for the HUD. Logo
// credits are images, so fall back to their alt text.
std::string htmlToText(const std::string& html) {
    std::string text;
    size_t i = 0;
    while (i < html.size()) {
        if (html[i] != '<') {
            text += html[i++];
            continue;
        }
        const size_t end = html.find('>', i);
        if (end == std::string::npos) {
            break;
        }
        const std::string tag = html.substr(i, end - i);
        const size_t alt = tag.find("alt=\"");
        if (alt != std::string::npos) {
            const size_t start = alt + 5;
            text += tag.substr(start, tag.find('"', start) - start);
        }
        i = end + 1;
    }
    return text;
}

std::string collectCredits(CesiumUtility::CreditSystem& creditSystem) {
    std::string line;
    for (const CesiumUtility::Credit& credit : creditSystem.getSnapshot().currentCredits) {
        const std::string text = htmlToText(creditSystem.getHtml(credit));
        if (!text.empty()) {
            line += (line.empty() ? "" : " | ") + text;
        }
    }
    return line;
}

glm::vec3 computeSunDirectionEcef(
    const glm::dvec3& cameraPosEcef,
    double azimuthDeg,
    double elevationDeg) {
    const double az = azimuthDeg * kDegToRad;
    const double el = elevationDeg * kDegToRad;
    const double cosEl = std::cos(el);
    const glm::dvec3 sunEnu(
        std::sin(az) * cosEl,  // East
        std::cos(az) * cosEl,  // North
        std::sin(el));         // Up

    const glm::dmat4 enuToEcef =
        CesiumGeospatial::GlobeTransforms::eastNorthUpToFixedFrame(
            cameraPosEcef,
            CesiumGeospatial::Ellipsoid::WGS84);
    const glm::dvec3 sunEcef = glm::normalize(glm::dmat3(enuToEcef) * sunEnu);
    return glm::vec3(sunEcef);
}

void logPickResult(const cesium_bgfx::PickResult& pick) {
    if (!pick.hit) {
        std::printf("[Pick] No hit.\n");
        return;
    }
    std::printf(
        "[Pick] %s | Lat: %.6f deg, Lon: %.6f deg, Height: %.2f m",
        pick.hitGeometry ? "Geometry" : "Ellipsoid",
        pick.latitudeDeg,
        pick.longitudeDeg,
        pick.heightMeters);
    if (pick.pTile) {
        std::printf(" | Tile: %p", static_cast<const void*>(pick.pTile));
    }
    if (pick.featureId >= 0) {
        std::printf(" | FeatureID: %lld", static_cast<long long>(pick.featureId));
    }
    std::printf("\n");

    for (const auto& [key, val] : pick.metadata) {
        std::printf("  - %s: %s\n", key.c_str(), val.c_str());
    }
    std::fflush(stdout);
}

} // namespace

int main(int argc, char** argv) {
    cesium_bgfx::AppConfig config;
    const ParseResult parsed = parseArgs(argc, argv, config);
    if (parsed != ParseResult::Run) {
        return parsed == ParseResult::Exit ? 0 : 2;
    }

    // 1. Initialize GLFW window and bgfx graphics context.
    cesium_bgfx::BgfxContext bgfxContext;
    if (!bgfxContext.init(
            config.windowWidth,
            config.windowHeight,
            config.windowTitle,
            config.rendererType,
            config.msaaSamples)) {
        return 1;
    }
    if (config.rendererType != bgfx::RendererType::Count &&
        bgfx::getRendererType() != config.rendererType) {
        std::fprintf(
            stderr,
            "Warning: %s is unavailable here; using %s instead.\n",
            bgfx::getRendererName(config.rendererType),
            bgfx::getRendererName(bgfx::getRendererType()));
    }

    // Opaque geometry and sky go to the first view; blended geometry goes to a
    // second one, drawn afterwards from far to near.
    constexpr bgfx::ViewId kMainView = 0;
    constexpr bgfx::ViewId kBlendView = 1;
    bgfx::setViewMode(kBlendView, bgfx::ViewMode::DepthDescending);

    // 2. Load tile PBR shader program, sky renderer, and uniforms.
    bgfx::ProgramHandle tileProgram = bgfxContext.loadProgram("vs_tile", "fs_tile");
    if (!bgfx::isValid(tileProgram)) {
        std::fprintf(stderr, "Failed to load tile shader program (vs_tile / fs_tile).\n");
        bgfxContext.shutdown();
        return 1;
    }

    cesium_bgfx::SkyRenderer skyRenderer;
    if (!skyRenderer.init(bgfxContext)) {
        std::fprintf(stderr, "Failed to initialize SkyRenderer.\n");
    }

    bgfx::UniformHandle uTexColor = bgfx::createUniform("s_texColor", bgfx::UniformType::Sampler);
    bgfx::UniformHandle uTexMR    = bgfx::createUniform("s_texMetallicRoughness", bgfx::UniformType::Sampler);
    bgfx::UniformHandle uTexNorm  = bgfx::createUniform("s_texNormal", bgfx::UniformType::Sampler);
    bgfx::UniformHandle uTexEmis  = bgfx::createUniform("s_texEmissive", bgfx::UniformType::Sampler);
    bgfx::UniformHandle uTexOv0   = bgfx::createUniform("s_texOverlay0", bgfx::UniformType::Sampler);
    bgfx::UniformHandle uTexOv1   = bgfx::createUniform("s_texOverlay1", bgfx::UniformType::Sampler);

    bgfx::UniformHandle uBaseColorFactor = bgfx::createUniform("u_baseColorFactor", bgfx::UniformType::Vec4);
    bgfx::UniformHandle uPbrFactors      = bgfx::createUniform("u_pbrFactors",      bgfx::UniformType::Vec4);
    bgfx::UniformHandle uEmissiveFactor  = bgfx::createUniform("u_emissiveFactor",  bgfx::UniformType::Vec4);
    bgfx::UniformHandle uSunDirIntensity = bgfx::createUniform("u_sunDirIntensity", bgfx::UniformType::Vec4);
    bgfx::UniformHandle uSunColorAmbient = bgfx::createUniform("u_sunColorAmbient", bgfx::UniformType::Vec4);
    bgfx::UniformHandle uOv0Transform    = bgfx::createUniform("u_overlay0Transform", bgfx::UniformType::Vec4);
    bgfx::UniformHandle uOv1Transform    = bgfx::createUniform("u_overlay1Transform", bgfx::UniformType::Vec4);
    bgfx::UniformHandle uOverlayFlags    = bgfx::createUniform("u_overlayFlags",    bgfx::UniformType::Vec4);
    bgfx::UniformHandle uCameraUp        = bgfx::createUniform("u_cameraUp",        bgfx::UniformType::Vec4);
    bgfx::UniformHandle uMaterialFlags   = bgfx::createUniform("u_materialFlags",   bgfx::UniformType::Vec4);

    // 3. Set up Cesium AsyncSystem, CurlAssetAccessor, and BgfxPrepareRendererResources.
    auto pTaskProcessor = std::make_shared<cesium_bgfx::ThreadPoolTaskProcessor>(config.workerThreads);
    CesiumAsync::AsyncSystem asyncSystem(pTaskProcessor);

    CesiumCurl::CurlAssetAccessorOptions curlOptions{};
    curlOptions.userAgent = "cesium-bgfx/0.2";
    for (const char* caPath : {
             "/etc/ssl/certs/ca-certificates.crt",
             "/etc/pki/tls/certs/ca-bundle.crt",
             "/etc/ssl/cert.pem"}) {
        if (std::filesystem::exists(caPath)) {
            curlOptions.certificateFile = caPath;
            break;
        }
    }
    auto pAssetAccessor = std::make_shared<CesiumCurl::CurlAssetAccessor>(curlOptions);

    auto pRendererResources = std::make_shared<cesium_bgfx::BgfxPrepareRendererResources>();
    pRendererResources->initGpuResources();

    auto pCreditSystem = std::make_shared<CesiumUtility::CreditSystem>();

    Cesium3DTilesSelection::TilesetExternals externals{
        pAssetAccessor,
        pRendererResources,
        asyncSystem,
        pCreditSystem};

    Cesium3DTilesSelection::TilesetOptions tilesetOptions{};
    tilesetOptions.maximumScreenSpaceError = config.maximumScreenSpaceError;
    tilesetOptions.maximumCachedBytes = config.maximumCachedBytes;
    tilesetOptions.maximumSimultaneousTileLoads = config.maximumSimultaneousTileLoads;
    tilesetOptions.loadingDescendantLimit = 40;
    // Siblings outside the view cost bandwidth without adding detail on screen
    // (CesiumJS does not preload them either).
    tilesetOptions.preloadSiblings = false;
    tilesetOptions.contentOptions.ktx2TranscodeTargets =
        cesium_bgfx::BgfxPrepareRendererResources::queryKtx2TranscodeTargets();
    tilesetOptions.loadErrorCallback = [](const Cesium3DTilesSelection::TilesetLoadFailureDetails& details) {
        std::fprintf(
            stderr,
            "[Cesium Tileset Load Error] HTTP %d: %s\n",
            details.statusCode,
            details.message.c_str());
    };

    // 4. Instantiate Cesium Tileset from URL or Cesium ion.
    std::unique_ptr<Cesium3DTilesSelection::Tileset> tileset;
    if (!config.tilesetUrl.empty()) {
        std::printf("Streaming 3D Tileset from URL: %s\n", config.tilesetUrl.c_str());
        tileset = std::make_unique<Cesium3DTilesSelection::Tileset>(
            externals,
            config.tilesetUrl,
            tilesetOptions);
    } else if (!config.ionAccessToken.empty()) {
        std::printf("Streaming 3D Tileset from Cesium ion Asset ID: %lld\n",
                    static_cast<long long>(config.ionAssetId));
        tileset = std::make_unique<Cesium3DTilesSelection::Tileset>(
            externals,
            config.ionAssetId,
            config.ionAccessToken,
            tilesetOptions);
    } else {
        std::printf(
            "Note: No --url or --ion-token / CESIUM_ION_TOKEN supplied.\n"
            "Pass --url <tileset.json> or --ion-token <token> to stream a 3D Tileset.\n");
    }

    // Attach optional Raster Overlay (imagery draping)
    CesiumRasterOverlays::RasterOverlayOptions overlayOptions{};
    overlayOptions.maximumScreenSpaceError = config.overlayMaximumScreenSpaceError;
    overlayOptions.maximumTextureSize = std::min<int32_t>(
        config.overlayMaximumTextureSize,
        static_cast<int32_t>(bgfx::getCaps()->limits.maxTextureSize));
    if (tileset) {
        if (config.overlayIonAssetId > 0 && !config.ionAccessToken.empty()) {
            std::printf("Attaching Cesium ion Raster Overlay Asset ID: %lld\n",
                        static_cast<long long>(config.overlayIonAssetId));
            tileset->getOverlays().add(new CesiumRasterOverlays::IonRasterOverlay(
                "IonOverlay",
                config.overlayIonAssetId,
                config.ionAccessToken,
                overlayOptions));
        } else if (config.overlayIonAssetId > 0) {
            std::fprintf(stderr, "Warning: --overlay-ion needs --ion-token; overlay ignored.\n");
        } else if (!config.overlayTmsUrl.empty()) {
            std::printf("Attaching TMS Raster Overlay: %s\n", config.overlayTmsUrl.c_str());
            tileset->getOverlays().add(new CesiumRasterOverlays::TileMapServiceRasterOverlay(
                "TmsOverlay",
                config.overlayTmsUrl,
                {},
                {},
                overlayOptions));
        }
    }

    // 5. Set up double-precision WGS84 globe camera.
    cesium_bgfx::GlobeCamera camera;
    camera.setTarget(
        config.initialLongitudeDeg,
        config.initialLatitudeDeg,
        config.initialTargetHeight,
        config.initialDistance,
        config.initialHeadingDeg,
        config.initialPitchDeg);
    camera.attachToWindow(bgfxContext.getWindow());

    const bool homogeneousDepth = bgfx::getCaps()->homogeneousDepth;
    auto lastFrameTime = std::chrono::steady_clock::now();

    // Screenshot mode: no HUD; capture after the view has been fully loaded for
    // a run of consecutive frames, then exit two frames later (bgfx delivers
    // the capture asynchronously).
    const bool screenshotMode = !config.screenshotPath.empty();
    if (screenshotMode) {
        bgfx::setDebug(BGFX_DEBUG_NONE);
    }
    uint32_t settledFrames = 0;
    int32_t framesUntilExit = -1;
    const auto screenshotStart = std::chrono::steady_clock::now();
    double nextProgressLog = 5.0;
    uint64_t framesSinceLog = 0;
    const double kScreenshotTimeoutSec = config.screenshotTimeoutSec;
    bool loggedRootTile = false;

    cesium_bgfx::PickResult lastPick;
    bool prevPKey = false;
    bool prevLeftClick = false;
    double pressMouseX = 0.0;
    double pressMouseY = 0.0;
    std::vector<Cesium3DTilesSelection::Tile::ConstPointer> lastRenderedTiles;

    std::signal(SIGINT, requestQuit);
    std::signal(SIGTERM, requestQuit);

    // 6. Main render loop.
    while (!gQuitRequested && !glfwWindowShouldClose(bgfxContext.getWindow())) {
        glfwPollEvents();
        GLFWwindow* window = bgfxContext.getWindow();
        if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS) {
            glfwSetWindowShouldClose(window, GLFW_TRUE);
            break;
        }

        const auto now = std::chrono::steady_clock::now();
        const double deltaTime = std::chrono::duration<double>(now - lastFrameTime).count();
        lastFrameTime = now;

        // Interactive sun controls: [ / ] for azimuth, - / = for elevation
        if (glfwGetKey(window, GLFW_KEY_LEFT_BRACKET) == GLFW_PRESS) {
            config.sunAzimuthDeg -= 45.0 * deltaTime;
        }
        if (glfwGetKey(window, GLFW_KEY_RIGHT_BRACKET) == GLFW_PRESS) {
            config.sunAzimuthDeg += 45.0 * deltaTime;
        }
        if (glfwGetKey(window, GLFW_KEY_MINUS) == GLFW_PRESS) {
            config.sunElevationDeg = std::max(2.0, config.sunElevationDeg - 30.0 * deltaTime);
        }
        if (glfwGetKey(window, GLFW_KEY_EQUAL) == GLFW_PRESS) {
            config.sunElevationDeg = std::min(89.0, config.sunElevationDeg + 30.0 * deltaTime);
        }

        bgfxContext.handleResizeIfNeeded();
        const uint32_t width = bgfxContext.getWidth();
        const uint32_t height = bgfxContext.getHeight();

        camera.update(window, deltaTime, width, height);

        // Picking trigger: 'P' key or quick Left-Click (release within 4px of press)
        double curMouseX = 0.0, curMouseY = 0.0;
        glfwGetCursorPos(window, &curMouseX, &curMouseY);

        const bool pKey = (glfwGetKey(window, GLFW_KEY_P) == GLFW_PRESS);
        const bool leftClick = (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS);
        bool triggerPick = (pKey && !prevPKey);
        if (leftClick && !prevLeftClick) {
            pressMouseX = curMouseX;
            pressMouseY = curMouseY;
        } else if (!leftClick && prevLeftClick) {
            const double dx = curMouseX - pressMouseX;
            const double dy = curMouseY - pressMouseY;
            if ((dx * dx + dy * dy) < 16.0) {
                triggerPick = true;
            }
        }
        prevPKey = pKey;
        prevLeftClick = leftClick;

        if (triggerPick) {
            // Cursor positions are in window coordinates, which differ from
            // framebuffer pixels on scaled (HiDPI) displays.
            int windowWidth = 0;
            int windowHeight = 0;
            glfwGetWindowSize(window, &windowWidth, &windowHeight);
            lastPick = cesium_bgfx::TilePicker::pick(
                camera,
                curMouseX,
                curMouseY,
                static_cast<uint32_t>(std::max(1, windowWidth)),
                static_cast<uint32_t>(std::max(1, windowHeight)),
                lastRenderedTiles);
            logPickResult(lastPick);
        }

        // Compute sun direction in ECEF around camera's local ENU frame.
        const glm::vec3 sunDirEcef = computeSunDirectionEcef(
            camera.getPositionEcef(),
            config.sunAzimuthDeg,
            config.sunElevationDeg);
        const glm::vec4 sunDirIntensity(sunDirEcef, config.sunIntensity);
        const glm::vec4 sunColorAmbient(1.0f, 0.96f, 0.90f, config.ambientStrength);
        const glm::vec4 camLocalUp(glm::vec3(camera.getLocalUpEcef()), 0.0f);

        // Set RTE view (eye at origin) and altitude-adaptive perspective projection.
        const glm::mat4 viewRte = camera.getViewMatrixRte();
        const glm::mat4 proj = camera.getProjectionMatrix(width, height, homogeneousDepth);
        for (const bgfx::ViewId view : {kMainView, kBlendView}) {
            bgfx::setViewTransform(view, glm::value_ptr(viewRte), glm::value_ptr(proj));
            bgfx::setViewRect(view, 0, 0, static_cast<uint16_t>(width), static_cast<uint16_t>(height));
        }
        bgfx::touch(kMainView);

        // Render procedural sky dome & horizon glow first (depth write off).
        skyRenderer.render(kMainView, camera, width, height, sunDirEcef);

        uint32_t renderedTiles = 0;
        uint32_t drawCalls = 0;

        asyncSystem.dispatchMainThreadTasks();

        if (tileset) {
            const std::vector<Cesium3DTilesSelection::ViewState> frustums = {
                camera.createCesiumViewState(width, height)};

            const Cesium3DTilesSelection::ViewUpdateResult& viewUpdate =
                tileset->updateViewGroup(
                    tileset->getDefaultViewGroup(),
                    frustums,
                    static_cast<float>(deltaTime));
            tileset->loadTiles();

            lastRenderedTiles = viewUpdate.tilesToRenderThisFrame;

            const glm::dvec3 camPosEcef = camera.getPositionEcef();
            const bgfx::TextureHandle whiteTex  = pRendererResources->getFallbackWhiteTexture();
            const bgfx::TextureHandle normalTex = pRendererResources->getFallbackNormalTexture();

            for (const Cesium3DTilesSelection::Tile::ConstPointer& pTile :
                 viewUpdate.tilesToRenderThisFrame) {
                if (!pTile) {
                    continue;
                }
                const Cesium3DTilesSelection::TileRenderContent* pRenderContent =
                    pTile->getContent().getRenderContent();
                if (!pRenderContent) {
                    continue;
                }
                const auto* pResources =
                    static_cast<const cesium_bgfx::BgfxTileRenderResources*>(
                        pRenderContent->getRenderResources());
                if (!pResources) {
                    continue;
                }

                ++renderedTiles;

                const auto& ov0 = pResources->rasterOverlays[0];
                const auto& ov1 = pResources->rasterOverlays[1];
                const glm::vec4 ov0Transform(ov0.translation, ov0.scale);
                const glm::vec4 ov1Transform(ov1.translation, ov1.scale);
                const glm::vec4 ovFlags(
                    ov0.active ? 1.0f : 0.0f,
                    ov1.active ? 1.0f : 0.0f,
                    static_cast<float>(camera.getAltitudeMeters()),
                    config.fogDensity);

                auto resolveTex = [&](int32_t idx, bgfx::TextureHandle fallback) {
                    if (idx >= 0 &&
                        static_cast<size_t>(idx) < pResources->textures.size() &&
                        bgfx::isValid(pResources->textures[static_cast<size_t>(idx)])) {
                        return pResources->textures[static_cast<size_t>(idx)];
                    }
                    return fallback;
                };

                for (const cesium_bgfx::BgfxPrimitiveRenderResource& prim : pResources->primitives) {
                    if (!bgfx::isValid(prim.vbh)) {
                        continue;
                    }

                    // Relative-to-Eye (RTE) origin rebasing in double precision BEFORE float cast!
                    glm::dmat4 modelRte = prim.modelToEcef;
                    modelRte[3] = glm::dvec4(glm::dvec3(modelRte[3]) - camPosEcef, 1.0);
                    const glm::mat4 modelRteFloat(modelRte);

                    bgfx::setTransform(glm::value_ptr(modelRteFloat));
                    bgfx::setVertexBuffer(0, prim.vbh);
                    if (bgfx::isValid(prim.ibh)) {
                        bgfx::setIndexBuffer(prim.ibh);
                    }

                    bgfx::setTexture(0, uTexColor, resolveTex(prim.baseColorTexIndex, whiteTex));
                    bgfx::setTexture(1, uTexMR,    resolveTex(prim.metallicRoughnessTexIndex, whiteTex));
                    bgfx::setTexture(2, uTexNorm,  resolveTex(prim.normalTexIndex, normalTex));
                    bgfx::setTexture(3, uTexEmis,  resolveTex(prim.emissiveTexIndex, whiteTex));
                    bgfx::setTexture(4, uTexOv0,   ov0.active ? ov0.texture : whiteTex);
                    bgfx::setTexture(5, uTexOv1,   ov1.active ? ov1.texture : whiteTex);

                    const glm::vec4 pbrFactors(
                        prim.metallicFactor,
                        prim.roughnessFactor,
                        prim.normalScale,
                        (prim.normalTexIndex >= 0) ? 1.0f : 0.0f);
                    const glm::vec4 emissiveFactor(prim.emissiveFactor, 0.0f);

                    bgfx::setUniform(uBaseColorFactor, glm::value_ptr(prim.baseColorFactor));
                    bgfx::setUniform(uPbrFactors,      glm::value_ptr(pbrFactors));
                    bgfx::setUniform(uEmissiveFactor,  glm::value_ptr(emissiveFactor));
                    bgfx::setUniform(uSunDirIntensity, glm::value_ptr(sunDirIntensity));
                    bgfx::setUniform(uSunColorAmbient, glm::value_ptr(sunColorAmbient));
                    bgfx::setUniform(uOv0Transform,    glm::value_ptr(ov0Transform));
                    bgfx::setUniform(uOv1Transform,    glm::value_ptr(ov1Transform));
                    bgfx::setUniform(uOverlayFlags,    glm::value_ptr(ovFlags));
                    bgfx::setUniform(uCameraUp,        glm::value_ptr(camLocalUp));

                    const glm::vec4 materialFlags(
                        prim.alphaCutoff,
                        prim.unlit ? 1.0f : 0.0f,
                        prim.alphaBlend ? 1.0f : 0.0f,
                        0.0f);
                    bgfx::setUniform(uMaterialFlags,   glm::value_ptr(materialFlags));

                    uint64_t state =
                        BGFX_STATE_WRITE_RGB |
                        BGFX_STATE_WRITE_A |
                        BGFX_STATE_DEPTH_TEST_LESS |
                        BGFX_STATE_MSAA;
                    state |= prim.alphaBlend ? BGFX_STATE_BLEND_ALPHA : BGFX_STATE_WRITE_Z;

                    if (!prim.doubleSided) {
                        const double det = glm::determinant(glm::dmat3(prim.modelToEcef));
                        state |= (det < 0.0) ? BGFX_STATE_CULL_CCW : BGFX_STATE_CULL_CW;
                    }

                    bgfx::setState(state);
                    if (prim.alphaBlend) {
                        const float distance = glm::length(glm::vec3(modelRteFloat[3]));
                        bgfx::submit(kBlendView, tileProgram, static_cast<uint32_t>(distance));
                    } else {
                        bgfx::submit(kMainView, tileProgram);
                    }
                    ++drawCalls;
                }
            }
        }

        // HUD overlay via bgfx debug text.
        bgfx::dbgTextClear();
        bgfx::dbgTextPrintf(
            0, 0, 0x0f,
            "cesium-bgfx [%s] | Tiles: %u | Draws: %u | Sun Az/El: %.0f / %.0f deg",
            bgfx::getRendererName(bgfx::getRendererType()),
            renderedTiles,
            drawCalls,
            config.sunAzimuthDeg,
            config.sunElevationDeg);
        bgfx::dbgTextPrintf(
            0, 1, 0x07,
            "Target: (%.4f, %.4f) | Alt: %.1f m | Near/Far: %.2f / %.0f m",
            camera.getTargetLongitudeDeg(),
            camera.getTargetLatitudeDeg(),
            camera.getAltitudeMeters(),
            camera.getNearPlane(),
            camera.getFarPlane());
        if (lastPick.hit) {
            bgfx::dbgTextPrintf(
                0, 2, 0x0a,
                "Pick [%s]: Lat %.5f, Lon %.5f, H %.1fm | FeatureID: %lld | Props: %zu",
                lastPick.hitGeometry ? "Mesh" : "WGS84",
                lastPick.latitudeDeg,
                lastPick.longitudeDeg,
                lastPick.heightMeters,
                static_cast<long long>(lastPick.featureId),
                lastPick.metadata.size());
        }
        bgfx::dbgTextPrintf(
            0, 3, 0x08,
            "LMB=Pan | RMB=Orbit | Scroll=Zoom | Click/P=Pick | [/] & -/==Sun | R=Reset | ESC=Quit");

        // Data providers (Cesium ion, Google) require their attribution on screen.
        const std::string credits = collectCredits(*pCreditSystem);
        if (!credits.empty()) {
            const bgfx::Stats* stats = bgfx::getStats();
            const uint16_t lastRow = stats->textHeight > 0 ? stats->textHeight - 1 : 0;
            bgfx::dbgTextPrintf(0, lastRow, 0x0f, "%s", credits.c_str());
        }

        if (screenshotMode && tileset) {
            if (framesUntilExit < 0) {
                const float progress = tileset->computeLoadProgress();
                const double elapsed =
                    std::chrono::duration<double>(now - screenshotStart).count();
                ++framesSinceLog;
                if (elapsed >= nextProgressLog) {
                    std::printf(
                        "Loading: %.1f%% after %.0f s (%.1f fps, %zu tiles drawn)\n",
                        progress,
                        elapsed,
                        static_cast<double>(framesSinceLog) / 5.0,
                        lastRenderedTiles.size());
                    std::fflush(stdout);
                    framesSinceLog = 0;
                    nextProgressLog += 5.0;
                }
                const bool settled = progress >= 100.0f && !lastRenderedTiles.empty();
                settledFrames = settled ? settledFrames + 1 : 0;
                const bool timedOut = elapsed >= kScreenshotTimeoutSec;
                if (timedOut) {
                    std::fprintf(stderr, "Screenshot: load did not settle in %.0f s; capturing anyway.\n", elapsed);
                }
                if (settledFrames >= 60 || timedOut) {
                    bgfx::requestScreenShot(BGFX_INVALID_HANDLE, config.screenshotPath.c_str());
                    framesUntilExit = 3;
                }
            } else if (framesUntilExit-- == 0) {
                gQuitRequested = 1;
            }
        }

        bgfx::frame();

        if (!loggedRootTile && tileset && tileset->getRootTile()) {
            loggedRootTile = true;
            std::printf("[Tileset] Root tile loaded; streaming geometry...\n");
            std::fflush(stdout);
        }
    }

    // 7. Clean shutdown: destroy Tileset and drain async destruction BEFORE bgfx::shutdown().
    if (tileset) {
        // Release tile references first: they must not outlive the tileset.
        lastRenderedTiles.clear();
        lastPick.pTile = nullptr;
        auto destructionFuture = tileset->getAsyncDestructionCompleteEvent();
        tileset.reset();
        while (!destructionFuture.isReady()) {
            asyncSystem.dispatchMainThreadTasks();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    pRendererResources->shutdownGpuResources();
    skyRenderer.shutdown();

    auto destroyUniform = [](bgfx::UniformHandle& h) {
        if (bgfx::isValid(h)) {
            bgfx::destroy(h);
            h = BGFX_INVALID_HANDLE;
        }
    };
    destroyUniform(uMaterialFlags);
    destroyUniform(uCameraUp);
    destroyUniform(uOverlayFlags);
    destroyUniform(uOv1Transform);
    destroyUniform(uOv0Transform);
    destroyUniform(uSunColorAmbient);
    destroyUniform(uSunDirIntensity);
    destroyUniform(uEmissiveFactor);
    destroyUniform(uPbrFactors);
    destroyUniform(uBaseColorFactor);
    destroyUniform(uTexOv1);
    destroyUniform(uTexOv0);
    destroyUniform(uTexEmis);
    destroyUniform(uTexNorm);
    destroyUniform(uTexMR);
    destroyUniform(uTexColor);

    bgfx::destroy(tileProgram);
    bgfxContext.shutdown();

    return 0;
}
