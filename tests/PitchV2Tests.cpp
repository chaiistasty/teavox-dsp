#include <cstddef>
#include "PitchEngine.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>

namespace {
constexpr double pi = 3.14159265358979323846, rate = 48000;
double note(double hz) {
    return 69 + 12 * std::log2(hz / 440);
}
double hz(double note) {
    return 440 * std::exp2((note - 69) / 12);
}
// Integrated glottal source with weak fundamental, changing formant envelope,
// vibrato, level modulation and deterministic breath noise. Synthetic, not a singer.
std::vector<float> phrase(double noise, bool moving) {
    std::vector<float> x(std::size_t(rate * 3));
    double phase = 0;
    unsigned seed = 42;
    for (std::size_t i = 0; i < x.size(); ++i) {
        double t = i / rate;
        const double base = moving ? 48. + (int(t / .3) % 4) * 5 : 57.;
        const double f = hz(base + .32 + .18 * std::sin(2 * pi * 5.5 * t));
        phase += 2 * pi * f / rate;
        double y = 0;
        for (int h = 1; h <= 30; ++h) {
            double freq = h * f;
            double envelope = .08 + 2 * std::exp(-std::pow((freq - 720) / 220, 2)) +
                              1.3 * std::exp(-std::pow((freq - 1350) / 280, 2));
            y += envelope / std::pow(h, 1.2) * std::sin(h * phase + .17 * h);
        }
        seed = 1664525u * seed + 1013904223u;
        const double breath = (double(seed >> 8) / 8388608. - 1) * noise;
        const double amplitude = .6 + .4 * std::sin(2 * pi * 2.1 * t);
        x[i] = float((.3 * y + breath) * amplitude * std::min(1., t / .012));
    }
    return x;
}
// Local normalized correlation, independent of the production detector and meters.
double measured(const std::vector<float> &x, int start, int n, double expected) {
    int lo = int(rate / expected * .94), hi = int(rate / expected * 1.06);
    std::vector<double> score(hi + 2);
    for (int lag = lo - 1; lag <= hi + 1; ++lag) {
        double a = 0, b = 0, ab = 0;
        for (int i = 0; i < n; ++i) {
            double p = x[start + i], q = x[start + i + lag];
            a += p * p;
            b += q * q;
            ab += p * q;
        }
        score[lag] = ab / std::sqrt(a * b + 1e-30);
    }
    int best = lo;
    for (int k = lo + 1; k <= hi; ++k)
        if (score[k] > score[best])
            best = k;
    double den = score[best - 1] - 2 * score[best] + score[best + 1];
    double offset = std::abs(den) > 1e-12 ? .5 * (score[best - 1] - score[best + 1]) / den : 0;
    return rate / (best + std::clamp(offset, -.5, .5));
}
void wav(const char *path, const std::vector<float> &x) {
    std::ofstream f(path, std::ios::binary);
    auto u16 = [&](unsigned x) {
        f.put(char(x));
        f.put(char(x >> 8));
    };
    auto u32 = [&](unsigned x) {
        u16(x);
        u16(x >> 16);
    };
    f.write("RIFF", 4);
    u32(36 + 2 * x.size());
    f.write("WAVEfmt ", 8);
    u32(16);
    u16(1);
    u16(1);
    u32(48000);
    u32(96000);
    u16(2);
    u16(16);
    f.write("data", 4);
    u32(2 * x.size());
    for (auto v : x)
        u16(unsigned(int(std::clamp(v, -1.f, 1.f) * 32767)));
}
double formantCentre(const std::vector<float> &x, double f0) {
    double total = 0, weighted = 0;
    for (int h = 1; h * f0 < 1150; ++h) {
        double f = h * f0;
        if (f < 450)
            continue;
        double a = 0, b = 0;
        int begin = 48000, n = 48000;
        for (int i = 0; i < n; ++i) {
            double w = .5 - .5 * std::cos(2 * pi * i / (n - 1));
            a += x[begin + i] * w * std::cos(2 * pi * f * i / rate);
            b += x[begin + i] * w * std::sin(2 * pi * f * i / rate);
        }
        double power = a * a + b * b;
        total += power;
        weighted += f * power;
    }
    return weighted / total;
}
} // namespace
int main(int argc, char **argv) {
    int failures = 0;
    {
        // Moving formants can make the first accepted period 2/3 of the true one.
        // Searching integer multiples alone then invents a half-frequency note.
        constexpr double sr = 44100, f0 = 188;
        std::vector<float> x(88200);
        double phase = 0;
        for (std::size_t i = 0; i < x.size(); ++i) {
            double t = i / sr;
            phase += 2 * pi * f0 * (1 + .025 * std::sin(2 * pi * 5 * t)) / sr;
            x[i] = float(.1 *
                         (.05 * std::sin(phase) +
                          (.35 + .1 * std::sin(2 * pi * 11 * t)) * std::sin(2 * phase) +
                          std::sin(3 * phase)) *
                         (.65 + .35 * std::sin(2 * pi * 4.3 * t)));
        }
        tea::PitchEngine e;
        e.prepare(sr, 64);
        tea::PitchParameters p;
        p.retuneMs = 0;
        p.humanize = 0;
        e.setParameters(p);
        int suboctaves = 0;
        for (std::size_t i = 0; i < x.size(); i += 64) {
            float *c[] = {x.data() + i};
            e.process(c, 1, std::min(64, int(x.size() - i)));
            double expected = f0 * (1 + .025 * std::sin(2 * pi * 5 * ((i + 64) / sr - .02)));
            if (i > 4410 && hz(e.detectedMidi()) / expected < .7)
                ++suboctaves;
        }
        std::printf("moving two-thirds-period false suboctaves=%d\n", suboctaves);
        if (suboctaves) {
            ++failures;
            std::puts("FAIL harmonic reconsideration chooses the earliest strong full period");
        }
    }
    {
        tea::PitchEngine e;
        e.prepare(16000, 64);
        tea::PitchParameters p;
        p.retuneMs = 0;
        p.humanize = 0;
        e.setParameters(p);
        std::vector<float> x(16000);
        for (std::size_t i = 0; i < x.size(); ++i)
            x[i] = float(.3 * std::sin(2 * pi * 55.5 * i / 16000));
        for (std::size_t i = 0; i < x.size(); i += 64) {
            float *c[] = {x.data() + i};
            e.process(c, 1, std::min(64, int(x.size() - i)));
        }
        std::printf("16k low-register detected=%.3f expected=%.3f\n", e.detectedMidi(), note(55.5));
        if (std::abs(e.detectedMidi() - note(55.5)) > .15) {
            ++failures;
            std::puts("FAIL supported16k stream retains the lower vocal register");
        }
    }
    {
        // A weak glottal fundamental below a strong formant must not be mistaken
        // for its third harmonic: that maps to different notes in nonchromatic scales.
        const double f0 = hz(57.8);
        std::vector<float> x(48000);
        for (std::size_t i = 0; i < x.size(); ++i)
            x[i] = float(.1 *
                         (.2 * std::sin(2 * pi * f0 * i / rate) + std::sin(2 * pi * 3 * f0 * i / rate)));
        tea::PitchEngine e;
        e.prepare(rate, 64);
        tea::PitchParameters p;
        p.retuneMs = 0;
        p.humanize = 0;
        p.scale = 1;
        p.key = 0;
        e.setParameters(p);
        for (std::size_t i = 0; i < x.size(); i += 64) {
            float *c[] = {x.data() + i};
            e.process(c, 1, std::min(64, int(x.size() - i)));
        }
        double rendered = measured(x, 24000, 2400, hz(57));
        std::printf("weak-fundamental Cmajor detected=%.3f target=%.3f rendered=%.2fHz\n",
                    e.detectedMidi(), e.targetMidi(), rendered);
        if (std::abs(e.detectedMidi() - 57.8) > .15 || std::abs(e.targetMidi() - 57) > .01 ||
            std::abs(note(rendered) - 57) > .1) {
            ++failures;
            std::puts("FAIL harmonic-rich vocals map the fundamental into the chosen scale");
        }
    }
    // Low-source epochs can be longer than the scheduler's future-read margin.
    // A truncated peak search must never turn the source epoch into the output clock.
    for (double sampleRate : {48000., 96000., 192000., 384000.}) {
        const double target = hz(36), source = target * std::exp2(-48. / 1200);
        std::vector<float> x(std::size_t(sampleRate * 2));
        for (std::size_t i = 0; i < x.size(); ++i)
            x[i] = float(.3 * std::sin(2 * pi * source * i / sampleRate));
        tea::PitchEngine e;
        e.prepare(sampleRate, 64);
        tea::PitchParameters p;
        p.retuneMs = 0;
        p.humanize = 0;
        e.setParameters(p);
        for (std::size_t i = 0; i < x.size(); i += 64) {
            float *c[] = {x.data() + i};
            e.process(c, 1, std::min(64, int(x.size() - i)));
        }
        // Independent four-period crossing estimate, averaged over the settled signal.
        std::vector<double> crossings;
        for (std::size_t i = std::size_t(sampleRate * .5); i + 1 < x.size(); ++i)
            if (x[i] <= 0 && x[i + 1] > 0)
                crossings.push_back(i - x[i] / (x[i + 1] - x[i]));
        double sum = 0;
        for (std::size_t i = 4; i < crossings.size(); ++i) {
            double f = 4 * sampleRate / (crossings[i] - crossings[i - 4]);
            double cents = 1200 * std::log2(f / target);
            sum += cents * cents;
        }
        double error = crossings.size() > 4 ? std::sqrt(sum / (crossings.size() - 4)) : 10000;
        std::printf("lowC2 sr=%.0f rendered RMS=%.2fc\n", sampleRate, error);
        if (error > 10) {
            ++failures;
            std::puts("FAIL low-source grain epochs retain hard correction across supported rates");
        }
    }
    {
        tea::PitchEngine e;
        e.prepare(rate, 64);
        tea::PitchParameters p;
        p.retuneMs = 0;
        p.humanize = 0;
        e.setParameters(p);
        std::vector<float> x(7200);
        for (std::size_t i = 0; i < x.size(); ++i)
            x[i] = float(.3 * std::sin(2 * pi * 220 * i / rate));
        int acquired = -1;
        for (std::size_t i = 0; i < x.size(); i += 64) {
            float *c[] = {x.data() + i};
            int n = std::min(64, int(x.size() - i));
            e.process(c, 1, n);
            if (acquired < 0 && e.detectedMidi() > 0)
                acquired = int(i) + n;
        }
        std::printf("220Hz first voiced acquisition=%.2fms\n", acquired * 1000 / rate);
        if (acquired < 0 || acquired / rate > .032) {
            ++failures;
            std::puts("FAIL usable midrange correction acquires within32ms");
        }
    }
    {
        const double f0 = 110, target = hz(47);
        std::vector<float> input(144000);
        for (std::size_t i = 0; i < input.size(); ++i) {
            double y = 0;
            for (int h = 1; h <= 50; ++h) {
                double f = h * f0;
                double a = .03 + std::exp(-.5 * std::pow((f - 740) / 120, 2));
                y += a / h * std::sin(2 * pi * f * i / rate);
            }
            input[i] = float(.5 * y);
        }
        tea::PitchEngine e;
        e.prepare(rate, 64);
        tea::PitchParameters p;
        p.retuneMs = 0;
        p.humanize = 0;
        p.midiTargetMidi = 47;
        e.setParameters(p);
        auto output = input;
        for (std::size_t i = 0; i < output.size(); i += 64) {
            float *c[] = {output.data() + i};
            e.process(c, 1, std::min(64, int(output.size() - i)));
        }
        const double before = formantCentre(input, f0), after = formantCentre(output, target);
        std::printf(
            "correction-only first-formant centroid input=%.2fHz corrected=%.2fHz shift=%.2fHz\n",
            before, after, after - before);
        if (std::abs(after - before) > 35) {
            ++failures;
            std::puts("FAIL ordinary two-semitone correction must retain vocal formant envelope");
        }
    }
    for (double noise : {0., .045})
        for (bool moving : {false, true}) {
            tea::PitchEngine e;
            e.prepare(rate, 64);
            tea::PitchParameters p;
            p.retuneMs = 0;
            p.humanize = 0;
            p.amount = 1;
            e.setParameters(p);
            auto input = phrase(noise, moving), output = input;
            int voiced = 0, blocks = 0;
            double detectorError = 0;
            for (std::size_t i = 0; i < output.size(); i += 64) {
                int n = std::min(64, int(output.size() - i));
                float *c[] = {output.data() + i};
                e.process(c, 1, n);
                double t = (i + n) / rate;
                if (t > .2 && std::fmod(t, .3) > .08) {
                    ++blocks;
                    double wanted = moving ? 48. + (int(t / .3) % 4) * 5 : 57.;
                    if (e.detectedMidi() >= 0) {
                        ++voiced;
                        detectorError += std::abs(e.detectedMidi() -
                                                  (wanted + .32 + .18 * std::sin(2 * pi * 5.5 * t))) *
                                         100;
                    }
                }
            }
            std::vector<double> errors;
            for (double t = .2; t < 2.85; t += .025) {
                double source = t - e.latencySamples() / rate;
                if (source < .1 || std::fmod(source, .3) < .09 || std::fmod(source, .3) > .21)
                    continue;
                double wanted = moving ? 48. + (int(source / .3) % 4) * 5 : 57.;
                double f = measured(output, int(t * rate), 960, hz(wanted));
                errors.push_back(std::abs(note(f) - wanted) * 100);
            }
            std::sort(errors.begin(), errors.end());
            double median = errors[errors.size() / 2], p90 = errors[std::size_t(errors.size() * .9)];
            std::printf("phrase noise=%.3f moving=%d voiced=%.1f%% detectorMAE=%.2fc output "
                        "median=%.2fc p90=%.2fc\n",
                        noise, moving, 100. * voiced / blocks, detectorError / std::max(1, voiced),
                        median, p90);
            if (voiced < double(blocks) * .90 || median > 8 || p90 > 20) {
                ++failures;
                std::puts(
                    "FAIL hard-lock stays audible and accurate on changing-harmonic breathy source");
            }
            if (argc > 1 && noise > 0 && moving) {
                wav((std::string(argv[1]) + "/v2-synthetic-phrase-input.wav").c_str(), input);
                wav((std::string(argv[1]) + "/v2-synthetic-phrase-output.wav").c_str(), output);
            }
        }
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
