#include <cstddef>
#include "TeaEffects.h"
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
void check(bool value, const char *name) {
    if (!value) {
        std::cerr << "FAIL " << name << '\n';
        ++failures;
    }
}
float rms(const std::vector<float> &x, int start = 0, int end = -1) {
    if (end < 0)
        end = int(x.size());
    double sum = 0;
    for (int i = start; i < end; ++i)
        sum += double(x[i]) * x[i];
    return float(std::sqrt(sum / std::max(1, end - start)));
}
float peak(const std::vector<float> &x, int start, int end) {
    float value = 0;
    for (int i = start; i < end; ++i)
        value = std::max(value, std::abs(x[i]));
    return value;
}
float amplitude(const std::vector<float> &x, double hz, double sr, int start) {
    double a = 0, b = 0;
    for (std::size_t i = start; i < x.size(); ++i) {
        a += x[i] * std::cos(2 * pi * hz * i / sr);
        b += x[i] * std::sin(2 * pi * hz * i / sr);
    }
    return float(2 * std::hypot(a, b) / (x.size() - start));
}
std::vector<float> tone(int n, float hz = 1000, float amplitude = .4f, float sr = 48000) {
    std::vector<float> x(n);
    for (int i = 0; i < n; ++i)
        x[i] = amplitude * float(std::sin(2 * pi * hz * i / sr));
    return x;
}
template <class P>
void run(P &p, std::vector<float> &l, std::vector<float> *r = nullptr, int block = 127) {
    for (int i = 0; i < int(l.size()); i += block) {
        float *ptr[]{l.data() + i, r ? r->data() + i : nullptr};
        p.process(ptr, r ? 2 : 1, std::min(block, int(l.size()) - i));
    }
}
void delayEchoes() {
    tea::TeaDelay delay;
    delay.prepare(48000, 64);
    tea::DelayParameters p;
    p.enabled = true;
    p.mode = 0;
    p.timeMs = 100;
    p.feedback = .5f;
    p.mix = 1;
    p.duck = 0;
    p.lowcutHz = 20;
    p.highcutHz = 20000;
    delay.setParameters(p);
    std::vector<float> x(24000), r = x;
    x[0] = 1;
    run(delay, x, &r);
    float first = peak(x, 4798, 4830), second = peak(x, 9598, 9630);
    check(first > .1f, "delay creates echo at requested 100 ms");
    check(peak(x, 1, 4798) < 1e-7f, "delay full wet has no early direct signal");
    check(second > first * .2f && second < first * .75f, "delay feedback creates decaying second echo");
    check(rms(r) < 1e-7f, "stereo delay preserves independent channel routing");
    delay.reset();
    p.mode = 1;
    delay.setParameters(p);
    x.assign(24000, 0);
    r = x;
    x[0] = 1;
    run(delay, x, &r);
    check(peak(r, 4798, 4830) > .1f && peak(x, 4798, 4830) < .01f,
          "ping pong sends first left-input echo to right");
    check(peak(x, 9598, 9630) > .01f, "ping pong feedback returns next echo left");
    delay.reset();
    p.mode = 0;
    p.sync = true;
    p.division = 3;
    p.tempoBpm = 120;
    p.feedback = 0;
    delay.setParameters(p);
    x.assign(30000, 0);
    x[0] = 1;
    run(delay, x);
    check(peak(x, 23998, 24030) > .1f, "tempo sync quarter at 120 BPM is 500 ms");
    check(peak(x, 100, 23990) < 1e-7f, "tempo sync does not use old millisecond delay");
}
void delaySlowSync() {
    tea::TeaDelay d;
    d.prepare(8000, 64);
    tea::DelayParameters p;
    p.enabled = true;
    p.sync = true;
    p.tempoBpm = 20;
    p.division = 6;
    p.feedback = 0;
    p.mix = 1;
    p.duck = 0;
    p.mode = 0;
    p.lowcutHz = 10;
    p.highcutHz = 3500;
    d.setParameters(p);
    std::vector<float> x(97000);
    x[0] = 1;
    run(d, x);
    check(peak(x, 96000, 96050) > .1f,
          "delay supports twelve-second 4 beats at 20 BPM without clamping");
    check(peak(x, 1, 95990) < 1e-7f, "slow synced echo has no early aliased history");
}
void delayControls() {
    auto render = [](float highcut, float duck, int mode) {
        tea::TeaDelay d;
        d.prepare(48000, 128);
        tea::DelayParameters p;
        p.enabled = true;
        p.mix = 1;
        p.timeMs = 20;
        p.feedback = .6f;
        p.highcutHz = highcut;
        p.lowcutHz = 20;
        p.duck = duck;
        p.mode = mode;
        d.setParameters(p);
        auto x = tone(48000, 8000);
        run(d, x);
        return rms(x, 24000);
    };
    check(render(800, 0, 0) < render(18000, 0, 0) * .2f, "delay high cut filters real echo spectrum");
    check(render(18000, 1, 0) < render(18000, 0, 0) * .5f,
          "delay ducking reduces echoes under loud input");
    tea::TeaDelay changed, reference;
    changed.prepare(48000, 64);
    reference.prepare(48000, 64);
    tea::DelayParameters p;
    p.enabled = true;
    p.timeMs = 100;
    p.feedback = 0;
    p.mix = 1;
    p.duck = 0;
    p.mode = 0;
    changed.setParameters(p);
    reference.setParameters(p);
    auto a = tone(48000), b = a;
    run(changed, a);
    run(reference, b);
    p.timeMs = 237;
    changed.setParameters(p);
    a = tone(2400);
    b = a;
    run(changed, a, nullptr, 17);
    run(reference, b, nullptr, 113);
    check(std::abs(a.front() - b.front()) < .02f, "delay time jump starts continuous crossfade");
}
std::vector<float> reverbImpulse(float decay, float width, float damping = 6500) {
    tea::TeaVerb v;
    v.prepare(48000, 64);
    tea::VerbParameters p;
    p.enabled = true;
    p.mix = 1;
    p.predelayMs = 30;
    p.decaySeconds = decay;
    p.width = width;
    p.duck = 0;
    p.dampingHz = damping;
    p.lowcutHz = 20;
    v.setParameters(p);
    std::vector<float> l(144000), r = l;
    l[0] = r[0] = 1;
    run(v, l, &r);
    if (width == 0)
        check(l == r, "reverb zero width is exactly mono");
    else {
        double diff = 0;
        for (std::size_t i = 2000; i < 24000; ++i)
            diff += std::abs(l[i] - r[i]);
        check(diff > .01, "reverb width creates actual stereo decorrelation");
    }
    return l;
}
void reverbTail() {
    auto shortTail = reverbImpulse(.7f, 0), longTail = reverbImpulse(3, 1);
    check(peak(longTail, 0, 1440) < 1e-7f, "reverb predelay holds wet onset for 30 ms");
    check(rms(longTail, 6000, 24000) > 1e-5f, "reverb impulse produces a diffuse tail");
    check(rms(longTail, 96000, 144000) > rms(shortTail, 96000, 144000) * 4,
          "reverb decay controls late tail energy");
    auto dark = reverbImpulse(2, 1, 800), bright = reverbImpulse(2, 1, 18000);
    auto rough = [](const std::vector<float> &x) {
        double a = 0, b = 0;
        for (int i = 6000; i < 24000; ++i) {
            a += std::pow(double(x[i] - x[i - 1]), 2);
            b += double(x[i]) * x[i];
        }
        return a / std::max(b, 1e-20);
    };
    check(rough(dark) < rough(bright) * .5, "reverb feedback damping reduces tail brightness");
}

