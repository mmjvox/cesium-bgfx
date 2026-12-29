#include <cesium_bgfx/BgfxPrepareRendererResources.h>

#include <Cesium3DTilesSelection/Tile.h>
#include <CesiumAsync/AsyncSystem.h>
#include <CesiumGltf/AccessorView.h>
#include <CesiumGltf/ExtensionExtMeshFeatures.h>
#include <CesiumGltf/FeatureIdTexture.h>
#include <CesiumGltf/ExtensionKhrMaterialsUnlit.h>
#include <CesiumGltf/Model.h>
#include <CesiumGltfContent/GltfUtilities.h>
#include <CesiumImage/ImageAsset.h>
#include <CesiumImage/ImageDecoder.h>
#include <CesiumRasterOverlays/RasterOverlay.h>
#include <CesiumRasterOverlays/RasterOverlayTile.h>
#include <CesiumGltf/ExtensionModelExtStructuralMetadata.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace cesium_bgfx {

namespace {

struct PreparedTextureData {
    uint16_t width = 0;
    uint16_t height = 0;
    bgfx::TextureFormat::Enum format = bgfx::TextureFormat::RGBA8;
    uint64_t samplerFlags = 0;
    bool hasMips = false;
    std::vector<uint8_t> data; // all mip levels, largest first, tightly packed
};

struct PreparedPrimitiveData {
    std::vector<TileVertex> vertices;
    std::vector<uint16_t> indices16;
    std::vector<uint32_t> indices32;
    glm::dmat4 modelToEcef{1.0};

    glm::vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    float metallicFactor = 1.0f;
    float roughnessFactor = 1.0f;
    float normalScale = 1.0f;
    glm::vec3 emissiveFactor{0.0f, 0.0f, 0.0f};

    int32_t baseColorTexIndex = -1;
    int32_t metallicRoughnessTexIndex = -1;
    int32_t normalTexIndex = -1;
    int32_t occlusionTexIndex = -1;
    int32_t emissiveTexIndex = -1;
    uint8_t baseColorUvSet = 0;
    uint8_t metallicRoughnessUvSet = 0;
    uint8_t normalUvSet = 0;
    uint8_t occlusionUvSet = 0;
    uint8_t emissiveUvSet = 0;
    float occlusionStrength = 1.0f;
    bool hasTangents = false;
    PrimitiveTopology topology = PrimitiveTopology::TriangleList;
    bool doubleSided = false;
    float alphaCutoff = -1.0f;
    bool alphaBlend = false;
    bool unlit = false;
    // Terrain water mask (quantized-mesh extension): 0 unknown, 1 all water, 2 all land, 3 mask texture.
    uint8_t waterMode = 0;
    int32_t waterMaskTexIndex = -1;
    int64_t featureCount = 0;
    float pointSpacing = 0.05f;
    bool hasNormals = false;

    PickingPrimitiveData picking;

