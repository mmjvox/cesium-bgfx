#include "EntityRenderer.h"
#include "SceneUniforms.h"

#include "FontAtlas.h"

#include <cesium_bgfx/SampledPositionProperty.h>
#include <cesium_bgfx/VectorMath.h>

#include <CesiumGeospatial/Ellipsoid.h>
#include <CesiumGeospatial/GlobeTransforms.h>
#include <CesiumGltfReader/GltfReader.h>
#include <CesiumImage/ImageAsset.h>
#include <CesiumImage/ImageDecoder.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/mat4x4.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <unordered_set>

namespace cesium_bgfx {

namespace {

constexpr double kPi       = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr size_t kLineGroupSegments = 255;  // segments per line chunk (own float origin)
constexpr size_t kMaxQuadsPerChunk  = 16384; // shared 16-bit quad index buffer
constexpr double kBuildBudgetSeconds = 0.005;
constexpr double kEpochIntervalSeconds = 1.5;
constexpr size_t kMaxPathSegments      = 2048; // per path, per frame
constexpr uint32_t kMaxParticles       = 8192; // pool slots of one emitter (quads share the 16-bit quad index buffer)

using SteadyClock = std::chrono::steady_clock;

struct VecVertex {
    float x, y, z;
    float nx, ny, nz;
    float u, v;
    uint32_t abgr;
};

// Second vertex stream of a chunk: the vertex (and, for lines, the other end of
// the segment) on the flat map, relative to the chunk's map origin.
struct MapVertex {
    float x, y, h;
    float ox, oy, oh;
};

enum class Kind : int { Fill = 0, Line = 1, Sprite = 2, Text = 3 };

struct Chunk {
    Kind kind = Kind::Fill;
    // GPU
    bgfx::VertexBufferHandle vbh = BGFX_INVALID_HANDLE;
    bgfx::IndexBufferHandle ibh  = BGFX_INVALID_HANDLE; // fills only; quads use the shared buffer
    bgfx::VertexBufferHandle mapVbh = BGFX_INVALID_HANDLE;
    uint32_t indexCount          = 0;
    // CPU data until uploaded
    std::vector<VecVertex> vertices;
    std::vector<uint16_t> indices;
    // Draw state
    glm::dvec3 center{0.0};
    glm::dvec3 mapOrigin{0.0}; // `center` on the map: x, y, height
    glm::vec3 up{0.0f, 0.0f, 1.0f}; // surface normal at `center`
    glm::vec4 tint{1.0f};
    glm::vec4 color2{0.0f};
    float width = 1.0f;   // line width (px)
    float dash  = 0.0f;   // dash length (px), 0 = solid
    float glow  = 0.0f;
    float outline = 0.0f; // text outline, SDF units
    bool snap     = false;
    float biasBase = 0.0f, biasPerMeter = 0.0f;
    std::string imageKey; // sprite image
    bool useFontAtlas = false;
    FabricPacked fabric;  // Fabric material (layerCount 0 = none)
    // Point-like chunks (sprite / text)
    bool isPoint    = false;
    bool declutter  = false;
    std::optional<ScaleByDistance> scaleByDistance;
    glm::vec4 rect{0.0f}; // l, b, r, t in px from the anchor at scale 1
    int shapeSlot = -1;
    // Per frame
    bool hidden = false;
    float scale = 1.0f;
    double distance = 0.0;
};

struct Image {
    bgfx::TextureHandle texture = BGFX_INVALID_HANDLE;
    float width = 0.0f, height = 0.0f;         // texture
    float displayWidth = 0.0f, displayHeight = 0.0f;
    int refs = 0;
};

// ---- small helpers ---------------------------------------------------------

uint32_t packWhite() { return 0xFFFFFFFFu; }

std::vector<uint8_t> base64Decode(const std::string& in) {
    static const std::string chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<uint8_t> out;
    int val = 0, bits = -8;
    for (unsigned char c : in) {
        if (c == '=') {
            break;
        }
        const size_t p = chars.find(static_cast<char>(c));
        if (p == std::string::npos) {
            continue;
        }
        val  = (val << 6) + static_cast<int>(p);
        bits += 6;
        if (bits >= 0) {
            out.push_back(static_cast<uint8_t>((val >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return out;
}

std::vector<uint8_t> readFileBytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// Colour of the built-in marker images at (u, v) in [0, 1]^2, v down.
glm::vec4 builtinSample(const std::string& name, float u, float v) {
    const glm::vec4 border(0.16f, 0.16f, 0.18f, 1.0f);
    const glm::vec4 fill(1.0f, 1.0f, 1.0f, 1.0f);
    const glm::vec4 none(0.0f);
    if (name == "builtin:circle") {
        const float r = std::hypot(u - 0.5f, v - 0.5f);
        return r > 0.46f ? none : (r > 0.37f ? border : fill);
    }
    if (name == "builtin:square") {
        const float d = std::max(std::abs(u - 0.5f), std::abs(v - 0.5f));
        return d > 0.44f ? none : (d > 0.36f ? border : fill);
    }
    // Pin: a disc that tapers to a point at the bottom.
    const auto inside = [&](float radius, float tipY) {
        const float cy = 0.36f;
        if (std::hypot(u - 0.5f, v - cy) <= radius) {
            return true;
        }
        if (v >= cy && v <= tipY) {
            return std::abs(u - 0.5f) <= radius * (tipY - v) / (tipY - cy);
        }
        return false;
    };
    if (!inside(0.31f, 0.99f)) {
        return none;
    }
    if (std::hypot(u - 0.5f, v - 0.36f) <= 0.11f) {
        return border;
    }
    return inside(0.24f, 0.90f) ? fill : border;
}

bool horizonOccluded(const glm::dvec3& cameraEcef, const glm::dvec3& pointEcef) {
    const glm::dvec3 inv(1.0 / 6378137.0, 1.0 / 6378137.0, 1.0 / 6356752.3142451793);
    const glm::dvec3 cv = cameraEcef * inv;
    const glm::dvec3 pv = pointEcef * inv * 0.9999;
    const double vh2    = glm::dot(cv, cv) - 1.0;
    if (vh2 <= 0.0) {
        return false;
    }
    const glm::dvec3 vt  = pv - cv;
    const double vtDotVc = -glm::dot(vt, cv);
    return vtDotVc > vh2 && vtDotVc * vtDotVc / glm::dot(vt, vt) > vh2;
}

uint64_t groundKey(double lonDeg, double latDeg) {
    double lon = std::fmod(lonDeg + 180.0, 360.0);
    if (lon < 0.0) {
        lon += 360.0;
    }
    lon -= 180.0;
    const auto lonQ = static_cast<uint64_t>(std::llround((lon + 180.0) * 1e7)) & 0xFFFFFFFFull;
    const auto latQ = static_cast<uint64_t>(std::llround((latDeg + 90.0) * 1e7)) & 0xFFFFFFFFull;
    return (lonQ << 32) | latQ;
}

} // namespace

// ============================================================================

struct EntityRenderer::Impl {
    struct Gpu {
        std::shared_ptr<const Entity> entity;
        uint64_t revision    = 0;
        bool built           = false;
        bool complete        = false;
        bool visible         = true;
        bool needsGround     = false;
        uint64_t groundEpoch = 0;
        uint64_t cacheEpoch  = ~0ull;
        std::unordered_map<uint64_t, std::optional<double>> groundCache;
        std::vector<Chunk> chunks;
        std::vector<EntityPickShape> shapes;
        size_t shapeBase = 0;
        // Model
        BgfxTileRenderResources* model = nullptr;
        std::string modelUri;
        glm::dmat4 modelTransform{1.0};
        double modelRadius = 0.0;
        bool modelFailed   = false;
        std::vector<glm::dmat4> modelLocal; // each primitive's matrix relative to modelTransform
        int modelShapeSlot = -1;
        // Time-dynamic state
        bool dynamic        = false; // the entity has a positionProperty
        bool available      = true;
        bool shapesSuppressed = false;
        bool anchorValid    = true;
        glm::dvec3 anchor{0.0};      // ECEF of the entity now (dynamic) or as built (static)
        std::optional<glm::dquat> lastRotation; // last orientation of a velocity-oriented model
    };

    // The state of a build: ground lookups and the time budget.
    struct Ground {
        Impl& impl;
        Gpu& gpu;
        bool incomplete = false;

        // Ground height at a position, if known; unknown ones read as 0.
        double height(double lonDeg, double latDeg) {
            const uint64_t key = groundKey(lonDeg, latDeg);
            if (const auto it = gpu.groundCache.find(key); it != gpu.groundCache.end()) {
                return it->second.value_or(0.0);
            }
            if (!impl.sampler) {
                gpu.groundCache[key] = std::nullopt;
                return 0.0;
            }
            if (impl.samplesThisFrame > 0 && SteadyClock::now() > impl.deadline) {
                incomplete = true;
                return 0.0;
            }
            ++impl.samplesThisFrame;
            const std::optional<double> h = impl.sampler(lonDeg, latDeg);
            gpu.groundCache[key]          = h;
            return h.value_or(0.0);
        }

        double resolve(const LonLatHeight& p, HeightMode mode) {
            switch (mode) {
            case HeightMode::ClampToGround:
                return height(p.lonDeg, p.latDeg);
            case HeightMode::RelativeToGround:
                return height(p.lonDeg, p.latDeg) + p.heightMeters;
            default:
                return p.heightMeters;
            }
        }
    };

    const BgfxContext* context = nullptr;
    BgfxPrepareRendererResources* prepare = nullptr;
    CesiumAsync::AsyncSystem* async = nullptr;
    std::unique_ptr<CesiumAsync::AsyncSystem> asyncCopy;
    bool initialized = false;

    bgfx::ProgramHandle program = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uParams0 = BGFX_INVALID_HANDLE, uParams1 = BGFX_INVALID_HANDLE, uParams2 = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uTint = BGFX_INVALID_HANDLE, uColor2 = BGFX_INVALID_HANDLE, uTex = BGFX_INVALID_HANDLE;
    bgfx::IndexBufferHandle quadIndexBuffer = BGFX_INVALID_HANDLE;
    bgfx::VertexLayout layout;
    bgfx::VertexLayout mapLayout;
    SceneUniforms sceneUniforms;
    bgfx::UniformHandle uMapOffset = BGFX_INVALID_HANDLE, uChunkUp = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uFabric = BGFX_INVALID_HANDLE, uFabricInfo = BGFX_INVALID_HANDLE;
    std::function<void()> shadowBinder; // sets the shadow receiver state (uniforms + atlas) for the next draw
    MapProjection projection;

    FontAtlas font;
    bgfx::TextureHandle fontTexture = BGFX_INVALID_HANDLE;

    std::unordered_map<std::string, Image> images;
    std::unordered_map<EntityId, Gpu> entities;
    std::vector<EntityPickShape> shapes;
    std::vector<const BgfxTileRenderResources*> modelsToDraw;
    bool shapesDirty = true;
    Stats stats;

    EntityRenderer::HeightSampler sampler;
    SteadyClock::time_point deadline;
    uint32_t samplesThisFrame = 0;
    uint64_t epoch            = 1;
    uint64_t lastGroundVersion = ~0ull;
    SteadyClock::time_point lastEpochBump{};
    // What the last full pass saw: nothing to do while all of these hold still.
    uint64_t syncedVersion = ~0ull;
    uint64_t syncedEpoch   = 0;
    uint32_t syncedPending = 0;

    std::set<std::string> warnedImages;

    // Time
    JulianDate simTime;
    double wallSeconds = 0.0;
    // Paths: scratch reused every frame (no per-frame allocation once warm).
    std::vector<double> pathSeconds;
    std::vector<glm::dvec3> pathPoints;
    std::vector<float> pathAlpha;
    std::vector<VecVertex> pathVertices;
    std::vector<MapVertex> pathMapVertices;
    struct PathGroup {
        glm::dvec3 mapOrigin{0.0};
        glm::vec3 up{0.0f, 0.0f, 1.0f};
        glm::dvec3 center;
        uint32_t firstVertex, vertexCount;
    };
    std::vector<PathGroup> pathGroups;
    // Particles
    bgfx::ProgramHandle particleProgram = BGFX_INVALID_HANDLE;
    bgfx::VertexBufferHandle particleVbh = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle uPart[11] = {BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE,
                                     BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE,
                                     BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE};

    // ---- images ------------------------------------------------------------
    // Takes a reference on the image (release it with releaseImage(usedKey)).
    // Images that cannot be read are replaced by the default pin.
    Image* acquireImage(const std::string& requested, std::string& usedKey) {
        std::string key = requested.empty() ? "builtin:pin" : requested;
        usedKey         = key;
        if (auto it = images.find(key); it != images.end()) {
            ++it->second.refs;
            return &it->second;
        }
        Image image;
        std::vector<uint8_t> rgba;
        int w = 0, h = 0;
        if (key.rfind("builtin:", 0) == 0) {
            w = h = 64;
            rgba.resize(static_cast<size_t>(w * h * 4));
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    glm::vec4 sum(0.0f);
                    float alpha = 0.0f;
                    for (int sy = 0; sy < 4; ++sy) {
                        for (int sx = 0; sx < 4; ++sx) {
                            const glm::vec4 c = builtinSample(
                                key, (static_cast<float>(x) + (static_cast<float>(sx) + 0.5f) / 4.0f) / 64.0f,
                                (static_cast<float>(y) + (static_cast<float>(sy) + 0.5f) / 4.0f) / 64.0f);
                            sum += glm::vec4(glm::vec3(c) * c.w, c.w);
                            alpha += c.w;
                        }
                    }
                    const glm::vec3 rgb = alpha > 0.0f ? glm::vec3(sum) / alpha : glm::vec3(0.0f);
                    uint8_t* px = &rgba[static_cast<size_t>((y * w + x) * 4)];
                    px[0] = static_cast<uint8_t>(std::lround(rgb.x * 255.0f));
                    px[1] = static_cast<uint8_t>(std::lround(rgb.y * 255.0f));
                    px[2] = static_cast<uint8_t>(std::lround(rgb.z * 255.0f));
                    px[3] = static_cast<uint8_t>(std::lround(alpha / 16.0f * 255.0f));
                }
            }
            image.displayWidth  = key == "builtin:pin" ? 30.0f : 22.0f;
            image.displayHeight = key == "builtin:pin" ? 30.0f : 22.0f;
        } else {
            std::vector<uint8_t> bytes;
            if (key.rfind("data:", 0) == 0) {
                const size_t comma = key.find(',');
                if (comma != std::string::npos && key.substr(0, comma).find(";base64") != std::string::npos) {
                    bytes = base64Decode(key.substr(comma + 1));
                }
            } else if (key.rfind("http://", 0) != 0 && key.rfind("https://", 0) != 0) {
                bytes = readFileBytes(key);
            }
            CesiumUtility::IntrusivePointer<CesiumImage::ImageAsset> pImage;
            if (!bytes.empty()) {
                auto decoded = CesiumImage::ImageDecoder::readImage(
                    std::span<const std::byte>(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size()),
                    BgfxPrepareRendererResources::queryKtx2TranscodeTargets());
                pImage = decoded.pImage;
            }
            if (!pImage || pImage->width <= 0 || pImage->height <= 0 || pImage->bytesPerChannel != 1 ||
                pImage->channels < 1 || pImage->channels > 4 ||
                pImage->compressedPixelFormat != CesiumImage::GpuCompressedPixelFormat::NONE) {
                if (warnedImages.insert(key).second) {
                    std::fprintf(stderr, "[Entities] Cannot use billboard image '%.60s'; using the default pin.\n",
                                 key.c_str());
                }
                return acquireImage("builtin:pin", usedKey);
            }
            w = pImage->width;
            h = pImage->height;
            rgba.resize(static_cast<size_t>(w * h * 4));
            const size_t channels = static_cast<size_t>(pImage->channels);
            for (size_t i = 0; i < static_cast<size_t>(w * h); ++i) {
                const auto* src = reinterpret_cast<const uint8_t*>(pImage->pixelData.data()) + i * channels;
                uint8_t* dst    = &rgba[i * 4];
                switch (channels) {
                case 1: dst[0] = dst[1] = dst[2] = src[0]; dst[3] = 255; break;
                case 2: dst[0] = dst[1] = dst[2] = src[0]; dst[3] = src[1]; break;
                case 3: dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2]; dst[3] = 255; break;
                default: std::memcpy(dst, src, 4); break;
                }
            }
            image.displayWidth  = static_cast<float>(w);
            image.displayHeight = static_cast<float>(h);
        }
        image.texture = bgfx::createTexture2D(
            static_cast<uint16_t>(w), static_cast<uint16_t>(h), false, 1, bgfx::TextureFormat::RGBA8,
            BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP, bgfx::copy(rgba.data(), static_cast<uint32_t>(rgba.size())));
        image.width  = static_cast<float>(w);
        image.height = static_cast<float>(h);
        image.refs   = 1;
        return &images.emplace(key, image).first->second;
    }

    void releaseImage(const std::string& key) {
        const auto it = images.find(key);
        if (it == images.end()) {
            return;
        }
        if (--it->second.refs <= 0) {
            if (bgfx::isValid(it->second.texture)) {
                bgfx::destroy(it->second.texture);
            }
            images.erase(it);
        }
    }

    // ---- the flat map ---------------------------------------------------------
    // A point as map x, y relative to `origin` (the short way round the world)
    // and its height relative to the origin's.
    glm::vec3 toMapLocal(const glm::dvec3& ecef, const glm::dvec3& origin) const {
        const auto carto = projection.ellipsoid().cartesianToCartographic(ecef);
        if (!carto) {
            return glm::vec3(0.0f);
        }
        const glm::dvec3 map = projection.project(*carto);
        double dx            = map.x - origin.x;
        dx -= projection.worldWidth() * std::round(dx / projection.worldWidth());
        return glm::vec3(static_cast<float>(dx), static_cast<float>(map.y - origin.y), static_cast<float>(map.z - origin.z));
    }

    // Where a point is on the map (x, y, height) and the surface normal there.
    void mapOriginOf(const glm::dvec3& ecef, glm::dvec3& origin, glm::vec3& up) const {
        const auto carto = projection.ellipsoid().cartesianToCartographic(ecef);
        if (!carto) {
            origin = glm::dvec3(0.0);
            up     = glm::vec3(0.0f, 0.0f, 1.0f);
            return;
        }
        origin = projection.project(*carto);
        up     = glm::vec3(projection.ellipsoid().geodeticSurfaceNormal(ecef));
    }

    // The map stream for a chunk about to be uploaded; also sets its map origin.
    std::vector<MapVertex> buildMapStream(Chunk& chunk) const {
        mapOriginOf(chunk.center, chunk.mapOrigin, chunk.up);
        std::vector<MapVertex> out(chunk.vertices.size(), MapVertex{0, 0, 0, 0, 0, 0});
        const auto local = [&](const VecVertex& v) { return chunk.center + glm::dvec3(v.x, v.y, v.z); };
        if (chunk.kind == Kind::Fill) {
            for (size_t i = 0; i < out.size(); ++i) {
                const glm::vec3 m = toMapLocal(local(chunk.vertices[i]), chunk.mapOrigin);
                out[i]            = MapVertex{m.x, m.y, m.z, 0, 0, 0};
            }
        } else if (chunk.kind == Kind::Line) {
            // Four corners per segment: the two ends, each twice.
            for (size_t i = 0; i + 3 < out.size(); i += 4) {
                const glm::vec3 a = toMapLocal(local(chunk.vertices[i]), chunk.mapOrigin);
                const glm::vec3 b = toMapLocal(local(chunk.vertices[i + 2]), chunk.mapOrigin);
                out[i]            = MapVertex{a.x, a.y, a.z, b.x, b.y, b.z};
                out[i + 1]        = out[i];
                out[i + 2]        = MapVertex{b.x, b.y, b.z, a.x, a.y, a.z};
                out[i + 3]        = out[i + 2];
            }
        }
        // Sprites and text sit at the chunk's origin: nothing to offset.
        return out;
    }

    // ---- GPU upload / destruction -------------------------------------------
    void upload(Chunk& chunk) {
        if (chunk.vertices.empty()) {
            return;
        }
        chunk.vbh = bgfx::createVertexBuffer(
            bgfx::copy(chunk.vertices.data(), static_cast<uint32_t>(chunk.vertices.size() * sizeof(VecVertex))), layout);
        const std::vector<MapVertex> mapVertices = buildMapStream(chunk);
        chunk.mapVbh = bgfx::createVertexBuffer(
            bgfx::copy(mapVertices.data(), static_cast<uint32_t>(mapVertices.size() * sizeof(MapVertex))), mapLayout);
        if (chunk.kind == Kind::Fill) {
            chunk.indexCount = static_cast<uint32_t>(chunk.indices.size());
            chunk.ibh = bgfx::createIndexBuffer(
                bgfx::copy(chunk.indices.data(), static_cast<uint32_t>(chunk.indices.size() * sizeof(uint16_t))));
        } else {
            chunk.indexCount = static_cast<uint32_t>(chunk.vertices.size() / 4 * 6);
        }
        chunk.vertices.clear();
        chunk.vertices.shrink_to_fit();
        chunk.indices.clear();
        chunk.indices.shrink_to_fit();
    }

    void destroyChunk(Chunk& chunk) {
        if (bgfx::isValid(chunk.vbh)) {
            bgfx::destroy(chunk.vbh);
            chunk.vbh = BGFX_INVALID_HANDLE;
        }
        if (bgfx::isValid(chunk.mapVbh)) {
            bgfx::destroy(chunk.mapVbh);
            chunk.mapVbh = BGFX_INVALID_HANDLE;
        }
        if (bgfx::isValid(chunk.ibh)) {
            bgfx::destroy(chunk.ibh);
            chunk.ibh = BGFX_INVALID_HANDLE;
        }
        if (!chunk.imageKey.empty()) {
            releaseImage(chunk.imageKey);
            chunk.imageKey.clear();
        }
    }

    void destroyContents(Gpu& gpu, bool keepModel) {
        for (Chunk& chunk : gpu.chunks) {
            destroyChunk(chunk);
        }
        gpu.chunks.clear();
        gpu.shapes.clear();
        if (!keepModel && gpu.model) {
            BgfxPrepareRendererResources::freeStandaloneModel(gpu.model);
            gpu.model = nullptr;
            gpu.modelUri.clear();
            gpu.modelLocal.clear();
        }
    }

    // ---- chunk construction -------------------------------------------------
    static float lineSpacing(HeightMode mode) { return mode == HeightMode::Absolute ? 2000.0f : 25.0f; }

    // Emits quad-strip chunks for a polyline given in ECEF.
    void emitLine(
        const std::vector<glm::dvec3>& points,
        float widthPx,
        const Color& color,
        float dashPx,
        float glow,
        bool draped,
        Gpu& gpu,
        std::vector<Chunk>& out) {
        if (points.size() < 2) {
            return;
        }
        EntityPickShape shape;
        shape.kind        = EntityPickShape::Kind::Polyline;
        shape.points      = points;
        shape.widthPixels = widthPx;
        shape.id          = gpu.entity->id;
        const int slot    = static_cast<int>(gpu.shapes.size());
        gpu.shapes.push_back(std::move(shape));

        const size_t segments = points.size() - 1;
        for (size_t first = 0; first < segments; first += kLineGroupSegments) {
            const size_t last = std::min(segments, first + kLineGroupSegments);
            Chunk chunk;
            chunk.kind   = Kind::Line;
            chunk.center = points[first];
            chunk.tint   = color.vec();
            chunk.width  = widthPx;
            chunk.dash   = dashPx;
            chunk.glow   = glow;
            chunk.biasBase     = draped ? 0.4f : 0.0f;
            chunk.biasPerMeter = draped ? 1.2e-4f : 0.0f;
            chunk.shapeSlot    = slot;
            double along = 0.0;
            chunk.vertices.reserve((last - first) * 4);
            for (size_t i = first; i < last; ++i) {
                const glm::dvec3 a = points[i] - chunk.center;
                const glm::dvec3 b = points[i + 1] - chunk.center;
                const double len   = glm::length(points[i + 1] - points[i]);
                const auto make = [&](const glm::dvec3& own, const glm::dvec3& other, float side, double s) {
                    return VecVertex{static_cast<float>(own.x),   static_cast<float>(own.y),   static_cast<float>(own.z),
                                     static_cast<float>(other.x), static_cast<float>(other.y), static_cast<float>(other.z),
                                     side, static_cast<float>(s), packWhite()};
                };
                // Corners: A-, A+, B-, B+ (the sign at B is flipped because its
                // screen direction points back along the segment).
                chunk.vertices.push_back(make(a, b, -1.0f, along));
                chunk.vertices.push_back(make(a, b, 1.0f, along));
                chunk.vertices.push_back(make(b, a, 1.0f, along + len));
                chunk.vertices.push_back(make(b, a, -1.0f, along + len));
                along += len;
            }
            out.push_back(std::move(chunk));
        }
    }

    // Heights for a path, then ECEF.
    std::vector<glm::dvec3> pathToEcef(const std::vector<LonLatHeight>& path, HeightMode mode, Ground& ground) {
        std::vector<glm::dvec3> out;
        out.reserve(path.size());
        for (const LonLatHeight& p : path) {
            out.push_back(vectormath::toEcef({p.lonDeg, p.latDeg, ground.resolve(p, mode)}));
        }
        return out;
    }

    void buildPolyline(const PolylineGraphics& g, Gpu& gpu, Ground& ground, std::vector<Chunk>& out) {
        if (g.positions.size() < 2) {
            return;
        }
        const size_t maxPoints = g.heightMode == HeightMode::Absolute ? 4096 : 1500;
        std::vector<LonLatHeight> path = vectormath::densifyPath(g.positions, lineSpacing(g.heightMode), maxPoints, g.closed);
        if (g.closed) {
            path.push_back(path.front());
        }
        const std::vector<glm::dvec3> ecef = pathToEcef(path, g.heightMode, ground);
        const Color color = Color(g.color.r, g.color.g, g.color.b, g.color.a * g.opacity);
        gpu.needsGround |= g.heightMode != HeightMode::Absolute;
        const size_t firstChunk = out.size();
        const bool fabric       = g.material && !g.material->empty();
        float glow              = g.style == LineStyle::Glow ? std::max(0.25f, g.glowPower) : 0.0f;
        FabricPacked packed;
        if (fabric) {
            packed = g.material->pack();
            glow   = 0.0f;
            for (const FabricLayer& layer : g.material->layers) {
                if (layer.type == FabricType::PolylineGlow) {
                    glow = std::max(glow, std::max(0.25f, layer.glowPower * 2.0f));
                }
            }
        }
        emitLine(ecef, g.widthPixels, fabric ? Color(1.0f, 1.0f, 1.0f, g.opacity) : color,
                 (!fabric && g.style == LineStyle::Dashed) ? g.dashLengthPixels : 0.0f, glow,
                 g.heightMode != HeightMode::Absolute, gpu, out);
        if (fabric) {
            for (size_t i = firstChunk; i < out.size(); ++i) {
                out[i].fabric = packed;
            }
        }
    }

    void buildPolygon(const PolygonGraphics& g, Gpu& gpu, Ground& ground, std::vector<Chunk>& out) {
        if (g.rings.empty() || g.rings[0].size() < 3) {
            return;
        }
        const bool draped = g.heightMode != HeightMode::Absolute;
        gpu.needsGround |= draped;

        if (g.fill) {
            std::vector<std::vector<glm::dvec2>> rings;
            double minLon = 1e9, maxLon = -1e9, minLat = 1e9, maxLat = -1e9, meanHeight = 0.0;
            for (size_t r = 0; r < g.rings.size(); ++r) {
                std::vector<glm::dvec2> ring;
                for (const LonLatHeight& p : g.rings[r]) {
                    ring.emplace_back(p.lonDeg, p.latDeg);
                    if (r == 0) {
                        minLon = std::min(minLon, p.lonDeg);
                        maxLon = std::max(maxLon, p.lonDeg);
                        minLat = std::min(minLat, p.latDeg);
                        maxLat = std::max(maxLat, p.latDeg);
                        meanHeight += p.heightMeters;
                    }
                }
                rings.push_back(std::move(ring));
            }
            meanHeight /= static_cast<double>(g.rings[0].size());
            vectormath::Triangulation tri = vectormath::triangulatePolygon(rings);
            if (!tri.indices.empty()) {
                // Wide longitude spans (the antimeridian) are measured unwrapped.
                double lonSpan = maxLon - minLon;
                if (lonSpan > 180.0) {
                    lonSpan = 360.0 - lonSpan;
                }
                const double extentMeters =
                    std::max(lonSpan * std::cos(0.5 * (minLat + maxLat) * kDegToRad), maxLat - minLat) * 111320.0;
                const double maxEdge = draped ? std::max(20.0, extentMeters / 40.0) : 20000.0;
                vectormath::subdivideTriangles(tri, maxEdge, draped ? 3000 : 20000);
                if (tri.vertices.size() > 65535) {
                    tri.vertices.resize(65535);
                    tri.indices.clear();
                }

                Chunk chunk;
                chunk.kind         = Kind::Fill;
                chunk.tint         = Color(g.fillColor.r, g.fillColor.g, g.fillColor.b, g.fillColor.a * g.opacity).vec();
                if (g.material && !g.material->empty()) {
                    chunk.fabric = g.material->pack();
                    chunk.tint   = glm::vec4(1.0f, 1.0f, 1.0f, g.opacity);
                    if (!chunk.fabric.image.empty()) {
                        Image* image = acquireImage(chunk.fabric.image, chunk.imageKey);
                        (void)image;
                    }
                }
                chunk.biasBase     = draped ? 0.3f : 0.0f;
                chunk.biasPerMeter = draped ? 1.2e-4f : 0.0f;
                EntityPickShape shape;
                shape.kind = EntityPickShape::Kind::Triangles;
                shape.id   = gpu.entity->id;
                for (const glm::dvec2& v : tri.vertices) {
                    const double h = ground.resolve({v.x, v.y, meanHeight}, g.heightMode);
                    shape.points.push_back(vectormath::toEcef({v.x, v.y, h}));
                }
                chunk.center = shape.points.empty() ? glm::dvec3(0.0) : shape.points.front();
                chunk.vertices.reserve(shape.points.size());
                for (const glm::dvec3& p : shape.points) {
                    const glm::dvec3 d = p - chunk.center;
                    chunk.vertices.push_back({static_cast<float>(d.x), static_cast<float>(d.y), static_cast<float>(d.z),
                                              0, 0, 0, 0, 0, packWhite()});
                }
                if (chunk.fabric.layerCount > 0) {
                    // Surface coordinates: 0..1 over the polygon's bounding box.
                    const double spanLon = std::max(maxLon - minLon, 1e-9);
                    const double spanLat = std::max(maxLat - minLat, 1e-9);
                    for (size_t i = 0; i < chunk.vertices.size() && i < tri.vertices.size(); ++i) {
                        chunk.vertices[i].u = static_cast<float>((tri.vertices[i].x - minLon) / spanLon);
                        chunk.vertices[i].v = static_cast<float>((tri.vertices[i].y - minLat) / spanLat);
                    }
                }
                for (uint32_t i : tri.indices) {
                    chunk.indices.push_back(static_cast<uint16_t>(i));
                }
                shape.indices  = tri.indices;
                chunk.shapeSlot = static_cast<int>(gpu.shapes.size());
                gpu.shapes.push_back(std::move(shape));
                out.push_back(std::move(chunk));
            }
        }

        if (g.outline) {
            const Color color = Color(g.outlineColor.r, g.outlineColor.g, g.outlineColor.b, g.outlineColor.a * g.opacity);
            for (const auto& ring : g.rings) {
                if (ring.size() < 2) {
                    continue;
                }
                std::vector<LonLatHeight> path =
                    vectormath::densifyPath(ring, lineSpacing(g.heightMode), draped ? 1500 : 4096, true);
                path.push_back(path.front());
                emitLine(pathToEcef(path, g.heightMode, ground), g.outlineWidthPixels, color, 0.0f, 0.0f, draped, gpu, out);
            }
        }
    }

    // A screen-space quad strip: `quads` hold corner rectangles and uvs.
    static void pushQuad(Chunk& chunk, const glm::vec2& mn, const glm::vec2& mx, const glm::vec4& uv) {
        // Order: top-left, top-right, bottom-left, bottom-right (see the shared index buffer).
        const auto vertex = [&](float x, float y, float u, float v) {
            return VecVertex{0.0f, 0.0f, 0.0f, x, y, 0.0f, u, v, packWhite()};
        };
        chunk.vertices.push_back(vertex(mn.x, mx.y, uv.x, uv.y));
        chunk.vertices.push_back(vertex(mx.x, mx.y, uv.z, uv.y));
        chunk.vertices.push_back(vertex(mn.x, mn.y, uv.x, uv.w));
        chunk.vertices.push_back(vertex(mx.x, mn.y, uv.z, uv.w));
    }

    void addPointShape(Chunk& chunk, const glm::dvec3& anchor, Gpu& gpu) {
        EntityPickShape shape;
        shape.kind   = EntityPickShape::Kind::Point;
        shape.id     = gpu.entity->id;
        shape.points = {anchor};
        shape.rect   = chunk.rect;
        chunk.shapeSlot = static_cast<int>(gpu.shapes.size());
        gpu.shapes.push_back(std::move(shape));
    }

    void buildBillboard(const Entity& e, const BillboardGraphics& g, Gpu& gpu, Ground& ground, std::vector<Chunk>& out) {
        gpu.needsGround |= g.heightMode != HeightMode::Absolute;
        const LonLatHeight& p = e.position.value;
        const glm::dvec3 anchor = vectormath::toEcef({p.lonDeg, p.latDeg, ground.resolve(p, g.heightMode)});

        std::string usedKey;
        Image* image = acquireImage(g.image, usedKey);
        float w = g.widthPixels > 0.0f ? g.widthPixels : image->displayWidth;
        float h = g.heightPixels > 0.0f ? g.heightPixels : image->displayHeight;
        if (g.widthPixels > 0.0f && g.heightPixels <= 0.0f) {
            h = w * image->displayHeight / std::max(1.0f, image->displayWidth);
        } else if (g.heightPixels > 0.0f && g.widthPixels <= 0.0f) {
            w = h * image->displayWidth / std::max(1.0f, image->displayHeight);
        }
        w *= g.scale;
        h *= g.scale;
        const float left = g.horizontal == HorizontalAnchor::Left ? 0.0f : (g.horizontal == HorizontalAnchor::Center ? -w * 0.5f : -w);
        const float bottom = (g.vertical == VerticalAnchor::Bottom || g.vertical == VerticalAnchor::Baseline)
                                 ? 0.0f
                                 : (g.vertical == VerticalAnchor::Center ? -h * 0.5f : -h);
        Chunk chunk;
        chunk.kind     = Kind::Sprite;
        chunk.center   = anchor;
        chunk.tint     = g.color.vec();
        chunk.isPoint  = true;
        chunk.declutter = g.declutter;
        chunk.scaleByDistance = g.scaleByDistance;
        chunk.biasBase     = 1.0f;
        chunk.biasPerMeter = 0.01f;
        chunk.rect         = glm::vec4(left + g.pixelOffset.x, bottom + g.pixelOffset.y, left + w + g.pixelOffset.x,
                                       bottom + h + g.pixelOffset.y);
        chunk.imageKey = usedKey;
        pushQuad(chunk, glm::vec2(chunk.rect.x, chunk.rect.y), glm::vec2(chunk.rect.z, chunk.rect.w), glm::vec4(0, 0, 1, 1));
        addPointShape(chunk, anchor, gpu);
        out.push_back(std::move(chunk));
    }

    void buildLabel(const Entity& e, const LabelGraphics& g, Gpu& gpu, Ground& ground, std::vector<Chunk>& out) {
        if (g.text.empty()) {
            return;
        }
        gpu.needsGround |= g.heightMode != HeightMode::Absolute;
        const LonLatHeight& p = e.position.value;
        const glm::dvec3 anchor = vectormath::toEcef({p.lonDeg, p.latDeg, ground.resolve(p, g.heightMode)});

        const int hAlign = g.horizontal == HorizontalAnchor::Left ? 0 : (g.horizontal == HorizontalAnchor::Center ? 1 : 2);
        const int vAlign = g.vertical == VerticalAnchor::Top ? 0 : (g.vertical == VerticalAnchor::Center ? 1
                           : (g.vertical == VerticalAnchor::Bottom ? 2 : 3));
        const FontAtlas::Layout layout = font.layout(g.text, g.fontSizePixels, hAlign, vAlign, g.pixelOffset);
        if (layout.quads.empty() || layout.quads.size() > kMaxQuadsPerChunk) {
            return;
        }
        Chunk chunk;
        chunk.kind      = Kind::Text;
        chunk.center    = anchor;
        chunk.tint      = g.color.vec();
        chunk.color2    = g.outlineColor.vec();
        chunk.isPoint   = true;
        chunk.snap      = true;
        chunk.declutter = g.declutter;
        chunk.scaleByDistance = g.scaleByDistance;
        chunk.useFontAtlas    = true;
        chunk.biasBase        = 1.0f;
        chunk.biasPerMeter    = 0.01f;
        chunk.rect            = layout.rect;
        // Outline: pixels on screen -> atlas pixels -> SDF units (128 per 6 px of padding).
        const float k = g.fontSizePixels / font.emPixels();
        chunk.outline = std::clamp(g.outlineWidth / std::max(k, 0.01f) * (128.0f / 6.0f) / 255.0f, 0.0f, 0.45f);
        for (const FontAtlas::Quad& q : layout.quads) {
            pushQuad(chunk, q.min, q.max, q.uv);
        }
        addPointShape(chunk, anchor, gpu);
        out.push_back(std::move(chunk));
    }

    // Model-to-ECEF matrix of a model at `anchor` with a rotation into the local
    // East-North-Up frame (forward = north at identity).
    static glm::dmat4 modelTransformFor(const glm::dvec3& anchor, const glm::dquat& enuRotation, double scale) {
        const glm::dmat4 enu = CesiumGeospatial::GlobeTransforms::eastNorthUpToFixedFrame(
            anchor, CesiumGeospatial::Ellipsoid::WGS84);
        // glTF faces +Z, which is south after the Y-up to Z-up conversion: turn it north.
        const glm::dmat4 rotation = glm::rotate(glm::mat4_cast(enuRotation), kPi, glm::dvec3(0.0, 0.0, 1.0));
        return enu * rotation * glm::scale(glm::dmat4(1.0), glm::dvec3(scale));
    }

    // The model's orientation now: its fixed heading / pitch / roll, or what
    // the entity's orientation property says.
    glm::dquat modelRotation(const Entity& e, const ModelGraphics& g, const glm::dvec3& anchor,
                             std::optional<glm::dquat>& last) const {
        glm::dquat rotation = headingPitchRollToEnu(g.headingDeg, g.pitchDeg, g.rollDeg);
        if (!e.orientation) {
            return rotation;
        }
        if (e.orientation->source == OrientationGraphics::Source::Sampled) {
            if (e.orientation->sampled) {
                if (const auto q = e.orientation->sampled->evaluate(simTime)) {
                    rotation = bodyQuaternionToEnu(*q, anchor);
                }
            }
        } else if (e.positionProperty) {
            if (const auto v = e.positionProperty->velocityEcef(simTime)) {
                if (const auto hpr = headingPitchFromVelocity(anchor, *v)) {
                    last = headingPitchRollToEnu(hpr->headingDeg, hpr->pitchDeg, hpr->rollDeg);
                }
            }
            if (last) {
                rotation = *last;
            }
        }
        return rotation;
    }

    static void applyModelTransform(Gpu& gpu, const glm::dmat4& transform) {
        if (!gpu.model) {
            return;
        }
        const size_t n = std::min(gpu.model->primitives.size(), gpu.modelLocal.size());
        for (size_t i = 0; i < n; ++i) {
            gpu.model->primitives[i].modelToEcef = transform * gpu.modelLocal[i];
        }
        gpu.modelTransform = transform;
    }

    void buildModel(const Entity& e, const ModelGraphics& g, Gpu& gpu, Ground& ground, std::vector<Chunk>&) {
        gpu.needsGround |= g.heightMode != HeightMode::Absolute;
        const LonLatHeight& p = e.position.value;
        glm::dvec3 anchor;
        if (const auto now = e.positionProperty ? e.positionProperty->evaluateEcef(simTime) : std::nullopt) {
            anchor = *now;
        } else {
            anchor = vectormath::toEcef({p.lonDeg, p.latDeg, ground.resolve(p, g.heightMode)});
        }
        const glm::dmat4 transform =
            modelTransformFor(anchor, modelRotation(e, g, anchor, gpu.lastRotation), static_cast<double>(g.scale));

        if (!gpu.model && gpu.modelFailed && gpu.modelUri == g.uri) {
            return; // already known to be unusable
        }
        if (gpu.model && gpu.modelUri == g.uri) {
            // Same model: only move it.
            applyModelTransform(gpu, transform);
        } else {
            if (gpu.model) {
                BgfxPrepareRendererResources::freeStandaloneModel(gpu.model);
                gpu.model = nullptr;
                gpu.modelLocal.clear();
            }
            gpu.modelFailed = true;
            gpu.modelUri    = g.uri;
            const std::vector<uint8_t> bytes = readFileBytes(g.uri);
            if (bytes.empty()) {
                std::fprintf(stderr, "[Entities] Cannot read model '%s'.\n", g.uri.c_str());
                return;
            }
            CesiumGltfReader::GltfReader reader;
            auto result = reader.readGltf(
                std::span<const std::byte>(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size()));
            if (!result.model) {
                std::fprintf(stderr, "[Entities] Cannot parse model '%s': %s\n", g.uri.c_str(),
                             result.errors.empty() ? "unknown error" : result.errors.front().c_str());
                return;
            }
            gpu.model = prepare->prepareStandaloneModel(*async, std::move(*result.model), transform);
            if (!gpu.model) {
                std::fprintf(stderr, "[Entities] Model '%s' has nothing to draw.\n", g.uri.c_str());
                return;
            }
            gpu.modelFailed    = false;
            gpu.modelTransform = transform;
            // Remember each primitive relative to the placement, so moving the
            // model later is one multiplication (no drift from repeated deltas).
            const glm::dmat4 inverse = glm::inverse(transform);
            gpu.modelLocal.clear();
            for (const BgfxPrimitiveRenderResource& prim : gpu.model->primitives) {
                gpu.modelLocal.push_back(inverse * prim.modelToEcef);
            }
        }

        // Bounding sphere for picking.
        double radius = 1.0;
        for (const BgfxPrimitiveRenderResource& prim : gpu.model->primitives) {
            const size_t n    = prim.picking.positions.size();
            const size_t step = std::max<size_t>(1, n / 512);
            for (size_t i = 0; i < n; i += step) {
                const glm::dvec3 world = glm::dvec3(prim.modelToEcef * glm::dvec4(glm::dvec3(prim.picking.positions[i]), 1.0));
                radius = std::max(radius, glm::length(world - anchor));
            }
        }
        EntityPickShape shape;
        shape.kind   = EntityPickShape::Kind::Sphere;
        shape.id     = e.id;
        shape.points = {anchor};
        shape.radius = radius;
        gpu.modelShapeSlot = static_cast<int>(gpu.shapes.size());
        gpu.shapes.push_back(std::move(shape));
    }

    // Builds everything the entity draws. Returns false if it could not be
    // finished (ground lookups ran out of time): nothing is changed then.
    bool build(Gpu& gpu, const std::shared_ptr<const Entity>& entity, uint64_t revision) {
        const bool sameRevision = gpu.built && gpu.revision == revision;
        if (!sameRevision || gpu.cacheEpoch != epoch) {
            gpu.groundCache.clear();
            gpu.cacheEpoch = epoch;
        }
        gpu.entity = entity;
        const Entity& e = *entity;

        // Builders write into `scratch` so that a build that runs out of time
        // leaves the entity as it was.
        Gpu scratch;
        scratch.entity = entity;
        std::vector<Chunk> chunks;
        scratch.groundCache.swap(gpu.groundCache);
        scratch.model          = gpu.model;
        scratch.modelUri       = gpu.modelUri;
        scratch.modelFailed    = gpu.modelFailed;
        scratch.modelTransform = gpu.modelTransform;
        scratch.modelLocal     = std::move(gpu.modelLocal);
        scratch.lastRotation   = gpu.lastRotation;
        Ground g2{*this, scratch};

        if (e.polygon) {
            buildPolygon(*e.polygon, scratch, g2, chunks);
        }
        if (e.polyline) {
            buildPolyline(*e.polyline, scratch, g2, chunks);
        }
        // Where the entity sits (for particle emitters and as a static anchor).
        HeightMode anchorMode = HeightMode::Absolute;
        if (e.billboard) {
            anchorMode = e.billboard->heightMode;
        } else if (e.label) {
            anchorMode = e.label->heightMode;
        } else if (e.model) {
            anchorMode = e.model->heightMode;
        } else if (e.particleSystem) {
            anchorMode = e.particleSystem->heightMode;
        }
        scratch.needsGround |= anchorMode != HeightMode::Absolute;
        if (e.billboard || e.label || e.model || e.particleSystem) {
            const LonLatHeight& p = e.position.value;
            scratch.anchor = vectormath::toEcef({p.lonDeg, p.latDeg, g2.resolve(p, anchorMode)});
        }
        if (e.billboard) {
            buildBillboard(e, *e.billboard, scratch, g2, chunks);
        }
        if (e.label) {
            buildLabel(e, *e.label, scratch, g2, chunks);
        }
        if (e.model) {
            buildModel(e, *e.model, scratch, g2, chunks);
        }

        gpu.groundCache.swap(scratch.groundCache);
        if (g2.incomplete) {
            // Out of time: drop what was prepared and try again next frame.
            for (Chunk& chunk : chunks) {
                if (!chunk.imageKey.empty()) {
                    releaseImage(chunk.imageKey);
                }
            }
            gpu.model          = scratch.model;
            gpu.modelUri       = scratch.modelUri;
            gpu.modelFailed    = scratch.modelFailed;
            gpu.modelTransform = scratch.modelTransform;
            gpu.modelLocal     = std::move(scratch.modelLocal);
            gpu.lastRotation   = scratch.lastRotation;
            return false;
        }

        // Commit.
        destroyContents(gpu, true);
        gpu.model          = scratch.model;
        gpu.modelUri       = scratch.modelUri;
        gpu.modelFailed    = scratch.modelFailed;
        gpu.modelTransform = scratch.modelTransform;
        gpu.modelLocal     = std::move(scratch.modelLocal);
        gpu.lastRotation   = scratch.lastRotation;
        if (!e.model && gpu.model) {
            BgfxPrepareRendererResources::freeStandaloneModel(gpu.model);
            gpu.model = nullptr;
            gpu.modelUri.clear();
            gpu.modelLocal.clear();
        }
        gpu.shapes     = std::move(scratch.shapes);
        gpu.modelShapeSlot = scratch.modelShapeSlot;
        gpu.anchor      = scratch.anchor;
        gpu.dynamic     = e.positionProperty != nullptr;
        // A time-dynamic position replaces the ground-clamped one: no re-clamping.
        gpu.needsGround = scratch.needsGround && !gpu.dynamic;
        for (Chunk& chunk : chunks) {
            upload(chunk);
            gpu.chunks.push_back(std::move(chunk));
        }
        gpu.built       = true;
        gpu.complete    = true;
        gpu.revision    = revision;
        gpu.groundEpoch = epoch;
        shapesDirty     = true;
        return true;
    }

    // ---- time-dynamic drawing ----------------------------------------------------
    std::vector<Gpu*> activePaths;
    std::vector<Gpu*> activeParticles;

    struct FrameParams {
        bgfx::ViewId view;
        glm::dvec3 eye;
        float fbW, fbH, focal, ratio, nearPlane;
        bgfx::TextureHandle white;
        const SceneView* scene;
    };

    static glm::vec4 mapOffsetUniform(const SceneView& scene, const glm::dvec3& mapOrigin, double wrapOffset) {
        return glm::vec4(static_cast<float>(mapOrigin.x + wrapOffset - scene.eyeMap.x),
                         static_cast<float>(mapOrigin.y - scene.eyeMap.y), static_cast<float>(mapOrigin.z), 0.0f);
    }

    // Draws the entity's path around the current time as a screen-space-width
    // polyline in a transient vertex buffer (rebuilt every frame from the
    // sampled position: no persistent GPU resources, no per-frame allocation
    // once the scratch vectors have grown).
    void drawPath(Gpu& gpu, const FrameParams& f) {
        const Entity& e                   = *gpu.entity;
        const PathGraphics& pg            = *e.path;
        const SampledPositionProperty& pos = *e.positionProperty;
        if (pos.size() < 2) {
            return;
        }
        const JulianDate& epoch = pos.epoch();
        const double first      = pos.firstTime().secondsDifference(epoch);
        const double last       = pos.lastTime().secondsDifference(epoch);
        const double now        = simTime.secondsDifference(epoch);
        double a                = pg.trailTimeSeconds ? now - std::max(0.0, *pg.trailTimeSeconds) : first;
        double b                = pg.leadTimeSeconds ? now + std::max(0.0, *pg.leadTimeSeconds) : last;
        a = std::max(a, first);
        b = std::min(b, last);
        if (!(b > a)) {
            return;
        }
        const double head = std::clamp(now, a, b);
        double step       = std::max(pg.resolutionSeconds, 1.0e-3);
        if ((b - a) / step > static_cast<double>(kMaxPathSegments - 2)) {
            step = (b - a) / static_cast<double>(kMaxPathSegments - 2);
        }

        // Times: the ends, the current time, and a grid fixed to the epoch (so
        // the shape of the path does not shimmer as time passes).
        constexpr double kMinGap = 1.0e-3;
        pathSeconds.clear();
        pathSeconds.push_back(a);
        bool headDone = head <= a + kMinGap;
        for (double k = std::ceil(a / step); k * step < b; k += 1.0) {
            const double t = k * step;
            if (!headDone && head < t) {
                if (head - pathSeconds.back() > kMinGap) {
                    pathSeconds.push_back(head);
                }
                headDone = true;
            }
            if (t - pathSeconds.back() > kMinGap && b - t > kMinGap) {
                pathSeconds.push_back(t);
            }
        }
        if (!headDone && head - pathSeconds.back() > kMinGap && b - head > kMinGap) {
            pathSeconds.push_back(head);
        }
        pathSeconds.push_back(b);

        pathPoints.clear();
        pathAlpha.clear();
        for (const double t : pathSeconds) {
            if (const auto p = pos.evaluateEcefSeconds(t)) {
                pathPoints.push_back(*p);
                const double fade = (t >= head || head <= a) ? 1.0 : (t - a) / (head - a);
                pathAlpha.push_back(pg.fadeTrail ? static_cast<float>(std::clamp(fade, 0.0, 1.0)) : 1.0f);
            }
        }
        if (pathPoints.size() < 2) {
            return;
        }

        pathVertices.clear();
        pathMapVertices.clear();
        pathGroups.clear();
        const size_t segments = pathPoints.size() - 1;
        for (size_t firstSeg = 0; firstSeg < segments; firstSeg += kLineGroupSegments) {
            const size_t lastSeg = std::min(segments, firstSeg + kLineGroupSegments);
            PathGroup group;
            group.center      = pathPoints[firstSeg];
            group.firstVertex = static_cast<uint32_t>(pathVertices.size());
            if (f.scene->showsMap()) {
                mapOriginOf(group.center, group.mapOrigin, group.up);
            } else {
                group.up = glm::vec3(glm::normalize(group.center));
            }
            double along = 0.0;
            for (size_t i = firstSeg; i < lastSeg; ++i) {
                const glm::dvec3 pa = pathPoints[i] - group.center;
                const glm::dvec3 pb = pathPoints[i + 1] - group.center;
                const double len    = glm::length(pathPoints[i + 1] - pathPoints[i]);
                const auto colorOf  = [](float alpha) {
                    return (static_cast<uint32_t>(std::lround(std::clamp(alpha, 0.0f, 1.0f) * 255.0f)) << 24) | 0x00FFFFFFu;
                };
                const uint32_t ca = colorOf(pathAlpha[i]), cb = colorOf(pathAlpha[i + 1]);
                const auto make   = [](const glm::dvec3& own, const glm::dvec3& other, float side, double along2, uint32_t color) {
                    return VecVertex{static_cast<float>(own.x),   static_cast<float>(own.y),   static_cast<float>(own.z),
                                     static_cast<float>(other.x), static_cast<float>(other.y), static_cast<float>(other.z),
                                     side, static_cast<float>(along2), color};
                };
                pathVertices.push_back(make(pa, pb, -1.0f, along, ca));
                pathVertices.push_back(make(pa, pb, 1.0f, along, ca));
                pathVertices.push_back(make(pb, pa, 1.0f, along + len, cb));
                pathVertices.push_back(make(pb, pa, -1.0f, along + len, cb));
                along += len;
                MapVertex ma{}, mb{};
                if (f.scene->showsMap()) {
                    const glm::vec3 a = toMapLocal(pathPoints[i], group.mapOrigin);
                    const glm::vec3 b = toMapLocal(pathPoints[i + 1], group.mapOrigin);
                    ma                = MapVertex{a.x, a.y, a.z, b.x, b.y, b.z};
                    mb                = MapVertex{b.x, b.y, b.z, a.x, a.y, a.z};
                }
                pathMapVertices.insert(pathMapVertices.end(), {ma, ma, mb, mb});
            }
            group.vertexCount = static_cast<uint32_t>(pathVertices.size()) - group.firstVertex;
            pathGroups.push_back(group);
        }

        const uint32_t total = static_cast<uint32_t>(pathVertices.size());
        if (bgfx::getAvailTransientVertexBuffer(total, layout) < total) {
            return; // out of transient memory this frame
        }
        if (bgfx::getAvailTransientVertexBuffer(total, mapLayout) < total) {
            return;
        }
        bgfx::TransientVertexBuffer tvb;
        bgfx::allocTransientVertexBuffer(&tvb, total, layout);
        std::memcpy(tvb.data, pathVertices.data(), static_cast<size_t>(total) * sizeof(VecVertex));
        bgfx::TransientVertexBuffer tvbMap;
        bgfx::allocTransientVertexBuffer(&tvbMap, total, mapLayout);
        std::memcpy(tvbMap.data, pathMapVertices.data(), static_cast<size_t>(total) * sizeof(MapVertex));

        const float glow = pg.style == LineStyle::Glow ? std::max(0.25f, pg.glowPower) : 0.0f;
        const glm::vec4 tint = pg.color.vec();
        const glm::vec4 p0(1.0f, 0.0f, f.fbW, f.fbH);
        const glm::vec4 p1(pg.widthPixels * f.ratio, 0.0f, glow, f.nearPlane);
        const glm::vec4 p2(f.focal, 0.0f, 0.0f, 1.0f); // w: tight caps, the path is many short segments
        const glm::vec4 zero(0.0f);
        const std::vector<double> single{0.0};
        const std::vector<double>& offsets = f.scene->showsMap() ? f.scene->wrapOffsets : single;
        for (const PathGroup& group : pathGroups) {
            glm::dmat4 model(1.0);
            model[3] = glm::dvec4(group.center - f.eye, 1.0);
            const glm::mat4 modelF(model);
            const glm::vec4 chunkUp(group.up, 0.0f);
            for (const double wrap : offsets) {
                bgfx::setTransform(glm::value_ptr(modelF));
                bgfx::setVertexBuffer(0, &tvb, group.firstVertex, group.vertexCount);
                bgfx::setVertexBuffer(1, &tvbMap, group.firstVertex, group.vertexCount);
                bgfx::setIndexBuffer(quadIndexBuffer, 0, group.vertexCount / 4 * 6);
                bgfx::setUniform(uParams0, glm::value_ptr(p0));
                bgfx::setUniform(uParams1, glm::value_ptr(p1));
                bgfx::setUniform(uParams2, glm::value_ptr(p2));
                bgfx::setUniform(uTint, glm::value_ptr(tint));
                bgfx::setUniform(uColor2, glm::value_ptr(zero));
                sceneUniforms.set(*f.scene);
                const glm::vec4 mapOffset = mapOffsetUniform(*f.scene, group.mapOrigin, wrap);
                bgfx::setUniform(uMapOffset, glm::value_ptr(mapOffset));
                bgfx::setUniform(uChunkUp, glm::value_ptr(chunkUp));
                {
                    const glm::vec4 noFabric(0.0f, static_cast<float>(wallSeconds), 0.0f, 0.0f);
                    bgfx::setUniform(uFabricInfo, glm::value_ptr(noFabric));
                }
                bgfx::setTexture(0, uTex, f.white);
                bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | context->depthTestState(true) |
                               BGFX_STATE_BLEND_ALPHA | BGFX_STATE_MSAA);
                bgfx::submit(f.view, program);
                ++stats.drawCalls;
            }
        }
        ++stats.paths;
    }

    static double positiveMod(double x, double m) {
        const double r = std::fmod(x, m);
        return r < 0.0 ? r + m : r;
    }

    // Submits one particle system: a pool of quads whose state the vertex
    // shader derives from the uniforms below (see vs_particle.sc).
    void drawParticles(Gpu& gpu, const FrameParams& f) {
        const Entity& e                  = *gpu.entity;
        const ParticleSystemGraphics& pg = *e.particleSystem;
        const double rate                = std::max(0.0, pg.emissionRate);
        const double lifeMax             = std::max({pg.lifetimeMaxSeconds, pg.lifetimeMinSeconds, 0.01});
        const double lifeMin             = std::clamp(pg.lifetimeMinSeconds, 0.0, lifeMax);
        if (rate <= 0.0) {
            return;
        }
        const uint32_t cap = std::clamp<uint32_t>(static_cast<uint32_t>(std::max(1, pg.maxParticles)), 1u, kMaxParticles);
        const uint32_t N   = std::clamp<uint32_t>(static_cast<uint32_t>(std::ceil(rate * lifeMax)) + 1u, 1u, cap);

        // How many particles have been emitted, and how far into the next one.
        double t;
        double emitted = static_cast<double>(N);
        if (pg.timeSource == ParticleTimeSource::Wall) {
            t = wallSeconds;
        } else {
            std::optional<JulianDate> start = pg.startTime;
            if (!start && !e.availabilityIntervals.empty()) {
                start = e.availabilityIntervals.start();
            }
            if (start) {
                t = simTime.secondsDifference(*start);
                if (t < 0.0) {
                    return; // not started yet
                }
                emitted = std::floor(t * rate) + 1.0;
            } else {
                t = simTime.secondsDifference(JulianDate()); // forever: only the phase matters
            }
        }
        const double kNow    = std::floor(t * rate);
        const double frac    = t * rate - kNow;
        const double kModN   = positiveMod(kNow, static_cast<double>(N));
        const double kMod16  = positiveMod(kNow, 65536.0);
        const double liveCnt = std::min(emitted, static_cast<double>(N));

        const glm::dmat3 enu = enuBasisAt(gpu.anchor);
        glm::dvec3 axis = pg.direction;
        axis = glm::dot(axis, axis) > 1e-12 ? glm::normalize(axis) : glm::dvec3(0.0, 0.0, 1.0);
        glm::dvec3 velocityEnu(0.0);
        if (pg.leaveTrail && gpu.dynamic && pg.timeSource == ParticleTimeSource::Simulation) {
            if (const auto v = e.positionProperty->velocityEcef(simTime)) {
                velocityEnu = glm::transpose(enu) * *v;
            }
        }

        const glm::vec4 uniforms[11] = {
            glm::vec4(static_cast<float>(N), static_cast<float>(kModN), static_cast<float>(frac), static_cast<float>(liveCnt)),
            glm::vec4(static_cast<float>(rate), static_cast<float>(lifeMin), static_cast<float>(lifeMax), static_cast<float>(kMod16)),
            glm::vec4(static_cast<float>(pg.speedMinMetersPerSecond), static_cast<float>(pg.speedMaxMetersPerSecond),
                      static_cast<float>(std::cos(std::clamp(pg.coneHalfAngleDeg, 0.0, 180.0) * kDegToRad)),
                      static_cast<float>(pg.seed % 997u)),
            glm::vec4(pg.startSizeMeters, pg.endSizeMeters, pg.softness, 0.0f),
            glm::vec4(glm::vec3(pg.gravity), 0.0f),
            glm::vec4(glm::vec3(pg.wind), 0.0f),
            glm::vec4(glm::vec3(pg.emitterHalfExtent), 0.0f),
            glm::vec4(glm::vec3(axis), 0.0f),
            glm::vec4(glm::vec3(velocityEnu), 0.0f),
            pg.startColor.vec(),
            pg.endColor.vec(),
        };
        for (int i = 0; i < 11; ++i) {
            bgfx::setUniform(uPart[i], glm::value_ptr(uniforms[i]));
        }

        // The emitter's East-North-Up frame, relative to the eye.
        const glm::dvec3 origin = gpu.anchor + enu * pg.offset;
        const SceneView& scene  = *f.scene;
        const glm::dvec3 up3    = glm::normalize(glm::dvec3(enu[2]));
        glm::dmat4 globeModel(1.0);
        if (scene.showsGlobe()) {
            globeModel[0] = glm::dvec4(enu[0], 0.0);
            globeModel[1] = glm::dvec4(enu[1], 0.0);
            globeModel[2] = glm::dvec4(enu[2], 0.0);
            const auto carto = projection.ellipsoid().cartesianToCartographic(origin);
            const double lift = carto ? (scene.exaggeration - 1.0) * (carto->height - scene.exaggerationRelativeHeight) : 0.0;
            globeModel[3] = glm::dvec4(origin - f.eye + up3 * lift, 1.0);
        }
        // The emitter is a rigid object: on the map its East-North-Up frame is the
        // map's x, y, z (the renderer's axes Y, Z, X). The two frames are blended.
        glm::dmat4 mapModel(1.0);
        if (scene.showsMap()) {
            mapModel[0] = glm::dvec4(0.0, 1.0, 0.0, 0.0);
            mapModel[1] = glm::dvec4(0.0, 0.0, 1.0, 0.0);
            mapModel[2] = glm::dvec4(1.0, 0.0, 0.0, 0.0);
        }
        const std::vector<double> single{0.0};
        const std::vector<double>& offsets = scene.showsMap() ? scene.wrapOffsets : single;
        for (const double wrap : offsets) {
            if (scene.showsMap()) {
                glm::dvec3 mapOrigin(0.0);
                glm::vec3 unusedUp;
                mapOriginOf(origin, mapOrigin, unusedUp);
                const double z = scene.exaggerate(mapOrigin.z) * scene.heightScale - scene.eyeMap.z;
                mapModel[3]    = glm::dvec4(z, mapOrigin.x + wrap - scene.eyeMap.x, mapOrigin.y - scene.eyeMap.y, 1.0);
            }
            glm::dmat4 model(1.0);
            const double w = scene.globeBlend;
            for (int c = 0; c < 4; ++c) {
                model[c] = globeModel[c] * (1.0 - w) + mapModel[c] * w;
            }
            const glm::mat4 modelF(model);
            bgfx::setTransform(glm::value_ptr(modelF));
            bgfx::setVertexBuffer(0, particleVbh, 0, N * 4);
            bgfx::setIndexBuffer(quadIndexBuffer, 0, N * 6);
            bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | context->depthTestState(true) |
                           (pg.blend == ParticleBlend::Additive ? BGFX_STATE_BLEND_ADD : BGFX_STATE_BLEND_ALPHA) |
                           BGFX_STATE_MSAA);
            bgfx::submit(f.view, particleProgram);
            ++stats.drawCalls;
        }
        ++stats.particleSystems;
        stats.particlesPooled += N;
    }

