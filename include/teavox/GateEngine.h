#pragma once
#include <array>
#include <vector>

namespace tea {
struct GateParameters {
    bool enabled = true;
    float thresholdDb = -40.0f, hysteresisDb = 6.0f, rangeDb = 80.0f, ratio = 8.0f;
    float attackMs = 1.0f, holdMs = 60.0f, releaseMs = 120.0f, kneeDb = 3.0f;
    float lookaheadMs = 3.0f, highpassHz = 80.0f, lowpassHz = 12000.0f;
    int detector = 0;
    float stereoLink = 1.0f, sidechainGainDb = 0.0f;
    bool adaptive = false;
    float noiseMarginDb = 12.0f;
    bool learn = false, listen = false;
    float mix = 1.0f, outputDb = 0.0f;
};

// Single audio-thread owner. prepare() may allocate; all other calls never do.
// Supply the external key only when selected; missing/empty key uses main input.
class GateEngine {
  public:
    void prepare(double sampleRate, int maximumBlockSize);
    void setParameters(const GateParameters &) noexcept;
    void reset() noexcept;
    void process(float *const *channels, int channelCount, int samples,
                 const float *const *sidechain = nullptr, int sidechainChannels = 0) noexcept;
    int latencySamples() const noexcept { return latency_; }
    float inputDb() const noexcept { return inputDb_; }
    float detectorDb() const noexcept { return detectorDb_; }
    float reductionDb() const noexcept { return reductionDb_; }
    float noiseFloorDb() const noexcept { return noiseDb_; }
    float effectiveThresholdDb() const noexcept { return thresholdDb_; }
    bool isOpen() const noexcept { return open_[0] || open_[1]; }

  private:
    GateParameters p_;
    double rate_ = 48000.0;
    int latency_ = 0, size_ = 0, write_ = 0, lookahead_ = 0, holdSamples_ = 0;
    std::array<std::vector<float>, 2> audio_, levels_, filtered_;
    std::array<float, 2> hpX_{}, hpY_{}, lpY_{}, rms_{}, peak_{}, gainDb_{};
    std::array<float, 2> convertedDb_{}, convertedGain_{{1, 1}}, gainLinear_{{1, 1}};
    std::array<int, 2> hold_{};
    std::array<bool, 2> open_{};
    float hp_ = 0.0f, lp_ = 1.0f, rmsCoeff_ = 0.0f, peakDecay_ = 0.0f;
    float attack_ = 0.0f, release_ = 0.0f, keyGain_ = 1.0f;
    float fadeStep_ = 1.0f, enabledBlend_ = 1.0f, listenBlend_ = 0.0f, mix_ = 1.0f, outputGain_ = 1.0f;
    float outputTarget_ = 1.0f, noiseLearn_ = 0.0f, noiseRise_ = 0.0f, noiseFall_ = 0.0f;
    float inputDb_ = -120.0f, detectorDb_ = -120.0f, reductionDb_ = 0.0f;
    float noiseDb_ = -70.0f, thresholdDb_ = -40.0f;
};
} // namespace tea