// v2 objectives: dense early field, click-free return filtering, and less
// folded hard-clip energy. These measure the audio, not implementation state.
void v2AudioRegressions() {
    tea::EffectDelayLine precise;
    precise.prepare(1000004);
    for (int i = 0; i < 900012; ++i)
        precise.push(float(i % 100) * .01f);
    float fractionalRead = precise.read(10.1f), expected = (12.f - 10.1f) * .01f;
    std::cout << "v2 long_buffer_fractional_read_error " << std::abs(fractionalRead - expected) << '\n';
    check(std::abs(fractionalRead - expected) < 1e-6f,
          "fractional tap retains sub-sample precision deep in long delay storage");
    tea::TeaVerb v;
    v.prepare(48000, 127);
    tea::VerbParameters vp;
    vp.enabled = true;
    vp.mix = 1;
    vp.predelayMs = 0;
    vp.lowcutHz = 20;
    vp.duck = 0;
    vp.dampingHz = 18000;
    v.setParameters(vp);
    std::vector<float> l(48000), r(l.size());
    l[0] = r[0] = 1;
    run(v, l, &r);
    double density = 0;
    for (int start = 3840; start < 7680; start += 480) {
        float level = rms(l, start, start + 480);
        int above = 0;
        for (int i = start; i < start + 480; ++i)
            above += std::abs(l[i]) > level;
        density += above / 480.;
    }
    density /= 8;
    std::cout << "v2 early_tail_density " << density << '\n';
    check(density > .22, "reverb early field reaches 22 percent normalized echo density by 80-160 ms");
    tea::TeaDelay d, ref;
    d.prepare(48000, 127);
    ref.prepare(48000, 127);
    tea::DelayParameters dp;
    dp.enabled = true;
    dp.mode = 0;
    dp.timeMs = 10;
    dp.mix = 1;
    dp.duck = 0;
    dp.feedback = 0;
    dp.lowcutHz = 20;
    dp.highcutHz = 20000;
    d.setParameters(dp);
    ref.setParameters(dp);
    auto warm = tone(48000, 6000, .4f), warmRef = warm;
    run(d, warm);
    run(ref, warmRef);
    dp.lowcutHz = 10000;
    d.setParameters(dp);
    auto changed = tone(4096, 6000, .4f), unchanged = changed;
    run(d, changed);
    run(ref, unchanged);
    double error = 0;
    for (int i = 0; i < 24; ++i)
        error += std::pow(changed[i] - unchanged[i], 2);
    error = std::sqrt(error / 24);
    std::cout << "v2 delay_cutoff_first_half_ms_error " << error << '\n';
    check(
        error < .02,
        "delay cutoff automation begins with less than 0.02 RMS discontinuity against unchanged return");
    auto fractional = [](float samples) {
        tea::TeaDelay tap;
        tap.prepare(48000, 127);
        tea::DelayParameters p;
        p.enabled = true;
        p.mix = 1;
        p.feedback = 0;
        p.duck = 0;
        p.mode = 0;
        p.timeMs = 100 + samples / 48;
        p.lowcutHz = 10;
        p.highcutHz = 21600;
        tap.setParameters(p);
        auto x = tone(48000, 14000, .2f);
        run(tap, x);
        return amplitude(x, 14000, 48000, 24000);
    };
    double fractionalRatio = fractional(.5f) / fractional(0);
    std::cout << "v2 half_sample_14k_tap_amplitude_ratio " << fractionalRatio << '\n';
    check(fractionalRatio > .78,
          "fractional delay tap retains at least 78 percent of integer-tap 14 kHz amplitude");
    tea::TeaDrive drive;
    drive.prepare(48000, 127);
    tea::DriveParameters p;
    p.enabled = true;
    p.style = 2;
    p.driveDb = 24;
    p.outputDb = 0;
    p.mix = 1;
    p.toneHz = 21600;
    drive.setParameters(p);
    auto clipped = tone(96000, 7000, .5f);
    run(drive, clipped);
    double alias = amplitude(clipped, 13000, 48000, 48000),
           fundamental = amplitude(clipped, 7000, 48000, 48000);
    double db = 20 * std::log10(alias / fundamental);
    std::cout << "v2 hardclip_7k_fundamental " << fundamental << " folded_fifth_amplitude " << alias
              << " folded_fifth_dbc " << db << '\n';
    check(db < -30, "hard-clip drive suppresses 13 kHz folded fifth below -30 dBc at 48 kHz");
}
void driveSilence() {
    for (int style = 0; style < 6; ++style) {
        tea::TeaDrive d;
        d.prepare(96000, 64);
        tea::DriveParameters p;
        p.enabled = true;
        p.bias = .8f;
        p.driveDb = 30;
        p.outputDb = 0;
        p.mix = 1;
        p.style = style;
        d.setParameters(p);
        std::vector<float> x(9600);
        run(d, x);
        check(peak(x, 0, int(x.size())) < 1e-7f, "drive bias does not generate a signal from silence");
    }
}
void driveTone() {
    std::vector<float> signatures;
    for (int style = 0; style < 6; ++style) {
        tea::TeaDrive d;
        d.prepare(96000, 64);
        tea::DriveParameters p;
        p.enabled = true;
        p.driveDb = 18;
        p.outputDb = 0;
        p.mix = 1;
        p.toneHz = 20000;
        p.style = style;
        d.setParameters(p);
        auto x = tone(96000, 1000, .3f, 96000);
        run(d, x);
        float h = amplitude(x, 2000, 96000, 48000) + amplitude(x, 3000, 96000, 48000);
        check(h > .003f, "drive style generates real harmonic distortion");
        signatures.push_back(h);
    }
    check(*std::max_element(signatures.begin(), signatures.end()) -
                  *std::min_element(signatures.begin(), signatures.end()) >
              .03f,
          "drive styles have distinct harmonic signatures");
    auto render = [](float toneHz, float bias) {
        tea::TeaDrive d;
        d.prepare(96000, 64);
        tea::DriveParameters p;
        p.enabled = true;
        p.driveDb = 18;
        p.outputDb = 0;
        p.mix = 1;
        p.toneHz = toneHz;
        p.bias = bias;
        d.setParameters(p);
        auto x = tone(96000, 8000, .3f, 96000);
        run(d, x);
        return x;
    };
    auto dark = render(500, 0), bright = render(20000, 0);
    check(rms(dark, 48000) < rms(bright, 48000) * .15f,
          "drive tone filters high-frequency distortion output");
    auto symmetric = render(20000, 0), biased = render(20000, .8f);
    check(amplitude(biased, 16000, 96000, 48000) > amplitude(symmetric, 16000, 96000, 48000) + .01f,
          "drive bias creates measurable even harmonics");
}
// Linear time effects must preserve their response below ordinary voice levels.
// This specifically catches parameter-smoothing deadbands accidentally used in
// audio filters: a -80 dB impulse must not lose its feedback tail.
template <class Processor, class Params> void quietLinearResponse(const char *name) {
    Processor loud, quiet;
    loud.prepare(48000, 127);
    quiet.prepare(48000, 127);
    Params p;
    p.enabled = true;
    p.mix = 1;
    p.duck = 0;
    p.lowcutHz = 20;
    loud.setParameters(p);
    quiet.setParameters(p);
    std::vector<float> a(96000), b(a.size());
    a[0] = 1;
    b[0] = 1e-4f;
    run(loud, a);
    run(quiet, b);
    double error = 0, energy = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        double expected = double(a[i]) * 1e-4;
        error += (double(b[i]) - expected) * (double(b[i]) - expected);
        energy += expected * expected;
    }
    check(energy > 1e-16 && std::sqrt(error / energy) < .001, name);
}
void driveQuietResponse() {
    tea::TeaDrive loud, quiet;
    loud.prepare(96000, 64);
    quiet.prepare(96000, 64);
    tea::DriveParameters p;
    p.enabled = true;
    p.driveDb = 0;
    p.outputDb = 0;
    p.mix = 1;
    p.toneHz = 2000;
    p.style = 2;
    loud.setParameters(p);
    quiet.setParameters(p);
    auto a = tone(96000, 1000, .1f, 96000), b = tone(96000, 1000, 1e-5f, 96000);
    run(loud, a);
    run(quiet, b);
    check(rms(b, 48000) > 1e-6f, "drive preserves quiet audio through the tone filter");
    check(std::abs(rms(b, 48000) / (rms(a, 48000) * 1e-4f) - 1) < .001f,
          "clean-range hard-clip drive is level invariant at -100 dB");
}
template <class Processor, class Params, class Change>
void automatedPartitions(Change change, const char *name) {
    Processor a, b;
    a.prepare(48000, 7);
    b.prepare(48000, 233);
    Params p;
    p.enabled = true;
    p.mix = .8f;
    auto x = tone(24576, 1937, .2f), y = x;
    for (int event = 0; event < 24; ++event) {
        change(p, event);
        a.setParameters(p);
        b.setParameters(p);
        for (int offset = 0; offset < 1024; offset += 7) {
            float *ptr[]{x.data() + event * 1024 + offset};
            a.process(ptr, 1, std::min(7, 1024 - offset));
        }
        for (int offset = 0; offset < 1024; offset += 233) {
            float *ptr[]{y.data() + event * 1024 + offset};
            b.process(ptr, 1, std::min(233, 1024 - offset));
        }
    }
    check(x == y, name);
    check(std::all_of(x.begin(), x.end(), [](float v) { return std::isfinite(v) && std::abs(v) <= 32; }),
          "automated effect remains finite");
}
void automation() {
    automatedPartitions<tea::TeaVerb, tea::VerbParameters>(
        [](auto &p, int i) {
            p.size = float(i % 5) / 4;
            p.decaySeconds = .1f + float(i % 7) * 4;
            p.dampingHz = 200 + float(i % 6) * 3000;
            p.lowcutHz = 20 + float(i % 4) * 400;
            p.predelayMs = float(i % 4) * 7;
            p.width = float(i % 3);
        },
        "reverb coefficient automation is exactly partition independent");
    automatedPartitions<tea::TeaDelay, tea::DelayParameters>(
        [](auto &p, int i) {
            p.timeMs = 3 + float(i % 4) * 31;
            p.tempoBpm = 60 + float(i % 4) * 40;
            p.sync = i % 2;
            p.division = i % 7;
            p.mode = i % 3;
            p.feedback = .95f * float(i % 5) / 4;
            p.lowcutHz = 20 + float(i % 4) * 400;
            p.highcutHz = 800 + float(i % 4) * 3000;
        },
        "delay tempo tap and mode automation is exactly partition independent");
    automatedPartitions<tea::TeaDrive, tea::DriveParameters>(
        [](auto &p, int i) {
            p.style = i % 6;
            p.driveDb = float(i % 5) * 12;
            p.bias = float(i % 3) - 1;
            p.toneHz = 100 + float(i % 5) * 4000;
            p.outputDb = -36 + float(i % 5) * 12;
        },
        "drive style bias and coefficient automation is exactly partition independent");
    tea::TeaDrive drive;
    drive.prepare(96000, 64);
    tea::DriveParameters p;
    p.enabled = true;
    p.mix = 1;
    for (int i = 0; i < 24; ++i) {
        p.style = i % 6;
        p.bias = float(i % 5) / 2 - 1;
        p.driveDb = float(i % 5) * 12;
        drive.setParameters(p);
        std::vector<float> x(1024);
        run(drive, x);
        check(peak(x, 0, int(x.size())) < 1e-7f,
              "drive cached bias reference stays silent across style and drive automation");
    }
}
template <class P, class Params> void realtimeAndPartitions() {
    P a, b;
    a.prepare(44100, 1);
    b.prepare(44100, 512);
    Params p;
    p.enabled = true;
    p.mix = .7f;
    a.setParameters(p);
    b.setParameters(p);
    auto x = tone(8192, 1711, .7f, 44100), y = x;
    run(a, x, nullptr, 1);
    run(b, y, nullptr, 113);
    check(x == y, "new effects render independently of callback partition");
    std::vector<float> l(256, .2f), r = l;
    float *pointers[]{l.data(), r.data()};
    allocationProbe::count = 0;
    allocationProbe::tracking = true;
    for (int i = 0; i < 20; ++i) {
        p.enabled = (i % 3) != 0;
        a.setParameters(p);
        a.process(pointers, 2, 256);
        if (i % 4 == 0)
            a.reset();
    }
    allocationProbe::tracking = false;
    check(allocationProbe::count == 0, "effects setters reset and callbacks allocate no heap");
    for (double rate : {8000., 192000.}) {
        a.prepare(rate, 1);
        p.enabled = true;
        p.mix = 1;
        a.setParameters(p);
        l = tone(2048, float(rate * .19), 32, float(rate));
        r = l;
        run(a, l, &r, 7);
        check(std::all_of(l.begin(), l.end(),
                          [](float v) { return std::isfinite(v) && std::abs(v) <= 32; }),
              "effects extreme-rate hot stereo stays finite");
    }
}
template <class P, class Params> void lifecycle() {
    P p;
    p.prepare(48000, 1);
    Params v;
    auto x = tone(4096), dry = x;
    p.setParameters(v);
    run(p, x);
    check(x == dry, "new effects initially disabled exact dry");
    v.enabled = true;
    v.mix = 0;
    p.setParameters(v);
    x.assign(12000, 0);
    run(p, x);
    x = tone(4096);
    dry = x;
    run(p, x);
    check(x == dry, "new effects zero mix exact dry");
    v.mix = 1;
    p.setParameters(v);
    x = tone(4096, 8000, 32);
    run(p, x, nullptr, 13);
    check(std::all_of(x.begin(), x.end(), [](float a) { return std::isfinite(a) && std::abs(a) <= 32; }),
          "new effects hot input is bounded");
    v.enabled = false;
    p.setParameters(v);
    x.assign(4800, 0);
    run(p, x);
    v.enabled = true;
    p.setParameters(v);
    x.assign(24000, 0);
    run(p, x);
    check(rms(x) < 1e-8f, "effect bypass does not replay stale trails");
    p.reset();
    x.assign(64, std::numeric_limits<float>::quiet_NaN());
    run(p, x);
    check(std::all_of(x.begin(), x.end(), [](float a) { return std::isfinite(a); }),
          "new effects contain nonfinite input");
}
} // namespace
int main() {
    v2AudioRegressions();
    automation();
    quietLinearResponse<tea::TeaVerb, tea::VerbParameters>(
        "reverb preserves quiet impulse and late tail without deadband");
    quietLinearResponse<tea::TeaDelay, tea::DelayParameters>(
        "delay preserves quiet repeats without deadband");
    driveQuietResponse();
    delayEchoes();
    delaySlowSync();
    delayControls();
    reverbTail();
    driveSilence();
    driveTone();
    realtimeAndPartitions<tea::TeaVerb, tea::VerbParameters>();
    realtimeAndPartitions<tea::TeaDelay, tea::DelayParameters>();
    realtimeAndPartitions<tea::TeaDrive, tea::DriveParameters>();
    lifecycle<tea::TeaVerb, tea::VerbParameters>();
    lifecycle<tea::TeaDelay, tea::DelayParameters>();
    lifecycle<tea::TeaDrive, tea::DriveParameters>();
    if (failures) {
        std::cerr << failures << " effects failures\n";
        return EXIT_FAILURE;
    }
    std::cout << "Effects signal tests passed\n";
}