    void flattenShapes() {
        shapes.clear();
        for (auto& [id, gpu] : entities) {
            gpu.shapeBase = shapes.size();
            for (const EntityPickShape& s : gpu.shapes) {
                shapes.push_back(s);
                shapes.back().active = gpu.visible;
            }
        }
        shapesDirty = false;
    }
};

// ============================================================================

EntityRenderer::EntityRenderer() : _impl(std::make_unique<Impl>()) {}
EntityRenderer::~EntityRenderer() { shutdown(); }

bool EntityRenderer::init(const BgfxContext& context, BgfxPrepareRendererResources& prepare,
                          const CesiumAsync::AsyncSystem& async, const std::string& fontPath) {
    Impl& s = *_impl;
    if (s.initialized) {
        return true;
    }
    s.context = &context;
    s.prepare = &prepare;
    s.asyncCopy = std::make_unique<CesiumAsync::AsyncSystem>(async);
    s.async     = s.asyncCopy.get();

    s.program = context.loadProgram("vs_vector", "fs_vector");
    if (!bgfx::isValid(s.program)) {
        std::fprintf(stderr, "Failed to load the vector shader program (vs_vector / fs_vector).\n");
        s.asyncCopy.reset();
        return false;
    }
    s.layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Normal, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Uint8, true)
        .end();

