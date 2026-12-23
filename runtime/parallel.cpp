#include "iprop/Parallel.hpp"

#include <array>
#include <atomic>

namespace iprop::detail {
namespace {

// The bands of one call to the host. The generation's own thread polls the
// host between two rounds, so a round is a millisecond or two of work.
constexpr u32 kBandsPerThread = 16;
constexpr u32 kMaxRound = 256;

struct Round {
    const WorkMeter& meter;
    void* band;
    BandCall call;
    u32 items;
    u32 size;
    u32 first = 0; // the round's first band
    std::array<std::atomic<bool>, kMaxRound> done{};

    u32 from(u32 index) const { return (first + index) * size; }
    u32 to(u32 index) const { return std::min(items - from(index), size) + from(index); }
    static void job(void* data, u32 index) noexcept {
        auto& round = *static_cast<Round*>(data);
        try {
            WorkMeter work = round.meter.forBand();
            if (round.call(round.band, round.from(index), round.to(index), work, false))
                round.done[index].store(true, std::memory_order_release);
        } catch (...) {
            // Cancelled or out of memory. The generation's thread finds out.
        }
    }
};

} // namespace

void runBands(WorkMeter& work, u32 items, u32 size, void* band, BandCall call) {
    const ParallelHost& host = work.parallel();
    const u32 bands = items / size + (items % size != 0 ? 1u : 0u);
    Round round{work, band, call, items, size};
    for (u32 count = 0; round.first < bands; round.first += count) {
        work.poll();
        count = static_cast<u32>(std::min<u64>({bands - round.first, kMaxRound, u64{host.threads} * kBandsPerThread}));
        for (u32 i = 0; i < count; ++i) round.done[i].store(false, std::memory_order_relaxed);
        host.run(host.context, count, Round::job, &round);
        for (u32 i = 0; i < count; ++i) {
            if (round.done[i].load(std::memory_order_acquire)) continue;
            work.poll();
            call(band, round.from(i), round.to(i), work, true);
        }
    }
}

} // namespace iprop::detail
