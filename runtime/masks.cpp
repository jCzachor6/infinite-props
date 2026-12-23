#include "iprop/NoiseRows.hpp"
#include "iprop/Rows.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

namespace iprop {

MaskBounds surfaceBounds(const SurfaceBuffer& buffer, const SurfaceMapping& mapping) {
    const auto& raster = buffer.raster;
    if (!raster.width || !raster.height || raster.width > 2147483647u || raster.height > 2147483647u)
        throw std::invalid_argument("surface extent is not representable");
    const auto extent = mapping.transform.mapExtent(
        RasterPoint{static_cast<i32>(raster.width), static_cast<i32>(raster.height)});
    const auto origin = mapping.origin;
    if (static_cast<i64>(origin.x) + extent.x - 1 > std::numeric_limits<i32>::max() ||
        static_cast<i64>(origin.y) + extent.y - 1 > std::numeric_limits<i32>::max())
        throw std::invalid_argument("surface mapping is not representable");
    return {origin.x, origin.y, static_cast<u32>(extent.x), static_cast<u32>(extent.y)};
}

MaskBounds maskBounds(const MaskValue& mask) {
    if (!mask.buffer) throw std::invalid_argument("mask is unassigned");
    return surfaceBounds(*mask.buffer, mask.mapping);
}

u8 maskCoverage(const MaskValue& mask, i64 x, i64 y) {
    const auto& raster = mask.buffer->raster;
    const auto extent = mask.mapping.transform.mapExtent(
        RasterPoint{static_cast<i32>(raster.width), static_cast<i32>(raster.height)});
    x -= mask.mapping.origin.x;
    y -= mask.mapping.origin.y;
    if (x < 0 || y < 0 || x >= extent.x || y >= extent.y) return 0;
    const auto source = mask.mapping.transform.inverse().mapPixel(
        {static_cast<i32>(x), static_cast<i32>(y)}, extent);
    const auto index = static_cast<std::size_t>(source.y) * raster.width + static_cast<u32>(source.x);
    return mask.buffer->format == SurfaceBuffer::Format::A8 ?
        mask.buffer->coverage[index] : raster.pixels[index].a;
}

namespace detail {

MaskBounds validateSurfaceView(Execution& ex, const SurfaceBuffer& buffer, const SurfaceMapping& mapping,
                               bool matchTarget) {
    MaskBounds bounds;
    try { bounds = surfaceBounds(buffer, mapping); }
    catch (const std::invalid_argument& error) { ex.trap(error.what(), ErrorReason::NumericRange); }
    const auto& raster = buffer.raster;
    if (buffer.format != SurfaceBuffer::Format::A8 && buffer.format != SurfaceBuffer::Format::RGBA8)
        ex.trap("unknown surface buffer format", ErrorReason::RuntimeViolation);
    const auto scale = mapping.transform.mapExtent(Vec2{raster.scaleX, raster.scaleY});
    if (!std::isfinite(scale.x) || !std::isfinite(scale.y) || scale.x <= 0 || scale.y <= 0)
        ex.trap("surface raster scale must be finite and positive", ErrorReason::NumericRange);
    if (matchTarget && (!std::isfinite(ex.canvas().scaleX) || !std::isfinite(ex.canvas().scaleY) ||
        scale.x != ex.canvas().scaleX || scale.y != ex.canvas().scaleY))
        ex.trap("surface raster scale does not match the active target", ErrorReason::NumericRange);
    const u64 count = static_cast<u64>(raster.width) * raster.height;
    if ((buffer.format == SurfaceBuffer::Format::A8 && buffer.coverage.size() != count) ||
        (buffer.format == SurfaceBuffer::Format::RGBA8 && raster.pixels.size() != count))
        ex.trap("surface buffer size does not match its extent", ErrorReason::RuntimeViolation);
    return bounds;
}

namespace {

MaskBounds boundsFromEdges(Execution& ex, i64 left, i64 top, i64 right, i64 bottom) {
    if (left < std::numeric_limits<i32>::min() || top < std::numeric_limits<i32>::min() ||
        right - 1 > std::numeric_limits<i32>::max() || bottom - 1 > std::numeric_limits<i32>::max() ||
        right <= left || bottom <= top || right - left > std::numeric_limits<i32>::max() ||
        bottom - top > std::numeric_limits<i32>::max())
        ex.trap("mask mapping is not representable", ErrorReason::NumericRange);
    return {static_cast<i32>(left), static_cast<i32>(top),
        static_cast<u32>(right - left), static_cast<u32>(bottom - top)};
}

std::shared_ptr<SurfaceBuffer> createMask(Execution& ex, const MaskBounds& bounds) {
    const u64 count = static_cast<u64>(bounds.width) * bounds.height;
    // Both zeroing and the normative logical work are reserved before allocation.
    ex.allocateResource(maskBytes(bounds.width, bounds.height));
    auto buffer = ex.resources.makeSurface(maskBytes(bounds.width, bounds.height));
    buffer->format = SurfaceBuffer::Format::A8;
    buffer->raster.width = bounds.width;
    buffer->raster.height = bounds.height;
    buffer->raster.scaleX = ex.canvas().scaleX;
    buffer->raster.scaleY = ex.canvas().scaleY;
    initializeWork(buffer->coverage, static_cast<std::size_t>(count), u8{0}, *ex.workMeter);
    return buffer;
}

// Coverage of samples against the threshold, with a smooth edge `softness` wide.
void coverNoise(const f32* value, std::size_t count, f32 threshold, f32 softness, bool above, u8* out) {
    if (softness == 0.f) {
        for (std::size_t i = 0; i < count; ++i)
            out[i] = (above ? value[i] >= threshold : value[i] <= threshold) ? u8{255} : u8{0};
        return;
    }
    for (std::size_t i = 0; i < count; ++i) {
        const f32 edge = smoothStep((value[i] - threshold) / softness + 0.5f);
        const f32 alpha = above ? edge : 1.f - edge;
        out[i] = static_cast<u8>(static_cast<i32>(alpha * 255.f + 0.5f)); // positive: rounds half up
    }
}

MaskValue noiseMask(Execution& ex, Vec2 origin, Vec2 size, i32 kind, Vec2 frequency,
                    f32 threshold, u32 seed, i32 octaves, f32 softness, i32 comparison, f32 warpAmount) {
    const auto finite = [](Vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); };
    const Vec2 end{origin.x + size.x, origin.y + size.y};
    if (!finite(origin) || !finite(size) || size.x <= 0 || size.y <= 0 || !finite(end) ||
        end.x <= origin.x || end.y <= origin.y)
        ex.trap("noise mask rectangle must be finite, positive and representable", ErrorReason::NumericRange);
    if (kind < 0 || kind >= static_cast<i32>(kNoiseModeNames.size()))
        ex.trap("unknown noise mask kind", ErrorReason::NumericRange);
    if (!finite(frequency) || frequency.x <= 0 || frequency.y <= 0)
        ex.trap("noise mask frequency must be finite and positive", ErrorReason::NumericRange);
    if (!std::isfinite(threshold))
        ex.trap("noise mask threshold must be finite", ErrorReason::NumericRange);
    if (octaves < 1 || octaves > 8)
        ex.trap("noise mask octaves must be in 1..8", ErrorReason::NumericRange);
    if (!std::isfinite(softness) || softness < 0)
        ex.trap("noise mask softness must be finite and nonnegative", ErrorReason::NumericRange);
    if (comparison != kNoiseAbove && comparison != kNoiseBelow)
        ex.trap("unknown noise mask comparison", ErrorReason::NumericRange);
    if (!std::isfinite(warpAmount))
        ex.trap("warp amount out of range", ErrorReason::NumericRange);
    const Vec2 scale{ex.canvas().scaleX, ex.canvas().scaleY};
    if (!finite(scale) || scale.x <= 0 || scale.y <= 0)
        ex.trap("surface raster scale must be finite and positive", ErrorReason::NumericRange);