    s.mapLayout.begin()
        .add(bgfx::Attrib::TexCoord5, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord6, 3, bgfx::AttribType::Float)
        .end();
    s.projection = prepare.mapProjection();
    s.sceneUniforms.create();
    s.uMapOffset = bgfx::createUniform("u_mapOffset", bgfx::UniformType::Vec4);
    s.uChunkUp   = bgfx::createUniform("u_chunkUp", bgfx::UniformType::Vec4);
    s.uFabric    = bgfx::createUniform("u_fabric", bgfx::UniformType::Vec4, 16);
    s.uFabricInfo = bgfx::createUniform("u_fabricInfo", bgfx::UniformType::Vec4);
    s.uParams0 = bgfx::createUniform("u_vecParams0", bgfx::UniformType::Vec4);
    s.uParams1 = bgfx::createUniform("u_vecParams1", bgfx::UniformType::Vec4);
    s.uParams2 = bgfx::createUniform("u_vecParams2", bgfx::UniformType::Vec4);
    s.uTint    = bgfx::createUniform("u_vecTint", bgfx::UniformType::Vec4);
    s.uColor2  = bgfx::createUniform("u_vecColor2", bgfx::UniformType::Vec4);
    s.uTex     = bgfx::createUniform("s_vecTex", bgfx::UniformType::Sampler);

