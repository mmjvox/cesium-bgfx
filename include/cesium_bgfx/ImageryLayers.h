#pragma once

#include <cesium_bgfx/Export.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace cesium_bgfx {

// Which side of the split divider a layer is drawn on (CesiumJS: SplitDirection).
enum class ImagerySplitDirection : int8_t {
    Left = -1,  // only left of the divider
    None = 0,   // everywhere
    Right = 1,  // only right of the divider
};

// Colour adjustments of one imagery layer, applied in the shader when the layer
// is draped on the terrain / tiles (CesiumJS: ImageryLayer.alpha, brightness, ...).
// They take effect on the next frame, no tile reloads.
struct ImageryLayerAppearance {
    bool operator==(const ImageryLayerAppearance&) const = default;

    bool show = true;
    float alpha = 1.0f;       // 0 = invisible, 1 = opaque
    float brightness = 1.0f;  // 1 = unchanged, 0 = black, 2 = twice as bright
    float contrast = 1.0f;    // 1 = unchanged, 0 = flat grey
    float hue = 0.0f;         // radians the hue is rotated by
    float saturation = 1.0f;  // 1 = unchanged, 0 = greyscale
    float gamma = 1.0f;       // 1 = unchanged, > 1 brightens mid-tones
    ImagerySplitDirection splitDirection = ImagerySplitDirection::None;
};

enum class ImageryProviderType : uint8_t {
    // Cesium ion imagery asset (needs ionAssetId and an access token).
    Ion,
    // TMS: url is the directory with tilemapresource.xml.
    TileMapService,
    // WMS: url is the service endpoint; `layers` (and `version`, `format`) pick the content.
    WebMapService,
    // WMTS: url is a KVP endpoint or a REST template with {TileMatrixSet}, {TileMatrix}, {TileRow}, {TileCol}.
    WebMapTileService,
    // ArcGIS MapServer cached (tiled) map service: url ends in ".../MapServer".
    ArcGisMapServer,
    // The standard OpenStreetMap tile server ("https://tile.openstreetmap.org/{z}/{x}/{y}.png") unless `url` is set.
    OpenStreetMap,
    // Any XYZ / slippy-map template: {z} {x} {y} {reverseY} {s} (see UrlTemplateRasterOverlay).
    UrlTemplate,
};

struct ImageryProviderSettings {
    bool operator==(const ImageryProviderSettings&) const = default;

    ImageryProviderType type = ImageryProviderType::UrlTemplate;
    std::string url{};
    int64_t ionAssetId = 0;
    // Access token for Ion; empty uses DataSourceSettings::ionAccessToken.
    std::string ionAccessToken{};

    // WMS / WMTS
    std::string layers{};          // WMS: comma-separated layer names. WMTS: the layer identifier
    std::string style{};           // WMTS style (WMS: "default")
    std::string format{};          // image/png, image/jpeg, ... (empty = a sensible default)
    std::string version = "1.3.0"; // WMS version
    std::string tileMatrixSetId{}; // WMTS, e.g. "GoogleMapsCompatible"
    std::vector<std::string> subdomains{}; // {s} of URL templates; WMTS {s}

    // Zoom range and tile size (0 = the provider's default).
    uint32_t minimumLevel = 0;
    uint32_t maximumLevel = 0;
    uint32_t tileWidth = 0;
    uint32_t tileHeight = 0;

    std::string credit{};
    // Extra HTTP request headers (name, value).
    std::vector<std::pair<std::string, std::string>> headers{};
};

struct ImageryLayerSettings {
    bool operator==(const ImageryLayerSettings&) const = default;

    std::string name{};
    ImageryProviderSettings provider{};
    ImageryLayerAppearance appearance{};
};

// Ordered stack of imagery layers draped on the main tileset, bottom to top
// (the first layer is drawn first, later ones on top of it).
struct ImagerySettings {
    bool operator==(const ImagerySettings&) const = default;

    // At most kMaxLayers are used (the legacy DataSourceSettings overlay, if set, takes the first slot).
    static constexpr size_t kMaxLayers = 4;
    std::vector<ImageryLayerSettings> layers{};

    // Where the split divider is: 0 = left edge of the window, 1 = right edge.
    // Layers with a splitDirection are drawn on one side of it.
    float splitPosition = 0.5f;
    // Draw the divider line, and let the user drag it with the mouse.
    bool showSplitDivider = true;
    bool dragSplitDivider = true;
};

// The tile URL template an XYZ-style provider uses, for the provider types that are
// URL templates (OpenStreetMap, ArcGisMapServer, UrlTemplate). Empty for the others.
CESIUM_BGFX_API std::string imageryUrlTemplate(const ImageryProviderSettings& provider);

// WMS GetMap request URL for the Web Mercator tile (z, x, y) (for diagnostics and tests).
CESIUM_BGFX_API std::string wmsGetMapUrl(const ImageryProviderSettings& provider, uint32_t level, uint32_t x, uint32_t y);

} // namespace cesium_bgfx