    std::vector<TileMapVertex> mapVertices;
    glm::dvec2 mapOrigin{0.0};
};

struct PreparedTileLoadData {
    std::vector<PreparedTextureData> textures;
    std::vector<PreparedPrimitiveData> primitives;
};

// Places a primitive's vertices on the map: every vertex goes through the
// ellipsoid and the projection in double precision, relative to the projected
// position of the primitive's origin.
void buildMapStream(const MapProjection& projection, PreparedPrimitiveData& prim) {
    const CesiumGeospatial::Ellipsoid& ellipsoid = projection.ellipsoid();
    const glm::dvec3 originEcef(prim.modelToEcef[3]);
    const glm::dvec3 origin = projection.projectEcef(originEcef);
    prim.mapOrigin = glm::dvec2(origin.x, origin.y);

    const double worldWidth = projection.worldWidth();
    prim.mapVertices.resize(prim.vertices.size());
    const auto packUnit = [](double v) {
        return static_cast<uint8_t>(std::lround(std::clamp(v * 0.5 + 0.5, 0.0, 1.0) * 255.0));
    };
    for (size_t i = 0; i < prim.vertices.size(); ++i) {
        const TileVertex& v = prim.vertices[i];
        const glm::dvec3 ecef(prim.modelToEcef * glm::dvec4(v.x, v.y, v.z, 1.0));
        TileMapVertex& out = prim.mapVertices[i];
        const auto carto = ellipsoid.cartesianToCartographic(ecef);
        if (!carto) {
            out = TileMapVertex{0.0f, 0.0f, 0.0f, {128, 128, 255, 255}};
            continue;
        }
        const glm::dvec3 map = projection.project(*carto);
        double dx = map.x - origin.x;
        // A primitive on the antimeridian: take the short way round.
        dx -= worldWidth * std::round(dx / worldWidth);
        const double cosLat = std::cos(carto->latitude);
        out.x = static_cast<float>(dx);
        out.y = static_cast<float>(map.y - origin.y);
        out.height = static_cast<float>(carto->height);
        out.up[0] = packUnit(cosLat * std::cos(carto->longitude));
        out.up[1] = packUnit(cosLat * std::sin(carto->longitude));
        out.up[2] = packUnit(std::sin(carto->latitude));
        out.up[3] = 255;
    }
}

inline uint32_t packAbgr(float r, float g, float b, float a) {
    const auto toByte = [](float v) -> uint32_t {
        const float clamped = std::clamp(v, 0.0f, 1.0f);
        return static_cast<uint32_t>(std::lround(clamped * 255.0f)) & 0xFFu;
    };
    return (toByte(a) << 24u) | (toByte(b) << 16u) | (toByte(g) << 8u) | toByte(r);
}

// Trilinear + anisotropic filtering keeps oblique ground textures sharp at
// grazing angles. Point filtering requested by the glTF sampler is kept.
constexpr uint64_t kAnisotropicFlags =
    BGFX_SAMPLER_MIN_ANISOTROPIC | BGFX_SAMPLER_MAG_ANISOTROPIC;

uint64_t gltfSamplerToBgfxFlags(const CesiumGltf::Sampler* sampler) {
    if (!sampler) {
        return kAnisotropicFlags;
    }

    uint64_t flags = 0;
    switch (sampler->wrapS) {
        case CesiumGltf::Sampler::WrapS::CLAMP_TO_EDGE:
            flags |= BGFX_SAMPLER_U_CLAMP;
            break;
        case CesiumGltf::Sampler::WrapS::MIRRORED_REPEAT:
            flags |= BGFX_SAMPLER_U_MIRROR;
            break;
        default:
            break;
    }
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
    if ((flags & (BGFX_SAMPLER_MIN_POINT | BGFX_SAMPLER_MAG_POINT)) == 0) {
        flags |= kAnisotropicFlags;
    }

    return flags;
}

bgfx::TextureFormat::Enum mapCompressedFormat(CesiumImage::GpuCompressedPixelFormat fmt) {
    switch (fmt) {
        case CesiumImage::GpuCompressedPixelFormat::BC1_RGB:
            return bgfx::TextureFormat::BC1;
        case CesiumImage::GpuCompressedPixelFormat::BC3_RGBA:
            return bgfx::TextureFormat::BC3;
        case CesiumImage::GpuCompressedPixelFormat::BC4_R:
            return bgfx::TextureFormat::BC4;
        case CesiumImage::GpuCompressedPixelFormat::BC5_RG:
            return bgfx::TextureFormat::BC5;
        case CesiumImage::GpuCompressedPixelFormat::BC7_RGBA:
            return bgfx::TextureFormat::BC7;
        case CesiumImage::GpuCompressedPixelFormat::ETC1_RGB:
            return bgfx::TextureFormat::ETC1;
        case CesiumImage::GpuCompressedPixelFormat::ETC2_RGBA:
            return bgfx::TextureFormat::ETC2A;
        case CesiumImage::GpuCompressedPixelFormat::ASTC_4x4_RGBA:
            return bgfx::TextureFormat::ASTC4x4;
        default:
            return bgfx::TextureFormat::Count;
    }
}

// Appends `pixelCount` pixels of an 8-bit image with 1-4 channels as RGBA8.
void appendAsRgba8(
    const uint8_t* src,
    size_t pixelCount,
    int32_t channels,
    std::vector<uint8_t>& out) {
    const size_t start = out.size();
    out.resize(start + pixelCount * 4);
    uint8_t* dst = out.data() + start;

    if (channels == 4) {
        std::memcpy(dst, src, pixelCount * 4);
        return;
    }
    for (size_t i = 0; i < pixelCount; ++i, dst += 4, src += channels) {
        dst[0] = src[0];
        dst[1] = channels == 3 ? src[1] : src[0];
        dst[2] = channels == 3 ? src[2] : src[0];
        dst[3] = channels == 2 ? src[1] : 255;
    }
}

// Copies the image (with its full mip chain when one is available or can be
// generated) into a tightly packed buffer that bgfx can upload directly.
bool prepareImageAsset(
    const CesiumImage::ImageAsset& image,
    PreparedTextureData& outTex) {
    if (image.width <= 0 || image.height <= 0 ||
        image.width > 65535 || image.height > 65535 ||
        image.pixelData.empty()) {
        return false;
    }

    outTex.width = static_cast<uint16_t>(image.width);
    outTex.height = static_cast<uint16_t>(image.height);

    const bool compressed =
        image.compressedPixelFormat != CesiumImage::GpuCompressedPixelFormat::NONE;
    if (compressed) {
        // GPU-compressed (e.g. KTX2 / Basis Universal transcoded by cesium-native).
        outTex.format = mapCompressedFormat(image.compressedPixelFormat);
        if (outTex.format == bgfx::TextureFormat::Count) {
            return false;
        }
    } else {
        if (image.bytesPerChannel != 1 || image.channels < 1 || image.channels > 4) {
            return false;
        }
        outTex.format = bgfx::TextureFormat::RGBA8;
    }

    // Generate mips on a private copy: the source asset may be shared between
    // tiles that are being prepared on other worker threads.
    CesiumImage::ImageAsset generated;
    const CesiumImage::ImageAsset* pSource = &image;
    if (!compressed && image.mipPositions.empty()) {
        generated = image;
        if (!CesiumImage::ImageDecoder::generateMipMaps(generated)) {
            pSource = &generated;
        }
    }

    size_t fullChainLength = 1;
    for (int32_t dim = std::max(image.width, image.height); dim > 1; dim >>= 1) {
        ++fullChainLength;
    }
    // bgfx needs either the complete chain or just the base level.
    outTex.hasMips = pSource->mipPositions.size() == fullChainLength;
    const size_t levelCount = outTex.hasMips ? fullChainLength : 1;

    for (size_t level = 0; level < levelCount; ++level) {
        size_t byteOffset = 0;
        size_t byteSize = pSource->pixelData.size();
        if (!pSource->mipPositions.empty()) {
            byteOffset = pSource->mipPositions[level].byteOffset;
            byteSize = pSource->mipPositions[level].byteSize;
        }
        if (byteSize == 0 || byteOffset + byteSize > pSource->pixelData.size()) {
            return false;
        }
        const auto* src =
            reinterpret_cast<const uint8_t*>(pSource->pixelData.data()) + byteOffset;

        if (compressed) {
            outTex.data.insert(outTex.data.end(), src, src + byteSize);
        } else {
            const size_t pixelCount =
                static_cast<size_t>(std::max(1, image.width >> level)) *
                static_cast<size_t>(std::max(1, image.height >> level));
            if (byteSize < pixelCount * static_cast<size_t>(image.channels)) {
                return false;
            }
            appendAsRgba8(src, pixelCount, image.channels, outTex.data);
        }
    }

    return true;
}

template <typename SetUvFn>
void extractUvAttribute(
    const CesiumGltf::Model& model,
    int32_t accessorIdx,
    size_t vertexCount,
    SetUvFn&& setUv) {
    const CesiumGltf::Accessor* accessor =
        CesiumGltf::Model::getSafe(&model.accessors, accessorIdx);
    if (!accessor || accessor->type != CesiumGltf::Accessor::Type::VEC2) {
        return;
    }

    if (accessor->componentType == CesiumGltf::Accessor::ComponentType::FLOAT) {
        CesiumGltf::AccessorView<glm::vec2> view(model, *accessor);
        if (view.status() == CesiumGltf::AccessorViewStatus::Valid) {
            const size_t n = std::min(vertexCount, static_cast<size_t>(view.size()));
            for (size_t i = 0; i < n; ++i) {
                const glm::vec2 uv = view[static_cast<int64_t>(i)];
                setUv(i, uv.x, uv.y);
            }
        }
    } else if (accessor->componentType == CesiumGltf::Accessor::ComponentType::UNSIGNED_SHORT) {
        CesiumGltf::AccessorView<glm::u16vec2> view(model, *accessor);
        if (view.status() == CesiumGltf::AccessorViewStatus::Valid) {
            const float scale = accessor->normalized ? (1.0f / 65535.0f) : 1.0f;
            const size_t n = std::min(vertexCount, static_cast<size_t>(view.size()));
            for (size_t i = 0; i < n; ++i) {
                const glm::u16vec2 uv = view[static_cast<int64_t>(i)];
                setUv(i, static_cast<float>(uv.x) * scale, static_cast<float>(uv.y) * scale);
            }
        }
    } else if (accessor->componentType == CesiumGltf::Accessor::ComponentType::UNSIGNED_BYTE) {
        CesiumGltf::AccessorView<glm::u8vec2> view(model, *accessor);
        if (view.status() == CesiumGltf::AccessorViewStatus::Valid) {
            const float scale = accessor->normalized ? (1.0f / 255.0f) : 1.0f;
            const size_t n = std::min(vertexCount, static_cast<size_t>(view.size()));
            for (size_t i = 0; i < n; ++i) {
                const glm::u8vec2 uv = view[static_cast<int64_t>(i)];
                setUv(i, static_cast<float>(uv.x) * scale, static_cast<float>(uv.y) * scale);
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

// Copies the channels a feature ID texture reads out of its decoded image, along
// with the per-vertex coordinates it is sampled at.
void extractFeatureIdTexture(
    const CesiumGltf::Model& model,
    const CesiumGltf::MeshPrimitive& primitive,
    const CesiumGltf::FeatureId& fid,
    size_t vertexCount,
    FeatureIdTextureData& out) {
    const CesiumGltf::FeatureIdTexture& info = *fid.texture;
    const CesiumGltf::Texture* pTexture = CesiumGltf::Model::getSafe(&model.textures, info.index);
    if (!pTexture) {
        return;
    }
    const CesiumGltf::Image* pImage = CesiumGltf::Model::getSafe(&model.images, pTexture->source);
    if (!pImage || !pImage->pAsset) {
        return;
    }
    const CesiumImage::ImageAsset& image = *pImage->pAsset;
    if (image.width <= 0 || image.height <= 0 || image.bytesPerChannel != 1 || image.channels < 1 ||
        image.channels > 4 ||
        image.compressedPixelFormat != CesiumImage::GpuCompressedPixelFormat::NONE ||
        image.pixelData.size() < static_cast<size_t>(image.width) * static_cast<size_t>(image.height) *
                                     static_cast<size_t>(image.channels)) {
        return;
    }
    if (info.channels.empty() || info.channels.size() > 4) {
        return;
    }
    for (int64_t c : info.channels) {
        if (c < 0 || c >= image.channels) {
            return;
        }
    }

    auto uvIt = primitive.attributes.find("TEXCOORD_" + std::to_string(info.texCoord));
    if (uvIt == primitive.attributes.end()) {
        return;
    }

    FeatureIdTextureData data;
    data.uvs.assign(vertexCount, glm::vec2(0.0f));
    extractUvAttribute(model, uvIt->second, vertexCount, [&](size_t i, float u, float v) {
        data.uvs[i] = glm::vec2(u, v);
    });

    data.width = image.width;
    data.height = image.height;
    data.channelCount = static_cast<uint8_t>(info.channels.size());
    data.nullFeatureId = fid.nullFeatureId.value_or(-1);
    const size_t texelCount = static_cast<size_t>(image.width) * static_cast<size_t>(image.height);
    data.texels.resize(texelCount * data.channelCount);
    const auto* src = reinterpret_cast<const uint8_t*>(image.pixelData.data());
    for (size_t t = 0; t < texelCount; ++t) {
        for (size_t c = 0; c < info.channels.size(); ++c) {
            data.texels[t * data.channelCount + c] =
                src[t * static_cast<size_t>(image.channels) + static_cast<size_t>(info.channels[c])];
        }
    }

    const CesiumGltf::Sampler* pSampler = CesiumGltf::Model::getSafe(&model.samplers, pTexture->sampler);
    auto wrapOf = [](int32_t mode) {
        switch (mode) {
            case CesiumGltf::Sampler::WrapS::CLAMP_TO_EDGE:
                return FeatureIdTextureData::Wrap::ClampToEdge;
            case CesiumGltf::Sampler::WrapS::MIRRORED_REPEAT:
                return FeatureIdTextureData::Wrap::MirroredRepeat;
            default:
                return FeatureIdTextureData::Wrap::Repeat;
        }
    };
    if (pSampler) {
        data.wrapS = wrapOf(pSampler->wrapS);
        data.wrapT = wrapOf(pSampler->wrapT);
    }
    out = std::move(data);
}

void extractFeatureIds(
    const CesiumGltf::Model& model,
    const CesiumGltf::MeshPrimitive& primitive,
    size_t vertexCount,
    PickingPrimitiveData& outPicking) {
    const auto* pMeshFeatures =
        primitive.getExtension<CesiumGltf::ExtensionExtMeshFeatures>();
    if (!pMeshFeatures || pMeshFeatures->featureIds.empty()) {
        return;
    }

    const CesiumGltf::FeatureId& fid = pMeshFeatures->featureIds[0];
    outPicking.propertyTableIndex = fid.propertyTable;

    if (!fid.attribute && fid.texture) {
        extractFeatureIdTexture(model, primitive, fid, vertexCount, outPicking.featureIdTexture);
        return;
    }
    if (!fid.attribute) {
        return;
    }

    const std::string attrName = "_FEATURE_ID_" + std::to_string(*fid.attribute);
    auto it = primitive.attributes.find(attrName);
    if (it == primitive.attributes.end()) {
        return;
    }

    const CesiumGltf::Accessor* accessor =
        CesiumGltf::Model::getSafe(&model.accessors, it->second);
    if (!accessor || accessor->type != CesiumGltf::Accessor::Type::SCALAR) {
        return;
    }

    outPicking.featureIds.resize(vertexCount, -1);
    auto copyIds = [&](auto&& view) {
        if (view.status() != CesiumGltf::AccessorViewStatus::Valid) {
            outPicking.featureIds.clear();
            return;
        }
        const size_t n = std::min(vertexCount, static_cast<size_t>(view.size()));
        for (size_t i = 0; i < n; ++i) {
            outPicking.featureIds[i] = static_cast<int64_t>(view[static_cast<int64_t>(i)]);
        }
    };

    switch (accessor->componentType) {
        case CesiumGltf::Accessor::ComponentType::UNSIGNED_BYTE:
            copyIds(CesiumGltf::AccessorView<uint8_t>(model, *accessor));
            break;
        case CesiumGltf::Accessor::ComponentType::UNSIGNED_SHORT:
            copyIds(CesiumGltf::AccessorView<uint16_t>(model, *accessor));
            break;
        case CesiumGltf::Accessor::ComponentType::UNSIGNED_INT:
            copyIds(CesiumGltf::AccessorView<uint32_t>(model, *accessor));
            break;
        case CesiumGltf::Accessor::ComponentType::FLOAT:
            copyIds(CesiumGltf::AccessorView<float>(model, *accessor));
            break;
        default:
            outPicking.featureIds.clear();
            break;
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

// Hands the pixel buffer to bgfx without copying it; bgfx frees it after the
// upload. texData.data is left empty.
bgfx::TextureHandle createTexture2DHelper(PreparedTextureData& texData) {
    if (texData.width == 0 || texData.height == 0 || texData.data.empty()) {
        return BGFX_INVALID_HANDLE;
    }
    auto* pPixels = new std::vector<uint8_t>(std::move(texData.data));
    const bgfx::Memory* mem = bgfx::makeRef(
        pPixels->data(),
        static_cast<uint32_t>(pPixels->size()),
        [](void* /*ptr*/, void* userData) {
            delete static_cast<std::vector<uint8_t>*>(userData);
        },
        pPixels);
    return bgfx::createTexture2D(
        texData.width,
        texData.height,
        texData.hasMips,
        1,
        texData.format,
        texData.samplerFlags,
        mem);
}

} // namespace

int64_t FeatureIdTextureData::sample(glm::vec2 uv) const noexcept {
    if (!valid()) {
        return -1;
    }
    const auto wrap = [](float c, Wrap mode) -> float {
        switch (mode) {
            case Wrap::ClampToEdge:
                return std::clamp(c, 0.0f, 1.0f);
            case Wrap::MirroredRepeat: {
                const float m = c - 2.0f * std::floor(c * 0.5f); // [0, 2)
                return m <= 1.0f ? m : 2.0f - m;
            }
            default:
                return c - std::floor(c);
        }
    };
    const float u = wrap(uv.x, wrapS);
    const float v = wrap(uv.y, wrapT);
    const int32_t x = std::clamp(static_cast<int32_t>(std::floor(u * static_cast<float>(width))), 0, width - 1);
    const int32_t y = std::clamp(static_cast<int32_t>(std::floor(v * static_cast<float>(height))), 0, height - 1);
    const uint8_t* texel = texels.data() + (static_cast<size_t>(y) * static_cast<size_t>(width) +
                                            static_cast<size_t>(x)) * channelCount;
    int64_t id = 0;
    for (uint8_t c = 0; c < channelCount; ++c) {
        id |= static_cast<int64_t>(texel[c]) << (8 * c);
    }
    return id == nullFeatureId ? -1 : id;
}

namespace {

// The imagery layer an overlay tile belongs to: overlays are named "cbgfx-layer-<n>"
// (several layers can share one texture coordinate set, so the coordinate ID is not enough).
int32_t overlayLayerIndex(const CesiumRasterOverlays::RasterOverlayTile& rasterTile, int32_t fallback) {
    const std::string& name = rasterTile.getOverlay().getName();
    static const std::string kPrefix = "cbgfx-layer-";
    if (name.rfind(kPrefix, 0) == 0) {
        const int n = std::atoi(name.c_str() + kPrefix.size());
        return n >= 0 && static_cast<size_t>(n) < BgfxTileRenderResources::kMaxRasterOverlays ? n : -1;
    }
    return fallback >= 0 && static_cast<size_t>(fallback) < BgfxTileRenderResources::kMaxRasterOverlays ? fallback : -1;
}

} // namespace

bgfx::VertexLayout TileVertex::getLayout() {
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position,  3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Normal,    3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Tangent,   4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord1, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord2, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0,    4, bgfx::AttribType::Uint8, true)
        .add(bgfx::Attrib::TexCoord3, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord4, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord7, 1, bgfx::AttribType::Float)
        .end();
    return layout;
}

bgfx::VertexLayout TileMapVertex::getLayout() {
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::TexCoord5, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord6, 4, bgfx::AttribType::Uint8, true)
        .end();
    return layout;
}

BgfxPrepareRendererResources::BgfxPrepareRendererResources()
    : _vertexLayout(TileVertex::getLayout()), _mapVertexLayout(TileMapVertex::getLayout()) {}

void BgfxPrepareRendererResources::setMapProjection(const MapProjection& projection) {
    std::lock_guard<std::mutex> lock(_projectionMutex);
    _projection = projection;
}

MapProjection BgfxPrepareRendererResources::mapProjection() const {
    std::lock_guard<std::mutex> lock(_projectionMutex);
    return _projection;
}

BgfxPrepareRendererResources::~BgfxPrepareRendererResources() {
    shutdownGpuResources();
}

void BgfxPrepareRendererResources::initGpuResources() {
    if (!bgfx::isValid(_fallbackWhiteTexture)) {
        static constexpr uint32_t kWhitePixel = 0xFFFFFFFFu;
        _fallbackWhiteTexture = bgfx::createTexture2D(
            1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_NONE,
            bgfx::copy(&kWhitePixel, sizeof(kWhitePixel)));
        bgfx::setName(_fallbackWhiteTexture, "fallback_white_1x1");
    }
    if (!bgfx::isValid(_fallbackNormalTexture)) {
        static constexpr uint32_t kFlatNormal = 0xFFFF8080u; // ABGR: A=255, B=255(1.0), G=128(0.5), R=128(0.5)
        _fallbackNormalTexture = bgfx::createTexture2D(
            1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_NONE,
            bgfx::copy(&kFlatNormal, sizeof(kFlatNormal)));
        bgfx::setName(_fallbackNormalTexture, "fallback_normal_1x1");
    }
}

void BgfxPrepareRendererResources::shutdownGpuResources() {
    auto destroyIfValid = [](bgfx::TextureHandle& h) {
        if (bgfx::isValid(h)) {
            bgfx::destroy(h);
            h = BGFX_INVALID_HANDLE;
        }
    };
    destroyIfValid(_fallbackWhiteTexture);
    destroyIfValid(_fallbackNormalTexture);
}

CesiumImage::Ktx2TranscodeTargets BgfxPrepareRendererResources::queryKtx2TranscodeTargets() {
    const bgfx::Caps* caps = bgfx::getCaps();
    CesiumImage::SupportedGpuCompressedPixelFormats supported{};
    if (caps) {
        supported.BC1_RGB       = (caps->formats[bgfx::TextureFormat::BC1]     & BGFX_CAPS_FORMAT_TEXTURE_2D) != 0;
        supported.BC3_RGBA      = (caps->formats[bgfx::TextureFormat::BC3]     & BGFX_CAPS_FORMAT_TEXTURE_2D) != 0;
        supported.BC4_R         = (caps->formats[bgfx::TextureFormat::BC4]     & BGFX_CAPS_FORMAT_TEXTURE_2D) != 0;
        supported.BC5_RG        = (caps->formats[bgfx::TextureFormat::BC5]     & BGFX_CAPS_FORMAT_TEXTURE_2D) != 0;
        supported.BC7_RGBA      = (caps->formats[bgfx::TextureFormat::BC7]     & BGFX_CAPS_FORMAT_TEXTURE_2D) != 0;
        supported.ETC1_RGB      = (caps->formats[bgfx::TextureFormat::ETC1]    & BGFX_CAPS_FORMAT_TEXTURE_2D) != 0;
        supported.ETC2_RGBA     = (caps->formats[bgfx::TextureFormat::ETC2A]   & BGFX_CAPS_FORMAT_TEXTURE_2D) != 0;
        supported.ASTC_4x4_RGBA = (caps->formats[bgfx::TextureFormat::ASTC4x4] & BGFX_CAPS_FORMAT_TEXTURE_2D) != 0;
    }
    return CesiumImage::Ktx2TranscodeTargets(supported, false);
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

    const MapProjection projection = mapProjection();

    glm::dmat4 rootTransform = transform;
    rootTransform = CesiumGltfContent::GltfUtilities::applyRtcCenter(model, rootTransform);
    rootTransform = CesiumGltfContent::GltfUtilities::applyGltfUpAxisTransform(model, rootTransform);

    auto pPrepared = std::make_unique<PreparedTileLoadData>();
    std::unordered_map<int32_t, int32_t> gltfTextureToPreparedIdx;
    // glTF image index -> bytes of the GPU texture prepared from it.
    std::unordered_map<int32_t, int64_t> preparedImageBytes;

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

        PreparedTextureData texData;
        if (!prepareImageAsset(*pImage->pAsset, texData)) {
            gltfTextureToPreparedIdx[gltfTextureIdx] = -1;
            return -1;
        }

        const CesiumGltf::Sampler* pSampler =
            CesiumGltf::Model::getSafe(&model.samplers, pTexture->sampler);
        texData.samplerFlags = gltfSamplerToBgfxFlags(pSampler);

        preparedImageBytes[pTexture->source] += static_cast<int64_t>(texData.data.size());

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
            PrimitiveTopology topology = PrimitiveTopology::TriangleList;
            switch (primitive.mode) {
                case CesiumGltf::MeshPrimitive::Mode::TRIANGLES:
                case CesiumGltf::MeshPrimitive::Mode::TRIANGLE_STRIP:
                case CesiumGltf::MeshPrimitive::Mode::TRIANGLE_FAN:
                    break;
                case CesiumGltf::MeshPrimitive::Mode::LINES:
                    topology = PrimitiveTopology::LineList;
                    break;
                case CesiumGltf::MeshPrimitive::Mode::LINE_STRIP:
                case CesiumGltf::MeshPrimitive::Mode::LINE_LOOP:
                    topology = PrimitiveTopology::LineStrip;
                    break;
                case CesiumGltf::MeshPrimitive::Mode::POINTS:
                    topology = PrimitiveTopology::PointList;
                    break;
                default:
                    return;
            }
            const bool isTriangles = topology == PrimitiveTopology::TriangleList;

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
            primData.picking.positions.resize(vertexCount);

            // Rebase vertex positions around their double-precision local centroid.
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
                v.tx = 1.0f;
                v.ty = 0.0f;
                v.tz = 0.0f;
                v.tw = 1.0f;
                v.u = 0.0f;
                v.v = 0.0f;
                v.ou0 = 0.0f;
                v.ov0 = 0.0f;
                v.ou1 = 0.0f;
                v.ov1 = 0.0f;
                v.abgr = 0xFFFFFFFFu;
                v.u1 = 0.0f;
                v.v1 = 0.0f;
                v.ou2 = v.ov2 = v.ou3 = v.ov3 = 0.0f;
                v.featureCell = 0.0f;
                primData.picking.positions[i] = glm::vec3(v.x, v.y, v.z);
            }

            primData.modelToEcef =
                rootTransform * nodeTransform * glm::translate(glm::dmat4(1.0), centroid);

            // NORMAL
            bool hasNormals = false;
            if (auto normIt = primitive.attributes.find("NORMAL");
                normIt != primitive.attributes.end()) {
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

            // TANGENT
            bool hasTangents = false;
            if (auto tanIt = primitive.attributes.find("TANGENT");
                tanIt != primitive.attributes.end()) {
                CesiumGltf::AccessorView<glm::vec4> tanView(gltf, tanIt->second);
                if (tanView.status() == CesiumGltf::AccessorViewStatus::Valid &&
                    static_cast<size_t>(tanView.size()) == vertexCount) {
                    for (size_t i = 0; i < vertexCount; ++i) {
                        const glm::vec4 t = tanView[static_cast<int64_t>(i)];
                        primData.vertices[i].tx = t.x;
                        primData.vertices[i].ty = t.y;
                        primData.vertices[i].tz = t.z;
                        primData.vertices[i].tw = t.w;
                    }
                    hasTangents = true;
                }
            }

            // Raster overlay UVs generated by cesium-native (_CESIUMOVERLAY_0, _CESIUMOVERLAY_1)
            if (auto ov0It = primitive.attributes.find("_CESIUMOVERLAY_0");
                ov0It != primitive.attributes.end()) {
                extractUvAttribute(gltf, ov0It->second, vertexCount, [&](size_t i, float u, float v) {
                    primData.vertices[i].ou0 = u;
                    primData.vertices[i].ov0 = v;
                });
            }
            if (auto ov1It = primitive.attributes.find("_CESIUMOVERLAY_1");
                ov1It != primitive.attributes.end()) {
                extractUvAttribute(gltf, ov1It->second, vertexCount, [&](size_t i, float u, float v) {
                    primData.vertices[i].ou1 = u;
                    primData.vertices[i].ov1 = v;
                });
            }

            for (int set = 2; set < 4; ++set) {
                if (auto it = primitive.attributes.find("_CESIUMOVERLAY_" + std::to_string(set));
                    it != primitive.attributes.end()) {
                    extractUvAttribute(gltf, it->second, vertexCount, [&](size_t i, float u, float v) {
                        TileVertex& tv = primData.vertices[i];
                        (set == 2 ? tv.ou2 : tv.ou3) = u;
                        (set == 2 ? tv.ov2 : tv.ov3) = v;
                    });
                }
            }

            // COLOR_0
            if (auto colIt = primitive.attributes.find("COLOR_0");
                colIt != primitive.attributes.end()) {
                extractVertexColors(gltf, colIt->second, primData.vertices);
            }

            // EXT_mesh_features (_FEATURE_ID_0)
            extractFeatureIds(gltf, primitive, vertexCount, primData.picking);
            primData.hasNormals = hasNormals;
            {
                // Rows of the property table; a table without a feature ID attribute or texture
                // (e.g. a point cloud's per-point batch table) is indexed by vertex.
                const int32_t table = primData.picking.propertyTableIndex;
                const auto* pMeta = gltf.getExtension<CesiumGltf::ExtensionModelExtStructuralMetadata>();
                if (table >= 0 && pMeta && static_cast<size_t>(table) < pMeta->propertyTables.size()) {
                    primData.featureCount = pMeta->propertyTables[static_cast<size_t>(table)].count;
                    const auto* pFeatures = primitive.getExtension<CesiumGltf::ExtensionExtMeshFeatures>();
                    const bool hasIds = !primData.picking.featureIds.empty() || primData.picking.featureIdTexture.valid();
                    if (!hasIds && pFeatures && !pFeatures->featureIds.empty() && !pFeatures->featureIds[0].attribute &&
                        !pFeatures->featureIds[0].texture) {
                        primData.picking.featureIds.resize(vertexCount);
                        for (size_t i = 0; i < vertexCount; ++i) {
                            primData.picking.featureIds[i] = static_cast<int64_t>(i);
                        }
                    }
                }
                if (!primData.picking.featureIds.empty()) {
                    for (size_t i = 0; i < vertexCount; ++i) {
                        const int64_t id = primData.picking.featureIds[i];
                        primData.vertices[i].featureCell = id >= 0 ? static_cast<float>(id + 1) : 0.0f;
                    }
                } else if (primData.picking.featureIdTexture.valid() &&
                           primData.picking.featureIdTexture.uvs.size() == vertexCount) {
                    for (size_t i = 0; i < vertexCount; ++i) {
                        const int64_t id = primData.picking.featureIdTexture.sample(primData.picking.featureIdTexture.uvs[i]);
                        primData.vertices[i].featureCell = id >= 0 ? static_cast<float>(id + 1) : 0.0f;
                    }
                }
                if (topology == PrimitiveTopology::PointList) {
                    glm::vec3 lo(1e30f), hi(-1e30f);
                    for (const TileVertex& v : primData.vertices) {
                        lo = glm::min(lo, glm::vec3(v.x, v.y, v.z));
                        hi = glm::max(hi, glm::vec3(v.x, v.y, v.z));
                    }
                    // About one point per square of the cloud's footprint (a surface scan).
                    primData.pointSpacing = std::max(1e-3f, glm::length(hi - lo) / std::sqrt(static_cast<float>(vertexCount)));
                }
            }

            // Indices, converted to what bgfx draws: triangle strips and fans become
            // triangle lists, line loops become line strips.
            {
                const int32_t mode = primitive.mode;
                const bool needsConversion = mode == CesiumGltf::MeshPrimitive::Mode::TRIANGLE_STRIP ||
                                             mode == CesiumGltf::MeshPrimitive::Mode::TRIANGLE_FAN ||
                                             mode == CesiumGltf::MeshPrimitive::Mode::LINE_LOOP;
                std::vector<uint32_t> src;
                bool indexed = false;
                if (primitive.indices >= 0) {
                    const CesiumGltf::Accessor* idxAccessor =
                        CesiumGltf::Model::getSafe(&gltf.accessors, primitive.indices);
                    if (idxAccessor) {
                        auto readIndices = [&](auto&& idxView) {
                            if (idxView.status() != CesiumGltf::AccessorViewStatus::Valid) {
                                return;
                            }
                            const size_t n = static_cast<size_t>(idxView.size());
                            src.resize(n);
                            for (size_t i = 0; i < n; ++i) {
                                src[i] = static_cast<uint32_t>(idxView[static_cast<int64_t>(i)]);
                            }
                            indexed = true;
                        };
                        switch (idxAccessor->componentType) {
                            case CesiumGltf::Accessor::ComponentType::UNSIGNED_BYTE:
                                readIndices(CesiumGltf::AccessorView<uint8_t>(gltf, *idxAccessor));
                                break;
                            case CesiumGltf::Accessor::ComponentType::UNSIGNED_SHORT:
                                readIndices(CesiumGltf::AccessorView<uint16_t>(gltf, *idxAccessor));
                                break;
                            case CesiumGltf::Accessor::ComponentType::UNSIGNED_INT:
                                readIndices(CesiumGltf::AccessorView<uint32_t>(gltf, *idxAccessor));
                                break;
                            default:
                                break;
                        }
                    }
                }
                if (!indexed && needsConversion) {
                    src.resize(vertexCount);
                    for (size_t i = 0; i < vertexCount; ++i) {
                        src[i] = static_cast<uint32_t>(i);
                    }
                    indexed = true;
                }

                if (indexed) {
                    std::vector<uint32_t> out;
                    if (mode == CesiumGltf::MeshPrimitive::Mode::TRIANGLE_STRIP) {
                        for (size_t i = 0; i + 2 < src.size(); ++i) {
                            // Every other triangle is wound the other way.
                            const bool odd = (i & 1u) != 0;
                            out.push_back(src[odd ? i + 1 : i]);
                            out.push_back(src[odd ? i : i + 1]);
                            out.push_back(src[i + 2]);
                        }
                    } else if (mode == CesiumGltf::MeshPrimitive::Mode::TRIANGLE_FAN) {
                        for (size_t i = 1; i + 1 < src.size(); ++i) {
                            out.push_back(src[0]);
                            out.push_back(src[i]);
                            out.push_back(src[i + 1]);
                        }
                    } else if (mode == CesiumGltf::MeshPrimitive::Mode::LINE_LOOP) {
                        out = std::move(src);
                        if (out.size() >= 2) {
                            out.push_back(out.front());
                        }
                    } else {
                        out = std::move(src);
                        if (mode == CesiumGltf::MeshPrimitive::Mode::TRIANGLES) {
                            out.resize(out.size() - out.size() % 3);
                        }
                    }

                    if (out.empty()) {
                        return; // Nothing to draw, e.g. a strip with fewer than 3 vertices.
                    }
                    if (vertexCount > 65535) {
                        primData.indices32 = out;
                    } else {
                        primData.indices16.resize(out.size());
                        for (size_t i = 0; i < out.size(); ++i) {
                            primData.indices16[i] = static_cast<uint16_t>(out[i]);
                        }
                    }
                    if (isTriangles) {
                        primData.picking.indices = std::move(out);
                    }
                }
            }
            primData.topology = topology;
            // The terrain's water mask, as cesium-native stores it in the primitive's extras.
            {
                const auto& extras = primitive.extras;
                const auto flag = [&](const char* key) {
                    const auto it = extras.find(key);
                    return it != extras.end() && it->second.isBool() && it->second.getBool();
                };
                if (flag("OnlyWater")) {
                    primData.waterMode = 1;
                } else if (flag("OnlyLand")) {
                    primData.waterMode = 2;
                } else if (const auto it = extras.find("WaterMaskTex"); it != extras.end()) {
                    const int64_t index = it->second.getSafeNumberOrDefault<int64_t>(-1);
                    if (index >= 0) {
                        primData.waterMaskTexIndex = getOrPrepareTexture(static_cast<int32_t>(index));
                        if (primData.waterMaskTexIndex >= 0) {
                            primData.waterMode = 3;
                        }
                    }
                }
            }
            if (!isTriangles) {
                // Lines and points have no surface to pick, shade or cull.
                primData.picking.positions.clear();
                primData.picking.positions.shrink_to_fit();
                primData.picking.featureIds.clear();
                primData.unlit = true;
            }

            if (!hasNormals && isTriangles) {
                computeSmoothNormals(primData);
            }

            primData.hasTangents = hasTangents;

            // Each material texture names its own glTF UV set. The vertex format
            // carries two of them; a texture's set is assigned the first free slot.
            std::array<int64_t, 2> slotTexCoord{-1, -1};
            auto uvSlotFor = [&](int64_t texCoord, int32_t texIndex) -> uint8_t {
                if (texIndex < 0) {
                    return 0;
                }
                for (uint8_t slot = 0; slot < 2; ++slot) {
                    if (slotTexCoord[slot] == texCoord) {
                        return slot;
                    }
                }
                for (uint8_t slot = 0; slot < 2; ++slot) {
                    if (slotTexCoord[slot] < 0) {
                        slotTexCoord[slot] = texCoord;
                        return slot;
                    }
                }
                std::fprintf(stderr,
                    "[Renderer] A material uses more than two UV sets; TEXCOORD_%lld shares slot 0.\n",
                    static_cast<long long>(texCoord));
                return 0;
            };

            // PBR Material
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
                        primData.metallicFactor = static_cast<float>(pbr.metallicFactor);
                        primData.roughnessFactor = static_cast<float>(pbr.roughnessFactor);
                        if (pbr.baseColorTexture) {
                            primData.baseColorTexIndex =
                                getOrPrepareTexture(pbr.baseColorTexture->index);
                            primData.baseColorUvSet = uvSlotFor(pbr.baseColorTexture->texCoord, primData.baseColorTexIndex);
                        }
                        if (pbr.metallicRoughnessTexture) {
                            primData.metallicRoughnessTexIndex =
                                getOrPrepareTexture(pbr.metallicRoughnessTexture->index);
                            primData.metallicRoughnessUvSet =
                                uvSlotFor(pbr.metallicRoughnessTexture->texCoord, primData.metallicRoughnessTexIndex);
                        }
                    }
                    if (pMat->alphaMode == CesiumGltf::Material::AlphaMode::MASK) {
                        primData.alphaCutoff = static_cast<float>(pMat->alphaCutoff);
                    } else if (pMat->alphaMode == CesiumGltf::Material::AlphaMode::BLEND) {
                        primData.alphaBlend = true;
                    }
                    primData.unlit = primData.unlit ||
                        pMat->hasExtension<CesiumGltf::ExtensionKhrMaterialsUnlit>();
                    // Meshes without a TANGENT attribute get their tangent frame from
                    // screen-space derivatives in the fragment shader.
                    if (pMat->normalTexture) {
                        primData.normalTexIndex =
                            getOrPrepareTexture(pMat->normalTexture->index);
                        primData.normalUvSet = uvSlotFor(pMat->normalTexture->texCoord, primData.normalTexIndex);
                        primData.normalScale = static_cast<float>(pMat->normalTexture->scale);
                    }
                    if (pMat->occlusionTexture) {
                        primData.occlusionTexIndex =
                            getOrPrepareTexture(pMat->occlusionTexture->index);
                        primData.occlusionUvSet =
                            uvSlotFor(pMat->occlusionTexture->texCoord, primData.occlusionTexIndex);
                        primData.occlusionStrength = static_cast<float>(pMat->occlusionTexture->strength);
                    }
                    if (pMat->emissiveTexture) {
                        primData.emissiveTexIndex =
                            getOrPrepareTexture(pMat->emissiveTexture->index);
                        primData.emissiveUvSet = uvSlotFor(pMat->emissiveTexture->texCoord, primData.emissiveTexIndex);
                    }
                    if (pMat->emissiveFactor.size() >= 3) {
                        primData.emissiveFactor = glm::vec3(
                            static_cast<float>(pMat->emissiveFactor[0]),
                            static_cast<float>(pMat->emissiveFactor[1]),
                            static_cast<float>(pMat->emissiveFactor[2]));
                    }
                }
            }

            // UV sets named by the material's textures.
            for (uint8_t slot = 0; slot < 2; ++slot) {
                if (slotTexCoord[slot] < 0) {
                    continue;
                }
                if (auto uvIt = primitive.attributes.find("TEXCOORD_" + std::to_string(slotTexCoord[slot]));
                    uvIt != primitive.attributes.end()) {
                    extractUvAttribute(gltf, uvIt->second, vertexCount, [&](size_t i, float u, float v) {
                        if (slot == 0) {
                            primData.vertices[i].u = u;
                            primData.vertices[i].v = v;
                        } else {
                            primData.vertices[i].u1 = u;
                            primData.vertices[i].v1 = v;
                        }
                    });
                }
            }

            buildMapStream(projection, primData);
            pPrepared->primitives.push_back(std::move(primData));
        });

    void* pResult = pPrepared->primitives.empty() ? nullptr : pPrepared.release();

    // The GPU now gets its own copy of every prepared image, so the decoded
    // pixels need not stay resident. Report the GPU size instead, so the tile
    // cache budget still reflects real memory use. Only images embedded in this
    // tile are released: an image loaded from an external URI may be shared
    // with other tiles through cesium-native's asset depot.
    if (pResult) {
        for (const auto& [imageIdx, gpuBytes] : preparedImageBytes) {
            CesiumGltf::Image* pImage = CesiumGltf::Model::getSafe(&pModel->images, imageIdx);
            if (!pImage || !pImage->pAsset) {
                continue;
            }
            const bool embedded =
                !pImage->uri || pImage->uri->rfind("data:", 0) == 0;
            if (!embedded) {
                continue;
            }
            pImage->pAsset->sizeBytes = gpuBytes;
            pImage->pAsset->pixelData.clear();
            pImage->pAsset->pixelData.shrink_to_fit();
            pImage->pAsset->mipPositions.clear();
        }
    }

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

    for (PreparedTextureData& texData : pLoadData->textures) {
        pGpuResources->textures.push_back(createTexture2DHelper(texData));
    }

    for (PreparedPrimitiveData& primData : pLoadData->primitives) {
        if (primData.vertices.empty()) {
            continue;
        }

        BgfxPrimitiveRenderResource gpuPrim;
        gpuPrim.modelToEcef = primData.modelToEcef;
        gpuPrim.baseColorFactor = primData.baseColorFactor;
        gpuPrim.metallicFactor = primData.metallicFactor;
        gpuPrim.roughnessFactor = primData.roughnessFactor;
        gpuPrim.normalScale = primData.normalScale;
        gpuPrim.emissiveFactor = primData.emissiveFactor;
        gpuPrim.baseColorTexIndex = primData.baseColorTexIndex;
        gpuPrim.metallicRoughnessTexIndex = primData.metallicRoughnessTexIndex;
        gpuPrim.normalTexIndex = primData.normalTexIndex;
        gpuPrim.occlusionTexIndex = primData.occlusionTexIndex;
        gpuPrim.emissiveTexIndex = primData.emissiveTexIndex;
        gpuPrim.baseColorUvSet = primData.baseColorUvSet;
        gpuPrim.metallicRoughnessUvSet = primData.metallicRoughnessUvSet;
        gpuPrim.normalUvSet = primData.normalUvSet;
        gpuPrim.occlusionUvSet = primData.occlusionUvSet;
        gpuPrim.emissiveUvSet = primData.emissiveUvSet;
        gpuPrim.occlusionStrength = primData.occlusionStrength;
        gpuPrim.hasTangents = primData.hasTangents;
        gpuPrim.topology = primData.topology;
        gpuPrim.doubleSided = primData.doubleSided;
        gpuPrim.alphaCutoff = primData.alphaCutoff;
        gpuPrim.alphaBlend = primData.alphaBlend;
        gpuPrim.unlit = primData.unlit;
        gpuPrim.waterMode = primData.waterMode;
        gpuPrim.waterMaskTexIndex = primData.waterMaskTexIndex;
        gpuPrim.featureCount = primData.featureCount;
        gpuPrim.pointSpacing = primData.pointSpacing;
        gpuPrim.hasNormals = primData.hasNormals;
        gpuPrim.picking = std::move(primData.picking);

        const bgfx::Memory* vbMem = bgfx::copy(
            primData.vertices.data(),
            static_cast<uint32_t>(primData.vertices.size() * sizeof(TileVertex)));
        gpuPrim.vbh = bgfx::createVertexBuffer(vbMem, _vertexLayout);
        gpuPrim.mapOrigin = primData.mapOrigin;
        if (primData.mapVertices.size() == primData.vertices.size()) {
            gpuPrim.mapVbh = bgfx::createVertexBuffer(
                bgfx::copy(primData.mapVertices.data(),
                           static_cast<uint32_t>(primData.mapVertices.size() * sizeof(TileMapVertex))),
                _mapVertexLayout);
        }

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

        // An indexed mesh without its index buffer would draw as garbage, so drop
        // the primitive if either allocation fails (bgfx handle limits).
        const bool indexed = !primData.indices16.empty() || !primData.indices32.empty();
        if (bgfx::isValid(gpuPrim.vbh) && bgfx::isValid(gpuPrim.mapVbh) && (!indexed || bgfx::isValid(gpuPrim.ibh))) {
            pGpuResources->primitives.push_back(std::move(gpuPrim));
        } else {
            std::fprintf(stderr, "[Renderer] Out of bgfx buffer handles; primitive skipped.\n");
            if (bgfx::isValid(gpuPrim.vbh)) {
                bgfx::destroy(gpuPrim.vbh);
            }
            if (bgfx::isValid(gpuPrim.mapVbh)) {
                bgfx::destroy(gpuPrim.mapVbh);
            }
            if (bgfx::isValid(gpuPrim.ibh)) {
                bgfx::destroy(gpuPrim.ibh);
            }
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
            if (bgfx::isValid(prim.mapVbh)) {
                bgfx::destroy(prim.mapVbh);
            }
            if (bgfx::isValid(prim.ibh)) {
                bgfx::destroy(prim.ibh);
            }
            if (bgfx::isValid(prim.styleLut)) {
                bgfx::destroy(prim.styleLut);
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

BgfxTileRenderResources* BgfxPrepareRendererResources::prepareStandaloneModel(
    const CesiumAsync::AsyncSystem& asyncSystem,
    CesiumGltf::Model&& model,
    const glm::dmat4& modelToEcef) {
    Cesium3DTilesSelection::TileLoadResult loadResult =
        Cesium3DTilesSelection::TileLoadResult::createFailedResult(nullptr, nullptr);
    loadResult.contentKind = std::move(model);
    loadResult.glTFUpAxis  = CesiumGeometry::Axis::Y;
    loadResult.state       = Cesium3DTilesSelection::TileLoadResultState::Success;
    loadResult.ellipsoid   = CesiumGeospatial::Ellipsoid::WGS84;
    auto result = prepareInLoadThread(asyncSystem, std::move(loadResult), modelToEcef, std::any{})
                      .waitInMainThread();
    // prepareInMainThread does not use the tile.
    Cesium3DTilesSelection::Tile tile(nullptr);
    return static_cast<BgfxTileRenderResources*>(prepareInMainThread(tile, result.pRenderResources));
}

void BgfxPrepareRendererResources::freeStandaloneModel(BgfxTileRenderResources* pResources) noexcept {
    if (!pResources) {
        return;
    }
    for (const BgfxPrimitiveRenderResource& prim : pResources->primitives) {
        if (bgfx::isValid(prim.vbh)) {
            bgfx::destroy(prim.vbh);
        }
        if (bgfx::isValid(prim.mapVbh)) {
            bgfx::destroy(prim.mapVbh);
        }
        if (bgfx::isValid(prim.ibh)) {
            bgfx::destroy(prim.ibh);
        }
        if (bgfx::isValid(prim.styleLut)) {
            bgfx::destroy(prim.styleLut);
        }
    }
    for (bgfx::TextureHandle tex : pResources->textures) {
        if (bgfx::isValid(tex)) {
            bgfx::destroy(tex);
        }
    }
    delete pResources;
}

void BgfxPrepareRendererResources::attachRasterInMainThread(
    const Cesium3DTilesSelection::Tile& tile,
    int32_t overlayTextureCoordinateID,
    const CesiumRasterOverlays::RasterOverlayTile& rasterTile,
    void* pMainThreadRendererResources,
    const glm::dvec2& translation,
    const glm::dvec2& scale) {
    const int32_t layer = overlayLayerIndex(rasterTile, overlayTextureCoordinateID);
    if (layer < 0 || overlayTextureCoordinateID < 0 || overlayTextureCoordinateID >= 4) {
        return;
    }

    const Cesium3DTilesSelection::TileRenderContent* pRenderContent =
        tile.getContent().getRenderContent();
    if (!pRenderContent) {
        return;
    }

    auto* pTileResources =
        static_cast<BgfxTileRenderResources*>(pRenderContent->getRenderResources());
    const auto* pRasterResources =
        static_cast<const BgfxRasterOverlayResource*>(pMainThreadRendererResources);
    if (!pTileResources || !pRasterResources || !bgfx::isValid(pRasterResources->texture)) {
        return;
    }

    AttachedRasterOverlay& slot = pTileResources->rasterOverlays[static_cast<size_t>(layer)];
    slot.uvSet = overlayTextureCoordinateID;
    slot.texture = pRasterResources->texture;
    slot.translation = glm::vec2(static_cast<float>(translation.x), static_cast<float>(translation.y));
    slot.scale = glm::vec2(static_cast<float>(scale.x), static_cast<float>(scale.y));
    slot.active = true;
}

void BgfxPrepareRendererResources::detachRasterInMainThread(
    const Cesium3DTilesSelection::Tile& tile,
    int32_t overlayTextureCoordinateID,
    const CesiumRasterOverlays::RasterOverlayTile& rasterTile,
    void* /*pMainThreadRendererResources*/) noexcept {
    const int32_t layer = overlayLayerIndex(rasterTile, overlayTextureCoordinateID);
    if (layer < 0) {
        return;
    }

    const Cesium3DTilesSelection::TileRenderContent* pRenderContent =
        tile.getContent().getRenderContent();
    if (!pRenderContent) {
        return;
    }

    auto* pTileResources =
        static_cast<BgfxTileRenderResources*>(pRenderContent->getRenderResources());
    if (!pTileResources) {
        return;
    }

    pTileResources->rasterOverlays[static_cast<size_t>(layer)] = AttachedRasterOverlay{};
}

void* BgfxPrepareRendererResources::prepareRasterInLoadThread(
    CesiumImage::ImageAsset& image,
    const std::any& /*rendererOptions*/) {
    auto pPrepared = std::make_unique<PreparedTextureData>();
    if (!prepareImageAsset(image, *pPrepared)) {
        return nullptr;
    }
    pPrepared->samplerFlags =
        BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | kAnisotropicFlags;
    return pPrepared.release();
}

void* BgfxPrepareRendererResources::prepareRasterInMainThread(
    CesiumRasterOverlays::RasterOverlayTile& /*rasterTile*/,
    void* pLoadThreadResult) {
    if (!pLoadThreadResult) {
        return nullptr;
    }

    std::unique_ptr<PreparedTextureData> pPrepared(
        static_cast<PreparedTextureData*>(pLoadThreadResult));

    auto pResource = std::make_unique<BgfxRasterOverlayResource>();
    pResource->texture = createTexture2DHelper(*pPrepared);
    if (!bgfx::isValid(pResource->texture)) {
        return nullptr;
    }
    return pResource.release();
}

void BgfxPrepareRendererResources::freeRaster(
    const CesiumRasterOverlays::RasterOverlayTile& /*rasterTile*/,
    void* pLoadThreadResult,
    void* pMainThreadResult) noexcept {
    if (pLoadThreadResult) {
        delete static_cast<PreparedTextureData*>(pLoadThreadResult);
    }
    if (pMainThreadResult) {
        auto* pResource = static_cast<BgfxRasterOverlayResource*>(pMainThreadResult);
        if (bgfx::isValid(pResource->texture)) {
            bgfx::destroy(pResource->texture);
        }
        delete pResource;
    }
}

} // namespace cesium_bgfx
