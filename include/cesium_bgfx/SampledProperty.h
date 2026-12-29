#pragma once

#include <cesium_bgfx/JulianDate.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <vector>

namespace cesium_bgfx {

enum class InterpolationAlgorithm {
    Linear,
    // Polynomial through degree+1 neighbouring samples.
    Lagrange,
    // Piecewise polynomial through value *and* derivative of (degree+1)/2
    // neighbouring samples (degree 3 = cubic Hermite spline between two
    // samples). Samples without a derivative get one estimated from their
    // neighbours.
    Hermite,
};

// What a property returns outside the time range of its samples.
enum class ExtrapolationType {
    None,        // nothing (std::nullopt)
    Hold,        // the first / last sample
    Extrapolate, // continue the interpolating polynomial
};

namespace detail {

// Where a time falls relative to sorted sample times.
struct Bracket {
    enum class Kind { Inside, Before, After, Outside } kind = Kind::Outside;
    size_t index = 0; // Inside: samples[index] <= x < samples[index + 1]
};

inline Bracket locate(const std::vector<double>& times, double x, ExtrapolationType before, double beforeDuration,
                      ExtrapolationType after, double afterDuration) noexcept {
    Bracket b;
    const size_t n = times.size();
    if (n == 0) {
        return b;
    }
    if (x < times.front()) {
        if (before != ExtrapolationType::None && times.front() - x <= beforeDuration) {
            b.kind = Bracket::Kind::Before;
        }
        return b;
    }
    if (x > times.back()) {
        if (after != ExtrapolationType::None && x - times.back() <= afterDuration) {
            b.kind = Bracket::Kind::After;
        }
        return b;
    }
    b.kind = Bracket::Kind::Inside;
    const auto it = std::upper_bound(times.begin(), times.end(), x);
    size_t i = static_cast<size_t>(it - times.begin());
    i = i == 0 ? 0 : i - 1;
    b.index = n >= 2 ? std::min(i, n - 2) : 0;
    return b;
}

} // namespace detail

// A value sampled at times and interpolated between them, in double
// precision. T needs +, - and * double (double, glm::dvec2/3/4, ...).
//
// Evaluating never allocates (fixed-size scratch on the stack), so it is safe
// for the render loop. Editing is not thread-safe: build it, then share it
// read-only (e.g. as shared_ptr<const SampledProperty<T>>).
template <typename T>
class SampledProperty {
public:
    // Hermite / Lagrange use at most this many samples.
    static constexpr int kMaxDegree = 15;

    void setInterpolation(InterpolationAlgorithm algorithm, int degree = 1) noexcept {
        _algorithm = algorithm;
        _degree = std::clamp(degree, 1, kMaxDegree);
    }
    InterpolationAlgorithm algorithm() const noexcept { return _algorithm; }
    int degree() const noexcept { return _degree; }

    void setExtrapolation(ExtrapolationType before, ExtrapolationType after) noexcept {
        _before = before;
        _after = after;
    }
    ExtrapolationType extrapolationBefore() const noexcept { return _before; }
    ExtrapolationType extrapolationAfter() const noexcept { return _after; }
    // How far (seconds) past the first / last sample extrapolation applies.
    void setExtrapolationDuration(double before, double after) noexcept {
        _beforeDuration = before;
        _afterDuration = after;
    }

    // The property has no value outside these intervals (empty = always).
    void setAvailability(TimeIntervalCollection availability) { _availability = std::move(availability); }
    const TimeIntervalCollection& availability() const noexcept { return _availability; }

    // Adds a sample (a sample at an existing time is replaced).
    void addSample(const JulianDate& time, const T& value) { insert(time, value, T{}, false); }
    void addSample(const JulianDate& time, const T& value, const T& derivative) { insert(time, value, derivative, true); }
    void clear() noexcept {
        _times.clear();
        _values.clear();
        _derivatives.clear();
        _hasDerivative.clear();
    }

    size_t size() const noexcept { return _times.size(); }
    bool empty() const noexcept { return _times.empty(); }
    JulianDate firstTime() const noexcept { return _epoch.addSeconds(_times.front()); }
    JulianDate lastTime() const noexcept { return _epoch.addSeconds(_times.back()); }
    const JulianDate& epoch() const noexcept { return _epoch; }
    // Seconds after epoch() of each sample, and the samples themselves.
    const std::vector<double>& times() const noexcept { return _times; }
    const std::vector<T>& values() const noexcept { return _values; }

