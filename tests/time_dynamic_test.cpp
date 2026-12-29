// Time-dynamic simulation (phase 4) without a window or GPU: JulianDate, Clock,
// sampled-property interpolation, orientation, solar ephemeris, time-dynamic
// CZML, the viewer's clock / tracking API and the tracked camera.
#include <cesium_bgfx/Clock.h>
#include <cesium_bgfx/GlobeCamera.h>
#include <cesium_bgfx/GlobeViewer.h>
#include <cesium_bgfx/JulianDate.h>
#include <cesium_bgfx/SampledPositionProperty.h>
#include <cesium_bgfx/SampledProperty.h>
#include <cesium_bgfx/SolarEphemeris.h>
#include <cesium_bgfx/VectorLoaders.h>
#include <cesium_bgfx/VectorMath.h>
#include <cesium_bgfx/Window.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <new>
#include <sstream>
#include <string>
#include <thread>

using namespace cesium_bgfx;

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmismatched-new-delete" // malloc / free behind replaced new / delete
#endif

// ---- allocation counter (to prove evaluation never allocates) --------------------
namespace {
std::atomic<long> gAllocations{0};
std::atomic<bool> gCounting{false};
} // namespace

void* operator new(std::size_t size) {
    if (gCounting.load(std::memory_order_relaxed)) {
        gAllocations.fetch_add(1, std::memory_order_relaxed);
    }
    if (void* p = std::malloc(size ? size : 1)) {
        return p;
    }
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

bool near(double a, double b, double tolerance = 1e-9) { return std::abs(a - b) <= tolerance; }

JulianDate iso(const char* text) {
    const auto t = JulianDate::parseIso8601(text);
    if (!t) {
        std::fprintf(stderr, "FAIL: test date '%s' does not parse\n", text);
        ++failures;
        return JulianDate();
    }
    return *t;
}

std::string num(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.6g", v);
    return buf;
}

// ---- JulianDate ---------------------------------------------------------------------

void testJulianDate() {
    // J2000: 2000-01-01T12:00:00 UTC is JD 2451545.0 (UTC); on the TAI scale TAI-UTC was 32 s.
    const JulianDate j2000 = iso("2000-01-01T12:00:00Z");
    check(near(j2000.toJulianDayUtc(), 2451545.0, 1e-9), "J2000 is JD 2451545.0 UTC: " + num(j2000.toJulianDayUtc()));
    check(near(j2000.toJulianDay() * 86400.0, 2451545.0 * 86400.0 + 32.0, 1e-3), "J2000 TAI is 32 s ahead of UTC");
    check(j2000.dayNumber() == 2451545 && near(j2000.secondsOfDay(), 32.0), "stored as day number + seconds from noon");

    // Round trips.
    const char* texts[] = {"2020-03-04T05:06:07.123Z", "1999-12-31T23:59:59.999Z", "2024-02-29T00:00:00.000Z",
                           "2038-01-19T03:14:08.000Z", "1970-01-01T00:00:00.000Z", "2100-12-31T12:34:56.789Z"};
    for (const char* text : texts) {
        check(iso(text).toIso8601(3) == text, std::string("ISO round trip ") + text + " -> " + iso(text).toIso8601(3));
    }
    check(iso("2020-03-04T05:06:07Z").toIso8601(0) == "2020-03-04T05:06:07Z", "no fraction digits");
    check(iso("2020-03-04T05:06:07.5Z").toIso8601(6) == "2020-03-04T05:06:07.500000Z", "6 fraction digits");
    // Rounding must not print second 60 for a non-leap time.
    check(iso("2020-03-04T05:06:59.9996Z").toIso8601(3) == "2020-03-04T05:07:00.000Z", "rounds up across the minute");

    // Formats and zones.
    check(iso("2020-01-01") == iso("2020-01-01T00:00:00Z"), "date only = midnight UTC");
    check(iso("2020-01-01 06:30:00") == iso("2020-01-01T06:30:00Z"), "space separator, no zone = UTC");
    check(iso("2020-01-01T01:00:00+01:00") == iso("2020-01-01T00:00:00Z"), "+01:00 zone");
    check(iso("2019-12-31T19:00:00-05:00") == iso("2020-01-01T00:00:00Z"), "-05:00 zone");
    check(iso("2020-064T12:00:00Z") == iso("2020-03-04T12:00:00Z"), "ordinal date (leap year)");
    check(iso("2020-01-01T24:00:00Z") == iso("2020-01-02T00:00:00Z"), "24:00 is the next midnight");
    for (const char* bad : {"", "garbage", "2020-13-01", "2020-02-30", "2021-02-29", "2020-01-01T25:00:00Z", "2020-01-01T10:61:00Z",
                            "2020-01-01T10:00:00Zjunk", "2020/01/01"}) {
        check(!JulianDate::parseIso8601(bad), std::string("rejects '") + bad + "'");
    }

    // Arithmetic.
    const JulianDate a = iso("2020-01-01T00:00:00Z");
    const JulianDate b = a.addSeconds(86400.0 * 366.0); // 2020 has 366 days
    check(b == iso("2021-01-01T00:00:00Z"), "366 days after 2020-01-01 is 2021-01-01");
    check(near(b.secondsDifference(a), 86400.0 * 366.0, 1e-6), "secondsDifference");
    check(near(a.secondsDifference(b), -86400.0 * 366.0, 1e-6), "secondsDifference is signed");
    check(near(b.daysDifference(a), 366.0, 1e-12), "daysDifference");
    check(a < b && b > a && a <= a && a >= a && a != b, "ordering");
    check(a.addDays(1.5) == iso("2020-01-02T12:00:00Z"), "addDays");
    check(a.addHours(-1.0) == iso("2019-12-31T23:00:00Z"), "addHours backwards across the year");
    check(a.addMinutes(90.0) == iso("2020-01-01T01:30:00Z"), "addMinutes");
    check(a.addSeconds(-0.25).toIso8601(3) == "2019-12-31T23:59:59.750Z", "negative fractions normalise");
    // Precision: microseconds survive in any epoch.
    const JulianDate now = iso("2026-12-29T13:14:15.5Z");
    check(near(now.addSeconds(1e-6).secondsDifference(now), 1e-6, 1e-12), "1 microsecond resolved in 2026");
    check(near(now.addSeconds(1e9).addSeconds(-1e9).secondsDifference(now), 0.0, 1e-6), "large add and subtract round trip");

    // Leap seconds: 2016-12-31T23:59:60 was a real second.
    const JulianDate leap = iso("2016-12-31T23:59:60Z");
    const JulianDate before = iso("2016-12-31T23:59:59Z");
    const JulianDate after = iso("2017-01-01T00:00:00Z");
    check(near(leap.secondsDifference(before), 1.0, 1e-9) && near(after.secondsDifference(leap), 1.0, 1e-9),
          "leap second is one real second");
    check(near(after.secondsDifference(before), 2.0, 1e-9), "two seconds across the 2016 leap second");
    check(leap.toIso8601(0) == "2016-12-31T23:59:60Z", "leap second prints as :60 -> " + leap.toIso8601(0));
    check(near(iso("2018-01-01T00:00:00Z").secondsDifference(iso("2017-01-01T00:00:00Z")), 86400.0 * 365.0, 1e-6),
          "no leap second in 2017");
    check(JulianDate::taiMinusUtc({2016, 12, 31, 12, 0, 0.0}) == 36 && JulianDate::taiMinusUtc({2017, 1, 1, 0, 0, 0.0}) == 37,
          "TAI-UTC steps from 36 to 37 s at 2017-01-01");

    // Unix time.
    check(JulianDate::fromUnixSeconds(0.0).toIso8601(3) == "1970-01-01T00:00:00.000Z", "unix epoch");
    check(near(iso("2023-11-14T22:13:20Z").toUnixSeconds(), 1700000000.0, 1e-6), "unix seconds of a known date");
    check(JulianDate::fromUnixSeconds(1700000000.0) == iso("2023-11-14T22:13:20Z"), "fromUnixSeconds");
    check(near(JulianDate::now().secondsDifference(JulianDate::fromUnixSeconds(static_cast<double>(std::time(nullptr)))), 0.0, 2.0),
          "now() matches the system clock");

    // Gregorian conversion.
    const GregorianDate g = iso("2024-02-29T23:59:58.25Z").toGregorian();
    check(g.year == 2024 && g.month == 2 && g.day == 29 && g.hour == 23 && g.minute == 59 && near(g.second, 58.25, 1e-6),
          "toGregorian");
    check(JulianDate::fromGregorian({2024, 2, 29, 23, 59, 58.25}) == iso("2024-02-29T23:59:58.25Z"), "fromGregorian");

    // Intervals.
    const auto interval = TimeInterval::parse("2020-01-01T00:00:00Z/2020-01-02T00:00:00Z");
    check(interval && interval->contains(iso("2020-01-01T12:00:00Z")) && interval->contains(interval->start) &&
              interval->contains(interval->stop) && !interval->contains(iso("2020-01-02T00:00:01Z")),
          "TimeInterval::contains (closed ends)");
    TimeInterval open = *interval;
    open.stopIncluded = false;
    check(!open.contains(open.stop) && open.contains(open.start), "open stop");
    check(!TimeInterval::parse("2020-01-01T00:00:00Z"), "an interval needs a slash");
    TimeIntervalCollection set;
    check(set.isAvailableAt(a) && !set.contains(a), "empty collection: always available, contains nothing");
    set.addIso("2020-02-01T00:00:00Z/2020-02-02T00:00:00Z");
    set.addIso("2020-01-01T00:00:00Z/2020-01-02T00:00:00Z");
    check(set.size() == 2 && set.start() == a && set.stop() == iso("2020-02-02T00:00:00Z"), "collection sorted by start");
    check(set.contains(iso("2020-01-01T10:00:00Z")) && set.contains(iso("2020-02-01T10:00:00Z")) &&
              !set.contains(iso("2020-01-15T00:00:00Z")),
          "collection contains");
    check(!set.addIso("nonsense"), "invalid interval refused");
}

// ---- Clock ------------------------------------------------------------------------------

ClockSettings makeClock(ClockRange range, double multiplier, double currentSeconds, bool animate = true) {
    ClockSettings s;
    s.startTime = iso("2020-01-01T00:00:00Z");
    s.stopTime = s.startTime.addSeconds(100.0);
    s.currentTime = s.startTime.addSeconds(currentSeconds);
    s.multiplier = multiplier;
    s.range = range;
    s.shouldAnimate = animate;
    return s;
}

double since(const Clock& c) { return c.currentTime().secondsDifference(iso("2020-01-01T00:00:00Z")); }

void testClock() {
    {
        Clock c(makeClock(ClockRange::Unbounded, 60.0, 0.0));
        c.tick(10.0);
        check(near(since(c), 600.0, 1e-9), "unbounded: 10 s at x60 advances 600 s: " + num(since(c)));
        c.setMultiplier(-1.0);
        c.tick(1000.0);
        check(near(since(c), -400.0, 1e-6), "unbounded runs backwards past the start: " + num(since(c)));
    }
    {
        Clock c(makeClock(ClockRange::Unbounded, 1.0, 5.0, /*animate=*/false));
        c.tick(10.0);
        check(near(since(c), 5.0), "paused (shouldAnimate=false) does not advance");
        c.setShouldAnimate(true);
        c.setMultiplier(0.0);
        c.tick(10.0);
        check(near(since(c), 5.0), "multiplier 0 does not advance");
        c.setMultiplier(2.0);
        c.tick(-3.0);
        check(near(since(c), 5.0), "negative real delta is ignored");
        c.tick(std::nan(""));
        check(near(since(c), 5.0), "NaN delta is ignored");
        c.tick(3.0);
        check(near(since(c), 11.0), "resumes at x2");
    }
    {
        Clock c(makeClock(ClockRange::Clamped, 1.0, 90.0));
        c.tick(25.0);
        check(near(since(c), 100.0), "clamped: stops at stopTime: " + num(since(c)));
        c.tick(5.0);
        check(near(since(c), 100.0), "clamped: stays there");
        c.setMultiplier(-10.0);
        c.tick(1.0);
        check(near(since(c), 90.0), "clamped: runs back from the end");
        c.tick(100.0);
        check(near(since(c), 0.0), "clamped: stops at startTime");
        c.setCurrentTime(c.startTime().addSeconds(-50.0));
        check(near(since(c), 0.0), "clamped: setCurrentTime is clamped");
        c.setCurrentTime(c.stopTime().addSeconds(50.0));
        check(near(since(c), 100.0), "clamped: setCurrentTime past the end");
    }
    {
        Clock c(makeClock(ClockRange::LoopStop, 1.0, 90.0));
        c.tick(25.0);
        check(near(since(c), 15.0, 1e-9), "loop: wraps keeping the overshoot: " + num(since(c)));
        c.tick(250.0);
        check(near(since(c), 65.0, 1e-9), "loop: several laps in one tick: " + num(since(c)));
        c.setMultiplier(-1.0);
        c.setCurrentTime(c.startTime().addSeconds(10.0));
        c.tick(25.0);
        check(near(since(c), 85.0, 1e-9), "loop: wraps backwards from the start to the end: " + num(since(c)));
        c.setCurrentTime(c.stopTime());
        check(near(since(c), 100.0), "loop: exactly stopTime is allowed");
        c.setCurrentTime(c.stopTime().addSeconds(30.0));
        check(near(since(c), 30.0, 1e-9), "loop: setCurrentTime wraps");
        c.setBounds(c.startTime(), c.startTime());
        c.tick(1.0);
        check(near(since(c), 0.0), "loop over an empty interval parks at the start");
    }
    {
        // Settings round trip and range change.
        Clock c;
        c.setSettings(makeClock(ClockRange::Clamped, 3.0, 500.0));
        const ClockSettings s = c.settings();
        check(near(s.multiplier, 3.0) && s.range == ClockRange::Clamped && s.shouldAnimate && near(since(c), 100.0),
              "setSettings brings the current time into range");
        c.setRange(ClockRange::Unbounded);
        c.setMultiplier(std::numeric_limits<double>::infinity());
        check(c.multiplier() == 0.0, "non-finite multiplier becomes 0");
    }
    {
        // Thread safety: a writer thread flips settings while the render thread ticks.
        Clock c(makeClock(ClockRange::LoopStop, 7.0, 0.0));
        std::atomic<bool> stop{false};
        std::thread writer([&] {
            double m = 1.0;
            while (!stop.load()) {
                c.setMultiplier(m);
                c.setShouldAnimate(m < 50.0);
                (void)c.settings();
                m = m > 100.0 ? 1.0 : m + 1.0;
            }
        });
        bool inRange = true;
        for (int i = 0; i < 20000; ++i) {
            const double t = c.tick(0.01).secondsDifference(iso("2020-01-01T00:00:00Z"));
            inRange = inRange && t >= -1e-6 && t <= 100.0 + 1e-6;
        }
        stop = true;
        writer.join();
        check(inRange, "clock stays in its loop range while another thread edits it");
    }
}

// ---- Sampled properties ------------------------------------------------------------------

constexpr double kOrbitRadius = 6778137.0; // ~400 km altitude
constexpr double kOrbitPeriod = 5554.0;

glm::dvec3 orbitPosition(double seconds) {
    const double w = 2.0 * 3.14159265358979323846 / kOrbitPeriod;
    return kOrbitRadius * glm::dvec3(std::cos(w * seconds), std::sin(w * seconds) * 0.8, std::sin(w * seconds) * 0.6);
}

glm::dvec3 orbitVelocity(double seconds) {
    const double w = 2.0 * 3.14159265358979323846 / kOrbitPeriod;
    return kOrbitRadius * w * glm::dvec3(-std::sin(w * seconds), std::cos(w * seconds) * 0.8, std::cos(w * seconds) * 0.6);
}

// Largest error at the middle of the sample intervals, leaving out the two at
// each end of the data (where windows and estimated slopes are one-sided).
template <typename Property>
double worstMidpointError(const Property& property, const JulianDate& epoch, double spacing, int intervals) {
    double worst = 0.0;
    for (int i = 2; i < intervals - 3; ++i) {
        const double t = (static_cast<double>(i) + 0.5) * spacing;
        const auto p = property.evaluateEcef(epoch.addSeconds(t));
        worst = p ? std::max(worst, glm::length(*p - orbitPosition(t))) : 1e30;
    }
    return worst;
}

void testInterpolation() {
    const JulianDate epoch = iso("2024-06-01T00:00:00Z");
    constexpr double kSpacing = 60.0;
    constexpr int kSamples = 60;

    const auto build = [&](InterpolationAlgorithm algorithm, int degree, bool withVelocity) {
        auto p = std::make_shared<SampledPositionProperty>();
        for (int i = 0; i < kSamples; ++i) {
            const double t = i * kSpacing;
            if (withVelocity) {
                p->addSampleEcef(epoch.addSeconds(t), orbitPosition(t), orbitVelocity(t));
            } else {
                p->addSampleEcef(epoch.addSeconds(t), orbitPosition(t));
            }
        }
        p->setInterpolation(algorithm, degree);
        return p;
    };

    const double linear = worstMidpointError(*build(InterpolationAlgorithm::Linear, 1, false), epoch, kSpacing, kSamples);
    const double lagrange3 = worstMidpointError(*build(InterpolationAlgorithm::Lagrange, 3, false), epoch, kSpacing, kSamples);
    const double lagrange5 = worstMidpointError(*build(InterpolationAlgorithm::Lagrange, 5, false), epoch, kSpacing, kSamples);
    const double lagrange7 = worstMidpointError(*build(InterpolationAlgorithm::Lagrange, 7, false), epoch, kSpacing, kSamples);
    const double hermite3 = worstMidpointError(*build(InterpolationAlgorithm::Hermite, 3, true), epoch, kSpacing, kSamples);
    const double hermite5 = worstMidpointError(*build(InterpolationAlgorithm::Hermite, 5, true), epoch, kSpacing, kSamples);
    const double hermiteEstimated = worstMidpointError(*build(InterpolationAlgorithm::Hermite, 3, false), epoch, kSpacing, kSamples);
    std::printf("midpoint errors over a 400 km orbit, 60 s samples: linear %.3g m, lagrange 3/5/7 %.3g / %.3g / %.3g m, "
                "hermite 3/5 %.3g / %.3g m, hermite (estimated velocity) %.3g m\n",
                linear, lagrange3, lagrange5, lagrange7, hermite3, hermite5, hermiteEstimated);
    check(linear > 1000.0, "linear interpolation visibly cuts the orbit's corners (" + num(linear) + " m)");
    check(lagrange3 < 5.0 && lagrange3 < linear / 500.0, "Lagrange degree 3 is accurate to metres: " + num(lagrange3));
    check(lagrange5 < 0.05, "Lagrange degree 5 is accurate to centimetres: " + num(lagrange5));
    check(lagrange7 < 1e-3, "Lagrange degree 7 is accurate to millimetres: " + num(lagrange7));
    check(hermite3 < 1.5, "Hermite degree 3 with velocities: " + num(hermite3));
    check(hermite5 < 0.02, "Hermite degree 5 with velocities: " + num(hermite5));
    check(hermiteEstimated < 5.0 && hermiteEstimated < linear / 500.0, "Hermite without velocities estimates them: " + num(hermiteEstimated));

    // Every algorithm reproduces its samples exactly.
    for (const auto& property :
         {build(InterpolationAlgorithm::Linear, 1, false), build(InterpolationAlgorithm::Lagrange, 5, false),
          build(InterpolationAlgorithm::Hermite, 3, true)}) {
        double worst = 0.0;
        for (int i = 0; i < kSamples; ++i) {
            worst = std::max(worst, glm::length(*property->evaluateEcef(epoch.addSeconds(i * kSpacing)) - orbitPosition(i * kSpacing)));
        }
        check(worst < 1e-6, "samples are reproduced exactly: " + num(worst));
    }

    // Polynomials of the interpolant's degree are reproduced exactly.
    {
        SampledProperty<double> cubic;
        SampledProperty<double> cubicHermite;
        const auto f = [](double t) { return 2.0 - 3.0 * t + 0.5 * t * t + 0.01 * t * t * t; };
        const auto df = [](double t) { return -3.0 + t + 0.03 * t * t; };
        for (int i = 0; i < 10; ++i) {
            cubic.addSample(epoch.addSeconds(i * 7.0), f(i * 7.0));
            cubicHermite.addSample(epoch.addSeconds(i * 7.0), f(i * 7.0), df(i * 7.0));
        }
        cubic.setInterpolation(InterpolationAlgorithm::Lagrange, 3);
        cubicHermite.setInterpolation(InterpolationAlgorithm::Hermite, 3);
        double e1 = 0, e2 = 0;
        for (double t = 0.0; t <= 63.0; t += 0.37) {
            e1 = std::max(e1, std::abs(*cubic.evaluate(epoch.addSeconds(t)) - f(t)));
            e2 = std::max(e2, std::abs(*cubicHermite.evaluate(epoch.addSeconds(t)) - f(t)));
        }
        check(e1 < 1e-8, "Lagrange degree 3 reproduces a cubic: " + num(e1));
        check(e2 < 1e-8, "Hermite degree 3 reproduces a cubic: " + num(e2));
        check(near(*cubic.derivative(epoch.addSeconds(20.0), 0.01), df(20.0), 1e-4), "derivative of the interpolant");
    }

    // Few samples: the degree is reduced to what is available.
    {
        SampledProperty<double> three;
        for (int i = 0; i < 3; ++i) {
            three.addSample(epoch.addSeconds(i * 10.0), i * i);
        }
        three.setInterpolation(InterpolationAlgorithm::Lagrange, 7);
        check(near(*three.evaluate(epoch.addSeconds(15.0)), 2.25, 1e-9), "Lagrange of a parabola with only 3 samples");
        SampledProperty<double> two;
        two.addSample(epoch, 0.0);
        two.addSample(epoch.addSeconds(10.0), 10.0);
        two.setInterpolation(InterpolationAlgorithm::Hermite, 5);
        check(near(*two.evaluate(epoch.addSeconds(2.5)), 2.5, 1e-9), "Hermite with 2 samples (estimated slopes)");
    }

    // Extrapolation.
    {
        SampledProperty<double> p;
        for (int i = 0; i < 4; ++i) {
            p.addSample(epoch.addSeconds(i * 10.0), 100.0 + i * 20.0);
        }
        const JulianDate before = epoch.addSeconds(-5.0), after = epoch.addSeconds(35.0);
        p.setExtrapolation(ExtrapolationType::None, ExtrapolationType::None);
        check(!p.evaluate(before) && !p.evaluate(after) && p.evaluate(epoch) && p.evaluate(epoch.addSeconds(30.0)),
              "extrapolation None: nothing outside, ends included");
        p.setExtrapolation(ExtrapolationType::Hold, ExtrapolationType::Hold);
        check(near(*p.evaluate(before), 100.0) && near(*p.evaluate(after), 160.0), "extrapolation Hold");
        p.setExtrapolation(ExtrapolationType::Extrapolate, ExtrapolationType::Extrapolate);
        check(near(*p.evaluate(before), 90.0) && near(*p.evaluate(after), 170.0), "extrapolation Extrapolate (linear)");
        p.setExtrapolationDuration(2.0, 2.0);
        check(!p.evaluate(before) && near(*p.evaluate(epoch.addSeconds(31.0)), 162.0) && !p.evaluate(after),
              "extrapolation duration limits how far it goes");
        p.setExtrapolation(ExtrapolationType::None, ExtrapolationType::Hold);
        p.setExtrapolationDuration(1e9, 1e9);
        check(!p.evaluate(before) && near(*p.evaluate(after), 160.0), "different rules before and after");

        // Availability.
        TimeIntervalCollection availability;
        availability.addIso("2024-06-01T00:00:10Z/2024-06-01T00:00:20Z");
        p.setExtrapolation(ExtrapolationType::Hold, ExtrapolationType::Hold);
        p.setAvailability(availability);
        check(!p.evaluate(epoch) && p.evaluate(epoch.addSeconds(15.0)) && !p.evaluate(epoch.addSeconds(25.0)),
              "availability limits the property to its intervals");
    }

    // Samples added out of order, replaced, queried.
    {
        SampledProperty<double> p;
        p.addSample(epoch.addSeconds(20.0), 2.0);
        p.addSample(epoch, 0.0);
        p.addSample(epoch.addSeconds(10.0), 1.0);
        p.addSample(epoch.addSeconds(10.0), 5.0); // replaces
        p.addSample(epoch.addSeconds(-10.0), -1.0); // before the first one added
        check(p.size() == 4 && near(*p.evaluate(epoch.addSeconds(5.0)), 2.5) && near(*p.evaluate(epoch.addSeconds(-5.0)), -0.5),
              "out-of-order, replaced and earlier samples");
        check(p.firstTime() == epoch.addSeconds(-10.0) && p.lastTime() == epoch.addSeconds(20.0), "first / last time");
        SampledProperty<double> empty;
        check(!empty.evaluate(epoch), "no samples, no value");
        SampledProperty<double> one;
        one.addSample(epoch, 4.0);
        check(near(*one.evaluate(epoch), 4.0) && near(*one.evaluate(epoch.addSeconds(100.0)), 4.0), "one sample is constant (hold)");
    }

    // Cartographic space across the antimeridian.
    {
        SampledPositionProperty p(PositionSpace::Cartographic);
        p.addSampleCartographic(epoch, {179.9, 10.0, 100.0});
        p.addSampleCartographic(epoch.addSeconds(10.0), {-179.9, 10.0, 300.0});
        const auto mid = p.evaluateCartographic(epoch.addSeconds(5.0));
        check(mid && near(std::abs(mid->lonDeg), 180.0, 1e-9) && near(mid->heightMeters, 200.0, 1e-9),
              "cartographic interpolation crosses the antimeridian");
        const auto ecef = p.evaluateEcef(epoch.addSeconds(5.0));
        check(ecef && ecef->x < 0.0, "...and gives a point on the far side");
        const auto v = p.velocityEcef(epoch.addSeconds(5.0));
        check(v && glm::length(*v) > 1000.0, "velocity from cartographic samples");
    }

    // Velocity of the orbit.
    {
        const auto p = build(InterpolationAlgorithm::Lagrange, 5, false);
        const auto v = p->velocityEcef(epoch.addSeconds(1000.0));
        check(v && glm::length(*v - orbitVelocity(1000.0)) < 0.5, "velocityEcef matches the analytic velocity");
    }

    // Evaluation never allocates.
    {
        const auto lagrange = build(InterpolationAlgorithm::Lagrange, 7, false);
        const auto hermite = build(InterpolationAlgorithm::Hermite, 7, true);
        double sink = 0.0;
        gAllocations = 0;
        gCounting = true;
        for (int i = 0; i < 20000; ++i) {
            const JulianDate t = epoch.addSeconds(100.0 + 0.1 * i);
            sink += lagrange->evaluateEcef(t)->x + hermite->evaluateEcef(t)->y + lagrange->velocityEcef(t)->z;
        }
        gCounting = false;
        check(gAllocations.load() == 0, "evaluating positions and velocities allocates nothing (" + std::to_string(gAllocations.load()) +
                                            " allocations; checksum " + num(sink) + ")");
    }
}

// ---- Orientation ----------------------------------------------------------------------------

void testOrientation() {
    const JulianDate epoch = iso("2024-06-01T00:00:00Z");
    const auto track = [&](const LonLatHeight& a, const LonLatHeight& b) {
        auto p = std::make_shared<SampledPositionProperty>();
        p->addSampleCartographic(epoch, a);
        p->addSampleCartographic(epoch.addSeconds(100.0), b);
        return p;
    };
    const auto face = [&](const LonLatHeight& a, const LonLatHeight& b) {
        return *VelocityOrientationProperty(track(a, b)).evaluate(epoch.addSeconds(50.0));
    };

    {
        const HeadingPitchRoll east = face({10.0, 20.0, 1000.0}, {10.1, 20.0, 1000.0});
        check(near(east.headingDeg, 90.0, 0.05) && near(east.pitchDeg, 0.0, 0.05) && east.rollDeg == 0.0,
              "flying east: heading 90, level: " + num(east.headingDeg) + " / " + num(east.pitchDeg));
        const HeadingPitchRoll north = face({10.0, 20.0, 1000.0}, {10.0, 20.1, 1000.0});
        check(near(north.headingDeg, 0.0, 0.05), "flying north: heading 0");
        const HeadingPitchRoll south = face({10.0, 20.0, 1000.0}, {10.0, 19.9, 1000.0});
        check(near(std::abs(south.headingDeg), 180.0, 0.05), "flying south: heading 180");
        const HeadingPitchRoll west = face({10.0, 20.0, 1000.0}, {9.9, 20.0, 1000.0});
        check(near(west.headingDeg, -90.0, 0.05), "flying west: heading -90");
        const HeadingPitchRoll climb = face({10.0, 20.0, 0.0}, {10.0, 20.1, 11000.0});
        check(climb.pitchDeg > 40.0 && climb.pitchDeg < 50.0, "climbing at ~45 degrees: " + num(climb.pitchDeg));
        const HeadingPitchRoll dive = face({10.0, 20.0, 11000.0}, {10.0, 20.1, 0.0});
        check(dive.pitchDeg < -40.0, "descending: negative pitch");
    }
    {
        auto parked = std::make_shared<SampledPositionProperty>();
        parked->addSampleCartographic(epoch, {10.0, 20.0, 0.0});
        parked->addSampleCartographic(epoch.addSeconds(100.0), {10.0, 20.0, 0.0});
        check(!VelocityOrientationProperty(parked).evaluate(epoch.addSeconds(50.0)), "no orientation without motion");
        check(!VelocityOrientationProperty(nullptr).evaluate(epoch), "no orientation without a position");
    }

    // headingPitchRollToEnu: forward is north at heading 0.
    {
        const glm::dvec3 forward(0.0, 1.0, 0.0);
        const glm::dvec3 f90 = headingPitchRollToEnu(90.0, 0.0, 0.0) * forward;
        check(glm::length(f90 - glm::dvec3(1, 0, 0)) < 1e-12, "heading 90 turns the nose east");
        const glm::dvec3 up = headingPitchRollToEnu(0.0, 30.0, 0.0) * forward;
        check(near(up.z, 0.5, 1e-12), "positive pitch raises the nose");
        const glm::dvec3 right = headingPitchRollToEnu(0.0, 0.0, 90.0) * glm::dvec3(1.0, 0.0, 0.0);
        check(glm::length(right - glm::dvec3(0, 0, -1)) < 1e-12, "positive roll lowers the right side");
    }

    // A CZML body quaternion that faces north, expressed for the model.
    {
        const glm::dvec3 ecef = vectormath::toEcef({0.0, 0.0, 0.0}); // ENU = E(0,1,0) N(0,0,1) U(1,0,0)
        const glm::dmat3 bodyToEcef(glm::dvec3(0, 0, 1), glm::dvec3(0, -1, 0), glm::dvec3(1, 0, 0)); // x forward = north
        const glm::dquat q = glm::quat_cast(bodyToEcef);
        const glm::dquat model = bodyQuaternionToEnu(q, ecef);
        check(glm::length(model * glm::dvec3(0, 1, 0) - glm::dvec3(0, 1, 0)) < 1e-9, "body facing north = model facing north");
        const glm::dquat east = bodyQuaternionToEnu(glm::quat_cast(glm::dmat3(glm::dvec3(0, 1, 0), glm::dvec3(0, 0, 1), glm::dvec3(1, 0, 0))), ecef);
        check(glm::length(east * glm::dvec3(0, 1, 0) - glm::dvec3(1, 0, 0)) < 1e-9, "body facing east = model facing east");
    }

    // Sampled quaternion property: slerp, hold, availability.
    {
        SampledQuaternionProperty q;
        q.addSample(epoch, glm::angleAxis(0.0, glm::dvec3(0, 0, 1)));
        q.addSample(epoch.addSeconds(10.0), glm::angleAxis(1.0, glm::dvec3(0, 0, 1)));
        const auto mid = q.evaluate(epoch.addSeconds(5.0));
        check(mid && near(glm::angle(*mid), 0.5, 1e-9), "slerp halves the angle");
        check(q.evaluate(epoch.addSeconds(-5.0)) && near(glm::angle(*q.evaluate(epoch.addSeconds(50.0))), 1.0, 1e-9), "quaternion hold");
        q.setExtrapolation(ExtrapolationType::None, ExtrapolationType::None);
        check(!q.evaluate(epoch.addSeconds(50.0)) && q.evaluate(epoch.addSeconds(10.0)), "quaternion extrapolation None");
    }
}

// ---- Solar ephemeris -------------------------------------------------------------------------

void testSolar() {
    // Equinoxes and solstices: declination about 0 / +-23.44 degrees.
    check(near(subsolarPoint(iso("2024-03-20T03:06:00Z")).latitudeDeg, 0.0, 0.1), "March equinox: declination ~0");
    check(near(subsolarPoint(iso("2024-06-20T20:51:00Z")).latitudeDeg, 23.44, 0.1), "June solstice: +23.4");
    check(near(subsolarPoint(iso("2024-12-21T09:21:00Z")).latitudeDeg, -23.44, 0.1), "December solstice: -23.4");
    // Solar noon at Greenwich is near 12:00 UTC (within the equation of time, about +-16 min = 4 degrees).
    for (const char* day : {"2024-01-15T12:00:00Z", "2024-04-15T12:00:00Z", "2024-07-15T12:00:00Z", "2024-11-03T12:00:00Z"}) {
        const SubsolarPoint p = subsolarPoint(iso(day));
        check(std::abs(p.longitudeDeg) < 4.2, std::string("subsolar longitude near 0 at 12:00 UTC ") + day + ": " + num(p.longitudeDeg));
    }
    // Known: 2024-02-11 12:00 UTC the equation of time is about -14m10s, so the sun is ~3.5 degrees east of Greenwich.
    check(near(subsolarPoint(iso("2024-02-11T12:00:00Z")).longitudeDeg, 3.5, 0.3),
          "equation of time in February: " + num(subsolarPoint(iso("2024-02-11T12:00:00Z")).longitudeDeg));
    // The sun moves 15 degrees west per hour.
    const double lon1 = subsolarPoint(iso("2024-05-01T06:00:00Z")).longitudeDeg;
    const double lon2 = subsolarPoint(iso("2024-05-01T07:00:00Z")).longitudeDeg;
    check(near(std::remainder(lon1 - lon2, 360.0), 15.0, 0.05), "the sub-solar point moves 15 degrees per hour");
    const glm::dvec3 d = sunDirectionEcef(iso("2024-05-01T06:00:00Z"));
    check(near(glm::length(d), 1.0, 1e-12), "unit vector");
    check(greenwichSiderealTimeRadians(iso("2000-01-01T12:00:00Z")) > 4.8 && greenwichSiderealTimeRadians(iso("2000-01-01T12:00:00Z")) < 4.9,
          "GMST at J2000 is 18.697 h = 4.894 rad");
}

// ---- CZML ---------------------------------------------------------------------------------------

std::string readFile(const std::string& path) {
    std::ifstream in(path);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

const Entity* find(const VectorLoadResult& r, const std::string& id) {
    for (const Entity& e : r.entities) {
        if (e.id == id) {
            return &e;
        }
    }
    return nullptr;
}

void testCzml(const std::string& dataDir) {
    const std::string text = R"([
      {"id": "document", "name": "dynamic", "version": "1.0",
       "clock": {"interval": "2024-06-01T00:00:00Z/2024-06-01T01:00:00Z", "currentTime": "2024-06-01T00:10:00Z",
                 "multiplier": 120, "range": "LOOP_STOP", "step": "SYSTEM_CLOCK_MULTIPLIER"}},
      {"id": "plane", "name": "Plane", "availability": "2024-06-01T00:00:00Z/2024-06-01T01:00:00Z",
       "position": {"epoch": "2024-06-01T00:00:00Z", "interpolationAlgorithm": "LAGRANGE", "interpolationDegree": 3,
                    "forwardExtrapolationType": "HOLD",
                    "cartographicDegrees": [0, 10.0, 20.0, 1000.0,  600, 10.5, 20.0, 1500.0,  1200, 11.0, 20.5, 2000.0,
                                            1800, 11.5, 21.0, 1500.0, 2400, 12.0, 21.0, 1000.0]},
       "orientation": {"velocityReference": "#plane/position"},
       "path": {"leadTime": 300, "trailTime": 900, "width": 4, "resolution": 30,
                "material": {"polylineGlow": {"color": {"rgba": [0, 255, 0, 255]}, "glowPower": 0.2}}},
       "model": {"gltf": "plane.glb", "scale": 2}},
      {"id": "sat", "name": "Sat",
       "position": {"epoch": "2024-06-01T00:00:00Z", "interpolationAlgorithm": "HERMITE", "interpolationDegree": 3,
                    "referenceFrame": "FIXED",
                    "cartesianVelocity": [0, 7000000, 0, 0, 0, 7500, 0,   60, 7000000, 450000, 0, 0, 7500, 0]}},
      {"id": "isotimes", "position": {"cartographicDegrees": ["2024-06-01T00:00:00Z", 1, 2, 3, "2024-06-01T00:01:00Z", 2, 3, 4]}},
      {"id": "oriented", "position": {"cartographicDegrees": [5, 5, 0]},
       "orientation": {"epoch": "2024-06-01T00:00:00Z", "unitQuaternion": [0, 0, 0, 0, 1, 10, 0, 0, 0.7071067811865476, 0.7071067811865476]}},
      {"id": "constantOrientation", "position": {"cartographicDegrees": [5, 5, 0]}, "orientation": {"unitQuaternion": [0, 0, 0, 1]}}
    ])";
    const VectorLoadResult r = loadCzml(text, {});
    check(r.ok(), "time-dynamic czml parses");
    check(r.clock.has_value(), "document clock is read");
    if (r.clock) {
        const ClockSettings& c = *r.clock;
        check(c.startTime == iso("2024-06-01T00:00:00Z") && c.stopTime == iso("2024-06-01T01:00:00Z"), "clock interval");
        check(c.currentTime == iso("2024-06-01T00:10:00Z") && near(c.multiplier, 120.0) && c.range == ClockRange::LoopStop &&
                  c.shouldAnimate,
              "clock current time, multiplier, range");
    }

    const Entity* plane = find(r, "plane");
    check(plane && plane->positionProperty, "sampled position becomes a property");
    if (plane && plane->positionProperty) {
        check(plane->availabilityIntervals.size() == 1 && !plane->availabilityIntervals.contains(iso("2024-06-01T01:30:00Z")) &&
                  plane->availabilityIntervals.contains(iso("2024-06-01T00:15:00Z")) &&
                  plane->availability == "2024-06-01T00:00:00Z/2024-06-01T01:00:00Z",
              "availability interval");
        const JulianDate t0 = iso("2024-06-01T00:00:00Z");
        const auto p = plane->positionProperty->evaluateCartographic(t0.addSeconds(600.0));
        check(p && near(p->lonDeg, 10.5, 1e-6) && near(p->heightMeters, 1500.0, 1e-3), "evaluates at a sample");
        const auto mid = plane->positionProperty->evaluateCartographic(t0.addSeconds(300.0));
        check(mid && mid->lonDeg > 10.2 && mid->lonDeg < 10.3 && mid->heightMeters > 1200.0 && mid->heightMeters < 1300.0,
              "interpolates between samples (Lagrange, degree 3)");
        check(plane->positionProperty->algorithm() == InterpolationAlgorithm::Lagrange && plane->positionProperty->degree() == 3,
              "interpolation settings");
        check(!plane->positionProperty->evaluateEcef(t0.addSeconds(-10.0)), "backward extrapolation defaults to NONE");
        check(plane->positionProperty->evaluateEcef(t0.addSeconds(3000.0)).has_value(), "forwardExtrapolationType HOLD");
        check(near(plane->position.value.lonDeg, 10.0) && plane->position.samples.size() == 5 && near(plane->position.samples[1].seconds, 600.0),
              "legacy samples and first position are kept");
        check(plane->orientation && plane->orientation->source == OrientationGraphics::Source::VelocityReference, "velocityReference");
        check(plane->path && near(*plane->path->leadTimeSeconds, 300.0) && near(*plane->path->trailTimeSeconds, 900.0) &&
                  plane->path->widthPixels == 4.0f && plane->path->style == LineStyle::Glow && near(plane->path->resolutionSeconds, 30.0) &&
                  plane->path->color.g == 1.0f && plane->path->color.r == 0.0f,
              "path lead / trail / width / glow / colour");
        check(plane->model && plane->model->uri == "plane.glb", "model kept");
    }
    check(r.warnings.empty(), "no warnings for supported time-dynamic content" +
                                  std::string(r.warnings.empty() ? "" : ": " + r.warnings.front()));

    const Entity* sat = find(r, "sat");
    check(sat && sat->positionProperty && sat->positionProperty->algorithm() == InterpolationAlgorithm::Hermite, "cartesianVelocity + HERMITE");
    if (sat && sat->positionProperty) {
        const JulianDate t0 = iso("2024-06-01T00:00:00Z");
        const auto mid = sat->positionProperty->evaluateEcef(t0.addSeconds(30.0));
        // Cubic Hermite through (7e6,0,0) v(0,7500,0) and (7e6,450000,0) v(0,7500,0): a straight line.
        check(mid && near(mid->y, 225000.0, 1e-3) && near(mid->x, 7000000.0, 1e-3), "Hermite uses the sample velocities");
        const auto v = sat->positionProperty->velocityEcef(t0.addSeconds(30.0));
        check(v && near(v->y, 7500.0, 1e-3), "velocity from the samples");
    }

    const Entity* isotimes = find(r, "isotimes");
    check(isotimes && isotimes->positionProperty && isotimes->positionProperty->size() == 2 &&
              isotimes->positionProperty->firstTime() == iso("2024-06-01T00:00:00Z") &&
              isotimes->positionProperty->lastTime() == iso("2024-06-01T00:01:00Z"),
          "positions tagged with ISO 8601 strings");

    const Entity* oriented = find(r, "oriented");
    check(oriented && oriented->orientation && oriented->orientation->source == OrientationGraphics::Source::Sampled &&
              oriented->orientation->sampled && oriented->orientation->sampled->size() == 2 && !oriented->positionProperty,
          "unitQuaternion samples (static position)");
    if (oriented && oriented->orientation && oriented->orientation->sampled) {
        const auto q = oriented->orientation->sampled->evaluate(iso("2024-06-01T00:00:05Z"));
        check(q && near(glm::angle(*q), 3.14159265358979323846 / 4.0, 1e-6), "quaternion halfway (45 deg turn)");
    }
    const Entity* constant = find(r, "constantOrientation");
    check(constant && constant->orientation && constant->orientation->sampled && constant->orientation->sampled->size() == 1,
          "constant unitQuaternion");

    // The shipped sample files.
    for (const char* file : {"aircraft.czml", "satellite.czml"}) {
        const VectorLoadResult sample = loadCzml(readFile(dataDir + "/" + file), {});
        check(sample.ok() && sample.clock && !sample.entities.empty(), std::string(file) + " loads with a clock");
        bool dynamic = false;
        for (const Entity& e : sample.entities) {
            dynamic |= e.positionProperty != nullptr;
        }
        check(dynamic, std::string(file) + " has a time-dynamic entity");
        for (const std::string& w : sample.warnings) {
            check(false, std::string(file) + " warning: " + w);
        }
    }
    const VectorLoadResult aircraft = loadCzml(readFile(dataDir + "/aircraft.czml"), {});
    if (const Entity* a = find(aircraft, "aircraft"); a && a->positionProperty && aircraft.clock) {
        const JulianDate start = aircraft.clock->startTime;
        const auto p0 = a->positionProperty->evaluateCartographic(start);
        const auto p1 = a->positionProperty->evaluateCartographic(start.addSeconds(aircraft.clock->stopTime.secondsDifference(start)));
        check(p0 && p1 && std::abs(p0->latDeg - 37.62) < 0.1 && std::abs(p1->latDeg - 33.94) < 0.1, "aircraft flies SFO to LAX");
        check(a->orientation && a->path && a->path->show, "aircraft: orientation and path");
    }
    const VectorLoadResult satellite = loadCzml(readFile(dataDir + "/satellite.czml"), {});
    if (const Entity* s = find(satellite, "satellite"); s && s->positionProperty) {
        // A circular orbit: the radius stays constant under Lagrange interpolation between samples.
        double lo = 1e30, hi = 0.0;
        const JulianDate start = satellite.clock->startTime;
        for (double t = 0.0; t < 5400.0; t += 17.3) {
            const auto p = s->positionProperty->evaluateEcef(start.addSeconds(t));
            if (p) {
                const double r2 = glm::length(*p);
                lo = std::min(lo, r2);
                hi = std::max(hi, r2);
            }
        }
        check(hi - lo < 50.0 && lo > 6.7e6, "satellite stays on its orbit between samples: spread " + num(hi - lo) + " m");
    }
}

