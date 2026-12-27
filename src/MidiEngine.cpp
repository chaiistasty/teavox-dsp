#include "MidiEngine.h"
#include <algorithm>
#include <cmath>
#include <limits>
namespace tea {
namespace {
constexpr double pi = 3.14159265358979323846;
float safe(float x, float a, float b, float d) {
    return std::isfinite(x) ? std::clamp(x, a, b) : d;
}
int channelStatus(int type, int channel) {
    return type + std::clamp(channel - 1, 0, 15);
}
} // namespace
void MidiEngine::prepare(double sr, int block) {
    supported_ = std::isfinite(sr) && sr >= 8000 && sr <= 384000;
    sr_ = supported_ ? sr : 48000;
    dcPole_ = static_cast<float>(std::exp(-2 * pi * 5 / sr_));
    pitch_.prepare(sr, block);
    pitchFrameSamples_ = 64 * std::max(1, static_cast<int>(std::lround(sr_ / 12000)));
    PitchParameters p;
    p.enabled = false;
    p.analyseWhenBypassed = true;
    pitch_.setParameters(p);
    spectralFactor_ = std::max(1, static_cast<int>(std::lround(sr_ / 48000)));
    const double spectralRate = sr_ / spectralFactor_;
    for (int i = 0; i < 512; ++i)
        window_[i] = .5f - .5f * static_cast<float>(std::cos(2 * pi * i / 511));
    for (int b = 0; b < 32; ++b) {
        const double f = 100 * std::pow(std::min(6000.0, spectralRate * 0.45) / 100, b / 31.0);
        spectralCoefficients_[b] = static_cast<float>(2 * std::cos(2 * pi * f / spectralRate));
        constexpr float centers[3][2] = {{800, 1300}, {300, 2400}, {350, 850}};
        constexpr float widths[3][2] = {{250, 350}, {160, 400}, {180, 240}};
        for (int v = 0; v < 3; ++v) {
            const float a = static_cast<float>((f - centers[v][0]) / widths[v][0]);
            const float c = static_cast<float>((f - centers[v][1]) / widths[v][1]);
            vowelWeights_[b][v] = std::exp(-.5f * a * a) + std::exp(-.5f * c * c);
        }
    }
    reset();
    setParameters(p_);
}
void MidiEngine::setParameters(const MidiParameters &in) {
    if (p_.pitchChannel != in.pitchChannel || p_.ccNumbers != in.ccNumbers)
        sentCC_.fill(-1);
    if (p_.pitchChannel != in.pitchChannel || p_.bendRange != in.bendRange ||
        p_.bendMode != in.bendMode || p_.chordChannel != in.chordChannel ||
        p_.chordEnabled != in.chordEnabled || p_.chordBend != in.chordBend)
        bendConfigurationDirty_ = true;
    p_ = in;
    p_.key = ((in.key % 12) + 12) % 12;
    p_.scale = std::clamp(in.scale, 0, 5);
    p_.customMask &= 0xfff;
    p_.transpose = std::clamp(in.transpose, -48, 48);
    p_.minMidi = std::clamp(in.minMidi, 0, 127);
    p_.maxMidi = std::clamp(in.maxMidi, p_.minMidi, 127);
    p_.thresholdDb = safe(in.thresholdDb, -100, 0, -40);
    p_.confidence = safe(in.confidence, 0, 1, .75f);
    p_.attackMs = safe(in.attackMs, 0, 1000, 15);
    p_.releaseMs = safe(in.releaseMs, 0, 2000, 80);
    p_.hysteresisCents = safe(in.hysteresisCents, 0, 100, 25);
    p_.stability = safe(in.stability, 0, 100, 65);
    p_.velocitySensitivity = safe(in.velocitySensitivity, 0, 1, .7f);
    p_.bendRange = safe(in.bendRange, 1, 48, 2);
    p_.bendMode = std::clamp(in.bendMode, 0, 2);
    p_.pitchChannel = std::clamp(in.pitchChannel, 1, 16);
    p_.triggerChannel = std::clamp(in.triggerChannel, 1, 16);
    p_.chordChannel = std::clamp(in.chordChannel, 1, 16);
    p_.chordOctave = std::clamp(in.chordOctave, -1, 9);
    p_.chordTranspose = std::clamp(in.chordTranspose, -48, 48);
    for (int i = 0; i < 4; ++i) {
        p_.ccInputMin[i] = safe(in.ccInputMin[i], 0, 1, 0);
        p_.ccInputMax[i] = safe(in.ccInputMax[i], 0, 1, 1);
        p_.ccOutputMin[i] = std::clamp(in.ccOutputMin[i], 0, 127);
        p_.ccOutputMax[i] = std::clamp(in.ccOutputMax[i], 0, 127);
    }
    p_.chordType = std::clamp(in.chordType, 0, 8);
    p_.chordInversion = std::clamp(in.chordInversion, 0, 3);
    p_.triggerThreshold = safe(in.triggerThreshold, 0, 1, .5f);
    p_.triggerRetriggerMs = safe(in.triggerRetriggerMs, 10, 2000, 120);
    p_.triggerGateMs = safe(in.triggerGateMs, 5, 2000, 60);
    p_.ccRateHz = safe(in.ccRateHz, 1, 100, 30);
    for (int &n : p_.ccNumbers)
        n = std::clamp(n, 0, 119);
    for (int &n : p_.triggerNotes)
        n = std::clamp(n, 0, 127);
    constexpr unsigned masks[] = {0xfff, 0xab5, 0x5ad, 0x295, 0x6ad};
    const unsigned mask = p_.scale == 5 ? p_.customMask : masks[p_.scale];
    const int root = p_.scale == 5 ? 0 : p_.key;
    int below = -1, above = -1;
    for (int n = 0; n < 128; ++n) {
        if (n >= p_.minMidi && n <= p_.maxMidi && (mask & (1u << ((n - root + 120) % 12))))
            below = n;
        allowedBelow_[n] = below;
    }
    for (int n = 127; n >= 0; --n) {
        if (n >= p_.minMidi && n <= p_.maxMidi && (mask & (1u << ((n - root + 120) % 12))))
            above = n;
        allowedAbove_[n] = above;
    }
    const bool featuresNeeded =
        p_.ccEnabled || std::any_of(p_.triggerEnabled.begin(), p_.triggerEnabled.end(),
                                    [](bool enabled) { return enabled; });
    spectralEnabled_ = featuresNeeded;
    thresholdAmplitude_ = std::pow(10.0f, p_.thresholdDb / 20);
}
void MidiEngine::clearPitchEvidence() noexcept {
    pitchHistoryCount_ = pitchHistoryWrite_ = pitchHistoryCountdown_ = 0;
    stablePitch_ = -1;
}
void MidiEngine::emit(MidiEventBuffer &out, int offset, int status, int d1, int d2) {
    if (out.count >= static_cast<int>(out.events.size())) {
        out.overflow = true;
        recover_ = true;
        return;
    }
    out.events[out.count++] = {offset, static_cast<std::uint8_t>(status),
                               static_cast<std::uint8_t>(std::clamp(d1, 0, 127)),
                               static_cast<std::uint8_t>(std::clamp(d2, 0, 127))};
}
void MidiEngine::releasePitch(MidiEventBuffer &out, int offset) {
    std::array<bool, 16> used{};
    for (int i = 0; i < heldCount_; ++i) {
        emit(out, offset, channelStatus(0x80, heldChannels_[i]), held_[i], 0);
        used[heldChannels_[i] - 1] = true;
    }
    for (int ch = 0; ch < 16; ++ch)
        if (used[ch] && lastBends_[ch] != 8192) {
            emit(out, offset, channelStatus(0xe0, ch + 1), 0, 64);
            lastBends_[ch] = 8192;
        }
    held_.fill(-1);
    heldCount_ = 0;
    activeRoot_ = -1;
    clearPitchEvidence();
}
void MidiEngine::panic(MidiEventBuffer &out) {
    releasePitch(out, 0);
    for (int i = 0; i < 5; ++i)
        if (triggerHeld_[i] >= 0) {
            emit(out, 0, channelStatus(0x80, triggerChannels_[i]), triggerHeld_[i], 0);
            triggerHeld_[i] = -1;
        }
    candidate_ = -1;
    candidateTicks_ = unvoicedTicks_ = 0;
}
void MidiEngine::reset(MidiEventBuffer *output) {
    if (output)
        panic(*output);
    else
        panic(pending_);
    pitch_.reset();
    samples_.fill(0);
    sampleWrite_ = 0;
    spectralCountdown_ = 128;
    onsetDelay_ = -1;
    spectralDecimation_ = 0;
    spectralAccumulator_ = 0;
    spectralEnergy_ = 0;
    time_ = 0;
    tick_ = 0;
    ccCountdown_ = 0;
    envelope_ = 0;
    levelDb_ = -120;
    previousWindowRms_ = 0;
    dcInput_ = dcOutput_ = 0;
    triggerLast_.fill(0);
    triggerOff_.fill(0);
    lastOnset_ = 0;
    lastTrigger_ = -1;
    cc_.fill(0);
    sentCC_.fill(-1);
    bendConfigurationDirty_ = true;
}
void MidiEngine::startTraining(int index) {
    training_ = index >= 0 && index < 5 ? index : -1;
    if (training_ >= 0) {
        trainingState_.examples[training_] = 0;
        trainingState_.prototypes[training_].fill(0);
    }
}
void MidiEngine::setTrainingState(const TrainingState &state) {
    trainingState_ = state;
    for (int k = 0; k < 5; ++k) {
        trainingState_.examples[k] = std::min<std::uint32_t>(state.examples[k], 12);
        for (float &f : trainingState_.prototypes[k])
            f = safe(f, 0, 1, 0);
    }
}
void MidiEngine::startCalibration() noexcept {
    calPower_ = 0;
    calSamples_ = 0;
    calibrating_ = true;
}
void MidiEngine::stopCalibration() noexcept {
    calibrating_ = false;
    if (calSamples_)
        noiseFloor_ =
            std::clamp(10 * std::log10(std::max(calPower_ / static_cast<float>(calSamples_), 1.0e-12f)),
                       -120.0f, 0.0f);
}
float MidiEngine::recommendedThresholdDb() const noexcept {
    return std::clamp(noiseFloor_ + 12, -80.0f, -6.0f);
}
int MidiEngine::snap(float pitch) const {
    const int lower = allowedBelow_[std::clamp(static_cast<int>(std::floor(pitch)), 0, 127)];
    const int upper = allowedAbove_[std::clamp(static_cast<int>(std::ceil(pitch)), 0, 127)];
    if (lower < 0)
        return upper;
    if (upper < 0)
        return lower;
    return std::abs(pitch - lower) <= std::abs(pitch - upper) ? lower : upper;
}
std::array<int, 4> MidiEngine::voicing(int root, int &count) const {
    constexpr int intervals[9][4] = {{0, 4, 7, -1}, {0, 3, 7, -1}, {0, 2, 7, -1},
                                     {0, 5, 7, -1}, {0, 3, 6, -1}, {0, 4, 8, -1},
                                     {0, 4, 7, 10}, {0, 4, 7, 11}, {0, 3, 7, 10}};
    std::array<int, 4> result{{-1, -1, -1, -1}};
    count = 0;
    if (!p_.chordEnabled)
        return result;
    root = (p_.chordFollowOctave ? root : (p_.chordOctave + 1) * 12 + ((root % 12) + 12) % 12) +
           p_.chordTranspose;
    const int voices = intervals[p_.chordType][3] < 0 ? 3 : 4;
    for (int i = 0; i < voices; ++i) {
        if (i == 0 && !p_.chordIncludeRoot)
            continue;
        const int note =
            root + intervals[p_.chordType][i] + (i < std::min(p_.chordInversion, voices - 1) ? 12 : 0);
        if (note >= 0 && note <= 127)
            result[count++] = note;
    }
    std::sort(result.begin(), result.begin() + count);
    return result;
}
void MidiEngine::configureBend(MidiEventBuffer &out, int offset) {
    if (!bendConfigurationDirty_ || p_.bendMode == 0)
        return;
    int semitones = static_cast<int>(std::floor(p_.bendRange));
    int cents = static_cast<int>(std::lround((p_.bendRange - semitones) * 100));
    if (cents >= 100) {
        ++semitones;
        cents = 0;
    }
    const int channels[] = {p_.pitchChannel,
                            p_.chordEnabled && p_.chordBend ? p_.chordChannel : p_.pitchChannel};
    for (int i = 0; i < 2; ++i) {
        if (i == 1 && channels[1] == channels[0])
            continue;
        const int status = channelStatus(0xb0, channels[i]);
        emit(out, offset, status, 101, 0);
        emit(out, offset, status, 100, 0);
        emit(out, offset, status, 6, semitones);
        emit(out, offset, status, 38, cents);
        emit(out, offset, status, 101, 127);
        emit(out, offset, status, 100, 127);
    }
    bendConfigurationDirty_ = false;
}
void MidiEngine::control(MidiEventBuffer &out, int offset) {
    const float raw = pitch_.detectedMidi() + p_.transpose;
    int target = snap(raw);
    const bool voiced = supported_ && p_.pitchEnabled && pitch_.detectedMidi() >= 0 &&
                        pitch_.confidence() >= p_.confidence && levelDb_ >= p_.thresholdDb &&
                        target >= 0;
    const auto sendBends = [&] {
        if (!heldCount_)
            return;
        float delta = voiced ? raw - activeRoot_ : 0;
        if (p_.bendMode == 2)
            delta = std::round(delta);
        if (p_.bendMode == 0)
            delta = 0;
        const int bend =
            std::clamp(8192 + static_cast<int>(std::lround(delta / p_.bendRange * 8192)), 0, 16383);
        std::array<bool, 16> used{};
        for (int i = 0; i < heldCount_; ++i) {
            const int ch = heldChannels_[i] - 1;
            if (used[ch])
                continue;
            used[ch] = true;
            const int desired = (heldChannels_[i] == p_.pitchChannel || p_.chordBend) ? bend : 8192;
            if (desired != lastBends_[ch]) {
                emit(out, offset, channelStatus(0xe0, ch + 1), desired & 127, (desired >> 7) & 127);
                lastBends_[ch] = desired;
            }
        }
    };
    if (heldCount_ && p_.pitchEnabled)
        configureBend(out, offset);
    if (!voiced) {
        candidate_ = -1;
        candidateTicks_ = 0;
        unvoicedTicks_ = std::min(unvoicedTicks_ + 32, 1000000);
        if (unvoicedTicks_ >= sr_ * .04)
            clearPitchEvidence();
        if (!p_.pitchEnabled || unvoicedTicks_ >= sr_ * p_.releaseMs * .001)
            releasePitch(out, offset);
    } else {
        unvoicedTicks_ = 0;
        // The detector updates about every 5 ms. Sample its evidence at that rate,
        // rather than treating the repeated 32-sample control reads as new votes.
        pitchHistoryCountdown_ -= 32;
        if (pitchHistoryCountdown_ <= 0) {
            pitchHistoryCountdown_ += pitchFrameSamples_;
            pitchHistory_[pitchHistoryWrite_] = raw;
            pitchHistoryWrite_ = (pitchHistoryWrite_ + 1) % 5;
            pitchHistoryCount_ = std::min(5, pitchHistoryCount_ + 1);
            auto sorted = pitchHistory_;
            std::sort(sorted.begin(), sorted.begin() + pitchHistoryCount_);
            stablePitch_ = sorted[pitchHistoryCount_ / 2];
        }
        const float decision = activeRoot_ >= 0 && p_.stability > 0 ? stablePitch_ : raw;
        target = snap(decision);
        const float holdCents = std::min(100.0f, p_.hysteresisCents + p_.stability * .20f);
        if (activeRoot_ >= 0 && snap(static_cast<float>(activeRoot_)) == activeRoot_ &&
            target != activeRoot_ &&
            std::abs(decision - activeRoot_) - std::abs(decision - target) <= holdCents * .02f)
            target = activeRoot_;
        if (target != candidate_) {
            candidate_ = target;
            candidateTicks_ = 32;
        } else
            candidateTicks_ = std::min(candidateTicks_ + 32, 1000000);
        // Transition persistence is deliberately separate from the onset attack.
        // Natural vibrato excursions can last longer than a 15 ms onset; octave
        // mistracks need still stronger evidence than neighboring-note movement.
        float requiredMs = p_.attackMs;
        if (activeRoot_ >= 0 && target != activeRoot_) {
            requiredMs = 15 + p_.stability * .60f;
            if (std::abs(target - activeRoot_) >= 11)
                requiredMs += p_.stability * .30f;
            requiredMs *= 1 + .5f * (1 - pitch_.confidence());
        }
        if (candidateTicks_ >= sr_ * requiredMs * .001) {
            configureBend(out, offset);
            int chordCount = 0;
            auto chord = voicing(target, chordCount);
            std::array<int, 8> wanted{{-1, -1, -1, -1, -1, -1, -1, -1}},
                channels{{1, 1, 1, 1, 1, 1, 1, 1}};
            int count = 1;
            wanted[0] = target;
            channels[0] = p_.pitchChannel;
            for (int i = 0; i < chordCount; ++i) {
                bool duplicate = false;
                for (int j = 0; j < count; ++j)
                    if (wanted[j] == chord[i] && channels[j] == p_.chordChannel)
                        duplicate = true;
                if (!duplicate) {
                    wanted[count] = chord[i];
                    channels[count++] = p_.chordChannel;
                }
            }
            if (activeRoot_ != target || held_ != wanted || heldChannels_ != channels ||
                heldCount_ != count) {
                releasePitch(out, offset);
                activeRoot_ = target;
                activeChannel_ = p_.pitchChannel;
                const float dynamic = std::clamp(
                    (levelDb_ - p_.thresholdDb) / std::max(12.0f, -p_.thresholdDb), 0.0f, 1.0f);
                const int velocity =
                    std::clamp(static_cast<int>(std::lround(100 * (1 - p_.velocitySensitivity) +
                                                            127 * dynamic * p_.velocitySensitivity)),
                               1, 127);
                if (p_.chordEnabled && !p_.chordBend && p_.chordChannel != p_.pitchChannel) {
                    emit(out, offset, channelStatus(0xe0, p_.chordChannel), 0, 64);
                    lastBends_[p_.chordChannel - 1] = 8192;
                }
                held_ = wanted;
                heldChannels_ = channels;
                heldCount_ = count;
                // Establish receiver tuning before note-on; onset must never wait
                // for the spectral CC update clock (which can be only 1 Hz).
                sendBends();
                for (int i = 0; i < count; ++i)
                    emit(out, offset, channelStatus(0x90, heldChannels_[i]), held_[i], velocity);
            }
        }
    }
    const bool due = ccCountdown_ <= 0;
    if (due) {
        ccCountdown_ = std::max(32, static_cast<int>(sr_ / p_.ccRateHz));
        sendBends();
        cc_[3] = std::clamp((levelDb_ - p_.thresholdDb) / std::max(12.0f, -p_.thresholdDb), 0.0f, 1.0f);
        if (p_.ccEnabled)
            for (int i = 0; i < 4; ++i) {
                const float span = p_.ccInputMax[i] - p_.ccInputMin[i];
                const float normalized = std::abs(span) > 1e-6f
                                             ? std::clamp((cc_[i] - p_.ccInputMin[i]) / span, 0.0f, 1.0f)
                                             : (cc_[i] >= p_.ccInputMin[i] ? 1.0f : 0.0f);
                int value = std::clamp(
                    static_cast<int>(std::lround(p_.ccOutputMin[i] +
                                                 normalized * (p_.ccOutputMax[i] - p_.ccOutputMin[i]))),
                    0, 127);
                if (value != sentCC_[i]) {
                    emit(out, offset, channelStatus(0xb0, p_.pitchChannel), p_.ccNumbers[i], value);
                    sentCC_[i] = value;
                }
            }
        else
            sentCC_.fill(-1);
    }
    ccCountdown_ -= 32;
}
void MidiEngine::spectral(MidiEventBuffer &out, int offset) {
    float energy = 0, peak = 0, zero = 0;
    float last = samples_[sampleWrite_];
    for (int i = 0; i < 512; ++i) {
        const float x = samples_[(sampleWrite_ + i) & 511];
        energy += x * x;
        peak = std::max(peak, std::abs(x));
        if (x * last < 0)
            ++zero;
        last = x;
    }
    const float rms = std::sqrt(energy / 512);
    std::array<float, 8> features{};
    std::array<float, 3> vowelScores{};
    float total = 1.0e-15f;
    for (int b = 0; b < 32; ++b) {
        float a = 0, c = 0;
        for (int i = 0; i < 512; ++i) {
            const float x = samples_[(sampleWrite_ + i) & 511] * window_[i];
            const float next = x + spectralCoefficients_[b] * a - c;
            c = a;
            a = next;
        }
        const float power = std::max(0.0f, a * a + c * c - spectralCoefficients_[b] * a * c);
        total += power;
        features[std::min(5, b * 6 / 32)] += power;
        for (int v = 0; v < 3; ++v)
            vowelScores[v] += power * vowelWeights_[b][v];
    }
    for (int b = 0; b < 6; ++b)
        features[b] /= total;
    features[6] = zero / 511;
    features[7] = std::clamp((peak / (rms + 1.0e-9f) - 1) / 8, 0.0f, 1.0f);
    const float vowelTotal = vowelScores[0] + vowelScores[1] + vowelScores[2] + 1e-15f;
    for (int v = 0; v < 3; ++v)
        cc_[v] = rms > .0001f ? std::clamp(vowelScores[v] / vowelTotal, 0.0f, 1.0f) : 0;
    const auto refractory = static_cast<std::uint64_t>(sr_ * p_.triggerRetriggerMs * .001);
    const bool onset = rms > thresholdAmplitude_ && rms > previousWindowRms_ * 1.45f + .001f;
    if (onset && onsetDelay_ < 0 && (lastOnset_ == 0 || time_ - lastOnset_ >= refractory)) {
        onsetDelay_ = 2;
        lastOnset_ = time_;
    }
    previousWindowRms_ = rms;
    if (onsetDelay_ < 0)
        return;
    if (onsetDelay_-- > 0)
        return;
    onsetDelay_ = -1;
    if (training_ >= 0) {
        auto &n = trainingState_.examples[training_];
        if (n >= 12)
            return;
        ++n;
        for (int f = 0; f < 8; ++f)
            trainingState_.prototypes[training_][f] +=
                (features[f] - trainingState_.prototypes[training_][f]) / n;
        lastTrigger_ = training_;
        return;
    }
    int best = -1;
    float distance = 1000;
    for (int k = 0; k < 5; ++k)
        if (p_.triggerEnabled[k] && trainingState_.examples[k]) {
            float d = 0;
            for (int f = 0; f < 8; ++f) {
                float delta = features[f] - trainingState_.prototypes[k][f];
                d += delta * delta;
            }
            if (d < distance) {
                distance = d;
                best = k;
            }
        }
    // At maximum sensitivity permit the full feature distance; zero is strict.
    if (best < 0 || distance > .02f + p_.triggerThreshold * 1.5f)
        return;
    if (triggerLast_[best] && time_ - triggerLast_[best] < refractory)
        return;
    if (triggerHeld_[best] >= 0)
        emit(out, offset, channelStatus(0x80, triggerChannels_[best]), triggerHeld_[best], 0);
    triggerHeld_[best] = p_.triggerNotes[best];
    triggerChannels_[best] = p_.triggerChannel;
    triggerLast_[best] = time_;
    triggerOff_[best] = time_ + static_cast<std::uint64_t>(sr_ * p_.triggerGateMs * .001);
    lastTrigger_ = best;
    const int velocity =
        p_.triggerDynamic
            ? std::clamp(static_cast<int>(std::lround(127 * std::sqrt(std::min(1.0f, rms * 3)))), 1, 127)
            : 127;
    emit(out, offset, channelStatus(0x90, p_.triggerChannel), triggerHeld_[best], velocity);
}
void MidiEngine::process(const float *const *input, int channels, int count, MidiEventBuffer &out) {
    out.clear();
    // On overflow some note-ons may already have escaped. Reset all channel gates.
    if (recover_) {
        recover_ = false;
        for (int ch = 1; ch <= 16; ++ch) {
            emit(out, 0, channelStatus(0xb0, ch), 120, 0);
            emit(out, 0, channelStatus(0xb0, ch), 123, 0);
            emit(out, 0, channelStatus(0xe0, ch), 0, 64);
        }
        heldCount_ = 0;
        held_.fill(-1);
        lastBends_.fill(8192);
        activeRoot_ = -1;
        triggerHeld_.fill(-1);
    }
    for (int i = 0; i < pending_.count; ++i) {
        auto e = pending_.events[i];
        emit(out, 0, e.status, e.data1, e.data2);
    }
    pending_.clear();
    if (count <= 0 || !supported_)
        return;
    const float envCoefficient = static_cast<float>(1 - std::exp(-1 / (sr_ * .008)));
    for (int s = 0; s < count; ++s) {
        float x = input && channels > 0 && input[0] ? input[0][s] : 0;
        x = safe(x, -4, 4, 0);
        // Reject microphone DC before both level gating and pitch analysis.
        // A 5 Hz pole preserves the supported 55 Hz-and-up vocal register.
        const float centered = x - dcInput_ + dcPole_ * dcOutput_;
        dcInput_ = x;
        dcOutput_ = std::abs(centered) < 1e-20f ? 0 : centered;
        x = dcOutput_;
        const float power = x * x;
        envelope_ += envCoefficient * (power - envelope_);
        if (envelope_ < 1e-20f)
            envelope_ = 0;
        if (calibrating_) {
            calPower_ += power;
            ++calSamples_;
        }
        // Keep the cheap rolling input current while idle, so enabling CC or
        // training never analyses audio left over from before the idle interval.
        spectralAccumulator_ += x;
        if (++spectralDecimation_ == spectralFactor_) {
            spectralDecimation_ = 0;
            const float next = spectralAccumulator_ / spectralFactor_, previous = samples_[sampleWrite_];
            spectralEnergy_ +=
                static_cast<double>(next) * next - static_cast<double>(previous) * previous;
            samples_[sampleWrite_] = next;
            spectralAccumulator_ = 0;
            sampleWrite_ = (sampleWrite_ + 1) & 511;
            if (--spectralCountdown_ <= 0) {
                spectralCountdown_ = 128;
                if (spectralEnabled_ || training_ >= 0)
                    spectral(out, s);
                else {
                    previousWindowRms_ =
                        static_cast<float>(std::sqrt(std::max(0.0, spectralEnergy_) / 512));
                    onsetDelay_ = -1;
                }
            }
        }
        float detector = x;
        float *ptr = &detector;
        pitch_.process(&ptr, 1, 1);
        ++time_;
        for (int k = 0; k < 5; ++k)
            if (triggerHeld_[k] >= 0 && (time_ >= triggerOff_[k] || !p_.triggerEnabled[k])) {
                emit(out, s, channelStatus(0x80, triggerChannels_[k]), triggerHeld_[k], 0);
                triggerHeld_[k] = -1;
            }
        if (++tick_ == 32) {
            tick_ = 0;
            levelDb_ = std::max(-120.0f, 10 * std::log10(std::max(envelope_, 1.0e-12f)));
            control(out, s);
        }
    }
}
} // namespace tea
