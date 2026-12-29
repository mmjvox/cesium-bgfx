#include <cesium_bgfx/JulianDate.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace cesium_bgfx {

namespace {

constexpr double kSecondsPerDay = 86400.0;
constexpr int32_t kUnixEpochNoonJdn = 2440587; // noon of 1970-01-01 minus 12 h => JD 2440587.5 is its midnight

// Julian day number (the day whose noon it is) of a Gregorian calendar date.
constexpr int32_t jdnOf(int y, int m, int d) noexcept {
    const int a = (14 - m) / 12;
    const int yy = y + 4800 - a;
    const int mm = m + 12 * a - 3;
    return d + (153 * mm + 2) / 5 + 365 * yy + yy / 4 - yy / 100 + yy / 400 - 32045;
}

struct DateParts {
    int year, month, day;
};

DateParts dateOfJdn(int32_t jdn) noexcept {
    int64_t l = static_cast<int64_t>(jdn) + 68569;
    const int64_t n = 4 * l / 146097;
    l = l - (146097 * n + 3) / 4;
    const int64_t i = 4000 * (l + 1) / 1461001;
    l = l - 1461 * i / 4 + 31;
    const int64_t j = 80 * l / 2447;
    const int day = static_cast<int>(l - 2447 * j / 80);
    l = j / 11;
    const int month = static_cast<int>(j + 2 - 12 * l);
    const int year = static_cast<int>(100 * (n - 49) + i + l);
    return {year, month, day};
}

constexpr bool isLeapYear(int y) noexcept { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
constexpr int daysInMonth(int y, int m) noexcept {
    constexpr int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && isLeapYear(y) ? 29 : d[m - 1];
}

// TAI - UTC, effective from 00:00 UTC of the date.
struct LeapEntry {
    int year, month, day;
    int offset;
};
constexpr LeapEntry kLeapSeconds[] = {
    {1972, 1, 1, 10}, {1972, 7, 1, 11}, {1973, 1, 1, 12}, {1974, 1, 1, 13}, {1975, 1, 1, 14}, {1976, 1, 1, 15},
    {1977, 1, 1, 16}, {1978, 1, 1, 17}, {1979, 1, 1, 18}, {1980, 1, 1, 19}, {1981, 7, 1, 20}, {1982, 7, 1, 21},
    {1983, 7, 1, 22}, {1985, 7, 1, 23}, {1988, 1, 1, 24}, {1990, 1, 1, 25}, {1991, 1, 1, 26}, {1992, 7, 1, 27},
    {1993, 7, 1, 28}, {1994, 7, 1, 29}, {1996, 1, 1, 30}, {1997, 7, 1, 31}, {1999, 1, 1, 32}, {2006, 1, 1, 33},
    {2009, 1, 1, 34}, {2012, 7, 1, 35}, {2015, 7, 1, 36}, {2017, 1, 1, 37},
};
constexpr size_t kLeapCount = sizeof(kLeapSeconds) / sizeof(kLeapSeconds[0]);

// The "uniform UTC" timeline counts every UTC day as 86400 s (a leap second
// folds into the following midnight). It is stored like a JulianDate: a day
// number and seconds from noon.
struct Uniform {
    int32_t day;
    double sec;
};

// Uniform-UTC instant of 00:00 UTC on a leap table entry's date.
Uniform midnightOf(const LeapEntry& e) noexcept { return {jdnOf(e.year, e.month, e.day) - 1, 43200.0}; }

double diff(const Uniform& a, const Uniform& b) noexcept {
    return static_cast<double>(a.day - b.day) * kSecondsPerDay + (a.sec - b.sec);
}

} // namespace

void JulianDate::normalize() noexcept {
    if (_seconds >= kSecondsPerDay || _seconds < 0.0) {
        const double days = std::floor(_seconds / kSecondsPerDay);
        _day += static_cast<int32_t>(days);
        _seconds -= days * kSecondsPerDay;
        if (_seconds >= kSecondsPerDay) { // rounding at the edge
            _seconds -= kSecondsPerDay;
            ++_day;
        }
    }
}

JulianDate JulianDate::fromDayAndSeconds(int32_t dayNumber, double secondsOfDay) noexcept {
    JulianDate j(dayNumber, secondsOfDay);
    j.normalize();
    return j;
}

JulianDate JulianDate::fromJulianDay(double julianDay) noexcept {
    const double day = std::floor(julianDay);
    return fromDayAndSeconds(static_cast<int32_t>(day), (julianDay - day) * kSecondsPerDay);
}

int JulianDate::taiMinusUtc(const GregorianDate& utc) noexcept {
    int offset = kLeapSeconds[0].offset; // before 1972: approximated
    for (size_t i = 0; i < kLeapCount; ++i) {
        const LeapEntry& e = kLeapSeconds[i];
        const bool reached = utc.year != e.year ? utc.year > e.year
                             : utc.month != e.month ? utc.month > e.month
                                                    : utc.day >= e.day;
        if (reached) {
            offset = e.offset;
        } else {
            break;
        }
    }
    return offset;
}

JulianDate JulianDate::fromGregorian(const GregorianDate& utc) noexcept {
    const int32_t jdn = jdnOf(utc.year, utc.month, utc.day);
    const double sod = (utc.hour - 12) * 3600.0 + utc.minute * 60.0 + utc.second;
    // A leap second (second 60) belongs to the day it ends, so the same date's
    // offset applies; 00:00:00 of the next day then differs by one second.
    return fromDayAndSeconds(jdn, sod + taiMinusUtc(utc));
}

JulianDate JulianDate::fromUnixSeconds(double unixSeconds) noexcept {
    const double total = unixSeconds + 43200.0;
    const double days = std::floor(total / kSecondsPerDay);
    const int32_t day = kUnixEpochNoonJdn + static_cast<int32_t>(days);
    const double sod = total - days * kSecondsPerDay;
    const DateParts date = dateOfJdn(day + (sod >= 43200.0 ? 1 : 0));
    GregorianDate g;
    g.year = date.year;
    g.month = date.month;
    g.day = date.day;
    return fromDayAndSeconds(day, sod + taiMinusUtc(g));
}

JulianDate JulianDate::now() noexcept {
    const auto since = std::chrono::system_clock::now().time_since_epoch();
    return fromUnixSeconds(std::chrono::duration<double>(since).count());
}

double JulianDate::secondsDifference(const JulianDate& other) const noexcept {
    return static_cast<double>(_day - other._day) * kSecondsPerDay + (_seconds - other._seconds);
}

JulianDate JulianDate::addSeconds(double seconds) const noexcept {
    // Split off whole days first so the fractional part keeps its precision.
    const double days = std::trunc(seconds / kSecondsPerDay);
    JulianDate j(_day + static_cast<int32_t>(days), _seconds + (seconds - days * kSecondsPerDay));
    j.normalize();
    return j;
}

double JulianDate::toJulianDay() const noexcept {
    return static_cast<double>(_day) + _seconds / kSecondsPerDay;
}

namespace {

// TAI -> uniform UTC, and whether the instant lies inside a leap second.
Uniform toUniform(int32_t day, double sec, bool* inLeapSecond, int32_t* leapDay) noexcept {
    if (inLeapSecond) {
        *inLeapSecond = false;
    }
    // Largest table entry whose TAI start (uniform midnight + its offset) is reached.
    int offset = kLeapSeconds[0].offset;
    size_t index = 0;
    bool any = false;
    for (size_t i = 0; i < kLeapCount; ++i) {
        const Uniform m = midnightOf(kLeapSeconds[i]);
        const double taiStart = static_cast<double>(m.day) * kSecondsPerDay + m.sec + kLeapSeconds[i].offset;
        const double t = static_cast<double>(day) * kSecondsPerDay + sec;
        if (t >= taiStart) {
            offset = kLeapSeconds[i].offset;
            index = i;
            any = true;
        } else {
            break;
        }
    }
    (void)index;
    (void)any;
    double s = sec - offset;
    int32_t d = day;
    if (s < 0.0) {
        const double k = std::ceil(-s / kSecondsPerDay);
        d -= static_cast<int32_t>(k);
        s += k * kSecondsPerDay;
    }
    Uniform u{d, s};
    // Inside a leap second the previous offset still applied, so the uniform
    // time has already reached the next entry's midnight.
    if (index + 1 < kLeapCount) {
        const Uniform next = midnightOf(kLeapSeconds[index + 1]);
        const double ahead = diff(u, next);
        if (ahead >= 0.0 && ahead < 1.0 && inLeapSecond) {
            *inLeapSecond = true;
            if (leapDay) {
                *leapDay = next.day;
            }
        }
    }
    return u;
}

} // namespace

double JulianDate::toJulianDayUtc() const noexcept {
    const Uniform u = toUniform(_day, _seconds, nullptr, nullptr);
    return static_cast<double>(u.day) + u.sec / kSecondsPerDay;
}

double JulianDate::toUnixSeconds() const noexcept {
    const Uniform u = toUniform(_day, _seconds, nullptr, nullptr);
    return static_cast<double>(u.day - kUnixEpochNoonJdn) * kSecondsPerDay + (u.sec - 43200.0);
}

GregorianDate JulianDate::toGregorian() const noexcept {
    bool leap = false;
    int32_t leapDay = 0;
    Uniform u = toUniform(_day, _seconds, &leap, &leapDay);
    double extra = 0.0;
    if (leap) {
        // 23:59:60.x of the day before: show it as the last second plus the overshoot.
        extra = diff(u, Uniform{leapDay, 43200.0}) + 1.0;
        u = Uniform{leapDay, 43200.0 - 1.0};
    }
    double s = u.sec + 43200.0; // from midnight starting the calendar day
    int32_t jdn = u.day;
    if (s >= kSecondsPerDay) {
        s -= kSecondsPerDay;
        ++jdn;
    }
    const DateParts date = dateOfJdn(jdn);
    GregorianDate g;
    g.year = date.year;
    g.month = date.month;
    g.day = date.day;
    g.hour = std::min(23, static_cast<int>(s / 3600.0));
    s -= g.hour * 3600.0;
    g.minute = std::min(59, static_cast<int>(s / 60.0));
    s -= g.minute * 60.0;
    g.second = leap ? 59.0 + extra : s;
    return g;
}

std::string JulianDate::toIso8601(int fractionDigits) const {
    fractionDigits = std::clamp(fractionDigits, 0, 9);
    double unit = 1.0;
    for (int i = 0; i < fractionDigits; ++i) {
        unit *= 0.1;
    }
    // Round to the printed precision first so 59.9996 cannot print as "60.000".
    const GregorianDate g = addSeconds(0.5 * unit).toGregorian();
    double scale = 1.0;
    for (int i = 0; i < fractionDigits; ++i) {
        scale *= 10.0;
    }
    const double truncated = std::floor(g.second * scale + 1e-6) / scale;
    char buf[64];
    if (fractionDigits == 0) {
        std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02.0fZ", g.year, g.month, g.day, g.hour, g.minute, truncated);
    } else {
        std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%0*.*fZ", g.year, g.month, g.day, g.hour, g.minute,
                      fractionDigits + 3, fractionDigits, truncated);
    }
    return buf;
}

