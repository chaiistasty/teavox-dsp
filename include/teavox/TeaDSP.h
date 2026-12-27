#pragma once
#include <array>
namespace tea {
struct CompParameters {
    bool enabled = true;
    float thresholdDb = -18, ratio = 4, attackMs = 10, releaseMs = 100;
    int knee = 1;
    float makeupDb = 0, mix = 1;
    bool feedback = false;
    int thrust = 0;
    float link = 1;
};
struct SatBandParameters {
    float driveDb = 0, mix = 1, levelDb = 0;
    int style = 0;
};
struct SatParameters {
    bool enabled = true;
    int bands = 1;
    std::array<float, 5> crossovers{{60, 250, 1000, 4000, 10000}};
    float masterDriveDb = 0, mix = 1;
    std::array<SatBandParameters, 6> band{};
};
struct DeEssParameters {
    bool enabled = true;
    float frequencyHz = 6000, thresholdDb = -24, rangeDb = 12;
    int mode = 0, filter = 0;
    bool listen = false;
    float ratio = 6, attackMs = 1, releaseMs = 60;
};
// Fixed storage supports mono/stereo and up to eight discrete channels.
class TeaComp {
  public:
    void prepare(double sampleRate, int maximumBlockSize);
    void reset();
    void setParameters(const CompParameters &);
    void process(float *const *, int channels, int samples);
    float gainReductionDb() const noexcept { return reduction_; }

  private:
    struct State {
        float previous = 0, low = 0, thrustLow = 0, gr = 0;
    };
    std::array<State, 8> state_{};
    CompParameters target_{}, current_{};
    double sr_ = 48000;
    float smoothing_ = 0.01f, reduction_ = 0;
    bool first_ = true;
    float attack_ = 0, release_ = 0, lowK_ = 0, highK_ = 0, makeupDb_ = 0, makeupGain_ = 1;
};
struct SaturationCurves;
class TeaSat {
  public:
    void prepare(double sampleRate, int maximumBlockSize);
    void reset();
    void setParameters(const SatParameters &);
    void process(float *const *, int channels, int samples);

  private:
    // The inactive path is evaluated only during a band-count change.
    struct Path {
        void prepare(double, int);
        void reset();
        void setParameters(const SatParameters &);
        void process(float *const *, int, int);
        struct State {
            std::array<float, 5> low{};
            std::array<float, 6> previous{};
            std::array<bool, 6> valid{};
            float dcIn = 0, dcOut = 0;
        };
        std::array<State, 8> state_{};
        SatParameters target_{}, current_{};
        // Completed styles use one curve; only a 6 ms transition evaluates a second.
        std::array<int, 6> style_{}, nextStyle_{};
        std::array<float, 6> styleFade_{{1, 1, 1, 1, 1, 1}};
        std::array<float, 5> splitK_{};
        std::array<float, 6> drive_{}, blend_{}, level_{};
        bool coefficientsValid_ = false;
        const SaturationCurves *curves_ = nullptr;
        double sr_ = 48000;
        float smoothing_ = 0.01f, styleStep_ = 1.f / 288;
        bool first_ = true;
    };
    Path active_, previous_;
    SatParameters requested_{};
    int fadeSamples_ = 1, remaining_ = 0;
    bool pending_ = false;
    static constexpr int slice = 64;
    std::array<std::array<float, slice>, 8> scratch_{};
};
class TeaDeEss {
  public:
    void prepare(double sampleRate, int maximumBlockSize);
    void reset();
    void setParameters(const DeEssParameters &);
    void process(float *const *, int channels, int samples);
    float gainReductionDb() const noexcept { return reduction_; }

  private:
    struct Filter {
        float z1 = 0, z2 = 0;
    };
    struct State {
        Filter high{}, band{};
        float splitLow = 0, splitSecond = 0, envelope = 0;
    };
    std::array<State, 8> state_{};
    DeEssParameters target_{}, current_{};
    double sr_ = 48000;
    float smoothing_ = 0.01f, reduction_ = 0, gr_ = 0;
    bool first_ = true;
    float attack_ = 0, release_ = 0, filterFrequency_ = -1, splitG_ = 0;
    float selectorStep_ = 0, monitor_ = 0, wide_ = 0, bandpass_ = 0;
    std::array<std::array<float, 5>, 2> filterCoefficients_{};
};
} // namespace tea
