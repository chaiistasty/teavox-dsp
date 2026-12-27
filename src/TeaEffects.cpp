#include <cstddef>
#include "TeaEffects.h"
#include "TeaSaturationCurves.h"
#include <algorithm>
#include <cmath>
namespace tea {
namespace {
constexpr float pi = 3.14159265358979323846f;
float bound(float x, float lo, float hi, float fallback = 0) {
    return std::clamp(std::isfinite(x) ? x : fallback, lo, hi);
}
float audio(float x) {
    return bound(x, -32, 32);
}
float flush(float x) {
    return std::abs(x) < 1e-20f ? 0 : x;
}
float gain(float d) {
    return std::pow(10.f, d * .05f);
}
float pole(float ms, double sr) {
    return std::exp(-1.f / float(.001 * ms * sr));
}
// Parameter-only convergence snap. Never use this deadband on audio history.
float move(float a, float b, float k) {
    return std::abs(b - a) < 1e-4f * (1 + std::abs(b)) ? b : a + (b - a) * k;
}
float signalPole(float previous, float input, float k) {
    return flush(previous + (input - previous) * k);
}
float fade(float a, bool on, double sr) {
    float step = 1 / float(.01 * sr);
    return on ? std::min(1.f, a + step) : std::max(0.f, a - step);
}
float filterK(float hz, double sr) {
    return 1 - std::exp(-2 * pi * hz / float(sr));
}
std::array<float, 4> lagrangeWeights(float t) noexcept {
    return {{-t * (t - 1) * (t - 2) / 6, (t + 1) * (t - 1) * (t - 2) / 2, (t + 1) * t * (t - 2) / 2,
             (t + 1) * t * (t - 1) / 6}};
}
float cubic(const std::vector<float> &samples, std::size_t i, std::size_t j,
            const std::array<float, 4> &w) noexcept {
    const float a = samples[i ? i - 1 : samples.size() - 1], b = samples[i], c = samples[j],
                d = samples[j + 1 == samples.size() ? 0 : j + 1];
    return a * w[0] + b * w[1] - c * w[2] + d * w[3];
}
int channels(int n) {
    return std::clamp(n, 0, 2);
}
void dry(float *const *data, int ch, int n, int first = 0) {
    if (!data)
        return;
    for (int c = 0; c < channels(ch); ++c)
        if (data[c])
            for (int i = first; i < n; ++i)
                data[c][i] = audio(data[c][i]);
}
float duckGain(float envelope, float amount) {
    return 1 / (1 + 12 * amount * envelope);
}
float envelope(float previous, float level, float attack, float release) {
    return flush(level + (previous - level) * (level > previous ? attack : release));
}
float drivePrimitive(float x) {
    float a = std::abs(x);
    return a <= 1 ? .5f * x * x : a - .5f;
}
float shaped(const SaturationCurves &curves, float x, float previous, int style, float drive) {
    if (style == 2) {
        float d = x - previous;
        return std::abs(d) < 1e-4f ? std::clamp(.5f * (x + previous), -1.f, 1.f)
                                   : (drivePrimitive(x) - drivePrimitive(previous)) / d;
    }
    constexpr int map[]{0, 1, 0, 4, 5, 6};
    return curves.integrated(x, previous, map[style], drive);
}
} // namespace
void EffectDelayLine::prepare(std::size_t capacity) {
    samples.assign(std::max(std::size_t(4), capacity), 0);
    reset();
}
float EffectDelayLine::read(float distance) const noexcept {
    if (samples.size() < 4 || !std::isfinite(distance))
        return 0;
    distance = std::clamp(distance, 1.f, float(samples.size() - 2));
    if (distance > float(valid))
        return 0;
    // Preserve the fractional distance when the write index is millions of
    // samples into a long tempo delay. Float index subtraction quantizes taps.
    double position = double(index) - double(distance);
    if (position < 0)
        position += double(samples.size());
    std::size_t i = static_cast<std::size_t>(position);
    std::size_t j = i + 1;
    if (j == samples.size())
        j = 0;
    float fraction = float(position - double(i));
    // Centered cubic Lagrange interpolation reduces the repeated high-frequency
    // loss of moving FDN/tape taps. Its magnitude stays <= 1, preserving the
    // feedback contraction; incomplete startup history uses the safe linear tap.
    if (distance < 2 || distance + 1 > float(valid) || distance > float(samples.size() - 3))
        return samples[i] + fraction * (samples[j] - samples[i]);
    return cubic(samples, i, j, lagrangeWeights(fraction));
}
void EffectDelayLine::push(float value) noexcept {
    if (samples.empty())
        return;
    samples[index] = audio(value);
    if (++index == samples.size())
        index = 0;
    valid = std::min(valid + 1, samples.size());
}
std::array<float, 3> EffectBandSplit::process(float x, float lowK, float highK) noexcept {
    low = signalPole(low, x, lowK);
    upper = signalPole(upper, x, highK);
    return {low, upper - low, x - upper};
}
float EffectBiquad::process(float x, int c) noexcept {
    float y = b0 * x + z1[c];
    z1[c] = flush(b1 * x - a1 * y + z2[c]);
    z2[c] = flush(b2 * x - a2 * y);
    return audio(y);
}
void EffectBiquad::set(float hz, float q, float db, int type, double sr) noexcept {
    const float w = 2 * pi * bound(hz, 10, float(sr * .45), 1000) / float(sr), cs = std::cos(w),
                sn = std::sin(w);
    const float alpha = sn / (2 * bound(q, .2f, 8, .7071f)),
                a = std::pow(10.f, bound(db, -18, 18) * .025f);
    float norm = 1 + alpha;
    if (type == 1) {
        b0 = (1 - cs) * .5f;
        b1 = 1 - cs;
        b2 = b0;
        a1 = -2 * cs;
        a2 = 1 - alpha;
    } else if (type == 2) {
        b0 = (1 + cs) * .5f;
        b1 = -(1 + cs);
        b2 = b0;
        a1 = -2 * cs;
        a2 = 1 - alpha;
    } else {
        norm = 1 + alpha / a;
        b0 = 1 + alpha * a;
        b1 = -2 * cs;
        b2 = 1 - alpha * a;
        a1 = -2 * cs;
        a2 = 1 - alpha / a;
    }
    b0 /= norm;
    b1 /= norm;
    b2 /= norm;
    a1 /= norm;
    a2 /= norm;
}
void TeaVerb::DiffusionLine::prepare(double rate, float seconds) {
    EffectDelayLine::prepare(std::size_t(rate * .025) + 4);
    // Only the eight allpasses have constant taps. For integral write indices,
    // floor(index-distance) = index-ceil(distance), even across the ring wrap.
    distance = float(rate) * seconds;
    offset = std::size_t(std::ceil(distance));
    weights = lagrangeWeights(float(offset) - distance);
}
float TeaVerb::DiffusionLine::read() const noexcept {
    // Preserve the original invalid-history and linear startup reads on reset.
    if (valid <= offset)
        return EffectDelayLine::read(distance);
    const std::size_t i = index >= offset ? index - offset : samples.size() - (offset - index);
    return cubic(samples, i, i + 1 == samples.size() ? 0 : i + 1, weights);
}
void TeaVerb::prepare(double sr, int) {
    sr_ = std::isfinite(sr) ? std::clamp(sr, 8000., 384000.) : 48000;
    smoothing_ = 1 - pole(10, sr_);
    for (auto &l : line_)
        l.prepare(std::size_t(sr_ * .16) + 4);
    for (auto &l : predelay_)
        l.prepare(std::size_t(sr_ * .5) + 4);
    constexpr float times[2][4]{{.0043f, .0071f, .0107f, .0137f}, {.0047f, .0067f, .0113f, .0149f}};
    for (std::size_t c = 0; c < diffusion_.size(); ++c)
        for (std::size_t d = 0; d < diffusion_[c].size(); ++d)
            diffusion_[c][d].prepare(sr_, times[c][d]);
    for (int i = 0; i < 8; ++i) {
        float w = 2 * pi * (.13f + .019f * i) / float(sr_);
        oscStepSin_[i] = std::sin(w);
        oscStepCos_[i] = std::cos(w);
    }
    reset();
    setParameters(target_);
}
void TeaVerb::clearHistory() {
    sizeFade_ = 1;
    sizeStep_ = 1 / float(.04 * sr_);
    for (auto &l : line_)
        l.reset();
    for (auto &l : predelay_)
        l.reset();
    for (auto &c : diffusion_)
        for (auto &l : c)
            l.reset();
    damp_ = {};
    highpass_ = {};
    inputDamp_ = {};
    wetSplit_ = {};
    detectorSplit_ = {};
    spectralEnvelope_ = {};
    spectralReduction_ = {};
    wetRms_ = {};
    for (auto &f : tailEq_)
        f.reset();
    spatialParametersValid_ = false;
    envelope_ = 0;
    controlLeft_ = 0;
    coefficientsValid_ = false;
    for (int i = 0; i < 8; ++i) {
        oscSin_[i] = std::sin(i * .71f);
        oscCos_[i] = std::cos(i * .71f);
    }
    cleared_ = true;
}
void TeaVerb::reset() {
    clearHistory();
    current_ = target_;
    active_ = target_.enabled ? 1 : 0;
    tailEqBlend_ = target_.tailEq ? 1 : 0;
    first_ = true;
}
void TeaVerb::setParameters(const VerbParameters &p) {
    const bool wasSpatial = target_.spectralDuck > 0 || target_.widthBands[0] != 1 ||
                            target_.widthBands[1] != 1 || target_.widthBands[2] != 1;
    const bool nowSpatial =
        p.spectralDuck > 0 || p.widthBands[0] != 1 || p.widthBands[1] != 1 || p.widthBands[2] != 1;
    if (!wasSpatial && nowSpatial) {
        wetSplit_ = {};
        detectorSplit_ = {};
        spectralEnvelope_ = {};
    }
    if (!target_.tailEq && p.tailEq && tailEqBlend_ == 0)
        for (auto &filter : tailEq_)
            filter.reset();
    target_ = p;
    target_.size = bound(p.size, 0, 1, .6f);
    target_.decaySeconds = bound(p.decaySeconds, .1f, 30, 2.4f);
    target_.predelayMs = bound(p.predelayMs, 0, 500, 25);
    target_.dampingHz = bound(p.dampingHz, 100, float(sr_ * .45), 6500);
    target_.lowcutHz = bound(p.lowcutHz, 10, float(sr_ * .4), 150);
    target_.width = bound(p.width, 0, 2, 1);
    target_.duck = bound(p.duck, 0, 1, .2f);
    target_.mix = bound(p.mix, 0, 1, .18f);
    target_.spectralDuck = bound(p.spectralDuck, 0, 1);
    target_.tailLowcutHz = bound(p.tailLowcutHz, 20, float(sr_ * .4), 150);
    target_.tailHighcutHz = bound(p.tailHighcutHz, 500, float(sr_ * .45), 8000);
    target_.tailBellHz = bound(p.tailBellHz, 80, float(sr_ * .45), 2500);
    target_.tailBellGainDb = bound(p.tailBellGainDb, -18, 18);
    target_.tailBellQ = bound(p.tailBellQ, .2f, 8, .7071f);
    for (int i = 0; i < 3; ++i)
        target_.widthBands[i] = bound(p.widthBands[i], 0, 2, 1);
    if (first_) {
        current_ = target_;
        active_ = target_.enabled ? 1 : 0;
        tailEqBlend_ = target_.tailEq ? 1 : 0;
    }
}
void TeaVerb::process(float *const *data, int ch, int n, const float *const *detector) {
    if (!data || n <= 0)
        return;
    first_ = false;
    ch = channels(ch);
    if (ch == 0)
        return;
    spectralReduction_ = {};
    wetRms_ = {};
    if (!target_.enabled && active_ == 0) {
        dry(data, ch, n);
        return;
    }
    std::array<double, 2> wetEnergy{};
    constexpr float base[]{1499, 1601, 1747, 1867, 1999, 2131, 2269, 2399};
    constexpr float left[]{1, 1, 1, 1, -1, -1, -1, -1}, right[]{1, 1, -1, -1, 1, 1, -1, -1};
    const float controlK = 1 - pole(5, sr_ / 32), duckAttack = pole(5, sr_),
                duckRelease = pole(150, sr_);
    const float bandLowK = filterK(250, sr_), bandHighK = filterK(2500, sr_);
    for (int sample = 0; sample < n; ++sample) {
        if (controlLeft_-- <= 0) {
            controlLeft_ = 31;
            const bool sizeChanged =
                !coefficientsValid_ || (sizeFade_ >= 1 && current_.size != target_.size);
            if (sizeChanged) {
                // Crossfade two reads of each existing FDN line. Jumping or rapidly
                // slewing a single tap creates steps or large Doppler shifts.
                if (coefficientsValid_) {
                    previousLength_ = length_;
                    previousFeedback_ = feedback_;
                    sizeFade_ = 0;
                }
                current_.size = target_.size;
            }
            const bool decayChanged = sizeChanged || current_.decaySeconds != target_.decaySeconds;
            const bool dampingChanged = !coefficientsValid_ || current_.dampingHz != target_.dampingHz;
            const bool lowcutChanged = !coefficientsValid_ || current_.lowcutHz != target_.lowcutHz;
            current_.decaySeconds = move(current_.decaySeconds, target_.decaySeconds, controlK);
            current_.dampingHz = move(current_.dampingHz, target_.dampingHz, controlK);
            current_.lowcutHz = move(current_.lowcutHz, target_.lowcutHz, controlK);
            if (dampingChanged)
                dampingK_ = filterK(current_.dampingHz, sr_);
            if (lowcutChanged)
                lowcutK_ = filterK(current_.lowcutHz, sr_);
            for (int i = 0; i < 8; ++i) {
                float norm = 1 / std::sqrt(oscSin_[i] * oscSin_[i] + oscCos_[i] * oscCos_[i]);
                oscSin_[i] *= norm;
                oscCos_[i] *= norm;
                if (sizeChanged)
                    length_[i] = base[i] * float(sr_ / 48000) * (.45f + 1.55f * current_.size);
                if (decayChanged)
                    feedback_[i] = std::pow(.001f, length_[i] / float(sr_) / current_.decaySeconds);
            }
            const bool tailChanged = !spatialParametersValid_ ||
                                     current_.tailLowcutHz != target_.tailLowcutHz ||
                                     current_.tailHighcutHz != target_.tailHighcutHz ||
                                     current_.tailBellHz != target_.tailBellHz ||
                                     current_.tailBellGainDb != target_.tailBellGainDb ||
                                     current_.tailBellQ != target_.tailBellQ;
            current_.tailLowcutHz = move(current_.tailLowcutHz, target_.tailLowcutHz, controlK);
            current_.tailHighcutHz = move(current_.tailHighcutHz, target_.tailHighcutHz, controlK);
            current_.tailBellHz = move(current_.tailBellHz, target_.tailBellHz, controlK);
            current_.tailBellGainDb = move(current_.tailBellGainDb, target_.tailBellGainDb, controlK);
            current_.tailBellQ = move(current_.tailBellQ, target_.tailBellQ, controlK);
            if (tailChanged) {
                tailEq_[0].set(current_.tailLowcutHz, .7071f, 0, 2, sr_);
                tailEq_[1].set(current_.tailHighcutHz, .7071f, 0, 1, sr_);
                tailEq_[2].set(current_.tailBellHz, current_.tailBellQ, current_.tailBellGainDb, 0, sr_);
            }
            spatialParametersValid_ = true;
            coefficientsValid_ = true;
        }
        active_ = fade(active_, target_.enabled, sr_);
        current_.mix = move(current_.mix, target_.mix, smoothing_);
        current_.predelayMs = move(current_.predelayMs, target_.predelayMs, smoothing_);
        current_.width = move(current_.width, target_.width, smoothing_);
        current_.duck = move(current_.duck, target_.duck, smoothing_);
        std::array<float, 2> input{}, in{};
        for (int c = 0; c < ch; ++c)
            if (data[c])
                input[c] = audio(data[c][sample]);
        if (ch == 1)
            input[1] = input[0];
        envelope_ = envelope(envelope_, std::max(std::abs(input[0]), std::abs(input[1])), duckAttack,
                             duckRelease);
        for (int c = 0; c < 2; ++c) {
            float x = target_.enabled ? active_ * input[c] : 0;
            highpass_[c] = signalPole(highpass_[c], x, lowcutK_);
            x -= highpass_[c];
            inputDamp_[c] = signalPole(inputDamp_[c], x, dampingK_);
            x = inputDamp_[c];
            float delayed = predelay_[c].read(std::max(1.f, current_.predelayMs * .001f * float(sr_)));
            predelay_[c].push(x);
            x = current_.predelayMs < .01f
                    ? x
                    : delayed; // Four unequal allpasses fill the early field before the FDN. Channel
            // offsets avoid identical mono excitation without changing dry routing.
            for (auto &tap : diffusion_[std::size_t(c)]) {
                float v = tap.read();
                float y = v - .6f * x;
                tap.push(x + .6f * y);
                x = y;
            }
            in[c] = x;
        }
        std::array<float, 8> out{};
        float sum = 0, wetL = 0, wetR = 0;
        for (int i = 0; i < 8; ++i) {
            float sin = oscSin_[i], cos = oscCos_[i];
            oscSin_[i] = sin * oscStepCos_[i] + cos * oscStepSin_[i];
            oscCos_[i] = cos * oscStepCos_[i] - sin * oscStepSin_[i];
            const float mod = float(sr_) * .00035f * oscSin_[i];
            out[i] = line_[i].read(length_[i] + mod);
            if (sizeFade_ < 1) {
                const float old = line_[i].read(previousLength_[i] + mod);
                out[i] = old + sizeFade_ * (out[i] - old);
            }
            damp_[i] = signalPole(damp_[i], out[i], dampingK_);
            sum += damp_[i];
            wetL += out[i] * left[i];
            wetR += out[i] * right[i];
        }
        for (int i = 0; i < 8; ++i) {
            const float gain = sizeFade_ >= 1 ? feedback_[i]
                                              : previousFeedback_[i] +
                                                    sizeFade_ * (feedback_[i] - previousFeedback_[i]);
            line_[i].push(.25f * (in[0] * left[i] + in[1] * right[i]) + gain * (damp_[i] - .25f * sum));
        }
        sizeFade_ = std::min(1.f, sizeFade_ + sizeStep_);
        float mid = .1767767f * (wetL + wetR), side = .1767767f * (wetL - wetR) * current_.width;
        std::array<float, 2> wet{{mid + side, mid - side}};
        current_.spectralDuck = move(current_.spectralDuck, target_.spectralDuck, smoothing_);
        bool spatial = current_.spectralDuck > 0;
        for (int i = 0; i < 3; ++i) {
            current_.widthBands[i] = move(current_.widthBands[i], target_.widthBands[i], smoothing_);
            spatial = spatial || current_.widthBands[i] != 1;
        }
        if (spatial) {
            std::array<std::array<float, 3>, 2> bands{}, detected{};
            for (int c = 0; c < 2; ++c) {
                bands[c] = wetSplit_[c].process(wet[c], bandLowK, bandHighK);
                float source = detector && detector[c < ch ? c : 0]
                                   ? audio(detector[c < ch ? c : 0][sample])
                                   : input[c];
                detected[c] = detectorSplit_[c].process(source, bandLowK, bandHighK);
            }
            wet = {};
            for (int band = 0; band < 3; ++band) {
                spectralEnvelope_[band] =
                    envelope(spectralEnvelope_[band],
                             std::max(std::abs(detected[0][band]), std::abs(detected[1][band])),
                             duckAttack, duckRelease);
                float attenuation = duckGain(spectralEnvelope_[band], current_.spectralDuck);
                spectralReduction_[band] = attenuation;
                float m = .5f * (bands[0][band] + bands[1][band]),
                      s = .5f * (bands[0][band] - bands[1][band]) * current_.widthBands[band];
                wet[0] += (m + s) * attenuation;
                wet[1] += (m - s) * attenuation;
            }
        }
        tailEqBlend_ = move(tailEqBlend_, target_.tailEq ? 1.f : 0.f, smoothing_);
        if (tailEqBlend_ > 0) {
            for (int c = 0; c < 2; ++c) {
                float filtered = wet[c];
                for (auto &eq : tailEq_)
                    filtered = eq.process(filtered, c);
                wet[c] += tailEqBlend_ * (filtered - wet[c]);
            }
        }
        float duck = duckGain(envelope_, current_.duck), amount = current_.mix * active_;
        for (int c = 0; c < 2; ++c) {
            const float sampleWet = wet[c] * duck * active_;
            wetEnergy[c] += double(sampleWet) * sampleWet;
        }
        for (int c = 0; c < ch; ++c)
            if (data[c])
                data[c][sample] = audio(input[c] + amount * (wet[c] * duck - input[c]));
        if (!target_.enabled && active_ == 0) {
            if (!cleared_)
                clearHistory();
            // The next callback would be dry. Stop the clocks at the same sample
            // even if the host gave us another partial block after the fade.
            dry(data, ch, n, sample + 1);
            break;
        }
        if (target_.enabled)
            cleared_ = false;
    }
    for (int band = 0; band < 3; ++band)
        spectralReduction_[band] =
            spectralReduction_[band] > 0 ? -20.f * std::log10(spectralReduction_[band]) : 0.f;
    for (int c = 0; c < 2; ++c)
        wetRms_[c] = float(std::sqrt(wetEnergy[c] / n));
}
void TeaDelay::prepare(double sr, int) {
    sr_ = std::isfinite(sr) ? std::clamp(sr, 8000., 384000.) : 48000;
    smoothing_ = 1 - pole(10, sr_);
    for (auto &l : line_)
        l.prepare(std::size_t(sr_ * 12) + 4);
    reset();
    setParameters(target_);
}
float TeaDelay::requestedTime() const {
    constexpr float divisions[]{.25f, .5f, .75f, 1, 1.5f, 2, 4};
    float ms = target_.sync ? 60000 / target_.tempoBpm * divisions[target_.division] : target_.timeMs;
    return std::clamp(ms * .001f * float(sr_), 1.f, float(sr_ * 12));
}
void TeaDelay::clearHistory() {
    duckReduction_ = 0;
    for (auto &l : line_)
        l.reset();
    low_ = {};
    high_ = {};
    envelope_ = 0;
    cleared_ = true;
}
void TeaDelay::reset() {
    clearHistory();
    current_ = target_;
    active_ = target_.enabled ? 1 : 0;
    delay_ = oldDelay_ = nextDelay_ = requestedTime();
    timeFade_ = 1;
    ping_ = target_.mode == 1 ? 1 : 0;
    tape_ = target_.mode == 2 ? 1 : 0;
    tapePhase_ = 0;
    throwBeat_ = 0;
    throwSend_ = target_.throwEnabled ? target_.throwSteps[0] : 1;
    lowK_ = filterK(target_.lowcutHz, sr_);
    highK_ = filterK(target_.highcutHz, sr_);
    first_ = true;
}
void TeaDelay::setParameters(const DelayParameters &p) {
    target_ = p;
    target_.timeMs = bound(p.timeMs, 1, 8000, 375);
    target_.feedback = bound(p.feedback, 0, .95f, .35f);
    target_.mix = bound(p.mix, 0, 1, .2f);
    target_.mode = std::clamp(p.mode, 0, 2);
    target_.lowcutHz = bound(p.lowcutHz, 10, float(sr_ * .4), 180);
    target_.highcutHz = bound(p.highcutHz, 20, float(sr_ * .45), 6500);
    target_.duck = bound(p.duck, 0, 1, .25f);
    target_.tempoBpm = bound(p.tempoBpm, 20, 400, 120);
    target_.division = std::clamp(p.division, 0, 6);
    target_.throwBars = p.throwBars >= 4 ? 4 : (p.throwBars >= 2 ? 2 : 1);
    if (throwBeat_ >= 4 * target_.throwBars)
        throwBeat_ = std::fmod(throwBeat_, double(4 * target_.throwBars));
    for (int i = 0; i < 16; ++i)
        target_.throwSteps[i] = bound(p.throwSteps[i], 0, 1);
    if (first_) {
        current_ = target_;
        active_ = target_.enabled ? 1 : 0;
        delay_ = oldDelay_ = nextDelay_ = requestedTime();
        ping_ = target_.mode == 1 ? 1 : 0;
        tape_ = target_.mode == 2 ? 1 : 0;
        throwSend_ = target_.throwEnabled ? target_.throwSteps[throwStep()] : 1;
        lowK_ = filterK(target_.lowcutHz, sr_);
        highK_ = filterK(target_.highcutHz, sr_);
    }
}
void TeaDelay::syncTransport(double beat) noexcept {
    if (!std::isfinite(beat))
        return;
    const double length = 4 * target_.throwBars;
    throwBeat_ = std::fmod(beat, length);
    if (throwBeat_ < 0)
        throwBeat_ += length;
}
int TeaDelay::throwStep() const noexcept {
    return std::clamp(int(throwBeat_ / (4 * target_.throwBars) * 16), 0, 15);
}
void TeaDelay::process(float *const *data, int ch, int n) {
    if (!data || n <= 0)
        return;
    first_ = false;
    ch = channels(ch);
    if (ch == 0)
        return;
    if (!target_.enabled && active_ == 0) {
        dry(data, ch, n);
        return;
    }
    const float wanted = requestedTime(), fadeStep = 1 / float(.04 * sr_), duckAttack = pole(5, sr_),
                duckRelease = pole(150, sr_);
    const float lowK = filterK(target_.lowcutHz, sr_), highK = filterK(target_.highcutHz, sr_);
    for (int sample = 0; sample < n; ++sample) {
        if (timeFade_ >= 1 && std::abs(wanted - nextDelay_) > .5f) {
            oldDelay_ = delay_;
            nextDelay_ = wanted;
            timeFade_ = 0;
        }
        lowK_ = move(lowK_, lowK, smoothing_);
        highK_ = move(highK_, highK, smoothing_);
        current_.feedback = move(current_.feedback, target_.feedback, smoothing_);
        current_.mix = move(current_.mix, target_.mix, smoothing_);
        current_.duck = move(current_.duck, target_.duck, smoothing_);
        active_ = fade(active_, target_.enabled, sr_);
        ping_ = move(ping_, target_.mode == 1 ? 1.f : 0.f, smoothing_);
        tape_ = move(tape_, target_.mode == 2 ? 1.f : 0.f, smoothing_);
        std::array<float, 2> input{}, wet{};
        for (int c = 0; c < ch; ++c)
            if (data[c])
                input[c] = audio(data[c][sample]);
        if (ch == 1)
            input[1] = input[0];
        envelope_ = envelope(envelope_, std::max(std::abs(input[0]), std::abs(input[1])), duckAttack,
                             duckRelease);
        tapePhase_ += 2 * pi * .7f / float(sr_);
        if (tapePhase_ > 2 * pi)
            tapePhase_ -= 2 * pi;
        float wow = tape_ > 0 ? tape_ * .0003f * float(sr_) * std::sin(tapePhase_) : 0;
        for (int c = 0; c < 2; ++c) {
            float v;
            if (timeFade_ < 1) {
                v = line_[c].read(std::max(1.f, oldDelay_ + wow));
                v += timeFade_ * (line_[c].read(std::max(1.f, nextDelay_ + wow)) - v);
            } else
                v = line_[c].read(std::max(1.f, delay_ + wow));
            low_[c] = signalPole(low_[c], v, lowK_);
            high_[c] = signalPole(high_[c], v - low_[c], highK_);
            wet[c] = high_[c];
        }
        throwSend_ =
            move(throwSend_, target_.throwEnabled ? target_.throwSteps[throwStep()] : 1.f, smoothing_);
        throwBeat_ += double(target_.tempoBpm) / (60 * sr_);
        if (throwBeat_ >= 4 * target_.throwBars)
            throwBeat_ -= 4 * target_.throwBars;
        for (int c = 0; c < 2; ++c) {
            float injected = throwSend_ * (input[c] + ping_ * (input[1 - c] - input[c]));
            float fb = wet[c] + ping_ * (wet[1 - c] - wet[c]);
            if (tape_ > 0)
                fb += tape_ * (std::tanh(fb * 1.4f) / 1.4f - fb);
            line_[c].push((target_.enabled ? active_ * injected : 0) + current_.feedback * fb);
        }
        float amount = active_ * current_.mix, duck = duckGain(envelope_, current_.duck);
        for (int c = 0; c < ch; ++c)
            if (data[c])
                data[c][sample] = audio(input[c] + amount * (wet[c] * duck - input[c]));
        if (timeFade_ < 1) {
            timeFade_ = std::min(1.f, timeFade_ + fadeStep);
            if (timeFade_ >= 1)
                delay_ = oldDelay_ = nextDelay_;
        }
        if (!target_.enabled && active_ == 0) {
            if (!cleared_)
                clearHistory();
            // The next callback would be dry. Stop the clocks at the same sample
            // even if the host gave us another partial block after the fade.
            dry(data, ch, n, sample + 1);
            break;
        }
        if (target_.enabled)
            cleared_ = false;
    }
    duckReduction_ = active_ > 0 ? -20.f * std::log10(duckGain(envelope_, current_.duck)) : 0.f;
}
void TeaDrive::prepare(double sr, int) {
    sr_ = std::isfinite(sr) ? std::clamp(sr, 8000., 768000.) : 96000;
    curves_ = &saturationCurves();
    smoothing_ = 1 - pole(5, sr_);
    reset();
    setParameters(target_);
}
void TeaDrive::reset() {
    state_ = {};
    coefficientsValid_ = false;
    current_ = target_;
    active_ = target_.enabled ? 1 : 0;
    style_ = nextStyle_ = target_.style;
    styleFade_ = 1;
    first_ = true;
    cleared_ = true;
}
void TeaDrive::setParameters(const DriveParameters &p) {
    target_ = p;
    target_.driveDb = bound(p.driveDb, 0, 48, 8);
    target_.toneHz = bound(p.toneHz, 100, float(sr_ * .45), 6000);
    target_.bias = bound(p.bias, -1, 1);
    target_.outputDb = bound(p.outputDb, -36, 24, -6);
    target_.mix = bound(p.mix, 0, 1, .35f);
    target_.style = std::clamp(p.style, 0, 5);
    if (first_) {
        current_ = target_;
        active_ = target_.enabled ? 1 : 0;
        style_ = nextStyle_ = target_.style;
        styleFade_ = 1;
    }
}
void TeaDrive::process(float *const *data, int ch, int n) {
    if (!data || n <= 0)
        return;
    first_ = false;
    ch = channels(ch);
    if (ch == 0)
        return;
    if (!target_.enabled && active_ == 0) {
        dry(data, ch, n);
        return;
    }
    const float dcPole = std::exp(-2 * pi * 5 / float(sr_)), styleStep = 1 / float(.006 * sr_);
    for (int sample = 0; sample < n; ++sample) {
        const bool driveChanged = !coefficientsValid_ || current_.driveDb != target_.driveDb;
        const bool outputChanged = !coefficientsValid_ || current_.outputDb != target_.outputDb;
        const bool toneChanged = !coefficientsValid_ || current_.toneHz != target_.toneHz;
        const bool biasChanged = !coefficientsValid_ || current_.bias != target_.bias;
        current_.driveDb = move(current_.driveDb, target_.driveDb, smoothing_);
        current_.toneHz = move(current_.toneHz, target_.toneHz, smoothing_);
        current_.bias = move(current_.bias, target_.bias, smoothing_);
        current_.outputDb = move(current_.outputDb, target_.outputDb, smoothing_);
        current_.mix = move(current_.mix, target_.mix, smoothing_);
        active_ = fade(active_, target_.enabled, sr_);
        if (driveChanged)
            driveGain_ = gain(current_.driveDb);
        if (outputChanged)
            outputGain_ = gain(current_.outputDb);
        if (toneChanged)
            toneK_ = filterK(current_.toneHz, sr_);
        const float g = driveGain_, out = outputGain_, toneK = toneK_;
        const bool styleChanged = styleFade_ >= 1 && style_ != target_.style;
        if (styleChanged) {
            nextStyle_ = target_.style;
            styleFade_ = 0;
        }
        if (driveChanged || biasChanged || styleChanged) {
            centre_ = shaped(*curves_, current_.bias, current_.bias, style_, g);
            nextCentre_ =
                styleFade_ < 1 ? shaped(*curves_, current_.bias, current_.bias, nextStyle_, g) : centre_;
        }
        coefficientsValid_ = true;
        float centre = centre_;
        if (styleFade_ < 1)
            centre += styleFade_ * (nextCentre_ - centre);
        for (int c = 0; c < ch; ++c)
            if (data[c]) {
                auto &s = state_[c];
                float input = audio(data[c][sample]),
                      x = std::clamp(g * input + current_.bias, -256.f, 256.f),
                      previous =
                          s.valid
                              ? std::clamp(g * s.previous + current_.bias, -256.f, 256.f)
                              : x; // Integrate both half-intervals, then filter the nonlinear residual
                // at 2x. Keeping the linear input outside this path preserves clean-range
                // gain, dry timing and the processor's existing reported latency.
                float midpoint = .5f * (x + previous),
                      y0 = shaped(*curves_, midpoint, previous, style_, g),
                      y1 = shaped(*curves_, x, midpoint, style_, g);
                if (styleFade_ < 1) {
                    y0 += styleFade_ * (shaped(*curves_, midpoint, previous, nextStyle_, g) - y0);
                    y1 += styleFade_ * (shaped(*curves_, x, midpoint, nextStyle_, g) - y1);
                }
                float previousInput = s.valid ? s.previous : input,
                      middleInput = .5f * (input + previousInput);
                float residual0 = y0 - centre - .5f * (middleInput + previousInput),
                      residual1 = y1 - centre - .5f * (input + middleInput);
                float wet =
                    input + .25f * ((s.valid ? s.residual : residual0) + 2 * residual0 + residual1);
                s.residual = residual1;
                float filtered = wet - s.dcIn + dcPole * s.dcOut;
                s.dcIn = wet;
                s.dcOut = flush(filtered);
                s.low = signalPole(s.low, filtered, toneK);
                s.previous = input;
                s.valid = true;
                data[c][sample] = audio(input + active_ * current_.mix * (s.low * out - input));
            }
        if (styleFade_ < 1) {
            styleFade_ = std::min(1.f, styleFade_ + styleStep);
            if (styleFade_ >= 1) {
                style_ = nextStyle_;
                centre_ = nextCentre_;
            }
        }
        if (!target_.enabled && active_ == 0) {
            if (!cleared_) {
                state_ = {};
                cleared_ = true;
            }
            dry(data, ch, n, sample + 1);
            break;
        }
        if (target_.enabled)
            cleared_ = false;
    }
}
} // namespace tea
