#include "GateEngine.h"
#include <algorithm>
#include <cmath>

namespace tea {
namespace {
float bounded(float x, float low, float high, float fallback) noexcept {
    return std::isfinite(x) ? std::clamp(x, low, high) : fallback;
}
float levelDb(float x) noexcept {
    return 20.0f * std::log10(std::max(x, 1.0e-6f));
}
float gain(float db) noexcept {
    return std::pow(10.0f, db * 0.05f);
}
float sample(float x) noexcept {
    return std::isfinite(x) ? std::clamp(x, -64.0f, 64.0f) : 0.0f;
}
float coefficient(double seconds, double rate) noexcept {
    return static_cast<float>(std::exp(-1.0 / (seconds * rate)));
}
float approach(float value, float target, float step) noexcept {
    return value + std::clamp(target - value, -step, step);
}
} // namespace

void GateEngine::prepare(double sampleRate, int maximumBlockSize) {
    (void)maximumBlockSize; // Rings are sample based; callback partition never limits capacity.
    rate_ = std::isfinite(sampleRate) ? std::clamp(sampleRate, 8000.0, 384000.0) : 48000.0;
    latency_ = static_cast<int>(std::lround(rate_ * 0.02));
    size_ = latency_ + 1;
    for (int c = 0; c < 2; ++c) {
        audio_[c].assign(size_, 0);
        levels_[c].assign(size_, 0);
        filtered_[c].assign(size_, 0);
    }
    rmsCoeff_ = coefficient(0.01, rate_);
    peakDecay_ = coefficient(0.01, rate_);
    noiseLearn_ = coefficient(1.0, rate_);
    noiseRise_ = coefficient(5.0, rate_);
    noiseFall_ = coefficient(0.5, rate_);
    fadeStep_ = static_cast<float>(1.0 / (0.005 * rate_));
    setParameters(p_);
    reset();
}

void GateEngine::setParameters(const GateParameters &p) noexcept {
    p_ = p;
    p_.thresholdDb = bounded(p.thresholdDb, -96, 0, -40);
    p_.hysteresisDb = bounded(p.hysteresisDb, 0, 24, 6);
    p_.rangeDb = bounded(p.rangeDb, 0, 100, 80);
    p_.ratio = bounded(p.ratio, 1, 100, 8);
    p_.attackMs = bounded(p.attackMs, 0.01f, 500, 1);
    p_.holdMs = bounded(p.holdMs, 0, 2000, 60);
    p_.releaseMs = bounded(p.releaseMs, 1, 5000, 120);
    p_.kneeDb = bounded(p.kneeDb, 0, 24, 3);
    p_.lookaheadMs = bounded(p.lookaheadMs, 0, 20, 3);
    p_.highpassHz = bounded(p.highpassHz, 0, 20000, 80);
    p_.lowpassHz = bounded(p.lowpassHz, 20, 24000, 12000);
    p_.detector = p.detector == 1 ? 1 : 0;
    p_.stereoLink = bounded(p.stereoLink, 0, 1, 1);
    p_.sidechainGainDb = bounded(p.sidechainGainDb, -36, 36, 0);
    p_.noiseMarginDb = bounded(p.noiseMarginDb, 0, 36, 12);
    p_.mix = bounded(p.mix, 0, 1, 1);
    p_.outputDb = bounded(p.outputDb, -24, 24, 0);
    lookahead_ = std::clamp(static_cast<int>(std::lround(p_.lookaheadMs * rate_ * 0.001)), 0, latency_);
    holdSamples_ = static_cast<int>(std::lround(p_.holdMs * rate_ * 0.001));
    attack_ = coefficient(p_.attackMs * 0.001, rate_);
    release_ = coefficient(p_.releaseMs * 0.001, rate_);
    hp_ = p_.highpassHz <= 0
              ? 0
              : static_cast<float>(
                    std::exp(-6.283185307179586 * std::min<double>(p_.highpassHz, rate_ * .45) / rate_));
    lp_ = p_.lowpassHz >= rate_ * .49
              ? 1
              : static_cast<float>(1.0 - std::exp(-6.283185307179586 * p_.lowpassHz / rate_));
    keyGain_ = gain(p_.sidechainGainDb);
    outputTarget_ = gain(p_.outputDb);
}

void GateEngine::reset() noexcept {
    for (int c = 0; c < 2; ++c) {
        std::fill(audio_[c].begin(), audio_[c].end(), 0);
        std::fill(levels_[c].begin(), levels_[c].end(), 0);
        std::fill(filtered_[c].begin(), filtered_[c].end(), 0);
    }
    hpX_.fill(0);
    hpY_.fill(0);
    lpY_.fill(0);
    rms_.fill(0);
    peak_.fill(0);
    hold_.fill(0);
    open_.fill(false);
    gainDb_.fill(p_.ratio == 1 ? 0 : -p_.rangeDb);
    convertedDb_ = gainDb_;
    for (int c = 0; c < 2; ++c)
        gainLinear_[c] = convertedGain_[c] = gain(convertedDb_[c]);
    write_ = 0;
    enabledBlend_ = p_.enabled ? 1.0f : 0.0f;
    listenBlend_ = p_.listen ? 1.0f : 0.0f;
    mix_ = p_.mix;
    outputGain_ = outputTarget_;
    inputDb_ = detectorDb_ = -120;
    reductionDb_ = 0;
    noiseDb_ = -70;
    thresholdDb_ = p_.adaptive ? noiseDb_ + p_.noiseMarginDb : p_.thresholdDb;
}

void GateEngine::process(float *const *channels, int channelCount, int samples,
                         const float *const *sidechain, int sidechainChannels) noexcept {
    if (!channels || samples <= 0 || channelCount <= 0 || size_ <= 0)
        return;
    const int count = std::min(channelCount, 2);
    const bool external = sidechain && sidechainChannels > 0 && sidechain[0];
    for (int n = 0; n < samples; ++n) {
        const int audioRead = (write_ + size_ - latency_) % size_;
        const int detectorRead = (write_ + size_ - latency_ + lookahead_) % size_;
        float dry[2]{}, key[2]{}, level[2]{};
        float inputPeak = 0;
        for (int c = 0; c < count; ++c) {
            const float in = channels[c] ? sample(channels[c][n]) : 0;
            inputPeak = std::max(inputPeak, std::abs(in));
            audio_[c][write_] = in;
            dry[c] = audio_[c][audioRead];
            const int keyChannel = std::min(c, sidechainChannels - 1);
            float sc = external && sidechain[keyChannel] ? sample(sidechain[keyChannel][n]) : in;
            sc *= keyGain_;
            const float high = hp_ == 0 ? sc : hp_ * (hpY_[c] + sc - hpX_[c]);
            hpX_[c] = sc;
            hpY_[c] = std::abs(high) < 1e-20f ? 0 : high;
            lpY_[c] += lp_ * (high - lpY_[c]);
            if (std::abs(lpY_[c]) < 1e-20f)
                lpY_[c] = 0;
            const float filtered = lpY_[c];
            rms_[c] = rmsCoeff_ * rms_[c] + (1 - rmsCoeff_) * filtered * filtered;
            if (rms_[c] < 1e-30f)
                rms_[c] = 0;
            peak_[c] = std::max(std::abs(filtered), peak_[c] * peakDecay_);
            if (peak_[c] < 1e-20f)
                peak_[c] = 0;
            levels_[c][write_] = p_.detector == 1 ? std::sqrt(rms_[c]) : peak_[c];
            filtered_[c][write_] = filtered;
            level[c] = levels_[c][detectorRead];
            key[c] = filtered_[c][audioRead];
        }
        const float maximum = *std::max_element(level, level + count);
        const float detectedDb = levelDb(maximum);
        // Automatic learning excludes an open gate; explicit Learn accepts any key as noise.
        if (p_.learn || (!open_[0] && !open_[1])) {
            const float target = std::clamp(detectedDb, -100.0f, 0.0f);
            const float c = p_.learn ? noiseLearn_ : (target > noiseDb_ ? noiseRise_ : noiseFall_);
            noiseDb_ = target + c * (noiseDb_ - target);
        }
        thresholdDb_ =
            p_.adaptive ? std::clamp(noiseDb_ + p_.noiseMarginDb, -90.0f, 0.0f) : p_.thresholdDb;
        enabledBlend_ = approach(enabledBlend_, p_.enabled ? 1.0f : 0.0f, fadeStep_);
        listenBlend_ = approach(listenBlend_, p_.listen ? 1.0f : 0.0f, fadeStep_);
        mix_ = approach(mix_, p_.mix, fadeStep_);
        outputGain_ = approach(outputGain_, outputTarget_, fadeStep_ * 16.0f);
        float maximumReduction = 0;
        for (int c = 0; c < count; ++c) {
            const float linked = level[c] + p_.stereoLink * (maximum - level[c]);
            const float detector = linked == maximum ? detectedDb : levelDb(linked);
            if (!open_[c] && detector >= thresholdDb_) {
                open_[c] = true;
                hold_[c] = holdSamples_;
            } else if (open_[c]) {
                if (detector >= thresholdDb_ - p_.hysteresisDb)
                    hold_[c] = holdSamples_;
                else if (hold_[c] > 0)
                    --hold_[c];
                else
                    open_[c] = false;
            }
            float deficit = thresholdDb_ - detector;
            if (p_.kneeDb > 0 && deficit > -p_.kneeDb * .5f && deficit < p_.kneeDb * .5f) {
                const float k = deficit + p_.kneeDb * .5f;
                deficit = k * k / (2 * p_.kneeDb);
            } else
                deficit = std::max(deficit, 0.0f);
            const float target = open_[c] ? 0.0f : -std::min(p_.rangeDb, deficit * (p_.ratio - 1));
            if (target != convertedDb_[c]) {
                convertedDb_[c] = target;
                convertedGain_[c] = gain(target);
            }
            // Attack follows amplitude: three time constants recover 95% of a
            // consonant regardless of the closed range. dB attack made a 100 dB
            // gate much slower to open than a 20 dB gate at the same setting.
            if (convertedGain_[c] > gainLinear_[c]) {
                gainLinear_[c] = convertedGain_[c] + attack_ * (gainLinear_[c] - convertedGain_[c]);
                if (std::abs(gainLinear_[c] - convertedGain_[c]) < 1e-6f) {
                    gainLinear_[c] = convertedGain_[c];
                    gainDb_[c] = target;
                } else
                    gainDb_[c] = levelDb(gainLinear_[c]);
            } else if (gainDb_[c] != target) {
                // Retain the perceptually even dB release for natural phrase tails.
                gainDb_[c] = target + release_ * (gainDb_[c] - target);
                if (std::abs(gainDb_[c] - target) < 1e-5f)
                    gainDb_[c] = target;
                gainLinear_[c] = gain(gainDb_[c]);
            }
            maximumReduction = std::max(maximumReduction, -gainDb_[c]);
            const float gated = dry[c] * gainLinear_[c];
            const float wet = gated + listenBlend_ * (key[c] - gated);
            const float effected = (dry[c] + mix_ * (wet - dry[c])) * outputGain_;
            const float out = enabledBlend_ == 0 ? dry[c] : dry[c] + enabledBlend_ * (effected - dry[c]);
            if (channels[c])
                channels[c][n] = sample(out);
        }
        if (count == 1) {
            open_[1] = false;
            hold_[1] = 0;
        }
        // Input level is an end-of-callback readout, not a detector state.
        if (n == samples - 1)
            inputDb_ = levelDb(inputPeak);
        detectorDb_ = detectedDb;
        reductionDb_ = maximumReduction * enabledBlend_;
        if (++write_ == size_)
            write_ = 0;
    }
}
} // namespace tea
