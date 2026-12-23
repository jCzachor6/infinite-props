#include "iprop/NoiseRows.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <type_traits>

namespace iprop::detail {
namespace {

// Whether every point times `frequency` lies inside the lattice.
bool insideLattice(const NoiseRun& x, const NoiseRun& y, std::size_t count, f32 frequency) {
    u32 outside = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const f32 px = x[i] * frequency, py = y[i] * frequency;
        outside |= static_cast<u32>(!inLattice(px)) | static_cast<u32>(!inLattice(py));
    }
    return outside == 0;
}

// Gradient noise at every point times `frequency`; false outside the lattice.
bool gradients(const NoiseRun& x, const NoiseRun& y, std::size_t count, f32 frequency, u32 seed, NoiseRun& out) {
    if (!insideLattice(x, y, count, frequency)) return false;
    for (std::size_t i = 0; i < count; ++i) out[i] = gradientAt(x[i] * frequency, y[i] * frequency, seed);
    return true;
}

// The same along a row. Neighbours mostly share their lattice cell, so each
// cell's corners are hashed once: the products that depend on the row alone
// are those of gradientAt.
bool gradients(const NoiseRun& x, f32 y, std::size_t count, f32 frequency, u32 seed, NoiseRun& out) {
    const f32 py = y * frequency;
    if (!inLattice(x[0] * frequency) || !inLattice(x[count - 1] * frequency) || !inLattice(py)) return false;
    const i32 firstCell = latticeCell(x[0] * frequency), lastCell = latticeCell(x[count - 1] * frequency);
    const auto cells = static_cast<std::size_t>(static_cast<i64>(lastCell) - firstCell + 1);
    if (cells * 4 > count) {
        for (std::size_t i = 0; i < count; ++i) out[i] = gradientAt(x[i] * frequency, py, seed);
        return true;
    }
    const i32 row = latticeCell(py);
    const f32 fy = py - static_cast<f32>(row), v = math::quinticPolynomial(fy);
    // Two corners one above the other: their gradients' x, and y against the
    // offset from the corner.
    struct Side { f32 topX, topY, bottomX, bottomY; };
    const auto side = [&](i64 cell) -> Side {
        const u32 column = static_cast<u32>(cell) * kLatticeX, line = static_cast<u32>(row) * kLatticeY;
        const Vec2 top = gradientOf(hash32(seed ^ line ^ column));
        const Vec2 bottom = gradientOf(hash32(seed ^ (line + kLatticeY) ^ column));
        return {top.x, top.y * (fy - 0.f), bottom.x, bottom.y * (fy - 1.f)};
    };
    const f32 spacing = (x[count - 1] - x[0]) * frequency / static_cast<f32>(count);
    i64 known = 0; // the cell whose left side is `right`
    Side right{};
    for (std::size_t i = 0; i < count;) {
        const i32 cell = latticeCell(x[i] * frequency);
        const f32 corner = static_cast<f32>(cell);
        // The points of this cell end about where the spacing says.
        const f32 room = (corner + 1.f - x[i] * frequency) / spacing;
        std::size_t end = room < static_cast<f32>(count - i) ? i + static_cast<std::size_t>(std::max(room, 0.f)) + 1 : count;
        end = std::min(end, count);
        while (end < count && latticeCell(x[end] * frequency) == cell) ++end;
        while (end > i + 1 && latticeCell(x[end - 1] * frequency) != cell) --end;
        const Side left = i != 0 && known == cell ? right : side(cell);
        known = static_cast<i64>(cell) + 1;
        right = side(known);
        // Four at a time, also past the cell: its next neighbour writes those.
        const std::size_t whole = std::min(count, i + ((end - i + 3) & ~std::size_t{3}));
        for (; i < whole; ++i) {
            const f32 fx = x[i] * frequency - corner, u = math::quinticPolynomial(fx);
            const f32 p = (left.topX * (fx - 0.f) + left.topY) * (1.f - u) + (right.topX * (fx - 1.f) + right.topY) * u;
            const f32 q = (left.bottomX * (fx - 0.f) + left.bottomY) * (1.f - u) + (right.bottomX * (fx - 1.f) + right.bottomY) * u;
            out[i] = p * (1.f - v) + q * v;
        }
        i = end;
    }
    return true;
}

// Adds the octaves of fBm, or of ridge noise, to `sum` and normalizes it. The
// points are those of a row, or each has its own y.
template<bool Ridge, class Y>
bool sampleOctaves(const NoiseRun& x, const Y& y, std::size_t count, i32 octaves, u32 seed, NoiseRun& sum) {
    NoiseRun g;
    std::fill_n(sum.data(), count, 0.f);
    f32 amplitude = Ridge ? 0.5f : 1.f, frequency = 1.f, total = 0.f;
    for (i32 octave = 0; octave < octaves; ++octave) {
        if (!gradients(x, y, count, frequency, seed + static_cast<u32>(octave) * kOctaveSeed, g)) return false;
        for (std::size_t i = 0; i < count; ++i) {
            if constexpr (Ridge) {
                const f32 crest = 1.f - std::fabs(g[i]);
                sum[i] += crest * crest * amplitude;
            } else {
                sum[i] += amplitude * g[i];
            }
        }
        total += amplitude;
        amplitude *= 0.5f;
        frequency *= 2.f;
    }
    for (std::size_t i = 0; i < count; ++i) sum[i] = sum[i] / total;
    return true;
}

// Points of cell noise, their cells and the two least squared distances to a
// feature point so far.
struct CellRun {
    NoiseRun x, y, first, second;
    std::array<i32, kNoiseRun> column, row;
    std::size_t count = 0;