    // One index pattern serves every quad-based chunk (line segments, sprites, glyphs).
    std::vector<uint16_t> indices;
    indices.reserve(kMaxQuadsPerChunk * 6);
    for (uint32_t q = 0; q < kMaxQuadsPerChunk; ++q) {
        const auto b = static_cast<uint16_t>(q * 4);
        for (uint16_t i : {0, 1, 3, 0, 3, 2}) {
            indices.push_back(static_cast<uint16_t>(b + i));
        }
    }
    s.quadIndexBuffer = bgfx::createIndexBuffer(bgfx::copy(indices.data(), static_cast<uint32_t>(indices.size() * 2)));

    // Particle systems: a pool of kMaxParticles camera-facing quads (corner, slot).
    s.particleProgram = context.loadProgram("vs_particle", "fs_particle");
    if (!bgfx::isValid(s.particleProgram)) {
        std::fprintf(stderr, "Failed to load the particle shader program (vs_particle / fs_particle).\n");
    } else {
        static const char* kNames[11] = {"u_partTime",  "u_partEmit",  "u_partShape", "u_partSize",   "u_partGravity", "u_partWind",
                                         "u_partBox",   "u_partAxis",  "u_partVel",   "u_partColor0", "u_partColor1"};
        for (int i = 0; i < 11; ++i) {
            s.uPart[i] = bgfx::createUniform(kNames[i], bgfx::UniformType::Vec4);
        }
        bgfx::VertexLayout particleLayout;
        particleLayout.begin().add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float).end();
        std::vector<float> corners;
        corners.reserve(static_cast<size_t>(kMaxParticles) * 12);
        for (uint32_t slot = 0; slot < kMaxParticles; ++slot) {
            // Same corner order as the sprite quads (top-left, top-right, bottom-left, bottom-right).
            const float f = static_cast<float>(slot);
            for (const auto& c : {std::pair<float, float>{-1, 1}, {1, 1}, {-1, -1}, {1, -1}}) {
                corners.push_back(c.first);
                corners.push_back(c.second);
                corners.push_back(f);
            }
        }
        s.particleVbh = bgfx::createVertexBuffer(bgfx::copy(corners.data(), static_cast<uint32_t>(corners.size() * sizeof(float))), particleLayout);
    }

    if (s.font.build(fontPath)) {
        s.fontTexture = bgfx::createTexture2D(
            static_cast<uint16_t>(s.font.width()), static_cast<uint16_t>(s.font.height()), false, 1,
            bgfx::TextureFormat::R8, BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
            bgfx::copy(s.font.pixels().data(), static_cast<uint32_t>(s.font.pixels().size())));
    }
    s.initialized = true;
    return true;
}

