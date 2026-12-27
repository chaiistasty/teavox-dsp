#include "TealyPage.h"
#include <cmath>
#include <cstring>
namespace {
const juce::Colour green{0xffb8f36b}, foreground{0xffe4f5df}, secondary{0xff9bb49c}, line{0xff304a35},
    background{0xff080d09};
void label(juce::Label &l, const juce::String &text) {
    l.setText(text, juce::dontSendNotification);
    l.setColour(juce::Label::textColourId, secondary);
    l.setFont(juce::Font(juce::FontOptions(12.f)));
}
bool validPlan(const tea::TealyPlan &p) {
    if (p.changes.empty())
        return false;
    auto copy = p;
    return tea::validateTealyPlan(copy);
}
} // namespace

TealyPage::TealyPage(TeaVoxProcessor &p) : processor(p) {
    setName("Tealy vocal assistant");
    setComponentID("TealyPage");
    for (auto *e : {&prompt, &details, &key, &model, &endpoint}) {
        addAndMakeVisible(*e);
        e->setColour(juce::TextEditor::backgroundColourId, background);
        e->setColour(juce::TextEditor::textColourId, foreground);
        e->setColour(juce::TextEditor::outlineColourId, line);
        e->setColour(juce::TextEditor::focusedOutlineColourId, green);
        e->setFont(juce::Font(juce::FontOptions(14.f)));
        e->setIndents(12, 8);
    }
    prompt.setName("Describe your vocal sound");
    prompt.setComponentID("tealy.prompt");
    prompt.setMultiLine(true);
    prompt.setReturnKeyStartsNewLine(true);
    prompt.setInputRestrictions(2000);
    prompt.setTextToShowWhenEmpty(
        "Tell me what to change... e.g. Set reverb to 30%, soften the highs, or make this warmer.",
        secondary);
    prompt.setTooltip("Describe an artist, era or sound. Include your song key and scale if you want "
                      "pitch targets set. Reply to follow-up questions here.");
    details.setName("Tealy suggestion and parameter changes");
    details.setComponentID("tealy.details");
    details.setMultiLine(true);
    details.setReadOnly(true);
    details.setScrollbarsShown(true);
    details.setText("Hey, I'm Tealy. What would you like to hear?\n\nTry a small adjustment: \"Increase "
                    "reverb to 30%.\"\nOr describe a whole sound: \"Warm, intimate vocals with a soft "
                    "echo.\"\n\nI work offline. Review my suggestion, press Apply, and listen. Undo "
                    "brings your previous settings back.");
    key.setName("Provider API key for this editor session");
    key.setComponentID("tealy.key");
    key.setPasswordCharacter(juce::juce_wchar(0x2022));
    key.setInputRestrictions(512);
    key.setTextToShowWhenEmpty("Only needed for an online provider", secondary);
    key.setTooltip(
        "Kept in memory for this editor session. Never saved in your song or a preset. Sent only to the "
        "selected provider when you press Ask. Changing provider or custom endpoint clears the key.");
    model.setName("AI model ID");
    model.setComponentID("tealy.model");
    model.setInputRestrictions(100,
                               "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.:/");
    model.setTooltip("Use the exact model ID offered by your provider. Defaults are starting points; "
                     "free access and model availability can change.");
    endpoint.setName("Custom HTTPS chat completions endpoint");
    endpoint.setComponentID("tealy.endpoint");
    endpoint.setInputRestrictions(2048);
    endpoint.setTextToShowWhenEmpty("https://your-provider.example/v1/chat/completions", secondary);
    endpoint.setTooltip("Full HTTPS OpenAI-compatible chat completions URL. Choose a provider you "
                        "trust; the API key and description go to this destination. No credentials, "
                        "queries or fragments in the URL. Editing clears the key.");
    endpoint.onTextChange = [this] {
        key.clear();
        pending = {};
        context.clear();
        applyButton.setEnabled(false);
    };
    mode.addItem("Built-in / no setup", 1);
    mode.addItem("Local AI / no API key", 3);
    mode.addItem("Online AI / optional", 2);
    mode.setSelectedId(1, juce::dontSendNotification);
    mode.setName("Tealy connection mode");
    mode.setComponentID("tealy.mode");
    mode.setTooltip("Offline uses local rules. Connected model uses your selected online provider or "
                    "installed local Ollama. Online provider limits or charges apply.");
    addAndMakeVisible(mode);
    mode.onChange = [this] {
        if (mode.getSelectedId() == 3)
            provider.setSelectedId(10, juce::sendNotificationSync);
        showSetup(mode.getSelectedId() != 1);
        setBusy(false);
    };
    for (auto type : {tea::TealyProvider::OpenAI, tea::TealyProvider::Gemini, tea::TealyProvider::Groq,
                      tea::TealyProvider::OpenRouter, tea::TealyProvider::Custom,
                      tea::TealyProvider::Cerebras, tea::TealyProvider::Mistral,
                      tea::TealyProvider::DeepSeek, tea::TealyProvider::XAI, tea::TealyProvider::Ollama})
        provider.addItem(tea::tealyProviderName(type), int(type) + 1);
    provider.setSelectedId(3, juce::dontSendNotification);
    provider.setName("AI provider");
    provider.setComponentID("tealy.provider");
    provider.setTooltip(
        "Keys belong to their provider. Switching clears the previous key and conversation.");
    addAndMakeVisible(provider);
    provider.onChange = [this] { providerChanged(); };
    research.setToggleState(true, juce::dontSendNotification);
    research.setName("Research artist reference online");
    research.setTooltip("Supported OpenAI models may search for production references. Other providers "
                        "give suggestions without live research. Research can run for up to 3 minutes; "
                        "Cancel stops it. No vocal audio is sent.");
    addAndMakeVisible(research);
    connection.setButtonText("AI options");
    for (auto *b :
         {&askButton, &cancelButton, &applyButton, &undoButton, &connection, &useAI, &skipSetup}) {
        addAndMakeVisible(*b);
        b->setName(b->getButtonText());
        b->setWantsKeyboardFocus(true);
    }
    askButton.setComponentID("tealy.ask");
    applyButton.setComponentID("tealy.apply");
    undoButton.setComponentID("tealy.undo");
    useAI.setComponentID("tealy.useAI");
    skipSetup.setComponentID("tealy.offline");
    connection.setComponentID("tealy.connection");
    askButton.setTooltip("Generate a proposed vocal chain. Nothing changes until Apply changes.");
    cancelButton.setTooltip("Cancel this request and discard its answer.");
    applyButton.setTooltip("Apply every validated suggested change to the listed controls.");
    undoButton.setTooltip("Restore the controls changed by the last Apply, including any later manual "
                          "edits to those controls.");
    connection.setTooltip(
        "Open provider setup and session credentials. This does not make an online request.");
    useAI.setTooltip(
        "Finish setup locally. Your first online request happens only when you press Ask Tealy.");
    skipSetup.setTooltip(
        "Use the vocal chain and offline suggestions without an API key or any online request.");
    askButton.onClick = [this] { ask(); };
    cancelButton.onClick = [this] {
        service.cancel();
        stopVoice();
        pending = {};
        status.setText("Cancelled. Your settings are unchanged.", juce::dontSendNotification);
        setBusy(false);
    };
    applyButton.onClick = [this] {
        if (applyPlan(pending)) {
            status.setText("Applied. Listen, adjust, or Undo.", juce::dontSendNotification);
            applyButton.setEnabled(false);
        }
    };
    undoButton.onClick = [this] { undoPlan(); };
    connection.onClick = [this] { showSetup(true); };
    skipSetup.onClick = [this] {
        mode.setSelectedId(1, juce::dontSendNotification);
        showSetup(false);
        setBusy(false);
        status.setText("Offline suggestions / no API key needed", juce::dontSendNotification);
        if (onContinueOffline)
            onContinueOffline();
    };
    useAI.onClick = [this] {
        juce::String error;
        if (!tea::validateTealyConfig(providerConfig(), error)) {
            status.setText(error, juce::dontSendNotification);
            return;
        }
        if (tea::tealyRequiresKey(providerConfig().provider) &&
            (key.getText().trim().isEmpty() || key.getText().containsAnyOf("\r\n\t"))) {
            status.setText("Paste a valid API key, or Continue offline.", juce::dontSendNotification);
            return;
        }
        mode.setSelectedId(providerConfig().provider == tea::TealyProvider::Ollama ? 3 : 2,
                           juce::dontSendNotification);
        showSetup(false);
        setBusy(false);
        status.setText("Ready to ask " + tea::tealyProviderName(providerConfig().provider) +
                           (tea::tealyRequiresKey(providerConfig().provider)
                                ? " / key not yet verified"
                                : " / model not yet connected"),
                       juce::dontSendNotification);
    };
    for (auto *l : {&status, &privacy, &keyLabel, &modelLabel, &providerLabel, &endpointLabel,
                    &welcomeTitle, &setupGuide, &setupNote}) {
        addAndMakeVisible(*l);
        l->setMinimumHorizontalScale(1.f);
        l->setJustificationType(juce::Justification::topLeft);
    }
    status.setComponentID("tealy.status");
    label(status, "Choose a provider, add your key, or Continue offline.");
    label(privacy, "Keys stay in memory for this editor session. Your voice stays local.");
    label(keyLabel, "Your API key / session only");
    label(modelLabel, "Model ID");
    label(providerLabel, "AI provider");
    label(endpointLabel, "Full HTTPS chat completions URL / set this before pasting your key");
    label(welcomeTitle, "Hi, I'm Tealy. Let's connect your AI.");
    welcomeTitle.setFont(juce::Font(juce::FontOptions(23.f, juce::Font::bold)));
    welcomeTitle.setColour(juce::Label::textColourId, foreground);
    welcomeTitle.setComponentID("tealy.welcome");
    label(setupGuide, "1. Choose a provider below.\n2. Open its official dashboard and create an API "
                      "key.\n3. Paste the key, check the model, then Use online AI.");
    setupGuide.setFont(juce::Font(juce::FontOptions(13.f)));
    label(setupNote, "");
    setupNote.setFont(juce::Font(juce::FontOptions(12.f)));
    getKey.setName("Open official provider API key dashboard");
    getKey.setComponentID("tealy.getKey");
    getKey.setButtonText("Get an API key");
    getKey.setColour(juce::HyperlinkButton::textColourId, green);
    getKey.setFont(juce::Font(juce::FontOptions(13.f)), false, juce::Justification::centredLeft);
    addAndMakeVisible(getKey);
    for (auto &link : links) {
        addChildComponent(link);
        link.setColour(juce::HyperlinkButton::textColourId, green);
        link.setFont(juce::Font(juce::FontOptions(12.f)), false, juce::Justification::centredLeft);
    }
    for (auto *b : {&talkButton, &stopVoiceButton}) {
        addAndMakeVisible(*b);
        b->setWantsKeyboardFocus(true);
        b->setName(b->getButtonText());
    }
    talkButton.setComponentID("tealy.talk");
    stopVoiceButton.setComponentID("tealy.stopVoice");
    talkButton.setTooltip("Talk locally using macOS dictation or bundled English Whisper. Allow Tealy "
                          "Voice microphone access when asked. Capture stops after silence or 15 "
                          "seconds. Your spoken text is sent only when asking the selected AI provider; "
                          "no voice audio is uploaded. Nothing applies automatically.");
    stopVoiceButton.setTooltip("Stop local listening or speech immediately.");
    talkButton.onClick = [this] { talk(); };
    stopVoiceButton.onClick = [this] { stopVoice(); };
    addAndMakeVisible(speakReplies);
    speakReplies.setComponentID("tealy.speakReplies");
    speakReplies.setName("Speak Tealy replies locally");
    speakReplies.setToggleState(false, juce::dontSendNotification);
    speakReplies.setTooltip(
        "Read Tealy's summary with the bundled local neural voice. Use headphones while recording. This "
        "is local speech, separate from your DAW audio routing.");
    speakReplies.onClick = [this] {
        if (!speakReplies.getToggleState() && voice.state() == tea::TealyVoice::Activity::speaking)
            stopVoice();
    };
    for (auto *b : {&textMode, &voiceMode, &desktopButton, &showChanges}) {
        addAndMakeVisible(*b);
        b->setWantsKeyboardFocus(true);
    }
    addAndMakeVisible(voiceChoice);
    voiceChoice.addItem("Warm voice / M1", 1);
    voiceChoice.addItem("Bright voice / F1", 2);
    voiceChoice.setSelectedId(1, juce::dontSendNotification);
    voiceChoice.setComponentID("tealy.voiceChoice");
    voiceChoice.setName("Tealy neural voice");
    voiceChoice.onChange = [this] {
        stopVoice();
        voice.setVoice(voiceChoice.getSelectedId() == 2 ? tea::NeuralVoice::bright
                                                        : tea::NeuralVoice::warm);
    };
    textMode.setComponentID("tealy.textMode");
    voiceMode.setComponentID("tealy.voiceMode");
    desktopButton.setComponentID("tealy.desktop");
    showChanges.setComponentID("tealy.showChanges");
    textMode.setClickingTogglesState(true);
    voiceMode.setClickingTogglesState(true);
    textMode.setRadioGroupId(431);
    voiceMode.setRadioGroupId(431);
    textMode.setToggleState(true, juce::dontSendNotification);
    textMode.onClick = [this] {
        voiceModeActive = false;
        speakReplies.setToggleState(false, juce::dontSendNotification);
        stopVoice();
        resized();
    };
    voiceMode.onClick = [this] {
        voiceModeActive = true;
        speakReplies.setToggleState(true, juce::dontSendNotification);
        resized();
    };
    desktopButton.setClickingTogglesState(true);
#if JUCE_MAC
    desktopButton.setEnabled(true);
#else
    desktopButton.setEnabled(false);
#endif
    desktopButton.onClick = [this] {
        if (!pet)
            pet = std::make_unique<tea::TealyDesktopPet>(
                [this](const juce::String &c) { desktopCommand(c); });
        pet->show(desktopButton.getToggleState());
    };
    showChanges.onClick = [this] {
        changesVisible = !changesVisible;
        renderPlan();
    };
    providerChanged();
    mode.setSelectedId(1, juce::dontSendNotification);
    showSetup(false);
    setBusy(false);
    undoButton.setEnabled(false);
    stopVoiceButton.setEnabled(false);
    status.setText("Ready offline / no API needed", juce::dontSendNotification);
    startTimerHz(24);
}
tea::TealyProviderConfig TealyPage::providerConfig() const {
    return {static_cast<tea::TealyProvider>(juce::jlimit(0, 9, provider.getSelectedId() - 1)),
            model.getText().trim(), endpoint.getText().trim()};
}
void TealyPage::providerChanged() {
    key.clear();
    pending = {};
    context.clear();
    applyButton.setEnabled(false);
    const auto type = static_cast<tea::TealyProvider>(juce::jlimit(0, 9, provider.getSelectedId() - 1));
    endpoint.setText({}, false);
    model.setText(tea::tealyDefaultModel(type), false);
    getKey.setURL(juce::URL(tea::tealyKeyURL(type)));
    juce::String note;
    switch (type) {
    case tea::TealyProvider::OpenAI:
        note = "OpenAI API credits are separate from ChatGPT subscriptions. Add API billing if needed. "
               "Web research requires a supported model.";
        break;
    case tea::TealyProvider::Gemini:
        note = "Google AI Studio offers limited free API access to selected models. Provider terms may "
               "allow free-tier prompts to improve its products. Live research is unavailable here.";
        break;
    case tea::TealyProvider::Groq:
        note = "Groq offers a limited free developer tier. Model quotas vary; a free key does not mean "
               "unlimited requests. Suggestions use model knowledge, without live research.";
        break;
    case tea::TealyProvider::OpenRouter:
        note = "OpenRouter's free router chooses an available free model. Daily limits and availability "
               "apply. Suggestions use model knowledge, without live research.";
        break;
    case tea::TealyProvider::Cerebras:
        note = "Cerebras offers limited free inference alongside paid access. Check your account quota. "
               "The default uses a short, non-thinking response; no live research.";
        break;
    case tea::TealyProvider::Mistral:
        note = "Use a Mistral API key. Your account's experiment or paid tier determines limits and "
               "data terms. This adapter does not perform live research.";
        break;
    case tea::TealyProvider::DeepSeek:
        note = "DeepSeek API usage is metered. The selected Flash model uses non-thinking mode for "
               "concise settings. Check your provider balance; no live research.";
        break;
    case tea::TealyProvider::XAI:
        note = "xAI API usage is metered separately from Grok subscriptions. This adapter uses the "
               "Responses API. Check your model access and billing; no live research.";
        break;
    case tea::TealyProvider::Ollama:
        note = "Install and start Ollama, download a small model, then enter its exact local ID. "
               "Requests go only to 127.0.0.1:11434. No key is needed. Local inference shares your "
               "Mac's CPU and memory; use a hosted free tier while recording on a smaller Mac.";
        break;
    case tea::TealyProvider::Custom:
        note = "Use a trusted service with an OpenAI-compatible chat completions API. Set its exact "
               "model and HTTPS endpoint first, then paste its key. Suggestions have no live research.";
        break;
    }
    const bool local = type == tea::TealyProvider::Ollama;
    useAI.setButtonText(local ? "Use local model" : "Use online AI");
    getKey.setButtonText(local ? "Get Ollama" : "Get an API key");
    label(welcomeTitle, local ? "Local AI, without a key." : "Optional online intelligence");
    label(setupGuide,
          local ? "1. Install Ollama and download a model.\n2. Start Ollama, then enter its local model "
                  "ID below.\n3. Use local model. Nothing downloads or runs until you choose it."
                : "1. Choose a provider below.\n2. Open its official dashboard and create an API "
                  "key.\n3. Paste the key, check the model, then Use online AI.");
    label(setupNote, note);
    research.setToggleState(tea::tealySupportsResearch(type), juce::dontSendNotification);
    status.setText("Choose a provider, add your key, or Continue offline.", juce::dontSendNotification);
    showSetup(true);
    setBusy(false);
}
void TealyPage::showSetup(bool show) {
    connectionVisible = show;
    if (show)
        avatar.reset();
    label(
        privacy,
        show ? "Your key stays in memory for this editor session. No key is saved in songs or presets. "
               "Your voice stays local."
             : (mode.getSelectedId() == 1
                    ? "Offline rules. No API key needed. Your voice stays local."
                    : (providerConfig().provider == tea::TealyProvider::Ollama
                           ? "Description and settings stay on local Ollama. No voice audio is uploaded."
                           : "Only your description and settings go to the selected provider. Your "
                             "voice stays local.")));
    resized();
    repaint();
}
TealyPage::~TealyPage() {
    stopTimer();
    pet.reset();
    voice.stop();
    avatar.reset();
    service.cancel();
    key.clear();
}

