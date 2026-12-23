#include "BgfxPrepareRendererResources.h"

#include <CesiumAsync/AsyncSystem.h>
#include <CesiumGltf/AccessorView.h>
#include <CesiumGltf/Model.h>
#include <CesiumGltfContent/GltfUtilities.h>
#include <CesiumImage/ImageAsset.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace cesium_bgfx {

namespace {

// CPU-side intermediate structures created on the worker thread and consumed on the main thread.
struct PreparedTextureData {
    uint16_t width = 0;
    uint16_t height = 0;
    uint64_t samplerFlags = 0;
    std::vector<uint8_t> rgbaPixels;
};

struct PreparedPrimitiveData {
    std::vector<TileVertex> vertices;
    std::vector<uint16_t> indices16;
    std::vector<uint32_t> indices32;
    glm::dmat4 modelToEcef{1.0};
    glm::vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    int32_t textureIndex = -1;
    bool doubleSided = false;
};

struct PreparedTileLoadData {
    std::vector<PreparedTextureData> textures;
    std::vector<PreparedPrimitiveData> primitives;
};

inline uint32_t packAbgr(float r, float g, float b, float a) {
    const auto toByte = [](float v) -> uint32_t {
        const float clamped = std::clamp(v, 0.0f, 1.0f);
        return static_cast<uint32_t>(std::lround(clamped * 255.0f)) & 0xFFu;
    };
    return (toByte(a) << 24u) | (toByte(b) << 16u) | (toByte(g) << 8u) | toByte(r);
}

uint64_t gltfSamplerToBgfxFlags(const CesiumGltf::Sampler* sampler) {
    if (!sampler) {
        return 0;
    }

    uint64_t flags = 0;

    // Wrap S (U)
    switch (sampler->wrapS) {
        case CesiumGltf::Sampler::WrapS::CLAMP_TO_EDGE:
            flags |= BGFX_SAMPLER_U_CLAMP;
            break;
        case CesiumGltf::Sampler::WrapS::MIRRORED_REPEAT:
            flags |= BGFX_SAMPLER_U_MIRROR;
            break;
        default:
            break; // Repeat is default in bgfx
    }

    // Wrap T (V)
    switch (sampler->wrapT) {
        case CesiumGltf::Sampler::WrapT::CLAMP_TO_EDGE:
            flags |= BGFX_SAMPLER_V_CLAMP;
            break;
        case CesiumGltf::Sampler::WrapT::MIRRORED_REPEAT:
            flags |= BGFX_SAMPLER_V_MIRROR;
            break;
        default:
            break;
    }

    if (sampler->magFilter &&
        *sampler->magFilter == CesiumGltf::Sampler::MagFilter::NEAREST) {
        flags |= BGFX_SAMPLER_MAG_POINT;
    }
    if (sampler->minFilter &&
        (*sampler->minFilter == CesiumGltf::Sampler::MinFilter::NEAREST ||
         *sampler->minFilter == CesiumGltf::Sampler::MinFilter::NEAREST_MIPMAP_NEAREST ||
         *sampler->minFilter == CesiumGltf::Sampler::MinFilter::NEAREST_MIPMAP_LINEAR)) {
        flags |= BGFX_SAMPLER_MIN_POINT;
    }

    return flags;
}

bool convertImageToRgba8(
    const CesiumImage::ImageAsset& image,
    std::vector<uint8_t>& outRgba) {
    if (image.width <= 0 || image.height <= 0 || image.pixelData.empty()) {
        return false;
    }

    // Phase 1 supports uncompressed 8-bit images (JPEG/PNG/WebP decoded by cesium-native).
    if (image.compressedPixelFormat != CesiumImage::GpuCompressedPixelFormat::NONE ||
        image.bytesPerChannel != 1) {
        return false;
    }

    const size_t pixelCount =
        static_cast<size_t>(image.width) * static_cast<size_t>(image.height);
    const size_t expectedInputBytes = pixelCount * static_cast<size_t>(image.channels);
    if (image.pixelData.size() < expectedInputBytes) {
        return false;
    }

    outRgba.resize(pixelCount * 4);
    const auto* src = reinterpret_cast<const uint8_t*>(image.pixelData.data());
    uint8_t* dst = outRgba.data();

    if (image.channels == 4) {
        std::memcpy(dst, src, pixelCount * 4);
    } else if (image.channels == 3) {
        for (size_t i = 0; i < pixelCount; ++i) {
            dst[i * 4 + 0] = src[i * 3 + 0];
            dst[i * 4 + 1] = src[i * 3 + 1];
            dst[i * 4 + 2] = src[i * 3 + 2];
            dst[i * 4 + 3] = 255;
        }
    } else if (image.channels == 2) {
        for (size_t i = 0; i < pixelCount; ++i) {
            dst[i * 4 + 0] = src[i * 2 + 0];
            dst[i * 4 + 1] = src[i * 2 + 0];
            dst[i * 4 + 2] = src[i * 2 + 0];
            dst[i * 4 + 3] = src[i * 2 + 1];
        }
    } else if (image.channels == 1) {
        for (size_t i = 0; i < pixelCount; ++i) {
            const uint8_t v = src[i];
            dst[i * 4 + 0] = v;
            dst[i * 4 + 1] = v;
            dst[i * 4 + 2] = v;
            dst[i * 4 + 3] = 255;
        }
    } else {
        return false;
    }

    return true;
}

void extractTexCoords(
    const CesiumGltf::Model& model,
    int32_t accessorIdx,
    std::vector<TileVertex>& vertices) {
    const CesiumGltf::Accessor* accessor =
        CesiumGltf::Model::getSafe(&model.accessors, accessorIdx);
    if (!accessor || accessor->type != CesiumGltf::Accessor::Type::VEC2) {
        return;
    }

    if (accessor->componentType == CesiumGltf::Accessor::ComponentType::FLOAT) {
        CesiumGltf::AccessorView<glm::vec2> view(model, *accessor);
        if (view.status() == CesiumGltf::AccessorViewStatus::Valid) {
            const size_t n = std::min(vertices.size(), static_cast<size_t>(view.size()));
            for (size_t i = 0; i < n; ++i) {
                vertices[i].u = view[static_cast<int64_t>(i)].x;
                vertices[i].v = view[static_cast<int64_t>(i)].y;
            }
        }
    } else if (accessor->componentType == CesiumGltf::Accessor::ComponentType::UNSIGNED_SHORT) {
        CesiumGltf::AccessorView<glm::u16vec2> view(model, *accessor);
        if (view.status() == CesiumGltf::AccessorViewStatus::Valid) {
            const float scale = accessor->normalized ? (1.0f / 65535.0f) : 1.0f;
            const size_t n = std::min(vertices.size(), static_cast<size_t>(view.size()));
            for (size_t i = 0; i < n; ++i) {
                const glm::u16vec2 uv = view[static_cast<int64_t>(i)];
                vertices[i].u = static_cast<float>(uv.x) * scale;
                vertices[i].v = static_cast<float>(uv.y) * scale;
            }
        }
    } else if (accessor->componentType == CesiumGltf::Accessor::ComponentType::UNSIGNED_BYTE) {
        CesiumGltf::AccessorView<glm::u8vec2> view(model, *accessor);
        if (view.status() == CesiumGltf::AccessorViewStatus::Valid) {
            const float scale = accessor->normalized ? (1.0f / 255.0f) : 1.0f;
            const size_t n = std::min(vertices.size(), static_cast<size_t>(view.size()));
            for (size_t i = 0; i < n; ++i) {
                const glm::u8vec2 uv = view[static_cast<int64_t>(i)];
                vertices[i].u = static_cast<float>(uv.x) * scale;
                vertices[i].v = static_cast<float>(uv.y) * scale;
            }
        }
    }
}

void extractVertexColors(
    const CesiumGltf::Model& model,
    int32_t accessorIdx,
    std::vector<TileVertex>& vertices) {
    const CesiumGltf::Accessor* accessor =
        CesiumGltf::Model::getSafe(&model.accessors, accessorIdx);
    if (!accessor) {
        return;
    }

    const bool isVec3 = (accessor->type == CesiumGltf::Accessor::Type::VEC3);
    const bool isVec4 = (accessor->type == CesiumGltf::Accessor::Type::VEC4);
    if (!isVec3 && !isVec4) {
        return;
    }

    if (accessor->componentType == CesiumGltf::Accessor::ComponentType::FLOAT) {
        if (isVec4) {
            CesiumGltf::AccessorView<glm::vec4> view(model, *accessor);
            if (view.status() == CesiumGltf::AccessorViewStatus::Valid) {
                const size_t n = std::min(vertices.size(), static_cast<size_t>(view.size()));
                for (size_t i = 0; i < n; ++i) {
                    const glm::vec4 c = view[static_cast<int64_t>(i)];
                    vertices[i].abgr = packAbgr(c.x, c.y, c.z, c.w);
                }
            }
        } else {
            CesiumGltf::AccessorView<glm::vec3> view(model, *accessor);
            if (view.status() == CesiumGltf::AccessorViewStatus::Valid) {
                const size_t n = std::min(vertices.size(), static_cast<size_t>(view.size()));
                for (size_t i = 0; i < n; ++i) {
                    const glm::vec3 c = view[static_cast<int64_t>(i)];
                    vertices[i].abgr = packAbgr(c.x, c.y, c.z, 1.0f);
                }
            }
        }
    } else if (accessor->componentType == CesiumGltf::Accessor::ComponentType::UNSIGNED_BYTE) {
        if (isVec4) {
            CesiumGltf::AccessorView<glm::u8vec4> view(model, *accessor);
            if (view.status() == CesiumGltf::AccessorViewStatus::Valid) {
                const size_t n = std::min(vertices.size(), static_cast<size_t>(view.size()));
                for (size_t i = 0; i < n; ++i) {
                    const glm::u8vec4 c = view[static_cast<int64_t>(i)];
                    vertices[i].abgr =
                        (static_cast<uint32_t>(c.w) << 24u) |
                        (static_cast<uint32_t>(c.z) << 16u) |
                        (static_cast<uint32_t>(c.y) << 8u) |
                        static_cast<uint32_t>(c.x);
                }
            }
        } else {
            CesiumGltf::AccessorView<glm::u8vec3> view(model, *accessor);
            if (view.status() == CesiumGltf::AccessorViewStatus::Valid) {
                const size_t n = std::min(vertices.size(), static_cast<size_t>(view.size()));
                for (size_t i = 0; i < n; ++i) {
                    const glm::u8vec3 c = view[static_cast<int64_t>(i)];
                    vertices[i].abgr =
                        (0xFFu << 24u) |
                        (static_cast<uint32_t>(c.z) << 16u) |
                        (static_cast<uint32_t>(c.y) << 8u) |
                        static_cast<uint32_t>(c.x);
                }
            }
        }
    } else if (accessor->componentType == CesiumGltf::Accessor::ComponentType::UNSIGNED_SHORT) {
        const float inv = 1.0f / 65535.0f;
        if (isVec4) {
            CesiumGltf::AccessorView<glm::u16vec4> view(model, *accessor);
            if (view.status() == CesiumGltf::AccessorViewStatus::Valid) {
                const size_t n = std::min(vertices.size(), static_cast<size_t>(view.size()));
                for (size_t i = 0; i < n; ++i) {
                    const glm::u16vec4 c = view[static_cast<int64_t>(i)];
                    vertices[i].abgr = packAbgr(c.x * inv, c.y * inv, c.z * inv, c.w * inv);
                }
            }
        } else {
            CesiumGltf::AccessorView<glm::u16vec3> view(model, *accessor);
            if (view.status() == CesiumGltf::AccessorViewStatus::Valid) {
                const size_t n = std::min(vertices.size(), static_cast<size_t>(view.size()));
                for (size_t i = 0; i < n; ++i) {
                    const glm::u16vec3 c = view[static_cast<int64_t>(i)];
                    vertices[i].abgr = packAbgr(c.x * inv, c.y * inv, c.z * inv, 1.0f);
                }
            }
        }
    }
}

void computeSmoothNormals(PreparedPrimitiveData& prim) {
    const size_t vCount = prim.vertices.size();
    std::vector<glm::vec3> accum(vCount, glm::vec3(0.0f));

    auto addTri = [&](uint32_t i0, uint32_t i1, uint32_t i2) {
        if (i0 >= vCount || i1 >= vCount || i2 >= vCount) {
            return;
        }
        const glm::vec3 p0(prim.vertices[i0].x, prim.vertices[i0].y, prim.vertices[i0].z);
        const glm::vec3 p1(prim.vertices[i1].x, prim.vertices[i1].y, prim.vertices[i1].z);
        const glm::vec3 p2(prim.vertices[i2].x, prim.vertices[i2].y, prim.vertices[i2].z);
        const glm::vec3 fn = glm::cross(p1 - p0, p2 - p0);
        accum[i0] += fn;
        accum[i1] += fn;
        accum[i2] += fn;
    };

    if (!prim.indices16.empty()) {
        for (size_t i = 0; i + 2 < prim.indices16.size(); i += 3) {
            addTri(prim.indices16[i], prim.indices16[i + 1], prim.indices16[i + 2]);
        }
    } else if (!prim.indices32.empty()) {
        for (size_t i = 0; i + 2 < prim.indices32.size(); i += 3) {
            addTri(prim.indices32[i], prim.indices32[i + 1], prim.indices32[i + 2]);
        }
    } else {
        for (size_t i = 0; i + 2 < vCount; i += 3) {
            addTri(
                static_cast<uint32_t>(i),
                static_cast<uint32_t>(i + 1),
                static_cast<uint32_t>(i + 2));
        }
    }

    for (size_t i = 0; i < vCount; ++i) {
        const float len = glm::length(accum[i]);
        const glm::vec3 n = (len > 1e-8f) ? (accum[i] / len) : glm::vec3(0.0f, 0.0f, 1.0f);
        prim.vertices[i].nx = n.x;
        prim.vertices[i].ny = n.y;
        prim.vertices[i].nz = n.z;
    }
}

} // namespace