// ---- Viewer API: clock and tracked entity ---------------------------------------------------

class StubWindow final : public Window {
public:
    NativeWindowHandle nativeHandle() const override {
        static int dummy = 0;
        return {NativeWindowHandle::Kind::Default, &dummy, nullptr};
    }
    WindowSize size() const override { return {800, 600, 800, 600}; }
    bool pumpEvents(InputController&) override { return true; }
};

void testViewerApi() {
    GlobeViewerConfig config;
    config.hardware.rendererType = bgfx::RendererType::Noop;
    GlobeViewer viewer(config, std::make_shared<StubWindow>());

    check(!viewer.clockSettings().shouldAnimate && viewer.clockSettings().multiplier == 1.0, "the clock starts paused");
    const JulianDate t = iso("2024-06-01T00:00:00Z");
    viewer.setCurrentTime(t);
    viewer.setClockMultiplier(-30.0);
    viewer.setClockRange(ClockRange::Clamped);
    viewer.setShouldAnimate(true);
    ClockSettings s = viewer.clockSettings();
    check(s.currentTime == t && s.multiplier == -30.0 && s.range == ClockRange::Clamped && s.shouldAnimate, "viewer clock setters");
    s.startTime = t.addSeconds(-100.0);
    s.stopTime = t.addSeconds(100.0);
    viewer.setClockSettings(s);
    viewer.clock().tick(1.0);
    check(viewer.currentTime() == t.addSeconds(-30.0), "viewer.clock().tick");

    // From several threads at once.
    std::atomic<bool> go{true};
    std::thread other([&] {
        for (int i = 0; i < 5000; ++i) {
            viewer.setClockMultiplier(i % 7);
            (void)viewer.clockSettings();
            viewer.setTrackedEntity(i % 2 ? "a" : "b");
        }
        go = false;
    });
    while (go.load()) {
        (void)viewer.currentTime();
        (void)viewer.trackedEntity();
    }
    other.join();
    viewer.setTrackedEntity("");
    check(viewer.trackedEntity().empty(), "tracked entity can be cleared");
    viewer.setTrackedEntity("layer/plane");
    check(viewer.trackedEntity() == "layer/plane", "tracked entity is recorded");

    // A CZML source sets the clock; applyClock = false leaves it.
    VectorSource source;
    source.format = VectorFormat::Czml;
    source.layerId = "flights";
    source.text = R"([{"id":"document","clock":{"interval":"2030-01-01T00:00:00Z/2030-01-02T00:00:00Z","multiplier":10,"range":"CLAMPED"}},
                       {"id":"p","position":{"epoch":"2030-01-01T00:00:00Z","cartographicDegrees":[0,1,2,3, 100,2,3,4]}}])";
    source.applyClock = false;
    const VectorSourceResult kept = viewer.addVectorSource(source);
    check(kept.ok() && kept.clock && viewer.currentTime() == t.addSeconds(-30.0), "applyClock=false leaves the clock alone");
    source.applyClock = true;
    const VectorSourceResult applied = viewer.addVectorSource(source);
    check(applied.ok() && viewer.currentTime() == iso("2030-01-01T00:00:00Z") && viewer.clockSettings().multiplier == 10.0 &&
              viewer.clockSettings().range == ClockRange::Clamped && viewer.clockSettings().shouldAnimate,
          "loading CZML sets the viewer's clock");
    check(viewer.entities().findEntity("flights/p") && viewer.entities().findEntity("flights/p")->positionProperty,
          "entity is in the manager with its time-dynamic position");
    check(!viewer.entities().findEntity("flights/nope"), "findEntity of an unknown id");

    LightingSettings lighting;
    lighting.sunFromClock = true;
    check(viewer.setLighting(lighting) && viewer.config().lighting.sunFromClock, "sunFromClock setting");
}

