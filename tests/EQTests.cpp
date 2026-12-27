#include <cstddef>
#include "TeaEQ.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <new>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <vector>
static std::atomic<std::size_t> allocations{0};
static bool watchAllocations = false;
void *operator new(std::size_t n) {
    if (watchAllocations)
        ++allocations;
    if (void *p = std::malloc(n ? n : 1))
        return p;
    throw std::bad_alloc();
}
void *operator new[](std::size_t n) {
    return ::operator new(n);
}
void operator delete(void *p) noexcept {
    std::free(p);
}
void operator delete[](void *p) noexcept {
    std::free(p);
}
void operator delete(void *p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void *p, std::size_t) noexcept {
    std::free(p);
}
namespace {
constexpr double pi = 3.14159265358979323846;
int failures = 0;
void check(bool value, const char *message) {
    if (!value) {
        ++failures;
        std::printf("FAIL: %s\n", message);
    }
}
std::vector<float> tone(double sr, double hz, double seconds = 2) {
    std::vector<float> x(static_cast<std::size_t>(sr * seconds));
    for (std::size_t i = 0; i < x.size(); ++i)
        x[i] = float(0.05 * std::sin(2 * pi * hz * i / sr));
    return x;
}
void run(tea::TeaEQ &e, std::vector<float> &l, std::vector<float> *r = nullptr, bool variable = true) {
    const int sizes[] = {1, 63, 512, 17, 1024, 127};
    std::size_t i = 0, b = 0;
    while (i < l.size()) {
        int n = std::min(int(l.size() - i), variable ? sizes[b++ % 6] : 512);
        float *c[] = {l.data() + i, r ? r->data() + i : nullptr};
        e.process(c, r ? 2 : 1, n);
        i += n;
    }
}
double rms(const std::vector<float> &x) {
    double sum = 0;
    for (std::size_t i = x.size() / 2; i < x.size(); ++i)
        sum += double(x[i]) * x[i];
    return std::sqrt(sum / (x.size() - x.size() / 2));
}
tea::EqParameters setting(int type, float frequency, float gain = 0, float q = 0.7071f) {
    tea::EqParameters p;
    p.enabled = true;
    for (auto &b : p.band)
        b.type = 6;
    p.band[0] = {frequency, gain, q, type};
    return p;
}
double gain(const tea::EqParameters &p, double hz, double sr = 48000) {
    tea::TeaEQ e;
    e.prepare(sr, 1024);
    e.setParameters(p);
    auto x = tone(sr, hz), raw = x;
    run(e, x);
    return rms(x) / rms(raw);
}
} // namespace
int main() {
    for (double sr : {8000., 44100., 48000., 96000., 192000., 384000.}) {
        tea::TeaEQ e;
        e.prepare(sr, 64);
        tea::EqParameters p;
        p.enabled = true;
        e.setParameters(p);
        auto raw = tone(sr, 317, .3), l = raw, r = raw;
        for (auto &v : r)
            v *= -.5f;
        run(e, l, &r);
        check(l == raw, "seven neutral bell bands preserve exact sample identity");
        bool linked = true;
        for (std::size_t i = 0; i < l.size(); ++i)
            linked &= r[i] == -.5f * l[i];
        check(linked, "neutral stereo keeps channel relationship");
        check(tea::TeaEQ::magnitudeAt(p, sr, 317) == 1, "neutral magnitude is exactly unity");
    }
    for (float db : {-12.f, 12.f}) {
        const auto p = setting(0, 1000, db, 2);
        const double actual = gain(p, 1000), expected = std::pow(10., db / 20);
        std::printf("bell %.0fdB measured %.5f expected %.5f\n", db, actual, expected);
        check(std::abs(20 * std::log10(actual / expected)) < .08,
              "bell centre boost/cut matches declared dB");
        check(std::abs(20 * std::log10(tea::TeaEQ::magnitudeAt(p, 48000, 1000) / expected)) < .001,
              "bell graph magnitude matches analytic centre gain");
    }
    check(gain(setting(1, 1000, 12), 80) > 3.9, "low shelf boosts bass by about12dB");
    check(gain(setting(1, 1000, 12), 12000) < 1.02, "low shelf leaves treble near unity");
    check(gain(setting(2, 3000, -12), 15000) < .26, "high shelf cuts treble by about12dB");
    check(gain(setting(2, 3000, -12), 80) > .99, "high shelf leaves bass near unity");
    check(gain(setting(3, 1000), 80) < .007, "high-pass attenuates deep bass with12dB/oct slope");
    check(gain(setting(3, 1000), 8000) > .99, "high-pass passes upper band");
    check(gain(setting(4, 1000), 12000) < .006, "low-pass attenuates upper band with12dB/oct slope");
    check(gain(setting(4, 1000), 80) > .99, "low-pass passes bass");
    check(gain(setting(5, 1000, 0, 4), 1000) < .0001, "notch rejects the actual centre sine");
    check(gain(setting(6, 1000, 24), 1000) == 1, "off band ignores stored gain");
    // Graph predictions must match independently rendered sine amplitudes for every type.
    for (int type = 0; type < 7; ++type)
        for (double hz : {173., 913., 4973.}) {
            const auto p = setting(type, 1200, 7, 1.3f);
            const double observed = gain(p, hz), predicted = tea::TeaEQ::magnitudeAt(p, 48000, hz);
            check(std::abs(20 * std::log10(observed / std::max(1e-12, predicted))) < .08,
                  "graph response matches measured signal across every filter type");
        }
    // The integrator implementation must retain the existing graph response at
    // low and high host rates, including shelf gain and the Nyquist region.
    double responseError = 0;
    for (double sr : {8000., 44100., 192000., 384000.})
        for (int type = 0; type < 6; ++type)
            for (double hz : {317., sr * .32}) {
                const auto p = setting(type, 1200, 7, 1.3f);
                tea::TeaEQ e;
                e.prepare(sr, 64);
                e.setParameters(p);
                auto warm = tone(sr, hz, .6);
                run(e, warm);
                auto x = tone(sr, hz, .3), raw = x;
                run(e, x);
                const double actual = rms(x) / rms(raw), expected = tea::TeaEQ::magnitudeAt(p, sr, hz);
                responseError = std::max(responseError, std::abs(20 * std::log10(actual / expected)));
            }
    std::printf("maximum cross-rate rendered/graph response error %.6f dB\n", responseError);
    check(responseError < .1, "every active filter retains its graph response from8kHz through384kHz");
    // Cascading seven bell gains adds dB at their common centre.
    tea::EqParameters cascade;
    cascade.enabled = true;
    for (auto &b : cascade.band)
        b = {1000, 2, 1, 0};
    check(std::abs(20 * std::log10(gain(cascade, 1000)) - 14) < .1,
          "seven filters cascade their actual response");
    {
        auto p = setting(0, 700, 12, 2);
        tea::TeaEQ a, b;
        a.prepare(48000, 1024);
        b.prepare(48000, 1024);
        a.setParameters(p);
        b.setParameters(p);
        auto l = tone(48000, 711, .7), r = l, raw = l;
        for (auto &v : r)
            v *= -.5f;
        run(a, l, &r, true);
        run(b, raw, nullptr, false);
        double error = 0, stereo = 0;
        for (std::size_t i = 0; i < l.size(); ++i) {
            error = std::max(error, std::abs(double(l[i] - raw[i])));
            stereo = std::max(stereo, std::abs(double(r[i] + .5 * l[i])));
        }
        check(error == 0, "filter state and smoothing are invariant to host block partition");
        check(stereo < 1e-6, "stereo filters remain linked through automation");
        a.reset();
        auto x = tone(48000, 711, .7);
        run(a, x);
        check(x == l, "reset reproduces deterministic filter and smoothing state");
        p.enabled = false;
        a.setParameters(p);
        auto dry = tone(48000, 711, .3);
        auto output = dry;
        run(a, output);
        bool exact = true;
        for (std::size_t i = 12000; i < output.size(); ++i)
            exact &= output[i] == dry[i];
        check(exact, "disabled EQ settles to exact zero-latency dry identity");
    }
    // Changing a high-pass cutoff cannot create audio from settled DC.
    // A transposed-direct-form state stores old coefficient products and breaks this.
    {
        tea::TeaEQ e;
        e.prepare(48000, 64);
        auto p = setting(3, 20);
        e.setParameters(p);
        float buffer[64];
        float *channels[] = {buffer};
        for (int block = 0; block < 3000; ++block) {
            std::fill(buffer, buffer + 64, .1f);
            e.process(channels, 1, 64);
        }
        p.band[0].frequencyHz = 18000;
        e.setParameters(p);
        double peak = 0;
        for (int block = 0; block < 300; ++block) {
            std::fill(buffer, buffer + 64, .1f);
            e.process(channels, 1, 64);
            for (float x : buffer)
                peak = std::max(peak, std::abs(double(x)));
        }
        std::printf("highpass settled-DC cutoff sweep peak %.9f\n", peak);
        check(peak < 1e-5,
              "cutoff automation preserves settled DC rejection without injecting a transient");
    }
    {
        tea::TeaEQ e;
        e.prepare(48000, 64);
        auto p = setting(4, 20, 0, 18);
        e.setParameters(p);
        float buffer[64];
        float *channels[] = {buffer};
        int phase = 0;
        auto block = [&] {
            for (float &x : buffer)
                x = float(.1 * std::sin(2 * pi * 15000 * phase++ / 48000));
            e.process(channels, 1, 64);
        };
        for (int i = 0; i < 300; ++i)
            block();
        p.band[0].frequencyHz = 20000;
        e.setParameters(p);
        double peak = 0;
        for (int i = 0; i < 100; ++i) {
            block();
            for (float x : buffer)
                peak = std::max(peak, std::abs(double(x)));
        }
        std::printf("Q18 lowpass cutoff sweep peak %.9f\n", peak);
        check(peak < 2, "high-Q cutoff sweep stays within a reasonable resonant gain bound");
    }
    {
        tea::TeaEQ e;
        e.prepare(48000, 64);
        auto p = setting(3, 20000);
        e.setParameters(p);
        float buffer[64];
        float *channels[] = {buffer};
        int phase = 0;
        auto block = [&] {
            for (float &x : buffer)
                x = float(.1 * std::sin(2 * pi * 1000 * phase++ / 48000));
            e.process(channels, 1, 64);
        };
        for (int i = 0; i < 300; ++i)
            block();
        p.band[0].frequencyHz = 20;
        e.setParameters(p);
        double peak = 0;
        for (int i = 0; i < 100; ++i) {
            block();
            for (float x : buffer)
                peak = std::max(peak, std::abs(double(x)));
        }
        std::printf("nonresonant highpass cutoff sweep peak %.9f\n", peak);
        check(peak < .12, "nonresonant cutoff automation avoids a large spurious resonant burst");
    }
    // Fast parameter jumps must not produce coefficient-change clicks or instability.
    {
        tea::TeaEQ e;
        e.prepare(48000, 64);
        auto p = setting(0, 1000, 0, .7071f);
        e.setParameters(p);
        auto warm = tone(48000, 1000, .2);
        run(e, warm);
        p.band[0].gainDb = 24;
        e.setParameters(p);
        auto step = tone(48000, 1000, .1);
        run(e, step);
        double largest = 0;
        for (std::size_t i = 1; i < 256; ++i)
            largest = std::max(largest, std::abs(double(step[i] - step[i - 1])));
        std::printf("automation initial max sample delta %.6f\n", largest);
        check(largest < .025, "gain automation ramps without an immediate full-gain discontinuity");
    }
    for (double sr : {8000., 48000., 192000., 384000.}) {
        tea::TeaEQ e;
        e.prepare(sr, 64);
        tea::EqParameters p;
        p.enabled = true;
        for (int iteration = 0; iteration < 1200; ++iteration) {
            for (std::size_t band = 0; band < 7; ++band)
                p.band[band] = {iteration % 2 ? 20.f : 20000.f, iteration % 3 ? 24.f : -24.f,
                                iteration % 2 ? .1f : 18.f, int((iteration + band) % 7)};
            if (iteration == 500) {
                p.band[0].frequencyHz = std::numeric_limits<float>::quiet_NaN();
                p.band[1].q = std::numeric_limits<float>::infinity();
            }
            e.setParameters(p);
            auto x = tone(sr, 317, 64 / sr);
            float *c[] = {x.data()};
            e.process(c, 1, int(x.size()));
            check(std::all_of(x.begin(), x.end(), [](float v) { return std::isfinite(v); }),
                  "extreme automated filters stay finite at every supported rate");
            const float mag = tea::TeaEQ::magnitudeAt(p, sr, 317);
            check(std::isfinite(mag) && mag >= 0, "extreme graph response stays finite");
        }
        auto nonfinite = tone(sr, 317, .02);
        nonfinite[0] = std::numeric_limits<float>::quiet_NaN();
        nonfinite[1] = std::numeric_limits<float>::infinity();
        run(e, nonfinite);
        check(std::all_of(nonfinite.begin(), nonfinite.end(), [](float v) { return std::isfinite(v); }),
              "nonfinite input cannot poison filter state");
    }
    {
        tea::TeaEQ e;
        e.prepare(48000, 256);
        auto p = setting(0, 1000, 6, 2);
        e.setParameters(p);
        float buffers[2][256]{};
        float *channels[] = {buffers[0], buffers[1]};
        allocations = 0;
        watchAllocations = true;
        e.setParameters(p);
        e.reset();
        for (int block = 0; block < 100; ++block)
            e.process(channels, 2, 256);
        watchAllocations = false;
        check(allocations == 0, "parameter updates reset and stereo processing allocate nothing");
        const auto started = std::chrono::steady_clock::now();
        for (int block = 0; block < 5625; ++block) {
            for (int i = 0; i < 256; ++i)
                buffers[0][i] = buffers[1][i] = .01f;
            e.process(channels, 2, 256);
        }
        const double elapsed =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        std::printf(
            "EQ CPU:30 seconds stereo48kHz in%.6f seconds (%.3f%% realtime core), allocations=%zu\n",
            elapsed, elapsed / 30 * 100, allocations.load());
        check(elapsed < 6, "EQ stays below20percent of a realtime core");
    }
    std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASS", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
