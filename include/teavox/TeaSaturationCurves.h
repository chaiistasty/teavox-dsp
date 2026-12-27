#pragma once
#include <cstddef>
#include <array>
#include <algorithm>
#include <cmath>
namespace tea {
// Original transfer curves. The tables integrate their linear interpolation,
// so the antiderivative and its derivative agree even across table cells.
inline float saturationCurve(float x, int style, float drive) {
    constexpr float pi = 3.14159265358979323846f;
    switch (style) {
    case 0:
        return std::tanh(x);
    case 1:
        return (std::tanh(x + .35f) - std::tanh(.35f)) / .8868515f;
    case 2:
        return x / std::sqrt(1 + x * x) + .09f * (1 - std::cos(std::clamp(x, -pi, pi)));
    case 3:
        return x / (1 + std::abs(x));
    case 4:
        return std::sin(std::clamp(x, -64.f, 64.f));
    case 5: {
        float steps = std::max(4.f, 128.f / drive);
        return std::round(std::clamp(x, -1.f, 1.f) * steps) / steps;
    }
    case 6:
        return .5f * x + .5f * std::abs(x);
    default:
        return x;
    }
}
inline double saturationPrimitive(double x, int style, float drive) {
    constexpr double pi = 3.14159265358979323846;
    const auto logCosh = [](double z) {
        double a = std::abs(z);
        return a + std::log1p(std::exp(-2 * a)) - 0.6931471805599453;
    };
    switch (style) {
    case 0:
        return logCosh(x);
    case 1:
        return (logCosh(x + .35) - x * std::tanh(.35)) / .8868515;
    case 2: {
        double u = std::clamp(x, -pi, pi);
        return std::sqrt(1 + x * x) - 1 + .09 * (u - std::sin(u) + 2 * (x - u));
    }
    case 3: {
        double a = std::abs(x);
        return a - std::log1p(a);
    }
    case 4: {
        double u = std::clamp(x, -64., 64.);
        return -std::cos(u) + (x - u) * std::sin(u);
    }
    case 5: {
        double steps = std::max(4., 128. / drive), a = std::min(1., std::abs(x)),
               q = std::floor(a * steps + .5);
        return q * a / steps - q * q / (2 * steps * steps) + (std::abs(x) - a) * q / steps;
    }
    case 6:
        return .25 * x * x + .25 * x * std::abs(x);
    default:
        return .5 * x * x;
    }
}
struct SaturationLookup {
    double integral;
    float value;
};
template <std::size_t N> struct SaturationCurveTable {
    std::array<double, N> integral{};
    std::array<float, N> value{};
    float low = 0, high = 0, step = 0, inverseStep = 0;
    double lowPrimitive = 0, highPrimitive = 0;
    void initialise(int style, float lo, float hi) {
        low = lo;
        high = hi;
        step = (hi - lo) / float(N - 1);
        inverseStep = 1.f / step;
        for (std::size_t i = 0; i < N; ++i) {
            value[i] = saturationCurve(lo + float(i) * step, style, 1);
            if (i)
                integral[i] = integral[i - 1] + .5 * step * (double(value[i - 1]) + value[i]);
        }
        lowPrimitive = saturationPrimitive(lo, style, 1);
        highPrimitive = saturationPrimitive(hi, style, 1);
    }
    template <bool needIntegral = true> SaturationLookup lookup(float x, int style) const {
        if (x < low)
            return {needIntegral ? saturationPrimitive(x, style, 1) - lowPrimitive : 0.,
                    saturationCurve(x, style, 1)};
        if (x > high)
            return {needIntegral ? integral[N - 1] + saturationPrimitive(x, style, 1) - highPrimitive
                                 : 0.,
                    saturationCurve(x, style, 1)};
        // Both production grids use a step of 1/64. Its reciprocal is exact.
        // The midpoint limit needs only the derivative of the integral.
        const float index = (x - low) * inverseStep;
        const auto i = static_cast<unsigned>(std::min(int(N) - 2, static_cast<int>(index)));
        const double d = double(x) - (double(low) + double(i) * step);
        const double slope = (double(value[i + 1]) - value[i]) * inverseStep;
        return {needIntegral ? integral[i] + d * (value[i] + .5 * d * slope) : 0.,
                float(value[i] + d * slope)};
    }
};
struct SaturationCurves {
    std::array<SaturationCurveTable<2049>, 4> rounded{};
    SaturationCurveTable<8193> fold{};
    SaturationCurves() {
        for (int style = 0; style < 4; ++style)
            rounded[static_cast<std::size_t>(style)].initialise(style, -16, 16);
        fold.initialise(4, -64, 64);
    }
    SaturationLookup lookup(float x, int style, float drive) const {
        if (style < 4)
            return rounded[static_cast<std::size_t>(style)].lookup(x, style);
        if (style == 4)
            return fold.lookup(x, style);
        return {saturationPrimitive(x, style, drive), saturationCurve(x, style, drive)};
    }
    float integrated(float x, float previous, int style, float drive) const {
        double difference = double(x) - previous;
        // Midpoint is the small-interval limit. On these smooth curves a 0.025-unit
        // interval has <3e-5 absolute integration error, avoiding duplicate table
        // work on slowly moving low bands. Hard corners keep exact integration.
        if (style < 5 && std::abs(difference) < .025) {
            const float midpoint = (x + previous) * .5f;
            return style == 4
                       ? fold.lookup<false>(midpoint, style).value
                       : rounded[static_cast<std::size_t>(style)].lookup<false>(midpoint, style).value;
        }
        if (style == 6 && x * previous >= 0)
            return saturationCurve((x + previous) * .5f, style, drive);
        if (style == 5) {
            float a = saturationCurve(x, style, drive), b = saturationCurve(previous, style, drive);
            if (a == b)
                return a;
        }
        if (difference == 0)
            return lookup(x, style, drive).value;
        return float((lookup(x, style, drive).integral - lookup(previous, style, drive).integral) /
                     difference);
    }
};
// Called only by prepare, before real-time processing. Shared fixed storage;
// construction uses no heap and the audio callback never enters this guard.
inline const SaturationCurves &saturationCurves() {
    static const SaturationCurves curves;
    return curves;
}
} // namespace tea
