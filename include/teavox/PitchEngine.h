#pragma once
#include <cstdint>
#include <array>
#include <memory>
#include "PitchMath.h"
namespace tea {
struct PitchParameters {
    bool enabled = true;
    bool analyseWhenBypassed = false; // UI-only pitch metering; never enables correction.
    int key = 0, scale = 0;
    std::uint16_t customMask = 0x0fff;
    float retuneMs = 30, amount = 1, humanize = 0.2f, tracking = 0.5f;
    float transposeSemitones = 0, vibratoCents = 0, vibratoRateHz = 5;
    float midiTargetMidi = -1; // Negative: scale targeting; 0..127: explicit note.
};
class PitchEngine {
  public:
    void prepare(double sampleRate, int maxBlockSize);
    void setParameters(const PitchParameters &);
    void process(float *const *channels, int numChannels, int numSamples);
    void reset();
    int latencySamples() const { return latency_; }
    float detectedMidi() const { return detected_; }
    float targetMidi() const { return target_; }
    float confidence() const { return confidence_; }

  private:
    PitchMath maths_;
    static constexpr int ringSize = 32768, historySize = 640;
    std::array<std::array<float, ringSize>, 2> delay_{};
    std::array<std::array<float, historySize>, 2> history_{};
    std::array<float, historySize> analysis_{};
    std::array<float, 512> difference_{};
    std::array<float, ringSize> correctionHistory_{};
    std::array<std::uint8_t, ringSize> voiceHistory_{};
    // Pitch-synchronous overlap/add keeps the vocal envelope in ordinary
    // correction. Fixed rings; grains are written ahead within existing latency.
    static constexpr int synthesisSize = 32768; // Includes a full future grain at 384 kHz.
    struct SynthesisStorage {
        std::array<float, ringSize> pitchHistory{};
        std::array<std::array<float, synthesisSize>, 2> audio{};
        std::array<float, synthesisSize> weight{};
    };
    std::unique_ptr<SynthesisStorage> synthesis_; // Allocated only in prepare().
    double synthesisCountdown_ = 0, lastMark_ = -1;
    float synthesisCorrection_ = 0, synthesisBlend_ = 0;
    int supportedSamples_ = 0, handoffSamples_ = 1;
    float handoffScale_ = 1;
    std::int64_t sampleTime_ = 0, lastPitchTime_ = -1;
    float lastPitch_ = -1, confidence_ = 0;
    PitchParameters parameters_{};
    double sampleRate_ = 48000, phase_ = 0.5, vibratoPhase_ = 0;
    bool rateSupported_ = true;
    int decimationFactor_ = 4, analysisInterval_ = 256, latency_ = 2048;
    float detected_ = -1, target_ = -1, correction_ = 0;
    float period_ = 480, grainLength_ = 960, wet_ = 0;
    float filterCoefficient_ = 0;
    std::array<float, 2> lowpass1_{}, lowpass2_{};
    int detectedChannel_ = 0, lastMarkChannel_ = 0;
    float retuneCoefficient_ = 0, smoothCoefficient_ = 0;
    int write_ = 0, historyWrite_ = 0, decimation_ = 0, analysisCountdown_ = 256, historyCount_ = 0;
    void analyse(int channels);
    float correctionFor(float pitch) const;
    float nearestNote(float midi) const;
    float readDelay(int channel, float delay) const;
    void synthesize(int channels);
};
} // namespace tea
