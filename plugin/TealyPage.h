#pragma once
#include "PluginProcessor.h"
#include "Tealy.h"
#include "TealyVoice.h"
#include "TealyCharacter.h"

// All UI/HTTP/control edits are message-thread owned. The audio engine remains
// unaware of chat, credentials and network state.
class TealyPage final : public juce::Component, private juce::Timer {
  public:
    explicit TealyPage(TeaVoxProcessor &);
    ~TealyPage() override;
    void paint(juce::Graphics &) override;
    void resized() override;
    bool applyPlan(const tea::TealyPlan &);
    bool undoPlan();
    juce::var currentSettings() const;
    std::function<void()> onContinueOffline;
    std::function<void()> onOpenRequested;

  private:
    void ask();
    void showPlan(tea::TealyPlan);
    void setBusy(bool);
    void providerChanged();
    void showSetup(bool);
    tea::TealyProviderConfig providerConfig() const;
    void timerCallback() override;
    void visibilityChanged() override;
    void talk();
    void stopVoice();
    void setExpression(const juce::String &);
    void desktopCommand(const juce::String &);
    void renderPlan();
    juce::Rectangle<int> characterBounds() const;
    TeaVoxProcessor &processor;
    tea::TealyService service;
    tea::TealyVoice voice;
    std::unique_ptr<tea::TealyCharacter> avatar;
    std::unique_ptr<tea::TealyDesktopPet> pet;
    juce::String expression{"idle"};
    tea::TealyPlan pending;
    std::vector<tea::TealyChange> undo;
    juce::String context, previousPrompt;
    juce::TextEditor prompt, details, key, model, endpoint;
    juce::ComboBox mode, provider, voiceChoice;
    juce::TextButton textMode{"Text"}, voiceMode{"Voice"}, desktopButton{"Desktop pet"},
        showChanges{"Show adjustments"};
    juce::ToggleButton research{"Research the web"}, speakReplies{"Speak replies"};
    juce::TextButton talkButton{"Talk to Tealy"}, stopVoiceButton{"Stop"};
    juce::TextButton askButton{"Ask Tealy"}, cancelButton{"Cancel"}, applyButton{"Apply changes"},
        undoButton{"Undo"}, connection{"Connection"};
    juce::Label status, privacy, keyLabel, modelLabel, providerLabel, endpointLabel, welcomeTitle,
        setupGuide, setupNote;
    juce::TextButton useAI{"Use online AI"}, skipSetup{"Continue offline"};
    juce::HyperlinkButton getKey;
    std::array<juce::HyperlinkButton, 3> links;
    bool connectionVisible = false, voiceModeActive = false, changesVisible = false;
    double requestStarted = 0;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TealyPage)
};
