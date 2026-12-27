#pragma once
#include "PluginProcessor.h"
#include <memory>

class TeaVoxEditor final : public juce::AudioProcessorEditor {
  public:
    explicit TeaVoxEditor(TeaVoxProcessor &);
    ~TeaVoxEditor() override;
    void paint(juce::Graphics &) override;
    void resized() override;

  private:
    struct Interface;
    std::unique_ptr<Interface> ui;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TeaVoxEditor)
};
