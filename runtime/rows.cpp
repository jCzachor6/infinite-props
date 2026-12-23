#include "iprop/Rows.hpp"

#include <bit>
#include <limits>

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

void readClips(const RenderTarget& target, i64 x, i64 y, u8* out, std::size_t count) {
    std::fill_n(out, count, u8{255});
    CoverageRun clip;
    for (const MaskValue& mask : target.clips) {
        CoverageRows(mask).read(x, y, clip.data(), count);
        for (std::size_t i = 0; i < count; ++i) out[i] = multiplyCoverage(out[i], clip[i]);
    }
}

namespace {

Color* rowAt(RenderTarget& target, i64 x, i64 y) { return &target.canvas().at(static_cast<u32>(x), static_cast<u32>(y)); }

// Shorter runs are composed pixel by pixel. So is every run where compilers do
// not make the loops of composeBlock work on several pixels at once: a branch
// for every pixel is faster there.
#if (defined(__wasm__) && !defined(__wasm_simd128__)) || (defined(_MSC_VER) && !defined(__clang__))
constexpr std::size_t kLeastBlocks = std::numeric_limits<std::size_t>::max();
#else
constexpr std::size_t kLeastBlocks = 16;
#endif
constexpr std::size_t kBlock = 64;

// Paints up to kBlock pixels, each of `over` with its own `alpha`, as
// composePixel does. A pixel whose `covered` is zero is left alone; the kernel
// would clear a transparent one's hidden colour.
void composeBlock(Color* into, const Color* over, const u8* alpha, const u8* covered, std::size_t count, CompositionMode mode) {
    const bool legacy = mode == CompositionMode::Legacy;
    u8 opaque = 255;
    for (std::size_t i = 0; i < count; ++i) opaque &= into[i].a;
    if (legacy || opaque == 255) {
        // The destination keeps its alpha, so every channel is divided by 255:
        // its byte counts with the weight 255 - 0.
        std::array<u32, kBlock> weights;
        constexpr u32 channels = std::bit_cast<u32>(Color{1, 1, 1, 0});
        for (std::size_t i = 0; i < count; ++i) weights[i] = alpha[i] * channels;
        const auto* const weight = reinterpret_cast<const u8*>(weights.data());
        const auto* const source = reinterpret_cast<const u8*>(over);
        auto* const target = reinterpret_cast<u8*>(into);
        const u32 half = legacy ? 0u : 127u;
        for (std::size_t i = 0; i < 4 * count; ++i)
            target[i] = by255(static_cast<u32>(source[i]) * weight[i] + static_cast<u32>(target[i]) * static_cast<u8>(~weight[i]) + half);
        if (legacy) for (std::size_t i = 0; i < count; ++i) into[i].a = alpha[i] == 255 ? u8{255} : into[i].a;
        return;
    }
    for (std::size_t i = 0; i < count; ++i) {
        const Color source = over[i], target = into[i];
        const i32 a = alpha[i], weight = target.a * (255 - a), sum = a * 255 + weight;
        const f32 divisor = static_cast<f32>(sum == 0 ? 1 : sum);
        // Exact: the dividend is below 2^24, and a quotient that is not whole
        // is farther from the next whole number than binary32 rounds.
        const auto channel = [&](i32 s, i32 t) {
            return static_cast<u8>(static_cast<i32>(static_cast<f32>(s * a * 255 + t * weight + sum / 2) / divisor));
        };
        const Color composed{channel(source.r, target.r), channel(source.g, target.g), channel(source.b, target.b),
            by255(static_cast<u32>(sum) + 127u)};
        into[i] = covered[i] != 0 ? composed : target;
    }
}

// A run of at most kRunPixels: one colour, or a row of them, under a coverage
// of its own, if any, and the active clips.
void composeRun(RenderTarget& target, i64 x, i64 y, std::size_t count, const Color* colours, bool one, const u8* coverage, CompositionMode mode) {
    Color* const into = rowAt(target, x, y);
    CoverageRun alpha, clip;
    const u8* covered = coverage;
    if (!target.clips.empty()) {
        readClips(target, x, y, clip.data(), count);
        covered = clip.data();
    }
    if (count < kLeastBlocks) {
        for (std::size_t i = 0; i < count; ++i) {
            Color colour = one ? *colours : colours[i];
            if ((coverage && coverage[i] == 0) || (covered && covered[i] == 0)) continue;
            if (coverage) colour.a = multiplyCoverage(colour.a, coverage[i]);
            if (covered != coverage) colour.a = multiplyCoverage(colour.a, clip[i]);
            into[i] = composePixel(into[i], colour, mode);
        }
        return;
    }
    for (std::size_t i = 0; i < count; ++i) alpha[i] = one ? colours->a : colours[i].a;
    if (coverage) for (std::size_t i = 0; i < count; ++i) alpha[i] = multiplyCoverage(alpha[i], coverage[i]);
    if (covered != coverage) for (std::size_t i = 0; i < count; ++i) alpha[i] = multiplyCoverage(alpha[i], clip[i]);
    if (covered != coverage && coverage) for (std::size_t i = 0; i < count; ++i) clip[i] = std::min(clip[i], coverage[i]);
    if (!covered) {
        std::fill_n(clip.data(), count, u8{255});
        covered = clip.data();
    }
    std::array<Color, kBlock> repeated;
    if (one) repeated.fill(*colours);
    for (std::size_t at = 0; at < count; at += kBlock) {
        const std::size_t block = std::min(kBlock, count - at);
        composeBlock(into + at, one ? repeated.data() : colours + at, alpha.data() + at, covered + at, block, mode);
    }
}

} // namespace

