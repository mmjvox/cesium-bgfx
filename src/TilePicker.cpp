#include <cesium_bgfx/TilePicker.h>
#include <cesium_bgfx/BgfxPrepareRendererResources.h>

#include <Cesium3DTiles/BoundingVolume.h>
#include <CesiumGeometry/IntersectionTests.h>
#include <CesiumGeometry/OrientedBoundingBox.h>
#include <CesiumGeometry/Ray.h>
#include <CesiumGeospatial/Cartographic.h>
#include <CesiumGeospatial/Ellipsoid.h>
#include <CesiumGltf/ExtensionModelExtStructuralMetadata.h>
#include <CesiumGltf/Model.h>
#include <CesiumGltf/PropertyTableView.h>

#include <glm/gtc/matrix_inverse.hpp>

#include <cmath>
#include <limits>
#include <sstream>

namespace cesium_bgfx {

namespace {

constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;

void extractMetadataProperties(
    const CesiumGltf::Model& model,
    int32_t propertyTableIdx,
    int64_t featureId,
    std::vector<std::pair<std::string, std::string>>& outMetadata) {
    if (propertyTableIdx < 0 || featureId < 0) {
        return;
    }

    const auto* pExt =
        model.getExtension<CesiumGltf::ExtensionModelExtStructuralMetadata>();
    if (!pExt ||
        static_cast<size_t>(propertyTableIdx) >= pExt->propertyTables.size()) {
        return;
    }

    const CesiumGltf::PropertyTable& table =
        pExt->propertyTables[static_cast<size_t>(propertyTableIdx)];
    CesiumGltf::PropertyTableView tableView(model, table);
    if (tableView.status() != CesiumGltf::PropertyTableViewStatus::Valid ||
        featureId >= tableView.size()) {
        return;
    }

    tableView.forEachProperty([&](const std::string& propName, auto&& propView) {
        if constexpr (std::is_same_v<
                          std::decay_t<decltype(propView)>,
                          CesiumGltf::PropertyTablePropertyView<std::string_view>>) {
            auto val = propView.get(featureId);
            if (val) {
                outMetadata.emplace_back(propName, std::string(*val));
            }
        } else if constexpr (requires { propView.get(featureId); }) {
            auto val = propView.get(featureId);
            if constexpr (requires { static_cast<bool>(val); *val; }) {
                if (val) {
                    using ValT = std::decay_t<decltype(*val)>;
                    if constexpr (std::is_arithmetic_v<ValT>) {
                        outMetadata.emplace_back(propName, std::to_string(*val));
                    }
                }
            }
        }
    });
}

} // namespace

namespace {

struct TileHit {
    bool hit = false;
    bool hitGeometry = false;
    double distanceSq = std::numeric_limits<double>::max();
    glm::dvec3 position{0.0};
    const Cesium3DTilesSelection::Tile* pTile = nullptr;
    int64_t featureId = -1;
    int32_t propertyTable = -1;
};

// True unless the ray provably misses the tile's bounding volume (grown a
// little: content can poke out of it).
bool mayHitTile(const CesiumGeometry::Ray& ray, const Cesium3DTilesSelection::Tile& tile) {
    const auto& contentVolume = tile.getContentBoundingVolume();
    const Cesium3DTiles::BoundingVolume& volume = contentVolume ? *contentVolume : tile.getBoundingVolume();
    const CesiumGeometry::OrientedBoundingBox box = Cesium3DTiles::getOrientedBoundingBoxFromBoundingVolume(volume);
    const CesiumGeometry::OrientedBoundingBox grown(box.getCenter(), box.getHalfAxes() * 1.1);
    return CesiumGeometry::IntersectionTests::rayOBBParametric(ray, grown).has_value();
}

// Nearest triangle hit among the tiles, in double precision.
TileHit raycastTiles(
    const CesiumGeometry::Ray& worldRay,
    const std::vector<Cesium3DTilesSelection::Tile::ConstPointer>& renderedTiles,
    bool cullBackFaces = true) {
    TileHit best;
    const glm::dvec3 rayOrigin = worldRay.getOrigin();
    const glm::dvec3 rayDir = worldRay.getDirection();

    for (const Cesium3DTilesSelection::Tile::ConstPointer& pTile : renderedTiles) {
        if (!pTile) {
            continue;
        }
        const Cesium3DTilesSelection::TileRenderContent* pRenderContent =
            pTile->getContent().getRenderContent();
        if (!pRenderContent) {
            continue;
        }
        const auto* pResources =
            static_cast<const BgfxTileRenderResources*>(pRenderContent->getRenderResources());
        if (!pResources) {
            continue;
        }
        if (!mayHitTile(worldRay, *pTile)) {
            continue;
        }

        for (const BgfxPrimitiveRenderResource& prim : pResources->primitives) {
            const PickingPrimitiveData& pickData = prim.picking;
            if (pickData.positions.empty()) {
                continue;
            }

            // Transform world ray into primitive's local rebased space in double precision.
            const glm::dmat4 invModel = glm::inverse(prim.modelToEcef);
            const glm::dvec3 localOrigin = glm::dvec3(invModel * glm::dvec4(rayOrigin, 1.0));
            const glm::dvec3 localDir =
                glm::normalize(glm::dvec3(invModel * glm::dvec4(rayDir, 0.0)));
            const CesiumGeometry::Ray localRay(localOrigin, localDir);

            const bool hasIndices = !pickData.indices.empty();
            const size_t triCount = hasIndices
                ? (pickData.indices.size() / 3)
                : (pickData.positions.size() / 3);

            for (size_t t = 0; t < triCount; ++t) {
                const uint32_t i0 = hasIndices ? pickData.indices[t * 3 + 0] : static_cast<uint32_t>(t * 3 + 0);
                const uint32_t i1 = hasIndices ? pickData.indices[t * 3 + 1] : static_cast<uint32_t>(t * 3 + 1);
                const uint32_t i2 = hasIndices ? pickData.indices[t * 3 + 2] : static_cast<uint32_t>(t * 3 + 2);

                if (i0 >= pickData.positions.size() ||
                    i1 >= pickData.positions.size() ||
                    i2 >= pickData.positions.size()) {
                    continue;
                }

                const glm::dvec3 v0(pickData.positions[i0]);
                const glm::dvec3 v1(pickData.positions[i1]);
                const glm::dvec3 v2(pickData.positions[i2]);

                const std::optional<glm::dvec3> localHit =
                    CesiumGeometry::IntersectionTests::rayTriangle(
                        localRay, v0, v1, v2, cullBackFaces && !prim.doubleSided);
                if (!localHit) {
                    continue;
                }

                const glm::dvec3 worldHit =
                    glm::dvec3(prim.modelToEcef * glm::dvec4(*localHit, 1.0));
                const glm::dvec3 delta = worldHit - rayOrigin;
                const double distSq = glm::dot(delta, delta);
                if (distSq < best.distanceSq) {
                    best.distanceSq = distSq;
                    best.hit = true;
                    best.hitGeometry = true;
                    best.position = worldHit;
                    best.pTile = pTile.get();
                    best.propertyTable = pickData.propertyTableIndex;
                    best.featureId = TilePicker::featureIdAt(pickData, i0, i1, i2, TilePicker::barycentric(*localHit, v0, v1, v2));
                }
            }
        }
    }
    return best;
}

} // namespace

glm::dvec3 TilePicker::barycentric(
    const glm::dvec3& p,
    const glm::dvec3& a,
    const glm::dvec3& b,
    const glm::dvec3& c) noexcept {
    const glm::dvec3 v0 = b - a;
    const glm::dvec3 v1 = c - a;
    const glm::dvec3 v2 = p - a;
    const double d00 = glm::dot(v0, v0);
    const double d01 = glm::dot(v0, v1);
    const double d11 = glm::dot(v1, v1);
    const double d20 = glm::dot(v2, v0);
    const double d21 = glm::dot(v2, v1);
    const double denom = d00 * d11 - d01 * d01;
    if (std::abs(denom) < 1e-300) {
        return glm::dvec3(1.0, 0.0, 0.0);
    }
    const double v = (d11 * d20 - d01 * d21) / denom;
    const double w = (d00 * d21 - d01 * d20) / denom;
    return glm::dvec3(1.0 - v - w, v, w);
}

int64_t TilePicker::featureIdAt(
    const PickingPrimitiveData& picking,
    uint32_t i0,
    uint32_t i1,
    uint32_t i2,
    const glm::dvec3& bary) noexcept {
    if (!picking.featureIds.empty()) {
        return i0 < picking.featureIds.size() ? picking.featureIds[i0] : -1;
    }
    const FeatureIdTextureData& tex = picking.featureIdTexture;
    if (!tex.valid() || i0 >= tex.uvs.size() || i1 >= tex.uvs.size() || i2 >= tex.uvs.size()) {
        return -1;
    }
    const glm::dvec2 uv = glm::dvec2(tex.uvs[i0]) * bary.x + glm::dvec2(tex.uvs[i1]) * bary.y +
                          glm::dvec2(tex.uvs[i2]) * bary.z;
    return tex.sample(glm::vec2(uv));
}

std::optional<double> TilePicker::castRay(
    const glm::dvec3& originEcef,
    const glm::dvec3& directionEcef,
    const std::vector<Cesium3DTilesSelection::Tile::ConstPointer>& renderedTiles,
    bool twoSided) {
    if (glm::dot(directionEcef, directionEcef) < 1e-12) {
        return std::nullopt;
    }
    const TileHit hit = raycastTiles(
        CesiumGeometry::Ray(originEcef, glm::normalize(directionEcef)), renderedTiles, !twoSided);
    if (!hit.hit) {
        return std::nullopt;
    }
    return std::sqrt(hit.distanceSq);
}

PickResult TilePicker::pick(
    const GlobeCamera& camera,
    double mouseX,
    double mouseY,
    uint32_t viewportWidth,
    uint32_t viewportHeight,
    const std::vector<Cesium3DTilesSelection::Tile::ConstPointer>& renderedTiles) {
    glm::dvec3 rayOrigin(0.0);
    glm::dvec3 rayDir(0.0, 0.0, -1.0);
    camera.screenToRay(
        mouseX,
        mouseY,
        viewportWidth,
        viewportHeight,
        rayOrigin,
        rayDir);
    return pickRay(rayOrigin, rayDir, renderedTiles);
}

PickResult TilePicker::pickRay(
    const glm::dvec3& rayOrigin,
    const glm::dvec3& rayDir,
    const std::vector<Cesium3DTilesSelection::Tile::ConstPointer>& renderedTiles) {

    PickResult result;
    const CesiumGeometry::Ray worldRay(rayOrigin, rayDir);

    const TileHit tileHit = raycastTiles(worldRay, renderedTiles);
    const Cesium3DTilesSelection::Tile* bestTile = tileHit.pTile;
    const int64_t bestFeatureId = tileHit.featureId;
    const int32_t bestPropertyTable = tileHit.propertyTable;
    if (tileHit.hit) {
        result.hit = true;
        result.hitGeometry = true;
        result.positionEcef = tileHit.position;
    }

    // Fall back to WGS84 ellipsoid intersection if no tile triangle was hit.
    if (!result.hit) {
        const auto& ellipsoid = CesiumGeospatial::Ellipsoid::WGS84;
        const std::optional<glm::dvec2> tEllipsoid =
            CesiumGeometry::IntersectionTests::rayEllipsoid(worldRay, ellipsoid.getRadii());
        if (tEllipsoid && tEllipsoid->x >= 0.0) {
            result.hit = true;
            result.hitGeometry = false;
            result.positionEcef = worldRay.getOrigin() + worldRay.getDirection() * tEllipsoid->x;
        }
    }

    if (result.hit) {
        const auto carto =
            CesiumGeospatial::Ellipsoid::WGS84.cartesianToCartographic(result.positionEcef);
        if (carto) {
            result.longitudeDeg = carto->longitude * kRadToDeg;
            result.latitudeDeg  = carto->latitude * kRadToDeg;
            result.heightMeters = carto->height;
        }
        result.pTile = bestTile;
        result.featureId = bestFeatureId;

        if (bestTile && bestFeatureId >= 0) {
            if (const auto* pContent = bestTile->getContent().getRenderContent()) {
                extractMetadataProperties(
                    pContent->getModel(),
                    bestPropertyTable,
                    bestFeatureId,
                    result.metadata);
            }
        }
    }

    return result;
}

} // namespace cesium_bgfx