    // The interpolated value, or nothing if the time is outside the
    // availability or outside the samples without extrapolation.
    std::optional<T> evaluate(const JulianDate& time) const noexcept {
        if (_times.empty() || !_availability.isAvailableAt(time)) {
            return std::nullopt;
        }
        return evaluateSeconds(time.secondsDifference(_epoch));
    }

    // Same, with the time as seconds after epoch() (no availability check).
    std::optional<T> evaluateSeconds(double x) const noexcept {
        const size_t n = _times.size();
        if (n == 0) {
            return std::nullopt;
        }
        const detail::Bracket b = detail::locate(_times, x, _before, _beforeDuration, _after, _afterDuration);
        switch (b.kind) {
        case detail::Bracket::Kind::Outside:
            return std::nullopt;
        case detail::Bracket::Kind::Before:
            return _before == ExtrapolationType::Hold || n == 1 ? _values.front() : interpolate(x, 0);
        case detail::Bracket::Kind::After:
            return _after == ExtrapolationType::Hold || n == 1 ? _values.back() : interpolate(x, n - 2);
        case detail::Bracket::Kind::Inside:
            return n == 1 ? _values.front() : interpolate(x, b.index);
        }
        return std::nullopt;
    }

    // d(value)/d(time) per second, by central difference of the interpolant
    // (one-sided at the ends of the valid range).
    std::optional<T> derivative(const JulianDate& time, double step = 0.5) const noexcept {
        const std::optional<T> mid = evaluate(time);
        if (!mid) {
            return std::nullopt;
        }
        const std::optional<T> a = evaluate(time.addSeconds(-step));
        const std::optional<T> b = evaluate(time.addSeconds(step));
        if (a && b) {
            return (*b - *a) * (1.0 / (2.0 * step));
        }
        if (b) {
            return (*b - *mid) * (1.0 / step);
        }
        if (a) {
            return (*mid - *a) * (1.0 / step);
        }
        return std::nullopt;
    }

private:
    void insert(const JulianDate& time, const T& value, const T& derivative, bool hasDerivative) {
        if (_times.empty()) {
            _epoch = time;
        }
        const double x = time.secondsDifference(_epoch);
        const auto it = std::lower_bound(_times.begin(), _times.end(), x);
        const size_t i = static_cast<size_t>(it - _times.begin());
        if (it != _times.end() && *it == x) {
            _values[i] = value;
            _derivatives[i] = derivative;
            _hasDerivative[i] = hasDerivative;
            return;
        }
        _times.insert(it, x);
        _values.insert(_values.begin() + static_cast<std::ptrdiff_t>(i), value);
        _derivatives.insert(_derivatives.begin() + static_cast<std::ptrdiff_t>(i), derivative);
        _hasDerivative.insert(_hasDerivative.begin() + static_cast<std::ptrdiff_t>(i), hasDerivative);
    }

    // Derivative stored with, or estimated from the neighbours of, sample k
    // (second-order three-point formulas, valid for uneven spacing too).
    T derivativeAt(size_t k) const noexcept {
        if (_hasDerivative[k]) {
            return _derivatives[k];
        }
        const size_t n = _times.size();
        if (n < 2) {
            return T{};
        }
        if (n == 2) {
            return (_values[1] - _values[0]) * (1.0 / (_times[1] - _times[0]));
        }
        if (k == 0 || k == n - 1) {
            // One-sided, using the two samples inward.
            const size_t a = k == 0 ? 0 : n - 1;
            const size_t b = k == 0 ? 1 : n - 2;
            const size_t c = k == 0 ? 2 : n - 3;
            const double h1 = _times[b] - _times[a]; // signed: negative at the far end
            const double h2 = _times[c] - _times[b];
            return _values[a] * (-(2.0 * h1 + h2) / (h1 * (h1 + h2))) + _values[b] * ((h1 + h2) / (h1 * h2)) +
                   _values[c] * (-h1 / (h2 * (h1 + h2)));
        }
        const double h1 = _times[k] - _times[k - 1];
        const double h2 = _times[k + 1] - _times[k];
        return _values[k - 1] * (-h2 / (h1 * (h1 + h2))) + _values[k] * ((h2 - h1) / (h1 * h2)) +
               _values[k + 1] * (h1 / (h2 * (h1 + h2)));
    }

