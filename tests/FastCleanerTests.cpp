#include "FastCleaner.h"
#include <vector>
#include <cmath>
#include <iostream>
#include <cstdlib>
#include <algorithm>
namespace {
int failures = 0;
void check(bool ok, const char *s) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL " << s << '\n';
    }
}
double rms(const std::vector<float> &x, int first, int last) {
    double s = 0;
    for (int i = first; i < last; ++i)
        s += double(x[i]) * x[i];
    return std::sqrt(s / (last - first));
}
void run(tea::FastCleaner &e, std::vector<float> &l, std::vector<float> &r, int block) {
    for (int i = 0; i < int(l.size()); i += block) {
        float *p[] = {l.data() + i, r.data() + i};
        e.process(p, 2, std::min(block, int(l.size()) - i));
    }
}
} // namespace
int main() {
    for (double sr : {8000., 44100., 48000., 96000., 192000.}) {
        int n = int(sr * 3);
        std::vector<float> x(n), r(n);
        for (int i = 0; i < n; ++i) {
            float noise = .001f * std::sin(float(6.283185307179586 * 1837 * i / sr));
            x[i] = noise + (i >= int(sr) && i < int(sr * 1.7)
                                ? .18f * std::sin(float(6.283185307179586 * 233 * i / sr))
                                : 0);
            r[i] = x[i] * .3f;
        }
        auto original = x, originalR = r;
        tea::FastCleaner e;
        e.prepare(sr);
        run(e, x, r, 73);
        check(x == original && r == originalR, "disabled exact identity");
        e.reset();
        e.setParameters(true, 30, -36);
        run(e, x, r, 73);
        check(rms(x, int(sr * .7), int(sr * .95)) < rms(original, int(sr * .7), int(sr * .95)) * .06,
              "quiet pause attenuated >=24dB");
        check(rms(x, int(sr * 1.02), int(sr * 1.65)) >
                  rms(original, int(sr * 1.02), int(sr * 1.65)) * .98,
              "sustained vocal retained");
        check(rms(x, int(sr * 2.5), int(sr * 2.9)) < rms(original, int(sr * 2.5), int(sr * 2.9)) * .06,
              "noise returns to floor after release");
        float stereoError = 0;
        for (int i = 0; i < n; ++i) {
            check(std::isfinite(x[i]), "finite output");
            stereoError = std::max(stereoError, std::abs(r[i] - x[i] * .3f));
        }
        check(stereoError < 1e-7, "linked stereo gain");
        auto a = original, b = originalR;
        e.reset();
        run(e, a, b, 1);
        auto c = original, d = originalR;
        e.reset();
        run(e, c, d, 512);
        check(a == c && b == d, "sample-clock independent of host block size");
        e.setParameters(false, 30, -36);
        for (int i = 0; i < int(sr * .1); ++i) {
            float l = .1f, rr = .2f;
            float *ptr[] = {&l, &rr};
            e.process(ptr, 2, 1);
        }
        float v = .1f;
        float *ptr[] = {&v};
        e.process(ptr, 1, 1);
        check(std::abs(v - .1f) < 1e-7, "disable smoothly returns to dry");
    }
    {
        const int n = 48000 * 5;
        std::vector<float> l(n), r(n);
        for (int i = 0; i < n; ++i)
            l[i] = r[i] =
                (i > 24000 ? .005f * std::sin(float(6.283185307179586 * 220 * i / 48000)) : 0.f) +
                .0001f * std::sin(float(6.283185307179586 * 1801 * i / 48000));
        auto original = l;
        tea::FastCleaner e;
        e.prepare(48000);
        e.setParameters(true, 30, -52);
        run(e, l, r, 128);
        check(rms(l, 48000 * 4, 48000 * 5) > rms(original, 48000 * 4, 48000 * 5) * .95,
              "quiet sustained singing never becomes learned noise");
    }
    if (failures)
        return EXIT_FAILURE;
    std::cout << "Fast cleaner tests passed: five rates, bypass, phrase preservation, noise "
                 "attenuation, stereo, block invariance, disable\n";
}
