#include <cstddef>
#include "MidiEngine.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <new>
#include <vector>
static bool recordAllocations = false;
static unsigned realtimeAllocations = 0;
void *operator new(std::size_t size) {
    if (recordAllocations)
        ++realtimeAllocations;
    if (void *p = std::malloc(size))
        return p;
    throw std::bad_alloc();
}
void *operator new[](std::size_t size) {
    return ::operator new(size);
}
void operator delete(void *p) noexcept {
    std::free(p);
}
void operator delete[](void *p) noexcept {
    std::free(p);
}
namespace {
constexpr double pi = 3.14159265358979323846;
int failures = 0, checks = 0;
void check(bool ok, const char *name) {
    ++checks;
    std::printf("%s: %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok)
        ++failures;
}
struct Event {
    int time, status, a, b;
    bool operator==(const Event &e) const {
        return time == e.time && status == e.status && a == e.a && b == e.b;
    }
};
std::vector<float> tone(double hz, double duration = .35, double sr = 48000, float amplitude = .3f) {
    std::vector<float> x(static_cast<int>(duration * sr));
    for (int i = 0; i < (int)x.size(); ++i)
        x[i] = amplitude * static_cast<float>(std::sin(2 * pi * hz * i / sr));
    return x;
}
std::vector<Event> run(tea::MidiEngine &e, const std::vector<float> &x, int block = 256,
                       int channels = 1) {
    std::vector<Event> result;
    tea::MidiEventBuffer out;
    std::vector<float> opposite(block);
    for (int at = 0; at < (int)x.size(); at += block) {
        int n = std::min(block, (int)x.size() - at);
        for (int i = 0; i < n; ++i)
            opposite[i] = -x[at + i];
        const float *ptrs[] = {x.data() + at, opposite.data()};
        e.process(ptrs, channels, n, out);
        if (out.overflow) {
            std::puts("Unexpected event overflow");
            ++failures;
        }
        for (int i = 0; i < out.count; ++i) {
            auto v = out.events[i];
            if (v.offset < 0 || v.offset >= n) {
                std::puts("Bad sample offset");
                ++failures;
            }
            result.push_back({at + v.offset, v.status, v.data1, v.data2});
        }
    }
    return result;
}
bool note(const std::vector<Event> &e, int value, int type = 0x90, int channel = -1) {
    return std::any_of(e.begin(), e.end(), [=](auto v) {
        return (v.status & 0xf0) == type && v.a == value &&
               (channel < 0 || (v.status & 15) == channel - 1);
    });
}
std::vector<float> burst(double hz) {
    auto x = tone(hz, .15);
    for (int i = 0; i < (int)x.size(); ++i)
        x[i] *= std::exp(-i / 1500.0);
    return x;
}
} // namespace
int main() {
    const auto start = std::chrono::steady_clock::now();
    auto engine = std::make_unique<tea::MidiEngine>();
    auto &e = *engine;
    tea::MidiParameters p;
    e.prepare(48000, 512);
    auto events = run(e, tone(220));
    check(note(events, 57), "220 Hz emits MIDI 57");
    check(std::abs(e.pitchMidi() - 57) < .15f, "detector reports actual MIDI pitch");
    events = run(e, tone(261.625565));
    check(note(events, 57, 0x80) && note(events, 60), "new pitch releases prior note before transition");
    e.reset();
    run(e, tone(220));
    auto off = run(e, std::vector<float>(24000));
    check(note(off, 57, 0x80), "silence releases held pitch");
    e.reset();
    p.scale = 5;
    p.customMask = 1u << 10;
    e.setParameters(p);
    events = run(e, tone(220));
    check(note(events, 58) && !note(events, 57), "absolute custom mask snaps A to Bb");
    e.reset();
    p.customMask = 0;
    e.setParameters(p);
    events = run(e, tone(220));
    check(!note(events, 57), "empty custom mask emits no pitch notes");
    e.reset();
    p = {};
    p.key = 2;
    p.scale = 1;
    e.setParameters(p);
    events = run(e, tone(261.625565));
    check(note(events, 61), "D major scale snaps C to C sharp");
    e.reset();
    p = {};
    p.bendMode = 1;
    e.setParameters(p);
    events = run(e, tone(220 * std::exp2(.3 / 12)));
    check(std::any_of(events.begin(), events.end(),
                      [](auto v) { return (v.status & 0xf0) == 0xe0 && (v.a + (v.b << 7)) > 8500; }),
          "continuous mode emits actual fractional pitch bend");
    // First-note tuning must not wait for the unrelated spectral CC clock.
    e.reset();
    p = {};
    p.ccRateHz = 1;
    p.chordEnabled = true;
    p.chordChannel = 5;
    e.setParameters(p);
    events = run(e, tone(220 * std::exp2(.3 / 12), .25));
    for (int channel : {1, 5}) {
        int wheel = 8192;
        bool tunedAtOnset = false;
        int firstOnset = -1, firstBent = -1;
        for (auto v : events) {
            if (v.status == 0xe0 + channel - 1) {
                wheel = v.a + (v.b << 7);
                if (wheel > 9000 && firstBent < 0)
                    firstBent = v.time;
            }
            if (v.status == 0x90 + channel - 1) {
                if (firstOnset < 0) {
                    firstOnset = v.time;
                    tunedAtOnset = wheel > 9000 && wheel < 9800;
                }
            }
        }
        std::printf("initial bend channel=%d onset=%d firstBent=%d samples\n", channel, firstOnset,
                    firstBent);
        check(tunedAtOnset, "fractional melody/chord bend precedes first note-on even at 1Hz CC rate");
    }
    events = run(e, tone(261.625565 * std::exp2(-.3 / 12), .25));
    for (int channel : {1, 5}) {
        int wheel = 8192;
        bool tunedAtTransition = false;
        for (auto v : events) {
            if (v.status == 0xe0 + channel - 1)
                wheel = v.a + (v.b << 7);
            if (v.status == 0x90 + channel - 1 && v.a == 60) {
                tunedAtTransition = wheel > 6600 && wheel < 7400;
                break;
            }
        }
        check(tunedAtTransition,
              "fractional downward bend precedes changed melody/chord note before next CC tick");
    }
    e.reset();
    p = {};
    p.bendMode = 0;
    e.setParameters(p);
    events = run(e, tone(220 * std::exp2(.3 / 12)));
    check(std::none_of(events.begin(), events.end(),
                       [](auto v) { return (v.status & 0xf0) == 0xe0 && (v.a + (v.b << 7)) != 8192; }),
          "bend off remains centered");
    e.reset();
    p = {};
    p.bendMode = 2;
    p.scale = 5;
    p.customMask = 1u << 9;
    e.setParameters(p);
    events = run(e, tone(220 * std::exp2(1.1 / 12)));
    check(std::any_of(events.begin(), events.end(),
                      [](auto v) {
                          return (v.status & 0xf0) == 0xe0 && std::abs((v.a + (v.b << 7)) - 12288) < 100;
                      }),
          "quantized bend emits whole semitone offsets");
    e.reset();
    p = {};
    p.transpose = 12;
    p.minMidi = 60;
    p.maxMidi = 72;
    e.setParameters(p);
    events = run(e, tone(220));
    check(note(events, 69), "transpose and MIDI range apply before voicing");
    e.reset();
    p = {};
    p.bendRange = 12.5f;
    e.setParameters(p);
    events = run(e, tone(220));
    std::vector<Event> rpn;
    for (auto v : events)
        if ((v.status & 0xf0) == 0xb0)
            rpn.push_back(v);
    const int expectedControls[] = {101, 100, 6, 38, 101, 100};
    const int expectedValues[] = {0, 0, 12, 50, 127, 127};
    bool configured = rpn.size() == 6;
    for (int i = 0; i < 6 && i < (int)rpn.size(); ++i)
        configured = configured && rpn[i].a == expectedControls[i] && rpn[i].b == expectedValues[i];
    check(configured,
          "initial bend range configures receiver using ordered RPN semitones/cents and null");
    p.bendRange = 7.25f;
    p.pitchChannel = 6;
    e.setParameters(p);
    events = run(e, tone(220));
    check(std::any_of(events.begin(), events.end(),
                      [](auto v) { return v.status == 0xb5 && v.a == 6 && v.b == 7; }) &&
              std::any_of(events.begin(), events.end(),
                          [](auto v) { return v.status == 0xb5 && v.a == 38 && v.b == 25; }),
          "channel and range changes reconfigure receiver sensitivity");
    e.reset();
    p = {};
    p.chordEnabled = true;
    p.pitchChannel = 3;
    p.chordChannel = 3;
    e.setParameters(p);
    events = run(e, tone(220));
    check(note(events, 57, 0x90, 3) && note(events, 61, 0x90, 3) && note(events, 64, 0x90, 3),
          "major chord and channel routing");
    check(std::count_if(events.begin(), events.end(),
                        [](auto v) { return v.status == 0x92 && v.a == 57; }) == 1,
          "same-channel melody/chord root note is deduplicated");
    p.chordInversion = 1;
    e.setParameters(p);
    events = run(e, tone(220));
    check(note(events, 57, 0x80, 3) && note(events, 69, 0x90, 3),
          "inversion releases old voicing and emits raised root");
    e.reset();
    p = {};
    p.chordEnabled = true;
    p.pitchChannel = 2;
    p.chordChannel = 5;
    p.chordIncludeRoot = false;
    p.chordFollowOctave = false;
    p.chordOctave = 4;
    p.chordTranspose = 12;
    e.setParameters(p);
    events = run(e, tone(220));
    check(note(events, 57, 0x90, 2) && note(events, 85, 0x90, 5) && note(events, 88, 0x90, 5) &&
              !note(events, 81, 0x90, 5),
          "melody and fixed-octave transposed rootless chord use independent channels");
    auto releases = run(e, std::vector<float>(24000));
    check(note(releases, 57, 0x80, 2) && note(releases, 85, 0x80, 5) && note(releases, 88, 0x80, 5),
          "silence releases every melody/chord note on original channel");
    e.reset();
    p = {};
    p.chordEnabled = true;
    p.chordBend = false;
    p.pitchChannel = 2;
    p.chordChannel = 5;
    e.setParameters(p);
    events = run(e, tone(220 * std::exp2(.3 / 12)));
    check(std::any_of(events.begin(), events.end(),
                      [](auto v) { return v.status == 0xe1 && (v.a + (v.b << 7)) > 8192; }) &&
              std::none_of(events.begin(), events.end(),
                           [](auto v) { return v.status == 0xe4 && (v.a + (v.b << 7)) != 8192; }),
          "chord bend disabled preserves melody bend with centered chord channel");
    check(std::any_of(events.begin(), events.end(),
                      [](auto v) { return v.status == 0xe4 && v.a == 0 && v.b == 64; }),
          "chord bend disabled explicitly centers separate receiver channel");
    p.chordBend = true;
    e.setParameters(p);
    events = run(e, tone(220 * std::exp2(.3 / 12)));
    check(std::any_of(events.begin(), events.end(),
                      [](auto v) { return v.status == 0xe4 && (v.a + (v.b << 7)) > 8192; }) &&
              std::any_of(events.begin(), events.end(),
                          [](auto v) { return v.status == 0xb4 && v.a == 6 && v.b == 2; }),
          "chord bend enabled sends wheel and sensitivity RPN to chord channel");
    tea::MidiEventBuffer out;
    e.panic(out);
    check(out.count >= 3 && std::none_of(out.events.begin(), out.events.begin() + out.count,
                                         [](auto v) { return (v.status & 0xf0) == 0x90; }),
          "panic emits chord note-offs");
    e.reset();
    p = {};
    e.setParameters(p);
    run(e, tone(220));
    e.reset();
    events = run(e, std::vector<float>(256));
    check(note(events, 57, 0x80), "reset defers held note-offs to next output");
    e.reset();
    p.pitchEnabled = false;
    p.ccEnabled = true;
    e.setParameters(p);
    events = run(e, tone(3000));
    int ccs = 0;
    bool bounds = true;
    for (auto v : events)
        if ((v.status & 0xf0) == 0xb0) {
            ++ccs;
            bounds = bounds && v.a <= 119 && v.b <= 127;
        }
    auto values = e.ccValues();
    for (auto v : values)
        bounds = bounds && std::isfinite(v) && v >= 0 && v <= 1;
    check(bounds && ccs > 0 && ccs <= 4 * 12, "four spectral CC controls bounded and rate limited");
    e.reset();
    auto vowel = tone(300);
    auto upper = tone(2400);
    for (int i = 0; i < (int)vowel.size(); ++i)
        vowel[i] += upper[i];
    run(e, vowel);
    auto vowelValues = e.ccValues();
    check(vowelValues[1] > vowelValues[0] && vowelValues[1] > vowelValues[2],
          "EEE spectral vowel template responds to 300/2400 Hz formants");
    check(std::abs(vowelValues[0] + vowelValues[1] + vowelValues[2] - 1) < .001f,
          "three vowel controls normalize to unity");
    e.reset();
    p = {};
    p.pitchEnabled = false;
    p.ccEnabled = true;
    p.ccInputMin[3] = .2f;
    p.ccInputMax[3] = .8f;
    p.ccOutputMin[3] = 20;
    p.ccOutputMax[3] = 90;
    e.setParameters(p);
    events = run(e, std::vector<float>(8000));
    check(std::any_of(events.begin(), events.end(),
                      [](auto v) { return v.status == 0xb0 && v.a == 71 && v.b == 20; }),
          "CC input below lower bound emits output minimum");
    p.ccInputMax[3] = .3f;
    e.setParameters(p);
    events = run(e, tone(220));
    check(std::any_of(events.begin(), events.end(),
                      [](auto v) { return v.status == 0xb0 && v.a == 71 && v.b == 90; }),
          "CC input above upper bound clips at output maximum");
    e.startCalibration();
    run(e, tone(220, .15, 48000, .001f));
    e.stopCalibration();
    check(e.noiseFloor() < -50 && e.recommendedThresholdDb() > e.noiseFloor(),
          "calibration measures noise and recommends headroom");
    e.reset();
    p = {};
    p.pitchEnabled = false;
    p.triggerEnabled[0] = p.triggerEnabled[1] = true;
    p.triggerThreshold = .1f;
    e.setParameters(p);
    e.startTraining(0);
    run(e, std::vector<float>(12000));
    run(e, burst(100));
    e.stopTraining();
    e.startTraining(1);
    run(e, std::vector<float>(12000));
    run(e, burst(3000));
    e.stopTraining();
    const auto trained = e.trainingState();
    check(trained.examples[0] > 0 && trained.examples[1] > 0,
          "two trigger prototypes train from audio onsets");
    run(e, std::vector<float>(12000));
    events = run(e, burst(100));
    check(note(events, 36, 0x90, 10) && !note(events, 38, 0x90, 10),
          "trained low burst classified separately");
    run(e, std::vector<float>(12000));
    events = run(e, burst(3000));
    check(note(events, 38, 0x90, 10) && !note(events, 36, 0x90, 10),
          "trained high burst classified separately");
    check(note(events, 38, 0x80, 10), "trigger gate releases note");
    int triggers = 0;
    for (auto v : events)
        if ((v.status & 0xf0) == 0x90)
            ++triggers;
    check(triggers == 1, "refractory prevents repeated burst trigger");
    p.triggerDynamic = false;
    e.setParameters(p);
    run(e, std::vector<float>(12000));
    events = run(e, burst(100));
    check(std::any_of(events.begin(), events.end(),
                      [](auto v) { return (v.status & 0xf0) == 0x90 && v.a == 36 && v.b == 127; }),
          "trigger dynamic off sends fixed velocity 127");
    auto restored = std::make_unique<tea::MidiEngine>();
    restored->prepare(48000, 512);
    restored->setParameters(p);
    restored->setTrainingState(trained);
    events = run(*restored, burst(100));
    check(note(events, 36, 0x90, 10), "training state round trip preserves classifier");
    e.prepare(48000, 512);
    p = {};
    p.pitchEnabled = false;
    p.ccEnabled = true;
    e.setParameters(p);
    run(e, tone(100));
    p.ccEnabled = false;
    e.setParameters(p);
    run(e, std::vector<float>(24000));
    e.startTraining(2);
    run(e, tone(100, .15));
    e.stopTraining();
    check(e.trainingState().examples[2] > 0,
          "training after idle feature analysis detects a fresh onset without stale level history");
    // A microphone's DC bias must not lift an inaudibly quiet melody above the
    // sensitivity threshold. These settings match the separate TeaMIDI processor.
    for (float dc : {0.f, .1f}) {
        e.prepare(48000, 512);
        p = {};
        p.bendMode = 0;
        p.confidence = .7f;
        p.minMidi = 0;
        p.maxMidi = 127;
        e.setParameters(p);
        run(e, std::vector<float>(48000, dc));
        auto weak = tone(220, .6, 48000, .001f);
        for (auto &x : weak)
            x += dc;
        events = run(e, weak);
        const auto ons = std::count_if(events.begin(), events.end(),
                                       [](auto v) { return (v.status & 0xf0) == 0x90; });
        std::printf("DC rejection bias=%.3f weak_note_ons=%td level=%.2fdB\n", dc, ons, e.levelDb());
        check(ons == 0 && e.levelDb() < -60,
              "DC-biased quiet melody remains below sensitivity and emits no notes");
        auto strong = tone(220, .25, 48000, .1f);
        for (auto &x : strong)
            x += dc;
        events = run(e, strong);
        check(note(events, 57), "audible melody remains MIDI57 with or without DC bias");
        auto bass = tone(55.5, .35, 48000, .1f);
        for (auto &x : bass)
            x += dc;
        events = run(e, bass);
        check(note(events, 33) && std::abs(e.pitchMidi() - 33.157) < .15f,
              "DC rejection preserves the 55.5Hz low vocal register");
    }
    auto a = std::make_unique<tea::MidiEngine>();
    auto b = std::make_unique<tea::MidiEngine>();
    a->prepare(48000, 512);
    b->prepare(48000, 512);
    p = {};
    p.ccEnabled = true;
    a->setParameters(p);
    b->setParameters(p);
    auto signal = tone(220);
    auto ea = run(*a, signal, 7), eb = run(*b, signal, 512, 2);
    check(ea == eb, "sample event timeline invariant across block partitions and antiphase stereo");
    for (double rate : {8000., 44100., 96000., 192000.}) {
        e.prepare(rate, 512);
        p = {};
        e.setParameters(p);
        events = run(e, tone(220, .18, rate));
        check(note(events, 57), "supported sample rate detects pitch");
    }
    e.prepare(std::numeric_limits<double>::quiet_NaN(), 256);
    events = run(e, tone(220));
    check(!note(events, 57), "invalid sample rate safely suppresses pitch");
    e.prepare(48000, 256);
    std::vector<float> bad(8192, std::numeric_limits<float>::infinity());
    bad[1] = std::numeric_limits<float>::quiet_NaN();
    events = run(e, bad);
    check(std::isfinite(e.levelDb()) && std::isfinite(e.confidence()), "nonfinite audio is sanitized");
    e.process(nullptr, 0, 512, out);
    check(out.count == 0, "missing input processes as silence safely");
    // An intentionally enormous callback proves bounded buffers and recovery MIDI.
    e.prepare(48000, 256);
    p = {};
    p.ccEnabled = true;
    p.ccRateHz = 100;
    p.pitchEnabled = false;
    e.setParameters(p);
    std::vector<float> huge(48000 * 12);
    for (int i = 0; i < (int)huge.size(); ++i)
        huge[i] = (.1f + .2f * std::sin(i * .0007f)) *
                  std::sin(2 * pi * (220 + 2000 * (.5 + .5 * std::sin(i * .0013))) * i / 48000);
    const float *hp = huge.data();
    e.process(&hp, 1, (int)huge.size(), out);
    if (out.overflow) {
        const float *silence = nullptr;
        e.process(&silence, 1, 32, out);
        check(out.count >= 48, "overflow recovery emits all-channel note kill and bend reset");
    } else
        check(out.count <= 512, "event buffer remains bounded");
    e.prepare(48000, 512);
    p = {};
    p.ccEnabled = true;
    const auto probe = tone(220);
    const float *probePtr = probe.data();
    recordAllocations = true;
    e.setParameters(p);
    e.startCalibration();
    e.startTraining(0);
    e.process(&probePtr, 1, (int)probe.size(), out);
    e.stopTraining();
    e.stopCalibration();
    e.panic(out);
    e.reset();
    recordAllocations = false;
    check(realtimeAllocations == 0,
          "process, settings, calibration, training, panic, reset allocate no heap memory");
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("%d checks, %d failures; elapsed %.3f seconds\n", checks, failures, seconds);
    return failures ? 1 : 0;
}
