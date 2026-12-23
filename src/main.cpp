#include "AppConfig.h"
#include "BgfxContext.h"
#include "BgfxPrepareRendererResources.h"
#include "GlobeCamera.h"
#include "ThreadPoolTaskProcessor.h"

#include <Cesium3DTilesSelection/Tile.h>
#include <Cesium3DTilesSelection/Tileset.h>
#include <Cesium3DTilesSelection/TilesetExternals.h>
#include <Cesium3DTilesSelection/TilesetOptions.h>
#include <Cesium3DTilesSelection/ViewUpdateResult.h>
#include <CesiumAsync/AsyncSystem.h>
#include <CesiumCurl/CurlAssetAccessor.h>
#include <CesiumUtility/CreditSystem.h>

#include <bgfx/bgfx.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <glm/gtc/type_ptr.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

void printUsage(const char* argv0) {
    std::printf(
        "Usage: %s [options]\n"
        "Options:\n"
        "  --url <tileset_url>         Load 3D Tileset directly from HTTP(S) or file:// URL\n"
        "  --ion-asset <id>            Cesium ion Asset ID (default: 2275207)\n"
        "  --ion-token <token>         Cesium ion Access Token (or set CESIUM_ION_TOKEN env var)\n"
        "  --lon <deg>                 Initial target longitude in degrees (default: -122.4194)\n"
        "  --lat <deg>                 Initial target latitude in degrees  (default: 37.7749)\n"
        "  --dist <meters>             Initial camera distance in meters   (default: 15000)\n"
        "  --renderer <gl|vk|mtl|d3d11> Force bgfx backend renderer\n"
        "  --help                      Show this help message\n",
        argv0);
}

bool parseArgs(int argc, char** argv, cesium_bgfx::AppConfig& config) {
    if (const char* envToken = std::getenv("CESIUM_ION_TOKEN")) {
        config.ionAccessToken = envToken;
    }

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto requireValue = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "Missing value for %s\n", name);
                return nullptr;
            }
            return argv[++i];
        };

        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return false;
        } else if (arg == "--url") {
            if (const char* v = requireValue("--url")) {
                config.tilesetUrl = v;
            } else {
                return false;
            }
        } else if (arg == "--ion-asset") {
            if (const char* v = requireValue("--ion-asset")) {
                config.ionAssetId = std::stoll(v);
            } else {
                return false;
            }
        } else if (arg == "--ion-token") {
            if (const char* v = requireValue("--ion-token")) {
                config.ionAccessToken = v;
            } else {
                return false;
            }
        } else if (arg == "--lon") {
            if (const char* v = requireValue("--lon")) {
                config.initialLongitudeDeg = std::stod(v);
            } else {
                return false;
            }
        } else if (arg == "--lat") {
            if (const char* v = requireValue("--lat")) {
                config.initialLatitudeDeg = std::stod(v);
            } else {
                return false;
            }
        } else if (arg == "--dist") {
            if (const char* v = requireValue("--dist")) {
                config.initialDistance = std::stod(v);
            } else {
                return false;
            }
        } else if (arg == "--renderer") {
            const char* v = requireValue("--renderer");
            if (!v) {
                return false;
            }
            const std::string r = v;
            if (r == "gl" || r == "opengl") {
                config.rendererType = bgfx::RendererType::OpenGL;
            } else if (r == "vk" || r == "vulkan") {
                config.rendererType = bgfx::RendererType::Vulkan;
            } else if (r == "mtl" || r == "metal") {
                config.rendererType = bgfx::RendererType::Metal;
            } else if (r == "d3d11" || r == "dx11") {
                config.rendererType = bgfx::RendererType::Direct3D11;
            } else {
                std::fprintf(stderr, "Unknown renderer '%s'\n", v);
                return false;
            }
        } else {
            std::fprintf(stderr, "Unknown argument: %s\n", arg.c_str());
            printUsage(argv[0]);
            return false;
        }
    }

    return true;
}

} // namespace

