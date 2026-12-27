// Run the same bypassed analysis as examples/probe.cpp, preserving the inputs
// separately because PitchEngine writes its output back into the block.
#include <teavox/PitchEngine.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace {
tea::PitchEngine pitch;
std::array<float, 96000> left{}, right{};
}
#define EXPORT_AS(name) __attribute__((export_name(#name)))
extern "C" {
EXPORT_AS(probe)
int probe(int rate, int block, int frequency, int routing) {
    if ((rate != 44100 && rate != 48000 && rate != 96000) ||
        block < 1 || block > 1024 || frequency < 80 || frequency > 880 ||
        routing < 0 || routing > 4)
        return 0;
    pitch.prepare(rate, block);
    tea::PitchParameters p;
    p.enabled = false;
    p.analyseWhenBypassed = true;
    pitch.setParameters(p);
    for (int i = 0; i < rate; ++i) {
        float sample = 0.25f * std::sin(6.283185307179586 * frequency * i / rate);
        left[i] = routing == 0 || routing == 4 ? 0.f : sample;
        right[i] = routing == 1 || routing == 4 ? 0.f : (routing == 3 ? -sample : sample);
    }
    std::array<float, 1024> a{}, b{};
    float *channels[]{a.data(), b.data()};
    for (int start = 0; start < rate; start += block) {
        int n = std::min(block, rate - start);
        std::copy_n(left.data() + start, n, a.data());
        std::copy_n(right.data() + start, n, b.data());
        pitch.process(channels, 2, n);
    }
    return 1;
}
EXPORT_AS(note) float note() { return pitch.detectedMidi(); }
EXPORT_AS(confidence) float confidence() { return pitch.confidence(); }
EXPORT_AS(latency) int latency() { return pitch.latencySamples(); }
EXPORT_AS(input) float *input(int channel) { return channel ? right.data() : left.data(); }
}
