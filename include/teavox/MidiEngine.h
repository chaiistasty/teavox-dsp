#pragma once
#include "PitchEngine.h"
#include <array>
#include <cstdint>
namespace tea {
struct MidiParameters {
    bool pitchEnabled = true;
    int key = 0, scale = 0, transpose = 0, minMidi = 36, maxMidi = 96;
    std::uint16_t customMask = 0x0fff;
    float thresholdDb = -40, confidence = 0.75f, attackMs = 15, releaseMs = 80;
    float hysteresisCents = 25, velocitySensitivity = 0.7f, bendRange = 2;
    // 0: fast articulation; 100: strongest sustained-note evidence. Onset attack
    // remains independent so increasing stability does not delay the first note.
    float stability = 65;
    int bendMode = 1, pitchChannel = 1, triggerChannel = 10;
    bool chordEnabled = false;
    int chordType = 0, chordInversion = 0, chordChannel = 1, chordOctave = 4, chordTranspose = 0;
    bool chordIncludeRoot = true, chordFollowOctave = true, chordBend = true;
    bool triggerDynamic = true;
    std::array<float, 4> ccInputMin{{0, 0, 0, 0}}, ccInputMax{{1, 1, 1, 1}};
    std::array<int, 4> ccOutputMin{{0, 0, 0, 0}}, ccOutputMax{{127, 127, 127, 127}};
    std::array<int, 4> ccNumbers{{1, 11, 74, 71}};
    bool ccEnabled = false;
    std::array<bool, 5> triggerEnabled{{false, false, false, false, false}};
    std::array<int, 5> triggerNotes{{36, 38, 42, 46, 49}};
    float triggerThreshold = 0.5f, triggerRetriggerMs = 120, triggerGateMs = 60, ccRateHz = 30;
};
struct MidiEvent {
    int offset = 0;
    std::uint8_t status = 0, data1 = 0, data2 = 0;
};
struct MidiEventBuffer {
    std::array<MidiEvent, 512> events{};
    int count = 0;
    bool overflow = false;
    void clear() noexcept {
        count = 0;
        overflow = false;
    }
};
struct TrainingState {
    std::array<std::array<float, 8>, 5> prototypes{};
    std::array<std::uint32_t, 5> examples{};
};
// All methods belong to the audio thread. Transfer UI commands at block boundaries.
class MidiEngine {
  public:
    void prepare(double sampleRate, int maxBlockSize);
    void reset(MidiEventBuffer *pending = nullptr);
    void setParameters(const MidiParameters &);
    void process(const float *const *input, int channels, int samples, MidiEventBuffer &output);
    void panic(MidiEventBuffer &);
    void startTraining(int index);
    void stopTraining() noexcept { training_ = -1; }
    int trainingIndex() const noexcept { return training_; }
    TrainingState trainingState() const noexcept { return trainingState_; }
    void setTrainingState(const TrainingState &);
    void startCalibration() noexcept;
    void stopCalibration() noexcept;
    float pitchMidi() const noexcept { return pitch_.detectedMidi(); }
    float confidence() const noexcept { return pitch_.confidence(); }
    float levelDb() const noexcept { return levelDb_; }
    float noiseFloor() const noexcept { return noiseFloor_; }
    float recommendedThresholdDb() const noexcept;
    std::array<float, 4> ccValues() const noexcept { return cc_; }
    int lastTrigger() const noexcept { return lastTrigger_; }

  private:
    PitchEngine pitch_;
    MidiParameters p_{};
    TrainingState trainingState_{};
    MidiEventBuffer pending_{};
    double sr_ = 48000;
    bool supported_ = true, recover_ = false, calibrating_ = false, bendConfigurationDirty_ = true;
    float levelDb_ = -120, noiseFloor_ = -80, envelope_ = 0, previousWindowRms_ = 0;
    float dcInput_ = 0, dcOutput_ = 0, dcPole_ = 0;
    float calPower_ = 0;
    std::uint64_t calSamples_ = 0, time_ = 0;
    int tick_ = 0, ccCountdown_ = 0, candidate_ = -1, candidateTicks_ = 0, unvoicedTicks_ = 0;
    int activeRoot_ = -1, activeChannel_ = 1, training_ = -1, lastTrigger_ = -1;
    std::array<int, 8> held_{{-1, -1, -1, -1, -1, -1, -1, -1}}, heldChannels_{{1, 1, 1, 1, 1, 1, 1, 1}};
    std::array<int, 16> lastBends_{{8192, 8192, 8192, 8192, 8192, 8192, 8192, 8192, 8192, 8192, 8192,
                                    8192, 8192, 8192, 8192, 8192}};
    int heldCount_ = 0;
    std::array<int, 5> triggerHeld_{{-1, -1, -1, -1, -1}}, triggerChannels_{{10, 10, 10, 10, 10}};
    std::array<std::uint64_t, 5> triggerOff_{}, triggerLast_{};
    std::array<float, 4> cc_{};
    std::array<int, 4> sentCC_{{-1, -1, -1, -1}};
    std::array<float, 512> samples_{}, window_{};
    std::array<float, 32> spectralCoefficients_{};
    std::array<std::array<float, 3>, 32> vowelWeights_{};
    int sampleWrite_ = 0, spectralCountdown_ = 128, onsetDelay_ = -1, spectralFactor_ = 1,
        spectralDecimation_ = 0;
    float spectralAccumulator_ = 0;
    double spectralEnergy_ = 0;
    bool spectralEnabled_ = false;
    float thresholdAmplitude_ = .01f;
    std::array<int, 128> allowedBelow_{}, allowedAbove_{};
    std::array<float, 5> pitchHistory_{};
    int pitchHistoryCount_ = 0, pitchHistoryWrite_ = 0, pitchHistoryCountdown_ = 0,
        pitchFrameSamples_ = 256;
    float stablePitch_ = -1;
    std::uint64_t lastOnset_ = 0;
    void emit(MidiEventBuffer &, int, int, int, int);
    void control(MidiEventBuffer &, int);
    void spectral(MidiEventBuffer &, int);
    void releasePitch(MidiEventBuffer &, int);
    void configureBend(MidiEventBuffer &, int);
    int snap(float) const;
    void clearPitchEvidence() noexcept;
    std::array<int, 4> voicing(int, int &) const;
};
} // namespace tea
