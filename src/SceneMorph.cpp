#include <cesium_bgfx/SceneMorph.h>

#include <algorithm>
#include <cmath>

namespace cesium_bgfx {

double SceneMorph::globeBlendOf(SceneMode mode) noexcept { return mode == SceneMode::Scene3D ? 0.0 : 1.0; }
double SceneMorph::heightScaleOf(SceneMode mode) noexcept { return mode == SceneMode::Scene2D ? 0.0 : 1.0; }

SceneMorph::SceneMorph(SceneMode mode) noexcept
    : _mode(mode), _from(mode), _fromBlend(globeBlendOf(mode)), _fromHeight(heightScaleOf(mode)) {}

void SceneMorph::setMode(SceneMode mode, double durationSeconds) noexcept {
    if (mode == _mode) {
        return;
    }
    // Continue from where the scene is, not from where the last transition began.
    _fromBlend  = globeBlend();
    _fromHeight = heightScale();
    _from       = _mode;
    _mode       = mode;
    _elapsed    = 0.0;
    _duration   = durationSeconds > 0.0 ? durationSeconds : 0.0;
    if (_duration == 0.0) {
        _from       = mode;
        _fromBlend  = globeBlendOf(mode);
        _fromHeight = heightScaleOf(mode);
    }
}

void SceneMorph::update(double deltaSeconds) noexcept {
    if (!(deltaSeconds > 0.0) || !isMorphing()) {
        return;
    }
    _elapsed = std::min(_duration, _elapsed + deltaSeconds);
    if (!isMorphing()) {
        _from       = _mode;
        _fromBlend  = globeBlendOf(_mode);
        _fromHeight = heightScaleOf(_mode);
    }
}

double SceneMorph::morphTime() const noexcept {
    if (!isMorphing()) {
        return 1.0;
    }
    const double t = std::clamp(_elapsed / _duration, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

double SceneMorph::globeBlend() const noexcept {
    const double e = morphTime();
    return std::clamp(_fromBlend + (globeBlendOf(_mode) - _fromBlend) * e, 0.0, 1.0);
}

double SceneMorph::heightScale() const noexcept {
    const double e = morphTime();
    return std::clamp(_fromHeight + (heightScaleOf(_mode) - _fromHeight) * e, 0.0, 1.0);
}

} // namespace cesium_bgfx
