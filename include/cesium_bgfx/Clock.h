#pragma once

#include <cesium_bgfx/Export.h>
#include <cesium_bgfx/JulianDate.h>

#include <memory>

namespace cesium_bgfx {

// What a clock does when time reaches the end of [startTime, stopTime].
enum class ClockRange {
    // Time runs on past both ends.
    Unbounded,
    // Time stops at the end it reaches (the clock keeps "playing" there).
    Clamped,
    // Time wraps around: running forward past stopTime continues from startTime
    // (keeping the overshoot), running backward past startTime continues from
    // stopTime.
    LoopStop,
};

struct ClockSettings {
    JulianDate startTime;
    JulianDate stopTime;
    JulianDate currentTime;
    // Simulation seconds per real second: positive, negative (rewind) or 0.
    double multiplier = 1.0;
    ClockRange range = ClockRange::Unbounded;
    // Whether tick() advances the time. A paused clock still applies `range`.
    bool shouldAnimate = false;
};

// The simulation clock. Every member is thread-safe (one internal mutex): the
// render thread calls tick() once per frame while any other thread may read or
// change the settings; a change is seen by the next tick().
class CESIUM_BGFX_API Clock {
public:
    Clock();
    explicit Clock(const ClockSettings& settings);
    ~Clock();
    Clock(const Clock&) = delete;
    Clock& operator=(const Clock&) = delete;

    ClockSettings settings() const;
    // Replaces everything; the current time is brought into range.
    void setSettings(const ClockSettings& settings);

    JulianDate currentTime() const;
    // Applies `range` (clamps or wraps) to the given time.
    void setCurrentTime(const JulianDate& time);
    JulianDate startTime() const;
    JulianDate stopTime() const;
    void setStartTime(const JulianDate& time);
    void setStopTime(const JulianDate& time);
    void setBounds(const JulianDate& start, const JulianDate& stop);

    double multiplier() const;
    void setMultiplier(double multiplier);
    ClockRange range() const;
    void setRange(ClockRange range);
    bool shouldAnimate() const;
    void setShouldAnimate(bool animate);

    // Advances the time by `realDeltaSeconds * multiplier` (when animating),
    // applies `range` and returns the new current time.
    JulianDate tick(double realDeltaSeconds);

    // `time` brought into [start, stop] according to `range`.
    static JulianDate applyRange(const ClockSettings& settings, const JulianDate& time) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace cesium_bgfx