bgfx::VertexLayout TileVertex::getLayout() {
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Normal, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Uint8, true)
        .end();
    return layout;
}

BgfxPrepareRendererResources::BgfxPrepareRendererResources()
    : _vertexLayout(TileVertex::getLayout()) {}

BgfxPrepareRendererResources::~BgfxPrepareRendererResources() {
    shutdownGpuResources();
}

void BgfxPrepareRendererResources::initGpuResources() {
    if (!bgfx::isValid(_fallbackWhiteTexture)) {
        static constexpr uint32_t kWhitePixel = 0xFFFFFFFFu;
        const bgfx::Memory* mem = bgfx::copy(&kWhitePixel, sizeof(kWhitePixel));
        _fallbackWhiteTexture = bgfx::createTexture2D(
            1,
            1,
            false,
            1,
            bgfx::TextureFormat::RGBA8,
            BGFX_TEXTURE_NONE,
            mem);
        bgfx::setName(_fallbackWhiteTexture, "fallback_white_1x1");
    }
}

void BgfxPrepareRendererResources::shutdownGpuResources() {
    if (bgfx::isValid(_fallbackWhiteTexture)) {
        bgfx::destroy(_fallbackWhiteTexture);
        _fallbackWhiteTexture = BGFX_INVALID_HANDLE;
    }
}

