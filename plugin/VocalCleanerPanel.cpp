#include "VocalCleanerPanel.h"
#include "PluginProcessor.h"
#include <array>

#if JUCE_MAC || JUCE_LINUX
#include <dlfcn.h>
#elif defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#endif
namespace {
const juce::Colour bg{0xff080d09}, panel{0xff101a12}, ink{0xffe4f5df}, muted{0xff9bb49c},
    green{0xffb8f36b};
void cleanerAnchor() {}
juce::File cleanerHelper() {
#if JUCE_MAC
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void *>(&cleanerAnchor), &info) && info.dli_fname)
        return juce::File(juce::String::fromUTF8(info.dli_fname))
            .getParentDirectory()
            .getSiblingFile("Resources")
            .getChildFile("deep-filter");
#elif JUCE_LINUX
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void *>(&cleanerAnchor), &info) && info.dli_fname) {
        const auto image = juce::File::getCurrentWorkingDirectory().getChildFile(
            juce::String::fromUTF8(info.dli_fname));
        if (image.hasFileExtension("so"))
            return image.getParentDirectory().getSiblingFile("Resources").getChildFile("deep-filter");
    }
    // /proc/self/exe resolves the installed standalone launcher symlink.
    return juce::File::getSpecialLocation(juce::File::currentExecutableFile)
        .getSiblingFile("deep-filter");
#elif defined(_WIN32)
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&cleanerAnchor), &module)) {
        std::array<wchar_t, 32768> path{};
        const auto length = GetModuleFileNameW(module, path.data(), DWORD(path.size()));
        if (length > 0 && length < path.size()) {
            juce::File image(path.data()), directory = image.getParentDirectory();
            if (image.hasFileExtension("vst3"))
                directory = directory.getParentDirectory().getChildFile("Resources");
            return directory.getChildFile("deep-filter.exe");
        }
    }
