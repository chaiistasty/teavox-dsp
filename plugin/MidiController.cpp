#include "MidiController.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr double twoPi = 6.2831853071795864769;
float valid(float v, float lo, float hi, float fallback) {
    return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}
void append(tea::MidiEventBuffer &to, const tea::MidiEventBuffer &from) {
    for (int i = 0; i < from.count; ++i) {
        if (to.count == 512) {
            to.overflow = true;
            break;
        }
        to.events[to.count++] = from.events[i];
    }
    to.overflow = to.overflow || from.overflow;
}
int messageLength(unsigned status) {
    return (status & 0xf0) == 0xc0 || (status & 0xf0) == 0xd0 ? 2 : 3;
}
} // namespace
TeaMidiController::TeaMidiController() : juce::Thread("TeaMIDI virtual output") {
    bends_.fill(0);
}
TeaMidiController::~TeaMidiController() {
    setVirtualMidiEnabled(false);
}
void TeaMidiController::prepare(double rate, int block) {
    rate_ = std::isfinite(rate) && rate >= 8000 && rate <= 384000 ? rate : 48000;
    engine_.prepare(rate_, block);
    clock_ = 0;
    recordStart_ = 0;
    recording.store(false);
    captureCount.store(0);
    keyHistogram_.fill(0);
    panicVoices();
    snapshotTraining();
}
void TeaMidiController::reset() noexcept {
    virtualPanic_.store(true, std::memory_order_release);
    resetRequested_.store(true, std::memory_order_release);
}
void TeaMidiController::setParameters(tea::MidiParameters p, bool enabled, bool autoKey, bool preview,
                                      int voice, float level, float tempo) {
    parameters_ = p;
    enabled_ = enabled;
    preview_ = preview;
    voiceType_ = std::clamp(voice, 0, 6);
    previewGain_ = std::pow(10.0f, valid(level, -60, 0, -18) * .05f);
    tempo_ = valid(tempo, 20, 300, 120);
    if (autoKey && !autoKey_) {
        keyHistogram_.fill(0);
        autoKeyRoot.store(-1);
    }
    autoKey_ = autoKey;
    if (autoKey_) {
        const int root = autoKeyRoot.load();
        p.key = root >= 0 ? root : 0;
        p.scale = root >= 0 ? std::clamp(autoKeyScale.load(), 1, 2) : 0;
    }
    engine_.setParameters(p);
}
void TeaMidiController::setHostTransport(bool available, bool playing, bool follow) noexcept {
    hostAvailable_ = available;
    hostPlaying_ = playing;
    followHost_ = follow;
}
void TeaMidiController::startCapture() noexcept {
    if (autoKey_ || !enabled_ || recording.load())
        return;
    captureGeneration_.fetch_add(1);
    captureCount.store(0);
    captureOverflow.store(false);
    recordStart_ = clock_;
    recordedRate_.store(rate_);
    recordedTempo_.store(tempo_);
    recording.store(true, std::memory_order_release);
    captureGeneration_.fetch_add(1);
}
void TeaMidiController::finishCapture(tea::MidiEventBuffer &prefix) noexcept {
    engine_.panic(prefix);
    if (recording.load()) {
        captureEvents(prefix);
        recording.store(false, std::memory_order_release);
    }
}
bool TeaMidiController::command(int type, int arg) noexcept {
    if (type < 1 || type > 8)
        return false;
    const unsigned w = commandWrite_.load(std::memory_order_relaxed),
                   r = commandRead_.load(std::memory_order_acquire);
    if (w - r >= commands_.size()) {
        if (type == 1) {
            resetRequested_.store(true, std::memory_order_release);
            return true;
        }
        return false;
    }
    commands_[w % commands_.size()] = {type, arg};
    commandWrite_.store(w + 1, std::memory_order_release);
    return true;
}
void TeaMidiController::snapshotTraining() noexcept {
    const auto state = engine_.trainingState();
    trainingVersion_.fetch_add(1, std::memory_order_acq_rel);
    for (int k = 0; k < 5; ++k) {
        examples[k].store(static_cast<int>(state.examples[k]), std::memory_order_relaxed);
        for (int f = 0; f < 8; ++f)
            trainingSnapshot_[k * 8 + f].store(state.prototypes[k][f], std::memory_order_relaxed);
    }
    trainingVersion_.fetch_add(1, std::memory_order_release);
    training.store(engine_.trainingIndex());
}
void TeaMidiController::process(const float *const *input, int channels, int samples,
                                tea::MidiEventBuffer &out) {
    const double processStartedMs = juce::Time::getMillisecondCounterHiRes();
    out.clear();
    tea::MidiEventBuffer prefix;
    bool suppressAnalysis = false;
    if (resetRequested_.exchange(false)) {
        finishCapture(prefix);
        engine_.reset(&prefix);
        panicVoices();
        suppressAnalysis = true;
    }
    if (wasEnabled_ && !enabled_) {
        finishCapture(prefix);
        panicVoices();
        suppressAnalysis = true;
    }
    wasEnabled_ = enabled_;
    const unsigned restore = restoreVersion_.load(std::memory_order_acquire);
    if (!(restore & 1) && restore != appliedRestore_.load()) {
        tea::TrainingState state;
        for (int k = 0; k < 5; ++k) {
            state.examples[k] = pendingExamples_[k].load(std::memory_order_relaxed);
            for (int f = 0; f < 8; ++f)
                state.prototypes[k][f] = pendingTraining_[k * 8 + f].load(std::memory_order_relaxed);
        }
        if (restoreVersion_.load(std::memory_order_acquire) == restore) {
            engine_.setTrainingState(state);
            appliedRestore_.store(restore);
        }
    }
    unsigned read = commandRead_.load(std::memory_order_relaxed);
    const unsigned write = commandWrite_.load(std::memory_order_acquire);
    while (read != write) {
        const auto c = commands_[read % commands_.size()];
        ++read;
        switch (c.type) {
        case 1:
            engine_.panic(prefix);
            panicVoices();
            break;
        case 2:
            engine_.startCalibration();
            calibrating.store(true);
            break;
        case 3:
            engine_.stopCalibration();
            calibrating.store(false);
            break;
        case 4:
            engine_.startTraining(c.arg);
            break;
        case 5:
            engine_.stopTraining();
            break;
        case 6:
            startCapture();
            break;
        case 7:
            finishCapture(prefix);
            suppressAnalysis = true;
            break;
        case 8:
            if (!recording.load()) {
                captureGeneration_.fetch_add(1);
                captureCount.store(0);
                captureOverflow.store(false);
                captureGeneration_.fetch_add(1);
            }
            break;
        default:
            break;
        }
    }
    commandRead_.store(read, std::memory_order_release);
    const bool transportRun = hostAvailable_ && hostPlaying_ && followHost_ && enabled_ && !autoKey_;
    if (transportRun && !previousTransportRun_)
        startCapture();
    else if (!transportRun && previousTransportRun_) {
        finishCapture(prefix);
        suppressAnalysis = true;
    }
    previousTransportRun_ = transportRun;
    if ((autoKey_ || !enabled_) && recording.load()) {
        finishCapture(prefix);
        suppressAnalysis = true;
    }
    append(out, prefix);
    if (enabled_ && !suppressAnalysis) {
        auto effective = parameters_;
        if (autoKey_) {
            const int root = autoKeyRoot.load();
            effective.key = root >= 0 ? root : 0;
            effective.scale = root >= 0 ? std::clamp(autoKeyScale.load(), 1, 2) : 0;
        }
        engine_.setParameters(effective);
        tea::MidiEventBuffer generated;
        engine_.process(input, channels, std::max(samples, 0), generated);
        append(out, generated);
    }
    if (recording.load())
        captureEvents(out);
    if (out.overflow)
        resetRequested_.store(true);
    publishVirtual(out, processStartedMs);
    pitch.store(enabled_ ? engine_.pitchMidi() : -1);
    confidence.store(enabled_ ? engine_.confidence() : 0);
    inputDb.store(engine_.levelDb());
    noiseDb.store(engine_.noiseFloor());
    recommendedThreshold.store(engine_.recommendedThresholdDb());
    lastTrigger.store(engine_.lastTrigger());
    const auto values = engine_.ccValues();
    for (int i = 0; i < 4; ++i)
        cc[i].store(values[i]);
    snapshotTraining();
    if (enabled_ && autoKey_)
        updateKey(std::max(samples, 0));
    clock_ += static_cast<std::uint64_t>(std::max(samples, 0));
}
void TeaMidiController::captureEvents(const tea::MidiEventBuffer &events) noexcept {
    int count = captureCount.load(std::memory_order_relaxed);
    for (int i = 0; i < events.count; ++i) {
        const auto e = events.events[i];
        if (e.status < 0x80 || e.status >= 0xf0)
            continue;
        if (count == static_cast<int>(capture_.size())) {
            captureOverflow.store(true);
            recording.store(false, std::memory_order_release);
            resetRequested_.store(true);
            break;
        }
        capture_[count].sample.store(clock_ - recordStart_ +
                                         static_cast<unsigned>(std::max(e.offset, 0)),
                                     std::memory_order_relaxed);
        capture_[count].bytes.store(e.status | (unsigned(e.data1) << 8) | (unsigned(e.data2) << 16),
                                    std::memory_order_relaxed);
        ++count;
    }
    captureCount.store(count, std::memory_order_release);
}
juce::ValueTree TeaMidiController::saveTraining() const {
    tea::TrainingState state;
    for (int tries = 0; tries < 16; ++tries) {
        const auto restored = restoreVersion_.load(std::memory_order_acquire);
        const bool pending = !(restored & 1) && restored != appliedRestore_.load();
        const auto version = pending ? restored : trainingVersion_.load(std::memory_order_acquire);
        if (version & 1)
            continue;
        for (int k = 0; k < 5; ++k) {
            state.examples[k] =
                pending ? pendingExamples_[k].load() : static_cast<unsigned>(examples[k].load());
            for (int f = 0; f < 8; ++f)
                state.prototypes[k][f] =
                    (pending ? pendingTraining_ : trainingSnapshot_)[k * 8 + f].load();
        }
        if ((pending ? restoreVersion_ : trainingVersion_).load(std::memory_order_acquire) == version)
            break;
    }
    juce::ValueTree tree("TeaMIDITraining");
    for (int k = 0; k < 5; ++k) {
        juce::ValueTree row("Class");
        row.setProperty("index", k, nullptr);
        row.setProperty("examples", static_cast<int>(state.examples[k]), nullptr);
        for (int f = 0; f < 8; ++f)
            row.setProperty("f" + juce::String(f), state.prototypes[k][f], nullptr);
        tree.addChild(row, -1, nullptr);
    }
    return tree;
}
void TeaMidiController::restoreTraining(const juce::ValueTree &tree) {
    if (!tree.isValid())
        return;
    tea::TrainingState state;
    for (int i = 0; i < tree.getNumChildren(); ++i) {
        auto row = tree.getChild(i);
        const int k = static_cast<int>(row.getProperty("index", i));
        if (k < 0 || k >= 5)
            continue;
        state.examples[k] =
            static_cast<unsigned>(std::clamp(static_cast<int>(row.getProperty("examples", 0)), 0, 12));
        for (int f = 0; f < 8; ++f)
            state.prototypes[k][f] =
                valid(static_cast<float>(row.getProperty("f" + juce::String(f), 0.0)), 0, 1, 0);
    }
    restoreVersion_.fetch_add(1, std::memory_order_acq_rel);
    for (int k = 0; k < 5; ++k) {
        pendingExamples_[k].store(state.examples[k], std::memory_order_relaxed);
        for (int f = 0; f < 8; ++f)
            pendingTraining_[k * 8 + f].store(state.prototypes[k][f], std::memory_order_relaxed);
    }
    restoreVersion_.fetch_add(1, std::memory_order_release);
}
bool TeaMidiController::exportMidi(const juce::File &file) {
    if (recording.load(std::memory_order_acquire) || captureOverflow.load())
        return false;
    const auto generation = captureGeneration_.load(std::memory_order_acquire);
    if (generation & 1)
        return false;
    const int count = captureCount.load(std::memory_order_acquire);
    const double tempo = recordedTempo_.load(), rate = recordedRate_.load();
    juce::MidiMessageSequence notes, tempoTrack;
    tempoTrack.addEvent(juce::MidiMessage::tempoMetaEvent(static_cast<int>(60000000.0 / tempo)));
    double last = 0;
    for (int i = 0; i < count; ++i) {
        const auto time = capture_[i].sample.load();
        const auto packed = capture_[i].bytes.load();
        const juce::uint8 bytes[] = {static_cast<juce::uint8>(packed),
                                     static_cast<juce::uint8>(packed >> 8),
                                     static_cast<juce::uint8>(packed >> 16)};
        const double tick = time * tempo * 960.0 / (60.0 * rate);
        juce::MidiMessage m(bytes, messageLength(bytes[0]), tick);
        notes.addEvent(m);
        last = std::max(last, tick);
    }
    if (recording.load(std::memory_order_acquire) ||
        captureGeneration_.load(std::memory_order_acquire) != generation)
        return false;
    notes.addEvent(juce::MidiMessage::endOfTrack(), last + 1);
    tempoTrack.addEvent(juce::MidiMessage::endOfTrack(), last + 1);
    juce::MidiFile midi;
    midi.setTicksPerQuarterNote(960);
    midi.addTrack(tempoTrack);
    midi.addTrack(notes);
    auto stream = file.createOutputStream();
    if (!stream || !stream->openedOk())
        return false;
    stream->setPosition(0);
    stream->truncate();
    return midi.writeTo(*stream, 1);
}
void TeaMidiController::updateKey(int samples) noexcept {
    const float midi = engine_.pitchMidi(), certainty = engine_.confidence();
    if (midi < 0 || certainty < parameters_.confidence)
        return;
    const int pc = (static_cast<int>(std::lround(midi)) % 12 + 12) % 12;
    for (double &h : keyHistogram_)
        h *= std::exp(-samples / (rate_ * 30));
    keyHistogram_[pc] += samples * certainty / rate_;
    constexpr double major[] = {6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88};
    constexpr double minor[] = {6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17};
    double best = -1;
    int root = 0, scale = 1;
    for (int k = 0; k < 12; ++k)
        for (int mode = 0; mode < 2; ++mode) {
            double score = 0;
            for (int n = 0; n < 12; ++n)
                score += keyHistogram_[n] * (mode ? minor : major)[(n - k + 12) % 12];
            if (score > best) {
                best = score;
                root = k;
                scale = mode ? 2 : 1;
            }
        }
    autoKeyRoot.store(root);
    autoKeyScale.store(scale);
}
void TeaMidiController::panicVoices() noexcept {
    for (auto &v : voices_)
        v = {};
    bends_.fill(0);
}
void TeaMidiController::previewEvent(const tea::MidiEvent &e) noexcept {
    const int type = e.status & 0xf0, channel = e.status & 15;
    if (type == 0xb0 && (e.data1 == 120 || e.data1 == 123)) {
        for (auto &v : voices_)
            if (v.channel == channel)
                v.held = false;
        return;
    }
    if (type == 0xe0) {
        bends_[channel] = (int(e.data1) + (int(e.data2) << 7) - 8192) / 8192.0f *
                          valid(parameters_.bendRange, 1, 48, 2);
        return;
    }
    if (type == 0x80 || (type == 0x90 && e.data2 == 0)) {
        for (auto &v : voices_)
            if (v.note == e.data1 && v.channel == channel)
                v.held = false;
        return;
    }
    if (type != 0x90)
        return;
    Voice *chosen = &voices_[0];
    for (auto &v : voices_) {
        if (v.note < 0) {
            chosen = &v;
            break;
        }
        if (v.age < chosen->age)
            chosen = &v;
    }
    *chosen = {int(e.data1), channel, e.data2 / 127.0f, 0, 0, true, ++voiceClock_};
}
void TeaMidiController::renderPreview(float *const *output, int channels, int samples,
                                      const tea::MidiEventBuffer &events) {
    if (!preview_) {
        for (int i = 0; i < events.count; ++i)
            previewEvent(events.events[i]);
        for (auto &v : voices_)
            if (!v.held)
                v = {};
            else
                v.envelope = 0;
        return;
    }
    int next = 0;
    for (int s = 0; s < samples; ++s) {
        while (next < events.count && events.events[next].offset <= s)
            previewEvent(events.events[next++]);
        float sum = 0;
        for (auto &v : voices_) {
            if (v.note < 0)
                continue;
            const float attack = voiceType_ == 2 ? .0004f : .015f;
            v.envelope += v.held ? attack * (1 - v.envelope) : -.002f * v.envelope;
            if (!v.held && v.envelope < .00001f) {
                v = {};
                continue;
            }
            const double f = 440 * std::pow(2.0, (v.note - 69 + bends_[v.channel]) / 12.0);
            v.phase = std::fmod(v.phase + twoPi * f / rate_, twoPi);
            const double x = v.phase, t = static_cast<double>(v.elapsed++) / rate_;
            float tone = 0;
            switch (voiceType_) {
            case 0:
                tone = static_cast<float>((std::sin(x) + .3 * std::sin(2 * x) + .12 * std::sin(3 * x)) *
                                          std::exp(-t * 1.5));
                break;
            case 1:
                tone = static_cast<float>(std::sin(x) + .22 * std::sin(2 * x));
                break;
            case 2:
                tone = static_cast<float>(.7 * std::sin(x) + .2 * std::sin(2 * x + .2) +
                                          .1 * std::sin(3 * x));
                break;
            case 3:
                tone = static_cast<float>((std::sin(x) + .25 * std::sin(3 * x)) * std::exp(-t * 6));
                break;
            case 4:
                tone =
                    static_cast<float>(.55 * std::sin(x) + .25 * std::sin(2 * x) + .2 * std::sin(4 * x));
                break;
            case 5:
                tone = static_cast<float>(std::sin(x + .8 * std::sin(2.76 * x)) * std::exp(-t * 2));
                break;
            default:
                tone = static_cast<float>(std::sin(x) + .25 * std::sin(3 * x) + .1 * std::sin(5 * x));
                break;
            }
            sum += tone * v.velocity * v.envelope * .15f;
        }
        if (preview_ && output)
            for (int ch = 0; ch < std::min(channels, 2); ++ch)
                if (output[ch])
                    output[ch][s] += std::tanh(sum) * previewGain_;
    }
}
bool TeaMidiController::setVirtualMidiEnabled(bool enable) {
    virtualActive_.store(false);
    signalThreadShouldExit();
    notify();
    stopThread(-1);
    virtualOutput_.reset();
    virtualRead_.store(virtualWrite_.load());
    if (!enable) {
        virtualStatus_ = "Virtual MIDI off";
        return true;
    }
    virtualOutput_ = juce::MidiOutput::createNewDevice("TeaMIDI");
    if (!virtualOutput_) {
        virtualStatus_ = "Virtual MIDI unavailable";
        return false;
    }
    virtualPanic_.store(false);
    virtualActive_.store(true);
    virtualStatus_ = "TeaMIDI virtual MIDI active";
    startThread();
    return true;
}
juce::String TeaMidiController::virtualMidiStatus() const {
    return virtualStatus_;
}
void TeaMidiController::publishVirtual(const tea::MidiEventBuffer &events,
                                       double processStartedMs) noexcept {
    if (!virtualActive_.load(std::memory_order_acquire))
        return;
    auto w = virtualWrite_.load(std::memory_order_relaxed);
    const auto r = virtualRead_.load(std::memory_order_acquire);
    bool overflow = false;
    for (int i = 0; i < events.count; ++i) {
        if (w - r == virtualQueue_.size()) {
            overflow = true;
            break;
        }
        const auto e = events.events[i];
        virtualQueue_[w % virtualQueue_.size()] = {e, processStartedMs +
                                                          1000.0 * std::max(e.offset, 0) / rate_};
        ++w;
    }
    virtualWrite_.store(w, std::memory_order_release);
    if (overflow)
        virtualPanic_.store(true, std::memory_order_release);
}
void TeaMidiController::run() {
    const auto panic = [&]() {
        if (virtualOutput_)
            for (int ch = 1; ch <= 16; ++ch) {
                virtualOutput_->sendMessageNow(juce::MidiMessage::allSoundOff(ch));
                virtualOutput_->sendMessageNow(juce::MidiMessage::allNotesOff(ch));
            }
    };
    while (!threadShouldExit()) {
        if (virtualPanic_.exchange(false)) {
            panic();
            virtualRead_.store(virtualWrite_.load(std::memory_order_acquire), std::memory_order_release);
        }
        unsigned r = virtualRead_.load(std::memory_order_relaxed);
        const unsigned w = virtualWrite_.load(std::memory_order_acquire);
        while (r != w) {
            const auto queued = virtualQueue_[r % virtualQueue_.size()];
            if (juce::Time::getMillisecondCounterHiRes() < queued.deadlineMs)
                break;
            const auto e = queued.event;
            const juce::uint8 bytes[] = {e.status, e.data1, e.data2};
            if (virtualOutput_)
                virtualOutput_->sendMessageNow(juce::MidiMessage(bytes, messageLength(e.status)));
            ++r;
        }
        virtualRead_.store(r, std::memory_order_release);
        wait(1);
    }
    panic();
}
