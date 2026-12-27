#pragma once
#include <juce_core/juce_core.h>
#include <atomic>
#include <vector>
#include <optional>
namespace tea {
inline constexpr int tealyRequestTimeoutSeconds = 180;
enum class TealyProvider {
    OpenAI,
    Gemini,
    Groq,
    OpenRouter,
    Custom,
    Cerebras,
    Mistral,
    DeepSeek,
    XAI,
    Ollama
};
struct TealyProviderConfig {
    TealyProvider provider = TealyProvider::OpenAI;
    juce::String model = "gpt-4.1", endpoint;
};
juce::String tealyProviderName(TealyProvider);
juce::String tealyDefaultModel(TealyProvider);
juce::String tealyDefaultEndpoint(TealyProvider);
juce::String tealyKeyURL(TealyProvider);
bool tealySupportsResearch(TealyProvider);
bool tealyRequiresKey(TealyProvider);
bool validateTealyConfig(const TealyProviderConfig &, juce::String &error);
juce::String tealyResolvedEndpoint(const TealyProviderConfig &);
juce::String tealyHTTPError(int status);
struct TealyChange {
    juce::String id;
    float value{};
    juce::String reason;
};
struct TealySource {
    juce::String title, url;
};
struct TealyPlan {
    juce::String summary, question;
    std::vector<TealyChange> changes;
    std::vector<TealySource> sources;
    juce::String error;
    bool researched = false;
};
bool validateTealyPlan(TealyPlan &);
TealyPlan offlineTealy(const juce::String &prompt, const juce::var &current);
// Deterministic control edits work before any optional model request. A missing
// result means the description needs the broader offline/model interpreter.
std::optional<TealyPlan> directTealy(const juce::String &prompt, const juce::var &current);
TealyPlan parseTealyResponse(const juce::String &response);
juce::String tealyRequest(const juce::String &prompt, const juce::String &context,
                          const juce::var &current, bool research,
                          const juce::String &model = "gpt-4.1");
juce::String tealyRequest(const juce::String &prompt, const juce::String &context,
                          const juce::var &current, bool research, const TealyProviderConfig &);
// Message-thread API. No audio is captured; API keys exist only for the active request.
class TealyService final : private juce::Thread {
  public:
    TealyService();
    ~TealyService() override;
    bool startRequest(const juce::String &json, const juce::String &apiKey);
    bool startRequest(const juce::String &json, const juce::String &apiKey, const TealyProviderConfig &);
    void cancel();
    bool takeResult(TealyPlan &);
    bool isBusy() const noexcept { return busy.load(); }

  private:
    void run() override;
    juce::CriticalSection lock;
    juce::String request, key;
    TealyPlan result;
    TealyProviderConfig configuration;
    bool ready = false;
    std::atomic<bool> busy{false}, cancelled{false};
};
} // namespace tea