void paintRun(RenderTarget& target, WorkMeter& work, i64 x, i64 y, i64 count, Color colour, CompositionMode mode) {
    const auto clips = target.clips.size();
    forRuns(work, count, 1 + clips, [&](i64 first, std::size_t run) {
        if (clips == 0 && colour.a == 255) std::fill_n(rowAt(target, x + first, y), run, colour);
        else composeRun(target, x + first, y, run, &colour, true, nullptr, mode);
    });
}

void paintRun(RenderTarget& target, WorkMeter& work, i64 x, i64 y, std::size_t count, Color colour, const u8* coverage, CompositionMode mode) {
    work.add(count * (1 + target.clips.size()));
    composeRun(target, x, y, count, &colour, true, coverage, mode);
}

void paintRun(RenderTarget& target, WorkMeter& work, i64 x, i64 y, std::size_t count, const Color* colours, CompositionMode mode) {
    work.add(count * (1 + target.clips.size()));
    composeRun(target, x, y, count, colours, false, nullptr, mode);
}

void paintMask(Execution& ex, const MaskValue& mask, Color colour, CompositionMode mode) {
    const MaskBounds bounds = maskBounds(mask);
    const CoverageRows rows(mask);
    const i64 left = std::max<i64>(bounds.x, 0), top = std::max<i64>(bounds.y, 0);
    const i64 right = std::min<i64>(static_cast<i64>(bounds.x) + bounds.width, ex.canvas().width);
    const i64 bottom = std::min<i64>(static_cast<i64>(bounds.y) + bounds.height, ex.canvas().height);
    if (left >= right || top >= bottom) return;
    const auto width = static_cast<u64>(right - left);
    forBands(*ex.workMeter, static_cast<u32>(bottom - top), width * kPaintCost, 1, [&](u32 from, u32 to, WorkMeter& work, bool) {
        CoverageRun coverage;
        for (i64 y = top + from; y < top + to; ++y) {
            forRuns(work, right - left, 1, [&](i64 first, std::size_t count) {
                rows.read(left + first, y, coverage.data(), count);
                paintRun(ex.target, work, left + first, y, count, colour, coverage.data(), mode);
            });
        }
        return true;
    });
}

} // namespace iprop::detail