void EntityRenderer::shutdown() {
    Impl& s = *_impl;
    if (!s.initialized) {
        return;
    }
    for (auto& [id, gpu] : s.entities) {
        s.destroyContents(gpu, false);
    }
    s.entities.clear();
    // Any image a chunk did not own anymore.
    for (auto& [key, image] : s.images) {
        if (bgfx::isValid(image.texture)) {
            bgfx::destroy(image.texture);
        }
    }
    s.images.clear();
    s.shapes.clear();
    s.modelsToDraw.clear();
    if (bgfx::isValid(s.fontTexture)) {
        bgfx::destroy(s.fontTexture);
        s.fontTexture = BGFX_INVALID_HANDLE;
    }
    if (bgfx::isValid(s.quadIndexBuffer)) {
        bgfx::destroy(s.quadIndexBuffer);
        s.quadIndexBuffer = BGFX_INVALID_HANDLE;
    }
    s.sceneUniforms.destroy();
    for (bgfx::UniformHandle* u : {&s.uParams0, &s.uParams1, &s.uParams2, &s.uTint, &s.uColor2, &s.uTex, &s.uMapOffset, &s.uChunkUp, &s.uFabric, &s.uFabricInfo}) {
        if (bgfx::isValid(*u)) {
            bgfx::destroy(*u);
            *u = BGFX_INVALID_HANDLE;
        }
    }
    for (bgfx::UniformHandle& u : s.uPart) {
        if (bgfx::isValid(u)) {
            bgfx::destroy(u);
            u = BGFX_INVALID_HANDLE;
        }
    }
    if (bgfx::isValid(s.particleVbh)) {
        bgfx::destroy(s.particleVbh);
        s.particleVbh = BGFX_INVALID_HANDLE;
    }
    if (bgfx::isValid(s.particleProgram)) {
        bgfx::destroy(s.particleProgram);
        s.particleProgram = BGFX_INVALID_HANDLE;
    }
    if (bgfx::isValid(s.program)) {
        bgfx::destroy(s.program);
        s.program = BGFX_INVALID_HANDLE;
    }
    s.asyncCopy.reset();
    s.async       = nullptr;
    s.initialized = false;
    s.shapesDirty = true;
    s.lastGroundVersion = ~0ull;
    s.syncedVersion     = ~0ull; // rebuild everything after a re-init
}

