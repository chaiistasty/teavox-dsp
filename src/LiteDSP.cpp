#include <cstddef>
#include "LiteDSP.h"
#include <algorithm>
#include <cmath>

namespace teal {
namespace {
constexpr double pi = 3.14159265358979323846;
float bounded(float value, float low, float high, float fallback = 0) noexcept {
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}
float move(float value, float target, float k) noexcept {
    const float result = value + k * (target - value);
    // Float rounding can stall before the absolute tolerance (for example at
    // 0.9999785 on a fade to 1), preventing settled-bypass history invalidation.
    return result == value || std::abs(result - target) < 1.e-7f ? target : result;
}
double rate(double sr) noexcept {
    return std::isfinite(sr) ? std::clamp(sr, 8000., 192000.) : 48000.;
}
} // namespace
void Chain::Line::prepare(int size) {
    samples.assign(static_cast<std::size_t>(size), 0);
    reset();
}
float Chain::Line::read(float distance) const noexcept {
    distance = std::clamp(distance, 1.f, static_cast<float>(samples.size() - 2));
    if (distance > valid)
        return 0;
    float position = static_cast<float>(index) - distance;
    if (position < 0)
        position += static_cast<float>(samples.size());
    const int a = static_cast<int>(position), b = (a + 1) % static_cast<int>(samples.size());
    return samples[static_cast<std::size_t>(a)] +
           (position - a) *
               (samples[static_cast<std::size_t>(b)] - samples[static_cast<std::size_t>(a)]);
}
void Chain::Line::push(float value) noexcept {
    samples[static_cast<std::size_t>(index)] = value;
    if (++index == static_cast<int>(samples.size()))
        index = 0;
    valid = std::min(valid + 1, static_cast<int>(samples.size()));
}
int Chain::latencyFor(double sr) noexcept {
    return 256 * std::max(1, static_cast<int>(std::lround(rate(sr) / 6000.)));
}
void Chain::prepare(double sampleRate) {
    sr_ = rate(sampleRate);
    decimationFactor_ = std::max(1, static_cast<int>(std::lround(sr_ / 6000.)));
    latency_ = latencyFor(sr_);
    for (auto &line : pitch_)
        line.prepare(latency_ * 3 + 8);
    for (auto &line : echo_)
        line.prepare(static_cast<int>(sr_ * .81) + 8);
    constexpr double times[]{.0297, .0371, .0411, .0437};
    for (std::size_t i = 0; i < comb_.size(); ++i) {
        combLength_[i] = static_cast<int>(sr_ * times[i]);
        comb_[i].prepare(combLength_[i] + 4);
    }
    filterK_ = static_cast<float>(1 - std::exp(-2 * pi * 1600 / sr_));
    smooth_ = static_cast<float>(1 - std::exp(-1 / (.015 * sr_)));
    attack_ = static_cast<float>(1 - std::exp(-1 / (.008 * sr_)));
    release_ = static_cast<float>(1 - std::exp(-1 / (.12 * sr_)));
    reset();
}
void Chain::reset() noexcept {
    for (auto &line : pitch_)
        line.reset();
    for (auto &line : echo_)
        line.reset();
    for (auto &line : comb_)
        line.reset();
    damp_.fill(0);
    echoLow_.fill(0);
    history_.fill(0);
    analysis_.fill(0);
    difference_.fill(0);
    decimation_ = historyIndex_ = historyCount_ = controlLeft_ = 0;
    analyseLeft_ = 72;
    phase_ = .5;
    filter_ = filter2_ = correction_ = wantedCorrection_ = envelope_ = 0;
    compGain_ = wantedCompGain_ = 1;
    voiced_ = false;
    first_ = true;
    bypassCleared_ = false;
}
void Chain::set(const Settings &settings) noexcept {
    target_ = settings;
    target_.key = std::clamp(settings.key, 0, 11);
    target_.scale = std::clamp(settings.scale, 0, 2);
    target_.amount = bounded(settings.amount, 0, 1);
    target_.speedMs = bounded(settings.speedMs, 5, 200, 60);
    target_.compression = bounded(settings.compression, 0, 1);
    target_.outputDb = bounded(settings.outputDb, -18, 6);
    target_.delayMs = bounded(settings.delayMs, 60, 750, 300);
    target_.feedback = bounded(settings.feedback, 0, .72f, .25f);
    target_.delayMix = bounded(settings.delayMix, 0, .5f);
    target_.room = bounded(settings.room, 0, 1);
    target_.reverbMix = bounded(settings.reverbMix, 0, .5f);
    retune_ = static_cast<float>(1 - std::exp(-1 / (sr_ * target_.speedMs * .001)));
    if (first_) {
        amount_ = target_.amount;
        compression_ = target_.compression;
        output_ = std::pow(10.f, target_.outputDb * .05f);
        delaySamples_ = static_cast<float>(sr_ * target_.delayMs * .001);
        feedback_ = target_.feedback;
        room_ = target_.room;
        tuneWet_ = target_.tune ? 1.f : 0.f;
        compWet_ = target_.compressor ? 1.f : 0.f;
        delayWet_ = target_.delay ? target_.delayMix : 0;
        verbWet_ = target_.reverb ? target_.reverbMix : 0;
        bypassWet_ = target_.bypass ? 1.f : 0.f;
        first_ = false;
    }
}
float Chain::nearest(float midi) const noexcept {
    constexpr unsigned masks[]{0xfff, 0xab5, 0x5ad};
    const auto mask = masks[target_.scale];
    float best = std::round(midi), distance = 100;
    for (int note = static_cast<int>(std::floor(midi)) - 6;
         note <= static_cast<int>(std::ceil(midi)) + 6; ++note) {
        const int pc = ((note - target_.key) % 12 + 12) % 12;
        const float d = std::abs(midi - note);
        if ((mask & (1u << pc)) && d < distance) {
            distance = d;
            best = static_cast<float>(note);
        }
    }
    return best;
}
void Chain::analyse() noexcept {
    voiced_ = false;
    wantedCorrection_ = 0;
    if (!target_.tune || target_.bypass || historyCount_ < 256)
        return;
    for (int i = 0; i < 256; ++i)
        analysis_[i] = history_[(historyIndex_ + i) & 255];
    double energy = 0;
    for (int i = 128; i < 256; ++i)
        energy += analysis_[i] * analysis_[i];
    if (energy < 1.e-5)
        return;
    const double ar = sr_ / decimationFactor_;
    const int minLag = std::max(2, static_cast<int>(ar / 1000)),
              maxLag = std::min(125, static_cast<int>(ar / 55));
    double total = 0;
    difference_[0] = 1;
    for (int lag = 1; lag <= maxLag + 1; ++lag) {
        double sum = 0;
        for (int i = 128; i < 256; ++i) {
            const double delta = analysis_[i] - analysis_[i - lag];
            sum += delta * delta;
        }
        total += sum;
        difference_[lag] = total > 1.e-20 ? static_cast<float>(sum * lag / total) : 1;
        if (lag > minLag && difference_[lag - 1] < .16f && difference_[lag] >= difference_[lag - 1]) {
            const int n = lag - 1;
            // Refine the raw trough: normalising before interpolation biases short periods.
            float raw[3]{};
            for (int k = 0; k < 3; ++k)
                for (int i = 128; i < 256; ++i) {
                    const float delta = analysis_[i] - analysis_[i - n - k + 1];
                    raw[k] += delta * delta;
                }
            const float a = raw[0], b = raw[1], c = raw[2], den = a - 2 * b + c;
            const float fraction =
                n + (std::abs(den) > 1.e-8f ? std::clamp(.5f * (a - c) / den, -.5f, .5f) : 0);
            const float hz = static_cast<float>(ar / fraction), midi = 69 + 12 * std::log2(hz / 440);
            wantedCorrection_ = std::clamp(nearest(midi) - midi, -2.f, 2.f);
            voiced_ = true;
            if (tuneWet_ < .001f || grain_ < 1)
                grain_ = 2 * static_cast<float>(sr_) / hz;
            // A fixed span avoids pitch modulation caused by moving grain lengths.
            if (correction_ == 0)
                grain_ = 2 * static_cast<float>(sr_) / hz;
            return;
        }
    }
}
void Chain::process(float *const *channels, int channelCount, int sampleCount) noexcept {
    if (!channels || channelCount <= 0 || sampleCount <= 0 || pitch_[0].samples.empty())
        return;
    const int count = std::min(channelCount, 2);
    const float targetOutput = std::pow(10.f, target_.outputDb * .05f),
                echoK = static_cast<float>(1 - std::exp(-2 * pi * 4200 / sr_));
    const float compThreshold = std::pow(10.f, (-6.f - 24.f * target_.compression) * .05f),
                compExponent = 1 - 1 / (2 + 3 * target_.compression);
    for (int i = 0; i < sampleCount; ++i) {
        std::array<float, 2> dry{}, signal{};
        for (int ch = 0; ch < count; ++ch) {
            const float value = channels[ch] ? bounded(channels[ch][i], -8, 8) : 0;
            dry[ch] = pitch_[ch].read(static_cast<float>(latency_));
            pitch_[ch].push(value);
            signal[ch] = value;
        }
        if (target_.bypass && bypassWet_ == 1) {
            // Bypass must not freeze old vocals in the feedback buffers. Logical
            // invalidation is constant-time and leaves the dry latency line alive.
            if (!bypassCleared_) {
                for (auto &line : echo_)
                    line.reset();
                for (auto &line : comb_)
                    line.reset();
                damp_.fill(0);
                echoLow_.fill(0);
                filter_ = filter2_ = 0;
                decimation_ = historyIndex_ = historyCount_ = 0;
                analyseLeft_ = 72;
                voiced_ = false;
                wantedCorrection_ = correction_ = tuneWet_ = 0;
                phase_ = .5;
                envelope_ = 0;
                compGain_ = wantedCompGain_ = 1;
                controlLeft_ = 0;
                bypassCleared_ = true;
            }
            for (int ch = 0; ch < count; ++ch)
                if (channels[ch])
                    channels[ch][i] = dry[ch];
            continue;
        }
        bypassCleared_ = false;
        const bool tuning = target_.tune && !target_.bypass;
        if (tuning || tuneWet_ > 0) {
            filter_ = move(filter_, signal[0], filterK_);
            filter2_ = move(filter2_, filter_, filterK_);
            if (++decimation_ == decimationFactor_) {
                decimation_ = 0;
                history_[historyIndex_] = filter2_;
                historyIndex_ = (historyIndex_ + 1) & 255;
                historyCount_ = std::min(historyCount_ + 1, 256);
                if (--analyseLeft_ == 0) {
                    analyse();
                    analyseLeft_ = 72;
                }
            }
        }
        amount_ = move(amount_, target_.amount, smooth_);
        correction_ = move(correction_, voiced_ ? wantedCorrection_ * amount_ : 0, retune_);
        tuneWet_ =
            move(tuneWet_, tuning && voiced_ && std::abs(correction_) > .0001f ? 1.f : 0.f, smooth_);
        for (int ch = 0; ch < count; ++ch)
            signal[ch] = dry[ch];
        if (tuneWet_ > 0) {
            const auto other = phase_ >= .5 ? phase_ - .5 : phase_ + .5;
            const float weight = static_cast<float>(1 - std::abs(2 * phase_ - 1));
            for (int ch = 0; ch < count; ++ch) {
                const float shifted =
                    weight * pitch_[ch].read(latency_ + static_cast<float>(phase_ - .5) * grain_ + 1) +
                    (1 - weight) *
                        pitch_[ch].read(latency_ + static_cast<float>(other - .5) * grain_ + 1);
                signal[ch] += tuneWet_ * (shifted - dry[ch]);
            }
            phase_ += (1 - std::pow(2., correction_ / 12.)) / grain_;
            phase_ -= std::floor(phase_);
        } else
            phase_ = .5;
        compWet_ = move(compWet_, target_.compressor ? 1.f : 0.f, smooth_);
        if (compWet_ > 0) {
            const float level =
                count == 2 ? std::max(std::abs(signal[0]), std::abs(signal[1])) : std::abs(signal[0]);
            envelope_ = move(envelope_, level, level > envelope_ ? attack_ : release_);
            if (--controlLeft_ <= 0) {
                wantedCompGain_ =
                    envelope_ > compThreshold
                        ? std::pow(compThreshold / std::max(envelope_, 1.e-10f), compExponent)
                        : 1;
                controlLeft_ = 8;
            }
            compGain_ = move(compGain_, wantedCompGain_, attack_);
            for (int ch = 0; ch < count; ++ch)
                signal[ch] *= 1 + compWet_ * (compGain_ - 1);
        }
        delayWet_ = move(delayWet_, target_.delay ? target_.delayMix : 0, smooth_);
        feedback_ = move(feedback_, target_.feedback, smooth_);
        delaySamples_ = move(delaySamples_, static_cast<float>(sr_ * target_.delayMs * .001), smooth_);
        if (delayWet_ > 0) {
            for (int ch = 0; ch < count; ++ch) {
                const float echo = echo_[ch].read(delaySamples_);
                echoLow_[ch] = move(echoLow_[ch], echo, echoK);
                echo_[ch].push(bounded(signal[ch] + feedback_ * echoLow_[ch], -8, 8));
                signal[ch] = (1 - delayWet_) * signal[ch] + delayWet_ * echoLow_[ch];
            }
        } else {
            for (auto &line : echo_)
                line.reset();
            echoLow_.fill(0);
        }
        verbWet_ = move(verbWet_, target_.reverb ? target_.reverbMix : 0, smooth_);
        room_ = move(room_, target_.room, smooth_);
        if (verbWet_ > 0) {
            const float input = count == 2 ? .5f * (signal[0] + signal[1]) : signal[0];
            std::array<float, 4> taps{};
            for (std::size_t n = 0; n < comb_.size(); ++n) {
                taps[n] = comb_[n].read(static_cast<float>(combLength_[n]));
                damp_[n] = move(damp_[n], taps[n], echoK * .5f);
                comb_[n].push(bounded(input + (.58f + .28f * room_) * damp_[n], -8, 8));
            }
            const float left = .35f * (taps[0] + taps[2]), right = .35f * (taps[1] + taps[3]);
            signal[0] =
                (1 - verbWet_) * signal[0] + verbWet_ * (count == 1 ? .5f * (left + right) : left);
            if (count == 2)
                signal[1] = (1 - verbWet_) * signal[1] + verbWet_ * right;
        } else {
            for (auto &line : comb_)
                line.reset();
            damp_.fill(0);
        }
        output_ = move(output_, targetOutput, smooth_);
        bypassWet_ = move(bypassWet_, target_.bypass ? 1.f : 0.f, smooth_);
        for (int ch = 0; ch < count; ++ch)
            if (channels[ch])
                channels[ch][i] =
                    bypassWet_ == 1
                        ? dry[ch]
                        : bounded(signal[ch] * output_ + bypassWet_ * (dry[ch] - signal[ch] * output_),
                                  -8, 8);
    }
}
} // namespace teal
