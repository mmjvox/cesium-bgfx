#pragma once

#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/GlobeCamera.h>

#include <Cesium3DTilesSelection/Tile.h>

#include <glm/vec3.hpp>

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

class CESIUM_BGFX_API TilePicker {
public:
    static PickResult pick(
        const GlobeCamera& camera,
        double mouseX,
        double mouseY,
        uint32_t viewportWidth,
        uint32_t viewportHeight,
        const std::vector<Cesium3DTilesSelection::Tile::ConstPointer>& renderedTiles);

    // Distance (metres) along a ray to the nearest triangle of the rendered
    // tiles, or nothing if it hits none. Cheap enough to call a few times per
    // second: tiles the ray misses are skipped by their bounding volumes.
    static std::optional<double> castRay(
        const glm::dvec3& originEcef,
        const glm::dvec3& directionEcef,
        const std::vector<Cesium3DTilesSelection::Tile::ConstPointer>& renderedTiles);
};

} // namespace cesium_bgfx