CesiumAsync::Future<Cesium3DTilesSelection::TileLoadResultAndRenderResources>
BgfxPrepareRendererResources::prepareInLoadThread(
    const CesiumAsync::AsyncSystem& asyncSystem,
    Cesium3DTilesSelection::TileLoadResult&& tileLoadResult,
    const glm::dmat4& transform,
    const std::any& /*rendererOptions*/) {

    auto* pModel = std::get_if<CesiumGltf::Model>(&tileLoadResult.contentKind);
    if (!pModel) {
        return asyncSystem.createResolvedFuture(
            Cesium3DTilesSelection::TileLoadResultAndRenderResources{
                std::move(tileLoadResult),
                nullptr});
    }

    const CesiumGltf::Model& model = *pModel;

    // Incorporate CESIUM_RTC and gltfUpAxis (glTF Y-up -> 3D Tiles ECEF Z-up) in double precision.
    glm::dmat4 rootTransform = transform;
    rootTransform = CesiumGltfContent::GltfUtilities::applyRtcCenter(model, rootTransform);
    rootTransform = CesiumGltfContent::GltfUtilities::applyGltfUpAxisTransform(model, rootTransform);

    auto pPrepared = std::make_unique<PreparedTileLoadData>();
    std::unordered_map<int32_t, int32_t> gltfTextureToPreparedIdx;

    auto getOrPrepareTexture = [&](int32_t gltfTextureIdx) -> int32_t {
        if (gltfTextureIdx < 0) {
            return -1;
        }
        auto it = gltfTextureToPreparedIdx.find(gltfTextureIdx);
        if (it != gltfTextureToPreparedIdx.end()) {
            return it->second;
        }

        const CesiumGltf::Texture* pTexture =
            CesiumGltf::Model::getSafe(&model.textures, gltfTextureIdx);
        if (!pTexture || pTexture->source < 0) {
            gltfTextureToPreparedIdx[gltfTextureIdx] = -1;
            return -1;
        }

        const CesiumGltf::Image* pImage =
            CesiumGltf::Model::getSafe(&model.images, pTexture->source);
        if (!pImage || !pImage->pAsset) {
            gltfTextureToPreparedIdx[gltfTextureIdx] = -1;
            return -1;
        }

        const CesiumImage::ImageAsset& asset = *pImage->pAsset;
        if (asset.width <= 0 || asset.height <= 0 ||
            asset.width > 65535 || asset.height > 65535) {
            gltfTextureToPreparedIdx[gltfTextureIdx] = -1;
            return -1;
        }

        PreparedTextureData texData;
        if (!convertImageToRgba8(asset, texData.rgbaPixels)) {
            gltfTextureToPreparedIdx[gltfTextureIdx] = -1;
            return -1;
        }

        texData.width = static_cast<uint16_t>(asset.width);
        texData.height = static_cast<uint16_t>(asset.height);
        const CesiumGltf::Sampler* pSampler =
            CesiumGltf::Model::getSafe(&model.samplers, pTexture->sampler);
        texData.samplerFlags = gltfSamplerToBgfxFlags(pSampler);

        const int32_t outIdx = static_cast<int32_t>(pPrepared->textures.size());
        pPrepared->textures.push_back(std::move(texData));
        gltfTextureToPreparedIdx[gltfTextureIdx] = outIdx;
        return outIdx;
    };

    model.forEachPrimitiveInScene(
        -1,
        [&](const CesiumGltf::Model& gltf,
            const CesiumGltf::Node& /*node*/,
            const CesiumGltf::Mesh& /*mesh*/,
            const CesiumGltf::MeshPrimitive& primitive,
            const glm::dmat4& nodeTransform) {
            // Phase 1 renders triangle meshes.
            if (primitive.mode != CesiumGltf::MeshPrimitive::Mode::TRIANGLES) {
                return;
            }

            auto posIt = primitive.attributes.find("POSITION");
            if (posIt == primitive.attributes.end()) {
                return;
            }

            CesiumGltf::AccessorView<glm::vec3> posView(gltf, posIt->second);
            if (posView.status() != CesiumGltf::AccessorViewStatus::Valid || posView.size() <= 0) {
                return;
            }

            const size_t vertexCount = static_cast<size_t>(posView.size());
            PreparedPrimitiveData primData;
            primData.vertices.resize(vertexCount);

            // Rebase vertex positions around their double-precision local centroid so that
            // 32-bit float vertex buffers stay near (0,0,0) even for tiles without CESIUM_RTC.
            glm::dvec3 centroid(0.0);
            for (size_t i = 0; i < vertexCount; ++i) {
                const glm::vec3 p = posView[static_cast<int64_t>(i)];
                centroid += glm::dvec3(p.x, p.y, p.z);
            }
            centroid /= static_cast<double>(vertexCount);

            for (size_t i = 0; i < vertexCount; ++i) {
                const glm::vec3 p = posView[static_cast<int64_t>(i)];
                TileVertex& v = primData.vertices[i];
                v.x = static_cast<float>(static_cast<double>(p.x) - centroid.x);
                v.y = static_cast<float>(static_cast<double>(p.y) - centroid.y);
                v.z = static_cast<float>(static_cast<double>(p.z) - centroid.z);
                v.nx = 0.0f;
                v.ny = 0.0f;
                v.nz = 1.0f;
                v.u = 0.0f;
                v.v = 0.0f;
                v.abgr = 0xFFFFFFFFu;
            }

            // Fold centroid translation into the double-precision modelToEcef transform.
            primData.modelToEcef =
                rootTransform * nodeTransform * glm::translate(glm::dmat4(1.0), centroid);

            // Extract NORMAL if present.
            bool hasNormals = false;
            auto normIt = primitive.attributes.find("NORMAL");
            if (normIt != primitive.attributes.end()) {
                CesiumGltf::AccessorView<glm::vec3> normView(gltf, normIt->second);
                if (normView.status() == CesiumGltf::AccessorViewStatus::Valid &&
                    static_cast<size_t>(normView.size()) == vertexCount) {
                    for (size_t i = 0; i < vertexCount; ++i) {
                        const glm::vec3 n = normView[static_cast<int64_t>(i)];
                        primData.vertices[i].nx = n.x;
                        primData.vertices[i].ny = n.y;
                        primData.vertices[i].nz = n.z;
                    }
                    hasNormals = true;
                }
            }

            // Extract TEXCOORD_0 if present.
            auto uvIt = primitive.attributes.find("TEXCOORD_0");
            if (uvIt != primitive.attributes.end()) {
                extractTexCoords(gltf, uvIt->second, primData.vertices);
            }

            // Extract COLOR_0 if present.
            auto colIt = primitive.attributes.find("COLOR_0");
            if (colIt != primitive.attributes.end()) {
                extractVertexColors(gltf, colIt->second, primData.vertices);
            }

            // Extract indices (16-bit if vertexCount fits in uint16_t, else 32-bit).
            if (primitive.indices >= 0) {
                const CesiumGltf::Accessor* idxAccessor =
                    CesiumGltf::Model::getSafe(&gltf.accessors, primitive.indices);
                if (idxAccessor) {
                    const bool use32Bit = vertexCount > 65535;
                    auto copyIndices = [&](auto&& idxView) {
                        if (idxView.status() != CesiumGltf::AccessorViewStatus::Valid) {
                            return;
                        }
                        const size_t n = static_cast<size_t>(idxView.size());
                        if (use32Bit) {
                            primData.indices32.resize(n);
                            for (size_t i = 0; i < n; ++i) {
                                primData.indices32[i] = static_cast<uint32_t>(
                                    idxView[static_cast<int64_t>(i)]);
                            }
                        } else {
                            primData.indices16.resize(n);
                            for (size_t i = 0; i < n; ++i) {
                                primData.indices16[i] = static_cast<uint16_t>(
                                    idxView[static_cast<int64_t>(i)]);
                            }
                        }
                    };

                    switch (idxAccessor->componentType) {
                        case CesiumGltf::Accessor::ComponentType::UNSIGNED_BYTE:
                            copyIndices(CesiumGltf::AccessorView<uint8_t>(gltf, *idxAccessor));
                            break;
                        case CesiumGltf::Accessor::ComponentType::UNSIGNED_SHORT:
                            copyIndices(CesiumGltf::AccessorView<uint16_t>(gltf, *idxAccessor));
                            break;
                        case CesiumGltf::Accessor::ComponentType::UNSIGNED_INT:
                            copyIndices(CesiumGltf::AccessorView<uint32_t>(gltf, *idxAccessor));
                            break;
                        default:
                            break;
                    }
                }
            }

            if (!hasNormals) {
                computeSmoothNormals(primData);
            }

            // Material: baseColorFactor, baseColorTexture, doubleSided.
            if (primitive.material >= 0) {
                const CesiumGltf::Material* pMat =
                    CesiumGltf::Model::getSafe(&gltf.materials, primitive.material);
                if (pMat) {
                    primData.doubleSided = pMat->doubleSided;
                    if (pMat->pbrMetallicRoughness) {
                        const auto& pbr = *pMat->pbrMetallicRoughness;
                        if (pbr.baseColorFactor.size() >= 4) {
                            primData.baseColorFactor = glm::vec4(
                                static_cast<float>(pbr.baseColorFactor[0]),
                                static_cast<float>(pbr.baseColorFactor[1]),
                                static_cast<float>(pbr.baseColorFactor[2]),
                                static_cast<float>(pbr.baseColorFactor[3]));
                        }
                        if (pbr.baseColorTexture) {
                            primData.textureIndex =
                                getOrPrepareTexture(pbr.baseColorTexture->index);
                        }
                    }
                }
            }

            pPrepared->primitives.push_back(std::move(primData));
        });

    void* pResult = pPrepared->primitives.empty() ? nullptr : pPrepared.release();

    return asyncSystem.createResolvedFuture(
        Cesium3DTilesSelection::TileLoadResultAndRenderResources{
            std::move(tileLoadResult),
            pResult});
}

