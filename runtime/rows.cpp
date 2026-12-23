#include "iprop/Rows.hpp"

namespace iprop::detail {

ViewRows::ViewRows(const Canvas& raster, const SurfaceMapping& mapping) {
    const RasterPoint extent =
        mapping.transform.mapExtent(RasterPoint{static_cast<i32>(raster.width), static_cast<i32>(raster.height)});
    const D4Transform back = mapping.transform.inverse();
    const auto index = [&](i64 x, i64 y) {
        const RasterPoint64 from = back.mapPixelWide({x, y}, extent);
        return static_cast<std::ptrdiff_t>(from.y * static_cast<i64>(raster.width) + from.x);
    };
    left_ = mapping.origin.x;
    top_ = mapping.origin.y;
    right_ = left_ + extent.x;
    bottom_ = top_ + extent.y;
    origin_ = index(0, 0);
    step_ = index(1, 0) - origin_;
    down_ = index(0, 1) - origin_;
}

void CoverageRows::read(i64 x, i64 y, u8* out, std::size_t count) const {
    const i64 end = x + static_cast<i64>(count);
    const i64 from = std::clamp(view_.left(), x, end), to = std::clamp(view_.right(), from, end);
    if (y < view_.top() || y >= view_.bottom() || from == to) {
        std::fill_n(out, count, u8{0});
        return;
    }
    std::fill(out, out + (from - x), u8{0});
    std::fill(out + (to - x), out + count, u8{0});
    out += from - x;
    const std::ptrdiff_t pixels = to - from, first = view_.at(from, y), step = view_.step();
    if (buffer_.format == SurfaceBuffer::Format::A8) {
        const u8* const source = buffer_.coverage.data() + first;
        if (step == 1) std::copy_n(source, pixels, out);
        else for (std::ptrdiff_t i = 0; i < pixels; ++i) out[i] = source[i * step];
    } else {
        const Color* const source = buffer_.raster.pixels.data() + first;
        for (std::ptrdiff_t i = 0; i < pixels; ++i) out[i] = source[i * step].a;
    }
}

void readClips(const Execution& ex, i64 x, i64 y, u8* out, std::size_t count) {
    std::fill_n(out, count, u8{255});
    CoverageRun clip;
    for (const MaskValue& mask : ex.target.clips) {
        CoverageRows(mask).read(x, y, clip.data(), count);
        for (std::size_t i = 0; i < count; ++i) out[i] = multiplyCoverage(out[i], clip[i]);
    }
}

namespace {

Color* rowAt(Execution& ex, i64 x, i64 y) { return &ex.canvas().at(static_cast<u32>(x), static_cast<u32>(y)); }

// A pixel the clips or a mask do not cover at all is left alone; the kernel
// would clear a transparent one's hidden colour.
Color covered(Color colour, u8 coverage) {
    colour.a = multiplyCoverage(colour.a, coverage);
    return colour;
}

// The mode is fixed for the run: each loop is compiled for its own.
template<CompositionMode Mode> void composeRow(Color* into, const Color* colours, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
        // The legacy kernel leaves what a transparent pixel is painted on.
        if (Mode == CompositionMode::Legacy && colours[i].a == 0) continue;
        into[i] = composePixel(into[i], colours[i], Mode);
    }
}

} // namespace

void paintRun(Execution& ex, i64 x, i64 y, i64 count, Color colour, CompositionMode mode) {
    const auto clips = ex.target.clips.size();
    Color* const row = rowAt(ex, x, y);
    forRuns(ex, count, 1 + clips, [&](i64 first, std::size_t run) {
        Color* const into = row + first;
        if (clips == 0) {
            if (colour.a == 255) std::fill_n(into, run, colour);
            else for (std::size_t i = 0; i < run; ++i) into[i] = composePixel(into[i], colour, mode);
            return;
        }
        CoverageRun clip;
        readClips(ex, x + first, y, clip.data(), run);
        for (std::size_t i = 0; i < run; ++i)
            if (clip[i]) into[i] = composePixel(into[i], covered(colour, clip[i]), mode);
    });
}

void paintRun(Execution& ex, i64 x, i64 y, std::size_t count, Color colour, const u8* coverage, CompositionMode mode) {
    const auto clips = ex.target.clips.size();
    ex.work(count * (1 + clips));
    Color* const into = rowAt(ex, x, y);
    if (clips == 0) {
        for (std::size_t i = 0; i < count; ++i)
            if (coverage[i]) into[i] = composePixel(into[i], covered(colour, coverage[i]), mode);
        return;
    }
    CoverageRun clip;
    readClips(ex, x, y, clip.data(), count);
    for (std::size_t i = 0; i < count; ++i)
        if (coverage[i] && clip[i]) into[i] = composePixel(into[i], covered(covered(colour, coverage[i]), clip[i]), mode);
}

void paintRun(Execution& ex, i64 x, i64 y, std::size_t count, const Color* colours, CompositionMode mode) {
    const auto clips = ex.target.clips.size();
    ex.work(count * (1 + clips));
    Color* const into = rowAt(ex, x, y);
    if (clips == 0) {
        if (mode == CompositionMode::Legacy) composeRow<CompositionMode::Legacy>(into, colours, count);
        else composeRow<CompositionMode::SourceOver>(into, colours, count);
        return;
    }
    CoverageRun clip;
    readClips(ex, x, y, clip.data(), count);
    for (std::size_t i = 0; i < count; ++i)
        if (clip[i]) into[i] = composePixel(into[i], covered(colours[i], clip[i]), mode);
}

void paintMask(Execution& ex, const MaskValue& mask, Color colour, CompositionMode mode) {
    const MaskBounds bounds = maskBounds(mask);
    const CoverageRows rows(mask);
    const i64 left = std::max<i64>(bounds.x, 0);
    const i64 right = std::min<i64>(static_cast<i64>(bounds.x) + bounds.width, ex.canvas().width);
    const i64 bottom = std::min<i64>(static_cast<i64>(bounds.y) + bounds.height, ex.canvas().height);
    CoverageRun coverage;
    for (i64 y = std::max<i64>(bounds.y, 0); y < bottom; ++y) {
        forRuns(ex, right - left, 1, [&](i64 first, std::size_t count) {
            rows.read(left + first, y, coverage.data(), count);
            paintRun(ex, left + first, y, count, colour, coverage.data(), mode);
        });
    }
}

} // namespace iprop::detail
