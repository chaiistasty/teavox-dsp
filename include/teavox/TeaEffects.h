#pragma once
#include <array>
#include <vector>
#include <cstddef>
namespace tea {
struct VerbParameters {
    bool enabled = false;
    float size = .6f, decaySeconds = 2.4f, predelayMs = 25, dampingHz = 6500, lowcutHz = 150, width = 1,
          duck = .2f, mix = .18f;
    float spectralDuck = 0;
    bool tailEq = false;
    float tailLowcutHz = 150, tailHighcutHz = 8000, tailBellHz = 2500, tailBellGainDb = 0,
          tailBellQ = .7071f;
    std::array<float, 3> widthBands{{1, 1, 1}};
};
struct DelayParameters {
    bool enabled = false;
    float timeMs = 375, feedback = .35f, mix = .2f;
    int mode = 1;
    float lowcutHz = 180, highcutHz = 6500, duck = .25f;
    bool sync = false;
    int division = 3;
    float tempoBpm = 120;
    bool throwEnabled = false;
    int throwBars = 1;
    std::array<float, 16> throwSteps{{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1}};
};
struct DriveParameters {
    bool enabled = false;
    float driveDb = 8, toneHz = 6000, bias = 0, outputDb = -6, mix = .35f;
    int style = 0;
};
// Fixed logical invalidation makes reset constant-time. Storage changes only
// during prepare. Read distance is fractional and measured in samples.
struct EffectDelayLine {
    std::vector<float> samples;
    std::size_t index = 0, valid = 0;
    void prepare(std::size_t capacity);
    void reset() noexcept { index = valid = 0; }
    float read(float distance) const noexcept;
    void push(float value) noexcept;
};
// Complementary one-pole bands sum to the original sample. The controls only
// alter the wet return, so vocal dry routing and plugin latency stay unchanged.
struct EffectBandSplit {
    float low = 0, upper = 0;
    std::array<float, 3> process(float x, float lowK, float highK) noexcept;
};
struct EffectBiquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    std::array<float, 2> z1{}, z2{};
    float process(float x, int channel) noexcept;
    void reset() noexcept {
        z1 = {};
        z2 = {};
    }
    void set(float hz, float q, float db, int type, double sr) noexcept;
};
class TeaVerb {
  public:
    void prepare(double, int);
    void reset();
    void setParameters(const VerbParameters &);
    void process(float *const *, int, int, const float *const *detector = nullptr);
    // Audio-thread snapshots; the processor publishes these through atomics.
    std::array<float, 3> spectralReductionDb() const noexcept { return spectralReduction_; }
    std::array<float, 2> wetStereoRms() const noexcept { return wetRms_; }

  private:
    std::array<EffectDelayLine, 8> line_;
    std::array<EffectDelayLine, 2> predelay_;
    struct DiffusionLine : EffectDelayLine {
        void prepare(double rate, float seconds);
        float read() const noexcept;
        std::size_t offset = 0;
        float distance = 0;
        std::array<float, 4> weights{};
    };
    std::array<std::array<DiffusionLine, 4>, 2> diffusion_;
    std::array<float, 8> damp_{}, oscSin_{}, oscCos_{}, oscStepSin_{}, oscStepCos_{};
    std::array<float, 2> highpass_{}, inputDamp_{};
    std::array<EffectBandSplit, 2> wetSplit_{}, detectorSplit_{};
    std::array<float, 3> spectralEnvelope_{}, spectralReduction_{};
    std::array<float, 2> wetRms_{};
    std::array<EffectBiquad, 3> tailEq_{};
    float tailEqBlend_ = 0;
    bool spatialParametersValid_ = false;
    std::array<float, 8> length_{}, feedback_{}, previousLength_{}, previousFeedback_{};
    float sizeFade_ = 1, sizeStep_ = 1;
    float dampingK_ = 0, lowcutK_ = 0;
    int controlLeft_ = 0;
    bool coefficientsValid_ = false;
    VerbParameters target_{}, current_{};
    double sr_ = 48000;
    float smoothing_ = 0, active_ = 0, envelope_ = 0;
    bool first_ = true, cleared_ = true;
    void clearHistory();
};
class TeaDelay {
  public:
    void prepare(double, int);
    void reset();
    void setParameters(const DelayParameters &);
    void process(float *const *, int, int);
    void syncTransport(double beat) noexcept;
    int throwStep() const noexcept;
    float duckReductionDb() const noexcept { return duckReduction_; }

  private:
    std::array<EffectDelayLine, 2> line_;
    std::array<float, 2> low_{}, high_{};
    DelayParameters target_{}, current_{};
    double sr_ = 48000;
    float smoothing_ = 0, active_ = 0, envelope_ = 0, delay_ = 1, oldDelay_ = 1, nextDelay_ = 1,
          timeFade_ = 1;
    float ping_ = 1, tape_ = 0, tapePhase_ = 0, throwSend_ = 1, duckReduction_ = 0, lowK_ = 0,
          highK_ = 0;
    double throwBeat_ = 0;
    bool first_ = true, cleared_ = true;
    void clearHistory();
    float requestedTime() const;
};
struct SaturationCurves;
class TeaDrive {
  public:
    void prepare(double, int);
    void reset();
    void setParameters(const DriveParameters &);
    void process(float *const *, int, int);

  private:
    struct State {
        float previous = 0, residual = 0, low = 0, dcIn = 0, dcOut = 0;
        bool valid = false;
    };
    std::array<State, 2> state_{};
    DriveParameters target_{}, current_{};
    const SaturationCurves *curves_ = nullptr;
    double sr_ = 48000;
    float smoothing_ = 0, active_ = 0, styleFade_ = 1, driveGain_ = 1, outputGain_ = 1, toneK_ = 0,
          centre_ = 0, nextCentre_ = 0;
    bool coefficientsValid_ = false;
    int style_ = 0, nextStyle_ = 0;
    bool first_ = true, cleared_ = true;
};
} // namespace tea
