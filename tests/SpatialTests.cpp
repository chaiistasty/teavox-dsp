#include <cstddef>
#include "TeaEffects.h"
#include "Parameters.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <vector>
namespace allocationProbe {
bool tracking = false;
std::size_t count = 0;
} // namespace allocationProbe
void *operator new(std::size_t size) {
    if (allocationProbe::tracking)
        ++allocationProbe::count;
    if (void *p = std::malloc(std::max(size, std::size_t(1))))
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
void operator delete(void *p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void *p, std::size_t) noexcept {
    std::free(p);
}
namespace {
constexpr double pi = 3.14159265358979323846;
int failures = 0;
void check(bool ok, const char *s) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL " << s << '\n';
    }
}
float energy(const std::vector<float> &x, int a = 0, int b = -1) {
    if (b < 0)
        b = int(x.size());
    double sum = 0;
    for (int i = a; i < b; ++i)
        sum += double(x[i]) * x[i];
    return float(sum);
}
float peak(const std::vector<float> &x, int a, int b) {
    float p = 0;
    for (int i = a; i < b; ++i)
        p = std::max(p, std::abs(x[i]));
    return p;
}
template <class P> void run(P &p, std::vector<float> &l, std::vector<float> &r, int block = 127) {
    for (int i = 0; i < int(l.size()); i += block) {
        float *ptr[]{l.data() + i, r.data() + i};
        p.process(ptr, 2, std::min(block, int(l.size()) - i));
    }
}
void throws() {
    tea::TeaDelay d;
    d.prepare(8000, 127);
    tea::DelayParameters p;
    p.enabled = true;
    p.mix = 1;
    p.mode = 0;
    p.duck = 0;
    p.feedback = .5f;
    p.timeMs = 100;
    p.lowcutHz = 10;
    p.highcutHz = 3500;
    p.throwEnabled = true;
    p.throwSteps.fill(0);
    p.throwSteps[0] = 1;
    d.setParameters(p);
    std::vector<float> l(7000), r(l.size());
    l[0] = 1;
    l[2500] = 1;
    run(d, l, r);
    check(peak(l, 795, 830) > .1f, "drawn throw admits an open step");
    check(peak(l, 3295, 3330) < .01f, "drawn throw rejects input in closed steps");
    check(peak(l, 1595, 1630) > .02f, "closing throw preserves existing feedback tail");
    d.reset();
    p.throwSteps.fill(0);
    d.setParameters(p);
    l.assign(7000, 0);
    r = l;
    l[0] = 1;
    run(d, l, r);
    check(energy(l) == 0, "fully erased throw is silent wet send");
    tea::TeaDelay a, b;
    a.prepare(8000, 7);
    b.prepare(8000, 233);
    p.throwSteps[3] = 1;
    p.throwSteps[15] = .5f;
    p.tempoBpm = 137;
    p.throwBars = 2;
    a.setParameters(p);
    b.setParameters(p);
    a.syncTransport(5.75);
    b.syncTransport(5.75);
    l.assign(30000, 0);
    for (int i = 0; i < int(l.size()); ++i)
        l[i] = .3f * std::sin(float(2 * pi * 377 * i / 8000));
    r = l;
    auto l2 = l, r2 = r;
    run(a, l, r, 7);
    run(b, l2, r2, 233);
    check(l == l2 && r == r2, "tempo throw is callback-partition independent");
}
std::vector<float> tail(bool eq, float low, float high, float bell) {
    tea::TeaVerb v;
    v.prepare(48000, 127);
    tea::VerbParameters p;
    p.enabled = true;
    p.mix = 1;
    p.predelayMs = 0;
    p.lowcutHz = 20;
    p.dampingHz = 18000;
    p.duck = 0;
    p.tailEq = eq;
    p.tailLowcutHz = low;
    p.tailHighcutHz = high;
    p.tailBellHz = 1800;
    p.tailBellGainDb = bell;
    p.tailBellQ = 1;
    v.setParameters(p);
    std::vector<float> l(96000), r(l.size());
    for (int i = 0; i < 24000; ++i)
        l[i] = r[i] = .2f * std::sin(float(2 * pi * 1800 * i / 48000));
    run(v, l, r);
    return l;
}
void tailEq() {
    auto dry = tail(false, 20, 18000, 0), cut = tail(true, 20, 500, 0),
         notch = tail(true, 20, 20000, -18);
    check(energy(cut, 12000, 24000) < energy(dry, 12000, 24000) * .15f,
          "wet tail high cut changes real spectral energy");
    check(energy(notch, 12000, 24000) < energy(dry, 12000, 24000) * .2f,
          "wet tail parametric bell cuts target frequency");
}
void widths() {
    auto render = [](float width) {
        tea::TeaVerb v;
        v.prepare(48000, 127);
        tea::VerbParameters p;
        p.enabled = true;
        p.mix = 1;
        p.duck = 0;
        p.predelayMs = 0;
        p.widthBands.fill(width);
        v.setParameters(p);
        std::vector<float> l(48000), r(l.size());
        l[0] = r[0] = 1;
        run(v, l, r);
        double side = 0;
        for (std::size_t i = 0; i < l.size(); ++i)
            side += std::abs(l[i] - r[i]);
        return side;
    };
    check(render(0) < 1e-8, "three zero band widths make wet return mono");
    check(render(1) > .1, "unity widths preserve stereo reverb");
}
void spectral() {
    auto render = [](float duck) {
        tea::TeaVerb v;
        v.prepare(48000, 127);
        tea::VerbParameters p;
        p.enabled = true;
        p.mix = 1;
        p.predelayMs = 0;
        p.lowcutHz = 20;
        p.duck = 0;
        p.spectralDuck = duck;
        p.width = 0;
        v.setParameters(p);
        std::vector<float> l(96000), r(l.size());
        for (int i = 0; i < 48000; ++i)
            l[i] = r[i] = .8f * std::sin(float(2 * pi * 1000 * i / 48000));
        run(v, l, r);
        return l;
    };
    auto a = render(0), b = render(1);
    check(energy(b, 24000, 48000) < energy(a, 24000, 48000) * .6f,
          "spectral duck reduces occupied vocal band");
    check(energy(b, 84000, 96000) > energy(a, 84000, 96000) * .85f,
          "spectral duck releases into vocal gaps");
}
void spectralSelectivity() {
    auto render = [](float detectorHz) {
        tea::TeaVerb v;
        v.prepare(48000, 127);
        tea::VerbParameters p;
        p.enabled = true;
        p.mix = 1;
        p.predelayMs = 0;
        p.lowcutHz = 20;
        p.dampingHz = 18000;
        p.duck = 0;
        p.spectralDuck = 1;
        p.width = 0;
        v.setParameters(p);
        std::vector<float> l(48000), r(l.size()), key(l.size());
        for (int i = 0; i < int(l.size()); ++i) {
            l[i] = r[i] = .3f * std::sin(float(2 * pi * 6000 * i / 48000));
            key[i] = .8f * std::sin(float(2 * pi * detectorHz * i / 48000));
        }
        for (int i = 0; i < int(l.size()); i += 127) {
            float *data[]{l.data() + i, r.data() + i};
            const float *sidechain[]{key.data() + i, key.data() + i};
            v.process(data, 2, std::min(127, int(l.size()) - i), sidechain);
        }
        return energy(l, 24000);
    };
    check(render(100) > render(6000) * 2,
          "spectral duck leaves unoccupied high band clearer than occupied band");
}
void telemetry() {
    tea::TeaVerb v;
    v.prepare(48000, 128);
    tea::VerbParameters p;
    p.enabled = true;
    p.mix = 1;
    p.spectralDuck = 1;
    p.duck = 0;
    p.predelayMs = 0;
    v.setParameters(p);
    std::vector<float> l(48000), r(l.size());
    for (int i = 0; i < int(l.size()); ++i)
        l[i] = r[i] = .7f * std::sin(float(2 * pi * 100 * i / 48000));
    run(v, l, r, 128);
    auto reduction = v.spectralReductionDb();
    auto levels = v.wetStereoRms();
    check(reduction[0] > reduction[2] + 3, "live spectral meter identifies occupied low frequencies");
    check(levels[0] > 0 && levels[1] > 0, "stereo levels report measured wet energy");
    p.spectralDuck = 0;
    v.setParameters(p);
    l.assign(48000, .1f);
    r = l;
    run(v, l, r);
    reduction = v.spectralReductionDb();
    check(reduction[0] < .01f && reduction[1] < .01f && reduction[2] < .01f,
          "disabled spectral duck clears reduction meters");
    v.reset();
    levels = v.wetStereoRms();
    check(levels[0] == 0 && levels[1] == 0, "reset clears stereo energy snapshot");
    tea::TeaDelay d;
    d.prepare(48000, 128);
    tea::DelayParameters dp;
    dp.enabled = true;
    dp.duck = 1;
    d.setParameters(dp);
    l.assign(48000, .5f);
    r = l;
    run(d, l, r);
    check(d.duckReductionDb() > 5, "delay meter reports actual detector-driven ducking");
    d.reset();
    check(d.duckReductionDb() == 0, "delay reset clears duck snapshot");
}
void longDecay() {
    tea::TeaVerb v;
    v.prepare(8000, 127);
    tea::VerbParameters p;
    p.enabled = true;
    p.mix = 1;
    p.duck = 0;
    p.predelayMs = 0;
    p.size = 1;
    p.decaySeconds = 30;
    p.lowcutHz = 10;
    p.dampingHz = 3600;
    v.setParameters(p);
    std::vector<float> l(8000 * 45), r(l.size());
    l[0] = r[0] = 1;
    run(v, l, r);
    const double middle = energy(l, 8000 * 15, 8000 * 30) + energy(r, 8000 * 15, 8000 * 30),
                 late = energy(l, 8000 * 30) + energy(r, 8000 * 30);
    check(std::all_of(l.begin(), l.end(), [](float x) { return std::isfinite(x) && std::abs(x) < 1; }),
          "maximum reverb decay remains finite and bounded for 45 seconds");
    check(middle > 1e-8 && late < middle * .01,
          "maximum 30 second reverb decay continues to lose energy in its late tail");
}
void realtime() {
    tea::TeaDelay delay;
    tea::TeaVerb verb;
    delay.prepare(48000, 128);
    verb.prepare(48000, 128);
    tea::DelayParameters d;
    d.enabled = true;
    d.throwEnabled = true;
    tea::VerbParameters v;
    v.enabled = true;
    v.tailEq = true;
    v.spectralDuck = 1;
    v.widthBands = {.2f, 1, 2};
    std::vector<float> l(128, .1f), r = l;
    float *data[]{l.data(), r.data()};
    allocationProbe::count = 0;
    allocationProbe::tracking = true;
    for (int i = 0; i < 16; ++i) {
        d.throwBars = 1 << (i % 3);
        d.throwSteps[i] = float(i % 2);
        v.tailBellGainDb = float(i) - 8;
        v.tailLowcutHz = 30 + float(i) * 90;
        delay.setParameters(d);
        verb.setParameters(v);
        delay.syncTransport(i * .5);
        delay.process(data, 2, 128);
        verb.process(data, 2, 128);
        if (i % 4 == 0) {
            delay.reset();
            verb.reset();
        }
    }
    allocationProbe::tracking = false;
    check(allocationProbe::count == 0, "spatial controls automation/reset/process allocate no heap");
    check(std::all_of(l.begin(), l.end(), [](float x) { return std::isfinite(x) && std::abs(x) <= 32; }),
          "spatial automation remains finite");
}
void schema() {
    check(tea::MMonitorVoice == 216, "all 217 legacy automation slots keep index");
    check(tea::parameterSpecs[tea::VerbSpectralDuck].initial == 0 &&
              tea::parameterSpecs[tea::DelayThrowEnabled].initial == 0,
          "new processing defaults preserve legacy sessions");
}
} // namespace
int main() {
    longDecay();
    schema();
    throws();
    tailEq();
    widths();
    spectral();
    spectralSelectivity();
    telemetry();
    realtime();
    if (failures)
        return EXIT_FAILURE;
    std::cout << "Spatial effects tests passed\n";
}
