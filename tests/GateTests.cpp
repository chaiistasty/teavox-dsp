#include <cstddef>
#include "GateEngine.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <string>
#include <vector>

static std::atomic<std::size_t> allocations{0};
static bool watchAllocations = false;
void *operator new(std::size_t n) {
    if (watchAllocations)
        ++allocations;
    if (auto *p = std::malloc(n ? n : 1))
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
constexpr int rate = 48000;
int failures = 0, checks = 0;
void check(bool pass, const char *name) {
    ++checks;
    if (!pass) {
        ++failures;
        std::cerr << "FAIL " << name << '\n';
    }
}
float db(float v) {
    return 20.0f * std::log10(std::max(1.0e-9f, std::abs(v)));
}
float amp(float d) {
    return std::pow(10.0f, d * 0.05f);
}
tea::GateParameters clean() {
    tea::GateParameters p;
    p.highpassHz = 0;
    p.lowpassHz = 24000;
    p.lookaheadMs = 0;
    p.holdMs = 0;
    p.attackMs = 0.01f;
    p.releaseMs = 5;
    p.kneeDb = 0;
    p.thresholdDb = -30;
    return p;
}
void feed(tea::GateEngine &g, std::vector<float> &l, std::vector<float> *r = nullptr,
          const std::vector<float> *key = nullptr, int block = 256) {
    for (int n = 0; n < static_cast<int>(l.size()); n += block) {
        float *data[] = {l.data() + n, r ? r->data() + n : nullptr};
        const float *keys[] = {key ? key->data() + n : nullptr};
        g.process(data, r ? 2 : 1, std::min(block, static_cast<int>(l.size()) - n), key ? keys : nullptr,
                  key ? 1 : 0);
    }
}
std::vector<float> signal(float a, int n = rate, float hz = 0) {
    std::vector<float> v(n, a);
    if (hz > 0)
        for (int i = 0; i < n; ++i)
            v[i] *= std::sin(6.28318530718f * hz * i / rate);
    return v;
}
float tailRms(const std::vector<float> &v) {
    double s = 0;
    const auto start = v.size() * 3 / 4;
    for (auto n = start; n < v.size(); ++n)
        s += v[n] * v[n];
    return static_cast<float>(std::sqrt(s / (v.size() - start)));
}
float gainFor(tea::GateParameters p, float input, float hz = 0,
              const std::vector<float> *key = nullptr) {
    tea::GateEngine g;
    g.prepare(rate, 4096);
    g.setParameters(p);
    g.reset();
    auto x = signal(input, rate, hz);
    feed(g, x, nullptr, key);
    return tailRms(x) / (hz > 0 ? input * 0.70710678f : input);
}
void attenuationAndLatency() {
    auto p = clean();
    check(db(gainFor(p, 0.001f)) < -75, "quiet signal reaches configured attenuation");
    check(std::abs(db(gainFor(p, 0.2f))) < 0.02f, "above-threshold audio remains unity");
    p.rangeDb = 18;
    check(std::abs(db(gainFor(p, 0.001f)) + 18) < 0.1f, "range limits attenuation to 18 dB");
    p.ratio = 1;
    check(std::abs(db(gainFor(p, 0.001f))) < 0.02f, "ratio one leaves audio unchanged");
    p = clean();
    p.enabled = false;
    p.outputDb = 12;
    p.listen = true;
    tea::GateEngine g;
    g.prepare(rate, 1);
    g.setParameters(p);
    g.reset();
    auto x = signal(0, 2000);
    x[0] = 0.5f;
    feed(g, x, nullptr, nullptr, 1);
    check(g.latencySamples() == 960 && x[960] == 0.5f && std::count(x.begin(), x.end(), 0.0f) == 1999,
          "bypass preserves exact fixed latency and unity");
    p = clean();
    p.mix = 0;
    g.setParameters(p);
    g.reset();
    x = signal(0.001f);
    feed(g, x);
    check(std::abs(tailRms(x) - 0.001f) < 1e-8f, "dry mix retains aligned audio");
    p.mix = 1;
    p.outputDb = 6;
    check(std::abs(db(gainFor(p, 0.2f)) - 6) < 0.02f, "output gain is applied");
}
void stateTiming() {
    auto p = clean();
    p.thresholdDb = -20;
    p.hysteresisDb = 6;
    tea::GateEngine g;
    g.prepare(rate, 256);
    g.setParameters(p);
    g.reset();
    auto x = signal(0.2f);
    feed(g, x);
    x = signal(0.07f);
    feed(g, x);
    check(g.isOpen() && std::abs(db(tailRms(x) / 0.07f)) < 0.1f,
          "hysteresis keeps gate open between thresholds");
    x = signal(0.02f);
    feed(g, x);
    check(!g.isOpen() && g.reductionDb() > 70, "gate closes below hysteresis boundary");
    p.holdMs = 100;
    g.setParameters(p);
    g.reset();
    x = signal(0.2f);
    feed(g, x);
    x = signal(0, rate / 20);
    feed(g, x);
    check(g.isOpen(), "hold preserves open state for 50 ms dropout");
    x = signal(0, rate / 5);
    feed(g, x);
    check(!g.isOpen(), "hold expires after configured time");
    p = clean();
    p.attackMs = 50;
    p.holdMs = 0;
    g.setParameters(p);
    g.reset();
    x = signal(0.2f, 960 + 240);
    feed(g, x);
    check(x.back() < 0.02f, "slow attack does not open instantaneously");
    x = signal(0.2f);
    feed(g, x);
    check(std::abs(tailRms(x) - 0.2f) < 0.001f, "attack converges to open gain");
    p.releaseMs = 200;
    g.setParameters(p);
    x = signal(0.001f, 960 + 240);
    feed(g, x);
    check(x.back() > 0.0005f, "slow release preserves gain early in closure");
}
void expansionAndDetection() {
    auto p = clean();
    p.thresholdDb = -20;
    p.hysteresisDb = 0;
    p.ratio = 2;
    p.rangeDb = 80;
    check(std::abs(db(gainFor(p, amp(-26))) + 6) < 0.1f,
          "ratio two applies six dB expansion six dB below threshold");
    p.kneeDb = 12;
    const float kneeGain = db(gainFor(p, amp(-23)));
    check(kneeGain < -3.1f && kneeGain > -4.0f, "soft knee rounds threshold transition");
    p = clean();
    p.thresholdDb = -25;
    const float unfiltered = db(gainFor(p, 0.1f, 40));
    p.highpassHz = 400;
    const float highpass = db(gainFor(p, 0.1f, 40));
    check(unfiltered > -1 && highpass < -35, "highpass rejects low detector rumble");
    p = clean();
    p.thresholdDb = -25;
    const float full = db(gainFor(p, 0.1f, 8000));
    p.lowpassHz = 300;
    check(full > -1 && db(gainFor(p, 0.1f, 8000)) < -35, "lowpass rejects high detector noise");
    p = clean();
    p.thresholdDb = -21;
    p.hysteresisDb = 0;
    p.holdMs = 20;
    const float peak = db(gainFor(p, 0.1f, 1000));
    p.detector = 1;
    check(peak > -1 && db(gainFor(p, 0.1f, 1000)) < -8,
          "RMS and peak detectors distinguish crest factor");
    p = clean();
    p.thresholdDb = -15;
    p.sidechainGainDb = 12;
    check(db(gainFor(p, 0.1f)) > -0.1f, "sidechain gain changes gate decision");
}
void sidechainStereoLookahead() {
    auto p = clean();
    auto key = signal(0.2f);
    check(db(gainFor(p, 0.001f, 0, &key)) > -0.1f, "external key opens quiet main input");
    key = signal(0);
    check(db(gainFor(p, 0.2f, 0, &key)) < -75, "silent supplied external key closes loud main input");
    tea::GateEngine g;
    g.prepare(rate, 256);
    g.setParameters(p);
    g.reset();
    auto l = signal(0.2f), r = signal(0.001f);
    feed(g, l, &r);
    check(db(tailRms(r) / 0.001f) > -0.1f, "stereo link opens both channels from loud left");
    p.stereoLink = 0;
    g.setParameters(p);
    g.reset();
    l = signal(0.2f);
    r = signal(0.001f);
    feed(g, l, &r);
    check(db(tailRms(r) / 0.001f) < -75 && db(tailRms(l) / 0.2f) > -0.1f,
          "unlinked channels gate independently");
    auto transient = [&](float ahead) {
        p = clean();
        p.lookaheadMs = ahead;
        p.attackMs = 5;
        p.holdMs = 50;
        g.setParameters(p);
        g.reset();
        auto x = signal(0, 3000);
        x[1000] = 1;
        feed(g, x);
        return x[1960];
    };
    const float late = transient(0), early = transient(20);
    check(late < 0.01f && early > 0.95f,
          "20 ms lookahead opens before delayed transient without changing audio latency");
    p = clean();
    p.listen = true;
    g.setParameters(p);
    g.reset();
    auto x = signal(0.001f);
    key = signal(0.2f);
    feed(g, x, nullptr, &key);
    check(std::abs(tailRms(x) - 0.2f) < 0.001f, "listen auditions filtered key instead of main input");
}
void adaptiveAndRobustness() {
    auto p = clean();
    p.learn = true;
    p.adaptive = true;
    p.noiseMarginDb = 12;
    tea::GateEngine g;
    g.prepare(rate, 4096);
    g.setParameters(p);
    g.reset();
    auto x = signal(0.001f, rate * 6);
    feed(g, x);
    check(std::abs(g.noiseFloorDb() + 60) < 0.5f && std::abs(g.effectiveThresholdDb() + 48) < 0.5f,
          "learned noise floor drives adaptive threshold");
    p.learn = false;
    p.noiseMarginDb = 20;
    g.setParameters(p);
    x = signal(0.001f, rate / 10);
    feed(g, x);
    check(g.effectiveThresholdDb() > -41, "noise margin changes adaptive threshold");
    p = clean();
    p.thresholdDb = std::numeric_limits<float>::quiet_NaN();
    p.attackMs = std::numeric_limits<float>::infinity();
    p.highpassHz = -1000;
    p.mix = 9;
    p.ratio = -10;
    g.setParameters(p);
    g.reset();
    x = signal(0.1f, 10000);
    x[20] = std::numeric_limits<float>::infinity();
    x[21] = std::numeric_limits<float>::quiet_NaN();
    feed(g, x);
    check(std::all_of(x.begin(), x.end(), [](float a) { return std::isfinite(a); }) &&
              std::isfinite(g.detectorDb()),
          "invalid parameters and audio remain finite");
    g.reset();
    x = signal(0, 2000);
    feed(g, x);
    check(tailRms(x) == 0, "reset flushes all audio delay history");
    for (double sr : {8000.0, 44100.0, 96000.0, 384000.0}) {
        g.prepare(sr, 4096);
        g.setParameters(clean());
        g.reset();
        x = signal(0.001f, 4096);
        feed(g, x, nullptr, nullptr, 4096);
        check(std::all_of(x.begin(), x.end(), [](float a) { return std::isfinite(a); }) &&
                  g.latencySamples() == std::lround(sr * .02),
              "sample rate and maximum block stay finite and aligned");
    }
    g.prepare(std::numeric_limits<double>::quiet_NaN(), -1);
    g.reset();
    g.process(nullptr, 0, 100);
    g.process(nullptr, 2, -1);
    check(g.latencySamples() > 0, "invalid prepare and empty buffers are safe");
}
void partitionAndRealtime() {
    auto p = clean();
    p.highpassHz = 120;
    p.lowpassHz = 6000;
    p.detector = 1;
    p.lookaheadMs = 8;
    p.adaptive = true;
    p.stereoLink = .4f;
    tea::GateEngine a, b;
    a.prepare(rate, 4096);
    b.prepare(rate, 4096);
    a.setParameters(p);
    b.setParameters(p);
    a.reset();
    b.reset();
    auto l = signal(.05f, rate, 173), r = signal(.005f, rate, 1100), ll = l, rr = r;
    feed(a, l, &r, nullptr, 1);
    feed(b, ll, &rr, nullptr, 4096);
    float err = 0;
    for (std::size_t i = 0; i < l.size(); ++i)
        err = std::max({err, std::abs(l[i] - ll[i]), std::abs(r[i] - rr[i])});
    check(err < 1e-7f, "output is independent of callback block partition");
    float buf[2][256]{};
    float *ptr[] = {buf[0], buf[1]};
    allocations = 0;
    watchAllocations = true;
    a.setParameters(p);
    a.reset();
    for (int i = 0; i < 100; ++i)
        a.process(ptr, 2, 256);
    watchAllocations = false;
    check(allocations == 0, "parameter changes reset and processing allocate nothing");
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 5625; ++i) {
        for (int n = 0; n < 256; ++n)
            buf[0][n] = buf[1][n] = .01f;
        a.process(ptr, 2, 256);
    }
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::cout << "CPU: 30 seconds stereo 48 kHz processed in " << seconds << " s (" << seconds / 30 * 100
              << "% of one realtime core), process allocations=" << allocations << '\n';
    check(seconds < 6, "DSP stays within 20 percent realtime CPU budget");
}
void attackTimingAcrossRanges() {
    // The attack time describes opening gain, independently of the chosen closed range.
    float response[2]{};
    for (int index = 0; index < 2; ++index) {
        auto p = clean();
        p.attackMs = 1;
        p.lookaheadMs = 3;
        p.holdMs = 50;
        p.rangeDb = index ? 100 : 20;
        tea::GateEngine g;
        g.prepare(rate, 64);
        g.setParameters(p);
        g.reset();
        auto x = signal(0, 4000);
        x[1000] = 1;
        feed(g, x);
        response[index] = x[1960];
    }
    std::cout << "3 ms lookahead / 1 ms attack transient gain: range20=" << response[0]
              << ", range100=" << response[1] << '\n';
    check(response[0] > .95f && response[1] > .95f,
          "lookahead preserves at least95percent of onset after three attack time constants");
    check(std::abs(response[0] - response[1]) < .01f, "attack onset is independent of closed range");
}
void automationContinuity() {
    auto p = clean();
    tea::GateEngine g;
    g.prepare(rate, 256);
    g.setParameters(p);
    g.reset();
    auto x = signal(.001f);
    feed(g, x);
    p.enabled = false;
    p.outputDb = 12;
    g.setParameters(p);
    x = signal(.001f, 400);
    feed(g, x);
    check(x[0] < .00001f && x.back() == .001f,
          "bypass fades smoothly then returns exact aligned dry samples");
    p = clean();
    g.setParameters(p);
    g.reset();
    x = signal(.2f);
    auto key = signal(.4f);
    feed(g, x, nullptr, &key);
    p.listen = true;
    g.setParameters(p);
    x = signal(.2f, 400);
    key = signal(.4f, 400);
    feed(g, x, nullptr, &key);
    check(x[0] > .2f && x[0] < .202f && std::abs(x.back() - .4f) < 1e-6f,
          "sidechain listen changes crossfade without a hard discontinuity");
    p = clean();
    g.setParameters(p);
    g.reset();
    x = signal(.2f);
    const float *absent[] = {nullptr};
    float *data[] = {x.data()};
    g.process(data, 1, static_cast<int>(x.size()), absent, 1);
    check(std::abs(tailRms(x) - .2f) < .001f,
          "absent external key channel falls back to internal input");
    p.stereoLink = .5f;
    g.setParameters(p);
    g.reset();
    x = signal(.2f);
    auto right = signal(.001f);
    feed(g, x, &right);
    check(db(tailRms(right) / .001f) > -.1f,
          "partial stereo link contributes loud-channel detector energy");
    tea::GateEngine unprepared;
    x = signal(.2f, 8);
    feed(unprepared, x);
    check(x[0] == .2f, "unprepared processing safely leaves buffers alone");
}
} // namespace
int main() {
    {
        tea::GateEngine g;
        auto p = clean();
        p.enabled = false;
        p.thresholdDb = -96;
        g.setParameters(p);
        g.prepare(384000, 31);
        std::vector<float> a(10000);
        a[0] = .5f;
        feed(g, a, nullptr, nullptr, 31);
        check(g.latencySamples() == 7680, "384k fixed lookahead capacity");
        check(a[7680] == .5f && std::count_if(a.begin(), a.end(), [](float x) { return x != 0; }) == 1,
              "384k exact bypass delay");
        check(std::abs(g.effectiveThresholdDb() + 96) < .01f, "UI -96dB threshold is applied");
    }
    attenuationAndLatency();
    stateTiming();
    expansionAndDetection();
    sidechainStereoLookahead();
    adaptiveAndRobustness();
    partitionAndRealtime();
    attackTimingAcrossRanges();
    automationContinuity();
    std::cout << checks - failures << "/" << checks << " checks passed\n";
    return failures ? 1 : 0;
}
