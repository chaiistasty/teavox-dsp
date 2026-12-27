#include <cstddef>
#include "PitchEngine.h"
#include "PitchMath.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>
namespace {
constexpr double pi = 3.14159265358979323846;
int failures = 0;
void check(bool good, const char *message) {
    if (!good) {
        ++failures;
        std::printf("FAIL: %s\n", message);
    }
}
double midi(double hz) {
    return 69 + 12 * std::log2(hz / 440);
}
std::vector<float> tone(double sr, double hz, double seconds = 1.2) {
    std::vector<float> x(static_cast<std::size_t>(sr * seconds));
    for (std::size_t i = 0; i < x.size(); ++i)
        x[i] = 0.3f * std::sin(2 * pi * hz * i / sr);
    return x;
}
std::vector<float> vowel(double sr, double hz) {
    auto x = tone(sr, hz, 2);
    for (std::size_t i = 0; i < x.size(); ++i) {
        double value = 0;
        for (int harmonic = 1; harmonic <= 20; ++harmonic) {
            double f = hz * harmonic;
            double envelope = 0.4 + 2 * std::exp(-std::pow((f - 700) / 160, 2)) +
                              std::exp(-std::pow((f - 1200) / 220, 2)) +
                              0.5 * std::exp(-std::pow((f - 2500) / 300, 2));
            value += envelope / harmonic * std::sin(2 * pi * f * i / sr);
        }
        double fade = std::min({1.0, i / (sr * 0.02), (x.size() - 1 - i) / (sr * 0.02)});
        x[i] = static_cast<float>(value * 0.18 * fade);
    }
    return x;
}
void writeWav(const std::string &path, const std::vector<float> &x, unsigned sr) {
    auto *f = std::fopen(path.c_str(), "wb");
    check(f != nullptr, "audio fixture opens on SSD");
    if (!f)
        return;
    auto u16 = [&](unsigned v) {
        std::fputc(v & 255, f);
        std::fputc((v >> 8) & 255, f);
    };
    auto u32 = [&](unsigned v) {
        u16(v & 65535);
        u16(v >> 16);
    };
    std::fwrite("RIFF", 1, 4, f);
    u32(36 + static_cast<unsigned>(2 * x.size()));
    std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16);
    u16(1);
    u16(1);
    u32(sr);
    u32(sr * 2);
    u16(2);
    u16(16);
    std::fwrite("data", 1, 4, f);
    u32(static_cast<unsigned>(2 * x.size()));
    for (float v : x)
        u16(static_cast<unsigned>(static_cast<int>(std::clamp(v, -1.0f, 1.0f) * 32767)) & 65535);
    std::fclose(f);
}
void run(tea::PitchEngine &engine, std::vector<float> &l, std::vector<float> *r = nullptr) {
    const int blocks[] = {1, 63, 512, 17, 1024, 127};
    std::size_t i = 0, b = 0;
    while (i < l.size()) {
        const auto count = static_cast<int>(std::min<std::size_t>(blocks[b++ % 6], l.size() - i));
        float *channels[] = {l.data() + i, r ? r->data() + i : nullptr};
        engine.process(channels, r ? 2 : 1, count);
        i += count;
    }
}
// Independent spectral peak estimator: test output audio rather than the engine's telemetry.
double frequency(const std::vector<float> &x, double sr, double expected) {
    std::size_t start = x.size() / 2, n = x.size() - start;
    std::vector<double> window(n);
    for (std::size_t i = 0; i < n; ++i)
        window[i] = x[start + i] * (0.5 - 0.5 * std::cos(2 * pi * i / (n - 1)));
    double best = 0, bestHz = 0;
    for (double hz = expected * 0.9; hz < expected * 1.1; hz += 0.25) {
        double re = 0, im = 0;
        const double step = 2 * pi * hz / sr, cosine = std::cos(step), sine = std::sin(step);
        double oscillatorRe = 1, oscillatorIm = 0;
        for (std::size_t i = 0; i < n; ++i) {
            re += window[i] * oscillatorRe;
            im += window[i] * oscillatorIm;
            const double next = oscillatorRe * cosine - oscillatorIm * sine;
            oscillatorIm = oscillatorIm * cosine + oscillatorRe * sine;
            oscillatorRe = next;
        }
        double power = re * re + im * im;
        if (power > best) {
            best = power;
            bestHz = hz;
        }
    }
    return bestHz;
}
// Synthetic voiced source: fixed harmonics, continuously integrated F0. Never a human recording.
std::vector<float> movingVowel(double sr, double base, bool glide) {
    std::vector<float> x(static_cast<std::size_t>(sr * 3));
    double phase = 0;
    for (std::size_t i = 0; i < x.size(); ++i) {
        const double t = i / sr;
        const double cents = glide ? 100 * std::sin(2 * pi * 0.7 * t) : 40 * std::sin(2 * pi * 5 * t);
        phase += 2 * pi * base * std::exp2(cents / 1200) / sr;
        double y = 0;
        for (int h = 1; h <= 12; ++h)
            y += std::sin(h * phase) / std::pow(h, 1.4);
        x[i] = static_cast<float>(0.2 * y * std::min(1.0, t / 0.015));
    }
    return x;
}
// Time-domain output F0, independent of the detector: fractional positive crossings.
// Harmonics share phase and do not add positive crossings in this fixture.
double movingError(const std::vector<float> &x, double sr, double expected, double beginSeconds = 0.5,
                   double endSeconds = -0.1) {
    std::vector<double> crossings;
    for (std::size_t i = static_cast<std::size_t>(sr * beginSeconds);
         i + 1 < (endSeconds < 0 ? x.size() + sr * endSeconds : sr * endSeconds); ++i)
        if (x[i] <= 0 && x[i + 1] > 0)
            crossings.push_back(i - x[i] / (x[i + 1] - x[i]));
    double sum = 0;
    int count = 0;
    for (std::size_t i = 4; i < crossings.size(); ++i) {
        double hz = 4 * sr / (crossings[i] - crossings[i - 4]);
        const double cents = 1200 * std::log2(hz / expected);
        sum += cents * cents;
        ++count;
    }
    return count ? std::sqrt(sum / count) : 10000;
}
void movingRegressions(const std::string &output) {
    for (double base : {82.406889, 220.0, 440.0})
        for (bool glide : {false, true}) {
            tea::PitchEngine engine;
            engine.prepare(48000, 512);
            tea::PitchParameters p;
            p.retuneMs = 0;
            p.humanize = 0;
            p.midiTargetMidi = glide ? static_cast<float>(midi(base)) : -1;
            engine.setParameters(p);
            auto input = movingVowel(48000, base, glide);
            auto x = input;
            auto begin = std::chrono::steady_clock::now();
            run(engine, x);
            const double cost =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin)
                    .count();
            const double error = movingError(x, 48000, base);
            std::printf("moving base=%.2f %s rms=%.2fc cost=%.2fms\n", base, glide ? "glide" : "vibrato",
                        error, cost);
            check(error < 15, "hard retune flattens moving harmonic F0 within 15 cents RMS");
            if (!output.empty() && base == 220) {
                const auto name = glide ? "glide" : "vibrato";
                writeWav(output + "/synthetic-" + name + "-input.wav", input, 48000);
                writeWav(output + "/synthetic-" + name + "-corrected.wav", x, 48000);
            }
        }
}
// Measure a rendered harmonic directly, independently of detector telemetry.
double harmonicAmplitude(const std::vector<float> &x, double sr, double hz) {
    double real = 0, imaginary = 0, weight = 0;
    const std::size_t start = x.size() / 2, n = x.size() - start;
    for (std::size_t i = 0; i < n; ++i) {
        const double w = .5 - .5 * std::cos(2 * pi * i / (n - 1));
        real += w * x[start + i] * std::cos(2 * pi * hz * i / sr);
        imaginary += w * x[start + i] * std::sin(2 * pi * hz * i / sr);
        weight += w;
    }
    return 2 * std::hypot(real, imaginary) / weight;
}
void transpositionHarmonicRegression() {
    tea::PitchEngine engine;
    engine.prepare(48000, 512);
    tea::PitchParameters p;
    p.retuneMs = 0;
    p.humanize = 0;
    p.transposeSemitones = 12;
    // The explicit target preserves a non-MIDI-grid fundamental exactly.
    p.midiTargetMidi = static_cast<float>(midi(225));
    engine.setParameters(p);
    auto x = tone(48000, 225, 1.2);
    for (std::size_t i = 0; i < x.size(); ++i)
        x[i] += .1f * std::sin(2 * pi * 9000 * i / 48000);
    run(engine, x);
    // Sweep a narrow bin neighborhood to tolerate sub-cent detector bias.
    double amplitude = 0;
    for (double hz = 17985; hz <= 18015; hz += .5)
        amplitude = std::max(amplitude, harmonicAmplitude(x, 48000, hz));
    const double attenuationDb = 20 * std::log10(amplitude / .1);
    std::printf("octave-shift 9kHz harmonic output attenuation=%.3fdB\n", attenuationDb);
    check(attenuationDb > -.6 && attenuationDb < .6,
          "octave transposition preserves upper harmonic within 0.6dB");
}
} // namespace
int main(int argc, char **argv) {
    tea::PitchMath maths;
    maths.prepare();
    double maxRatio = 0, maxWindow = 0;
    for (int n = 0; n <= 100000; ++n) {
        const float semitone = -13.f + 26.f * n / 100000;
        const double phase = n / 100000.;
        maxRatio =
            std::max(maxRatio, std::abs(maths.ratio(semitone) / std::exp2(double(semitone) / 12) - 1));
        maxWindow = std::max(
            maxWindow, std::abs(double(maths.window(phase)) - (.5 - .5 * std::cos(2 * pi * phase))));
    }
    check(maxRatio < 2e-6, "pitch ratio lookup relative error below two parts per million");
    check(maxWindow < 1e-6, "grain window lookup error below one part per million");
    check(maths.ratio(0) == 1 && maths.window(0) == 0 && maths.window(.5) == 1,
          "neutral pitch and grain boundaries exact");

    transpositionHarmonicRegression();
    movingRegressions(argc > 1 ? argv[1] : "");
    for (double sr : {44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0}) {
        tea::PitchEngine engine;
        engine.prepare(sr, 64);
        tea::PitchParameters p;
        p.enabled = false;
        engine.setParameters(p);
        std::vector<float> impulse(engine.latencySamples() + 4096);
        impulse[0] = 1;
        run(engine, impulse);
        check(impulse[engine.latencySamples()] == 1, "bypass impulse has reported latency");
        check(std::count(impulse.begin(), impulse.end(), 1.0f) == 1, "bypass impulse identity");
        engine.reset();
        std::vector<float> silence(8192);
        run(engine, silence);
        check(std::all_of(silence.begin(), silence.end(), [](float v) { return v == 0; }),
              "reset clears delayed audio");
        check(engine.detectedMidi() < 0, "silence is unvoiced");
        check(engine.confidence() == 0, "silence confidence is zero");
        p.enabled = true;
        p.humanize = 0;
        p.retuneMs = 0;
        engine.setParameters(p);
        // Acquiring pitch must take a bounded amount of real time at every host rate.
        engine.reset();
        auto onsetTone = tone(sr, 220, 0.15);
        int acquisition = -1;
        for (std::size_t i = 0; i < onsetTone.size(); i += 64) {
            const int count = static_cast<int>(std::min<std::size_t>(64, onsetTone.size() - i));
            float *channel[] = {onsetTone.data() + i};
            engine.process(channel, 1, count);
            if (acquisition < 0 && engine.detectedMidi() >= 0)
                acquisition = static_cast<int>(i) + count;
        }
        check(acquisition >= 0 && acquisition / sr < 0.055,
              "voiced acquisition remains below 55ms at host rate");
        std::printf("sr=%.0f latency=%d (%.2fms) acquisition=%.2fms\n", sr, engine.latencySamples(),
                    1000 * engine.latencySamples() / sr, 1000 * acquisition / sr);
        for (double hz : {82.41, 220.0, 432.0, 783.99}) {
            engine.reset();
            auto x = tone(sr, hz);
            run(engine, x);
            check(std::abs(engine.detectedMidi() - midi(hz)) < 0.15,
                  "known-frequency detection within 15 cents");
        }
        engine.reset();
        auto x = tone(sr, 432);
        auto r = x;
        for (auto &v : r)
            v *= -0.5f;
        run(engine, x, &r);
        check(std::abs(engine.targetMidi() - 69) < 0.05, "chromatic target A4");
        check(engine.confidence() > 0.9f && engine.confidence() <= 1,
              "stable periodic voice reports bounded confidence");
        double corrected = frequency(x, sr, 440);
        std::printf("sr=%.0f corrected=%.2f Hz detected=%.3f\n", sr, corrected, engine.detectedMidi());
        check(std::abs(midi(corrected) - 69) < 0.08, "corrected output within eight cents of A4");
        double stereoError = 0;
        for (std::size_t i = 0; i < x.size(); ++i)
            stereoError = std::max(stereoError, std::abs(double(r[i] + 0.5f * x[i])));
        check(stereoError < 1e-6, "stereo channels share pitch shift phase");
        p.transposeSemitones = 3;
        engine.setParameters(p);
        engine.reset();
        x = tone(sr, 440);
        run(engine, x);
        check(std::abs(midi(frequency(x, sr, 523.251)) - 72) < 0.1,
              "transpose changes rendered pitch by three semitones");
        p.transposeSemitones = 0;
        p.scale = 1;
        p.key = 0;
        engine.setParameters(p);
        engine.reset();
        x = tone(sr, 277.183);
        run(engine, x);
        check(std::abs(engine.targetMidi() - 60) < 0.05 || std::abs(engine.targetMidi() - 62) < 0.05,
              "C major rejects C sharp");
        p.scale = 5;
        p.customMask = 1u << 9;
        engine.setParameters(p);
        engine.reset();
        x = tone(sr, 432);
        run(engine, x);
        check(std::abs(engine.targetMidi() - 69) < 0.05, "custom mask selects A");
        p.key = 7;
        p.customMask = 1;
        engine.setParameters(p);
        engine.reset();
        x = tone(sr, 440);
        run(engine, x);
        check(std::abs(engine.targetMidi() - 72) < 0.05,
              "custom C-only mask stays absolute when key is G");
        p.key = 0;
        p.midiTargetMidi = 72;
        p.scale = 0;
        engine.setParameters(p);
        engine.reset();
        x = tone(sr, 440);
        run(engine, x);
        check(std::abs(engine.targetMidi() - 72) < 0.05, "explicit MIDI target overrides scale");
        check(std::abs(midi(frequency(x, sr, 523.251)) - 72) < 0.1,
              "MIDI target changes rendered frequency");
        p.midiTargetMidi = -1;
        p.scale = 0;
        engine.setParameters(p);
        engine.reset();
        auto rawVowel = vowel(sr, 212);
        x = rawVowel;
        run(engine, x);
        check(std::abs(engine.detectedMidi() - midi(212)) < 0.15,
              "harmonic vowel fundamental detection");
        const double vowelPitch = frequency(x, sr, 207.652);
        std::printf("sr=%.0f vowel corrected=%.2f Hz detected=%.3f\n", sr, vowelPitch,
                    engine.detectedMidi());
        check(std::abs(midi(vowelPitch) - 56) < 0.12,
              "harmonic vowel rendered pitch corrected to G sharp 3");
        if (argc > 1 && sr == 48000) {
            writeWav(std::string(argv[1]) + "/synthetic-vowel-input.wav", rawVowel, 48000);
            writeWav(std::string(argv[1]) + "/synthetic-vowel-corrected.wav", x, 48000);
        }
        p.scale = 0;
        p.amount = 0;
        p.vibratoCents = 0;
        engine.setParameters(p);
        engine.reset();
        auto original = tone(sr, 432);
        x = original;
        run(engine, x);
        double identityError = 0;
        for (std::size_t i = engine.latencySamples(); i < x.size(); ++i)
            identityError =
                std::max(identityError, std::abs(double(x[i] - original[i - engine.latencySamples()])));
        check(identityError < 1e-6, "zero amount retains aligned identity");
        x.assign(8192, 0);
        x[0] = std::numeric_limits<float>::quiet_NaN();
        x[7] = std::numeric_limits<float>::infinity();
        run(engine, x);
        check(std::all_of(x.begin(), x.end(), [](float v) { return std::isfinite(v); }),
              "nonfinite input never escapes");
        p.retuneMs = std::numeric_limits<float>::quiet_NaN();
        p.amount = std::numeric_limits<float>::infinity();
        p.vibratoCents = std::numeric_limits<float>::quiet_NaN();
        engine.setParameters(p);
        x = tone(sr, 220);
        run(engine, x);
        check(std::all_of(x.begin(), x.end(), [](float v) { return std::isfinite(v); }),
              "invalid parameters are sanitized");
        p.retuneMs = 0;
        p.amount = 1;
        p.vibratoCents = 0;
        engine.reset();
        p.amount = 1;
        engine.setParameters(p);
        x = tone(sr, 196, 3);
        auto start = std::chrono::steady_clock::now();
        run(engine, x);
        auto ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::printf("sr=%.0f mono 3s processing %.2fms (%.2f%% realtime)\n", sr, ms, ms / 30);
        for (int block : {64, 128, 256, 512, 1024}) {
            engine.reset();
            x = tone(sr, 196, 1);
            r = x;
            start = std::chrono::steady_clock::now();
            for (std::size_t i = 0; i < x.size(); i += block) {
                float *channels[] = {x.data() + i, r.data() + i};
                engine.process(channels, 2,
                               static_cast<int>(std::min<std::size_t>(block, x.size() - i)));
            }
            ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                     .count();
            std::printf("sr=%.0f stereo block=%d realtime=%.2f%%\n", sr, block, ms / 10);
        }
    }
    // Editor-visible metering may analyse bypassed audio without enabling correction.
    for (bool meter : {false, true}) {
        tea::PitchEngine e;
        e.prepare(48000, 512);
        tea::PitchParameters p;
        p.enabled = false;
        p.analyseWhenBypassed = meter;
        e.setParameters(p);
        auto raw = tone(48000, 220, 0.25);
        auto x = raw;
        run(e, x);
        check(meter ? std::abs(e.detectedMidi() - 57) < 0.15 : e.detectedMidi() < 0,
              "bypass pitch analysis obeys explicit metering flag");
        bool identical = true;
        for (std::size_t i = e.latencySamples(); i < x.size(); ++i)
            identical &= x[i] == raw[i - e.latencySamples()];
        check(identical, "metering bypass stays exact delayed dry");
    }
    // The first audible sustained note must already lock after the short wet ramp.
    {
        tea::PitchEngine e;
        e.prepare(48000, 512);
        tea::PitchParameters p;
        p.retuneMs = 0;
        p.humanize = 0;
        e.setParameters(p);
        auto onset = tone(48000, 432, 0.3);
        run(e, onset);
        const double start = e.latencySamples() / 48000. + 0.015;
        const double error = movingError(onset, 48000, 440, start, start + 0.03);
        std::printf("audible onset rms=%.2fc after15ms wet ramp\n", error);
        check(error < 10, "audible onset locks within10c after15ms wet ramp");
        std::vector<float> consonant(4800);
        unsigned seed = 12345;
        for (auto &v : consonant) {
            seed = 1664525u * seed + 1013904223u;
            v = 0.2f * (static_cast<float>(seed >> 8) / 8388608.f - 1);
        }
        run(e, consonant);
        check(e.detectedMidi() < 0, "aperiodic100ms consonant releases pitch detection");
        auto voiced = tone(48000, 212, 0.3);
        run(e, voiced);
        check(std::abs(e.detectedMidi() - midi(212)) < 0.15, "voicing reacquires following consonant");
        check(std::all_of(voiced.begin(), voiced.end(),
                          [](float v) { return std::isfinite(v) && std::abs(v) < 1; }),
              "voicing transition has finite bounded output");
    }
    // Reacquisition work must depend on the current window, never elapsed silence.
    {
        tea::PitchEngine e;
        e.prepare(48000, 64);
        tea::PitchParameters p;
        p.retuneMs = 0;
        p.humanize = 0;
        e.setParameters(p);
        auto first = tone(48000, 220, 0.15);
        run(e, first);
        std::vector<float> quiet(48000 * 30);
        run(e, quiet);
        auto second = tone(48000, 432, 0.15);
        double largestMs = 0;
        for (std::size_t i = 0; i < second.size(); i += 64) {
            const int n = std::min(64, int(second.size() - i));
            float *c[] = {second.data() + i};
            const auto start = std::chrono::steady_clock::now();
            e.process(c, 1, n);
            largestMs = std::max(largestMs, std::chrono::duration<double, std::milli>(
                                                std::chrono::steady_clock::now() - start)
                                                .count());
        }
        std::printf("30s-silence reacquisition max block %.3fms\n", largestMs);
        check(largestMs < 10, "reacquisition has no elapsed-silence-sized audio-thread work");
        check(std::abs(e.detectedMidi() - midi(432)) < 0.15,
              "reacquisition following30s silence detects actual new pitch");
    }
    // Lower male register and rapid voiced transitions exercise actual detector settling.
    for (double sr : {8000., 48000., 192000., 384000.}) {
        tea::PitchEngine e;
        e.prepare(sr, 512);
        tea::PitchParameters p;
        p.retuneMs = 0;
        p.humanize = 0;
        e.setParameters(p);
        auto low = tone(sr, 55.5, 0.4);
        run(e, low);
        check(std::abs(e.detectedMidi() - midi(55.5)) < 0.15,
              "55.5Hz lower register tracks at supported rates");
        auto transition = tone(sr, 220, 0.15);
        int settled = -1;
        for (std::size_t i = 0; i < transition.size(); i += 32) {
            const int n = std::min(32, int(transition.size() - i));
            float *c[] = {transition.data() + i};
            e.process(c, 1, n);
            if (settled < 0 && std::abs(e.detectedMidi() - 57) < 0.15)
                settled = static_cast<int>(i) + n;
        }
        std::printf("transition sr=%.0f low-to220 settle=%.2fms\n", sr, settled * 1000 / sr);
        check(settled >= 0 && settled / sr < 0.055, "large voiced transition settles within55ms");
        std::vector<float> quiet(static_cast<std::size_t>(sr * 0.1));
        run(e, quiet);
        check(e.detectedMidi() < 0, "100ms silence releases voiced state");
    }
    tea::PitchEngine upperRate;
    tea::PitchParameters upperParameters;
    upperParameters.retuneMs = 0;
    upperParameters.humanize = 0;
    upperRate.prepare(384000, 64);
    upperRate.setParameters(upperParameters);
    auto upperTone = tone(384000, 432, 0.4);
    run(upperRate, upperTone);
    check(std::abs(upperRate.detectedMidi() - midi(432)) < 0.15,
          "384kHz upper supported rate detects correct pitch");
    check(std::abs(midi(frequency(upperTone, 384000, 440)) - 69) < 0.1,
          "384kHz upper supported rate renders correct pitch");
    upperRate.prepare(192000, 64);
    upperParameters.transposeSemitones = 12;
    upperRate.setParameters(upperParameters);
    upperTone = tone(192000, 65.5, 0.4);
    run(upperRate, upperTone);
    check(std::abs(midi(frequency(upperTone, 192000, 130.813)) - 48) < 0.15,
          "low-register octave shift remains correct at192kHz");
    // A rate beyond the supported range must produce aligned dry audio, never a mistuned interpretation.
    tea::PitchEngine unsupported;
    unsupported.prepare(768000, 64);
    auto unsupportedInput = tone(768000, 220, 0.1);
    auto unsupportedOutput = unsupportedInput;
    run(unsupported, unsupportedOutput);
    check(unsupported.detectedMidi() < 0, "unsupported rates do not claim pitch detection");
    bool unsupportedIdentity = true;
    for (std::size_t i = unsupported.latencySamples(); i < unsupportedOutput.size(); ++i)
        unsupportedIdentity &=
            unsupportedOutput[i] == unsupportedInput[i - unsupported.latencySamples()];
    check(unsupportedIdentity, "unsupported rates fall back to delayed identity");
    std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASS", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