void* BgfxPrepareRendererResources::prepareInMainThread(
    Cesium3DTilesSelection::Tile& /*tile*/,
    void* pLoadThreadResult) {

    if (!pLoadThreadResult) {
        return nullptr;
    }

    std::unique_ptr<PreparedTileLoadData> pLoadData(
        static_cast<PreparedTileLoadData*>(pLoadThreadResult));

    auto pGpuResources = std::make_unique<BgfxTileRenderResources>();
    pGpuResources->textures.reserve(pLoadData->textures.size());
    pGpuResources->primitives.reserve(pLoadData->primitives.size());

    // Upload textures to bgfx.
    for (const PreparedTextureData& texData : pLoadData->textures) {
        if (texData.width == 0 || texData.height == 0 || texData.rgbaPixels.empty()) {
            pGpuResources->textures.push_back(BGFX_INVALID_HANDLE);
            continue;
        }

        const bgfx::Memory* mem = bgfx::copy(
            texData.rgbaPixels.data(),
            static_cast<uint32_t>(texData.rgbaPixels.size()));

        bgfx::TextureHandle texHandle = bgfx::createTexture2D(
            texData.width,
            texData.height,
            false,
            1,
            bgfx::TextureFormat::RGBA8,
            texData.samplerFlags,
            mem);

        pGpuResources->textures.push_back(texHandle);
    }

    // Upload vertex and index buffers to bgfx.
    for (const PreparedPrimitiveData& primData : pLoadData->primitives) {
        if (primData.vertices.empty()) {
            continue;
        }

        BgfxPrimitiveRenderResource gpuPrim;
        gpuPrim.modelToEcef = primData.modelToEcef;
        gpuPrim.baseColorFactor = primData.baseColorFactor;
        gpuPrim.textureIndex = primData.textureIndex;
        gpuPrim.doubleSided = primData.doubleSided;

        const bgfx::Memory* vbMem = bgfx::copy(
            primData.vertices.data(),
            static_cast<uint32_t>(primData.vertices.size() * sizeof(TileVertex)));
        gpuPrim.vbh = bgfx::createVertexBuffer(vbMem, _vertexLayout);

        if (!primData.indices16.empty()) {
            const bgfx::Memory* ibMem = bgfx::copy(
                primData.indices16.data(),
                static_cast<uint32_t>(primData.indices16.size() * sizeof(uint16_t)));
            gpuPrim.ibh = bgfx::createIndexBuffer(ibMem, BGFX_BUFFER_NONE);
        } else if (!primData.indices32.empty()) {
            const bgfx::Memory* ibMem = bgfx::copy(
                primData.indices32.data(),
                static_cast<uint32_t>(primData.indices32.size() * sizeof(uint32_t)));
            gpuPrim.ibh = bgfx::createIndexBuffer(ibMem, BGFX_BUFFER_INDEX32);
        }

        if (bgfx::isValid(gpuPrim.vbh)) {
            pGpuResources->primitives.push_back(gpuPrim);
        } else if (bgfx::isValid(gpuPrim.ibh)) {
            bgfx::destroy(gpuPrim.ibh);
        }
    }

    return pGpuResources.release();
}

