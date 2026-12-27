#include "MidiController.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <memory>
#if JUCE_MAC
#include <CoreFoundation/CoreFoundation.h>
#endif
// Keep behavioral checks active when linked against JUCE's release archive.
#undef assert
#define assert(condition)                                                                               \
    do {                                                                                                \
        if (!(condition)) {                                                                             \
            std::cerr << "FAIL " #condition << '\n';                                                    \
            return 1;                                                                                   \
        }                                                                                               \
    } while (false)
struct TimingProbe final : juce::MidiInputCallback {
    std::atomic<double> on{-1}, off{-1};
    void handleIncomingMidiMessage(juce::MidiInput *, const juce::MidiMessage &m) override {
        if (m.getNoteNumber() != 57)
            return;
        if (m.isNoteOn())
            on.store(juce::Time::getMillisecondCounterHiRes());
        if (m.isNoteOff())
            off.store(juce::Time::getMillisecondCounterHiRes());
    }
};
int main() {
    juce::ScopedJuceInitialiser_GUI gui;
    auto c = std::make_unique<TeaMidiController>();
    c->prepare(48000, 512);
    tea::MidiParameters p;
    p.confidence = .6f;
    p.attackMs = 0;
    p.releaseMs = 5000;
    p.bendMode = 0;
    p.thresholdDb = -50;
    c->setParameters(p, true, false, true, 0, -12, 120);
    assert(c->command(4, 2));
    float samples[512]{};
    const float *input[] = {samples};
    tea::MidiEventBuffer events;
    c->process(input, 1, 512, events);
    assert(c->training.load() == 2);
    assert(c->command(5));
    c->process(input, 1, 512, events);
    assert(c->training.load() == -1);
    double phase = 0;
    auto tone = [&](int blocks, bool sound = true) {
        for (int b = 0; b < blocks; ++b) {
            for (float &sample : samples) {
                sample = sound ? .3f * static_cast<float>(std::sin(phase)) : 0;
                phase += 6.283185307179586 * 220 / 48000;
            }
            c->process(input, 1, 512, events);
        }
    };
    auto hasOff = [](const tea::MidiEventBuffer &e) {
        for (int i = 0; i < e.count; ++i)
            if ((e.events[i].status & 0xf0) == 0x80 && e.events[i].data1 == 57)
                return true;
        return false;
    };
    c->command(6);
    c->process(input, 1, 512, events);
    assert(c->recording.load());
    tone(96);
    assert(c->captureCount.load() > 0);
    assert(std::abs(c->pitch.load() - 57) < .3f);
    c->command(7);
    c->process(input, 1, 512, events);
    assert(!c->recording.load());
    assert(hasOff(events));
    auto file = juce::File::getSpecialLocation(juce::File::tempDirectory)
                    .getChildFile("TeaMIDI-controller-test.mid");
    assert(c->exportMidi(file));
    juce::MidiFile midi;
    auto stream = file.createInputStream();
    assert(stream && midi.readFrom(*stream));
    assert(midi.getTimeFormat() == 960);
    bool noteOn = false, noteOff = false;
    double lastTick = 0;
    for (int t = 0; t < midi.getNumTracks(); ++t)
        for (int e = 0; e < midi.getTrack(t)->getNumEvents(); ++e) {
            const auto &m = midi.getTrack(t)->getEventPointer(e)->message;
            noteOn |= m.isNoteOn() && m.getNoteNumber() == 57;
            noteOff |= m.isNoteOff() && m.getNoteNumber() == 57;
            lastTick = std::max(lastTick, m.getTimeStamp());
        }
    assert(noteOn && noteOff && lastTick > 100);
    file.deleteFile();
    c->setHostTransport(true, true, true);
    tone(64);
    assert(c->recording.load());
    c->setHostTransport(true, false, true);
    c->process(input, 1, 512, events);
    assert(!c->recording.load() && hasOff(events));
    c->setHostTransport(false, false, false);
    c->command(6);
    tone(64);
    c->reset();
    c->process(input, 1, 512, events);
    assert(!c->recording.load() && hasOff(events) && c->captureCount.load() > 0);
    const int retained = c->captureCount.load();
    c->process(input, 1, 512, events);
    assert(c->captureCount.load() == retained);
    c->command(6);
    tone(64);
    c->setParameters(p, false, false, false, 0, -12, 120);
    c->process(input, 1, 512, events);
    assert(!c->recording.load() && hasOff(events) && c->captureCount.load() > 0);
    c->setParameters(p, true, true, true, 0, -12, 120);
    c->command(6);
    c->process(input, 1, 512, events);
    assert(!c->recording.load());
    c->setParameters(p, true, false, true, 0, -12, 120);
    events.clear();
    events.events[events.count++] = {100, 0x90, 69, 100};
    float out[512]{};
    float *output[] = {out};
    c->renderPreview(output, 1, 512, events);
    for (int i = 0; i < 100; ++i)
        assert(out[i] == 0);
    float energy = 0;
    for (int i = 100; i < 512; ++i)
        energy += out[i] * out[i];
    assert(energy > 0);
    c->command(4, 2);
    tone(20, false);
    for (int i = 0; i < 3; ++i) {
        tone(12, true);
        tone(20, false);
    }
    c->command(5);
    tone(1, false);
    auto state = c->saveTraining();
    const int trained = static_cast<int>(state.getChild(2).getProperty("examples"));
    assert(trained > 0);
    float prototypeEnergy = 0;
    for (int f = 0; f < 8; ++f)
        prototypeEnergy += static_cast<float>(state.getChild(2).getProperty("f" + juce::String(f)));
    assert(prototypeEnergy > 0);
    auto restored = std::make_unique<TeaMidiController>();
    restored->prepare(48000, 512);
    restored->restoreTraining(state);
    assert(static_cast<int>(restored->saveTraining().getChild(2).getProperty("examples")) == trained);
    restored->process(input, 1, 512, events);
    assert(restored->examples[2].load() == trained);
    for (int f = 0; f < 8; ++f)
        assert(static_cast<float>(
                   restored->saveTraining().getChild(2).getProperty("f" + juce::String(f))) ==
               static_cast<float>(state.getChild(2).getProperty("f" + juce::String(f))));
    c->setParameters(p, false, false, false, 0, -12, 120);
    c->command(1);
    c->reset();
    c->process(input, 1, 512, events);
    assert(events.count < 64);
    auto timed = std::make_unique<TeaMidiController>();
    timed->prepare(48000, 512);
    p.releaseMs = 20;
    timed->setParameters(p, true, false, false, 0, -12, 120);
    const auto inputsBefore = juce::MidiInput::getAvailableDevices();
    if (timed->setVirtualMidiEnabled(true)) {
        TimingProbe probe;
        std::unique_ptr<juce::MidiInput> loopback;
        for (int attempt = 0; attempt < 50 && !loopback; ++attempt) {
            const auto devices = juce::MidiInput::getAvailableDevices();
            if (attempt == 0 || attempt == 49)
                for (const auto &device : devices)
                    std::cout << "Native MIDI input: " << device.name << " [" << device.identifier
                              << "]\n";
            for (const auto &device : devices) {
                bool existed = false;
                for (const auto &old : inputsBefore)
                    existed |= old.identifier == device.identifier;
                if (!existed && device.name.containsIgnoreCase("TeaMIDI")) {
                    std::cout << "Opening newly created TeaMIDI input: " << device.name << " ["
                              << device.identifier << "]\n";
                    loopback = juce::MidiInput::openDevice(device.identifier, &probe);
                    if (loopback)
                        break;
                }
            }
            if (!loopback) {
#if JUCE_MAC
                CFRunLoopRunInMode(kCFRunLoopDefaultMode, .02, false);
#else
                juce::Thread::sleep(20);
#endif
            }
        }
        if (loopback) {
            loopback->start();
            std::vector<float> longBlock(48000);
            for (int i = 0; i < 24000; ++i)
                longBlock[i] = .3f * static_cast<float>(std::sin(6.283185307179586 * 220 * i / 48000));
            const float *longInput[] = {longBlock.data()};
            timed->process(longInput, 1, 48000, events);
            double expectedOn = -1, expectedOff = -1;
            for (int i = 0; i < events.count; ++i) {
                const auto e = events.events[i];
                if (e.data1 == 57 && (e.status & 0xf0) == 0x90)
                    expectedOn = e.offset / 48.0;
                if (e.data1 == 57 && (e.status & 0xf0) == 0x80)
                    expectedOff = e.offset / 48.0;
            }
            assert(expectedOn >= 0 && expectedOff > expectedOn);
            juce::Thread::sleep(1100);
            assert(probe.on.load() >= 0 && probe.off.load() > probe.on.load());
            const double measured = probe.off.load() - probe.on.load();
            assert(measured > 200 && std::abs(measured - (expectedOff - expectedOn)) < 150);
            std::cout << "Native virtual MIDI note duration: " << measured << " ms, queued "
                      << expectedOff - expectedOn << " ms\n";
            loopback->stop();
        } else
            std::cout << "SKIP native virtual MIDI timing: loopback input unavailable\n";
        timed->setVirtualMidiEnabled(false);
    } else
        std::cout << "SKIP native virtual MIDI timing: virtual port unavailable\n";
    std::cout
        << "MidiController command/capture/export/auto-key guard/preview timing/state checks passed\n";
}