void EntityRenderer::setShadowBinder(std::function<void()> binder) {
    _impl->shadowBinder = std::move(binder);
}

void EntityRenderer::setTime(const JulianDate& simulationTime, double wallSeconds) {
    _impl->simTime     = simulationTime;
    _impl->wallSeconds = wallSeconds;
}

void EntityRenderer::update(const EntityManager& manager, const HeightSampler& sampler, uint64_t groundVersion) {
    Impl& s = *_impl;
    if (!s.initialized) {
        return;
    }
    const auto now   = SteadyClock::now();
    s.sampler        = sampler;
    s.deadline       = now + std::chrono::duration_cast<SteadyClock::duration>(std::chrono::duration<double>(kBuildBudgetSeconds));
    s.samplesThisFrame = 0;

    // Ground changed (tiles loaded / refined): start a new epoch, at most every kEpochIntervalSeconds.
    if (groundVersion != s.lastGroundVersion &&
        (s.lastGroundVersion == ~0ull ||
         std::chrono::duration<double>(now - s.lastEpochBump).count() >= kEpochIntervalSeconds)) {
        ++s.epoch;
        s.lastGroundVersion = groundVersion;
        s.lastEpochBump     = now;
    }

    const uint64_t version = manager.version();
    if (version == s.syncedVersion && s.epoch == s.syncedEpoch && s.syncedPending == 0) {
        return; // nothing changed since the last pass
    }
    const std::vector<EntityManager::Item> items = manager.snapshot();

    // Removed entities.
    std::unordered_set<EntityId> present;
    present.reserve(items.size());
    for (const auto& item : items) {
        present.insert(item.id);
    }
    for (auto it = s.entities.begin(); it != s.entities.end();) {
        if (present.count(it->first) == 0) {
            s.destroyContents(it->second, false);
            it = s.entities.erase(it);
            s.shapesDirty = true;
        } else {
            ++it;
        }
    }

    // New / changed / re-clamping entities.
    uint32_t pending = 0;
    bool first       = true;
    for (const auto& item : items) {
        Impl::Gpu& gpu = s.entities[item.id];
        if (gpu.visible != item.visible) {
            gpu.visible   = item.visible;
            s.shapesDirty = true;
        }
        if (!item.visible) {
            continue;
        }
        const bool stale = !gpu.built || gpu.revision != item.revision || !gpu.complete ||
                           (gpu.needsGround && gpu.groundEpoch != s.epoch);
        if (!stale) {
            continue;
        }
        if (!first && SteadyClock::now() > s.deadline) {
            ++pending;
            continue;
        }
        first = false;
        if (!s.build(gpu, item.entity, item.revision)) {
            gpu.complete = false;
            gpu.entity   = item.entity;
            if (!gpu.built) {
                gpu.revision = item.revision;
            }
            ++pending;
        }
    }
    if (s.shapesDirty) {
        s.flattenShapes();
    }
    s.stats.entities = static_cast<uint32_t>(s.entities.size());
    s.stats.pending  = pending;
    s.syncedVersion  = version;
    s.syncedEpoch    = s.epoch;
    s.syncedPending  = pending;
}

