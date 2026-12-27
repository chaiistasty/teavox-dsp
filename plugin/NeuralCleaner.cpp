#include "NeuralCleaner.h"
#include <algorithm>
#include <cmath>
#include <vector>
#include <string>
#include <stdexcept>
#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#include <cstdio>
extern char **environ;
#endif
namespace tea {
namespace {
[[noreturn]] void fail(const juce::String &s) {
    throw std::runtime_error(s.toStdString());
}
void require(bool b, const juce::String &s) {
    if (!b)
        fail(s);
}
void cancelled(juce::Thread &thread) {
    if (thread.threadShouldExit())
        fail("Cancelled");
}
std::unique_ptr<juce::AudioFormatWriter> writerFor(const juce::File &file, double rate, int channels) {
    std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
    juce::WavAudioFormat wav;
    auto w = wav.createWriterFor(
        stream, juce::AudioFormatWriterOptions{}
                    .withSampleRate(rate)
                    .withNumChannels(channels)
                    .withBitsPerSample(32)
                    .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
    require(w != nullptr, "Cannot create temporary WAV");
    return w;
}
// Symmetric, zero-delay windowed sinc. Input is read a bounded block + FIR halo at
// a time. The adaptive low-pass prevents aliasing when reducing 192kHz to 48kHz.
// Kernel phase quantisation is <= 1/4096 input sample; channels share positions.
void resample(juce::AudioFormatReader &reader, juce::AudioFormatWriter &writer, double outputRate,
              juce::int64 frames, juce::Thread &thread, std::atomic<double> &progress, double begin,
              double extent) {
    const int channels = int(reader.numChannels), block = 4096, phases = 2048;
    const double step = reader.sampleRate / outputRate, cutoff = .94 * std::min(1.0, 1.0 / step);
    const int radius = int(std::ceil(32 * std::max(1.0, step))), taps = radius * 2;
    std::vector<float> kernels;
    if (reader.sampleRate != outputRate) {
        kernels.resize(size_t(phases * taps));
        for (int p = 0; p < phases; ++p) {
            double sum = 0;
            const double frac = double(p) / phases;
            for (int k = 0; k < taps; ++k) {
                const double x = k - radius + 1 - frac;
                const double z = juce::MathConstants<double>::pi * x * cutoff;
                const double window =
                    std::abs(x) < radius
                        ? .42 + .5 * std::cos(juce::MathConstants<double>::pi * x / radius) +
                              .08 * std::cos(2 * juce::MathConstants<double>::pi * x / radius)
                        : 0;
                const double v = cutoff * (std::abs(z) < 1e-12 ? 1 : std::sin(z) / z) * window;
                kernels[size_t(p * taps + k)] = float(v);
                sum += v;
            }
            for (int k = 0; k < taps; ++k)
                kernels[size_t(p * taps + k)] /= float(sum);
        }
    }
    juce::AudioBuffer<float> output(channels, block), source;
    for (juce::int64 pos = 0; pos < frames; pos += block) {
        cancelled(thread);
        const int count = int(std::min<juce::int64>(block, frames - pos));
        output.clear();
        auto start = juce::int64(std::floor(double(pos) * step)) - radius;
        auto end = juce::int64(std::ceil(double(pos + count) * step)) + radius + 2;
        const auto readStart = std::max<juce::int64>(0, start),
                   readEnd = std::min(reader.lengthInSamples, end);
        if (readEnd > readStart) {
            const int n = int(readEnd - readStart);
            source.setSize(channels, n, false, false, true);
            require(reader.read(&source, 0, n, readStart, true, true), "Failed to read audio samples");
            for (int c = 0; c < channels; ++c)
                for (int i = 0; i < n; ++i)
                    require(std::isfinite(source.getSample(c, i)), "Audio contains non-finite samples");
            for (int i = 0; i < count; ++i) {
                const double location = double(pos + i) * step;
                auto base = juce::int64(std::floor(location));
                int phase = int(std::floor((location - double(base)) * phases + .5));
                if (phase == phases) {
                    phase = 0;
                    ++base;
                }
                for (int c = 0; c < channels; ++c) {
                    double value = 0;
                    if (reader.sampleRate == outputRate) {
                        if (base >= readStart && base < readEnd)
                            value = source.getSample(c, int(base - readStart));
                    } else {
                        const auto *kernel = kernels.data() + phase * taps;
                        const auto *samples = source.getReadPointer(c);
                        for (int k = 0; k < taps; ++k) {
                            const auto index = base + k - radius + 1;
                            if (index >= readStart && index < readEnd)
                                value += samples[index - readStart] * kernel[k];
                        }
                    }
                    require(std::isfinite(value), "Non-finite resampling result");
                    output.setSample(c, i, float(value));
                }
            }
        }
        require(writer.writeFromAudioSampleBuffer(output, 0, count),
                "Unable to write audio (disk full?)");
        progress.store(begin + extent * double(pos + count) / double(frames));
    }
}
struct TempDirectory {
    juce::File file;
    ~TempDirectory() { file.deleteRecursively(); }
};
// No shell, no network, and no stdout pipe that can fill and stall inference.
// The child owns no UI or audio resources; cancellation always reaps it.
void infer(const juce::File &helper, const juce::File &input, const juce::File &output,
           const juce::File &log, float reduction, juce::Thread &thread) {
    juce::StringArray args{helper.getFullPathName(),
                           "-D",
                           "--atten-lim-db",
                           juce::String(reduction, 2),
                           "--reduce-mask",
                           "1",
                           "-o",
                           output.getFullPathName(),
                           input.getFullPathName()};
#if defined(_WIN32)
    auto quote = [](const std::wstring &value) {
        std::wstring result(1, L'"');
        size_t slashes = 0;
        for (const auto character : value) {
            if (character == L'\\') {
                ++slashes;
                continue;
            }
            if (character == L'"') {
                result.append(slashes * 2 + 1, L'\\');
                result += character;
                slashes = 0;
                continue;
            }
            result.append(slashes, L'\\');
            slashes = 0;
            result += character;
        }
        result.append(slashes * 2, L'\\');
        result += L'"';
        return result;
    };
    std::wstring command = quote(args[0].toWideCharPointer());
    for (int i = 1; i < args.size(); ++i) {
        command += L' ';
        command += quote(args[i].toWideCharPointer());
    }
    std::vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');
    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    const auto logPath = log.getFullPathName();
    HANDLE outputHandle = CreateFileW(logPath.toWideCharPointer(), GENERIC_WRITE, FILE_SHARE_READ,
                                      &security, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(outputHandle != INVALID_HANDLE_VALUE, "Cannot create neural cleaner log");
    HANDLE inputHandle = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security,
                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (inputHandle == INVALID_HANDLE_VALUE) {
        CloseHandle(outputHandle);
        fail("Cannot open neural cleaner input stream");
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = inputHandle;
    startup.hStdOutput = outputHandle;
    startup.hStdError = outputHandle;
    PROCESS_INFORMATION process{};
    const auto executable = args[0].toWideCharPointer();
    const BOOL started = CreateProcessW(executable, mutableCommand.data(), nullptr, nullptr, TRUE,
                                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
    const DWORD launchError = started ? ERROR_SUCCESS : GetLastError();
    CloseHandle(inputHandle);
    CloseHandle(outputHandle);
    require(started != FALSE,
            "Cannot launch neural cleaner (Windows error " + juce::String(int(launchError)) + ")");
    CloseHandle(process.hThread);
    for (;;) {
        const auto result = WaitForSingleObject(process.hProcess, 25);
        if (result == WAIT_OBJECT_0)
            break;
        if (result != WAIT_TIMEOUT) {
            CloseHandle(process.hProcess);
            fail("Cannot wait for neural cleaner");
        }
        if (thread.threadShouldExit()) {
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, INFINITE);
            CloseHandle(process.hProcess);
            fail("Cancelled");
        }
    }
    DWORD status = 1;
    GetExitCodeProcess(process.hProcess, &status);
    CloseHandle(process.hProcess);
    cancelled(thread);
    if (status != 0) {
        auto stream = log.createInputStream();
        juce::String tail;
        if (stream) {
            stream->setPosition(std::max<juce::int64>(0, stream->getTotalLength() - 8192));
            tail = stream->readEntireStreamAsString();
        }
        fail("Neural cleaner failed: " + tail.trim());
    }
#else
    std::vector<std::string> strings;
    for (const auto &s : args)
        strings.push_back(s.toStdString());
    std::vector<char *> argv;
    for (auto &s : strings)
        argv.push_back(s.data());
    argv.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    require(posix_spawn_file_actions_init(&actions) == 0, "Cannot initialise neural process");
    const int openResult = posix_spawn_file_actions_addopen(
        &actions, STDOUT_FILENO, log.getFullPathName().toRawUTF8(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    const int dupResult = posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
    pid_t pid = 0;
    const int started = (openResult || dupResult)
                            ? EINVAL
                            : posix_spawn(&pid, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    require(started == 0, "Cannot launch neural cleaner: " + juce::String(std::strerror(started)));
    int status = 0;
    for (;;) {
        const auto r = waitpid(pid, &status, WNOHANG);
        if (r == pid)
            break;
        if (r < 0 && errno != EINTR)
            fail("Cannot wait for neural cleaner");
        if (thread.threadShouldExit()) {
            kill(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
            }
            fail("Cancelled");
        }
        juce::Thread::sleep(25);
    }
    cancelled(thread);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        auto stream = log.createInputStream();
        juce::String tail;
        if (stream) {
            stream->setPosition(std::max<juce::int64>(0, stream->getTotalLength() - 8192));
            tail = stream->readEntireStreamAsString();
        }
        fail("Neural cleaner failed: " + tail.trim());
    }
#endif
}
bool publishExclusive(const juce::File &from, const juce::File &to) {
#if JUCE_MAC
    return ::renamex_np(from.getFullPathName().toRawUTF8(), to.getFullPathName().toRawUTF8(),
                        RENAME_EXCL) == 0;
#elif defined(_WIN32)
    return MoveFileW(from.getFullPathName().toWideCharPointer(),
                     to.getFullPathName().toWideCharPointer()) != FALSE;
#else
    // Same filesystem atomic publication without replacing an existing directory entry.
    if (::link(from.getFullPathName().toRawUTF8(), to.getFullPathName().toRawUTF8()) != 0)
        return false;
    ::unlink(from.getFullPathName().toRawUTF8());
    return true;
#endif
}
} // namespace
NeuralCleanerJob::NeuralCleanerJob(juce::File i, juce::File o, juce::File h, float r)
    : Thread("TeaVOX neural cleaner"), inputFile(std::move(i)), outputFile(std::move(o)),
      helperFile(std::move(h)), reduction(r) {}
NeuralCleanerJob::~NeuralCleanerJob() {
    cancel();
    waitForThreadToExit(-1);
}
void NeuralCleanerJob::cancel() {
    signalThreadShouldExit();
}
juce::String NeuralCleanerJob::status() const {
    const juce::ScopedLock l(stateLock);
    return statusText;
}
juce::File NeuralCleanerJob::result() const {
    const juce::ScopedLock l(stateLock);
    return resultFile;
}
void NeuralCleanerJob::setStatus(const juce::String &s) {
    const juce::ScopedLock l(stateLock);
    statusText = s;
}
void NeuralCleanerJob::run() {
    try {
        success.store(false);
        {
            const juce::ScopedLock l(stateLock);
            resultFile = juce::File{};
        }
        progress.store(0);
        cancelled(*this);
        require(inputFile != outputFile, "Choose a new output file; the source is never replaced");
        require(!outputFile.exists(), "Output already exists; choose a new filename");
        require(outputFile.hasFileExtension("wav"), "Output must be a WAV file");
        require(inputFile.existsAsFile(), "Input file is missing");
        require(helperFile.existsAsFile(), "Neural cleaner helper is missing");
        require(std::isfinite(reduction), "Invalid noise reduction amount");
        require(outputFile.getParentDirectory().isDirectory(), "Output directory does not exist");
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(inputFile));
        require(reader != nullptr, "Unsupported or unreadable input audio");
        require(reader->numChannels >= 1 && reader->numChannels <= 2, "Choose mono or stereo audio");
        require(reader->sampleRate >= 8000 && reader->sampleRate <= 192000 &&
                    std::isfinite(reader->sampleRate),
                "Supported sample rates are 8–192 kHz");
        require(reader->lengthInSamples > 0, "Input contains no audio samples");
        require(double(reader->lengthInSamples) / reader->sampleRate <= 600.0,
                "Choose audio up to 10 minutes; trim or split longer recordings");
        const auto nativeFrames = reader->lengthInSamples;
        const double nativeRate = reader->sampleRate;
        const int channels = int(reader->numChannels);
        // Disk is streamed; the upstream inference helper loads the prepared clip into RAM.
        const auto modelFrames = juce::int64(std::ceil(double(nativeFrames) * 48000 / nativeRate));
        require(modelFrames > 0 && modelFrames < (juce::int64(1) << 50), "Input is too long");
        TempDirectory temp{
            outputFile.getParentDirectory().getChildFile(".teavox-clean-" + juce::Uuid().toString())};
        require(temp.file.createDirectory().wasOk(), "Cannot create private temporary directory");
        auto prepared = temp.file.getChildFile("prepared.wav"),
             enhancedDir = temp.file.getChildFile("enhanced"),
             finished = temp.file.getChildFile("finished.wav");
        require(enhancedDir.createDirectory().wasOk(), "Cannot create inference directory");
        setStatus("Preparing audio at 48 kHz");
        {
            auto writer = writerFor(prepared, 48000, channels);
            resample(*reader, *writer, 48000, modelFrames, *this, progress, 0, .18);
            // -D removes lookahead from the beginning and shortens the returned tail.
            // 200ms zeros preserves every native sample even for clips shorter than a frame.
            juce::AudioBuffer<float> pad(channels, 9600);
            pad.clear();
            require(writer->writeFromAudioSampleBuffer(pad, 0, 9600), "Unable to pad audio");
        }
        reader.reset();
        cancelled(*this);
        setStatus("Cleaning background noise — this may take a while");
        progress.store(-1);
        infer(helperFile, prepared, enhancedDir, temp.file.getChildFile("inference.log"),
              juce::jlimit(0.0f, 24.0f, reduction), *this);
        auto files = enhancedDir.findChildFiles(juce::File::findFiles, false, "*.wav");
        require(files.size() == 1, "Neural cleaner did not produce one WAV");
        reader.reset(formats.createReaderFor(files[0]));
        require(reader && reader->numChannels == unsigned(channels) && reader->sampleRate == 48000 &&
                    reader->lengthInSamples >= modelFrames,
                "Neural output has incorrect format or is truncated");
        setStatus("Restoring original sample rate");
        progress.store(.8);
        {
            auto writer = writerFor(finished, nativeRate, channels);
            resample(*reader, *writer, nativeRate, nativeFrames, *this, progress, .8, .19);
        }
        reader.reset();
        cancelled(*this);
        require(publishExclusive(finished, outputFile),
                "Cannot publish output (destination exists or permission denied)");
        {
            const juce::ScopedLock l(stateLock);
            resultFile = outputFile;
            statusText = "Complete";
        }
        progress.store(1);
        success.store(true);
    } catch (const std::exception &e) {
        setStatus(juce::String::fromUTF8(e.what()));
    }
}
} // namespace tea