    // `i` brackets x (or is the end segment when extrapolating).
    T interpolate(double x, size_t i) const noexcept {
        const size_t n = _times.size();
        switch (_algorithm) {
        case InterpolationAlgorithm::Linear:
            return linear(x, i);
        case InterpolationAlgorithm::Lagrange: {
            const size_t degree = std::min<size_t>(static_cast<size_t>(_degree), n - 1);
            if (degree <= 1) {
                return linear(x, i);
            }
            const size_t count = degree + 1;
            const std::ptrdiff_t first = std::clamp<std::ptrdiff_t>(
                static_cast<std::ptrdiff_t>(i) - static_cast<std::ptrdiff_t>(count / 2) + 1, 0,
                static_cast<std::ptrdiff_t>(n - count));
            return lagrange(x, static_cast<size_t>(first), count);
        }
        case InterpolationAlgorithm::Hermite: {
            const size_t samples = std::min<size_t>(std::max<size_t>(2, static_cast<size_t>(_degree + 1) / 2), n);
            const std::ptrdiff_t first = std::clamp<std::ptrdiff_t>(
                static_cast<std::ptrdiff_t>(i) - static_cast<std::ptrdiff_t>(samples / 2) + 1, 0,
                static_cast<std::ptrdiff_t>(n - samples));
            return hermite(x, static_cast<size_t>(first), samples);
        }
        }
        return _values[i];
    }

    T linear(double x, size_t i) const noexcept {
        const double t0 = _times[i], t1 = _times[i + 1];
        const double f = (x - t0) / (t1 - t0);
        return _values[i] + (_values[i + 1] - _values[i]) * f;
    }

    T lagrange(double x, size_t first, size_t count) const noexcept {
        T sum{};
        for (size_t j = 0; j < count; ++j) {
            double w = 1.0;
            const double tj = _times[first + j];
            for (size_t m = 0; m < count; ++m) {
                if (m != j) {
                    const double tm = _times[first + m];
                    w *= (x - tm) / (tj - tm);
                }
            }
            sum = sum + _values[first + j] * w;
        }
        return sum;
    }

    // Newton form on doubled nodes (value and derivative at each sample).
    T hermite(double x, size_t first, size_t samples) const noexcept {
        constexpr size_t kMaxNodes = static_cast<size_t>(kMaxDegree + 1) * 2;
        std::array<double, kMaxNodes> z;
        std::array<T, kMaxNodes> q;
        const size_t nodes = samples * 2;
        for (size_t k = 0; k < samples; ++k) {
            z[2 * k] = z[2 * k + 1] = _times[first + k];
            q[2 * k] = q[2 * k + 1] = _values[first + k];
        }
        for (size_t i = nodes - 1; i >= 1; --i) {
            if (z[i] == z[i - 1]) {
                q[i] = derivativeAt(first + i / 2);
            } else {
                q[i] = (q[i] - q[i - 1]) * (1.0 / (z[i] - z[i - 1]));
            }
        }
        for (size_t j = 2; j < nodes; ++j) {
            for (size_t i = nodes - 1; i >= j; --i) {
                q[i] = (q[i] - q[i - 1]) * (1.0 / (z[i] - z[i - j]));
            }
        }
        T result = q[nodes - 1];
        for (size_t k = nodes - 1; k-- > 0;) {
            result = result * (x - z[k]) + q[k];
        }
        return result;
    }

    InterpolationAlgorithm _algorithm = InterpolationAlgorithm::Linear;
    int _degree = 1;
    ExtrapolationType _before = ExtrapolationType::Hold;
    ExtrapolationType _after = ExtrapolationType::Hold;
    double _beforeDuration = std::numeric_limits<double>::infinity();
    double _afterDuration = std::numeric_limits<double>::infinity();
    TimeIntervalCollection _availability;
    JulianDate _epoch;
    std::vector<double> _times; // seconds after _epoch
    std::vector<T> _values;
    std::vector<T> _derivatives;
    std::vector<bool> _hasDerivative;
};

} // namespace cesium_bgfx
