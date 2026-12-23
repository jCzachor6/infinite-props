#pragma once

// Bands of independent items on the threads a host lends (internal).

#include "iprop/ExecutionLimits.hpp"

#include <algorithm>
#include <type_traits>

namespace iprop::detail {

// Machine instructions worth a band of their own, under a tenth of a
// millisecond: waking a thread takes a small part of that.
inline constexpr u64 kBandCost = u64{1} << 20;

using BandCall = bool (*)(void* band, u32 from, u32 to, WorkMeter& work, bool alone);
void runBands(WorkMeter& work, u32 items, u32 size, void* band, BandCall call);

// Does all of `items`, rows mostly, by calls band(from, to, work, alone) for
// the items `from` to `to` - 1. An item takes about `cost` instructions, and a
// band has at least `least` of them. A band writes nothing another one reads
// or writes.
//
// Without lent threads, or when the items are not worth two bands, this is one
// call with `alone` set, on the generation's own thread and meter. Otherwise
// the bands run on any threads, each with a meter of its own, and must leave
// the generation's state alone. What could fail is not up to them: a band that
// returns false or throws, which it may do only before it changes anything
// that must not happen twice, is done again with `alone` set. Those bands run
// in order, so the first error is the one a single thread meets first. When a
// band stops because the generation is cancelled, nothing is done again.
template<class Band> void forBands(WorkMeter& work, u32 items, u64 cost, u32 least, Band&& band) {
    const u64 size = std::max<u64>(least, kBandCost / std::max<u64>(cost, 1) + 1);
    if (!work.parallel().run || work.parallel().threads < 2 || items / 2 < size) {
        band(0u, items, work, true);
        return;
    }
    using Body = std::remove_reference_t<Band>;
    runBands(work, items, static_cast<u32>(size), &band, [](void* body, u32 from, u32 to, WorkMeter& meter, bool alone) -> bool {
        return (*static_cast<Body*>(body))(from, to, meter, alone);
    });
}

} // namespace iprop::detail