// ---- Tracked camera ---------------------------------------------------------------------------

void testTrackedCamera() {
    GlobeCamera camera;
    camera.setTarget(10.0, 20.0, 0.0, 5000.0, 30.0, -40.0);
    const glm::dvec3 start = vectormath::toEcef({10.0, 20.0, 3000.0});
    camera.beginTracking(start, 0.0);
    check(camera.isTracking() && !camera.isFlying(), "tracking begins at once with a zero-second flight");
    GlobeCamera::View v = camera.getView();
    check(near(v.longitudeDeg, 10.0, 1e-9) && near(v.latitudeDeg, 20.0, 1e-9) && near(v.targetHeightMeters, 3000.0, 1e-6) &&
              near(v.distanceMeters, 5000.0, 1e-6) && near(v.headingDeg, 30.0, 1e-6) && near(v.pitchDeg, -40.0, 1e-6),
          "camera is on the target, orbit kept");
    const glm::dvec3 offset0 = camera.getPositionEcef() - start;
    const glm::dvec3 localOffset0 = glm::transpose(enuBasisAt(start)) * offset0;

    // The target moves 500 km along the surface; the camera keeps its place in the target's ENU frame.
    glm::dvec3 target = start;
    for (int i = 1; i <= 50; ++i) {
        target = vectormath::toEcef({10.0 + 0.09 * i, 20.0 + 0.04 * i, 3000.0 + 20.0 * i});
        camera.updateTracking(target);
        camera.update(0.016);
    }
    v = camera.getView();
    check(near(v.longitudeDeg, 14.5, 1e-9) && near(v.latitudeDeg, 22.0, 1e-9), "look-at point follows the target");
    check(near(v.distanceMeters, 5000.0, 1e-3) && near(v.headingDeg, 30.0, 1e-6) && near(v.pitchDeg, -40.0, 1e-6),
          "distance, heading and pitch are kept");
    const glm::dvec3 localOffset = glm::transpose(enuBasisAt(target)) * (camera.getPositionEcef() - target);
    check(glm::length(localOffset - localOffset0) < 1e-3, "the camera sits at the same ENU offset from the target: " +
                                                              num(glm::length(localOffset - localOffset0)));
    // Looking at it.
    const glm::dvec3 toTarget = glm::normalize(target - camera.getPositionEcef());
    check(glm::dot(toTarget, camera.getForwardEcef()) > 1.0 - 1e-9, "the camera looks at the target");

    // Orbit and zoom still work, around the target.
    camera.orbit(std::nullopt, 0.3, 0.1);
    check(glm::length(camera.getPositionEcef() + camera.getForwardEcef() * camera.getDistanceMeters() - target) < 1e-3,
          "orbiting keeps the target as the look-at point");
    camera.orbit(vectormath::toEcef({0.0, 0.0, 0.0}), 0.3, 0.0); // a different pivot is ignored
    check(glm::length(camera.getPositionEcef() + camera.getForwardEcef() * camera.getDistanceMeters() - target) < 1e-3,
          "orbit around another pivot is redirected to the target");
    const double d0 = camera.getDistanceMeters();
    camera.zoom(vectormath::toEcef({0.0, 0.0, 0.0}), 0.5);
    check(near(camera.getDistanceMeters(), d0 * 0.5, 1e-6) &&
              glm::length(camera.getPositionEcef() + camera.getForwardEcef() * camera.getDistanceMeters() - target) < 1e-3,
          "zoom works toward the target");
    const double headingBefore = camera.getView().headingDeg;
    camera.updateTracking(target);
    check(near(camera.getView().headingDeg, headingBefore, 1e-9), "the user's orbit survives the next tracking update");
    camera.look(0.2, 0.0);
    check(glm::length(camera.getPositionEcef() + camera.getForwardEcef() * camera.getDistanceMeters() - target) < 1e-3,
          "looking about orbits the target while tracking");
    const GlobeCamera::View beforePan = camera.getView();
    camera.panGround(0.1, 0.1);
    camera.rotateAboutGlobe(glm::dvec3(0, 0, 1), 0.5);
    const GlobeCamera::View afterPan = camera.getView();
    check(near(beforePan.longitudeDeg, afterPan.longitudeDeg, 1e-12) && near(beforePan.latitudeDeg, afterPan.latitudeDeg, 1e-12),
          "panning and spinning the globe are off while tracking");

    // A flight to a moving target ends exactly on it.
    camera.endTracking();
    check(!camera.isTracking(), "endTracking");
    camera.panGround(0.001, 0.0);
    GlobeCamera far;
    far.setTarget(-100.0, 40.0, 0.0, 10000.0, 0.0, -45.0);
    glm::dvec3 moving = vectormath::toEcef({10.0, 20.0, 5000.0});
    far.beginTracking(moving, 2.0);
    check(far.isTracking() && far.isFlying(), "a flight over to the target begins");
    for (int i = 0; i < 200; ++i) {
        moving = vectormath::toEcef({10.0 + 0.001 * i, 20.0, 5000.0});
        far.updateTracking(moving);
        far.update(0.02);
    }
    check(!far.isFlying(), "the flight finishes");
    const auto atTarget = vectormath::fromEcef(moving);
    check(near(far.getTargetLongitudeDeg(), atTarget.lonDeg, 1e-6) && near(far.getTargetLatitudeDeg(), atTarget.latDeg, 1e-6),
          "...exactly on the moving target");
    far.updateTracking(vectormath::toEcef({11.0, 20.0, 5000.0}));
    check(near(far.getTargetLongitudeDeg(), 11.0, 1e-9), "then follows it frame by frame");
}

} // namespace

int main(int argc, char** argv) {
    const std::string dataDir = argc > 1 ? argv[1] : "tests/data";
    testJulianDate();
    testClock();
    testInterpolation();
    testOrientation();
    testSolar();
    testCzml(dataDir);
    testViewerApi();
    testTrackedCamera();

    if (failures == 0) {
        std::printf("time-dynamic-test: all checks passed\n");
        return 0;
    }
    std::fprintf(stderr, "time-dynamic-test: %d check(s) failed\n", failures);
    return 1;
}
