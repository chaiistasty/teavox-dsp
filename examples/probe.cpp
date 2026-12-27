// A deterministic pitch check with signal in the right channel only.
#include <teavox/PitchEngine.h>
#include <array>
#include <cmath>
#include <iostream>
#include <memory>

int main() {
    constexpr int rate = 48000, block = 127;
    auto pitch = std::make_unique<tea::PitchEngine>();
    pitch->prepare(rate, block);
    tea::PitchParameters params;
    params.enabled = false;
    params.analyseWhenBypassed = true;
    pitch->setParameters(params);

    std::array<float, block> left{}, right{};
    float *stereo[]{left.data(), right.data()};
    for (int start = 0; start < rate; start += block) {
        const int n = std::min(block, rate - start);
        left.fill(0);
        for (int i = 0; i < n; ++i)
            right[i] = 0.25f * std::sin(6.283185307179586 * 220 * (start + i) / rate);
        pitch->process(stereo, 2, n);
    }
    const float note = pitch->detectedMidi();
    std::cout << "Right channel, 220 Hz at " << rate << " Hz\n"
              << "MIDI " << note << " | confidence " << pitch->confidence() << " | latency "
              << pitch->latencySamples() << " samples\n";
    return std::abs(note - 57.0f) < 0.1f ? 0 : 1;
}