    // Keep the complete rectangle, including off-target pixels. A conservative
    // pixel bounding box also represents rectangles smaller than one pixel.
    const auto edge = [&](f32 coordinate, f32 component, bool upper) -> i64 {
        const f32 scaled = coordinate * component;
        const double rounded = upper ? std::ceil(static_cast<double>(scaled)) : std::floor(static_cast<double>(scaled));
        if (!std::isfinite(rounded) || rounded < std::numeric_limits<i32>::min() ||
            rounded > static_cast<double>(std::numeric_limits<i32>::max()) + (upper ? 1.0 : 0.0))
            ex.trap("mask mapping is not representable", ErrorReason::NumericRange);
        return static_cast<i64>(rounded);
    };
    const i64 left = edge(origin.x, scale.x, false), top = edge(origin.y, scale.y, false);
    const auto bounds = boundsFromEdges(ex, left, top,
        std::max(left + 1, edge(end.x, scale.x, true)), std::max(top + 1, edge(end.y, scale.y, true)));
    auto buffer = createMask(ex, bounds);
    const NoiseField field{static_cast<NoiseMode>(kind), octaves, seed, warpAmount};
    const auto centre = [](i32 pixel, f32 component) { return (static_cast<f32>(pixel) + 0.5f) / component; };
    // Only pixels whose centre lies in the rectangle are sampled. Centres never
    // move back from one pixel to the next, so those of a row are neighbours.
    i64 first = bounds.x, last = first + bounds.width;
    while (first < last && centre(static_cast<i32>(first), scale.x) < origin.x) ++first;
    while (last > first && centre(static_cast<i32>(last - 1), scale.x) >= end.x) --last;
    const u64 cost = bounds.width * field.steps() * 4;
    forBands(*ex.workMeter, bounds.height, cost, 1, [&](u32 from, u32 to, WorkMeter& work, bool alone) {
        NoiseRun x, value;
        for (u32 row = from; row < to; ++row) {
            work.add();
            const f32 localY = centre(static_cast<i32>(top + row), scale.y);
            if (localY < origin.y || localY >= end.y) continue;
            u8* const coverage = buffer->coverage.data() + static_cast<std::size_t>(row) * bounds.width;
            for (i64 at = first; at < last; at += static_cast<i64>(kNoiseRun)) {
                const auto count = static_cast<std::size_t>(std::min<i64>(last - at, static_cast<i64>(kNoiseRun)));
                const auto pixel = static_cast<i32>(at);
                for (std::size_t i = 0; i < count; ++i) x[i] = centre(pixel + static_cast<i32>(i), scale.x) * frequency.x;
                const f32 y = localY * frequency.y;
                work.add(count * field.steps());
                if (!sampleNoiseRun(field, x, y, value, count)) {
                    if (!alone) return false; // a sample may trap
                    for (std::size_t i = 0; i < count; ++i) {
                        Vec2 point{x[i], y};
                        if (warpAmount != 0.f) point = warpNoisePoint(ex, point, warpAmount, seed);
                        value[i] = sampleNoise(ex, field.mode, point, octaves, seed);
                    }
                }
                coverNoise(value.data(), count, threshold, softness, comparison == kNoiseAbove, coverage + (at - bounds.x));
            }
        }
        return true;
    });
    return {std::move(buffer), {{}, {bounds.x, bounds.y}}};
}

MaskValue algebra(Execution& ex, Opcode op, const MaskValue& a, const MaskValue* b) {
    const auto ab = maskBounds(a);
    auto bounds = ab;
    if (b) {
        const auto bb = maskBounds(*b);
        bounds = boundsFromEdges(ex, std::min<i64>(ab.x, bb.x), std::min<i64>(ab.y, bb.y),
            std::max(static_cast<i64>(ab.x) + ab.width, static_cast<i64>(bb.x) + bb.width),
            std::max(static_cast<i64>(ab.y) + ab.height, static_cast<i64>(bb.y) + bb.height));
    }
    auto buffer = createMask(ex, bounds);
    const CoverageRows left(a), right(b ? *b : a);
    CoverageRun av, bv;
    for (u32 y = 0; y < bounds.height; ++y) {
        u8* const row = buffer->coverage.data() + static_cast<std::size_t>(y) * bounds.width;
        ex.work();
        forRuns(*ex.workMeter, bounds.width, 1, [&](i64 first, std::size_t count) {
            u8* const out = row + first;
            left.read(static_cast<i64>(bounds.x) + first, static_cast<i64>(bounds.y) + y, av.data(), count);
            if (b) right.read(static_cast<i64>(bounds.x) + first, static_cast<i64>(bounds.y) + y, bv.data(), count);
            const auto each = [&](auto combine) {
                for (std::size_t i = 0; i < count; ++i) out[i] = combine(av[i], bv[i]);
            };
            switch (op) {
            case Opcode::MaskUnion: each([](u8 p, u8 q) { return std::max(p, q); }); break;
            case Opcode::MaskIntersect: each([](u8 p, u8 q) { return std::min(p, q); }); break;
            case Opcode::MaskSubtract: each([](u8 p, u8 q) { return std::min(p, static_cast<u8>(255u - q)); }); break;
            default: for (std::size_t i = 0; i < count; ++i) out[i] = static_cast<u8>(255u - av[i]); break;
            }
        });
    }
    return {std::move(buffer), {{}, {bounds.x, bounds.y}}};
}

// The largest (or least) coverage under a disk around every pixel. The disk is
// a stack of horizontal chords, and the extreme of a chord is that of two
// overlapping spans whose length is a power of two. Each source row yields
// those spans once, by doubling, and then the extreme of every chord, which it
// hands to the two rows that lie the chord's distance above and below. Integer
// max/min: the order of the rows cannot matter.
template<bool Expand>
void morphRows(WorkMeter& work, const MaskValue& mask, const MaskBounds& bounds, u32 radius,
               std::span<const i32> halfWidths, std::vector<u8>& coverage, u32 from, u32 to) {
    const auto extreme = [](u8 p, u8 q) { return Expand ? std::max(p, q) : std::min(p, q); };
    const CoverageRows source(mask);
    const std::size_t width = bounds.width, padded = width + 2u * static_cast<std::size_t>(radius);
    std::size_t levels = 1;
    while ((std::size_t{2} << (levels - 1)) <= 2u * static_cast<std::size_t>(radius) + 1u) ++levels;
    std::vector<u8> spans, chord;
    initializeWork(spans, levels * padded, u8{0}, work);
    initializeWork(chord, width, u8{0}, work);
    // Expansion reads the source inside its enlarged bounds. Erosion writes
    // no closer to the border than its radius: what lies there is not covered.
    // The rows `from` to `to` - 1 are written, from those within the radius.
    const i64 height = bounds.height, reach = radius, border = Expand ? 0 : reach;
    const i64 firstWritten = std::max<i64>(from, border), lastWritten = std::min<i64>(to, height - border);
    const i64 firstRead = std::max(firstWritten - reach, reach - border), lastRead = std::min(lastWritten + reach, height - reach + border);
    for (i64 y = firstRead; y < lastRead; ++y) {
        work.add(levels * padded);
        source.read(static_cast<i64>(bounds.x) - reach, static_cast<i64>(bounds.y) + y, spans.data(), padded);
        for (std::size_t level = 1; level < levels; ++level) {
            const std::size_t half = std::size_t{1} << (level - 1);
            const u8* const shorter = spans.data() + (level - 1) * padded;
            u8* const longer = spans.data() + level * padded;
            for (std::size_t x = 0; x + 2 * half <= padded; ++x) longer[x] = extreme(shorter[x], shorter[x + half]);
        }
        for (i64 distance = 0; distance <= reach; ++distance) {
            const i64 above = y - distance, below = y + distance;
            const bool writesAbove = above >= firstWritten && above < lastWritten;
            const bool writesBelow = distance != 0 && below >= firstWritten && below < lastWritten;
            if (!writesAbove && !writesBelow) continue;
            work.add(width);
            const auto half = static_cast<std::size_t>(halfWidths[static_cast<std::size_t>(reach + distance)]);
            const std::size_t length = 2 * half + 1;
            std::size_t level = 0;
            while ((std::size_t{2} << level) <= length) ++level;
            const u8* const left = spans.data() + level * padded + (radius - half);
            const u8* const right = left + length - (std::size_t{1} << level);
            for (std::size_t x = 0; x < width; ++x) chord[x] = extreme(left[x], right[x]);
            for (const auto& [written, row] : {std::pair(writesAbove, above), std::pair(writesBelow, below)}) {
                if (!written) continue;
                u8* const out = coverage.data() + static_cast<std::size_t>(row) * width;
                for (std::size_t x = 0; x < width; ++x) out[x] = extreme(out[x], chord[x]);
            }
        }
    }
}

// What morphology counts against the 64 MiB of a generation beside its result.
constexpr u64 kMorphologyScratch = 2580;

MaskValue morph(Execution& ex, const MaskValue& mask, i32 radius, bool expand) {
    if (radius < 0 || radius > kMaxMaskRadius)
        ex.trap("mask radius must be in 0..64", ErrorReason::NumericRange);
    auto bounds = maskBounds(mask);
    if (expand) bounds = boundsFromEdges(ex, static_cast<i64>(bounds.x) - radius,
        static_cast<i64>(bounds.y) - radius, static_cast<i64>(bounds.x) + bounds.width + radius,
        static_cast<i64>(bounds.y) + bounds.height + radius);
    // The disk needs no temporary heap allocation outside the arena. A
    // monotone integer boundary computes the row extents.
    std::array<i32, 2 * kMaxMaskRadius + 1> halfWidths{};
    i32 horizontal = radius;
    for (i32 dy = 0; dy <= radius; ++dy) {
        ex.work();
        while (horizontal * horizontal + dy * dy > radius * radius) { ex.work(); --horizontal; }
        halfWidths[static_cast<std::size_t>(radius + dy)] = horizontal;
        halfWidths[static_cast<std::size_t>(radius - dy)] = horizontal;
    }
    const bool vanishes = !expand && (bounds.width <= static_cast<u32>(2 * radius) ||
        bounds.height <= static_cast<u32>(2 * radius));
    auto buffer = createMask(ex, bounds);
    if (vanishes) return {std::move(buffer), {{}, {bounds.x, bounds.y}}};
    const ResourceReservation scratch(ex.resources, radius > 1 ? kMorphologyScratch : 0);
    const auto reach = static_cast<u32>(radius);
    // Every pixel the disk can lie around starts covered.
    for (u32 y = reach; !expand && y < bounds.height - reach; ++y)
        std::fill_n(buffer->coverage.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(y) * bounds.width),
                    bounds.width, u8{255});
    // A band also reads the rows around its own, so it has many of its own.
    forBands(*ex.workMeter, bounds.height, static_cast<u64>(bounds.width) * (reach + 8u), 4 * reach, [&](u32 from, u32 to, WorkMeter& work, bool) {
        if (expand) morphRows<true>(work, mask, bounds, reach, halfWidths, buffer->coverage, from, to);
        else morphRows<false>(work, mask, bounds, reach, halfWidths, buffer->coverage, from, to);
        return true;
    });
    return {std::move(buffer), {{}, {bounds.x, bounds.y}}};
}

} // namespace

