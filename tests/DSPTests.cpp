#include <cstddef>
#include "LiteDSP.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <limits>
#include <memory>
#include <vector>

static std::atomic<int> allocations{0};
void *operator new(std::size_t size) {
    ++allocations;
    if (auto *p = std::malloc(size))
        return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept {
    std::free(p);
}
void *operator new[](std::size_t size) {
    return ::operator new(size);
}
void operator delete[](void *p) noexcept {
    std::free(p);
}
static void require(bool ok, const char *message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
constexpr double pi = 3.14159265358979323846;

static std::vector<float> render(double sr, teal::Settings settings, int seconds, int signal) {
    auto dsp = std::make_unique<teal::Chain>();
    dsp->prepare(sr);
    dsp->set(settings);
    std::vector<float> output(static_cast<std::size_t>(sr * seconds));
    std::array<float, 256> left{}, right{};
    float *channels[]{left.data(), right.data()};
    const int initial = allocations.load();
    for (std::size_t offset = 0; offset < output.size(); offset += left.size()) {
        const int n = static_cast<int>(std::min(left.size(), output.size() - offset));
        for (int i = 0; i < n; ++i) {
            const auto position = offset + static_cast<std::size_t>(i);
            left[i] = signal == 0   ? 0
                      : signal == 1 ? (position == 0 ? .4f : 0.f)
                      : signal == 3 ? (position % 2 ? 1.e30f : -1.e30f)
                      : signal == 4 ? (position % 2 ? std::numeric_limits<float>::quiet_NaN()
                                                    : std::numeric_limits<float>::infinity())
                                    : .3f * static_cast<float>(std::sin(2 * pi * 445 * position / sr));
            right[i] = left[i];
        }
        dsp->process(channels, 2, n);
        for (int i = 0; i < n; ++i) {
            require(std::isfinite(left[i]) && std::abs(left[i]) <= 8, "finite bounded output");
            output[offset + i] = left[i];
        }
    }
    require(allocations.load() == initial, "process allocates no heap memory");
    return output;
}
static double energy(const std::vector<float> &x, std::size_t from = 0) {
    double sum = 0;
    for (std::size_t i = from; i < x.size(); ++i)
        sum += double(x[i]) * x[i];
    return sum;
}
static double frequency(const std::vector<float> &x, double sr) {
    double best = 0, hz = 0;
    for (double f = 435; f <= 450; f += .1) {
        double real = 0, imag = 0;
        for (std::size_t i = x.size() / 2; i < x.size(); ++i) {
            const auto phase = 2 * pi * f * i / sr;
            real += x[i] * std::cos(phase);
            imag += x[i] * std::sin(phase);
        }
        const auto power = real * real + imag * imag;
        if (power > best) {
            best = power;
            hz = f;
        }
    }
    return hz;
}
int main() {
    for (double sr : {44100., 48000., 96000.}) {
        teal::Settings all;
        all.tune = true;
        all.compressor = true;
        all.delay = true;
        all.reverb = true;
        all.delayMix = 1;
        all.feedback = .72f;
        all.reverbMix = 1;
        all.room = 1;
        require(energy(render(sr, all, 2, 0)) == 0, "silence stays silent");
        render(sr, all, 8, 3);
        require(energy(render(sr, all, 1, 4)) == 0, "NaN and infinity input sanitised to silence");
        auto malformed = all;
        malformed.amount = malformed.speedMs = malformed.outputDb = malformed.feedback = malformed.room =
            std::numeric_limits<float>::quiet_NaN();
        render(sr, malformed, 1, 2);
        teal::Settings bypass;
        bypass.bypass = true;
        auto dry = render(sr, bypass, 1, 1);
        const int latency = teal::Chain::latencyFor(sr);
        require(dry[static_cast<std::size_t>(latency)] == .4f && energy(dry) > .15999 &&
                    energy(dry) < .16001,
                "bypass is exact latency-aligned dry");
        teal::Settings neutral;
        neutral.tune = neutral.compressor = neutral.delay = neutral.reverb = false;
        auto clean = render(sr, neutral, 1, 1);
        require(clean == dry, "disabled effects equal bypass");
        teal::Settings echo = neutral;
        echo.delay = true;
        echo.delayMs = 100;
        echo.delayMix = .5f;
        echo.feedback = .5f;
        auto delayed = render(sr, echo, 1, 1);
        require(energy(delayed, latency + 100) > .001, "delay produces repeats");
        teal::Settings room = neutral;
        room.reverb = true;
        room.reverbMix = .5f;
        require(energy(render(sr, room, 2, 1), latency + 100) > .0001, "reverb produces tail");
        teal::Settings comp = neutral;
        comp.compressor = true;
        comp.compression = 1;
        auto input = render(sr, neutral, 1, 2), compressed = render(sr, comp, 1, 2);
        require(energy(compressed, static_cast<std::size_t>(sr / 2)) <
                    energy(input, static_cast<std::size_t>(sr / 2)) * .7,
                "compressor reduces strong vocal level");
        teal::Settings tune = neutral;
        tune.tune = true;
        tune.amount = 1;
        tune.speedMs = 5;
        auto corrected = render(sr, tune, 2, 2);
        const double hz = frequency(corrected, sr);
        if (std::abs(hz - 440) >= 1)
            std::fprintf(stderr, "Measured pitch %.2f at %.0fHz\n", hz, sr);
        require(std::abs(hz - 440) < 1, "pitch correction moves 445Hz toward A440");
        std::printf("PASS %.0fHz: silence, extremes, bypass, allocation guard, delay, reverb, "
                    "compression, pitch %.2fHz\n",
                    sr, hz);
    }
    teal::Settings all;
    all.tune = all.compressor = all.delay = all.reverb = true;
    {
        auto dsp = std::make_unique<teal::Chain>();
        dsp->prepare(48000);
        teal::Settings effects;
        effects.tune = false;
        effects.compressor = false;
        effects.delay = true;
        effects.reverb = true;
        effects.delayMs = 120;
        effects.feedback = .72f;
        effects.delayMix = .5f;
        effects.room = 1;
        effects.reverbMix = .5f;
        dsp->set(effects);
        std::array<float, 256> left{}, right{};
        float *channels[]{left.data(), right.data()};
        for (int block = 0; block < 100; ++block) {
            left.fill(.2f);
            right.fill(.2f);
            dsp->process(channels, 2, 256);
        }
        effects.bypass = true;
        dsp->set(effects);
        for (int block = 0; block < 1000; ++block) {
            left.fill(0);
            right.fill(0);
            dsp->process(channels, 2, 256);
        }
        effects.bypass = false;
        dsp->set(effects);
        for (int block = 0; block < 400; ++block) {
            left.fill(0);
            right.fill(0);
            dsp->process(channels, 2, 256);
            for (int i = 0; i < 256; ++i)
                require(left[i] == 0 && right[i] == 0,
                        "unbypass after silence never replays old vocal tails");
        }
    }
    {
        auto dsp = std::make_unique<teal::Chain>();
        dsp->prepare(48000);
        dsp->set(all);
        std::array<float, 256> mono{};
        float *pointer[]{mono.data()};
        for (int block = 0; block < 500; ++block) {
            for (int i = 0; i < 256; ++i)
                mono[i] = .2f * static_cast<float>(std::sin(2 * pi * 221 * (block * 256 + i) / 48000));
            if (block % 20 == 0) {
                all.bypass = !all.bypass;
                all.delay = !all.delay;
                all.amount = 1 - all.amount;
                all.delayMs = all.delayMs == 60 ? 750 : 60;
                dsp->set(all);
            }
            dsp->process(pointer, 1, 256);
            for (float sample : mono)
                require(std::isfinite(sample) && std::abs(sample) <= 8,
                        "mono automation and enable changes bounded");
        }
        dsp->reset();
        teal::Settings dry;
        dry.bypass = true;
        dsp->set(dry);
        mono.fill(0);
        dsp->process(pointer, 1, 256);
        for (float sample : mono)
            require(sample == 0, "reset clears previous tails");
    }
    all.bypass = false;
    all.tune = all.compressor = all.delay = all.reverb = true;
    const auto started = std::chrono::steady_clock::now();
    render(48000, all, 20, 2);
    const auto ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    std::printf("CPU wall-time stereo48k all-effects: %.2fms /20s = %.3f%% realtime (includes test "
                "input/checks)\n",
                ms, ms / 200);
}
