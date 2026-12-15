#pragma once

#include <cstdint>

namespace cinema {
struct PlaybackBudget {
    std::uint64_t forwardBytes;
    std::uint64_t backBytes;
};

// Packet-cache budgets, not a reservation. Re-evaluate for each opened source.
// Keep at least 1 GiB available to Windows and the video decoder. If memory
// reporting fails, retain the upstream conservative 150/50 MiB limits.
constexpr PlaybackBudget playbackBudget(std::uint64_t total, std::uint64_t available) {
    constexpr std::uint64_t MiB = 1024ULL * 1024ULL;
    constexpr std::uint64_t GiB = 1024ULL * MiB;
    if (total == 0 || available == 0) return {150 * MiB, 50 * MiB};
    if (available > total) available = total;
    const auto headroom = available > GiB ? available - GiB : available / 8;
    auto combined = headroom / 8;
    const auto cap = total <= 4 * GiB ? 128 * MiB : 576 * MiB;
    if (combined > cap) combined = cap;
    // No minimum that could exceed the calculated headroom on a busy PC.
    const auto back = combined / 9;
    return {combined - back, back};
}
} // namespace cinema