    // Compares every point with the feature point of the cell at an offset
    // from its own.
    void visit(i32 dx, i32 dy, u32 seed) {
        for (std::size_t i = 0; i < count; ++i) {
            const i32 cx = column[i] + dx, cy = row[i] + dy;
            const u32 h = cellHash(seed, cx, cy);
            const f32 rx = featureAt(cx, h) - x[i], ry = featureAt(cy, hash32(h ^ kFeatureY)) - y[i];
            const f32 squared = rx * rx + ry * ry;
            const f32 nearest = first[i], next = second[i];
            const bool closer = squared < nearest;
            second[i] = closer ? nearest : squared < next ? squared : next;
            first[i] = closer ? squared : nearest;
        }
    }
};

// The distances to the nearest and second nearest feature point, `second` less
// `first` for the edge mode. The two least squares are kept: a rounded square
// root never changes their order, so one root at the end gives the distances
// that comparing roots would keep.
bool sampleCells(const NoiseRun& x, const NoiseRun& y, std::size_t count, u32 seed, bool edge, NoiseRun& out) {
    u32 outside = 0;
    for (std::size_t i = 0; i < count; ++i) outside |= static_cast<u32>(!inCells(x[i])) | static_cast<u32>(!inCells(y[i]));
    if (outside) return false;
    CellRun near;
    near.count = count;
    for (std::size_t i = 0; i < count; ++i) {
        near.x[i] = x[i];
        near.y[i] = y[i];
        near.column[i] = latticeCell(x[i]);
        near.row[i] = latticeCell(y[i]);
    }
    std::fill_n(near.first.data(), count, std::numeric_limits<f32>::infinity());
    std::fill_n(near.second.data(), count, std::numeric_limits<f32>::infinity());
    for (i32 dy = -1; dy <= 1; ++dy) for (i32 dx = -1; dx <= 1; ++dx) near.visit(dx, dy, seed);
    // The feature points of the outer cells lie more than a whole cell away,
    // and rounding keeps their squares at one or above. Only the few points
    // that have found nothing closer look there.
    CellRun far;
    std::array<std::size_t, kNoiseRun> from;
    for (std::size_t i = 0; i < count; ++i) {
        if (!((edge ? near.second[i] : near.first[i]) > 1.f)) continue;
        const std::size_t at = far.count++;
        from[at] = i;
        far.x[at] = near.x[i];
        far.y[at] = near.y[i];
        far.column[at] = near.column[i];
        far.row[at] = near.row[i];
        far.first[at] = near.first[i];
        far.second[at] = near.second[i];
    }
    if (far.count != 0) {
        for (i32 dy = -2; dy <= 2; ++dy) for (i32 dx = -2; dx <= 2; ++dx)
            if (dx * dx == 4 || dy * dy == 4) far.visit(dx, dy, seed);
        for (std::size_t at = 0; at < far.count; ++at) {
            near.first[from[at]] = far.first[at];
            near.second[from[at]] = far.second[at];
        }
    }
    if (edge) for (std::size_t i = 0; i < count; ++i) out[i] = std::sqrt(near.second[i]) - std::sqrt(near.first[i]);
    else for (std::size_t i = 0; i < count; ++i) out[i] = std::sqrt(near.first[i]);
    return true;
}

// Where noise.warp_vec moves the points of a row: by two four-octave fields.
bool warp(const NoiseRun& x, f32 y, std::size_t count, f32 amount, u32 seed, NoiseRun& movedX, NoiseRun& movedY) {
    NoiseRun qx, qy, shifted{};
    if (!sampleOctaves<false>(x, y, count, 4, seed, qx)) return false;
    for (std::size_t i = 0; i < count; ++i) shifted[i] = x[i] + 3.7f;
    if (!sampleOctaves<false>(shifted, y + 9.1f, count, 4, seed, qy)) return false;
    for (std::size_t i = 0; i < count; ++i) {
        movedX[i] = x[i] + amount * qx[i];
        movedY[i] = y + amount * qy[i];
    }
    return insideLattice(movedX, movedY, count, 1.f);
}

// The field at the points of a row, or at points that each have their own y.
template<class Y> bool sample(const NoiseField& field, const NoiseRun& x, const Y& y, std::size_t count, NoiseRun& out) {
    constexpr bool level = std::is_same_v<Y, f32>;
    const u32 seed = field.seed;
    switch (field.mode) {
    case NoiseMode::Fbm: return sampleOctaves<false>(x, y, count, field.octaves, seed, out);
    case NoiseMode::Ridge: return sampleOctaves<true>(x, y, count, field.octaves, seed, out);
    case NoiseMode::Grad: return gradients(x, y, count, 1.f, seed, out);
    default: break;
    }
    if constexpr (level) {
        NoiseRun each;
        std::fill_n(each.data(), count, y);
        return sample(field, x, each, count, out);
    } else {
        if (field.mode != NoiseMode::Value) return sampleCells(x, y, count, seed, field.mode == NoiseMode::CellEdge, out);
        if (!insideLattice(x, y, count, 1.f)) return false;
        for (std::size_t i = 0; i < count; ++i) out[i] = valueAt(x[i], y[i], seed);
        return true;
    }
}

} // namespace

u64 NoiseField::steps() const {
    const u64 octaveSteps = 5; // four corners and the octave
    u64 sample = 4;
    if (mode == NoiseMode::Fbm || mode == NoiseMode::Ridge) sample = octaveSteps * static_cast<u64>(octaves);
    if (mode == NoiseMode::Cell || mode == NoiseMode::CellEdge) sample = 30; // 25 cells in five rows
    return 1 + sample + (warp != 0.f ? 2 * 4 * octaveSteps : 0);
}

bool sampleNoiseRun(const NoiseField& field, const NoiseRun& x, f32 y, NoiseRun& out, std::size_t count) {
    if (field.warp == 0.f) return sample(field, x, y, count, out);
    NoiseRun movedX, movedY;
    return warp(x, y, count, field.warp, field.seed, movedX, movedY) && sample(field, movedX, movedY, count, out);
}

} // namespace iprop::detail
