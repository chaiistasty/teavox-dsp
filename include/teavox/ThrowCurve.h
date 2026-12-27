#pragma once
#include <algorithm>
#include <cmath>
namespace tea {
inline int throwStepAt(float x) noexcept {
    return std::isfinite(x) ? std::clamp(static_cast<int>(std::clamp(x, 0.f, 1.f) * 16), 0, 15) : 0;
}
inline float throwValueAt(float y) noexcept {
    return std::isfinite(y) ? (1.f - std::clamp(y, 0.f, 1.f)) * 100.f : 0.f;
}
template <class Write> void paintThrowSegment(int from, float start, int to, float end, Write &&write) {
    from = std::clamp(from, 0, 15);
    to = std::clamp(to, 0, 15);
    if (from == to) {
        write(to, end);
        return;
    }
    const int direction = to > from ? 1 : -1;
    for (int step = from;; step += direction) {
        const float fraction = static_cast<float>(step - from) / static_cast<float>(to - from);
        write(step, start + (end - start) * fraction);
        if (step == to)
            break;
    }
}
} // namespace tea
