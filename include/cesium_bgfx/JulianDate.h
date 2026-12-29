#pragma once

#include <cesium_bgfx/Export.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cesium_bgfx {

// A calendar date and time of day in UTC.
struct GregorianDate {
    int year = 2000;
    int month = 1;  // 1..12
    int day = 1;    // 1..31
    int hour = 0;   // 0..23
    int minute = 0; // 0..59
    double second = 0.0; // [0, 61): 60 is a leap second
};

// An instant, stored as a whole Julian day number plus the seconds since that
// day's noon, both on the continuous TAI time scale, so that subtracting two
// dates gives the true elapsed time (leap seconds included) and sub-microsecond
// precision survives for any epoch (a plain `double` of Julian days resolves
// only ~40 microseconds). ISO 8601 / Gregorian values are UTC and are converted
// through the leap second table (1972-2017; before 1972 TAI-UTC is taken as 10 s).
//
// Plain value type: freely copyable, thread-safe to share when const.
class CESIUM_BGFX_API JulianDate {
public:
    // J2000 (2000-01-01T12:00:00 TAI-ish): JD 2451545.0.
    JulianDate() = default;

    static JulianDate fromDayAndSeconds(int32_t dayNumber, double secondsOfDay) noexcept;
    // Julian days (TAI scale). Precision is limited by `double`.
    static JulianDate fromJulianDay(double julianDay) noexcept;
    static JulianDate fromGregorian(const GregorianDate& utc) noexcept;
    static JulianDate fromUnixSeconds(double secondsSince1970Utc) noexcept;
    // The system clock.
    static JulianDate now() noexcept;

    // ISO 8601: "2020-03-04", "2020-03-04T05:06:07(.89)(Z|+hh:mm|-hh:mm)",
    // also "2020-03-04 05:06:07" and the ordinal form "2020-064T05:06". A time
    // without a zone is taken as UTC.
    static std::optional<JulianDate> parseIso8601(std::string_view text) noexcept;

    // "2020-03-04T05:06:07.123Z" (UTC); `fractionDigits` in [0, 9].
    std::string toIso8601(int fractionDigits = 3) const;
    GregorianDate toGregorian() const noexcept;
    // Julian days (TAI scale).
    double toJulianDay() const noexcept;
    // Julian date of the corresponding UTC instant (what Earth rotation uses).
    double toJulianDayUtc() const noexcept;
    double toUnixSeconds() const noexcept;

    int32_t dayNumber() const noexcept { return _day; }
    double secondsOfDay() const noexcept { return _seconds; }

    // Elapsed seconds from `other` to this (positive if this is later).
    double secondsDifference(const JulianDate& other) const noexcept;
    double daysDifference(const JulianDate& other) const noexcept { return secondsDifference(other) / 86400.0; }
    JulianDate addSeconds(double seconds) const noexcept;
    JulianDate addMinutes(double minutes) const noexcept { return addSeconds(minutes * 60.0); }
    JulianDate addHours(double hours) const noexcept { return addSeconds(hours * 3600.0); }
    JulianDate addDays(double days) const noexcept { return addSeconds(days * 86400.0); }

    friend bool operator==(const JulianDate& a, const JulianDate& b) noexcept { return a._day == b._day && a._seconds == b._seconds; }
    friend bool operator!=(const JulianDate& a, const JulianDate& b) noexcept { return !(a == b); }
    friend bool operator<(const JulianDate& a, const JulianDate& b) noexcept {
        return a._day != b._day ? a._day < b._day : a._seconds < b._seconds;
    }
    friend bool operator>(const JulianDate& a, const JulianDate& b) noexcept { return b < a; }
    friend bool operator<=(const JulianDate& a, const JulianDate& b) noexcept { return !(b < a); }
    friend bool operator>=(const JulianDate& a, const JulianDate& b) noexcept { return !(a < b); }

    // TAI - UTC at the given UTC instant, in seconds.
    static int taiMinusUtc(const GregorianDate& utc) noexcept;

private:
    JulianDate(int32_t day, double seconds) noexcept : _day(day), _seconds(seconds) {}
    void normalize() noexcept;

    int32_t _day = 2451545;
    double _seconds = 0.0; // [0, 86400), from noon
};

// A span of time. Either end can be open.
struct CESIUM_BGFX_API TimeInterval {
    JulianDate start;
    JulianDate stop;
    bool startIncluded = true;
    bool stopIncluded = true;

    bool contains(const JulianDate& t) const noexcept {
        if (t < start || t > stop) {
            return false;
        }
        return (t != start || startIncluded) && (t != stop || stopIncluded);
    }
    double durationSeconds() const noexcept { return stop.secondsDifference(start); }

    // "start/stop" in ISO 8601.
    static std::optional<TimeInterval> parse(std::string_view text) noexcept;
};

// Disjoint-or-not intervals kept sorted by start. An empty collection means
// "always" for availability purposes (see `isAlways()`); `contains()` itself is
// strict and returns false for an empty collection.
class CESIUM_BGFX_API TimeIntervalCollection {
public:
    void add(const TimeInterval& interval);
    void clear() noexcept { _intervals.clear(); }
    bool empty() const noexcept { return _intervals.empty(); }
    size_t size() const noexcept { return _intervals.size(); }
    const std::vector<TimeInterval>& intervals() const noexcept { return _intervals; }

    bool contains(const JulianDate& t) const noexcept;
    // Availability semantics: no intervals means available at every time.
    bool isAvailableAt(const JulianDate& t) const noexcept { return _intervals.empty() || contains(t); }
    // First interval containing `t`, or null. The pointer is valid until the
    // collection changes.
    const TimeInterval* find(const JulianDate& t) const noexcept;

    // Earliest start / latest stop (the collection must not be empty).
    JulianDate start() const noexcept { return _intervals.front().start; }
    JulianDate stop() const noexcept;

    // Adds the interval "start/stop" (ISO 8601). Returns false if `text` is
    // not a valid interval.
    bool addIso(std::string_view text);

private:
    std::vector<TimeInterval> _intervals;
};

} // namespace cesium_bgfx
