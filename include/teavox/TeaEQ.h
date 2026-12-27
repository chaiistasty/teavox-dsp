#pragma once
#include <array>
namespace tea {
struct EqBandParameters {
    float frequencyHz = 1000, gainDb = 0, q = 0.7071f;
    int type = 0; // Bell, Low shelf, High shelf, High-pass, Low-pass, Notch, Off.
};
struct EqParameters {
    bool enabled = false;
    std::array<EqBandParameters, 7> band{{{80, 0, 0.7071f, 0},
                                          {200, 0, 0.7071f, 0},
                                          {500, 0, 0.7071f, 0},
                                          {1200, 0, 0.7071f, 0},
                                          {3000, 0, 0.7071f, 0},
                                          {7000, 0, 0.7071f, 0},
                                          {14000, 0, 0.7071f, 0}}};
};
class TeaEQ {
  public:
    void prepare(double sampleRate, int maxBlockSize);
    void reset();
    void setParameters(const EqParameters &);
    void process(float *const *channels, int numChannels, int numSamples);
    static float magnitudeAt(const EqParameters &, double sampleRate, double frequencyHz) noexcept;

  private:
    struct Coefficients {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    };
    // Trapezoidal integrator states remain meaningful when cutoff/Q move.
    struct State {
        double z1 = 0, z2 = 0;
    };
    struct IntegratorCoefficients {
        double g = 0, k = 1.4142135623730951, m0 = 1, m1 = 0, m2 = 0, inverse = 1;
    };
    static Coefficients coefficients(const EqBandParameters &, double sampleRate) noexcept;
    static IntegratorCoefficients integratorCoefficients(const EqBandParameters &,
                                                         double sampleRate) noexcept;
    void updateCoefficients();
    EqParameters parameters_{};
    std::array<IntegratorCoefficients, 7> current_{}, target_{};
    std::array<std::array<State, 7>, 2> state_{};
    double sampleRate_ = 48000, smoothing_ = 0;
    float wet_ = 0, wetStep_ = 0;
    bool coefficientsMoving_ = true;
};
} // namespace tea
