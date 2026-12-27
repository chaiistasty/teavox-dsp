// Direct product UI + real neural model check; VST3 loading is validated separately.
void insertButtonCheck(const juce::File &input, const juce::File &output) {
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(input));
    require(reader != nullptr, "Cannot read input");
    TeaVoxProcessor p;
    disable(p);
    set(p, "gate.enabled", 0);
    p.prepareToPlay(reader->sampleRate, 512);
    struct Head : juce::AudioPlayHead {
        int64_t at = 0;
        bool playing = false;
        juce::Optional<PositionInfo> getPosition() const override {
            PositionInfo p;
            p.setTimeInSamples(at);
            p.setIsPlaying(playing);
            return p;
        }
    } head;
    p.setPlayHead(&head);
    std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
    showVocalCleaner(p, *editor);
    juce::Component::SafePointer<juce::DialogWindow> dialog;
    auto &desktop = juce::Desktop::getInstance();
    for (int i = 0; i < desktop.getNumComponents(); ++i)
        if (auto *w = dynamic_cast<juce::DialogWindow *>(desktop.getComponent(i)))
            if (w->getContentComponent() && w->getContentComponent()->getName() == "Vocal cleaner")
                dialog = w;
    require(dialog != nullptr, "Cleaner dialog missing");
    auto *panel = dialog->getContentComponent();
    const auto find = [](auto &&self, juce::Component &c) -> juce::Button * {
        if (auto *b = dynamic_cast<juce::Button *>(&c); b && b->getButtonText() == "Clean up")
            return b;
        for (auto *child : c.getChildren())
            if (auto *b = self(self, *child))
                return b;
        return nullptr;
    };
    auto *clean = find(find, *panel);
    require(clean && bool(clean->onClick), "Clean up button missing");
    clean->onClick();
    const auto wait = [&](tea::InsertCleaner::State state) {
        for (int i = 0; i < 30000; ++i) {
            juce::Timer::callPendingTimersSynchronously();
            if (p.insertCleaner.state() == state)
                return;
            if (p.insertCleaner.state() == tea::InsertCleaner::State::Failed)
                throw std::runtime_error(p.insertCleaner.status().toStdString());
            juce::Thread::sleep(20);
        }
        throw std::runtime_error("Insert validation timeout");
    };
    wait(tea::InsertCleaner::State::Armed);
    head.playing = true;
    juce::AudioBuffer<float> b(2, 512);
    for (int64_t at = 0; at < reader->lengthInSamples; at += 512) {
        head.at = at;
        b.clear();
        require(reader->read(&b, 0, int(std::min<int64_t>(512, reader->lengthInSamples - at)), at, true,
                             true),
                "Input read failed");
        process(p, b);
        if ((at / 512) % 8 == 0)
            juce::Thread::sleep(2);
    }
    head.playing = false;
    b.clear();
    process(p, b);
    wait(tea::InsertCleaner::State::Ready);
    std::cout << p.insertCleaner.status() << std::endl;
    auto image = panel->createComponentSnapshot(panel->getLocalBounds(), true, 1.5f);
    auto screenshot = output.getSiblingFile("insert-cleaner-ready.png");
    screenshot.deleteFile();
    auto shot = screenshot.createOutputStream();
    juce::PNGImageFormat png;
    require(shot && png.writeImageToStream(image, *shot), "Screenshot failed");
    shot.reset();
    const auto saved = p.insertCleaner.snapshot();
    juce::MemoryBlock state;
    p.getStateInformation(state);
    p.setStateInformation(state.getData(), int(state.getSize()));
    wait(tea::InsertCleaner::State::Ready);
    editor.reset();
    if (dialog != nullptr)
        delete dialog.getComponent();
    p.reset();
    head.playing = true;
    output.deleteFile();
    std::unique_ptr<juce::OutputStream> stream = output.createOutputStream();
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        stream, juce::AudioFormatWriterOptions{}
                    .withSampleRate(reader->sampleRate)
                    .withNumChannels(2)
                    .withBitsPerSample(32)
                    .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
    require(writer != nullptr, "Cannot write output");
    auto frames = reader->lengthInSamples + p.getLatencySamples();
    for (int64_t at = 0; at < frames; at += 512) {
        head.at = at;
        b.clear();
        const int n = int(std::min<int64_t>(512, frames - at));
        if (at < reader->lengthInSamples)
            reader->read(&b, 0, int(std::min<int64_t>(512, reader->lengthInSamples - at)), at, true,
                         true);
        process(p, b);
        require(writer->writeFromAudioSampleBuffer(b, 0, n), "Output write failed");
    }
    std::cout << "PASS real Clean up button, capture, local neural model, project recall, editor "
                 "closure and automatic replay; latency="
              << p.getLatencySamples() << std::endl;
    p.insertCleaner.clear();
    saved.file.deleteFile();
    p.setPlayHead(nullptr);
}
