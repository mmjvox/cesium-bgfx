#include <cesium_bgfx/Clock.h>

#include <cmath>
#include <mutex>

namespace cesium_bgfx {

struct Clock::Impl {
    mutable std::mutex mutex;
    ClockSettings settings;
};

Clock::Clock() : _impl(std::make_unique<Impl>()) {}

Clock::Clock(const ClockSettings& settings) : _impl(std::make_unique<Impl>()) {
    _impl->settings = settings;
    _impl->settings.currentTime = applyRange(_impl->settings, settings.currentTime);
}

Clock::~Clock() = default;

ClockSettings Clock::settings() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    return _impl->settings;
}

void Clock::setSettings(const ClockSettings& settings) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->settings = settings;
    _impl->settings.currentTime = applyRange(_impl->settings, settings.currentTime);
}

JulianDate Clock::currentTime() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    return _impl->settings.currentTime;
}

void Clock::setCurrentTime(const JulianDate& time) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->settings.currentTime = applyRange(_impl->settings, time);
}

JulianDate Clock::startTime() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    return _impl->settings.startTime;
}

JulianDate Clock::stopTime() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    return _impl->settings.stopTime;
}

void Clock::setStartTime(const JulianDate& time) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->settings.startTime = time;
}

void Clock::setStopTime(const JulianDate& time) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->settings.stopTime = time;
}

void Clock::setBounds(const JulianDate& start, const JulianDate& stop) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->settings.startTime = start;
    _impl->settings.stopTime = stop;
}

double Clock::multiplier() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    return _impl->settings.multiplier;
}

void Clock::setMultiplier(double multiplier) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->settings.multiplier = std::isfinite(multiplier) ? multiplier : 0.0;
}

ClockRange Clock::range() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    return _impl->settings.range;
}

void Clock::setRange(ClockRange range) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->settings.range = range;
}

bool Clock::shouldAnimate() const {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    return _impl->settings.shouldAnimate;
}

void Clock::setShouldAnimate(bool animate) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->settings.shouldAnimate = animate;
}

JulianDate Clock::applyRange(const ClockSettings& s, const JulianDate& time) noexcept {
    if (s.range == ClockRange::Unbounded) {
        return time;
    }
    if (s.range == ClockRange::Clamped) {
        if (time < s.startTime) {
            return s.startTime;
        }
        if (time > s.stopTime) {
            return s.stopTime;
        }
        return time;
    }
    // LoopStop
    const double duration = s.stopTime.secondsDifference(s.startTime);
    if (!(duration > 0.0)) {
        return s.startTime; // nothing to loop over
    }
    if (time > s.stopTime) {
        const double over = std::fmod(time.secondsDifference(s.startTime), duration);
        return s.startTime.addSeconds(over);
    }
    if (time < s.startTime) {
        const double under = std::fmod(s.startTime.secondsDifference(time), duration);
        return s.stopTime.addSeconds(-under);
    }
    return time;
}

JulianDate Clock::tick(double realDeltaSeconds) {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    ClockSettings& s = _impl->settings;
    JulianDate next = s.currentTime;
    if (s.shouldAnimate && s.multiplier != 0.0 && std::isfinite(realDeltaSeconds) && realDeltaSeconds > 0.0) {
        next = next.addSeconds(realDeltaSeconds * s.multiplier);
    }
    s.currentTime = applyRange(s, next);
    return s.currentTime;
}

} // namespace cesium_bgfx
