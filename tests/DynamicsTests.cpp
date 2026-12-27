#include <cstddef>
#include "TeaDSP.h"
#include "TeaSaturationCurves.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <vector>
#include <cstdlib>
#include <new>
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
namespace {
constexpr double pi = 3.14159265358979323846;
int failures = 0;
void check(bool b, const char *name) {
    if (!b) {
        std::cerr << "FAIL " << name << '\n';
        ++failures;
    }
}
float rms(const std::vector<float> &x, int from = 0) {
    double sum = 0;
    for (std::size_t i = from; i < x.size(); ++i)
        sum += x[i] * x[i];
    return float(std::sqrt(sum / (x.size() - from)));
}
float toneAmplitude(const std::vector<float> &x, double hz, double sr, int from) {
    double a = 0, b = 0;
    for (std::size_t i = from; i < x.size(); ++i) {
        a += x[i] * std::cos(2 * pi * hz * i / sr);
        b += x[i] * std::sin(2 * pi * hz * i / sr);
    }
    return float(2 * std::hypot(a, b) / (x.size() - from));
}
std::vector<float> tone(double hz, double sr, int n, float amp) {
    std::vector<float> x(n);
    for (int i = 0; i < n; ++i)
        x[i] = amp * float(std::sin(2 * pi * hz * i / sr));
    return x;
}
template <class P>
void run(P &p, std::vector<float> &l, std::vector<float> *r = nullptr, int block = 127) {
    for (int n = 0; n < int(l.size());) {
        int count = std::min(block, int(l.size()) - n);
        float *ptr[]{l.data() + n, r ? r->data() + n : nullptr};
        p.process(ptr, r ? 2 : 1, count);
        n += count;
    }
}
float compression(float input, bool feedback = false, int knee = 0) {
    tea::TeaComp c;
    c.prepare(48000, 128);
    tea::CompParameters p;
    p.thresholdDb = -20;
    p.ratio = 4;
    p.attackMs = 0.1f;
    p.releaseMs = 10;
    p.knee = knee;
    p.feedback = feedback;
    c.setParameters(p);
    std::vector<float> x(96000, input);
    run(c, x);
    return x.back();
}

void v2MeasuredRegressions() {
    // Linking rectified samples before envelope detection makes equal-energy stereo
    // tones compress differently as their phase rotates. Link smoothed attenuation.
    auto stereoReduction = [](bool quadrature) {
        tea::TeaComp c;
        c.prepare(48000, 127);
        tea::CompParameters p;
        p.thresholdDb = -24;
        p.ratio = 4;
        p.attackMs = 10;
        p.releaseMs = 100;
        p.knee = 0;
        p.link = 1;
        c.setParameters(p);
        auto l = tone(1000, 48000, 96000, .5f), r = l;
        if (quadrature)
            for (std::size_t i = 0; i < r.size(); ++i)
                r[i] = .5f * float(std::cos(2 * pi * 1000 * i / 48000));
        run(c, l, &r);
        return -20 * std::log10(toneAmplitude(l, 1000, 48000, 48000) / .5f);
    };
    float phaseDifference = std::abs(stereoReduction(false) - stereoReduction(true));
    std::cout << "METRIC v2 comp stereo phase difference_db=" << phaseDifference << '\n';
    check(phaseDifference < .15f, "v2 linked compressor attenuation resists stereo phase rotation");
    // Split-band attenuation must not exceed the user range. Subtracting the
    // phase-shifted Butterworth LP creates a notch below the requested gain floor.
    tea::TeaDeEss d;
    d.prepare(48000, 127);
    tea::DeEssParameters dp;
    dp.frequencyHz = 4000;
    dp.thresholdDb = -60;
    dp.rangeDb = 6;
    dp.attackMs = .1f;
    dp.mode = 0;
    d.setParameters(dp);
    auto x = tone(8000, 48000, 96000, .1f), hi = tone(10000, 48000, 96000, .4f);
    for (std::size_t i = 0; i < x.size(); ++i)
        x[i] += hi[i];
    run(d, x);
    float shelfGain = 20 * std::log10(toneAmplitude(x, 8000, 48000, 48000) / .1f);
    std::cout << "METRIC v2 deess range_floor_gain_db=" << shelfGain << '\n';
    check(shelfGain >= -6.05f, "v2 split deesser attenuation respects user range across crossover");
    // At 20 kHz an exponential LP leaks an excessive amount of signal into a
    // supposedly isolated 1 kHz low band. Test real band routing, not coefficients.
    tea::TeaSat sat;
    sat.prepare(48000, 127);
    tea::SatParameters sp;
    sp.bands = 2;
    sp.crossovers[0] = 1000;
    sp.band[1].levelDb = -36;
    sat.setParameters(sp);
    auto high = tone(20000, 48000, 96000, .4f);
    run(sat, high);
    float leakage = toneAmplitude(high, 20000, 48000, 48000) / .4f;
    std::cout << "METRIC v2 sat low_band_leakage=" << leakage << '\n';
    check(leakage < .025f, "v2 saturator crossover rejects near-Nyquist input from low band");
}

void v2ShelfRangeAndNeutral() {
    for (double sr : {8000., 44100., 48000., 96000., 192000.}) {
        for (float fraction : {.015f, .04f, .08f, .16f, .30f, .42f}) {
            tea::TeaDeEss d;
            d.prepare(sr, 127);
            tea::DeEssParameters p;
            p.frequencyHz = float(sr * .08);
            p.thresholdDb = -60;
            p.rangeDb = 6;
            p.mode = 0;
            p.attackMs = .1f;
            d.setParameters(p);
            // Integer-Hz tones over the final complete second avoid DFT leakage.
            double probe = std::round(sr * fraction), trigger = std::round(sr * .35);
            int n = int(sr * 2);
            auto x = tone(probe, sr, n, .1f), hi = tone(trigger, sr, n, .4f);
            for (std::size_t i = 0; i < x.size(); ++i)
                x[i] += hi[i];
            run(d, x, nullptr, 113);
            float transfer = toneAmplitude(x, probe, sr, int(sr)) / .1f;
            check(transfer >= std::pow(10.f, -6.05f / 20) && transfer <= 1.001f,
                  "v2 split shelf stays inside requested range across spectrum and sample rates");
        }
        for (int mode : {0, 1}) {
            tea::TeaDeEss d;
            d.prepare(sr, 127);
            tea::DeEssParameters p;
            p.frequencyHz = float(sr * .08);
            p.thresholdDb = -60;
            p.rangeDb = 0;
            p.mode = mode;
            d.setParameters(p);
            auto x = tone(sr * .17, sr, 8192, .4f), dry = x;
            run(d, x, nullptr, 17);
            check(x == dry, "v2 deesser zero range preserves exact dry samples in both modes");
        }
    }
}

void compressor() {
    // A +20 dB threshold must remain distinct from +12 dB for hot input.
    auto hotCompression = [](float input, float threshold) {
        tea::TeaComp c;
        c.prepare(48000, 128);
        tea::CompParameters p;
        p.thresholdDb = threshold;
        p.ratio = 4;
        p.attackMs = .1f;
        p.releaseMs = 10;
        p.knee = 0;
        c.setParameters(p);
        std::vector<float> x(48000, input);
        run(c, x);
        return x.back();
    };
    check(std::abs(20 * std::log10(hotCompression(20, 20) / hotCompression(20, 12)) - 6) < .05f,
          "comp thresholds +12 to +20 retain full 8 dB control range");
    check(std::abs(hotCompression(6, 20) - 6) < .001f,
          "comp +20 dB threshold preserves input below threshold");
    check(std::abs(20 * std::log10(compression(1.f)) + 15) < 0.5f, "comp hard-knee 4:1 steady transfer");
    check(std::abs(20 * std::log10(compression(1.f, true)) + 15) < 0.7f,
          "feedback comp steady transfer");
    float lo = compression(0.31622777f), hi = compression(1);
    check(std::abs(20 * std::log10(hi / lo) - 2.5f) < 0.4f, "comp ratio slope");
    tea::TeaComp c;
    c.prepare(48000, 256);
    tea::CompParameters p;
    p.thresholdDb = -20;
    p.attackMs = 0.1f;
    p.releaseMs = 10;
    p.knee = 0;
    p.link = 1;
    c.setParameters(p);
    std::vector<float> l(48000, 1), r(48000, .05f);
    run(c, l, &r);
    check(std::abs(l.back() / r.back() - 20) < .01f, "linked stereo equal gain");
    check(r.back() < .02f, "linked loud channel reduces quiet channel");
    c.reset();
    p.link = 0;
    c.setParameters(p);
    l.assign(48000, 1);
    r.assign(48000, .05f);
    run(c, l, &r);
    check(std::abs(r.back() - .05f) < .001f, "unlinked quiet channel preserved");
}
void compressorTiming() {
    // A gain-domain envelope must reach 1-e^-1 of its final reduction in attackMs.
    // Smoothing linear magnitude first makes gain timing depend on step height.
    for (bool feedback : {false, true}) {
        tea::TeaComp c;
        c.prepare(48000, 64);
        tea::CompParameters p;
        p.thresholdDb = -20;
        p.ratio = 4;
        p.knee = 0;
        p.attackMs = 10;
        p.releaseMs = 100;
        p.feedback = feedback;
        c.setParameters(p);
        std::vector<float> step(480, 1);
        run(c, step, nullptr, 31);
        float atAttack = -20 * std::log10(step.back());
        check(std::abs(atAttack - 15 * (1 - std::exp(-1.f))) < .45f,
              "comp attack is a gain-reduction time constant in both topologies");
        std::vector<float> settle(48000, 1);
        run(c, settle);
        std::vector<float> tail(4800, .01f);
        run(c, tail, nullptr, 17);
        float atRelease = -20 * std::log10(tail.back() / .01f);
        check(std::abs(atRelease - 15 * std::exp(-1.f)) < .45f,
              "comp release recovers gain with the requested time constant");
    }
}
void saturationAliasing() {
    // Pure 2x-rate core: the ninth harmonic of 9 kHz folds from 81 to 15 kHz.
    // The host FIR cannot remove that already-folded component from the audible band.
    for (int style : {0, 4}) {
        tea::TeaSat s;
        s.prepare(96000, 128);
        tea::SatParameters p;
        p.masterDriveDb = 24;
        p.band[0].style = style;
        s.setParameters(p);
        auto x = tone(9000, 96000, 96000, .6f);
        run(s, x);
        float alias = toneAmplitude(x, 15000, 96000, 48000), fund = toneAmplitude(x, 9000, 96000, 48000);
        std::cout << "METRIC alias style=" << style << " ratio=" << alias / fund << '\n';
        check(alias / fund < (style == 4 ? .15f : .035f),
              "sat antialiasing suppresses folded ninth harmonic at host 2x rate");
    }
}
void saturationIntegralAccuracy() {
    const auto &curves = tea::saturationCurves();
    float maximum = 0;
    for (int style = 0; style < 5; ++style)
        for (int i = -200; i <= 200; ++i) {
            float a = i * .021f, b = a + .0249f;
            float exact =
                float((tea::saturationPrimitive(b, style, 8) - tea::saturationPrimitive(a, style, 8)) /
                      (b - a));
            maximum = std::max(maximum, std::abs(curves.integrated(b, a, style, 8) - exact));
        }
    check(maximum < 5e-5f, "sat fast small-interval ADAA limit retains transfer accuracy");
}
void dynamicsStress() {
    // A process-wide antialias table is shared only after prepare; instances retain
    // independent histories. Channel/block layout must never alter rendered audio.
    for (double sr : {8000., 44100., 96000., 192000.}) {
        tea::TeaSat a, b;
        a.prepare(sr, 1);
        b.prepare(sr, 1024);
        tea::SatParameters p;
        p.bands = 6;
        p.masterDriveDb = 36;
        for (int i = 0; i < 6; ++i) {
            p.band[i].driveDb = 36;
            p.band[i].levelDb = 24;
            p.band[i].style = i;
        }
        a.setParameters(p);
        b.setParameters(p);
        auto x = tone(sr * .19, sr, 4096, 4), y = x;
        run(a, x, nullptr, 1);
        run(b, y, nullptr, 113);
        check(x == y, "sat antialiasing is invariant to callback partition");
        check(std::all_of(x.begin(), x.end(),
                          [](float v) { return std::isfinite(v) && std::abs(v) <= 32; }),
              "sat maximum 72 dB drive / level / six bands remains bounded");
        for (int edit = 0; edit < 8; ++edit) {
            p.bands = 1 + edit % 6;
            for (int i = 0; i < 6; ++i)
                p.band[i].style = (edit + i) % 7;
            a.setParameters(p);
            x = tone(sr * .13, sr, 521, 3);
            run(a, x, nullptr, 17);
            check(std::all_of(x.begin(), x.end(),
                              [](float v) { return std::isfinite(v) && std::abs(v) <= 32; }),
                  "sat rapid topology and curve edits remain finite");
        }
        for (bool feedback : {false, true}) {
            tea::TeaComp c;
            c.prepare(sr, 1);
            tea::CompParameters cp;
            cp.ratio = 100;
            cp.thresholdDb = -80;
            cp.attackMs = .01f;
            cp.releaseMs = 1;
            cp.feedback = feedback;
            c.setParameters(cp);
            x = tone(sr * .23, sr, 4096, 32);
            run(c, x, nullptr, 7);
            check(std::all_of(x.begin(), x.end(),
                              [](float v) { return std::isfinite(v) && std::abs(v) <= 32; }),
                  "comp limiting ratio / fast feedback / hot input remains bounded");
        }
    }
}
void controls() {
    // Removing knee processing, transient timing, detector weighting or band routing breaks these
    // checks.
    float hard = compression(.1f, false, 0), soft = compression(.1f, false, 2);
    check(soft < hard * .9f, "soft knee begins compression around threshold");
    auto transient = [](float attack) {
        tea::TeaComp c;
        c.prepare(48000, 64);
        tea::CompParameters p;
        p.thresholdDb = -24;
        p.attackMs = attack;
        p.knee = 0;
        c.setParameters(p);
        std::vector<float> x(2400, 1);
        run(c, x);
        return x[120];
    };
    check(transient(.1f) < transient(100) * .6f, "attack controls onset of compression");
    auto weighted = [](int thrust) {
        tea::TeaComp c;
        c.prepare(48000, 128);
        tea::CompParameters p;
        p.thresholdDb = -24;
        p.attackMs = 1;
        p.releaseMs = 100;
        p.thrust = thrust;
        c.setParameters(p);
        auto x = tone(40, 48000, 48000, .5f);
        run(c, x);
        return rms(x, 24000);
    };
    check(weighted(2) > weighted(0) * 1.3f, "thrust detector reduces bass pumping");
    // Band level must affect low and high portions independently, not only global volume.
    tea::TeaSat sat;
    sat.prepare(48000, 64);
    tea::SatParameters sp;
    sp.bands = 2;
    sp.crossovers[0] = 1000;
    sp.band[0].levelDb = -18;
    sat.setParameters(sp);
    auto x = tone(80, 48000, 48000, .3f), high = tone(8000, 48000, 48000, .3f);
    for (std::size_t i = 0; i < x.size(); ++i)
        x[i] += high[i];
    run(sat, x);
    check(toneAmplitude(x, 80, 48000, 24000) < .06f, "sat low-band level is selective");
    check(toneAmplitude(x, 8000, 48000, 24000) > .2f, "sat high band survives low-band cut");
    // Gain-reduction range must cap wideband attenuation independently of threshold.
    tea::TeaDeEss de;
    de.prepare(48000, 64);
    tea::DeEssParameters dp;
    dp.mode = 1;
    dp.thresholdDb = -60;
    dp.rangeDb = 3;
    dp.frequencyHz = 4000;
    de.setParameters(dp);
    auto deTone = tone(8000, 48000, 48000, .3f);
    run(de, deTone);
    check(std::abs(toneAmplitude(deTone, 8000, 48000, 24000) - .21238f) < .005f,
          "deess range caps attenuation at 3 dB");
}
void saturationStyleTransition() {
    // An abrupt transfer-curve replacement jumps at a sustained tone's positive peak.
    tea::TeaSat changed, unchanged;
    changed.prepare(48000, 64);
    unchanged.prepare(48000, 64);
    tea::SatParameters p;
    p.masterDriveDb = 18;
    p.band[0].style = 0;
    changed.setParameters(p);
    unchanged.setParameters(p);
    auto warm = tone(1000, 48000, 48012, .6f), referenceWarm = warm;
    run(changed, warm);
    run(unchanged, referenceWarm);
    p.band[0].style = 6;
    changed.setParameters(p);
    std::vector<float> x(2400);
    for (std::size_t i = 0; i < x.size(); ++i)
        x[i] = .6f * float(std::sin(2 * pi * 1000 * (48012 + i) / 48000));
    auto reference = x;
    run(changed, x, nullptr, 17);
    run(unchanged, reference, nullptr, 113);
    check(std::abs(x[0] - reference[0]) < .025f,
          "sat style change crossfades without an initial signal discontinuity");
    double difference = 0;
    for (std::size_t i = 1200; i < x.size(); ++i)
        difference += std::abs(x[i] - reference[i]);
    check(difference / 1200 > .1, "sat style crossfade reaches changed transfer curve");
}
void saturation() {
    for (int bands = 1; bands <= 6; ++bands) {
        tea::TeaSat s;
        s.prepare(48000, 512);
        tea::SatParameters p;
        p.bands = bands;
        s.setParameters(p);
        auto x = tone(973, 48000, 48000, .4f), original = x;
        run(s, x);
        float err = 0;
        for (std::size_t i = 0; i < x.size(); ++i)
            err = std::max(err, std::abs(x[i] - original[i]));
        check(err < 2e-6f, "sat multiband zero-drive reconstructs input");
    }
    std::vector<float> styleSignatures;
    for (int style = 0; style < 7; ++style) {
        tea::TeaSat s;
        s.prepare(48000, 256);
        tea::SatParameters p;
        p.masterDriveDb = 18;
        p.band[0].style = style;
        s.setParameters(p);
        auto x = tone(1000, 48000, 48000, .6f);
        run(s, x);
        float h = toneAmplitude(x, 3000, 48000, 24000) + toneAmplitude(x, 2000, 48000, 24000);
        check(h > .002f, "sat styles create harmonic energy");
        styleSignatures.push_back(h);
    }
    float maxDiff = 0;
    for (float a : styleSignatures)
        for (float b : styleSignatures)
            maxDiff = std::max(maxDiff, std::abs(a - b));
    check(maxDiff > .02f, "sat styles have distinct harmonics");
    tea::TeaSat s;
    s.prepare(48000, 256);
    tea::SatParameters p;
    p.mix = 0;
    p.masterDriveDb = 30;
    p.bands = 6;
    s.setParameters(p);
    auto x = tone(741, 48000, 48000, .7f), dry = x;
    run(s, x);
    check(x == dry, "sat mix zero exact dry");
}
void deesser() {
    for (int mode = 0; mode < 2; ++mode) {
        tea::TeaDeEss d;
        d.prepare(48000, 256);
        tea::DeEssParameters p;
        p.frequencyHz = 4000;
        p.thresholdDb = -30;
        p.rangeDb = 18;
        p.ratio = 10;
        p.attackMs = .1f;
        p.mode = mode;
        d.setParameters(p);
        auto x = tone(200, 48000, 96000, .3f), hi = tone(8000, 48000, 96000, .3f);
        for (std::size_t i = 0; i < x.size(); ++i)
            x[i] += hi[i];
        run(d, x);
        float low = toneAmplitude(x, 200, 48000, 48000), high = toneAmplitude(x, 8000, 48000, 48000);
        check(high < .12f, "deess attenuates sibilant high tone");
        check(mode == 0 ? low > .28f : low < .15f, "deess split preserves low / wide reduces low");
        check(d.gainReductionDb() > 6, "deess exposes reduction");
    }
    tea::TeaDeEss d;
    d.prepare(48000, 256);
    tea::DeEssParameters p;
    p.listen = true;
    p.frequencyHz = 4000;
    d.setParameters(p);
    auto x = tone(200, 48000, 48000, .3f), hi = tone(8000, 48000, 48000, .3f);
    for (std::size_t i = 0; i < x.size(); ++i)
        x[i] += hi[i];
    run(d, x);
    check(toneAmplitude(x, 200, 48000, 24000) < .025f, "sidechain listen removes low tone");
    check(toneAmplitude(x, 8000, 48000, 24000) > .15f, "sidechain listen passes sibilance");
}
void compressorAutomationPartition() {
    for (bool feedback : {false, true}) {
        tea::TeaComp a, b;
        a.prepare(48000, 1);
        b.prepare(48000, 1024);
        tea::CompParameters p;
        p.feedback = feedback;
        a.setParameters(p);
        b.setParameters(p);
        auto warm = tone(2300, 48000, 1024, .7f), warmB = warm;
        run(a, warm, nullptr, 1);
        run(b, warmB, nullptr, 512);
        p.makeupDb = 18;
        p.thresholdDb = -35;
        p.attackMs = .01f;
        p.releaseMs = 12;
        p.ratio = 20;
        p.thrust = 2;
        p.link = .5f;
        a.setParameters(p);
        b.setParameters(p);
        auto x = tone(2300, 48000, 8192, .7f), y = x, r = tone(1900, 48000, 8192, .3f), rB = r;
        run(a, x, &r, 1);
        run(b, y, &rB, 512);
        check(x == y && r == rB,
              "comp cached controls preserve exact stereo automation partition behavior");
    }
}
void dynamicsRealtime() {
    for (double sr : {8000., 44100., 96000., 192000.}) {
        tea::TeaComp comp;
        tea::TeaSat sat;
        tea::TeaDeEss de;
        comp.prepare(sr, 64);
        sat.prepare(sr, 64);
        de.prepare(sr, 64);
        tea::CompParameters cp;
        tea::SatParameters sp;
        tea::DeEssParameters dp;
        sp.bands = 6;
        sp.masterDriveDb = 36;
        dp.frequencyHz = float(sr * .4);
        dp.thresholdDb = -80;
        dp.rangeDb = 36;
        dp.ratio = 30;
        dp.attackMs = .01f;
        dp.releaseMs = 1;
        std::vector<float> l(257, .3f), r = l;
        float *pointers[]{l.data(), r.data()};
        allocationProbe::count = 0;
        allocationProbe::tracking = true;
        for (int i = 0; i < 12; ++i) {
            cp.makeupDb = float(i);
            sp.crossovers[0] = 20 + i;
            dp.frequencyHz = i % 2 ? 500 : float(sr * .4);
            comp.setParameters(cp);
            sat.setParameters(sp);
            de.setParameters(dp);
            comp.process(pointers, 2, 257);
            sat.process(pointers, 2, 257);
            de.process(pointers, 2, 257);
            if (i % 4 == 0) {
                comp.reset();
                sat.reset();
                de.reset();
            }
        }
        allocationProbe::tracking = false;
        check(allocationProbe::count == 0, "dynamics automated setters/reset/process allocate no heap");
        check(std::all_of(l.begin(), l.end(),
                          [](float v) { return std::isfinite(v) && std::abs(v) <= 32; }),
              "automated extreme deess and dynamics chain bounded at all rates");
    }
}
void saturationSettles() {
    // Float-resolution smoothing must actually arrive at a static edited setting;
    // otherwise crossover/drive/level exponentials run forever on an inaudible tail.
    tea::TeaSat edited, fixed;
    edited.prepare(48000, 127);
    fixed.prepare(48000, 127);
    tea::SatParameters p;
    p.bands = 2;
    p.crossovers[0] = 250;
    p.masterDriveDb = 0;
    edited.setParameters(p);
    auto warm = tone(1000, 48000, 48000, .4f);
    run(edited, warm);
    p.crossovers[0] = 12000;
    p.masterDriveDb = 36;
    p.band[0].levelDb = -24;
    p.band[1].levelDb = -18;
    edited.setParameters(p);
    fixed.setParameters(p);
    warm = tone(1000, 48000, 96000, .4f);
    auto warmB = warm;
    run(edited, warm);
    run(fixed, warmB);
    auto x = tone(1000, 48000, 4800, .4f), y = x;
    run(edited, x);
    run(fixed, y);
    float error = 0;
    for (std::size_t i = 0; i < x.size(); ++i)
        error = std::max(error, std::abs(x[i] - y[i]));
    std::cout << "METRIC sat settled automation error=" << error << '\n';
    check(error < 2.e-6f, "sat edited controls settle at identical stationary transfer");
}
void deesserFrequencyAutomation() {
    // The same frequency edit at the same sample must render independently of the
    // host callback size, including split, wideband and detector-listen paths.
    for (double sr : {8000., 44100., 96000., 192000.})
        for (int mode = 0; mode < 2; ++mode)
            for (bool listen : {false, true}) {
                tea::TeaDeEss a, b;
                a.prepare(sr, 1);
                b.prepare(sr, 1024);
                tea::DeEssParameters p;
                p.frequencyHz = 1200;
                p.thresholdDb = -32;
                p.mode = mode;
                p.listen = listen;
                a.setParameters(p);
                b.setParameters(p);
                auto warm = tone(sr * .19, sr, 2048, .6f), warmB = warm;
                run(a, warm, nullptr, 1);
                run(b, warmB, nullptr, 512);
                p.frequencyHz = float(sr * .35);
                a.setParameters(p);
                b.setParameters(p);
                auto x = tone(sr * .19, sr, 8192, .6f), y = x;
                run(a, x, nullptr, 1);
                run(b, y, nullptr, 512);
                float error = 0;
                for (std::size_t i = 0; i < x.size(); ++i)
                    error = std::max(error, std::abs(x[i] - y[i]));
                std::cout << "METRIC deess frequency automation sr=" << sr << " mode=" << mode
                          << " listen=" << listen << " partition_error=" << error << '\n';
                check(error < 1.e-6f,
                      "deess automated filter frequency is callback-partition independent");
            }
}
template <class Processor, class Parameters> void lifecycle() {
    Processor p;
    Parameters v;
    v.enabled = false;
    p.prepare(48000, 512);
    p.setParameters(v);
    auto x = tone(1234, 48000, 1024, .7f), dry = x;
    run(p, x);
    check(x == dry, "disabled module immediate identity");
    v.enabled = true;
    p.setParameters(v);
    for (double sr : {44100., 48000., 96000.}) {
        p.prepare(sr, 1);
        auto a = tone(1299, sr, 4096, 4), b = a;
        run(p, a, &b, 13);
        check(a == b, "stereo identical input remains identical");
        check(std::all_of(a.begin(), a.end(),
                          [](float z) { return std::isfinite(z) && std::abs(z) <= 32; }),
              "finite bounded variable-block processing");
        float *zero[]{a.data(), b.data()};
        p.process(zero, 2, 0);
        p.reset();
        a.assign(32, 0);
        b = a;
        run(p, a, &b, 7);
        check(rms(a) < 1e-9f, "reset clears state");
        a.assign(32, std::numeric_limits<float>::quiet_NaN());
        run(p, a, nullptr, 7);
        check(std::all_of(a.begin(), a.end(), [](float z) { return std::isfinite(z); }),
              "nonfinite input contained");
    }
}
} // namespace
int main() {
    v2MeasuredRegressions();
    v2ShelfRangeAndNeutral();
    compressor();
    compressorTiming();
    saturationAliasing();
    saturationIntegralAccuracy();
    dynamicsStress();
    controls();
    saturationStyleTransition();
    saturation();
    deesser();
    deesserFrequencyAutomation();
    saturationSettles();
    dynamicsRealtime();
    compressorAutomationPartition();
    lifecycle<tea::TeaComp, tea::CompParameters>();
    lifecycle<tea::TeaSat, tea::SatParameters>();
    lifecycle<tea::TeaDeEss, tea::DeEssParameters>();
    if (failures) {
        std::cerr << failures << " failures\n";
        return EXIT_FAILURE;
    }
    std::cout << "Dynamics signal tests passed\n";
}