#endif
    return {};
}
class CleanerPanel final : public juce::Component, private juce::Timer, private juce::ComponentListener {
  public:
    CleanerPanel(TeaVoxProcessor &p, juce::Component &owner)
        : processor(p), listenerOwner(&owner), bar(progressValue) {
        owner.addComponentListener(this);
        setName("Vocal cleaner");
        setSize(650, 590);
        for (auto *l : {&title, &fastTitle, &fastText, &reductionLabel, &thresholdLabel, &neuralTitle,
                        &neuralText, &strengthLabel, &statusLabel, &liveMeter}) {
            addAndMakeVisible(*l);
            l->setColour(juce::Label::textColourId, muted);
            l->setFont(juce::Font(juce::FontOptions(13.f)));
            l->setMinimumHorizontalScale(1);
        }
        title.setText("VOCAL CLEANER / B2", juce::dontSendNotification);
        title.setFont(juce::Font(juce::FontOptions(22.f, juce::Font::bold)));
        title.setColour(juce::Label::textColourId, ink);
        fastTitle.setText("LIVE / Fast pause cleanup", juce::dontSendNotification);
        neuralTitle.setText("RECORDING / Neural cleanup", juce::dontSendNotification);
        for (auto *l : {&fastTitle, &neuralTitle}) {
            l->setFont(juce::Font(juce::FontOptions(17.f, juce::Font::bold)));
            l->setColour(juce::Label::textColourId, ink);
        }
        fastText.setText("Live noise reduction between words. Runs before your effect chain; keeps the "
                         "vocal open while you sing.",
                         juce::dontSendNotification);
        reductionLabel.setText("Noise reduction", juce::dontSendNotification);
        thresholdLabel.setText("Pause threshold", juce::dontSendNotification);
        neuralText.setText(
            "Press Clean up, play the section, then stop. Cleanup runs locally and plays automatically "
            "on replay. No files to select or import. Use Undo cleanup to hear the original.",
            juce::dontSendNotification);
        strengthLabel.setText("Maximum reduction", juce::dontSendNotification);
        statusLabel.setText("Works offline. No API key. Your source stays untouched.",
                            juce::dontSendNotification);
        for (auto *s : {&reduction, &threshold, &strength}) {
            addAndMakeVisible(*s);
            s->setSliderStyle(juce::Slider::LinearHorizontal);
            s->setTextBoxStyle(juce::Slider::TextBoxRight, false, 90, 24);
            s->setColour(juce::Slider::thumbColourId, green);
            s->setColour(juce::Slider::trackColourId, green.withAlpha(.65f));
            s->setColour(juce::Slider::textBoxTextColourId, ink);
            s->setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        }
        reduction.setTextValueSuffix(" dB");
        threshold.setTextValueSuffix(" dBFS");
        strength.setTextValueSuffix(" dB");
        strength.setRange(6, 24, 1);
        strength.setValue(12);
        strength.setName("Neural maximum noise reduction");
        reduction.setName("Live pause noise reduction");
        threshold.setName("Live pause threshold");
        fast.setButtonText("Enabled");
        fast.setName("Fast pause cleanup enabled");
        addAndMakeVisible(fast);
        fastAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.parameters, "cleaner.fastEnabled", fast);
        reductionAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            p.parameters, "cleaner.fastReduction", reduction);
        thresholdAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            p.parameters, "cleaner.fastThreshold", threshold);
        for (auto *b : {&clean, &finish, &cancel, &undo}) {
            addAndMakeVisible(*b);
            b->setColour(juce::TextButton::buttonColourId, juce::Colour(0xff18271b));
            b->setColour(juce::TextButton::textColourOffId, ink);
        }
        clean.setButtonText("Clean up");
        finish.setButtonText("Finish capture");
        cancel.setButtonText("Cancel");
        undo.setButtonText("Undo cleanup");
        finish.setVisible(false);
        cancel.setVisible(false);
        undo.setVisible(p.insertCleaner.hasCleanup());
        clean.onClick = [this] { startCleaning(); };
        finish.onClick = [this] {
            if (listenerOwner)
                processor.insertCleaner.finishCapture();
        };
        cancel.onClick = [this] {
            if (listenerOwner)
                processor.insertCleaner.cancel();
        };
        undo.onClick = [this] {
            if (listenerOwner)
                processor.insertCleaner.clear();
        };
        addAndMakeVisible(bar);
        bar.setColour(juce::ProgressBar::backgroundColourId, bg);
        bar.setColour(juce::ProgressBar::foregroundColourId, green);
        bar.setVisible(false);
        startTimerHz(8);
    }
    ~CleanerPanel() override {
        stopTimer();
        if (listenerOwner)
            listenerOwner->removeComponentListener(this);
    }
    void paint(juce::Graphics &g) override {
        g.fillAll(bg);
        g.setColour(panel);
        g.fillRoundedRectangle(18, 62, 614, 200, 10);
        g.fillRoundedRectangle(18, 278, 614, 294, 10);
        g.setColour(green.withAlpha(.15f));
        g.drawHorizontalLine(61, 24, 626);
        g.drawHorizontalLine(277, 24, 626);
    }
    void resized() override {
        title.setBounds(24, 15, 600, 34);
        fastTitle.setBounds(30, 72, 390, 28);
        fast.setBounds(510, 73, 104, 28);
        fastText.setBounds(30, 105, 586, 42);
        reductionLabel.setBounds(30, 155, 150, 27);
        reduction.setBounds(190, 155, 426, 27);
        thresholdLabel.setBounds(30, 189, 150, 27);
        threshold.setBounds(190, 189, 426, 27);
        liveMeter.setBounds(30, 228, 580, 23);
        neuralTitle.setBounds(30, 288, 580, 28);
        neuralText.setBounds(30, 322, 586, 60);
        strengthLabel.setBounds(30, 390, 150, 28);
        strength.setBounds(190, 390, 426, 28);
        clean.setBounds(30, 449, 174, 36);
        finish.setBounds(218, 449, 174, 36);
        cancel.setBounds(406, 449, 100, 36);
        undo.setBounds(444, 449, 170, 36);
        bar.setBounds(30, 505, 584, 18);
        statusLabel.setBounds(30, 528, 584, 38);
    }

  private:
    TeaVoxProcessor &processor;
    juce::Component *listenerOwner = nullptr;
    juce::Label title, fastTitle, fastText, reductionLabel, thresholdLabel, neuralTitle, neuralText,
        strengthLabel, statusLabel, liveMeter;
    juce::ToggleButton fast;
    juce::Slider reduction, threshold, strength;
    juce::TextButton clean, finish, cancel, undo;
    double progressValue = 0;
    juce::ProgressBar bar;
    double startedAt = 0;
    tea::InsertCleaner::State lastState = tea::InsertCleaner::State::Idle;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> fastAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> reductionAttachment,
        thresholdAttachment;
    void componentBeingDeleted(juce::Component &) override {
        // The DAW can destroy its processor before the asynchronously closing
        // dialog is deleted. Detach every reference while APVTS is still alive.
        listenerOwner = nullptr;
        stopTimer();
        fastAttachment.reset();
        reductionAttachment.reset();
        thresholdAttachment.reset();
        if (auto *w = findParentComponentOfClass<juce::DialogWindow>())
            w->exitModalState(0);
    }
    void startCleaning() {
        if (!listenerOwner)
            return;
        const auto helper = cleanerHelper();
        if (!helper.existsAsFile()) {
            statusLabel.setText(
                "Cleaner runtime is missing. Reinstall the TeaVOX+ package for this platform.",
                juce::dontSendNotification);
            return;
        }
        startedAt = juce::Time::getMillisecondCounterHiRes();
        processor.insertCleaner.requestClean(helper, float(strength.getValue()));
        timerCallback();
    }
    void timerCallback() override {
        if (!listenerOwner)
            return;
        liveMeter.setText(
            "LIVE REDUCTION  " +
                juce::String(processor.meterCleanerReduction.load(std::memory_order_relaxed), 1) +
                " dB  /  lower threshold protects quiet words",
            juce::dontSendNotification);
        const auto state = processor.insertCleaner.state();
        using State = tea::InsertCleaner::State;
        if (state != lastState) {
            if (state == State::Processing)
                startedAt = juce::Time::getMillisecondCounterHiRes();
            lastState = state;
        }
        const bool busy =
            state == State::Armed || state == State::Capturing || state == State::Processing;
        progressValue = (state == State::Armed || state == State::Capturing)
                            ? -1.
                            : processor.insertCleaner.progress();
        bar.setVisible(busy || processor.insertCleaner.hasCleanup());
        auto status = processor.insertCleaner.status();
        if (state == State::Processing && progressValue < 0 && startedAt > 0)
            status += " / " +
                      juce::String(int((juce::Time::getMillisecondCounterHiRes() - startedAt) / 1000)) +
                      " s elapsed";
        statusLabel.setText(status, juce::dontSendNotification);
        clean.setEnabled(!busy);
        strength.setEnabled(!busy);
        finish.setVisible(state == State::Capturing);
        cancel.setVisible(busy);
        undo.setVisible(!busy && processor.insertCleaner.hasCleanup());
    }
};
} // namespace
void showVocalCleaner(TeaVoxProcessor &p, juce::Component &owner) {
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(new CleanerPanel(p, owner));
    options.dialogTitle = "TeaVOX+ / Vocal cleaner";
    options.dialogBackgroundColour = bg;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.componentToCentreAround = &owner;
    options.launchAsync();
}
