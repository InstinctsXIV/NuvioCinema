#include "playback_policy.h"
#include <cassert>
#include <iostream>

int main() {
    constexpr std::uint64_t MiB = 1024ULL * 1024ULL;
    constexpr std::uint64_t GiB = 1024ULL * MiB;
    const auto desktop = cinema::playbackBudget(16 * GiB, 8 * GiB);
    assert(desktop.forwardBytes == 512 * MiB);
    assert(desktop.backBytes == 64 * MiB);
    const auto busy = cinema::playbackBudget(16 * GiB, 512 * MiB);
    assert(busy.forwardBytes + busy.backBytes <= 8 * MiB);
    const auto small = cinema::playbackBudget(4 * GiB, 3 * GiB);
    assert(small.forwardBytes + small.backBytes <= 128 * MiB);
    const auto unknown = cinema::playbackBudget(0, 0);
    assert(unknown.forwardBytes == 150 * MiB && unknown.backBytes == 50 * MiB);
    for (std::uint64_t freeMb = 1; freeMb <= 32768; freeMb += 17) {
        const auto budget = cinema::playbackBudget(16 * GiB, freeMb * MiB);
        assert(budget.forwardBytes + budget.backBytes <= 576 * MiB);
        assert(budget.forwardBytes >= budget.backBytes);
        assert(budget.forwardBytes + budget.backBytes <= freeMb * MiB / 8);
    }
    std::cout << "Playback memory budget checks passed\n";
}