juce::var TealyPage::currentSettings() const {
    auto *object = new juce::DynamicObject;
    for (const auto &spec : tea::parameterSpecs) {
        const auto *id = spec.id;
        if (juce::String(id).startsWith("midi."))
            continue;
        if (auto *raw = processor.parameters.getRawParameterValue(id))
            object->setProperty(id, raw->load());
    }
    return juce::var(object);
}
bool TealyPage::applyPlan(const tea::TealyPlan &plan) {
    if (!validPlan(plan)) {
        status.setText("Suggestion rejected: invalid or unavailable controls.",
                       juce::dontSendNotification);
        return false;
    }
    std::vector<tea::TealyChange> previous;
    for (const auto &c : plan.changes) {
        auto *parameter = processor.parameters.getParameter(c.id);
        if (!parameter)
            return false;
        previous.push_back({c.id, parameter->convertFrom0to1(parameter->getValue()), {}});
    }
    for (const auto &c : plan.changes) {
        auto *p = processor.parameters.getParameter(c.id);
        p->beginChangeGesture();
        p->setValueNotifyingHost(p->convertTo0to1(c.value));
        p->endChangeGesture();
    }
    undo = std::move(previous);
    undoButton.setEnabled(true);
    return true;
}
bool TealyPage::undoPlan() {
    if (undo.empty())
        return false;
    const auto previous = std::move(undo);
    undo.clear();
    for (const auto &c : previous)
        if (auto *p = processor.parameters.getParameter(c.id)) {
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->convertTo0to1(c.value));
            p->endChangeGesture();
        }
    undoButton.setEnabled(false);
    status.setText("Restored the settings from before Apply.", juce::dontSendNotification);
    return true;
}
void TealyPage::setBusy(bool busy) {
    askButton.setEnabled(!busy);
    mode.setEnabled(!busy);
    research.setEnabled(!busy && mode.getSelectedId() == 2 &&
                        tea::tealySupportsResearch(providerConfig().provider));
    for (auto *c : std::initializer_list<juce::Component *>{&provider, &key, &model, &endpoint,
                                                            &connection, &useAI, &skipSetup})
        c->setEnabled(!busy);
    cancelButton.setVisible(busy);
    applyButton.setEnabled(!busy && validPlan(pending));
    talkButton.setEnabled(!busy && voice.state() != tea::TealyVoice::Activity::listening &&
                          voice.state() != tea::TealyVoice::Activity::transcribing);
    stopVoiceButton.setEnabled(voice.state() != tea::TealyVoice::Activity::idle);
    if (busy)
        setExpression("thinking");
}
void TealyPage::ask() {
    if (service.isBusy())
        return;
    const auto text = prompt.getText().trim();
    if (text.isEmpty()) {
        status.setText("Describe the vocal sound first.", juce::dontSendNotification);
        prompt.grabKeyboardFocus();
        return;
    }
    voice.stop();
    stopVoiceButton.setEnabled(false);
    pending = {};
    applyButton.setEnabled(false);
    for (auto &link : links)
        link.setVisible(false);
    previousPrompt = text;
    if (const auto direct = tea::directTealy(text, currentSettings())) {
        showPlan(*direct);
        return;
    }
    if (mode.getSelectedId() == 1) {
        showPlan(tea::offlineTealy(text, currentSettings()));
        return;
    }
    if (tea::tealyRequiresKey(providerConfig().provider) && key.getText().trim().isEmpty()) {
        status.setText("Online AI needs your API key in API setup. Offline works without one.",
                       juce::dontSendNotification);
        showSetup(true);
        return;
    }
    previousPrompt = text;
    const auto config = providerConfig();
    juce::String error;
    if (!tea::validateTealyConfig(config, error)) {
        status.setText(error, juce::dontSendNotification);
        showSetup(true);
        return;
    }
    const auto body =
        tea::tealyRequest(text, context, currentSettings(), research.getToggleState(), config);
    if (body.isEmpty()) {
        status.setText("Request is too long or the model name is invalid. Shorten it and retry.",
                       juce::dontSendNotification);
        return;
    }
    if (service.startRequest(body, key.getText().trim(), config)) {
        requestStarted = juce::Time::getMillisecondCounterHiRes();
        setBusy(true);
        status.setText("Thinking / Cancel is always available", juce::dontSendNotification);
    } else
        status.setText("Could not start. Check Connection and retry.", juce::dontSendNotification);
}
void TealyPage::showPlan(tea::TealyPlan plan) {
    pending = std::move(plan);
    if (pending.error.isNotEmpty()) {
        setExpression("error");
        details.setText(pending.error);
        status.setText("No changes applied. Retry or use offline suggestions.",
                       juce::dontSendNotification);
        setBusy(false);
        return;
    }
    changesVisible = false;
    renderPlan();
    status.setText(mode.getSelectedId() == 1
                       ? "Ready offline / no API needed"
                       : (providerConfig().provider == tea::TealyProvider::Ollama
                              ? "Local Ollama / no web research"
                              : (pending.researched ? "Online AI / web sources found"
                                                    : "Online AI / no web sources returned")),
                   juce::dontSendNotification);
    context = (context + "\nUser: " + previousPrompt + "\nTealy: " + pending.summary +
               "\nQuestion: " + pending.question)
                  .getLastCharacters(6000);
    setBusy(false);
    resized();
    setExpression("ready");
    if ((isShowing() || (pet && pet->isVisible())) && voiceModeActive && speakReplies.getToggleState() &&
        pending.summary.isNotEmpty()) {
        juce::String error;
        auto reply =
            pending.summary + (pending.question.isEmpty() ? juce::String() : " " + pending.question);
        if (reply.length() > 240)
            reply = reply.substring(0, 220).upToLastOccurrenceOf(" ", false, false) +
                    ". Review the adjustments below.";
        if (voice.speak(reply, error)) {
            setExpression("speaking");
            stopVoiceButton.setEnabled(true);
        } else
            status.setText(error, juce::dontSendNotification);
    }
}
void TealyPage::renderPlan() {
    juce::String text = pending.summary;
    if (pending.question.isNotEmpty())
        text += "\n\n" + pending.question;
    if (!pending.changes.empty()) {
        text += "\n\n" + juce::String(int(pending.changes.size())) +
                " adjustments ready. Apply, listen, and Undo any time.";
        if (changesVisible) {
            text += "\n\n";
            for (const auto &c : pending.changes) {
                juce::String name = c.id, value = juce::String(c.value, 2);
                for (const auto &spec : tea::parameterSpecs)
                    if (c.id == spec.id) {
                        name = spec.name;
                        if (spec.kind == tea::ParameterKind::Choice)
                            value = juce::StringArray::fromTokens(spec.choices, "|", "")[int(c.value)];
                        else if (spec.kind == tea::ParameterKind::Bool)
                            value = c.value > .5f ? "On" : "Off";
                        else
                            value = juce::String(c.value, spec.step >= 1 ? 0 : 2) + " " + spec.unit;
                        break;
                    }
                text += name + "   /   " + value + "\n";
            }
        }
    }
    for (auto &l : links)
        l.setVisible(false);
    for (size_t i = 0; i < pending.sources.size(); ++i) {
        const auto &source = pending.sources[i];
        text += "\n\n" + source.title + "\n" + source.url;
        if (i < links.size()) {
            links[i].setButtonText(source.title);
            links[i].setURL(juce::URL(source.url));
            links[i].setVisible(true);
        }
    }
    details.setText(text);
    details.moveCaretToTop(false);
    showChanges.setButtonText(changesVisible ? "Hide adjustments" : "Show adjustments");
    showChanges.setEnabled(!pending.changes.empty());
    resized();
}
void TealyPage::setExpression(const juce::String &next) {
    expression = next;
    if (avatar)
        avatar->update(next, voice.speechLevel());
    if (pet)
        pet->update(next, voice.speechLevel());
}
void TealyPage::desktopCommand(const juce::String &command) {
    if (command == "hide") {
        if (pet)
            pet->show(false);
        desktopButton.setToggleState(false, juce::dontSendNotification);
        stopVoice();
        return;
    }
    if (onOpenRequested)
        onOpenRequested();
    if (auto *window = getTopLevelComponent()) {
        window->setVisible(true);
        window->toFront(true);
    }
    if (service.isBusy())
        return;
    if (command == "voice") {
        voiceModeActive = true;
        voiceMode.setToggleState(true, juce::dontSendNotification);
        speakReplies.setToggleState(true, juce::dontSendNotification);
        showSetup(false);
        talk();
        return;
    }
    if (command == "text") {
        textMode.triggerClick();
        showSetup(false);
        prompt.grabKeyboardFocus();
        return;
    }
    if (command == "undo") {
        undoPlan();
        return;
    }
    prompt.setText(command, false);
    showSetup(false);
    ask();
}
void TealyPage::talk() {
    if (service.isBusy())
        return;
    juce::String error;
    if (!voice.listen(error)) {
        status.setText(error, juce::dontSendNotification);
        setExpression("error");
        return;
    }
    status.setText("Talk now. Allow Tealy Voice in the macOS prompt if asked. Your voice stays local.",
                   juce::dontSendNotification);
    setExpression("listening");
    talkButton.setEnabled(false);
    stopVoiceButton.setEnabled(true);
}
void TealyPage::stopVoice() {
    const auto previous = voice.state();
    voice.stop();
    if (previous != tea::TealyVoice::Activity::idle && !service.isBusy())
        status.setText("Voice stopped. You can keep typing.", juce::dontSendNotification);
    talkButton.setEnabled(!service.isBusy());
    stopVoiceButton.setEnabled(false);
    setExpression(service.isBusy() ? "thinking" : "idle");
}
void TealyPage::visibilityChanged() {
    if (!isShowing()) {
        if (!pet || !pet->isVisible())
            stopVoice();
        avatar.reset();
    }
}
void TealyPage::timerCallback() {
    if (isShowing() && !connectionVisible && !avatar) {
        avatar = tea::makeTealyCharacter();
        addAndMakeVisible(*avatar);
        resized();
    }
    if (!isShowing() && avatar)
        avatar.reset();
    const auto level = voice.speechLevel();
    if (avatar)
        avatar->update(expression, level);
    if (pet)
        pet->update(expression, level);
    if (!isShowing() && (!pet || !pet->isVisible()) && voice.state() != tea::TealyVoice::Activity::idle)
        stopVoice();
    tea::VoiceReply reply;
    const auto activity = voice.state();
    if (activity == tea::TealyVoice::Activity::synthesizing && expression != "thinking") {
        status.setText("Preparing local voice... Stop cancels speech.", juce::dontSendNotification);
        setExpression("thinking");
    }
    if (activity == tea::TealyVoice::Activity::speaking && expression != "speaking") {
        status.setText("Speaking / Stop ends this reply", juce::dontSendNotification);
        setExpression("speaking");
    }
    if (activity == tea::TealyVoice::Activity::transcribing && expression != "thinking") {
        status.setText("Transcribing on this Mac / English offline voice. Stop ends this session.",
                       juce::dontSendNotification);
        setExpression("thinking");
    }
    if (voice.poll(reply)) {
        talkButton.setEnabled(!service.isBusy());
        stopVoiceButton.setEnabled(false);
        if (reply.error.isNotEmpty()) {
            status.setText(reply.error, juce::dontSendNotification);
            setExpression("error");
        } else if ((activity == tea::TealyVoice::Activity::listening ||
                    activity == tea::TealyVoice::Activity::transcribing) &&
                   reply.transcript.isNotEmpty()) {
            prompt.setText(reply.transcript, false);
            ask();
        } else {
            status.setText(mode.getSelectedId() == 1 ? "Ready offline / no API needed"
                                                     : "Ready for your next request",
                           juce::dontSendNotification);
            setExpression(service.isBusy() ? "thinking" : "ready");
        }
    }
    tea::TealyPlan plan;
    if (service.takeResult(plan)) {
        showPlan(std::move(plan));
        return;
    }
    if (service.isBusy()) {
        const auto seconds = int((juce::Time::getMillisecondCounterHiRes() - requestStarted) / 1000);
        status.setText((research.getToggleState() ? "Researching" : "Thinking") + juce::String(" / ") +
                           juce::String(seconds) + "s  /  Cancel to stop",
                       juce::dontSendNotification);
        if (seconds >= tea::tealyRequestTimeoutSeconds) {
            service.cancel();
            pending = {};
            status.setText("This request took longer than 3 minutes. Retry or use offline Tealy.",
                           juce::dontSendNotification);
            setExpression("error");
            setBusy(false);
        }
    }
}
juce::Rectangle<int> TealyPage::characterBounds() const {
    return {0, voiceModeActive ? 74 : 38, 220,
            juce::jlimit(60, 220, getHeight() - (voiceModeActive ? 306 : 270))};
}
void TealyPage::resized() {
    const int left = 220, gap = 18, right = getWidth() - left - gap;
    const bool setup = connectionVisible;
    const int x = left + gap;
    const bool custom = providerConfig().provider == tea::TealyProvider::Custom,
               local = providerConfig().provider == tea::TealyProvider::Ollama;
    if (avatar)
        avatar->setBounds(characterBounds());
    voiceChoice.setVisible(!setup && voiceModeActive);
    voiceChoice.setBounds(0, 38, left, 30);
    for (auto *c : std::initializer_list<juce::Component *>{&welcomeTitle, &setupGuide, &setupNote,
                                                            &provider, &providerLabel, &key, &keyLabel,
                                                            &model, &modelLabel, &useAI, &skipSetup})
        c->setVisible(setup);
    endpoint.setVisible(setup && custom);
    endpointLabel.setVisible(setup && custom);
    getKey.setVisible(setup && !custom);
    key.setVisible(setup && !local);
    keyLabel.setVisible(setup && !local);
    for (auto *c : std::initializer_list<juce::Component *>{&prompt, &details, &askButton, &applyButton,
                                                            &undoButton, &connection, &textMode,
                                                            &voiceMode, &desktopButton, &showChanges})
        c->setVisible(!setup);
    mode.setVisible(setup);
    research.setVisible(setup && mode.getSelectedId() == 2);
    speakReplies.setVisible(false);
    cancelButton.setVisible(!setup && service.isBusy());
    talkButton.setVisible(!setup && voiceModeActive);
    stopVoiceButton.setVisible(!setup && voiceModeActive);
    privacy.setBounds(0, getHeight() - 74, left, 68);
    if (setup) {
        welcomeTitle.setBounds(x, 0, right, 30);
        setupGuide.setBounds(x, 34, right, 60);
        mode.setBounds(0, 50, left, 32);
        research.setBounds(0, 92, left, 30);
        connection.setVisible(false);
        providerLabel.setBounds(x, 99, right / 2 - 12, 18);
        provider.setBounds(x, 120, right / 2 - 12, 32);
        modelLabel.setBounds(x + right / 2, 99, right / 2, 18);
        model.setBounds(x + right / 2, 120, right / 2, 32);
        getKey.setBounds(0, 133, left, 30);
        keyLabel.setBounds(x, 162, right, 18);
        key.setBounds(x, 182, right, 32);
        endpointLabel.setBounds(x, 222, right, 18);
        endpoint.setBounds(x, 244, right, 32);
        setupNote.setBounds(x,
                            custom  ? 283
                            : local ? 164
                                    : 223,
                            right,
                            juce::jmax(30, getHeight() - (custom  ? 330
                                                          : local ? 220
                                                                  : 275)));
        useAI.setBounds(x, getHeight() - 35, 155, 32);
        skipSetup.setBounds(x + 168, getHeight() - 35, 155, 32);
        skipSetup.setButtonText("Use offline Tealy");
        status.setBounds(x, getHeight() - 65, right, 25);
    } else {
        textMode.setBounds(0, 0, 105, 32);
        voiceMode.setBounds(113, 0, 105, 32);
        desktopButton.setBounds(0, getHeight() - 146, left, 30);
        connection.setBounds(0, getHeight() - 109, left, 28);
        const int controlsY = getHeight() - 198;
        talkButton.setBounds(0, controlsY, 145, 38);
        stopVoiceButton.setBounds(151, controlsY, 67, 38);
        status.setBounds(x, 0, right, 25);
        details.setBounds(x, 35, right, juce::jmax(80, getHeight() - 190));
        prompt.setBounds(x, getHeight() - 143, right, 64);
        askButton.setBounds(x, getHeight() - 69, 117, 34);
        cancelButton.setBounds(x + 125, getHeight() - 69, 76, 34);
        applyButton.setBounds(getWidth() - 235, getHeight() - 69, 145, 34);
        undoButton.setBounds(getWidth() - 82, getHeight() - 69, 82, 34);
        showChanges.setBounds(x, getHeight() - 30, 170, 26);
        int y = getHeight() - 30;
        for (auto &link : links)
            if (link.isVisible()) {
                link.setBounds(x + 183, y, right - 183, 24);
                y -= 24;
            }
    }
    for (auto &link : links)
        if (setup)
            link.setVisible(false);
}
void TealyPage::paint(juce::Graphics &g) {
    if (connectionVisible)
        return;
    const auto face = characterBounds().toFloat();
    g.setGradientFill(juce::ColourGradient(juce::Colour(0xff172319), face.getTopLeft(), background,
                                           face.getBottomRight(), false));
    g.fillRoundedRectangle(face, 12);
    g.setColour(line);
    g.drawRoundedRectangle(face.reduced(.5f), 12, 1);
    g.setColour(green.withAlpha(.035f));
    for (float y = face.getY() + 2; y < face.getBottom(); y += 4)
        g.fillRect(face.getX(), y, face.getWidth(), 1.f);
    if (!avatar) {
        g.setColour(green);
        g.setFont(juce::Font(juce::FontOptions(24.f, juce::Font::bold)));
        g.drawText("TEALY", face.toNearestInt(), juce::Justification::centred);
    }
    g.setColour(secondary);
    g.setFont(juce::Font(juce::FontOptions(11.f)));
    g.drawText(voiceModeActive ? "PUSH TO TALK  /  LOCAL VOICE" : "YOUR SOUND, STEEPED.", 0,
               characterBounds().getBottom() + 6, 220, 20, juce::Justification::centred);
}
