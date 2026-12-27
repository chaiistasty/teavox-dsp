#include "Tealy.h"
#include <curl/curl.h>
#include <string>
#include <limits>
namespace tea {
namespace {
struct Transfer {
    std::string bytes;
    std::atomic<bool> &cancelled;
    bool oversized = false;
};
size_t receive(char *bytes, size_t size, size_t count, void *context) {
    auto &transfer = *static_cast<Transfer *>(context);
    if (transfer.cancelled.load() || (size != 0 && count > std::numeric_limits<size_t>::max() / size))
        return 0;
    const auto length = size * count;
    if (length > 1024 * 1024 - transfer.bytes.size()) {
        transfer.oversized = true;
        return 0;
    }
    transfer.bytes.append(bytes, length);
    return length;
}
int progress(void *context, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return static_cast<Transfer *>(context)->cancelled.load() ? 1 : 0;
}
} // namespace
juce::String tealyHTTPS(const juce::String &json, const juce::String &key,
                        const TealyProviderConfig &config, std::atomic<bool> &cancelled,
                        juce::String &error) {
    if (!validateTealyConfig(config, error))
        return {};
    if (cancelled.load()) {
        error = "Request cancelled.";
        return {};
    }
    // libcurl initialization is process-wide; never clean it up while a host may use it.
    static const auto initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (initialized != CURLE_OK) {
        error = "Could not initialize HTTPS.";
        return {};
    }
    const auto *version = curl_version_info(CURLVERSION_NOW);
    // The threaded resolver can block during cleanup even with AsynchDNS set.
    // c-ares is required so cancel and the deadline also bound DNS teardown.
    if (!version || !version->ares || (version->features & CURL_VERSION_ASYNCHDNS) == 0) {
        error = "This HTTPS runtime needs libcurl built with c-ares for bounded cancellation. Install a "
                "c-ares-enabled libcurl build.";
        return {};
    }
    CURL *handle = curl_easy_init();
    if (!handle) {
        error = "Could not initialize HTTPS.";
        return {};
    }
    Transfer transfer{{}, cancelled};
    curl_slist *headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    const auto authentication =
        (config.provider == TealyProvider::Gemini ? juce::String("x-goog-api-key: ")
                                                  : juce::String("Authorization: Bearer ")) +
        key;
    if (tealyRequiresKey(config.provider))
        headers = curl_slist_append(headers, authentication.toRawUTF8());
    const auto endpoint = tealyResolvedEndpoint(config).toStdString();
    curl_easy_setopt(handle, CURLOPT_URL, endpoint.c_str());
    curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(handle, CURLOPT_POST, 1L);
    curl_easy_setopt(handle, CURLOPT_POSTFIELDS, json.toRawUTF8());
    curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE_LARGE, curl_off_t(json.getNumBytesAsUTF8()));
    curl_easy_setopt(handle, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(handle, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(handle, CURLOPT_MAXREDIRS, 0L);
    curl_easy_setopt(handle, CURLOPT_PROTOCOLS_STR,
                     config.provider == TealyProvider::Ollama ? "http" : "https");
    if (config.provider == TealyProvider::Ollama)
        curl_easy_setopt(handle, CURLOPT_PROXY, "");
    curl_easy_setopt(handle, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT_MS, 20000L);
    curl_easy_setopt(handle, CURLOPT_TIMEOUT_MS, 1000L * tealyRequestTimeoutSeconds);
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION, progress);
    curl_easy_setopt(handle, CURLOPT_XFERINFODATA, &transfer);
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, receive);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &transfer);
    // Drive the transfer in short bounded polls so cancel/destruction joins promptly,
    // including during TLS setup or a server that sends no bytes.
    CURLM *multi = curl_multi_init();
    CURLcode outcome = CURLE_FAILED_INIT;
    long status = 0;
    if (multi) {
        curl_multi_add_handle(multi, handle);
        int running = 1;
        const auto deadline =
            juce::Time::getMillisecondCounterHiRes() + 1000.0 * tealyRequestTimeoutSeconds;
        while (running && !cancelled.load() && juce::Time::getMillisecondCounterHiRes() < deadline) {
            if (curl_multi_perform(multi, &running) != CURLM_OK)
                break;
            if (running) {
                int count = 0;
                if (curl_multi_poll(multi, nullptr, 0, 20, &count) != CURLM_OK)
                    break;
            }
        }
        int remaining = 0;
        while (auto *message = curl_multi_info_read(multi, &remaining))
            if (message->msg == CURLMSG_DONE)
                outcome = message->data.result;
        if (running && !cancelled.load() && juce::Time::getMillisecondCounterHiRes() >= deadline)
            outcome = CURLE_OPERATION_TIMEDOUT;
        curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
        curl_multi_remove_handle(multi, handle);
        curl_multi_cleanup(multi);
    }
    curl_easy_cleanup(handle);
    curl_slist_free_all(headers);
    if (cancelled.load())
        error = "Request cancelled.";
    else if (transfer.oversized)
        error = "Tealy response exceeded 1 MB.";
    else if (outcome == CURLE_OPERATION_TIMEDOUT)
        error =
            "This request took over 3 minutes. No settings changed; try again or use offline controls.";
    else if (outcome != CURLE_OK)
        error = "Could not securely reach the AI service. Check your connection and HTTPS endpoint.";
    else if (status < 200 || status >= 300)
        error = tealyHTTPError(int(status));
    if (error.isNotEmpty())
        return {};
    if (!juce::CharPointer_UTF8::isValidString(transfer.bytes.data(), int(transfer.bytes.size()))) {
        error = "Tealy returned invalid UTF-8.";
        return {};
    }
    return juce::String::fromUTF8(transfer.bytes.data(), int(transfer.bytes.size()));
}
} // namespace tea
