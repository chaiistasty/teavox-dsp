#include "MidiEngine.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace {
constexpr double pi = 3.14159265358979323846;
struct Event {
    int time, status, note, velocity;
    bool operator==(const Event &x) const {
        return time == x.time && status == x.status && note == x.note && velocity == x.velocity;
    }
};
int failures = 0;
void check(bool ok, const char *name) {
    std::printf("%s: %s\n", ok ? "PASS" : "FAIL", name);
    failures += !ok;
}
// Phase-continuous, harmonic, softly amplitude-modulated hum with deterministic
// breath noise. This exercises the actual detector, not injected MIDI estimates.
std::vector<float> hum(
    double seconds, double sr, const std::function<double(double)> &pitch,
    const std::function<double(double)> &gain = [](double) { return .18; }) {
    std::vector<float> audio(static_cast<int>(seconds * sr));
    double phase = 0;
    std::uint32_t seed = 1267;
    for (int i = 0; i < (int)audio.size(); ++i) {
        const double t = i / sr;
        phase += 2 * pi * 440 * std::exp2((pitch(t) - 69) / 12) / sr;
        seed = 1664525 * seed + 1013904223;
        const double noise = ((seed >> 8) / 8388608.0 - 1) * .006;
        audio[i] = static_cast<float>(
            gain(t) * (1 + .06 * std::sin(2 * pi * 3.1 * t)) *
            (std::sin(phase) + .42 * std::sin(2 * phase + .3) + .18 * std::sin(3 * phase + .7) + noise));
    }
    return audio;
}
std::vector<Event> run(const std::vector<float> &audio, double sr = 48000, int block = 256,
                       const tea::MidiParameters &p = {}) {
    auto engine = std::make_unique<tea::MidiEngine>();
    engine->prepare(sr, block);
    engine->setParameters(p);
    tea::MidiEventBuffer out;
    std::vector<Event> result;
    for (int at = 0; at < (int)audio.size(); at += block) {
        const int n = std::min(block, (int)audio.size() - at);
        const float *input = audio.data() + at;
        engine->process(&input, 1, n, out);
        if (out.overflow) {
            std::puts("FAIL: bounded MIDI output");
            ++failures;
        }
        for (int k = 0; k < out.count; ++k) {
            const auto &e = out.events[k];
            result.push_back({at + e.offset, e.status, e.data1, e.data2});
        }
    }
    return result;
}
std::vector<Event> notes(const std::vector<Event> &all) {
    std::vector<Event> result;
    for (auto e : all)
        if ((e.status & 0xf0) == 0x90 && e.velocity)
            result.push_back(e);
    return result;
}
double firstNoteMs(const std::vector<Event> &events, int target, double sr, double after = 0) {
    for (auto e : events)
        if (e.note == target && e.time >= after * sr)
            return 1000 * (e.time / sr - after);
    return 1e9;
}
void summary(const char *fixture, const std::vector<Event> &ons, double sr) {
    std::printf("METRIC %s note_ons=%zu", fixture, ons.size());
    for (auto e : ons)
        std::printf(" %d@%.1fms", e.note, 1000 * e.time / sr);
    std::puts("");
}
} // namespace
int main() {
    const auto start = std::chrono::steady_clock::now();
    auto boundary = hum(2.2, 48000, [](double t) { return 57.50 + .40 * std::sin(2 * pi * 5.6 * t); });
    auto boundaryEvents = run(boundary), boundaryOns = notes(boundaryEvents);
    summary("boundary_vibrato", boundaryOns, 48000);
    check(boundaryOns.size() == 1, "boundary-centered harmonic vibrato holds one intended note");
    auto drifting = notes(run(hum(2.0, 48000, [](double t) {
        return 57.5 + .42 * std::sin(2 * pi * 5 * t) + .04 * std::sin(2 * pi * .7 * t);
    })));
    summary("drifting_boundary", drifting, 48000);
    check(drifting.size() == 1, "small center drift during boundary vibrato preserves one note");
    auto centered =
        notes(run(hum(1.5, 48000, [](double t) { return 57 + .38 * std::sin(2 * pi * 5.4 * t); })));
    summary("centered_vibrato", centered, 48000);
    check(centered.size() == 1, "centered vocal vibrato remains one note");
    auto glitches = notes(run(hum(1.4, 48000, [](double t) {
        return t > .42 && t < .432 ? 64 : t > .82 && t < .842 ? 69 : 57;
    })));
    summary("outlier_octave", glitches, 48000);
    check(glitches.size() == 1 && glitches.front().note == 57,
          "brief interval and octave glitches do not rearticulate held hum");
    auto holes = notes(run(hum(
        1.2, 48000, [](double) { return 57; },
        [](double t) { return (t > .35 && t < .38) || (t > .7 && t < .735) ? 0 : .18; })));
    summary("confidence_holes", holes, 48000);
    check(holes.size() == 1, "short unvoiced holes preserve held note");
    auto quiet = notes(run(
        hum(.7, 48000, [](double t) { return 57 + std::sin(300 * t); }, [](double) { return .0001; })));
    check(quiet.empty(), "quiet input below threshold emits no note");
    std::vector<float> noise(48000);
    std::uint32_t seed = 1907;
    for (float &sample : noise) {
        seed = 1664525 * seed + 1013904223;
        sample = .001f * static_cast<float>((seed >> 8) / 8388608.0 - 1);
    }
    check(notes(run(noise)).empty(), "quiet broadband room noise emits no note");
    auto semitone = notes(run(hum(1.0, 48000, [](double t) { return t < .4 ? 57 : 58; })));
    summary("semitone_step", semitone, 48000);
    const double semitoneDelay = firstNoteMs(semitone, 58, 48000, .4);
    std::printf("METRIC semitone_delay_ms=%.2f\n", semitoneDelay);
    check(semitone.size() == 2 && semitone.front().note == 57 && semitoneDelay <= 100,
          "intentional 100-cent step transitions within 100 ms");
    auto phrase = notes(run(hum(1.04, 48000, [](double t) {
        const int melody[] = {57, 59, 60, 62, 60, 59, 57, 58};
        return double(melody[std::min(7, int(t / .13))]);
    })));
    summary("fast_phrase", phrase, 48000);
    const int expected[] = {57, 59, 60, 62, 60, 59, 57, 58};
    bool matched = phrase.size() == 8;
    double maxDelay = 0;
    for (int i = 0; i < 8 && i < (int)phrase.size(); ++i) {
        matched = matched && phrase[i].note == expected[i];
        maxDelay = std::max(maxDelay, 1000 * (phrase[i].time / 48000.0 - i * .13));
    }
    std::printf("METRIC fast_phrase_max_delay_ms=%.2f\n", maxDelay);
    check(matched && maxDelay <= 100, "130-ms intentional phrase retains every note within 100 ms");
    for (float stability : {0.f, 100.f}) {
        tea::MidiParameters p;
        p.stability = stability;
        auto held = notes(run(boundary, 48000, 256, p));
        summary(stability == 0 ? "stability_0_boundary" : "stability_100_boundary", held, 48000);
        check(stability == 0 ? held.size() > 1 : held.size() == 1,
              "Stability extremes provide distinct response and sustained-note behavior");
        check(!held.empty() && !boundaryOns.empty() && held.front().time == boundaryOns.front().time,
              "Stability does not delay the first onset");
        auto step =
            notes(run(hum(.9, 48000, [](double t) { return t < .35 ? 57 : 58; }), 48000, 256, p));
        double delay = firstNoteMs(step, 58, 48000, .35);
        std::printf("METRIC stability_%.0f_semitone_delay_ms=%.2f\n", stability, delay);
        check(step.size() == 2 && delay < (stability == 0 ? 65 : 140),
              "both Stability extremes retain intentional semitone changes");
        if (stability == 0) {
            auto fast = notes(run(hum(.72, 48000,
                                      [](double t) {
                                          const int melody[] = {57, 59, 60, 62, 60, 59, 57, 58};
                                          return double(melody[std::min(7, int(t / .09))]);
                                      }),
                                  48000, 256, p));
            summary("stability_0_fast90ms", fast, 48000);
            bool accurate = fast.size() == 8;
            for (int i = 0; i < 8 && i < (int)fast.size(); ++i)
                accurate = accurate && fast[i].note == expected[i] &&
                           1000 * (fast[i].time / 48000.0 - i * .09) < 75;
            check(accurate,
                  "responsive setting retains eight 90-ms phrase notes with under 75-ms onset delay");
        }
    }
    check(boundaryEvents == run(boundary, 48000, 7) && boundaryEvents == run(boundary, 48000, 1024),
          "full sample event timeline is block partition invariant");
    for (double sr : {44100., 96000.}) {
        auto events = notes(
            run(hum(1.4, sr, [](double t) { return 57.5 + .4 * std::sin(2 * pi * 5.6 * t); }), sr, 127));
        summary(sr < 50000 ? "boundary_44k" : "boundary_96k", events, sr);
        check(events.size() == 1, "boundary stability independent of sample rate");
        auto step = notes(run(hum(.9, sr, [](double t) { return t < .35 ? 57 : 58; }), sr, 127));
        double delay = firstNoteMs(step, 58, sr, .35);
        std::printf("METRIC rate_%.0f_semitone_delay_ms=%.2f\n", sr, delay);
        check(step.size() == 2 && delay <= 105,
              "intentional semitone response remains bounded across sample rates");
    }
    auto silence = hum(.7, 48000, [](double) { return 57; }, [](double t) { return t < .35 ? .18 : 0; });
    auto released = run(silence);
    bool off = false;
    for (auto e : released)
        if ((e.status & 0xf0) == 0x80 && e.note == 57 && e.time / 48000.0 >= .35 &&
            e.time / 48000.0 < .50)
            off = true;
    check(off, "actual silence releases within 150 ms");
    // Steady 12-second audio, no allocations or fixture generation in timing.
    auto cpuSignal = hum(12, 48000, [](double t) { return 57 + .2 * std::sin(2 * pi * 5 * t); });
    for (bool features : {false, true}) {
        auto e = std::make_unique<tea::MidiEngine>();
        e->prepare(48000, 256);
        tea::MidiParameters p;
        p.ccEnabled = features;
        e->setParameters(p);
        tea::MidiEventBuffer out;
        const auto before = std::chrono::steady_clock::now();
        for (int at = 0; at < (int)cpuSignal.size(); at += 256) {
            const float *x = cpuSignal.data() + at;
            e->process(&x, 1, std::min(256, int(cpuSignal.size()) - at), out);
        }
        std::printf(
            "METRIC decoder_cpu_features_%s_ms=%.2f (12 seconds audio)\n", features ? "on" : "off",
            1000 * std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count());
    }
    std::printf("Stability tests: %d failures; %.3f seconds\n", failures,
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    return failures ? 1 : 0;
}
