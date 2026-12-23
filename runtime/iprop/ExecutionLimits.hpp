#pragma once

#include "iprop/Types.hpp"

#include <atomic>
#include <algorithm>
#include <string_view>

namespace iprop {

// The runtime polls for cancellation at least once every kWorkPollInterval
// units of work. Work is counted only for that; it has no limit.
inline constexpr u64 kWorkPollInterval = 1024;
inline constexpr std::size_t kMaxWorkCopyBytes = 32 * 1024;

class CancellationToken {
public:
    void cancel() noexcept { cancelled_.store(true, std::memory_order_relaxed); }
    bool cancelled() const noexcept { return cancelled_.load(std::memory_order_relaxed); }
private:
    std::atomic<bool> cancelled_{false};
};

// Threads a host lends to one generation. The runtime starts none itself:
// inside a long pixel operation it asks the host to run jobs. Without a host,
// or for a small operation, the generation's own thread does all of it. The
// images, outputs and errors are the same either way.
struct ParallelHost {
    using Job = void (*)(void* data, u32 index);
    // Calls job(data, i) once for every i below `count`, on any threads and in
    // any order, and returns when all the calls have returned. It runs on the
    // generation's thread, which may do jobs too, and must not throw.
    void (*run)(void* context, u32 count, Job job, void* data) = nullptr;
    void* context = nullptr;
    u32 threads = 1; // how many jobs the host runs at the same time
};

// What a host can do to a running generation: cancel it and lend it threads.
struct ExecutionLimits {
    std::shared_ptr<const CancellationToken> cancellation;
    // Optional synchronous host poll (for example shared-memory cancellation
    // in a WASM worker). It must not throw, reenter the VM or modify inputs.
    bool (*cancelled)(void*) = nullptr;
    void* context = nullptr;
    ParallelHost parallel{};
};

namespace detail {

// One owner for setup, every nested call, builtins and result packing. It
// counts units of work only to poll the host's cancellation regularly.
class WorkMeter {
public:
    explicit WorkMeter(ExecutionLimits limits = {}) : limits_(std::move(limits)) {}

    ErrorLocation location;
    ErrorStage stage = ErrorStage::Execute;

    // The counter stays inline; the poll is out of line so every per-step
    // call is a few register operations.
    void add(u64 units = 1) {
        if (units >= untilPoll_) [[unlikely]] {
            poll();
            untilPoll_ = units >= kWorkPollInterval ? 1 : kWorkPollInterval - units;
        } else untilPoll_ -= units;
    }
    // Use in a prepaid loop or a bounded copy.
    void checkpoint() {
        if (--untilPoll_ == 0) [[unlikely]] { poll(); untilPoll_ = kWorkPollInterval; }
    }
    void poll() const;
    const ParallelHost& parallel() const { return limits_.parallel; }
    // The meter of a band on a lent thread. It polls the token alone: the
    // host's own poll belongs to the generation's thread.
    WorkMeter forBand() const {
        ExecutionLimits limits;
        limits.cancellation = limits_.cancellation;
        return WorkMeter(std::move(limits));
    }
    // The countdown to the next poll, for a loop that keeps it in a register.
    u64 untilPoll() const { return untilPoll_; }
    void untilPoll(u64 steps) { untilPoll_ = steps; }

private:
    ExecutionLimits limits_;
    u64 untilPoll_ = 1;
};

// Chunk initialization and copies as well as algorithm loops. reserve may
// enter the system allocator, but no unbounded element initialization/copy is
// delegated to it. Call on new output storage, with no preexisting elements.
template<class T>
void initializeWork(std::vector<T>& output, std::size_t count, const T& value, WorkMeter& work) {
    static_assert(sizeof(T) <= kMaxWorkCopyBytes);
    constexpr auto chunk = std::min(static_cast<std::size_t>(kWorkPollInterval), kMaxWorkCopyBytes / sizeof(T));
    work.add(static_cast<u64>(count));
    work.poll();
    output.reserve(count);
    for (std::size_t at = 0; at < count;) {
        const auto end = std::min(count, at + chunk);
        output.insert(output.end(), end - at, value);
        work.poll(); at = end;
    }
}

template<class T>
void copyWork(std::vector<T>& output, const std::vector<T>& source, WorkMeter& work) {
    static_assert(sizeof(T) <= kMaxWorkCopyBytes);
    constexpr auto chunk = std::min(static_cast<std::size_t>(kWorkPollInterval), kMaxWorkCopyBytes / sizeof(T));
    work.add(static_cast<u64>(source.size()));
    work.poll();
    output.reserve(source.size());
    for (std::size_t at = 0; at < source.size();) {
        const auto end = std::min(source.size(), at + chunk);
        output.insert(output.end(), source.begin() + static_cast<std::ptrdiff_t>(at),
            source.begin() + static_cast<std::ptrdiff_t>(end));
        work.poll(); at = end;
    }
}

inline std::string copyStringWork(std::string_view source, WorkMeter& work) {
    work.add(static_cast<u64>(source.size()));
    std::string output;
    output.reserve(source.size());
    for (std::size_t at = 0; at < source.size();) {
        const auto count = std::min(source.size() - at, static_cast<std::size_t>(kWorkPollInterval));
        output.append(source.data() + at, count);
        work.poll(); at += count;
    }
    return output;
}

template<class T, class U>
void appendWork(std::vector<T>& output, U&& value, WorkMeter& work) {
    work.add();
    if (output.size() == output.capacity()) {
        work.add(static_cast<u64>(output.size()));
        std::vector<T> grown;
        const auto maximum = grown.max_size();
        const auto capacity = output.size() > maximum / 2 ? maximum : std::max<std::size_t>(1, output.size() * 2);
        grown.reserve(capacity);
        for (auto& item : output) { work.checkpoint(); grown.push_back(std::move(item)); }
        output.swap(grown);
    }
    output.push_back(std::forward<U>(value));
}

} // namespace detail
} // namespace iprop
