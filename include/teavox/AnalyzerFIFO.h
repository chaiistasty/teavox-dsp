#pragma once
#include <array>
#include <atomic>

namespace tea {
// Single audio producer / single editor consumer. Pending frames are dropped,
// never overwritten, so the audio callback never waits for UI analysis.
class AnalyzerFIFO {
  public:
    static constexpr int size = 2048;
    void reset() noexcept { index_ = 0; }
    void push(float input, float output) noexcept {
        stagingIn_[index_] = input;
        stagingOut_[index_] = output;
        if (++index_ == size) {
            if (!ready_.load(std::memory_order_acquire)) {
                frameIn_ = stagingIn_;
                frameOut_ = stagingOut_;
                ready_.store(true, std::memory_order_release);
            }
            index_ = 0;
        }
    }
    bool read(std::array<float, size> &input, std::array<float, size> &output) noexcept {
        if (!ready_.load(std::memory_order_acquire))
            return false;
        input = frameIn_;
        output = frameOut_;
        ready_.store(false, std::memory_order_release);
        return true;
    }

  private:
    static_assert(std::atomic<bool>::is_always_lock_free);
    std::array<float, size> stagingIn_{}, stagingOut_{}, frameIn_{}, frameOut_{};
    int index_ = 0;
    std::atomic<bool> ready_{false};
};
} // namespace tea
