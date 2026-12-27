#include <cstddef>
#include "TeaEQ.h"
#include <algorithm>
#include <cmath>
#include <limits>
namespace tea {
namespace {
constexpr double pi = 3.14159265358979323846;
double rate(double sr) noexcept {
    return std::isfinite(sr) ? std::clamp(sr, 8000., 384000.) : 48000.;
}
float bounded(float x, float low, float high, float fallback) noexcept {
    return std::isfinite(x) ? std::clamp(x, low, high) : fallback;
}
EqBandParameters sanitise(EqBandParameters p, double sr) noexcept {
    p.frequencyHz = bounded(p.frequencyHz, 20, float(std::min(20000., .49 * sr)), 1000);
    p.gainDb = bounded(p.gainDb, -24, 24, 0);
    p.q = bounded(p.q, .1f, 18, .7071f);
    p.type = std::clamp(p.type, 0, 6);
    return p;
}
} // namespace
TeaEQ::Coefficients TeaEQ::coefficients(const EqBandParameters &input, double sr) noexcept {
    const auto p = sanitise(input, sr);
    if (p.type == 6 || (p.type <= 2 && p.gainDb == 0))
        return {};
    const double w = 2 * pi * p.frequencyHz / sr, c = std::cos(w), alpha = std::sin(w) / (2 * p.q);
    const double A = std::pow(10., p.gainDb / 40.), s = 2 * std::sqrt(A) * alpha;
    double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
    switch (p.type) {
    case 0:
        b0 = 1 + alpha * A;
        b1 = -2 * c;
        b2 = 1 - alpha * A;
        a0 = 1 + alpha / A;
        a1 = -2 * c;
        a2 = 1 - alpha / A;
        break;
    case 1:
        b0 = A * ((A + 1) - (A - 1) * c + s);
        b1 = 2 * A * ((A - 1) - (A + 1) * c);
        b2 = A * ((A + 1) - (A - 1) * c - s);
        a0 = (A + 1) + (A - 1) * c + s;
        a1 = -2 * ((A - 1) + (A + 1) * c);
        a2 = (A + 1) + (A - 1) * c - s;
        break;
    case 2:
        b0 = A * ((A + 1) + (A - 1) * c + s);
        b1 = -2 * A * ((A - 1) + (A + 1) * c);
        b2 = A * ((A + 1) + (A - 1) * c - s);
        a0 = (A + 1) - (A - 1) * c + s;
        a1 = 2 * ((A - 1) - (A + 1) * c);
        a2 = (A + 1) - (A - 1) * c - s;
        break;
    case 3:
        b0 = (1 + c) / 2;
        b1 = -(1 + c);
        b2 = b0;
        a0 = 1 + alpha;
        a1 = -2 * c;
        a2 = 1 - alpha;
        break;
    case 4:
        b0 = (1 - c) / 2;
        b1 = 1 - c;
        b2 = b0;
        a0 = 1 + alpha;
        a1 = -2 * c;
        a2 = 1 - alpha;
        break;
    case 5:
        b0 = 1;
        b1 = -2 * c;
        b2 = 1;
        a0 = 1 + alpha;
        a1 = -2 * c;
        a2 = 1 - alpha;
        break;
    default:
        return {};
    }
    return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}
TeaEQ::IntegratorCoefficients TeaEQ::integratorCoefficients(const EqBandParameters &input,
                                                            double sr) noexcept {
    const auto p = sanitise(input, sr);
    const double A = std::pow(10., p.gainDb / 40.);
    IntegratorCoefficients c;
    c.g = std::tan(pi * p.frequencyHz / sr);
    c.k = 1 / p.q;
    // These output mixes have the same static RBJ response used by magnitudeAt.
    switch (p.type) {
    case 0:
        c.k /= A;
        c.m1 = c.k * (A * A - 1);
        break;
    case 1:
        c.g /= std::sqrt(A);
        c.m1 = c.k * (A - 1);
        c.m2 = A * A - 1;
        break;
    case 2:
        c.g *= std::sqrt(A);
        c.m0 = A * A;
        c.m1 = c.k * (1 - A) * A;
        c.m2 = 1 - A * A;
        break;
    case 3:
        c.m1 = -c.k;
        c.m2 = -1;
        break;
    case 4:
        c.m0 = 0;
        c.m2 = 1;
        break;
    case 5:
        c.m1 = -c.k;
        break;
    default:
        break;
    }
    return c;
}
void TeaEQ::prepare(double sr, int) {
    sampleRate_ = rate(sr);
    smoothing_ = 1 - std::exp(-1 / (.02 * sampleRate_));
    wetStep_ = float(1 / (.005 * sampleRate_));
    reset();
}
void TeaEQ::reset() {
    state_ = {};
    current_ = {};
    wet_ = 0;
    coefficientsMoving_ = true;
    for (std::size_t i = 0; i < 7; ++i)
        target_[i] = integratorCoefficients(parameters_.band[i], sampleRate_);
}
void TeaEQ::setParameters(const EqParameters &input) {
    parameters_.enabled = input.enabled;
    for (std::size_t i = 0; i < 7; ++i) {
        const auto next = sanitise(input.band[i], sampleRate_);
        const auto previous = parameters_.band[i];
        parameters_.band[i] = next;
        if (next.frequencyHz != previous.frequencyHz || next.gainDb != previous.gainDb ||
            next.q != previous.q || next.type != previous.type) {
            target_[i] = integratorCoefficients(next, sampleRate_);
            coefficientsMoving_ = true;
        }
    }
}
void TeaEQ::updateCoefficients() {
    if (!coefficientsMoving_)
        return;
    coefficientsMoving_ = false;
    const auto move = [&](double value, double target) {
        const double next = value + smoothing_ * (target - value);
        if (std::abs(value - target) < 1.e-14 || next == value)
            return target;
        coefficientsMoving_ = true;
        return next;
    };
    for (std::size_t i = 0; i < 7; ++i) {
        auto &c = current_[i];
        const auto &t = target_[i];
        c.g = move(c.g, t.g);
        c.k = move(c.k, t.k);
        c.m0 = move(c.m0, t.m0);
        c.m1 = move(c.m1, t.m1);
        c.m2 = move(c.m2, t.m2);
        c.inverse = 1 / (1 + c.g * (c.g + c.k));
    }
}
void TeaEQ::process(float *const *channels, int numChannels, int numSamples) {
    if (!channels || numChannels <= 0 || numSamples <= 0)
        return;
    const int count = std::min(2, numChannels);
    if (!parameters_.enabled && wet_ == 0) {
        state_ = {};
        for (int ch = 0; ch < count; ++ch)
            if (channels[ch])
                for (int i = 0; i < numSamples; ++i)
                    if (!std::isfinite(channels[ch][i]))
                        channels[ch][i] = 0;
        return;
    }
    for (int i = 0; i < numSamples; ++i) {
        if (!parameters_.enabled && wet_ == 0) {
            state_ = {};
            for (int ch = 0; ch < count; ++ch)
                if (channels[ch])
                    for (int remaining = i; remaining < numSamples; ++remaining)
                        if (!std::isfinite(channels[ch][remaining]))
                            channels[ch][remaining] = 0;
            return;
        }
        updateCoefficients();
        wet_ = parameters_.enabled ? std::min(1.f, wet_ + wetStep_) : std::max(0.f, wet_ - wetStep_);
        for (int ch = 0; ch < count; ++ch) {
            if (!channels[ch])
                continue;
            const float dry = std::isfinite(channels[ch][i]) ? channels[ch][i] : 0;
            double value = dry;
            for (std::size_t band = 0; band < 7; ++band) {
                const auto &c = current_[band];
                auto &s = state_[ch][band];
                // Solve the analogue state-variable loop using trapezoidal
                // integration. Smoothing positive g/k preserves a stable loop;
                // unlike direct-form coefficient ramps it never reinterprets
                // the history as products of unrelated old coefficients.
                const double v1 = c.inverse * (s.z1 + c.g * (value - s.z2));
                const double v2 = s.z2 + c.g * v1;
                s.z1 = 2 * v1 - s.z1;
                s.z2 = 2 * v2 - s.z2;
                const double y = c.m0 * value + c.m1 * v1 + c.m2 * v2;
                if (!std::isfinite(y) || !std::isfinite(s.z1) || !std::isfinite(s.z2)) {
                    s = {};
                    value = 0;
                } else {
                    value = y;
                    if (std::abs(s.z1) < 1.e-24)
                        s.z1 = 0;
                    if (std::abs(s.z2) < 1.e-24)
                        s.z2 = 0;
                }
            }
            const double output = dry + wet_ * (value - dry);
            channels[ch][i] =
                std::isfinite(output) && std::abs(output) <= std::numeric_limits<float>::max()
                    ? static_cast<float>(output)
                    : 0;
        }
    }
}
float TeaEQ::magnitudeAt(const EqParameters &p, double sr, double frequencyHz) noexcept {
    if (!p.enabled)
        return 1;
    sr = rate(sr);
    const double hz = std::isfinite(frequencyHz) ? std::clamp(frequencyHz, 0., sr * .5) : 1000.;
    const double w = 2 * pi * hz / sr, c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2 * w),
                 s2 = std::sin(2 * w);
    double magnitude = 1;
    for (const auto &band : p.band) {
        const auto c = coefficients(band, sr);
        if (c.b0 == 1 && c.b1 == 0 && c.b2 == 0 && c.a1 == 0 && c.a2 == 0)
            continue;
        const double nr = c.b0 + c.b1 * c1 + c.b2 * c2, ni = -c.b1 * s1 - c.b2 * s2;
        const double dr = 1 + c.a1 * c1 + c.a2 * c2, di = -c.a1 * s1 - c.a2 * s2;
        magnitude *= std::sqrt((nr * nr + ni * ni) / std::max(1.e-300, dr * dr + di * di));
    }
    return static_cast<float>(std::min(magnitude, double(std::numeric_limits<float>::max())));
}
} // namespace tea
