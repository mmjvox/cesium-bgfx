#pragma once

#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/GlobeViewerConfig.h>

namespace cesium_bgfx {

// Keeps the frame rate on target by raising the screen-space error (coarser
// tiles) when frames are slow, and lowering it again when there is headroom.
// Has no GPU or window dependency: feed it frame times, apply its result.
class CESIUM_BGFX_API AdaptiveQualityController {
public:
    // baseScreenSpaceError is the sharpest value it may return (the quality
    // section's setting); targetFps must be > 0.
    AdaptiveQualityController(
        const AdaptiveQualitySettings& settings,
        double baseScreenSpaceError,
        double targetFps);

    // Call once per frame with the wall-clock frame time in seconds. Returns
    // the screen-space error to use from now on.
    double update(double frameSeconds);

    double screenSpaceError() const noexcept { return _sse; }
    double averageFrameSeconds() const noexcept { return _lastAverage; }

private:
    double _base;
    double _max;
    double _targetFrame;
    double _sse;

    // Measurement window.
    double _windowSeconds = 0.0;
    double _windowFrameSum = 0.0;
    int _windowFrames = 0;
    double _lastAverage = 0.0;

    // Cautious "try sharper again" probing, for when vsync hides headroom.
    double _stableSeconds = 0.0;
    double _probeAfter = 10.0;
    bool _probing = false;
    double _sseBeforeProbe = 0.0;
};

} // namespace cesium_bgfx