int main(int argc, char** argv) {
    cesium_bgfx::AppConfig config;
    if (!parseArgs(argc, argv, config)) {
        return 0;
    }

    // 1. Initialize GLFW window and bgfx graphics context.
    cesium_bgfx::BgfxContext bgfxContext;
    if (!bgfxContext.init(
            config.windowWidth,
            config.windowHeight,
            config.windowTitle,
            config.rendererType)) {
        return 1;
    }

    // 2. Load tile shader program and create uniforms.
    bgfx::ProgramHandle tileProgram = bgfxContext.loadProgram("vs_tile", "fs_tile");
    if (!bgfx::isValid(tileProgram)) {
        std::fprintf(stderr, "Failed to load tile shader program (vs_tile / fs_tile).\n");
        bgfxContext.shutdown();
        return 1;
    }

    bgfx::UniformHandle uTexColor = bgfx::createUniform("s_texColor", bgfx::UniformType::Sampler);
    bgfx::UniformHandle uBaseColorFactor =
        bgfx::createUniform("u_baseColorFactor", bgfx::UniformType::Vec4);
    bgfx::UniformHandle uLightDir = bgfx::createUniform("u_lightDir", bgfx::UniformType::Vec4);

    // 3. Set up Cesium AsyncSystem, CurlAssetAccessor, and BgfxPrepareRendererResources.
    auto pTaskProcessor = std::make_shared<cesium_bgfx::ThreadPoolTaskProcessor>(config.workerThreads);
    CesiumAsync::AsyncSystem asyncSystem(pTaskProcessor);

    CesiumCurl::CurlAssetAccessorOptions curlOptions{};
    curlOptions.userAgent = "cesium-bgfx/0.1";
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

    // View-space directional headlight + ambient term (xyz = light dir, w = ambient)
    const glm::vec4 lightDirView(0.35f, 0.55f, 0.76f, 0.35f);
    const bool homogeneousDepth = bgfx::getCaps()->homogeneousDepth;

    auto lastFrameTime = std::chrono::steady_clock::now();

    // 6. Main render loop.
    while (!glfwWindowShouldClose(bgfxContext.getWindow())) {
        glfwPollEvents();
        if (glfwGetKey(bgfxContext.getWindow(), GLFW_KEY_ESCAPE) == GLFW_PRESS) {
            glfwSetWindowShouldClose(bgfxContext.getWindow(), GLFW_TRUE);
            break;
        }

        const auto now = std::chrono::steady_clock::now();
        const double deltaTime = std::chrono::duration<double>(now - lastFrameTime).count();
        lastFrameTime = now;

        bgfxContext.handleResizeIfNeeded();
        const uint32_t width = bgfxContext.getWidth();
        const uint32_t height = bgfxContext.getHeight();

        camera.update(bgfxContext.getWindow(), deltaTime, width, height);

        // Set RTE view (eye at origin) and altitude-adaptive perspective projection.
        const glm::mat4 viewRte = camera.getViewMatrixRte();
        const glm::mat4 proj = camera.getProjectionMatrix(width, height, homogeneousDepth);
        bgfx::setViewTransform(0, glm::value_ptr(viewRte), glm::value_ptr(proj));
        bgfx::setViewRect(0, 0, 0, static_cast<uint16_t>(width), static_cast<uint16_t>(height));
        bgfx::touch(0);

        uint32_t renderedTiles = 0;
        uint32_t drawCalls = 0;

        asyncSystem.dispatchMainThreadTasks();

        if (tileset) {
            const std::vector<Cesium3DTilesSelection::ViewState> frustums = {
                camera.createCesiumViewState(width, height)};

            // Modern cesium-native equivalent of tileset.updateView(frustums, deltaTime):
            const Cesium3DTilesSelection::ViewUpdateResult& viewUpdate =
                tileset->updateViewGroup(
                    tileset->getDefaultViewGroup(),
                    frustums,
                    static_cast<float>(deltaTime));
            tileset->loadTiles();

            const glm::dvec3 camPosEcef = camera.getPositionEcef();
            const bgfx::TextureHandle fallbackTex = pRendererResources->getFallbackWhiteTexture();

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

                for (const cesium_bgfx::BgfxPrimitiveRenderResource& prim : pResources->primitives) {
                    if (!bgfx::isValid(prim.vbh)) {
                        continue;
                    }

                    // Relative-to-Eye (RTE) origin rebasing in double precision BEFORE float cast!
                    // Subtract camera ECEF position from the tile primitive's ECEF translation.
                    glm::dmat4 modelRte = prim.modelToEcef;
                    modelRte[3] = glm::dvec4(glm::dvec3(modelRte[3]) - camPosEcef, 1.0);
                    const glm::mat4 modelRteFloat(modelRte);

                    bgfx::setTransform(glm::value_ptr(modelRteFloat));
                    bgfx::setVertexBuffer(0, prim.vbh);
                    if (bgfx::isValid(prim.ibh)) {
                        bgfx::setIndexBuffer(prim.ibh);
                    }

                    bgfx::TextureHandle tex = fallbackTex;
                    if (prim.textureIndex >= 0 &&
                        static_cast<size_t>(prim.textureIndex) < pResources->textures.size() &&
                        bgfx::isValid(pResources->textures[static_cast<size_t>(prim.textureIndex)])) {
                        tex = pResources->textures[static_cast<size_t>(prim.textureIndex)];
                    }

                    bgfx::setTexture(0, uTexColor, tex);
                    bgfx::setUniform(uBaseColorFactor, glm::value_ptr(prim.baseColorFactor));
                    bgfx::setUniform(uLightDir, glm::value_ptr(lightDirView));

                    uint64_t state =
                        BGFX_STATE_WRITE_RGB |
                        BGFX_STATE_WRITE_A |
                        BGFX_STATE_WRITE_Z |
                        BGFX_STATE_DEPTH_TEST_LESS |
                        BGFX_STATE_MSAA;

                    if (!prim.doubleSided) {
                        const double det = glm::determinant(glm::dmat3(prim.modelToEcef));
                        state |= (det < 0.0) ? BGFX_STATE_CULL_CCW : BGFX_STATE_CULL_CW;
                    }

                    bgfx::setState(state);
                    bgfx::submit(0, tileProgram);
                    ++drawCalls;
                }
            }
        }

        // Minimal HUD overlay via bgfx debug text.
        bgfx::dbgTextClear();
        bgfx::dbgTextPrintf(
            0, 0, 0x0f,
            "cesium-bgfx [%s] | Tiles: %u | Draws: %u",
            bgfx::getRendererName(bgfx::getRendererType()),
            renderedTiles,
            drawCalls);
        bgfx::dbgTextPrintf(
            0, 1, 0x07,
            "Target: (%.4f deg, %.4f deg) | Alt: %.1f m | Near/Far: %.2f / %.0f m",
            camera.getTargetLongitudeDeg(),
            camera.getTargetLatitudeDeg(),
            camera.getAltitudeMeters(),
            camera.getNearPlane(),
            camera.getFarPlane());
        bgfx::dbgTextPrintf(
            0, 2, 0x08,
            "Controls: LMB Drag=Pan | RMB/Shift+LMB=Orbit | Scroll=Zoom | WASD/QE=Move | R=Reset | ESC=Quit");

        bgfx::frame();
    }

    // 7. Clean shutdown: destroy Tileset and drain async destruction BEFORE bgfx::shutdown().
    if (tileset) {
        auto destructionFuture = tileset->getAsyncDestructionCompleteEvent();
        tileset.reset();
        while (!destructionFuture.isReady()) {
            asyncSystem.dispatchMainThreadTasks();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    pRendererResources->shutdownGpuResources();
    bgfx::destroy(uLightDir);
    bgfx::destroy(uBaseColorFactor);
    bgfx::destroy(uTexColor);
    bgfx::destroy(tileProgram);
    bgfxContext.shutdown();

    return 0;
}
