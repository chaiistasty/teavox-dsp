#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <atomic>
namespace tea {
/** Offline only. Start via startThread(); inspect result after completion.
    Cancellation is cooperative; destruction cancels and joins, never call on audio thread. */
class NeuralCleanerJob final : public juce::Thread {
  public:
    NeuralCleanerJob(juce::File input, juce::File output, juce::File helper, float reductionDb = 12.0f);
    ~NeuralCleanerJob() override;
    std::atomic<double> progress{0.0};
    juce::String status() const;
    juce::File result() const;
    bool succeeded() const noexcept { return success.load(); }
    void cancel();
    void run() override;

  private:
    void setStatus(const juce::String &);
    juce::File inputFile, outputFile, helperFile, resultFile;
    float reduction;
    mutable juce::CriticalSection stateLock;
    juce::String statusText{"Ready"};
    std::atomic<bool> success{false};
};
} // namespace tea
