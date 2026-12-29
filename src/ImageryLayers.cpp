#include "ImageryOverlayFactory.h"

#include <CesiumRasterOverlays/IonRasterOverlay.h>
#include <CesiumRasterOverlays/TileMapServiceRasterOverlay.h>
#include <CesiumRasterOverlays/UrlTemplateRasterOverlay.h>
#include <CesiumRasterOverlays/WebMapServiceRasterOverlay.h>
#include <CesiumRasterOverlays/WebMapTileServiceRasterOverlay.h>

#include <cmath>
#include <cstdio>

namespace cesium_bgfx {

namespace {

std::string withoutTrailingSlash(std::string s) {
    while (!s.empty() && s.back() == '/') {
        s.pop_back();
    }
    return s;
}

std::vector<CesiumAsync::IAssetAccessor::THeader> toHeaders(const ImageryProviderSettings& p) {
    return {p.headers.begin(), p.headers.end()};
}

} // namespace

std::string imageryUrlTemplate(const ImageryProviderSettings& provider) {
    switch (provider.type) {
        case ImageryProviderType::OpenStreetMap:
            return provider.url.empty() ? "https://tile.openstreetmap.org/{z}/{x}/{y}.png" : provider.url;
        case ImageryProviderType::ArcGisMapServer:
            if (provider.url.empty()) {
                return {};
            }
            // The cached tile endpoint of a MapServer: .../MapServer/tile/{level}/{row}/{column}.
            return withoutTrailingSlash(provider.url) + "/tile/{z}/{y}/{x}";
        case ImageryProviderType::UrlTemplate:
            return provider.url;
        default:
            return {};
    }
}

std::string wmsGetMapUrl(const ImageryProviderSettings& p, uint32_t level, uint32_t x, uint32_t y) {
    // Web Mercator tile bounds (EPSG:3857).
    constexpr double kHalf = 20037508.342789244;
    const double tiles = static_cast<double>(1ull << level);
    const double size = 2.0 * kHalf / tiles;
    const double minX = -kHalf + x * size;
    const double maxX = minX + size;
    const double maxY = kHalf - y * size;
    const double minY = maxY - size;

    const bool v13 = p.version >= "1.3";
    const std::string sep = p.url.find('?') == std::string::npos ? "?" : (p.url.back() == '?' || p.url.back() == '&' ? "" : "&");
    char bbox[160];
    std::snprintf(bbox, sizeof bbox, "%.6f,%.6f,%.6f,%.6f", minX, minY, maxX, maxY);
    return p.url + sep + "service=WMS&version=" + p.version + "&request=GetMap&layers=" + p.layers +
           "&styles=" + p.style + "&format=" + (p.format.empty() ? "image/png" : p.format) +
           "&transparent=true&" + (v13 ? "crs=EPSG:3857" : "srs=EPSG:3857") + "&bbox=" + bbox +
           "&width=" + std::to_string(p.tileWidth ? p.tileWidth : 256) + "&height=" +
           std::to_string(p.tileHeight ? p.tileHeight : 256);
}

CesiumUtility::IntrusivePointer<CesiumRasterOverlays::RasterOverlay> createRasterOverlay(
    const std::string& name,
    const ImageryProviderSettings& p,
    const std::string& defaultIonToken,
    const CesiumRasterOverlays::RasterOverlayOptions& options) {
    using namespace CesiumRasterOverlays;
    using Ptr = CesiumUtility::IntrusivePointer<RasterOverlay>;

    const auto optionalCredit = [&]() -> std::optional<std::string> {
        return p.credit.empty() ? std::nullopt : std::optional<std::string>(p.credit);
    };
    const auto fail = [&](const char* why) -> Ptr {
        std::fprintf(stderr, "Warning: imagery layer '%s' ignored: %s\n", name.c_str(), why);
        return nullptr;
    };

    switch (p.type) {
        case ImageryProviderType::Ion: {
            const std::string& token = p.ionAccessToken.empty() ? defaultIonToken : p.ionAccessToken;
            if (p.ionAssetId <= 0) {
                return fail("an ion layer needs ionAssetId");
            }
            if (token.empty()) {
                return fail("an ion layer needs an access token");
            }
            return new IonRasterOverlay(name, p.ionAssetId, token, options);
        }
        case ImageryProviderType::TileMapService: {
            if (p.url.empty()) {
                return fail("a TMS layer needs a url");
            }
            TileMapServiceRasterOverlayOptions tms;
            tms.credit = optionalCredit();
            if (!p.format.empty()) {
                tms.fileExtension = p.format;
            }
            if (p.minimumLevel) {
                tms.minimumLevel = p.minimumLevel;
            }
            if (p.maximumLevel) {
                tms.maximumLevel = p.maximumLevel;
            }
            return new TileMapServiceRasterOverlay(name, p.url, toHeaders(p), tms, options);
        }
        case ImageryProviderType::WebMapService: {
            if (p.url.empty() || p.layers.empty()) {
                return fail("a WMS layer needs a url and layers");
            }
            WebMapServiceRasterOverlayOptions wms;
            wms.version = p.version;
            wms.layers = p.layers;
            if (!p.format.empty()) {
                wms.format = p.format;
            }
            wms.credit = optionalCredit();
            wms.minimumLevel = static_cast<int32_t>(p.minimumLevel);
            if (p.maximumLevel) {
                wms.maximumLevel = static_cast<int32_t>(p.maximumLevel);
            }
            if (p.tileWidth) {
                wms.tileWidth = static_cast<int32_t>(p.tileWidth);
            }
            if (p.tileHeight) {
                wms.tileHeight = static_cast<int32_t>(p.tileHeight);
            }
            return new WebMapServiceRasterOverlay(name, p.url, toHeaders(p), wms, options);
        }
        case ImageryProviderType::WebMapTileService: {
            if (p.url.empty() || p.layers.empty() || p.tileMatrixSetId.empty()) {
                return fail("a WMTS layer needs a url, layers (the layer identifier) and tileMatrixSetId");
            }
            WebMapTileServiceRasterOverlayOptions wmts;
            wmts.layer = p.layers;
            wmts.style = p.style;
            wmts.tileMatrixSetID = p.tileMatrixSetId;
            if (!p.format.empty()) {
                wmts.format = p.format;
            }
            wmts.subdomains = p.subdomains;
            wmts.credit = optionalCredit();
            if (p.minimumLevel) {
                wmts.minimumLevel = p.minimumLevel;
            }
            if (p.maximumLevel) {
                wmts.maximumLevel = p.maximumLevel;
            }
            if (p.tileWidth) {
                wmts.tileWidth = p.tileWidth;
            }
            if (p.tileHeight) {
                wmts.tileHeight = p.tileHeight;
            }
            return new WebMapTileServiceRasterOverlay(name, p.url, toHeaders(p), wmts, options);
        }
        case ImageryProviderType::ArcGisMapServer:
        case ImageryProviderType::OpenStreetMap:
        case ImageryProviderType::UrlTemplate: {
            const std::string url = imageryUrlTemplate(p);
            if (url.empty()) {
                return fail("the layer needs a url");
            }
            UrlTemplateRasterOverlayOptions tpl;
            tpl.credit = p.type == ImageryProviderType::OpenStreetMap && p.credit.empty()
                             ? std::optional<std::string>("&copy; OpenStreetMap contributors")
                             : optionalCredit();
            tpl.minimumLevel = p.minimumLevel;
            tpl.maximumLevel = p.maximumLevel ? p.maximumLevel : 19;
            if (p.tileWidth) {
                tpl.tileWidth = p.tileWidth;
            }
            if (p.tileHeight) {
                tpl.tileHeight = p.tileHeight;
            }
            // {s}: the first of the subdomains is substituted by cesium-native's template expander only
            // if the url contains it, so the list is applied by pre-substitution.
            std::string expanded = url;
            if (!p.subdomains.empty()) {
                for (size_t pos = expanded.find("{s}"); pos != std::string::npos; pos = expanded.find("{s}", pos)) {
                    expanded.replace(pos, 3, p.subdomains.front());
                }
            }
            return new UrlTemplateRasterOverlay(name, expanded, toHeaders(p), tpl, options);
        }
    }
    return nullptr;
}

} // namespace cesium_bgfx
