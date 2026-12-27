#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace tea {
enum class NeuralVoice { warm, bright };
inline int neuralSpeakerId(NeuralVoice voice) noexcept {
    return voice == NeuralVoice::bright ? 0 : 5;
}
inline float neuralMouthLevel(const float *samples, std::size_t count) noexcept {
    if (!samples || count == 0)
        return 0;
    double energy = 0;
    for (std::size_t i = 0; i < count; ++i)
        if (std::isfinite(samples[i]))
            energy += double(samples[i]) * samples[i];
    const auto rms = float(std::sqrt(energy / double(count)));
    return std::clamp((rms - .003f) * 8.f, 0.f, 1.f);
}
} // namespace tea