MaskValue Execution::popMask(bool matchTarget) {
    auto mask = popHandle<MaskValue>("mask");
    validateSurfaceView(*this, *mask.buffer, mask.mapping, matchTarget);
    return mask;
}

void Execution::beginClip(std::size_t labelDepth) {
    const auto mask = popMask();
    if (layerScopes.size() >= kMaxSurfaceScopes)
        trap("surface scope depth exceeds 32", ErrorReason::RuntimeViolation);
    LayerScope scope;
    scope.frameDepth = frames.size();
    scope.labelDepth = labelDepth;
    scope.isClip = true;
    scope.savedClipDepth = target.clips.size();
    layerScopes.push_back(std::move(scope));
    target.clips.push_back(mask);
}

u8 clipCoverage(Execution& ex, i32 x, i32 y) {
    u8 coverage = 255;
    for (const auto& mask : ex.target.clips)
        { ex.work(); coverage = multiplyCoverage(coverage, maskCoverage(mask, x, y)); }
    return coverage;
}

void weatherPixel(Execution& ex, i32 x, i32 y, Color proposed) {
    if (ex.target.clips.empty()) {
        ex.canvas().at(static_cast<u32>(x), static_cast<u32>(y)) = proposed;
        return;
    }
    const auto coverage = clipCoverage(ex, x, y);
    if (!coverage) return;
    auto& old = ex.canvas().at(static_cast<u32>(x), static_cast<u32>(y));
    const auto mix = [coverage](u8 a, u8 b) {
        return static_cast<u8>((static_cast<u32>(a) * (255u - coverage) +
            static_cast<u32>(b) * coverage + 127u) / 255u);
    };
    old = {mix(old.r, proposed.r), mix(old.g, proposed.g), mix(old.b, proposed.b), mix(old.a, proposed.a)};
}