// --- parsing ----------------------------------------------------------------

namespace {

struct Cursor {
    std::string_view s;
    size_t i = 0;
    bool end() const { return i >= s.size(); }
    char peek() const { return end() ? '\0' : s[i]; }
    bool eat(char c) {
        if (peek() == c) {
            ++i;
            return true;
        }
        return false;
    }
    // Exactly `n` digits.
    bool digits(int n, int& out) {
        if (i + static_cast<size_t>(n) > s.size()) {
            return false;
        }
        int v = 0;
        for (int k = 0; k < n; ++k) {
            const char c = s[i + static_cast<size_t>(k)];
            if (c < '0' || c > '9') {
                return false;
            }
            v = v * 10 + (c - '0');
        }
        i += static_cast<size_t>(n);
        out = v;
        return true;
    }
};

} // namespace

std::optional<JulianDate> JulianDate::parseIso8601(std::string_view text) noexcept {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
        text.remove_suffix(1);
    }
    Cursor c{text};
    int year = 0;
    if (!c.digits(4, year)) {
        return std::nullopt;
    }
    int month = 1, day = 1;
    c.eat('-');
    {
        // Length of the run of digits that follows: 3 = ordinal day of year,
        // 4 = compact MMDD, 2 = MM (then an optional day).
        size_t run = 0;
        while (c.i + run < c.s.size() && c.s[c.i + run] >= '0' && c.s[c.i + run] <= '9') {
            ++run;
        }
        if (run == 3) {
            int ordinal = 0;
            if (!c.digits(3, ordinal) || ordinal < 1 || ordinal > (isLeapYear(year) ? 366 : 365)) {
                return std::nullopt;
            }
            day = ordinal;
            while (day > daysInMonth(year, month)) {
                day -= daysInMonth(year, month);
                ++month;
            }
        } else if (run == 2 || run == 4) {
            if (!c.digits(2, month)) {
                return std::nullopt;
            }
            if (c.peek() != '\0' && c.peek() != 'T' && c.peek() != 't' && c.peek() != ' ') {
                c.eat('-');
                if (!c.digits(2, day)) {
                    return std::nullopt;
                }
            }
        } else {
            return std::nullopt;
        }
    }
    if (month < 1 || month > 12 || day < 1 || day > daysInMonth(year, month)) {
        return std::nullopt;
    }
    int hour = 0, minute = 0;
    double second = 0.0;
    double zoneSeconds = 0.0;
    if (!c.end()) {
        if (!c.eat('T') && !c.eat(' ') && !c.eat('t')) {
            return std::nullopt;
        }
        if (!c.digits(2, hour)) {
            return std::nullopt;
        }
        c.eat(':');
        if (!c.digits(2, minute)) {
            return std::nullopt;
        }
        if (c.peek() == ':' || (c.peek() >= '0' && c.peek() <= '9')) {
            c.eat(':');
            int whole = 0;
            if (!c.digits(2, whole)) {
                return std::nullopt;
            }
            second = whole;
            if (c.peek() == '.' || c.peek() == ',') {
                ++c.i;
                double scale = 0.1;
                int count = 0;
                while (c.peek() >= '0' && c.peek() <= '9') {
                    second += (c.peek() - '0') * scale;
                    scale *= 0.1;
                    ++c.i;
                    ++count;
                }
                if (count == 0) {
                    return std::nullopt;
                }
            }
        }
        if (c.peek() == 'Z' || c.peek() == 'z') {
            ++c.i;
        } else if (c.peek() == '+' || c.peek() == '-') {
            const double sign = c.peek() == '-' ? -1.0 : 1.0;
            ++c.i;
            int zh = 0, zm = 0;
            if (!c.digits(2, zh)) {
                return std::nullopt;
            }
            c.eat(':');
            if (!c.end() && !c.digits(2, zm)) {
                return std::nullopt;
            }
            zoneSeconds = sign * (zh * 3600.0 + zm * 60.0);
        }
        if (!c.end()) {
            return std::nullopt;
        }
    }
    if (hour > 24 || minute > 59 || second >= 61.0 || (hour == 24 && (minute != 0 || second != 0.0))) {
        return std::nullopt;
    }
    GregorianDate g;
    g.year = year;
    g.month = month;
    g.day = day;
    g.hour = hour;
    g.minute = minute;
    g.second = second;
    return fromGregorian(g).addSeconds(-zoneSeconds);
}