void EntityRenderer::render(bgfx::ViewId view, const GlobeCamera& camera, uint32_t windowWidth, uint32_t windowHeight,
                            uint32_t framebufferWidth, uint32_t framebufferHeight, const SceneView& scene) {
    Impl& s = *_impl;
    s.modelsToDraw.clear();
    s.stats.drawCalls = 0;
    if (!s.initialized) {
        return;
    }
    const glm::dvec3 eye = camera.getPositionEcef();
    const bool onMap     = scene.mapDominates();
    const double ratio   = static_cast<double>(framebufferWidth) / static_cast<double>(std::max(1u, windowWidth));
    const auto fbW       = static_cast<float>(framebufferWidth);
    const auto fbH       = static_cast<float>(framebufferHeight);
    const float focal    = static_cast<float>(0.5 * fbH / std::tan(camera.getVerticalFovRad() * 0.5));

    // Pass 1: visibility, scale, declutter.
    struct Candidate {
        Chunk* chunk;
        Impl::Gpu* gpu;
        glm::dvec2 px;
    };
    std::vector<Chunk*> drawLists[4];
    std::vector<Candidate> declutterable;
    struct Occupied {
        float x0, y0, x1, y1;
    };
    std::vector<Occupied> occupied;
    const auto rectOf = [&](const Chunk& c, const glm::dvec2& px) {
        return Occupied{static_cast<float>(px.x) + c.rect.x * c.scale - 1.0f, static_cast<float>(px.y) - c.rect.w * c.scale - 1.0f,
                        static_cast<float>(px.x) + c.rect.z * c.scale + 1.0f, static_cast<float>(px.y) - c.rect.y * c.scale + 1.0f};
    };

    s.stats.paths           = 0;
    s.stats.particleSystems = 0;
    s.stats.particlesPooled = 0;
    s.activePaths.clear();
    s.activeParticles.clear();
    for (auto& [id, gpu] : s.entities) {
        if (!gpu.visible || !gpu.built) {
            continue;
        }
        const Entity& ent = *gpu.entity;
        // Available at the current time, and (if time-dynamic) somewhere?
        bool shown = ent.availabilityIntervals.isAvailableAt(s.simTime);
        if (shown && gpu.dynamic) {
            if (const auto p = ent.positionProperty->evaluateEcef(s.simTime)) {
                gpu.anchor = *p;
            } else {
                shown = false;
            }
        }
        gpu.available = shown;
        if (!shown) {
            for (size_t i = 0; i < gpu.shapes.size(); ++i) {
                s.shapes[gpu.shapeBase + i].active = false;
            }
            gpu.shapesSuppressed = true;
            continue;
        }
        if (gpu.shapesSuppressed) {
            for (size_t i = 0; i < gpu.shapes.size(); ++i) {
                s.shapes[gpu.shapeBase + i].active = true;
            }
            gpu.shapesSuppressed = false;
        }
        if (gpu.model) {
            if (gpu.dynamic || ent.orientation) {
                const glm::dquat rotation = s.modelRotation(ent, *ent.model, gpu.anchor, gpu.lastRotation);
                Impl::applyModelTransform(gpu, Impl::modelTransformFor(gpu.anchor, rotation, static_cast<double>(ent.model->scale)));
                if (gpu.modelShapeSlot >= 0) {
                    s.shapes[gpu.shapeBase + static_cast<size_t>(gpu.modelShapeSlot)].points[0] = gpu.anchor;
                }
            }
            s.modelsToDraw.push_back(gpu.model);
        }
        if (ent.path && ent.path->show && gpu.dynamic) {
            s.activePaths.push_back(&gpu);
        }
        if (ent.particleSystem && ent.particleSystem->show && bgfx::isValid(s.particleProgram)) {
            s.activeParticles.push_back(&gpu);
        }
        for (Chunk& chunk : gpu.chunks) {
            if (gpu.dynamic && chunk.isPoint) {
                chunk.center = gpu.anchor;
                if (scene.showsMap()) {
                    s.mapOriginOf(chunk.center, chunk.mapOrigin, chunk.up);
                } else {
                    chunk.up = glm::vec3(glm::normalize(chunk.center));
                }
                if (chunk.shapeSlot >= 0) {
                    s.shapes[gpu.shapeBase + static_cast<size_t>(chunk.shapeSlot)].points[0] = gpu.anchor;
                }
            }
            chunk.hidden = false;
            // The point on the map, where the map is what is on screen.
            const glm::dvec3 onMapPoint(chunk.mapOrigin.x, chunk.mapOrigin.y,
                                        scene.exaggerate(chunk.mapOrigin.z) * scene.heightScale);
            chunk.distance = onMap ? glm::length(onMapPoint - scene.eyeMap) : glm::length(chunk.center - eye);
            if (chunk.isPoint) {
                glm::dvec2 px;
                double depth = 0.0;
                bool visible;
                if (onMap) {
                    const GlobeCamera::MapPose pose = camera.getMapPose();
                    const glm::dvec3 v              = onMapPoint - pose.position;
                    const double z                  = glm::dot(v, pose.forward);
                    visible                         = z > 1e-6;
                    if (visible) {
                        const double w        = static_cast<double>(std::max(1u, windowWidth));
                        const double h        = static_cast<double>(std::max(1u, windowHeight));
                        const double tanHalfY = std::tan(camera.getVerticalFovRad() * 0.5);
                        const glm::dvec3 right = glm::normalize(glm::cross(pose.forward, pose.up));
                        const double ndcX     = glm::dot(v, right) / (z * tanHalfY * (w / h));
                        const double ndcY     = glm::dot(v, pose.up) / (z * tanHalfY);
                        px                    = glm::dvec2((ndcX * 0.5 + 0.5) * w, (0.5 - ndcY * 0.5) * h);
                        depth                 = z;
                    }
                } else {
                    visible = !(scene.showsMap() == false && horizonOccluded(eye, chunk.center)) &&
                              vectormath::projectToPixels(camera, chunk.center, windowWidth, windowHeight, px, &depth);
                }
                if (!visible) {
                    chunk.hidden = true;
                } else {
                    chunk.scale = static_cast<float>(chunk.scaleByDistance ? chunk.scaleByDistance->evaluate(chunk.distance) : 1.0);
                    // Only chunks that opted in take part: they hide each other when
                    // they overlap, the nearer one wins. The rest are never hidden
                    // and do not hide anything.
                    if (chunk.declutter) {
                        declutterable.push_back({&chunk, &gpu, px});
                    }
                }
                if (chunk.shapeSlot >= 0) {
                    EntityPickShape& shape = s.shapes[gpu.shapeBase + static_cast<size_t>(chunk.shapeSlot)];
                    shape.scale  = chunk.scale;
                    shape.active = !chunk.hidden;
                }
            }
        }
    }
    std::sort(declutterable.begin(), declutterable.end(),
              [](const Candidate& a, const Candidate& b) { return a.chunk->distance < b.chunk->distance; });
    for (const Candidate& c : declutterable) {
        const Occupied r = rectOf(*c.chunk, c.px);
        bool overlaps    = false;
        for (const Occupied& o : occupied) {
            if (r.x0 < o.x1 && r.x1 > o.x0 && r.y0 < o.y1 && r.y1 > o.y0) {
                overlaps = true;
                break;
            }
        }
        if (overlaps) {
            c.chunk->hidden = true;
            if (c.chunk->shapeSlot >= 0) {
                s.shapes[c.gpu->shapeBase + static_cast<size_t>(c.chunk->shapeSlot)].active = false;
            }
        } else {
            occupied.push_back(r);
        }
    }
    for (auto& [id, gpu] : s.entities) {
        if (!gpu.visible || !gpu.built || !gpu.available) {
            continue;
        }
        for (Chunk& chunk : gpu.chunks) {
            if (!chunk.hidden && bgfx::isValid(chunk.vbh)) {
                drawLists[static_cast<int>(chunk.kind)].push_back(&chunk);
            }
        }
    }

    // Pass 2: draw (fills, lines, sprites, text: later kinds on top).
    const bgfx::TextureHandle white = s.prepare->getFallbackWhiteTexture();
    const float nearPlane = static_cast<float>(scene.showsMap() ? scene.nearPlane : camera.getNearPlane());
    const Impl::FrameParams frame{view, eye, fbW, fbH, focal, static_cast<float>(ratio), nearPlane, white, &scene};
    for (int k = 0; k < 4; ++k) {
        if (k == 2) {
            for (Impl::Gpu* gpu : s.activePaths) {
                s.drawPath(*gpu, frame);
            }
        }
        for (Chunk* chunk : drawLists[k]) {
            glm::dmat4 model(1.0);
            model[3] = glm::dvec4(chunk->center - eye, 1.0);
            const glm::mat4 modelF(model);

            const float bias = chunk->biasBase + chunk->biasPerMeter * static_cast<float>(chunk->distance);
            const float r    = static_cast<float>(ratio);
            const glm::vec4 p0(static_cast<float>(k), bias, fbW, fbH);
            glm::vec4 p1(0.0f, 0.0f, 0.0f, nearPlane);
            if (chunk->kind == Kind::Line) {
                p1.x = chunk->width * r;
                p1.y = chunk->dash * r;
                p1.z = chunk->glow;
            } else if (chunk->isPoint) {
                p1.x = chunk->scale * r;
            }
            const glm::vec4 p2(focal, chunk->outline, chunk->snap ? 1.0f : 0.0f, 0.0f);
            const glm::vec4 chunkUp(chunk->up, 0.0f);

            bgfx::TextureHandle texture = white;
            if (chunk->useFontAtlas && bgfx::isValid(s.fontTexture)) {
                texture = s.fontTexture;
            } else if (!chunk->imageKey.empty()) {
                const auto it = s.images.find(chunk->imageKey);
                if (it != s.images.end() && bgfx::isValid(it->second.texture)) {
                    texture = it->second.texture;
                }
            }

            // The flat map repeats around the world: once per visible copy.
            const std::vector<double> single{0.0};
            const std::vector<double>& offsets = scene.showsMap() ? scene.wrapOffsets : single;
            for (const double wrap : offsets) {
                bgfx::setTransform(glm::value_ptr(modelF));
                bgfx::setVertexBuffer(0, chunk->vbh);
                bgfx::setVertexBuffer(1, chunk->mapVbh);
                if (chunk->kind == Kind::Fill) {
                    bgfx::setIndexBuffer(chunk->ibh);
                } else {
                    bgfx::setIndexBuffer(s.quadIndexBuffer, 0, chunk->indexCount);
                }
                bgfx::setUniform(s.uParams0, glm::value_ptr(p0));
                bgfx::setUniform(s.uParams1, glm::value_ptr(p1));
                bgfx::setUniform(s.uParams2, glm::value_ptr(p2));
                bgfx::setUniform(s.uTint, glm::value_ptr(chunk->tint));
                bgfx::setUniform(s.uColor2, glm::value_ptr(chunk->color2));
                s.sceneUniforms.set(scene);
                const glm::vec4 mapOffset = Impl::mapOffsetUniform(scene, chunk->mapOrigin, wrap);
                bgfx::setUniform(s.uMapOffset, glm::value_ptr(mapOffset));
                bgfx::setUniform(s.uChunkUp, glm::value_ptr(chunkUp));
                {
                    const glm::vec4 info(static_cast<float>(chunk->fabric.layerCount), static_cast<float>(s.wallSeconds),
                                         0.0f, 0.0f);
                    bgfx::setUniform(s.uFabricInfo, glm::value_ptr(info));
                    if (chunk->fabric.layerCount > 0) {
                        bgfx::setUniform(s.uFabric, glm::value_ptr(chunk->fabric.data[0]), 16);
                    }
                }
                if (chunk->kind == Kind::Fill && s.shadowBinder) {
                    s.shadowBinder();
                }
                bgfx::setTexture(0, s.uTex, texture);
                bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | s.context->depthTestState(true) |
                               BGFX_STATE_BLEND_ALPHA | BGFX_STATE_MSAA);
                bgfx::submit(view, s.program);
                ++s.stats.drawCalls;
            }
        }
    }
    // Particles last: translucent, depth-tested, never written to depth.
    for (Impl::Gpu* gpu : s.activeParticles) {
        s.drawParticles(*gpu, frame);
    }
}

std::optional<glm::dvec3> EntityRenderer::anchorOf(const EntityId& id) const {
    const auto it = _impl->entities.find(id);
    if (it == _impl->entities.end() || !it->second.built) {
        return std::nullopt;
    }
    return it->second.anchor;
}

const std::vector<EntityPickShape>& EntityRenderer::pickShapes() const noexcept { return _impl->shapes; }
const std::vector<const BgfxTileRenderResources*>& EntityRenderer::modelsToDraw() const noexcept {
    return _impl->modelsToDraw;
}
EntityRenderer::Stats EntityRenderer::stats() const noexcept { return _impl->stats; }

size_t EntityRenderer::chunkCount() const noexcept {
    size_t n = 0;
    for (const auto& [id, gpu] : _impl->entities) {
        n += gpu.chunks.size();
    }
    return n;
}
size_t EntityRenderer::imageCount() const noexcept { return _impl->images.size(); }
size_t EntityRenderer::modelCount() const noexcept {
    size_t n = 0;
    for (const auto& [id, gpu] : _impl->entities) {
        n += gpu.model ? 1 : 0;
    }
    return n;
}

} // namespace cesium_bgfx
