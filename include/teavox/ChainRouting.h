#pragma once
#include <array>
#include <algorithm>
namespace tea {
enum class ChainStage { Gate, Tune, EQ, Comp, DeEss, Sat, Drive, Delay, Verb };
using ChainRoute = std::array<ChainStage, 9>;
inline constexpr ChainRoute canonicalChainOrder{
    {ChainStage::Gate, ChainStage::Tune, ChainStage::EQ, ChainStage::Comp, ChainStage::DeEss,
     ChainStage::Sat, ChainStage::Drive, ChainStage::Delay, ChainStage::Verb}};
inline ChainRoute legacyRouting(int order) noexcept {
    auto result = canonicalChainOrder;
    if (order == 2) {
        result[3] = ChainStage::Sat;
        result[4] = ChainStage::Comp;
        result[5] = ChainStage::DeEss;
    } else if (order != 1) {
        result[3] = ChainStage::DeEss;
        result[4] = ChainStage::Comp;
    }
    return result;
}
inline const char *chainStageName(ChainStage stage) noexcept {
    constexpr const char *names[]{"TeaGate", "TeaTune",  "TeaEQ",    "TeaComp", "TeaDeEss",
                                  "TeaSat",  "TeaDrive", "TeaDelay", "TeaVerb"};
    return names[std::clamp(int(stage), 0, 8)];
}
// A single permutation rank is an atomic, duplicate-free host parameter. Nine
// independent slot parameters could expose invalid intermediate audio graphs.
inline ChainRoute decodeChainOrder(int rank) noexcept {
    constexpr int factorial[]{1, 1, 2, 6, 24, 120, 720, 5040, 40320};
    rank = std::clamp(rank, 0, 362879);
    auto available = canonicalChainOrder;
    ChainRoute result{};
    for (int i = 0; i < 9; ++i) {
        const int remaining = 8 - i, index = rank / factorial[remaining];
        rank %= factorial[remaining];
        result[i] = available[index];
        for (int j = index; j < remaining; ++j)
            available[j] = available[j + 1];
    }
    return result;
}
inline int encodeChainOrder(const ChainRoute &order) noexcept {
    constexpr int factorial[]{1, 1, 2, 6, 24, 120, 720, 5040, 40320};
    auto available = canonicalChainOrder;
    int rank = 0;
    for (int i = 0; i < 9; ++i) {
        const int remaining = 8 - i;
        int index = 0;
        while (index <= remaining && available[index] != order[i])
            ++index;
        if (index > remaining)
            return 0;
        rank += index * factorial[remaining];
        for (int j = index; j < remaining; ++j)
            available[j] = available[j + 1];
    }
    return rank;
}
} // namespace tea
