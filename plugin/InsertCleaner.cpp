#include "InsertCleaner.h"
#include "NeuralCleaner.h"
#include <array>
#include <limits>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <cstdlib>
#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#include <string>
#else
#include <sys/stat.h>
#endif

namespace tea {
namespace {
constexpr uint64_t ringCapacity = 262144;
constexpr uint64_t cacheBytes = 256ull * 1024 * 1024;
juce::File takeDirectory() {
    auto base = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
#if JUCE_MAC
    base = base.getChildFile("Application Support");
#endif
    return base.getChildFile("TeaVOX Open/Cleaned Takes");
}
[[noreturn]] void fail(const juce::String &s) {
    throw std::runtime_error(s.toStdString());
}
void require(bool value, const juce::String &message) {
    if (!value)
        fail(message);
}
struct Take {
    juce::AudioBuffer<float> samples;
    double rate = 48000, start = 0;
    uint64_t id = 0;
};
juce::String canonical(const juce::File &f) {
#if defined(_WIN32)
    const auto path = f.getFullPathName();
    HANDLE handle =
        CreateFileW(path.toWideCharPointer(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return {};
    const DWORD needed = GetFinalPathNameByHandleW(handle, nullptr, 0, FILE_NAME_NORMALIZED);
    if (needed == 0) {
        CloseHandle(handle);
        return {};
    }
    std::wstring resolved(size_t(needed), L'\0');
    const DWORD length =
        GetFinalPathNameByHandleW(handle, resolved.data(), needed, FILE_NAME_NORMALIZED);
    CloseHandle(handle);
    if (length == 0 || length >= needed)
        return {};
    resolved.resize(length);
    if (resolved.rfind(L"\\\\?\\UNC\\", 0) == 0)
        resolved = L"\\\\" + resolved.substr(8);
    else if (resolved.rfind(L"\\\\?\\", 0) == 0)
        resolved.erase(0, 4);
    return juce::String(resolved.c_str());
#else
    char *path = ::realpath(f.getFullPathName().toRawUTF8(), nullptr);
    if (!path)
        return {};
    auto result = juce::String::fromUTF8(path);
    std::free(path);
    return result;
#endif
}
std::unique_ptr<juce::AudioFormatWriter> wavWriter(const juce::File &f, double rate, int channels) {
    std::unique_ptr<juce::OutputStream> stream = f.createOutputStream();
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        stream, juce::AudioFormatWriterOptions{}
                    .withSampleRate(rate)
                    .withNumChannels(channels)
                    .withBitsPerSample(32)
                    .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
    require(writer != nullptr, "Cannot create private capture file");
    return writer;
}
float interpolate(const float *samples, int frames, double position) noexcept {
    const int i = int(position);
    const float t = float(position - i);
    const float a = samples[std::max(0, i - 1)], b = samples[i],
                c = samples[std::min(frames - 1, i + 1)], d = samples[std::min(frames - 1, i + 2)];
    return b + .5f * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)));
}
} // namespace
struct InsertCleaner::Impl {
    enum class Command { None, Clean, Cancel, Clear, Restore };
    enum Error { NoError, NoClock, Overflow, RateChanged, InvalidInput };
    struct Request {
        Command command = Command::None;
        juce::File file;
        double start = 0;
        float reduction = 12;
        uint64_t serial = 0;
    };
    std::array<std::vector<float>, 2> ring;
    std::atomic<uint64_t> writePosition{0}, readPosition{0}, captureFrames{0};
    std::atomic<State> state{State::Idle};
    std::atomic<double> rate{0}, captureRate{0}, captureStart{0}, progress{0};
    std::atomic<int> channels{2}, captureChannels{0}, error{NoError};
    std::atomic<bool> finish{false};
    std::atomic<uint32_t> lastCallbackMs{0};
    // Sequential consistency protects cache reclamation: callbacks register before
    // loading the pointer; the worker exchanges it before checking for zero readers.
    std::atomic<unsigned> callbacks{0};
    std::atomic<Take *> published{nullptr};
    std::atomic<uint64_t> commandSerial{0}, formatRevision{0}, captureRevision{0};
    // Preparing the same format still starts a new playback timeline. Keep
    // capture format changes separate and let only the audio thread touch preview.
    std::atomic<bool> discardPreview{false};
    mutable juce::CriticalSection control;
    Request request;
    juce::String text{"Ready to clean a played section"};
    Snapshot saved;
    int64_t expectedSample = 0; // audio thread only
    uint64_t lastTakeId = 0;    // audio thread only
    float enableMix = 0;        // audio thread only
    // Keep only the next 5 ms in the take's original sample domain. The
    // worker may unpublish and destroy the entire take between callbacks.
    // One source sample before the range and two after it support cubic reads.
    struct ReleasePreview {
        static constexpr int capacity = 192000 / 200 + 4;
        std::array<std::array<float, capacity>, 2> samples{};
        int count = 0, first = 0, length = 0, sourceChannels = 0, outputChannels = 0;
        double position = 0, sourceRate = 0, outputRate = 0;
        int64_t next = 0;

