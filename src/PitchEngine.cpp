#include <cstddef>
#include "PitchEngine.h"
#include <algorithm>
#include <cmath>
namespace tea {
namespace {
constexpr double pi = 3.14159265358979323846;
constexpr float minimumWeight = 1.e-4f;
float finiteClamp(float x, float lo, float hi, float fallback) {
    return std::isfinite(x) ? std::clamp(x, lo, hi) : fallback;
}
} // namespace
void PitchEngine::prepare(double sr, int) {
    if (!synthesis_)
        synthesis_ = std::make_unique<SynthesisStorage>();
    maths_.prepare();
    rateSupported_ = std::isfinite(sr) && sr >= 8000 && sr <= 384000;
    // Never reinterpret a high-rate stream as 96kHz. Out-of-range rates stay dry.
    sampleRate_ = rateSupported_ ? sr : 48000;
    decimationFactor_ = std::max(1, static_cast<int>(std::lround(sampleRate_ / 12000)));
    analysisInterval_ = 64 * decimationFactor_;
    latency_ = 512 * decimationFactor_;
    handoffSamples_ = std::max(1, int(std::lround(.002 * sampleRate_)));
    handoffScale_ = 1.f / float(handoffSamples_);
    filterCoefficient_ = static_cast<float>(1 - std::exp(-2 * pi * 1800 / sampleRate_));
    smoothCoefficient_ = static_cast<float>(1 - std::exp(-1 / (0.005 * sampleRate_)));
    setParameters(parameters_);
    reset();
}
void PitchEngine::setParameters(const PitchParameters &p) {
    parameters_ = p;
    parameters_.key = ((p.key % 12) + 12) % 12;
    parameters_.scale = std::clamp(p.scale, 0, 5);
    parameters_.customMask &= 0x0fff;
    parameters_.retuneMs = finiteClamp(p.retuneMs, 0, 1000, 30);
    parameters_.amount = finiteClamp(p.amount, 0, 1, 1);
    parameters_.humanize = finiteClamp(p.humanize, 0, 1, 0.2f);
    parameters_.tracking = finiteClamp(p.tracking, 0, 1, 0.5f);
    parameters_.transposeSemitones = finiteClamp(p.transposeSemitones, -12, 12, 0);
    parameters_.vibratoCents = finiteClamp(p.vibratoCents, 0, 100, 0);
    parameters_.vibratoRateHz = finiteClamp(p.vibratoRateHz, 0.1f, 12, 5);
    parameters_.midiTargetMidi = finiteClamp(p.midiTargetMidi, -1, 127, -1);
    const float ms = parameters_.retuneMs;
    retuneCoefficient_ =
        ms < 0.1f ? 1 : static_cast<float>(1 - std::exp(-1 / (sampleRate_ * ms * 0.001)));
}
void PitchEngine::reset() {
    for (auto &channel : delay_)
        channel.fill(0);
    for (auto &channel : history_)
        channel.fill(0);
    analysis_.fill(0);
    difference_.fill(0);
    correctionHistory_.fill(0);
    voiceHistory_.fill(0);
    if (synthesis_) {
        synthesis_->pitchHistory.fill(-1);
        synthesis_->weight.fill(0);
        for (auto &channel : synthesis_->audio)
            channel.fill(0);
    }
    synthesisCountdown_ = 0;
    lastMark_ = -1;
    synthesisCorrection_ = synthesisBlend_ = 0;
    supportedSamples_ = 0;
    sampleTime_ = 0;
    lastPitchTime_ = -1;
    lastPitch_ = -1;
    confidence_ = 0;
    write_ = historyWrite_ = decimation_ = historyCount_ = 0;
    analysisCountdown_ = analysisInterval_;
    detected_ = target_ = -1;
    correction_ = wet_ = 0;
    lowpass1_ = {};
    lowpass2_ = {};
    detectedChannel_ = lastMarkChannel_ = 0;
    phase_ = 0.5;
    vibratoPhase_ = 0;
    period_ = static_cast<float>(sampleRate_ / 200);
    grainLength_ = period_ * 2;
}
float PitchEngine::nearestNote(float pitch) const {
    // Named masks follow key; Custom uses absolute C..B pitch classes.
    constexpr std::uint16_t masks[] = {0x0fff, 0x0ab5, 0x05ad, 0x0295, 0x06ad};
    const auto mask = parameters_.scale == 5 ? parameters_.customMask : masks[parameters_.scale];
    if (mask == 0)
        return pitch; // Empty custom scales leave correction neutral.
    if (mask == 0x0fff)
        return std::round(pitch);
    int best = static_cast<int>(std::lround(pitch));
    float distance = 100;
    for (int note = static_cast<int>(std::floor(pitch)) - 6;
         note <= static_cast<int>(std::ceil(pitch)) + 6; ++note) {
        const int root = parameters_.scale == 5 ? 0 : parameters_.key;
        const int degree = ((note - root) % 12 + 12) % 12;
        const float d = std::abs(pitch - note);
        if ((mask & (1u << degree)) && d < distance) {
            best = note;
            distance = d;
        }
    }
    return static_cast<float>(best);
}
void PitchEngine::analyse(int channels) {
    if ((!parameters_.enabled && !parameters_.analyseWhenBypassed) || !rateSupported_) {
        detected_ = target_ = -1;
        confidence_ = 0;
        lastPitch_ = -1;
        return;
    }
    // Do not wait for an unrelated 512-sample history when the current
    // comparison already contains a complete window plus its candidate lag.
    if (historyCount_ < 272)
        return;
    constexpr int window = 256;
    // Preserve left-channel tracking and antiphase rejection. Only fall back
    // to the other channel if the preferred one is below the existing floor.
    double energy = 0;
    for (int ch = 0; ch < channels; ++ch) {
        detectedChannel_ = ch;
        for (int i = 0; i < historySize; ++i)
            analysis_[i] = history_[ch][(historyWrite_ + i) % historySize];
        energy = 0;
        for (int i = 0; i < window; ++i)
            energy += analysis_[historySize - window + i] * analysis_[historySize - window + i];
        if (energy / window >= 1.0e-8)
            break;
    }
    if (energy / window < 1.0e-8) {
        detected_ = target_ = -1;
        confidence_ = 0;
        lastPitch_ = -1;
        return;
    }
    const double analysisRate = sampleRate_ / decimationFactor_;
    const int minLag = std::max(2, static_cast<int>(analysisRate / 1000));
    const int maxLag = std::min(historyCount_ - window - 2, static_cast<int>(analysisRate / 55));
    double cumulative = 0;
    difference_[0] = 1;
    const float threshold = 0.1f + parameters_.tracking * 0.16f;
    int lag = -1;
    // Adjacent lags are independent. Accumulate four in parallel while keeping
    // each float subtraction, double sum and the sequential trough search intact.
    // maxLag+1 < historySize-window, so rounding up still fits the history.
    constexpr int width = 4;
    static_assert((historySize - window) % width == 0);
    std::array<double, width> sums{};
    int groupEnd = 0;
    const auto differenceSum = [&](int candidate) {
        const int end = ((candidate + width - 1) / width) * width;
        if (end != groupEnd) {
            groupEnd = end;
            std::array<double, width> partial{};
            for (int i = historySize - window; i < historySize; ++i) {
                const float sample = analysis_[std::size_t(i)];
                for (int lane = 0; lane < width; ++lane) {
                    const double delta = sample - analysis_[std::size_t(i - end + lane)];
                    partial[std::size_t(lane)] += delta * delta;
                }
            }
            sums = partial;
        }
        return sums[std::size_t(end - candidate)];
    };
    // Start at the first qualified minimum; only weak troughs need the bounded
    // harmonic reconsideration below.
    for (int candidate = 1; candidate <= maxLag + 1; ++candidate) {
        const double sum = differenceSum(candidate);
        cumulative += sum;
        difference_[candidate] =
            cumulative > 1.0e-20 ? static_cast<float>(sum * candidate / cumulative) : 1;
        if (candidate > minLag && difference_[candidate - 1] < threshold &&
            difference_[candidate] >= difference_[candidate - 1]) {
            lag = candidate - 1;
            break;
        }
    }
    if (lag < 0) {
        detected_ = target_ = -1;
        confidence_ = 0;
        lastPitch_ = -1;
        return;
    }
    const auto trough = [&](int index) {
        const float a = difference_[index - 1], b = difference_[index], c = difference_[index + 1];
        const float denominator = a - 2 * b + c;
        const float offset =
            denominator > 1.e-10f ? std::clamp(.5f * (a - c) / denominator, -.5f, .5f) : 0.f;
        return std::array<float, 2>{{index + offset, std::max(0.f, b - .25f * (a - c) * offset)}};
    };
    const auto firstTrough = trough(lag);
    // A formant can make YIN's first qualifying trough a second/third harmonic.
    // Reconsider only weak troughs with a substantially stronger full period.
    // Interpolated depth avoids dividing a pure sine just because its exact
    // period falls halfway between two samples.
    if (firstTrough[1] > .02f) {
        const int end = std::min(maxLag + 1, int(std::ceil(firstTrough[0] * 3)) + 3);
        for (int candidate = lag + 2; candidate <= end; ++candidate) {
            const double sum = differenceSum(candidate);
            cumulative += sum;
            difference_[candidate] = cumulative > 1.e-20 ? float(sum * candidate / cumulative) : 1.f;
        }
        for (int candidate = lag + 2; candidate < end; ++candidate) {
            if (difference_[candidate] > difference_[candidate - 1] ||
                difference_[candidate] > difference_[candidate + 1])
                continue;
            const auto next = trough(candidate);
            // Include noninteger period relations (e.g.3/2), and retain the
            // earliest strong period rather than a longer suboctave trough.
            if (next[1] < firstTrough[1] * .25f && firstTrough[1] - next[1] > .02f) {
                lag = candidate;
                break;
            }
        }
    }
    const float a = difference_[lag - 1], b = difference_[lag], c = difference_[lag + 1];
    const float denominator = a - 2 * b + c;
    const float fractional =
        lag +
        (std::abs(denominator) > 1.0e-10f ? std::clamp(0.5f * (a - c) / denominator, -0.5f, 0.5f) : 0);
    const double hz = analysisRate / fractional;
    detected_ = static_cast<float>(69 + 12 * std::log2(hz / 440));
    confidence_ = std::clamp(1 - b, 0.0f, 1.0f);
    const float selected =
        parameters_.midiTargetMidi >= 0 ? parameters_.midiTargetMidi : nearestNote(detected_);
    target_ = selected + parameters_.transposeSemitones;
    // YIN's comparison pairs describe their midpoint, not the newest input sample.
    // Store decisions at that source time, then consume them with the delayed audio.
    const auto pitchTime =
        sampleTime_ -
        static_cast<std::int64_t>(
            std::lround(((window - 1 + fractional) * 0.5) * decimationFactor_ + 2 / filterCoefficient_));
    // A long unvoiced gap must never create unbounded audio-thread catch-up work.
    const auto oldestUseful = std::max<std::int64_t>(0, sampleTime_ - latency_);
    const auto first = std::max(oldestUseful, lastPitchTime_ + 1);
    for (auto t = first; t <= pitchTime; ++t) {
        const float fraction = lastPitch_ < 0 || pitchTime <= lastPitchTime_
                                   ? 1.0f
                                   : static_cast<float>(t - lastPitchTime_) /
                                         static_cast<float>(pitchTime - lastPitchTime_);
        const float pitch =
            lastPitch_ < 0 ? detected_ : lastPitch_ + fraction * (detected_ - lastPitch_);
        correctionHistory_[t & (ringSize - 1)] = correctionFor(pitch);
        // Zero denotes unvoiced. A voiced decision carries its reference channel.
        voiceHistory_[t & (ringSize - 1)] = static_cast<std::uint8_t>(1 + detectedChannel_);
        synthesis_->pitchHistory[t & (ringSize - 1)] = pitch;
    }
    lastPitchTime_ = pitchTime;
    lastPitch_ = detected_;
    period_ = static_cast<float>(sampleRate_ / hz);
}
float PitchEngine::correctionFor(float pitch) const {
    const float selected =
        parameters_.midiTargetMidi >= 0 ? parameters_.midiTargetMidi : nearestNote(pitch);
    float delta = selected - pitch;
    if (std::abs(delta) < 0.35f)
        delta *= 1 - 0.5f * parameters_.humanize;
    return std::clamp((delta + parameters_.transposeSemitones) * parameters_.amount, -12.0f, 12.0f);
}
float PitchEngine::readDelay(int channel, float delay) const {
    float pos = static_cast<float>(write_) - delay;
    if (pos < 0)
        pos += ringSize;
    const int i = static_cast<int>(pos);
    const float fraction = pos - i;
    // Four-point Lagrange retains upper harmonics during fractional resampling;
    // linear interpolation progressively dulls them as the read phase moves.
    const float a = delay_[channel][(i - 1) & (ringSize - 1)], b = delay_[channel][i & (ringSize - 1)];
    const float c = delay_[channel][(i + 1) & (ringSize - 1)],
                d = delay_[channel][(i + 2) & (ringSize - 1)];
    const float first = (-2 * a - 3 * b + 6 * c - d) / 6;
    const float second = (a - 2 * b + c) * .5f;
    const float third = (-a + 3 * b - 3 * c + d) / 6;
    return b + fraction * (first + fraction * (second + fraction * third));
}
void PitchEngine::synthesize(int channels) {
    // A grain spans two source periods. Half of the fixed latency lets us read
    // both sides of its epoch and write its complete future window causally.
    if (--synthesisCountdown_ > 0)
        return;
    const int lead = latency_ / 2;
    const int control = (write_ + lead - latency_) & (ringSize - 1);
    const auto controlTime = sampleTime_ + lead - latency_;
    float pitch = synthesis_->pitchHistory[control], wanted = correctionHistory_[control];
    bool known = voiceHistory_[control] > 0;
    // At low F0, YIN's midpoint plus one analysis hop can fall just behind
    // this look-ahead epoch. Continue the last voiced decision for at most
    // one hop, without pausing the synthesis clock or bridging unvoiced gaps.
    if (!known && lastPitch_ >= 0 && controlTime >= lastPitchTime_ &&
        controlTime - lastPitchTime_ <= analysisInterval_) {
        pitch = lastPitch_;
        wanted = correctionFor(pitch);
        known = true;
    }
    if (!parameters_.enabled || !known || pitch < 0 || parameters_.amount == 0 ||
        parameters_.transposeSemitones != 0) {
        synthesisCountdown_ = 64;
        lastMark_ = -1;
        return;
    }
    const int sourceChannel = std::min(
        channels - 1, voiceHistory_[control] ? int(voiceHistory_[control]) - 1 : detectedChannel_);
    if (sourceChannel != lastMarkChannel_) {
        lastMark_ = -1;
        lastMarkChannel_ = sourceChannel;
    }
    const float period = float(sampleRate_ / (440 * std::exp2((pitch - 69) / 12.)));
    if (period > lead - 4 || period < 8) {
        synthesisCountdown_ = 64;
        lastMark_ = -1;
        return;
    }
    const float k = parameters_.retuneMs < .1f
                        ? 1.f
                        : float(1 - std::exp(-period / (sampleRate_ * parameters_.retuneMs * .001)));
    synthesisCorrection_ += k * (wanted - synthesisCorrection_);
    if (std::abs(synthesisCorrection_) > 4) {
        synthesisCountdown_ = 64;
        lastMark_ = -1;
        return;
    }
    const double centre = double(sampleTime_) + lead + synthesisCountdown_;
    const double source = centre - latency_;
    double predicted = source;
    if (lastMark_ >= 0)
        predicted = lastMark_ + std::round((source - lastMark_) / period) * period;
    const int radius = int(period * (lastMark_ < 0 ? .5 : .22));
    // When the nearest epoch's complete grain is not available yet, use its
    // previous source cycle. Truncating the search at the write head selects
    // a moving boundary instead of a pitch epoch and leaves the note untuned.
    if (predicted + radius + period + 2 > sampleTime_)
        predicted -= period;
    // Follow a consistent waveform epoch as the vocal formants change. Picking
    // the largest peak alone can jump between harmonics inside a source cycle.
    std::array<float, 32> reference{};
    double referenceSum = 0, referenceSquare = 0;
    if (lastMark_ >= 0)
        for (std::size_t j = 0; j < reference.size(); ++j) {
            const double offset = (double(j) + .5) / reference.size() - .5;
            const float x = readDelay(sourceChannel, float(sampleTime_ - lastMark_ - offset * period));
            reference[j] = x;
            referenceSum += x;
            referenceSquare += x * x;
        }
    double mark = predicted;
    float peak = -1e30f;
    for (int k = -radius; k <= radius; ++k) {
        double t = predicted + k;
        if (t < 1 || t + period + 2 > sampleTime_)
            continue;
        const float value = readDelay(sourceChannel, float(sampleTime_ - t));
        const float left = readDelay(sourceChannel, float(sampleTime_ - t + 1)),
                    right = readDelay(sourceChannel, float(sampleTime_ - t - 1));
        // A flat/clipped plateau is not a separate epoch at every sample.
        if (value < left || value < right || !(value > left || value > right))
            continue;
        float score = value;
        if (lastMark_ >= 0) {
            double sum = 0, square = 0, cross = 0;
            for (std::size_t j = 0; j < reference.size(); ++j) {
                const double offset = (double(j) + .5) / reference.size() - .5;
                const float x = readDelay(sourceChannel, float(sampleTime_ - t - offset * period));
                sum += x;
                square += x * x;
                cross += x * reference[j];
            }
            const double variance = std::max(0., square - sum * sum / reference.size());
            const double referenceVariance =
                std::max(0., referenceSquare - referenceSum * referenceSum / reference.size());
            score = float((cross - sum * referenceSum / reference.size()) /
                          std::sqrt(variance * referenceVariance + 1.e-30));
            score -= .02f * float(std::abs(t - predicted) / period);
        }
        if (score > peak) {
            peak = score;
            mark = t;
        }
    }
    if (peak < -1e20f) {
        synthesisCountdown_ = 64;
        return;
    }
    // Subsample epoch refinement avoids grain-to-grain timing quantization.
    const float a = readDelay(sourceChannel, float(sampleTime_ - mark + 1));
    const float b = readDelay(sourceChannel, float(sampleTime_ - mark));
    const float c = readDelay(sourceChannel, float(sampleTime_ - mark - 1));
    const float denominator = a - 2 * b + c;
    if (denominator < -1e-8f)
        mark += std::clamp(.5f * (a - c) / denominator, -.5f, .5f);
    lastMark_ = mark;
    const int half = int(std::ceil(period));
    for (int k = -half; k <= half; ++k) {
        const double out = std::floor(centre) + k, relative = out - centre;
        if (out < sampleTime_ || std::abs(relative) >= period)
            continue;
        const float weight = maths_.window((relative / period + 1) * .5);
        const int index = int(std::int64_t(out)) & (synthesisSize - 1);
        for (int ch = 0; ch < channels; ++ch)
            synthesis_->audio[ch][index] += weight * readDelay(ch, float(sampleTime_ - mark - relative));
        synthesis_->weight[index] += weight;
    }
    synthesisCountdown_ += period / maths_.ratio(synthesisCorrection_);
}
void PitchEngine::process(float *const *channels, int numChannels, int numSamples) {
    if (!channels || numChannels <= 0 || numSamples <= 0 || !synthesis_)
        return;
    const int count = std::min(2, numChannels);
    for (int i = 0; i < numSamples; ++i) {
        correctionHistory_[write_] = 0;
        voiceHistory_[write_] = 0;
        synthesis_->pitchHistory[write_] = -1;
        for (int ch = 0; ch < count; ++ch) {
            float x = channels[ch] ? channels[ch][i] : 0;
            if (!std::isfinite(x))
                x = 0;
            // Preserve the incoming audio, including the latency-only path.
            // The detector's working range must not limit the delayed signal.
            delay_[ch][write_] = x;
            const float detector = std::clamp(x, -16.0f, 16.0f);
            lowpass1_[ch] += filterCoefficient_ * (detector - lowpass1_[ch]);
            lowpass2_[ch] += filterCoefficient_ * (lowpass1_[ch] - lowpass2_[ch]);
            if (std::abs(lowpass1_[ch]) < 1.0e-20f)
                lowpass1_[ch] = 0;
            if (std::abs(lowpass2_[ch]) < 1.0e-20f)
                lowpass2_[ch] = 0;
        }
        if (++decimation_ == decimationFactor_) {
            decimation_ = 0;
            for (int ch = 0; ch < count; ++ch)
                history_[ch][historyWrite_] = lowpass2_[ch];
            historyWrite_ = (historyWrite_ + 1) % historySize;
            historyCount_ = std::min(historyCount_ + 1, historySize);
        }
        if (--analysisCountdown_ == 0) {
            analyse(count);
            analysisCountdown_ = analysisInterval_;
        }
        synthesize(count);
        const int synthesisIndex = int(sampleTime_) & (synthesisSize - 1);
        const float synthesisWeight = synthesis_->weight[synthesisIndex];
        // Windows already written ahead can only gain weight until consumed.
        // Cache contiguous support, including this sample. Two probes per tick
        // grow the lookahead on attack and bound the work at a gap.
        for (int probe = 0; probe < 2 && supportedSamples_ <= handoffSamples_; ++probe) {
            const int future = (synthesisIndex + supportedSamples_) & (synthesisSize - 1);
            if (synthesis_->weight[future] <= minimumWeight)
                break;
            ++supportedSamples_;
        }
        const int remaining = std::max(0, supportedSamples_ - 1);
        supportedSamples_ = remaining;
        std::array<float, 2> synchronous{};
        for (int ch = 0; ch < count; ++ch) {
            synchronous[ch] = synthesisWeight > minimumWeight
                                  ? synthesis_->audio[ch][synthesisIndex] / synthesisWeight
                                  : 0;
            synthesis_->audio[ch][synthesisIndex] = 0;
        }
        synthesis_->weight[synthesisIndex] = 0;
        if ((!parameters_.enabled || !rateSupported_) && wet_ == 0) {
            correction_ = synthesisBlend_ = 0;
            phase_ = 0.5;
            for (int ch = 0; ch < count; ++ch)
                if (channels[ch])
                    channels[ch][i] = delay_[ch][(write_ - latency_) & (ringSize - 1)];
            write_ = (write_ + 1) & (ringSize - 1);
            ++sampleTime_;
            continue;
        }
        const int controlIndex = (write_ - latency_) & (ringSize - 1);
        const float alignedCorrection = correctionHistory_[controlIndex];
        const bool voiced = voiceHistory_[controlIndex] > 0;
        correction_ += retuneCoefficient_ * (alignedCorrection - correction_);
        // Keep the span fixed through each voiced segment. Continuously changing
        // it adds a delay derivative that counteracts hard pitch locking.
        if (wet_ == 0 && voiced)
            grainLength_ = 2 * period_;
        const float vibrato =
            detected_ >= 0 && parameters_.vibratoCents > 0
                ? parameters_.vibratoCents * 0.01f * static_cast<float>(std::sin(vibratoPhase_))
                : 0;
        vibratoPhase_ += 2 * pi * parameters_.vibratoRateHz / sampleRate_;
        if (vibratoPhase_ >= 2 * pi)
            vibratoPhase_ -= 2 * pi;
        const float semitones = correction_ + vibrato;
        const float synchronousWanted =
            voiced && parameters_.enabled && parameters_.amount > 0 &&
                    parameters_.transposeSemitones == 0 && parameters_.vibratoCents == 0 &&
                    std::abs(semitones) <= 4 && synthesisWeight > minimumWeight
                ? 1.f
                : 0.f;
        synthesisBlend_ += smoothCoefficient_ * (synchronousWanted - synthesisBlend_);
        // Fade to the continuous delay grains before the last supported sample.
        // Smoothing only after coverage ends would mix in a zero-valued grain.
        if (remaining < handoffSamples_) {
            const float t = float(remaining) * handoffScale_;
            synthesisBlend_ = std::min(synthesisBlend_, t * t * (3 - 2 * t));
        }
        const float wantedWet =
            parameters_.enabled && voiced && (std::abs(semitones) > 0.0001f) ? 1.0f : 0.0f;
        wet_ += smoothCoefficient_ * (wantedWet - wet_);
        if (wet_ < 1.0e-6f && wantedWet == 0) {
            wet_ = 0;
            phase_ = 0.5;
        }
        if (wet_ == 0) {
            for (int ch = 0; ch < count; ++ch)
                if (channels[ch])
                    channels[ch][i] = delay_[ch][controlIndex];
            write_ = (write_ + 1) & (ringSize - 1);
            ++sampleTime_;
            continue;
        }
        const float ratio = maths_.ratio(semitones);
        const double phase2 = phase_ >= 0.5 ? phase_ - 0.5 : phase_ + 0.5;
        const float weight = maths_.window(phase_);
        const float delay1 = latency_ + static_cast<float>(phase_ - 0.5) * grainLength_;
        const float delay2 = latency_ + static_cast<float>(phase2 - 0.5) * grainLength_;
        for (int ch = 0; ch < count; ++ch) {
            const float dry = delay_[ch][(write_ - latency_) & (ringSize - 1)];
            const float grainShift =
                weight * readDelay(ch, delay1) + (1 - weight) * readDelay(ch, delay2);
            const float shifted = grainShift + synthesisBlend_ * (synchronous[ch] - grainShift);
            if (channels[ch])
                channels[ch][i] = dry + wet_ * (shifted - dry);
        }
        phase_ += (1 - ratio) / grainLength_;
        phase_ -= std::floor(phase_);
        write_ = (write_ + 1) & (ringSize - 1);
        ++sampleTime_;
    }
}
} // namespace tea
