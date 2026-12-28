#include <cesium_bgfx/GlobeViewerConfig.h>

namespace cesium_bgfx {

QualitySettings QualitySettings::fromPreset(QualityPreset preset) noexcept {
    QualitySettings q;
    switch (preset) {
        case QualityPreset::Low:
            q.maximumScreenSpaceError = 32.0;
            q.msaaSamples = 1;
            q.anisotropicFiltering = false;
            q.overlayMaximumScreenSpaceError = 3.0;
            q.overlayMaximumTextureSize = 2048;
            q.loadingDescendantLimit = 20;
            break;
        case QualityPreset::Medium:
            q.maximumScreenSpaceError = 16.0;
            q.msaaSamples = 4;
            q.anisotropicFiltering = true;
            q.overlayMaximumScreenSpaceError = 2.0;
            q.overlayMaximumTextureSize = 2048;
            q.loadingDescendantLimit = 30;
            break;
        case QualityPreset::High:
            break; // the struct defaults
        case QualityPreset::Auto:
            // Starting point only; the viewer resolves it once the GPU is known.
            q.autoDetect = true;
            q.adaptive.enabled = true;
            break;
        case QualityPreset::Ultra:
            q.maximumScreenSpaceError = 4.0;
            q.msaaSamples = 16;
            q.anisotropicFiltering = true;
            q.overlayMaximumScreenSpaceError = 0.5;
            q.overlayMaximumTextureSize = 8192;
            q.loadingDescendantLimit = 60;
            break;
    }
    return q;
}

} // namespace cesium_bgfx