        void save(const Take &take, double at, int64_t nextFrame, double rateHz, int outputs) noexcept {
            count = 0;
            length = take.samples.getNumSamples();
            if (!(at >= 0 && at < length))
                return;
            sourceRate = take.rate;
            outputRate = rateHz;
            outputChannels = outputs;
            sourceChannels = take.samples.getNumChannels();
            first = std::max(0, int(at) - 1);
            count = std::min(length - first, int(std::ceil(sourceRate * .005)) + 4);
            jassert(count <= capacity); // loadTake limits cached audio to 192 kHz.
            for (int c = 0; c < sourceChannels; ++c)
                std::copy_n(take.samples.getReadPointer(c) + first, count, samples[size_t(c)].data());
            position = at;
            next = nextFrame;
        }
    } preview;

    static float edgeGain(double at, int length, double rateHz) noexcept {
        const double edge = std::max(1.0, rateHz * .005);
        return float(std::max(0.0, std::min({1.0, at / edge, (double(length) - 1 - at) / edge})));
    }
    static void mixFrame(float *const *audio, int outputs, int i, const float *left, const float *right,
                         int count, double position, float blend) noexcept {
        const float l = interpolate(left, count, position);
        const float r = right ? interpolate(right, count, position) : l;
        for (int c = 0; c < outputs; ++c) {
            const float cleaned = outputs == 1 && right ? .5f * (l + r) : (c == 0 ? l : r);
            audio[c][i] += (cleaned - audio[c][i]) * blend;
        }
    }
    Impl() {
        for (auto &channel : ring)
            channel.resize(ringCapacity);
    }
    void enqueue(Command command, const juce::File &file = {}, double start = 0, float reduction = 12) {
        const juce::ScopedLock lock(control);
        request = {command, file, start, reduction, commandSerial.load() + 1};
        state.store(State::Idle); // stop an old capture before its ring can be reset
        if (command == Command::Clear || command == Command::Restore) {
            published.store(nullptr);
            saved =
                command == Command::Restore && std::isfinite(start) ? Snapshot{file, start} : Snapshot{};
        }
        text = command == Command::Clean     ? "Arming cleanup - play the section"
               : command == Command::Restore ? "Loading saved cleanup"
               : command == Command::Clear   ? "Cleanup removed"
                                             : "Cancelling cleanup";
        commandSerial.store(request.serial);
    }
    void setState(uint64_t serial, State value, const juce::String &message) {
        const juce::ScopedLock lock(control);
        if (commandSerial.load() != serial)
            return;
        text = message;
        state.store(value);
    }
    void callbackFailure(Error value) noexcept {
        error.store(value);
        auto expected = State::Capturing;
        if (!state.compare_exchange_strong(expected, State::Failed)) {
            expected = State::Armed;
            state.compare_exchange_strong(expected, State::Failed);
        }
    }
    void process(float *const *audio, int numChannels, int frames, std::optional<int64_t> hostSample,
                 bool playing) noexcept {
        callbacks.fetch_add(1);
        struct Exit {
            std::atomic<unsigned> &count;
            ~Exit() { count.fetch_sub(1); }
        } exit{callbacks};
        if (!audio || frames <= 0 || numChannels < 1)
            return;
        const double hostRate = rate.load();
        auto current = state.load();
        if (current == State::Armed) {
            if (!hostSample) {
                callbackFailure(NoClock);
                current = State::Failed;
            } else if (playing) {
                if (!std::isfinite(hostRate) || hostRate < 8000 || hostRate > 192000) {
                    callbackFailure(InvalidInput);
                    current = State::Failed;
                } else {
                    captureRate.store(hostRate);
                    captureChannels.store(std::min({2, numChannels, channels.load()}));
                    captureStart.store(double(*hostSample) / hostRate);
                    captureRevision.store(formatRevision.load());
                    expectedSample = *hostSample;
                    lastCallbackMs.store(juce::Time::getMillisecondCounter());
                    auto expected = State::Armed;
                    if (state.compare_exchange_strong(expected, State::Capturing))
                        current = State::Capturing;
                    else
                        current = expected;
                }
            }
        }
        if (current == State::Capturing) {
            lastCallbackMs.store(juce::Time::getMillisecondCounter());
            const int ch = captureChannels.load();
            if (hostRate != captureRate.load() || numChannels < ch ||
                formatRevision.load() != captureRevision.load()) {
                callbackFailure(RateChanged);
            } else if (!hostSample) {
                callbackFailure(NoClock);
            } else if (!playing || *hostSample != expectedSample || finish.load()) {
                auto expected = State::Capturing;
                state.compare_exchange_strong(expected, State::Processing);
            } else {
                const auto total = captureFrames.load();
                const auto limit =
                    std::min(uint64_t(hostRate * 600), cacheBytes / (sizeof(float) * uint64_t(ch)));
                const auto n = std::min(uint64_t(frames), limit - total);
                const auto w = writePosition.load(std::memory_order_relaxed),
                           r = readPosition.load(std::memory_order_acquire);
                if (n > ringCapacity - (w - r)) {
                    callbackFailure(Overflow);
                } else {
                    const auto offset = w % ringCapacity, first = std::min(n, ringCapacity - offset);
                    for (int c = 0; c < ch; ++c) {
                        std::memcpy(ring[size_t(c)].data() + offset, audio[c],
                                    size_t(first) * sizeof(float));
                        if (n > first)
                            std::memcpy(ring[size_t(c)].data(), audio[c] + first,
                                        size_t(n - first) * sizeof(float));
                    }
                    writePosition.store(w + n, std::memory_order_release);
                    captureFrames.store(total + n);
                    expectedSample += int64_t(n);
                    if (total + n >= limit) {
                        auto expected = State::Capturing;
                        state.compare_exchange_strong(expected, State::Processing);
                    }
                }
            }
        }
        // Capture is above replacement: another cleanup always receives the raw input.
        const auto *take = published.load();
        if (!playing || !hostSample || !std::isfinite(hostRate) || hostRate <= 0 ||
            *hostSample > std::numeric_limits<int64_t>::max() - frames) {
            preview.count = 0;
            return;
        }
        if (!take && preview.count == 0)
            return;
        if (discardPreview.exchange(false))
            preview.count = 0;
        const float ramp = float(1 / std::max(1.0, hostRate * .005));
        int first = 0;
        const auto nextId = take ? take->id : 0;
        if (nextId != lastTakeId) {
            // Only continue at the adjacent timeline position and unchanged format.
            // Seeks and transport stops must never replay a removed take.
            if (preview.count && preview.next == *hostSample && preview.outputRate == hostRate &&
                preview.outputChannels == numChannels) {
                while (first < frames && enableMix > 0 && preview.position < preview.length) {
                    const double local = preview.position - preview.first;
                    if (local < 0 || local >= preview.count)
                        break;
                    enableMix = std::max(0.f, enableMix - ramp);
                    mixFrame(audio, numChannels, first, preview.samples[0].data(),
                             preview.sourceChannels == 2 ? preview.samples[1].data() : nullptr,
                             preview.count, local,
                             enableMix * edgeGain(preview.position, preview.length, preview.sourceRate));
                    ++first;
                    preview.position += preview.sourceRate / hostRate;
                }
                if (first == frames) {
                    preview.next += frames;
                    return;
                }
            }
            lastTakeId = nextId;
            enableMix = 0;
            preview.count = 0;
        }
        if (!take)
            return;
        double position = (double(*hostSample + first) / hostRate - take->start) * take->rate;
        const double step = take->rate / hostRate;
        const int length = take->samples.getNumSamples();
        const float *left = take->samples.getReadPointer(0);
        const float *right =
            take->samples.getNumChannels() == 2 ? take->samples.getReadPointer(1) : nullptr;
        for (int i = first; i < frames; ++i, position += step) {
            // Small arithmetic round-off at integer clock boundaries must not skip frame0.
            if (position < 0 && position > -.00001)
                position = 0;
            if (position < 0 || position >= length)
                continue;
            enableMix = std::min(1.0f, enableMix + ramp);
            mixFrame(audio, numChannels, i, left, right, length, position,
                     enableMix * edgeGain(position, length, take->rate));
        }
        preview.save(*take, position, *hostSample + frames, hostRate, numChannels);
    }
};
InsertCleaner::InsertCleaner() : Thread("TeaVOX insert cleanup"), impl(std::make_unique<Impl>()) {
    startThread();
}
InsertCleaner::~InsertCleaner() {
    signalThreadShouldExit();
    notify();
    waitForThreadToExit(-1);
}
void InsertCleaner::invalidatePreview() noexcept {
    impl->discardPreview.store(true, std::memory_order_release);
}
void InsertCleaner::prepare(double rate, int channels) {
    invalidatePreview();
    const auto previousRate = impl->rate.exchange(rate);
    const auto previousChannels = impl->channels.exchange(juce::jlimit(1, 2, channels));
    if (previousRate != rate || previousChannels != juce::jlimit(1, 2, channels)) {
        impl->formatRevision.fetch_add(1);
        if (impl->state.load() == State::Capturing)
            impl->callbackFailure(Impl::RateChanged);
    }
}
void InsertCleaner::process(float *const *audio, int channels, int frames,
                            std::optional<int64_t> hostSample, bool playing) noexcept {
    impl->process(audio, channels, frames, hostSample, playing);
}
void InsertCleaner::requestClean(const juce::File &helper, float reduction) {
    impl->enqueue(Impl::Command::Clean, helper, 0, reduction);
    notify();
}
void InsertCleaner::finishCapture() {
    impl->finish.store(true);
    notify();
}
void InsertCleaner::cancel() {
    impl->enqueue(Impl::Command::Cancel);
    notify();
}
void InsertCleaner::clear() {
    impl->enqueue(Impl::Command::Clear);
    notify();
}
juce::String InsertCleaner::status() const {
    const juce::ScopedLock lock(impl->control);
    if (impl->state.load() == State::Capturing) {
        const double rate = impl->captureRate.load();
        return "Capturing " + juce::String(rate > 0 ? double(impl->captureFrames.load()) / rate : 0, 1) +
               " s — stop playback or press Finish";
    }
    return impl->text;
}
InsertCleaner::State InsertCleaner::state() const noexcept {
    return impl->state.load();
}
double InsertCleaner::progress() const noexcept {
    return impl->progress.load();
}
bool InsertCleaner::hasCleanup() const noexcept {
    return impl->published.load() != nullptr;
}
InsertCleaner::Snapshot InsertCleaner::snapshot() const {
    const juce::ScopedLock lock(impl->control);
    return impl->saved;
}
juce::File InsertCleaner::savedFile() const {
    return snapshot().file;
}
double InsertCleaner::startSeconds() const {
    return snapshot().startSeconds;
}
void InsertCleaner::restore(const juce::File &file, double start) {
    impl->enqueue(Impl::Command::Restore, file, start);
    notify();
}
void InsertCleaner::run() {
    auto &p = *impl;
    uint64_t serial = 0, takeId = 0;
    bool session = false;
    Impl::Request request;
    std::unique_ptr<Take> cache;
    std::unique_ptr<juce::AudioFormatWriter> writer;
    juce::File rawFile, newFile;
    juce::AudioBuffer<float> writeBuffer;
    auto quiesce = [&] {
        while (p.callbacks.load() != 0)
            juce::Thread::sleep(1);
    };
    auto discardCapture = [&] {
        writer.reset();
        if (rawFile != juce::File{})
            rawFile.deleteFile();
        rawFile = juce::File{};
        session = false;
    };
    auto reclaim = [&] {
        p.published.store(nullptr);
        quiesce();
        cache.reset();
    };
    auto alive = [&] { return !threadShouldExit() && p.commandSerial.load() == serial; };
    auto loadTake = [&](const juce::File &file, double start) {
        require(std::isfinite(start), "Saved cleanup has an invalid timeline start");
        const auto parent = canonical(takeDirectory()), actual = canonical(file);
        require(parent.isNotEmpty() && actual.isNotEmpty() &&
                    juce::File(actual).getParentDirectory() == juce::File(parent) &&
                    file.hasFileExtension("wav") && file.getFileName().startsWith("take-"),
                "Saved cleanup is missing or outside the private Cleaned Takes directory");
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(file));
        require(reader && reader->lengthInSamples > 0 && reader->numChannels >= 1 &&
                    reader->numChannels <= 2 && reader->sampleRate >= 8000 &&
                    reader->sampleRate <= 192000,
                "Saved cleanup is not supported mono/stereo audio");
        require(uint64_t(reader->lengthInSamples) <= cacheBytes / (sizeof(float) * reader->numChannels),
                "Saved cleanup exceeds the 256 MiB playback cache");
        auto take = std::make_unique<Take>();
        take->rate = reader->sampleRate;
        take->start = start;
        take->id = ++takeId;
        const auto frames = int(reader->lengthInSamples);
        take->samples.setSize(int(reader->numChannels), frames);
        for (int pos = 0; pos < frames; pos += 4096) {
            require(alive(), "Cancelled");
            const int n = std::min(4096, frames - pos);
            require(reader->read(&take->samples, pos, n, pos, true, true), "Cannot read saved cleanup");
            for (int c = 0; c < take->samples.getNumChannels(); ++c)
                for (int i = pos; i < pos + n; ++i)
                    require(std::isfinite(take->samples.getSample(c, i)),
                            "Saved cleanup contains invalid audio");
        }
        return take;
    };
    auto publish = [&](std::unique_ptr<Take> take, const juce::File &file, double start) {
        std::unique_ptr<Take> old;
        {
            const juce::ScopedLock lock(p.control);
            if (!alive())
                return false;
            old = std::move(cache);
            cache = std::move(take);
            p.saved = {file, start};
            p.published.store(cache.get());
            p.text = "Cleaned section ready - replay to hear it";
            p.progress.store(1);
            p.state.store(State::Ready);
        }
        quiesce();
        old.reset();
        return true;
    };
    while (!threadShouldExit()) {
        try {
            if (p.commandSerial.load() != serial) {
                {
                    const juce::ScopedLock lock(p.control);
                    request = p.request;
                    serial = request.serial;
                }
                // enqueue stopped the prior capture; wait for its last copy to complete.
                quiesce();
                discardCapture();
                if (request.command == Impl::Command::Clear || request.command == Impl::Command::Restore)
                    reclaim();
                p.progress.store(0);
                if (request.command == Impl::Command::Clean) {
                    require(request.file.existsAsFile(), "Neural cleanup helper is unavailable");
                    require(std::isfinite(request.reduction), "Invalid cleanup strength");
                    p.writePosition.store(0);
                    p.readPosition.store(0);
                    p.captureFrames.store(0);
                    p.error.store(Impl::NoError);
                    p.finish.store(false);
                    session = true;
                    p.setState(serial, State::Armed,
                               "Play the vocal section to capture - press Finish when done");
                } else if (request.command == Impl::Command::Restore) {
                    p.setState(serial, State::Processing, "Loading saved cleanup");
                    auto loaded = loadTake(request.file, request.start);
                    publish(std::move(loaded), request.file, request.start);
                } else {
                    p.setState(serial, p.published.load() ? State::Ready : State::Idle,
                               request.command == Impl::Command::Cancel ? "Cleanup cancelled"
                                                                        : "Cleanup removed");
                }
            }
            auto state = p.state.load();
            if (session && state == State::Armed && p.finish.load())
                fail("No audio captured - play the section first");
            if (session && state == State::Capturing &&
                (p.rate.load() != p.captureRate.load() ||
                 p.formatRevision.load() != p.captureRevision.load())) {
                p.callbackFailure(Impl::RateChanged);
                state = p.state.load();
            }
            if (session && state == State::Capturing) {
                {
                    const juce::ScopedLock lock(p.control);
                    if (alive())
                        p.text = "Capturing incoming vocal - stop playback or press Finish";
                }
                if (p.finish.load() ||
                    uint32_t(juce::Time::getMillisecondCounter() - p.lastCallbackMs.load()) > 1000) {
                    auto expected = State::Capturing;
                    p.state.compare_exchange_strong(expected, State::Processing);
                    state = p.state.load();
                }
            }
            if (session && state == State::Failed) {
                switch (p.error.load()) {
                case Impl::NoClock:
                    fail("The host must provide a sample timeline - enable playback and try again");
                case Impl::Overflow:
                    fail("Capture could not keep up - replay a shorter section at normal speed");
                case Impl::RateChanged:
                    fail("Audio format changed during capture - play the section again");
                default:
                    fail("Capture is unavailable at this host sample rate");
                }
            }
            if (session && (state == State::Capturing || state == State::Processing)) {
                if (state == State::Processing)
                    quiesce();
                const auto ch = p.captureChannels.load();
                if (!writer) {
                    require(ch >= 1 && ch <= 2, "No valid audio captured");
                    auto directory = takeDirectory();
                    require(directory.createDirectory().wasOk(),
                            "Cannot create private Cleaned Takes directory");
#if !defined(_WIN32)
                    ::chmod(directory.getFullPathName().toRawUTF8(), 0700);
#endif
                    rawFile = directory.getChildFile(".capture-" + juce::Uuid().toString() + ".wav");
                    writer = wavWriter(rawFile, p.captureRate.load(), ch);
#if !defined(_WIN32)
                    ::chmod(rawFile.getFullPathName().toRawUTF8(), 0600);
#endif
                    writeBuffer.setSize(ch, 4096);
                }
                auto r = p.readPosition.load(std::memory_order_relaxed);
                for (;;) {
                    if (!alive())
                        break;
                    const auto available = p.writePosition.load(std::memory_order_acquire) - r;
                    if (!available)
                        break;
                    const auto n = std::min<uint64_t>(4096, available), offset = r % ringCapacity,
                               first = std::min(n, ringCapacity - offset);
                    for (int c = 0; c < ch; ++c) {
                        auto *dst = writeBuffer.getWritePointer(c);
                        std::memcpy(dst, p.ring[size_t(c)].data() + offset,
                                    size_t(first) * sizeof(float));
                        if (n > first)
                            std::memcpy(dst + first, p.ring[size_t(c)].data(),
                                        size_t(n - first) * sizeof(float));
                        for (uint64_t i = 0; i < n; ++i)
                            require(std::isfinite(dst[i]), "Captured input contains invalid audio");
                    }
                    require(writer->writeFromAudioSampleBuffer(writeBuffer, 0, int(n)),
                            "Cannot write captured audio - check free disk space");
                    r += n;
                    p.readPosition.store(r, std::memory_order_release);
                }
                if (!alive())
                    continue;
                if (state == State::Processing) {
                    require(r > 0, "No audio was captured");
                    writer.reset();
                    newFile = takeDirectory().getChildFile("take-" + juce::Uuid().toString() + ".wav");
                    p.setState(serial, State::Processing,
                               "Cleaning the captured vocal - replay when ready");
                    p.progress.store(-1);
                    NeuralCleanerJob job(rawFile, newFile, request.file,
                                         juce::jlimit(6.0f, 24.0f, request.reduction));
                    job.startThread();
                    while (job.isThreadRunning()) {
                        if (!alive())
                            job.cancel();
                        else
                            p.progress.store(job.progress.load());
                        wait(10);
                    }
                    job.waitForThreadToExit(-1);
                    rawFile.deleteFile();
                    rawFile = juce::File{};
                    session = false;
                    if (!alive()) {
                        newFile.deleteFile();
                        newFile = juce::File{};
                        continue;
                    }
                    require(job.succeeded(), job.status());
#if !defined(_WIN32)
                    ::chmod(newFile.getFullPathName().toRawUTF8(), 0600);
#endif
                    const double start = p.captureStart.load();
                    auto loaded = loadTake(newFile, start);
                    if (!publish(std::move(loaded), newFile, start))
                        newFile.deleteFile();
                    newFile = juce::File{};
                }
            }
        } catch (const std::exception &error) {
            discardCapture();
            if (newFile != juce::File{})
                newFile.deleteFile();
            newFile = juce::File{};
            {
                const juce::ScopedLock lock(p.control);
                if (p.commandSerial.load() == serial && request.command == Impl::Command::Restore)
                    p.saved = {};
            }
            p.setState(serial, State::Failed, juce::String::fromUTF8(error.what()));
        }
        const auto waitingState = p.state.load();
        wait(session && (waitingState == State::Armed || waitingState == State::Capturing ||
                         waitingState == State::Processing)
                 ? 4
                 : 250);
    }
    discardCapture();
    if (newFile != juce::File{})
        newFile.deleteFile();
    reclaim();
}
} // namespace tea
