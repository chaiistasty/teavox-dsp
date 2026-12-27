#include <cstddef>
#include "TeaDSP.h"
#include "TeaSaturationCurves.h"
#include <algorithm>
#include <cmath>
namespace tea {
namespace {
constexpr float pi = 3.14159265358979323846f;
float finite(float x, float fallback = 0) {
    return std::isfinite(x) ? x : fallback;
}
float limit(float x, float lo, float hi, float fallback = 0) {
    return std::clamp(finite(x, fallback), lo, hi);
}
float audio(float x) {
    return limit(x, -32, 32);
}
float db(float x) {
    return 20 * std::log10(std::max(x, 1.e-9f));
}
float gain(float x) {
    return std::pow(10.f, x * .05f);
}
float coefficient(float ms, double sr) {
    return std::exp(-1.f / float(.001 * ms * sr));
}
float approach(float a, float b, float k) {
    return a + (b - a) * k;
}
float smooth(float a, float b, float k) {
    if (std::abs(a - b) < 1.e-4f)
        return b;
    const float next = approach(a, b, k);
    // At large parameter magnitudes the float ULP exceeds the smoothing delta.
    // Finish that sub-resolution tail rather than recalculating forever.
    return next == a ? b : next;
}
float flush(float x) {
    return std::abs(x) < 1.e-20f ? 0 : x;
}
// Bilinear/TPT complementary split. LP + (input-LP) is exactly the current
// input; unlike an exponential one-pole its LP reaches zero at Nyquist.
float splitCoefficient(float hz, double sr) {
    float g = std::tan(pi * hz / float(sr));
    return g / (1 + g);
}
float splitLow(float x, float &state, float g) {
    float v = (x - state) * g;
    float low = state + v;
    state = flush(low + v);
    return low;
}
int count(int channels) {
    return std::clamp(channels, 0, 8);
}
void bypass(float *const *data, int channels, int samples) {
    if (!data)
        return;
    for (int ch = 0; ch < count(channels); ++ch)
        if (data[ch])
            for (int i = 0; i < samples; ++i)
                data[ch][i] = audio(data[ch][i]);
}
float softOver(float level, float threshold, int knee) {
    float x = level - threshold, w = knee == 0 ? 0.f : (knee == 1 ? 6.f : 12.f);
    if (w == 0)
        return std::max(0.f, x);
    if (x <= -.5f * w)
        return 0;
    if (x >= .5f * w)
        return x;
    return (x + .5f * w) * (x + .5f * w) / (2 * w);
}
// Direct-form-II transposed Butterworth; coefficient updates do not allocate.
struct Biquad {
    float b0, b1, b2, a1, a2;
    explicit Biquad(const std::array<float, 5> &c) : b0(c[0]), b1(c[1]), b2(c[2]), a1(c[3]), a2(c[4]) {}
    std::array<float, 5> coefficients() const { return {b0, b1, b2, a1, a2}; }
    Biquad(float frequency, double sr, bool high) {
        float w = 2 * pi * frequency / float(sr), c = std::cos(w), a = std::sin(w) * .70710678118f,
              n = 1 / (1 + a);
        b0 = (high ? (1 + c) : (1 - c)) * .5f * n;
        b1 = (high ? -(1 + c) : (1 - c)) * n;
        b2 = b0;
        a1 = -2 * c * n;
        a2 = (1 - a) * n;
    }
    template <class S> float tick(float x, S &s) const {
        float y = b0 * x + s.z1;
        s.z1 = flush(b1 * x - a1 * y + s.z2);
        s.z2 = flush(b2 * x - a2 * y);
        return y;
    }
};

} // namespace
void TeaComp::prepare(double sr, int) {
    sr_ = std::isfinite(sr) && sr >= 8000 ? sr : 48000;
    smoothing_ = 1 - coefficient(5, sr_);
    lowK_ = 1 - std::exp(-2 * pi * 100 / float(sr_));
    highK_ = 1 - std::exp(-2 * pi * 1500 / float(sr_));
    reset();
    setParameters(target_);
}
void TeaComp::reset() {
    state_ = {};
    reduction_ = 0;
    first_ = true;
    current_ = target_;
    makeupDb_ = current_.makeupDb;
    makeupGain_ = gain(makeupDb_);
}
void TeaComp::setParameters(const CompParameters &p) {
    target_ = p;
    target_.thresholdDb = limit(p.thresholdDb, -80, 20, -18);
    target_.ratio = limit(p.ratio, 1, 100, 4);
    target_.attackMs = limit(p.attackMs, .01f, 1000, 10);
    target_.releaseMs = limit(p.releaseMs, 1, 5000, 100);
    target_.knee = std::clamp(p.knee, 0, 2);
    target_.makeupDb = limit(p.makeupDb, -24, 36);
    target_.mix = limit(p.mix, 0, 1, 1);
    target_.thrust = std::clamp(p.thrust, 0, 2);
    target_.link = limit(p.link, 0, 1, 1);
    attack_ = coefficient(target_.attackMs, sr_);
    release_ = coefficient(target_.releaseMs, sr_);
    if (first_)
        current_ = target_;
}
void TeaComp::process(float *const *data, int channels, int samples) {
    if (!data || samples <= 0)
        return;
    if (!target_.enabled) {
        bypass(data, channels, samples);
        reduction_ = 0;
        return;
    }
    first_ = false;

    float maxReduction = 0;
    for (int n = 0; n < samples; ++n) {
        current_.thresholdDb = approach(current_.thresholdDb, target_.thresholdDb, smoothing_);
        current_.ratio = approach(current_.ratio, target_.ratio, smoothing_);
        current_.makeupDb = approach(current_.makeupDb, target_.makeupDb, smoothing_);
        current_.mix = approach(current_.mix, target_.mix, smoothing_);
        current_.link = approach(current_.link, target_.link, smoothing_);
        if (current_.makeupDb != makeupDb_) {
            makeupDb_ = current_.makeupDb;
            makeupGain_ = gain(makeupDb_);
        }
        const float slope = target_.feedback ? current_.ratio - 1 : 1 - 1 / current_.ratio;
        std::array<float, 8> input{}, detected{};
        for (int ch = 0; ch < count(channels); ++ch) {
            if (!data[ch])
                continue;
            auto &s = state_[ch];
            input[ch] = audio(data[ch][n]);
            float detector = target_.feedback ? s.previous : input[ch];
            s.low = flush(approach(s.low, detector, lowK_));
            s.thrustLow = flush(approach(s.thrustLow, detector, highK_));
            if (target_.thrust == 1)
                detector = .65f * detector + .35f * (detector - s.low);
            if (target_.thrust == 2)
                detector = .35f * detector + .65f * (detector - s.low) + .35f * (detector - s.thrustLow);
            detected[ch] = std::abs(detector);
        }
        float linkedReduction = 0;
        for (int ch = 0; ch < count(channels); ++ch) {
            if (!data[ch])
                continue;
            auto &s = state_[ch];
            float envelope = detected[ch];
            float over = softOver(db(envelope), current_.thresholdDb, target_.knee);
            float wanted = over * slope;
            // Smooth attenuation in dB: attack/release describe gain movement, independent
            // of input step height. In the active feedback loop the closed-loop slope is R,
            // so divide its update bandwidth by R (not its static compression ratio).
            float k = 1 - (wanted > s.gr ? attack_ : release_);
            if (target_.feedback && over > 0)
                k /= current_.ratio;
            s.gr = flush(std::clamp(approach(s.gr, wanted, k), 0.f, 72.f));
            linkedReduction = std::max(linkedReduction, s.gr);
        }
        // Link smoothed attenuation, not instantaneous rectified waveforms: stereo
        // phase rotation must not change the detector's effective attack duty cycle.
        for (int ch = 0; ch < count(channels); ++ch) {
            if (!data[ch])
                continue;
            auto &s = state_[ch];
            float applied = approach(s.gr, linkedReduction, current_.link);
            maxReduction = std::max(maxReduction, applied);
            float compressed = input[ch] * gain(-applied);
            s.previous = compressed;
            float wet = compressed * makeupGain_;
            data[ch][n] = audio(approach(input[ch], wet, current_.mix));
        }
    }
    reduction_ = maxReduction;
}
void TeaSat::prepare(double sr, int maximumBlock) {
    active_.prepare(sr, maximumBlock);
    fadeSamples_ = std::max(1, int(std::lround(.006 * active_.sr_)));
    reset();
}
void TeaSat::reset() {
    active_.setParameters(requested_);
    active_.reset();
    remaining_ = 0;
    pending_ = false;
}
void TeaSat::setParameters(const SatParameters &p) {
    requested_ = p;
    // Coalesce further topology changes until both paths are available again.
    pending_ = p.enabled && active_.target_.enabled && !active_.first_ &&
               std::clamp(p.bands, 1, 6) != active_.target_.bands;
    if (!pending_)
        active_.setParameters(p);
    if (!p.enabled)
        remaining_ = 0;
}
void TeaSat::process(float *const *data, int channels, int samples) {
    if (!data || samples <= 0)
        return;
    if (!pending_ && remaining_ == 0) {
        active_.process(data, channels, samples);
        return;
    }
    const int ch = count(channels);
    for (int offset = 0; offset < samples;) {
        if (remaining_ == 0 && pending_) {
            previous_ = active_;
            active_.setParameters(requested_);
            active_.reset();
            remaining_ = fadeSamples_;
            pending_ = false;
        }
        const int n = remaining_ ? std::min({remaining_, samples - offset, slice}) : samples - offset;
        float *next[8]{};
        float *old[8]{};
        for (int c = 0; c < ch; ++c)
            if (data[c]) {
                next[c] = data[c] + offset;
                if (remaining_) {
                    old[c] = scratch_[std::size_t(c)].data();
                    std::copy_n(next[c], n, old[c]);
                }
            }
        active_.process(next, ch, n);
        if (remaining_) {
            previous_.process(old, ch, n);
            for (int i = 0; i < n; ++i) {
                const float oldWeight = float(--remaining_) / float(fadeSamples_);
                for (int c = 0; c < ch; ++c)
                    if (next[c])
                        next[c][i] = approach(next[c][i], old[c][i], oldWeight);
            }
        }
        offset += n;
    }
}
void TeaSat::Path::prepare(double sr, int) {
    curves_ = &saturationCurves();
    sr_ = std::isfinite(sr) && sr >= 8000 ? sr : 48000;
    smoothing_ = 1 - coefficient(5, sr_);
    styleStep_ = 1 / float(.006 * sr_);
    reset();
    setParameters(target_);
}
void TeaSat::Path::reset() {
    state_ = {};
    current_ = target_;
    first_ = true;
    coefficientsValid_ = false;
    for (int b = 0; b < 6; ++b) {
        style_[b] = nextStyle_[b] = target_.band[b].style;
        styleFade_[b] = 1;
    }
}
void TeaSat::Path::setParameters(const SatParameters &p) {
    target_ = p;
    target_.bands = std::clamp(p.bands, 1, 6);
    target_.masterDriveDb = limit(p.masterDriveDb, 0, 36);
    target_.mix = limit(p.mix, 0, 1, 1);
    for (int i = 0; i < 5; ++i)
        target_.crossovers[i] = limit(p.crossovers[i], 20, float(sr_ * .45), float(60 * std::pow(4, i)));
    std::sort(target_.crossovers.begin(), target_.crossovers.begin() + target_.bands - 1);
    for (auto &b : target_.band) {
        b.driveDb = limit(b.driveDb, 0, 36);
        b.levelDb = limit(b.levelDb, -36, 24);
        b.mix = limit(b.mix, 0, 1, 1);
        b.style = std::clamp(b.style, 0, 6);
    }
    if (first_) {
        current_ = target_;
        for (int b = 0; b < 6; ++b) {
            style_[b] = nextStyle_[b] = target_.band[b].style;
            styleFade_[b] = 1;
        }
    }
}
void TeaSat::Path::process(float *const *data, int channels, int samples) {
    if (!data || samples <= 0)
        return;
    if (!target_.enabled) {
        bypass(data, channels, samples);
        return;
    }
    first_ = false;
    const float dcPole = std::exp(-2 * pi * 5 / float(sr_));
    for (int n = 0; n < samples; ++n) {
        current_.mix = smooth(current_.mix, target_.mix, smoothing_);
        const bool masterChanged = current_.masterDriveDb != target_.masterDriveDb;
        current_.masterDriveDb = smooth(current_.masterDriveDb, target_.masterDriveDb, smoothing_);
        // Only recompute nonlinear control transforms while a control actually moves.
        // Snapping the inaudible smoothing tail avoids perpetual expensive updates.
        for (int i = 0; i < target_.bands - 1; ++i)
            if (!coefficientsValid_ || current_.crossovers[i] != target_.crossovers[i] ||
                current_.bands != target_.bands) {
                current_.crossovers[i] =
                    smooth(current_.crossovers[i], target_.crossovers[i], smoothing_);
                splitK_[i] = splitCoefficient(current_.crossovers[i], sr_);
            }
        for (int b = 0; b < target_.bands; ++b) {
            auto &c = current_.band[b];
            const auto &t = target_.band[b];
            if (styleFade_[b] >= 1 && style_[b] != t.style) {
                nextStyle_[b] = t.style;
                styleFade_[b] = 0;
            }
            if (!coefficientsValid_ || masterChanged || c.driveDb != t.driveDb || c.mix != t.mix ||
                c.levelDb != t.levelDb || current_.bands != target_.bands) {
                c.driveDb = smooth(c.driveDb, t.driveDb, smoothing_);
                c.mix = smooth(c.mix, t.mix, smoothing_);
                c.levelDb = smooth(c.levelDb, t.levelDb, smoothing_);
                drive_[b] = gain(c.driveDb + current_.masterDriveDb);
                blend_[b] = (1 - 1 / drive_[b]) * c.mix;
                level_[b] = gain(c.levelDb);
            }
        }
        current_.bands = target_.bands;
        coefficientsValid_ = true;
        for (int ch = 0; ch < count(channels); ++ch) {
            if (!data[ch])
                continue;
            auto &s = state_[ch];
            float input = audio(data[ch][n]), remaining = input, wet = 0;
            for (int b = 0; b < target_.bands; ++b) {
                float band = remaining;
                if (b < target_.bands - 1) {
                    band = splitLow(remaining, s.low[b], splitK_[b]);
                    remaining -= band;
                }
                float distorted = band;
                if (blend_[b] > 0) {
                    float driven = std::clamp(band * drive_[b], -256.f, 256.f),
                          previous =
                              s.valid[b] ? std::clamp(s.previous[b] * drive_[b], -256.f, 256.f) : driven;
                    float shaped = curves_->integrated(driven, previous, style_[b], drive_[b]);
                    if (styleFade_[b] < 1)
                        shaped = approach(
                            shaped, curves_->integrated(driven, previous, nextStyle_[b], drive_[b]),
                            styleFade_[b]);
                    // Antialias the nonlinear residual rather than delaying the whole dry signal.
                    // A linear/zero-drive band still sums at the current sample, including mix=0.
                    float reference = s.valid[b] ? .5f * (band + s.previous[b]) : band;
                    distorted = band + blend_[b] * (shaped - reference);
                }
                s.previous[b] = band;
                s.valid[b] = true;
                wet += distorted * level_[b];
            }
            // DC blocker only on nonlinear residual: a zero-drive crossover sum remains exactly
            // transparent.
            float residual = wet - input;
            float filtered = residual - s.dcIn + dcPole * s.dcOut;
            s.dcIn = residual;
            s.dcOut = flush(filtered);
            data[ch][n] = audio(input + current_.mix * filtered);
        }
        // Advance once per sample after all channels; rapid edits queue the latest style
        // until the current fade completes, preserving continuity without extra curves.
        for (int b = 0; b < target_.bands; ++b)
            if (styleFade_[b] < 1) {
                styleFade_[b] = std::min(1.f, styleFade_[b] + styleStep_);
                if (styleFade_[b] >= 1)
                    style_[b] = nextStyle_[b];
            }
    }
}
void TeaDeEss::prepare(double sr, int) {
    sr_ = std::isfinite(sr) && sr >= 8000 ? sr : 48000;
    smoothing_ = 1 - coefficient(5, sr_);
    selectorStep_ = 1 / float(.005 * sr_);
    reset();
    setParameters(target_);
}
void TeaDeEss::reset() {
    state_ = {};
    current_ = target_;
    reduction_ = gr_ = 0;
    first_ = true;
    filterFrequency_ = -1;
}
void TeaDeEss::setParameters(const DeEssParameters &p) {
    target_ = p;
    target_.frequencyHz = limit(p.frequencyHz, 500, float(sr_ * .4), 6000);
    target_.thresholdDb = limit(p.thresholdDb, -80, 0, -24);
    target_.rangeDb = limit(p.rangeDb, 0, 36, 12);
    target_.ratio = limit(p.ratio, 1, 30, 6);
    target_.attackMs = limit(p.attackMs, .01f, 100, 1);
    target_.releaseMs = limit(p.releaseMs, 1, 1000, 60);
    target_.mode = std::clamp(p.mode, 0, 1);
    target_.filter = std::clamp(p.filter, 0, 1);
    attack_ = coefficient(target_.attackMs, sr_);
    release_ = coefficient(target_.releaseMs, sr_);
    if (first_)
        current_ = target_;
}
void TeaDeEss::process(float *const *data, int channels, int samples) {
    if (!data || samples <= 0)
        return;
    if (!target_.enabled) {
        bypass(data, channels, samples);
        reduction_ = 0;
        return;
    }
    if (first_) {
        monitor_ = target_.listen ? 1.f : 0.f;
        wide_ = float(target_.mode);
        bandpass_ = float(target_.filter);
        first_ = false;
    }
    // Both detector filters and both gain paths already run. Move only their
    // selectors, once per sample for all channels, preserving settled endpoints.
    const auto advance = [this](float &x, float target) {
        x += std::clamp(target - x, -selectorStep_, selectorStep_);
    };
    const auto select = [](float a, float b, float mix) {
        return mix == 0 ? a : mix == 1 ? b : approach(a, b, mix);
    };
    float maxReduction = 0;
    Biquad high(filterCoefficients_[0]), bp(filterCoefficients_[1]);
    for (int n = 0; n < samples; ++n) {
        advance(monitor_, target_.listen ? 1.f : 0.f);
        advance(wide_, float(target_.mode));
        advance(bandpass_, float(target_.filter));
        // Frequency automation follows the sample clock, not the callback length.
        // Cache the stationary filters; trigonometry is only needed while moving.
        const float next = approach(current_.frequencyHz, target_.frequencyHz, smoothing_);
        current_.frequencyHz = next == current_.frequencyHz ? target_.frequencyHz : next;
        if (current_.frequencyHz != filterFrequency_) {
            filterFrequency_ = current_.frequencyHz;
            splitG_ = splitCoefficient(filterFrequency_, sr_);
            high = Biquad(filterFrequency_, sr_, true);
            bp = Biquad(std::min(float(sr_ * .45), filterFrequency_ * 1.5f), sr_, false);
            filterCoefficients_[0] = high.coefficients();
            filterCoefficients_[1] = bp.coefficients();
        }
        current_.thresholdDb = approach(current_.thresholdDb, target_.thresholdDb, smoothing_);
        current_.rangeDb = approach(current_.rangeDb, target_.rangeDb, smoothing_);
        current_.ratio = approach(current_.ratio, target_.ratio, smoothing_);
        std::array<float, 8> input{}, lo{}, listen{};
        float envelope = 0;
        for (int ch = 0; ch < count(channels); ++ch) {
            if (!data[ch])
                continue;
            auto &s = state_[ch];
            input[ch] = audio(data[ch][n]);
            lo[ch] = splitLow(input[ch], s.splitLow, splitG_);
            float side = high.tick(input[ch], s.high);
            float band = bp.tick(side, s.band);
            listen[ch] = select(side, band, bandpass_);
            float a = std::abs(listen[ch]);
            s.envelope = flush(a + (a > s.envelope ? attack_ : release_) * (s.envelope - a));
            envelope = std::max(envelope, s.envelope);
        }
        float wanted = std::min(current_.rangeDb, std::max(0.f, db(envelope) - current_.thresholdDb) *
                                                      (1 - 1 / current_.ratio));
        gr_ = flush(wanted);
        maxReduction = std::max(maxReduction, gr_);
        float g = gain(-gr_), stageGain = std::sqrt(g);
        for (int ch = 0; ch < count(channels); ++ch) {
            if (!data[ch])
                continue; // Two complementary first-order shelves share attenuation equally.
            // Their product stays between unity and g, without the range-violating
            // cancellation notch from subtracting a phase-shifted 2-pole lowpass.
            float first = input[ch] + (1 - stageGain) * (lo[ch] - input[ch]);
            float second = splitLow(first, state_[ch].splitSecond, splitG_);
            const float split = first + (1 - stageGain) * (second - first);
            const float result = select(split, input[ch] * g, wide_);
            data[ch][n] = audio(select(result, listen[ch], monitor_));
        }
    }
    reduction_ = maxReduction;
}
} // namespace tea