void BgfxPrepareRendererResources::free(
    Cesium3DTilesSelection::Tile& /*tile*/,
    void* pLoadThreadResult,
    void* pMainThreadResult) noexcept {

    if (pLoadThreadResult) {
        delete static_cast<PreparedTileLoadData*>(pLoadThreadResult);
    }

    if (pMainThreadResult) {
        auto* pGpuResources = static_cast<BgfxTileRenderResources*>(pMainThreadResult);
        for (const BgfxPrimitiveRenderResource& prim : pGpuResources->primitives) {
            if (bgfx::isValid(prim.vbh)) {
                bgfx::destroy(prim.vbh);
            }
            if (bgfx::isValid(prim.ibh)) {
                bgfx::destroy(prim.ibh);
            }
        }
        for (bgfx::TextureHandle tex : pGpuResources->textures) {
            if (bgfx::isValid(tex)) {
                bgfx::destroy(tex);
            }
        }
        delete pGpuResources;
    }
}

void BgfxPrepareRendererResources::attachRasterInMainThread(
    const Cesium3DTilesSelection::Tile& /*tile*/,
    int32_t /*overlayTextureCoordinateID*/,
    const CesiumRasterOverlays::RasterOverlayTile& /*rasterTile*/,
    void* /*pMainThreadRendererResources*/,
    const glm::dvec2& /*translation*/,
    const glm::dvec2& /*scale*/) {
    // Raster overlays are planned for Phase 2.
}

void BgfxPrepareRendererResources::detachRasterInMainThread(
    const Cesium3DTilesSelection::Tile& /*tile*/,
    int32_t /*overlayTextureCoordinateID*/,
    const CesiumRasterOverlays::RasterOverlayTile& /*rasterTile*/,
    void* /*pMainThreadRendererResources*/) noexcept {
    // Raster overlays are planned for Phase 2.
}

void* BgfxPrepareRendererResources::prepareRasterInLoadThread(
    CesiumImage::ImageAsset& /*image*/,
    const std::any& /*rendererOptions*/) {
    return nullptr;
}

void* BgfxPrepareRendererResources::prepareRasterInMainThread(
    CesiumRasterOverlays::RasterOverlayTile& /*rasterTile*/,
    void* /*pLoadThreadResult*/) {
    return nullptr;
}

void BgfxPrepareRendererResources::freeRaster(
    const CesiumRasterOverlays::RasterOverlayTile& /*rasterTile*/,
    void* /*pLoadThreadResult*/,
    void* /*pMainThreadResult*/) noexcept {}

} // namespace cesium_bgfx
