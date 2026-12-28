#pragma once

#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/GlobeCamera.h>

#include <Cesium3DTilesSelection/Tile.h>

#include <glm/vec3.hpp>

#include <cstdint>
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
};

} // namespace cesium_bgfx
