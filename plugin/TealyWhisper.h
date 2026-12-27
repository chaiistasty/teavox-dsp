#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <vector>
#if TEALY_WHISPER
#include "whisper.h"
#endif
namespace tea {
struct WhisperReply {
    std::string transcript, error;
};
#if TEALY_WHISPER
inline WhisperReply transcribeWhisper(const char *model, const std::vector<float> &samples) {
    if (samples.size() < 8000 || samples.size() > 240000)
        return {{}, "Talk for between half a second and 15 seconds, then try again."};
    double energy = 0;
    for (float sample : samples) {
        if (!std::isfinite(sample))
            return {{}, "The microphone supplied invalid audio. Select another input and retry."};
        energy += double(sample) * sample;
    }
    if (energy / double(samples.size()) < .000003)
        return {{},
                "I did not hear a clear voice. Move closer to the microphone, or type your request."};
    whisper_log_set([](ggml_log_level, const char *, void *) {}, nullptr);
    auto contextSettings = whisper_context_default_params();
    contextSettings.use_gpu = false;
    auto *context = whisper_init_from_file_with_params(model, contextSettings);
    if (!context)
        return {{},
                "The bundled local speech model could not load. Reinstall the Intel build, or type your "
                "request."};
    auto params = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    params.n_threads = 2;
    params.no_context = true;
    params.no_timestamps = true;
    params.single_segment = true;
    params.print_special = false;
    params.print_progress = false;
    params.print_realtime = false;
    params.print_timestamps = false;
    params.language = "en";
    params.translate = false;
    params.suppress_blank = true;
    params.suppress_nst = true;
    params.temperature = 0;
    params.temperature_inc = 0;
    params.greedy.best_of = 1;
    params.max_tokens = 160;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(40);
    params.abort_callback = [](void *pointer) {
        return std::chrono::steady_clock::now() >
               *static_cast<const std::chrono::steady_clock::time_point *>(pointer);
    };
    params.abort_callback_user_data = const_cast<std::chrono::steady_clock::time_point *>(&deadline);
    const auto result = whisper_full(context, params, samples.data(), int(samples.size()));
    WhisperReply reply;
    if (result != 0)
        reply.error = "Local speech transcription stopped or reached its 40-second limit. Try a shorter "
                      "request, or type it.";
    else
        for (int i = 0; i < whisper_full_n_segments(context); ++i) {
            if (const char *text = whisper_full_get_segment_text(context, i))
                reply.transcript += text;
        }
    whisper_free(context);
    if (reply.transcript.size() > 8000) {
        reply.transcript.clear();
        reply.error = "The spoken request was too long. Try a shorter sentence.";
    }
    if (reply.transcript.empty() && reply.error.empty())
        reply.error = "I did not catch the words. Try Talk again, or type your request.";
    return reply;
}
#endif
} // namespace tea
