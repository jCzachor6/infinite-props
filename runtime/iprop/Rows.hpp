#pragma once

// Raster work a run of pixels at a time (internal). A kernel decides which
// pixels of a row it covers and hands them over together: views are read along
// a row without mapping each pixel, clips are read once per run and the
// composition loops see plain arrays.

#include "iprop/Parallel.hpp"
#include "iprop/VmInternals.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace iprop::detail {

// The longest run between two polls. Longer ones are cut.
inline constexpr std::size_t kRunPixels = kWorkPollInterval;
using CoverageRun = std::array<u8, kRunPixels>;

// Calls `body(first, count)` for consecutive runs of `count` pixels, counting
// `steps` steps for each pixel before its run.
template<class Body> void forRuns(WorkMeter& work, i64 count, u64 steps, Body&& body) {
    for (i64 first = 0; first < count; first += static_cast<i64>(kRunPixels)) {
        const auto run = static_cast<std::size_t>(std::min<i64>(count - first, static_cast<i64>(kRunPixels)));
        work.add(run * steps);
        body(first, run);
    }
}

// A surface view read along the rows of its target. Under every D4 turn the
// next pixel to the right, and the one below, lie a fixed distance away in the
// source.
class ViewRows {
public:
    ViewRows(const Canvas& raster, const SurfaceMapping& mapping);
    // The target pixels the view covers: columns left to right - 1, rows top
    // to bottom - 1.
    i64 left() const { return left_; }
    i64 top() const { return top_; }
    i64 right() const { return right_; }
    i64 bottom() const { return bottom_; }
    // The source index of a covered pixel, and the distance to the next one.
    std::ptrdiff_t at(i64 x, i64 y) const {
        return origin_ + static_cast<std::ptrdiff_t>(x - left_) * step_ + static_cast<std::ptrdiff_t>(y - top_) * down_;
    }
    std::ptrdiff_t step() const { return step_; }

private:
    i64 left_ = 0, top_ = 0, right_ = 0, bottom_ = 0;
    std::ptrdiff_t origin_ = 0, step_ = 0, down_ = 0;
};

// A mask's coverage along the rows of its target.
class CoverageRows {
public:
    explicit CoverageRows(const MaskValue& mask) : buffer_(*mask.buffer), view_(buffer_.raster, mask.mapping) {}
    // The coverage of `count` pixels from (x, y) on: zero outside the mask.
    void read(i64 x, i64 y, u8* out, std::size_t count) const;

private:
    const SurfaceBuffer& buffer_;
    ViewRows view_;
};

// The active clips' coverage of a run that starts at (x, y), multiplied in
// the order the clips were opened. Only for a target with clips.
void readClips(const RenderTarget& target, i64 x, i64 y, u8* out, std::size_t count);

// Composites a run of on-canvas pixels from (x, y) on, under the active clips:
// one colour, one colour under a coverage of its own, or a row of colours.
// `mode` is an effective mode. They count one step for each pixel and clip, and
// different pixels may be painted on different threads.
void paintRun(RenderTarget& target, WorkMeter& work, i64 x, i64 y, i64 count, Color colour, CompositionMode mode);
void paintRun(RenderTarget& target, WorkMeter& work, i64 x, i64 y, std::size_t count, Color colour, const u8* coverage, CompositionMode mode);
void paintRun(RenderTarget& target, WorkMeter& work, i64 x, i64 y, std::size_t count, const Color* colours, CompositionMode mode);
// About what painting one pixel costs, for forBands.
inline constexpr u64 kPaintCost = 10;
// Paints `colour` through a mask, where its view places it on the canvas.
void paintMask(Execution& ex, const MaskValue& mask, Color colour, CompositionMode mode);

} // namespace iprop::detail