// --- intervals ----------------------------------------------------------------

std::optional<TimeInterval> TimeInterval::parse(std::string_view text) noexcept {
    const size_t slash = text.find('/');
    if (slash == std::string_view::npos) {
        return std::nullopt;
    }
    const auto a = JulianDate::parseIso8601(text.substr(0, slash));
    const auto b = JulianDate::parseIso8601(text.substr(slash + 1));
    if (!a || !b) {
        return std::nullopt;
    }
    TimeInterval interval;
    interval.start = *a;
    interval.stop = *b;
    return interval;
}

void TimeIntervalCollection::add(const TimeInterval& interval) {
    const auto it = std::upper_bound(_intervals.begin(), _intervals.end(), interval,
                                     [](const TimeInterval& a, const TimeInterval& b) { return a.start < b.start; });
    _intervals.insert(it, interval);
}

bool TimeIntervalCollection::contains(const JulianDate& t) const noexcept {
    return find(t) != nullptr;
}

const TimeInterval* TimeIntervalCollection::find(const JulianDate& t) const noexcept {
    // Intervals are sorted by start but may overlap, so scan back from the
    // last one that starts at or before `t`.
    auto it = std::upper_bound(_intervals.begin(), _intervals.end(), t,
                               [](const JulianDate& v, const TimeInterval& i) { return v < i.start; });
    while (it != _intervals.begin()) {
        --it;
        if (it->contains(t)) {
            return &*it;
        }
    }
    return nullptr;
}

JulianDate TimeIntervalCollection::stop() const noexcept {
    JulianDate latest = _intervals.front().stop;
    for (const TimeInterval& i : _intervals) {
        if (i.stop > latest) {
            latest = i.stop;
        }
    }
    return latest;
}

bool TimeIntervalCollection::addIso(std::string_view text) {
    const auto interval = TimeInterval::parse(text);
    if (!interval) {
        return false;
    }
    add(*interval);
    return true;
}

} // namespace cesium_bgfx
