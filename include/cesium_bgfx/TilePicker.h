#pragma once

#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/GlobeCamera.h>

#include <Cesium3DTilesSelection/Tile.h>

#include <glm/vec3.hpp>
#include <glm/vec2.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cesium_bgfx {

struct PickResult {
    bool hit = false;
    bool hitGeometry = false; // false = fell back to WGS84 ellipsoid
    glm::dvec3 positionEcef{0.0};
    double latitudeDeg = 0.0;
    double longitudeDeg = 0.0;
    double heightMeters = 0.0;

    // Set when an entity (billboard, label, polyline, polygon, model) was
    // picked rather than a tile: its id and name; `metadata` then holds the
    // entity's properties.
    std::string entityId;
    std::string entityName;

    const Cesium3DTilesSelection::Tile* pTile = nullptr;
    int64_t featureId = -1;
    std::vector<std::pair<std::string, std::string>> metadata;
};

struct PickingPrimitiveData;

class CESIUM_BGFX_API TilePicker {
public:
    // Barycentric coordinates (weights of a, b, c) of `p` projected onto the
    // triangle's plane. Degenerate triangles give (1, 0, 0).
    static glm::dvec3 barycentric(
        const glm::dvec3& p,
        const glm::dvec3& a,
        const glm::dvec3& b,
        const glm::dvec3& c) noexcept;

    // Feature ID at a point of triangle (i0, i1, i2) given by its barycentric
    // weights: from the vertex attribute IDs if the primitive has them (taken
    // at i0), else from its feature ID texture sampled at the interpolated UV.
    // -1 if the primitive has neither or the ID is the null feature ID.
    static int64_t featureIdAt(
        const PickingPrimitiveData& picking,
        uint32_t i0,
        uint32_t i1,
        uint32_t i2,
        const glm::dvec3& barycentric) noexcept;

    static PickResult pick(
        const GlobeCamera& camera,
        double mouseX,
        double mouseY,
        uint32_t viewportWidth,
        uint32_t viewportHeight,
        const std::vector<Cesium3DTilesSelection::Tile::ConstPointer>& renderedTiles);

    // The same for an ECEF ray: the nearest tile triangle, else the ellipsoid.
    static PickResult pickRay(
        const glm::dvec3& originEcef,
        const glm::dvec3& directionEcef,
        const std::vector<Cesium3DTilesSelection::Tile::ConstPointer>& renderedTiles);

    // Distance (metres) along a ray to the nearest triangle of the rendered
    // tiles, or nothing if it hits none. Cheap enough to call a few times per
    // second: tiles the ray misses are skipped by their bounding volumes.
    // Single-sided triangles are only hit from their front, unless `twoSided`
    // (what visibility tests from below the surface need).
    static std::optional<double> castRay(
        const glm::dvec3& originEcef,
        const glm::dvec3& directionEcef,
        const std::vector<Cesium3DTilesSelection::Tile::ConstPointer>& renderedTiles,
        bool twoSided = false);
};

} // namespace cesium_bgfx
