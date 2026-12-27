#include "ChainRouting.h"
#include <algorithm>
#include <iostream>
#include <cstdlib>
namespace {
int failures = 0;
void check(bool ok, const char *message) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL " << message << '\n';
    }
}
} // namespace
int main() {
    check(tea::decodeChainOrder(0) == tea::canonicalChainOrder,
          "zero rank is canonical nine-stage chain");
    auto expected = tea::canonicalChainOrder;
    std::reverse(expected.begin(), expected.end());
    check(tea::encodeChainOrder(expected) == 362879, "reversed full chain has final permutation rank");
    for (int rank = 0; rank < 362880; ++rank) {
        auto order = tea::decodeChainOrder(rank);
        check(tea::encodeChainOrder(order) == rank, "every packed rank round-trips without duplicates");
    }
    check(tea::decodeChainOrder(-1) == tea::canonicalChainOrder, "negative routing ranks clamp safely");
    check(tea::decodeChainOrder(999999) == expected, "large routing ranks clamp safely");
    check(tea::legacyRouting(0)[3] == tea::ChainStage::DeEss &&
              tea::legacyRouting(1) == tea::canonicalChainOrder &&
              tea::legacyRouting(2)[3] == tea::ChainStage::Sat,
          "legacy middle-stage selections map to full chains");
    auto bad = tea::canonicalChainOrder;
    bad[0] = bad[1];
    check(tea::encodeChainOrder(bad) == 0, "invalid repeated stage falls back to canonical rank");
    if (failures)
        return EXIT_FAILURE;
    std::cout << "Chain routing tests passed (362880 permutations)\n";
}
