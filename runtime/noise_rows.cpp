#include "iprop/NoiseRows.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace iprop::detail {
namespace {

using Run = std::array<f32, kNoiseRun>;

// Whether every point times `frequency` lies inside the lattice.
bool insideLattice(const f32* x, const f32* y, std::size_t count, f32 frequency) {
    u32 outside = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const f32 px = x[i] * frequency, py = y[i] * frequency;
        outside |= static_cast<u32>(!inLattice(px)) | static_cast<u32>(!inLattice(py));
    }
    return outside == 0;
}

// Adds the octaves of fBm, or of ridge noise, to `sum` and normalizes it.
template<bool Ridge> bool sampleOctaves(const f32* x, const f32* y, std::size_t count, i32 octaves, u32 seed, f32* sum) {
    std::fill_n(sum, count, 0.f);
    f32 amplitude = Ridge ? 0.5f : 1.f, frequency = 1.f, total = 0.f;
    for (i32 octave = 0; octave < octaves; ++octave) {
        if (!insideLattice(x, y, count, frequency)) return false;
        const u32 octaveSeed = seed + static_cast<u32>(octave) * kOctaveSeed;
        for (std::size_t i = 0; i < count; ++i) {
            const f32 g = gradientAt(x[i] * frequency, y[i] * frequency, octaveSeed);
            if constexpr (Ridge) {
                const f32 crest = 1.f - std::fabs(g);
                sum[i] += crest * crest * amplitude;
            } else {
                sum[i] += amplitude * g;
            }
        }
        total += amplitude;
        amplitude *= 0.5f;
        frequency *= 2.f;
    }
    for (std::size_t i = 0; i < count; ++i) sum[i] = sum[i] / total;
    return true;
}

// The distances to the nearest and second nearest feature point, `second` less
// `first` for the edge mode. The two least squares are kept: a rounded square
// root never changes their order, so one root at the end gives the distances
// that comparing roots would keep.
bool sampleCells(const f32* x, const f32* y, std::size_t count, u32 seed, bool edge, f32* out) {
    std::array<i32, kNoiseRun> column, row;
    Run first, second;
    u32 outside = 0;
    for (std::size_t i = 0; i < count; ++i) outside |= static_cast<u32>(!inCells(x[i])) | static_cast<u32>(!inCells(y[i]));
    if (outside) return false;
    for (std::size_t i = 0; i < count; ++i) {
        column[i] = latticeCell(x[i]);
        row[i] = latticeCell(y[i]);
    }
    std::fill_n(first.data(), count, std::numeric_limits<f32>::infinity());
    std::fill_n(second.data(), count, std::numeric_limits<f32>::infinity());
    for (i32 dy = -2; dy <= 2; ++dy) for (i32 dx = -2; dx <= 2; ++dx) {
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
    if (edge) for (std::size_t i = 0; i < count; ++i) out[i] = std::sqrt(second[i]) - std::sqrt(first[i]);
    else for (std::size_t i = 0; i < count; ++i) out[i] = std::sqrt(first[i]);
    return true;
}

// Moves the points as noise.warp_vec does: by two four-octave fields.
bool warp(f32* x, f32* y, std::size_t count, f32 amount, u32 seed) {
    Run qx, qy, sx, sy;
    if (!sampleOctaves<false>(x, y, count, 4, seed, qx.data())) return false;
    for (std::size_t i = 0; i < count; ++i) {
        sx[i] = x[i] + 3.7f;
        sy[i] = y[i] + 9.1f;
    }
    if (!sampleOctaves<false>(sx.data(), sy.data(), count, 4, seed, qy.data())) return false;
    for (std::size_t i = 0; i < count; ++i) {
        sx[i] = x[i] + amount * qx[i];
        sy[i] = y[i] + amount * qy[i];
    }
    if (!insideLattice(sx.data(), sy.data(), count, 1.f)) return false;
    std::copy_n(sx.data(), count, x);
    std::copy_n(sy.data(), count, y);
    return true;
}

} // namespace

u64 NoiseField::steps() const {
    const u64 octaveSteps = 5; // four corners and the octave
    u64 sample = 4;
    if (mode == NoiseMode::Fbm || mode == NoiseMode::Ridge) sample = octaveSteps * static_cast<u64>(octaves);
    if (mode == NoiseMode::Cell || mode == NoiseMode::CellEdge) sample = 30; // 25 cells in five rows
    return 1 + sample + (warp != 0.f ? 2 * 4 * octaveSteps : 0);
}

bool sampleNoiseRun(const NoiseField& field, f32* x, f32* y, f32* out, std::size_t count) {
    if (field.warp != 0.f && !warp(x, y, count, field.warp, field.seed)) return false;
    switch (field.mode) {
    case NoiseMode::Fbm: return sampleOctaves<false>(x, y, count, field.octaves, field.seed, out);
    case NoiseMode::Ridge: return sampleOctaves<true>(x, y, count, field.octaves, field.seed, out);
    case NoiseMode::Cell: case NoiseMode::CellEdge:
        return sampleCells(x, y, count, field.seed, field.mode == NoiseMode::CellEdge, out);
    default: break;
    }
    if (!insideLattice(x, y, count, 1.f)) return false;
    const u32 seed = field.seed;
    if (field.mode == NoiseMode::Grad) for (std::size_t i = 0; i < count; ++i) out[i] = gradientAt(x[i], y[i], seed);
    else for (std::size_t i = 0; i < count; ++i) out[i] = valueAt(x[i], y[i], seed);
    return true;
}

} // namespace iprop::detail
