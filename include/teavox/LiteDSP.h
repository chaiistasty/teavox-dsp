#pragma once
#include <array>
#include <vector>

namespace teal {
struct Settings {
    bool bypass = false, tune = true, compressor = true, delay = false, reverb = true;
    int key = 0, scale = 0;
    float amount = .7f, speedMs = 60, compression = .35f, outputDb = 0;
    float delayMs = 300, feedback = .25f, delayMix = .15f, room = .45f, reverbMix = .12f;
};
// Storage is allocated only by prepare(). Parameter updates and process() never allocate.
class Chain {
  public:
    void prepare(double sampleRate);
    void reset() noexcept;
    void set(const Settings &) noexcept;
    void process(float *const *channels, int channelCount, int sampleCount) noexcept;
    static int latencyFor(double sampleRate) noexcept;
    int latency() const noexcept { return latency_; }

  private:
    struct Line {
        std::vector<float> samples;
        int index = 0, valid = 0;
        void prepare(int size);
        void reset() noexcept { index = valid = 0; }
        float read(float distance) const noexcept;
        void push(float sample) noexcept;
    };
    std::array<Line, 2> pitch_, echo_;
    std::array<Line, 4> comb_;
    std::array<int, 4> combLength_{};
    std::array<float, 4> damp_{};
    std::array<float, 2> echoLow_{};
    std::array<float, 256> history_{}, analysis_{};
    std::array<float, 128> difference_{};
    Settings target_{};
    double sr_ = 48000, phase_ = .5;
    int latency_ = 2048, decimationFactor_ = 8, decimation_ = 0, historyIndex_ = 0, historyCount_ = 0,
        analyseLeft_ = 72, controlLeft_ = 0;
    float filter_ = 0, filter2_ = 0, filterK_ = 0, smooth_ = 0, retune_ = 0, correction_ = 0,
          wantedCorrection_ = 0, grain_ = 480;
    float tuneWet_ = 0, compWet_ = 0, delayWet_ = 0, verbWet_ = 0, bypassWet_ = 0;
    float amount_ = 0, compression_ = 0, output_ = 1, delaySamples_ = 14400, feedback_ = .25f,
          room_ = .45f;
    float envelope_ = 0, compGain_ = 1, wantedCompGain_ = 1, attack_ = 0, release_ = 0;
    bool voiced_ = false, first_ = true, bypassCleared_ = false;
    void analyse() noexcept;
    float nearest(float midi) const noexcept;
};
} // namespace teal
