#pragma once
#include <algorithm>
#include <cmath>
namespace tea {
// Linked, zero-latency pause expander. A stable user threshold cannot learn a
// sustained quiet note as noise. Conventional DSP, independent of neural cleanup.
class FastCleaner {
  public:
    void prepare(double sampleRate) noexcept {
        rate = std::isfinite(sampleRate) ? std::clamp(sampleRate, 8000., 384000.) : 48000.;
        holdLength = int(rate * .065);
        envelopeAttack = std::exp(-1. / (rate * .0002));
        envelopeRelease = std::exp(-1. / (rate * .012));
        gainAttack = std::exp(-1. / (rate * .0002));
        gainRelease = std::exp(-1. / (rate * .08));
        reset();
    }
    void reset() noexcept {
        hold = 0;
        envelope = 0;
        gain = 1;
        open = false;
    }
    void setParameters(bool active, float reductionDb, float thresholdDb) noexcept {
        enabled = active;
        reduction = std::isfinite(reductionDb) ? std::clamp(reductionDb, 0.f, 48.f) : 24.f;
        const float db = std::isfinite(thresholdDb) ? std::clamp(thresholdDb, -70.f, -20.f) : -52.f;
        floorGain = std::pow(10., -reduction / 20.);
        threshold = std::pow(10., db / 20.);
    }
    void process(float *const *samples, int channels, int count) noexcept {
        if (!samples || channels < 1 || count <= 0)
            return;
        channels = std::min(channels, 2);
        for (int i = 0; i < count; ++i) {
            double peak = 0;
            for (int c = 0; c < channels; ++c)
                peak = std::max(peak, double(std::abs(samples[c][i])));
            if (!std::isfinite(peak))
                peak = 0;
            const double ec = peak > envelope ? envelopeAttack : envelopeRelease;
            envelope = peak + (envelope - peak) * ec;
            if (envelope > threshold) {
                open = true;
                hold = holdLength;
            } else if (open) {
                if (envelope > threshold * .6)
                    hold = holdLength;
                else if (hold > 0)
                    --hold;
                else
                    open = false;
            }
            const double target = enabled && !open ? floorGain : 1.;
            const double gc = target > gain ? gainAttack : gainRelease;
            gain = target + (gain - target) * gc;
            if (std::abs(gain - target) < 1e-12)
                gain = target;
            if (gain != 1.)
                for (int c = 0; c < channels; ++c)
                    samples[c][i] *= float(gain);
        }
    }
    float reductionDb() const noexcept { return float(-20 * std::log10(std::max(1e-12, gain))); }

  private:
    double threshold = .00251188643, floorGain = .063095734448, rate = 48000;
    double envelopeAttack = 0, envelopeRelease = 0, gainAttack = 0, gainRelease = 0, envelope = 0,
           gain = 1;
    int holdLength = 3120, hold = 0;
    float reduction = 24;
    bool enabled = false, open = false;
};
} // namespace tea
