#pragma once

// Creates cesium-native raster overlays from ImageryLayerSettings. Private to the library.

#include <cesium_bgfx/ImageryLayers.h>

#include <CesiumRasterOverlays/RasterOverlay.h>
#include <CesiumUtility/IntrusivePointer.h>

namespace cesium_bgfx {

// Returns null (and prints why to stderr) if the provider is unusable.
CesiumUtility::IntrusivePointer<CesiumRasterOverlays::RasterOverlay> createRasterOverlay(
    const std::string& name,
    const ImageryProviderSettings& provider,
    const std::string& defaultIonToken,
    const CesiumRasterOverlays::RasterOverlayOptions& options);

} // namespace cesium_bgfx