bool stepMasks(Execution& ex, Instruction ins) {
    switch (ins.opcode) {
    case Opcode::NoiseMask: case Opcode::NoiseMaskConfig: {
        f32 warpAmount = 0.f, softness = 0.f;
        i32 comparison = kNoiseAbove, octaves = 4;
        if (ins.opcode == Opcode::NoiseMaskConfig) {
            warpAmount = ex.popF32(); comparison = ex.popI32();
            softness = ex.popF32(); octaves = ex.popI32();
        }
        const u32 seed = static_cast<u32>(ex.popI32());
        const f32 threshold = ex.popF32();
        const Vec2 frequency = ex.popVec2();
        const i32 kind = ex.popI32();
        const Vec2 size = ex.popVec2(), origin = ex.popVec2();
        ex.push(noiseMask(ex, origin, size, kind, frequency, threshold, seed, octaves, softness, comparison, warpAmount));
        ++ex.frame().ip;
        return true;
    }
    case Opcode::MaskFrom: {
        const auto image = ex.popLayer();
        validateSurfaceView(ex, *image.buffer, image.mapping, true);
        ex.push(MaskValue{image.buffer, image.mapping});
        break;
    }
    case Opcode::MaskUnion: case Opcode::MaskIntersect: case Opcode::MaskSubtract: {
        const auto b = ex.popMask(), a = ex.popMask();
        ex.push(algebra(ex, ins.opcode, a, &b));
        break;
    }
    case Opcode::MaskInvert: {
        const auto mask = ex.popMask();
        ex.push(algebra(ex, ins.opcode, mask, nullptr));
        break;
    }
    case Opcode::MaskExpand: case Opcode::MaskShrink: {
        const auto radius = ex.popI32();
        const auto mask = ex.popMask();
        ex.push(morph(ex, mask, radius, ins.opcode == Opcode::MaskExpand));
        break;
    }
    case Opcode::MaskOffset: {
        const auto dy = ex.popI32(), dx = ex.popI32();
        auto mask = ex.popMask();
        const auto bounds = maskBounds(mask);
        const auto shifted = boundsFromEdges(ex, static_cast<i64>(bounds.x) + dx,
            static_cast<i64>(bounds.y) + dy, static_cast<i64>(bounds.x) + bounds.width + dx,
            static_cast<i64>(bounds.y) + bounds.height + dy);
        mask.mapping.origin = {shifted.x, shifted.y};
        ex.push(std::move(mask));
        break;
    }
    case Opcode::SurfacePaintMask: {
        if (!validCompositionMode(ins.operand)) ex.trap("unknown surface blend mode", ErrorReason::InvalidInstruction);
        const auto color = ex.popColor();
        const auto mask = ex.popMask();
        paintMask(ex, mask, color, resolveComposition(static_cast<CompositionMode>(ins.operand), ex.target.mode));
        break;
    }
    default: return false;
    }
    ++ex.frame().ip;
    return true;
}

} // namespace detail
} // namespace iprop
