#include <cesium_bgfx/AdaptiveQuality.h>

#include <algorithm>

namespace cesium_bgfx {

namespace {
constexpr double kWindowSeconds = 1.0;
// Frames longer than this are hitches (resize, first-frame setup), not load.
constexpr double kHitchSeconds = 0.25;
constexpr double kSlowFactor = 1.2;     // average above target * this: too slow
constexpr double kHeadroomFactor = 0.8; // average below target * this: spare time
constexpr double kCoarsenStep = 1.2;
constexpr double kSharpenStep = 1.1;
constexpr double kProbeAfterStart = 10.0;
constexpr double kProbeAfterMax = 240.0;
} // namespace

AdaptiveQualityController::AdaptiveQualityController(
    const AdaptiveQualitySettings& settings,
    double baseScreenSpaceError,
    double targetFps)
    : _base(baseScreenSpaceError),
      _max(std::max(settings.maxScreenSpaceError, baseScreenSpaceError)),
      _targetFrame(1.0 / std::max(targetFps, 1.0)),
      _sse(baseScreenSpaceError),
      _probeAfter(kProbeAfterStart),
      _adaptEffectsSetting(settings.adaptEffects) {}

void AdaptiveQualityController::setEffectsAdaptive(bool active) {
    _effectsActive = active && _adaptEffectsSetting;
    if (!_effectsActive) {
        _effectsLevel = 0;
        _effectsProbing = false;
    }
}

double AdaptiveQualityController::update(double frameSeconds) {
    _windowSeconds += frameSeconds;
    if (frameSeconds < kHitchSeconds) {
        _windowFrameSum += frameSeconds;
        ++_windowFrames;
    }
    if (_windowSeconds < kWindowSeconds) {
        return _sse;
    }

    const bool haveSample = _windowFrames > 0;
    const double average = haveSample ? _windowFrameSum / _windowFrames : 0.0;
    const double elapsed = _windowSeconds;
    _windowSeconds = 0.0;
    _windowFrameSum = 0.0;
    _windowFrames = 0;
    if (!haveSample) {
        return _sse;
    }
    _lastAverage = average;

    if (average > _targetFrame * kSlowFactor && _effectsActive && (_effectsProbing || _effectsLevel < kMaxEffectsLevel)) {
        // Effects go first: they cost the most per pixel and show the least.
        if (_effectsProbing) {
            _effectsProbeAfter = std::min(_effectsProbeAfter * 2.0, kProbeAfterMax);
            _effectsProbing = false;
        }
        _effectsLevel = std::min(_effectsLevel + 1, kMaxEffectsLevel);
        _effectsStableSeconds = 0.0;
        _stableSeconds = 0.0;
    } else if (average > _targetFrame * kSlowFactor) {
        if (_probing) {
            // Sharper was too much: go back and wait longer before retrying.
            _sse = _sseBeforeProbe;
            _probeAfter = std::min(_probeAfter * 2.0, kProbeAfterMax);
        } else {
            _sse = std::min(_max, _sse * kCoarsenStep);
        }
        _probing = false;
        _stableSeconds = 0.0;
    } else if (average < _targetFrame * kHeadroomFactor && _sse > _base) {
        // Clear spare time (visible when vsync is off): sharpen right away.
        _sse = std::max(_base, _sse / kSharpenStep);
        _probing = false;
        _stableSeconds = 0.0;
    } else {
        // On target. With vsync the frame time cannot show headroom, so try
        // one sharper step now and then.
        _probing = false;
        _effectsProbing = false;
        _stableSeconds += elapsed;
        if (_effectsActive && _effectsLevel > 0 && _sse <= _base) {
            // Tiles are as sharp as they get: try getting an effect back.
            _effectsStableSeconds += elapsed;
            if (_effectsStableSeconds >= _effectsProbeAfter) {
                --_effectsLevel;
                _effectsProbing = true;
                _effectsStableSeconds = 0.0;
            }
        } else {
            _effectsStableSeconds = 0.0;
        }
        if (_sse > _base && _stableSeconds >= _probeAfter) {
            _sseBeforeProbe = _sse;
            _sse = std::max(_base, _sse / (kSharpenStep * 1.05));
            _probing = true;
            _stableSeconds = 0.0;
        }
    }
    return _sse;
}

} // namespace cesium_bgfx
