#pragma once
#include <cstddef>
#include <array>
#include <algorithm>
#include <cmath>
namespace tea {
// Prepared per engine, never initialized or allocated in the audio callback.
// Linear interpolation retains sub-ppm Hann and <2ppm ratio accuracy.
struct PitchMath {
    std::array<float, 2049> ratios{}, windows{};
    void prepare() noexcept {
        for (std::size_t i = 0; i < ratios.size(); ++i) {
            ratios[i] = float(std::exp2((-13. + 26. * i / 2048.) / 12.));
            windows[i] = float(.5 - .5 * std::cos(6.283185307179586 * i / 2048.));
        }
    }
    float ratio(float semitones) const noexcept {
        return lookup(ratios, (std::clamp(semitones, -13.f, 13.f) + 13.f) * (2048.f / 26));
    }
    float window(double phase) const noexcept {
        return lookup(windows, float(std::clamp(phase, 0., 1.) * 2048));
    }

  private:
    static float lookup(const std::array<float, 2049> &table, float x) noexcept {
        const auto i = std::min(std::size_t(x), std::size_t(2047));
        return table[i] + (table[i + 1] - table[i]) * (x - float(i));
    }
};
} // namespace tea
