#pragma once

// Lattice noise at many points together (internal). Every point goes through
// the operations of the noise instructions (spec §12.4, §12.10) in their
// written order, so its value is theirs bit for bit; the loops have no calls,
// branches or steps, which lets compilers run several points at once.

#include "iprop/Noise.hpp"
#include "iprop/math/Curves.hpp"

#include <array>
#include <bit>
#include <cstddef>

namespace iprop::detail {

inline constexpr u32 kLatticeX = 73856093u, kLatticeY = 19349663u; // spec §12.4
inline constexpr u32 kOctaveSeed = 0x9e3779b9u;

// Whether the lattice cell of a coordinate, and the next one, are i32 values.
// False for a NaN.
constexpr bool inLattice(f32 coordinate) { return coordinate >= -2147483648.f && coordinate < 2147483648.f; }
// floor() of a coordinate inside the lattice.
constexpr i32 latticeCell(f32 coordinate) {
    const auto truncated = static_cast<i32>(coordinate);
    return truncated - (coordinate < static_cast<f32>(truncated) ? 1 : 0);
}

// The corner's gradient, one of eight by h & 7: (±1, ±1), (±1, 0), (0, ±1).
IPROP_ALWAYS_INLINE constexpr Vec2 gradientOf(u32 h) {
    const u32 g = h & 7u, one = 0x3f800000u, odd = g << 31u, second = (g & 2u) << 30u;
    const u32 x = g < 6u ? one | odd : 0u;
    const u32 y = g < 4u ? one | second : g < 6u ? 0u : one | odd;
    return {std::bit_cast<f32>(x), std::bit_cast<f32>(y)};
}
// ... against the offset from the corner.
IPROP_ALWAYS_INLINE constexpr f32 gradientCorner(u32 h, f32 dx, f32 dy) {
    const Vec2 gradient = gradientOf(h);
    return gradient.x * dx + gradient.y * dy;
}
// Gradient noise (spec §12.10) at a point inside the lattice.
IPROP_ALWAYS_INLINE constexpr f32 gradientAt(f32 x, f32 y, u32 seed) {
    const i32 ix = latticeCell(x), iy = latticeCell(y);
    const f32 fx = x - static_cast<f32>(ix), fy = y - static_cast<f32>(iy);
    const f32 u = math::quinticPolynomial(fx), v = math::quinticPolynomial(fy);
    const u32 column = static_cast<u32>(ix) * kLatticeX, row = seed ^ (static_cast<u32>(iy) * kLatticeY);
    const u32 below = seed ^ (static_cast<u32>(iy) * kLatticeY + kLatticeY);
    const f32 n00 = gradientCorner(hash32(row ^ column), fx - 0.f, fy - 0.f);
    const f32 n10 = gradientCorner(hash32(row ^ (column + kLatticeX)), fx - 1.f, fy - 0.f);
    const f32 n01 = gradientCorner(hash32(below ^ column), fx - 0.f, fy - 1.f);
    const f32 n11 = gradientCorner(hash32(below ^ (column + kLatticeX)), fx - 1.f, fy - 1.f);
    const f32 p = n00 * (1.f - u) + n10 * u;
    const f32 q = n01 * (1.f - u) + n11 * u;
    return p * (1.f - v) + q * v;
}
// Value noise (spec §12.4) at a point of the cell (ix, iy).
IPROP_ALWAYS_INLINE constexpr f32 valueInCell(i32 ix, i32 iy, f32 x, f32 y, u32 seed) {
    const f32 u = smoothStep(x - static_cast<f32>(ix)), v = smoothStep(y - static_cast<f32>(iy));
    const u32 column = static_cast<u32>(ix) * kLatticeX, row = seed ^ (static_cast<u32>(iy) * kLatticeY);
    const u32 below = seed ^ (static_cast<u32>(iy) * kLatticeY + kLatticeY);
    const f32 p = hashUnit(hash32(row ^ column)) * (1.f - u) + hashUnit(hash32(row ^ (column + kLatticeX))) * u;
    const f32 q = hashUnit(hash32(below ^ column)) * (1.f - u) + hashUnit(hash32(below ^ (column + kLatticeX))) * u;
    return p * (1.f - v) + q * v;
}
// ... at a point inside the lattice.
IPROP_ALWAYS_INLINE constexpr f32 valueAt(f32 x, f32 y, u32 seed) {
    return valueInCell(latticeCell(x), latticeCell(y), x, y, seed);
}

inline constexpr i32 kExactCellLimit = 16777216; // 2^24: every integer is exact in f32
// Whether a cell and the next one have origins that are exact in binary32.
constexpr bool exactCell(i32 cell) { return cell >= -kExactCellLimit && cell < kExactCellLimit; }
// The same for every cell within two of a coordinate's.
constexpr bool inCells(f32 coordinate) {
    return coordinate >= static_cast<f32>(2 - kExactCellLimit) && coordinate < static_cast<f32>(kExactCellLimit - 2);
}
// The float below a finite one.
constexpr f32 floatBelow(f32 value) {
    const u32 bits = std::bit_cast<u32>(value);
    return std::bit_cast<f32>(value > 0.f ? bits - 1u : value < 0.f ? bits + 1u : 0x80000001u);
}
// The feature point of an exact cell in one axis, kept inside [cell, cell + 1)
// when the sum rounds up to the next cell (spec §12.10).
IPROP_ALWAYS_INLINE constexpr f32 featureAt(i32 cell, u32 h) {
    const f32 coordinate = static_cast<f32>(cell) + hashUnit(h);
    return coordinate >= static_cast<f32>(cell + 1) ? floatBelow(coordinate) : coordinate;
}
constexpr u32 cellHash(u32 seed, i32 cx, i32 cy) {
    return hash32(seed ^ (static_cast<u32>(cx) * kLatticeX) ^ (static_cast<u32>(cy) * kLatticeY));
}
constexpr u32 kFeatureY = 0x9e3779b9u; // mixes a cell's hash into its y offset

// One noise field, as a noise mask describes it.
struct NoiseField {
    NoiseMode mode = NoiseMode::Value;
    i32 octaves = 1; // 1..8
    u32 seed = 0;
    f32 warp = 0.f;  // finite; zero moves no point
    // The logical steps of one sample.
    u64 steps() const;
};
inline constexpr std::size_t kNoiseRun = 256;
using NoiseRun = std::array<f32, kNoiseRun>;

// Samples the field at the first `count` points of a row into `out`: their x,
// which never decreases, and the y they share. Returns false when a sample
// would trap or lies beyond the exact cells: sampling the points one by one
// then finds the values or the error.
bool sampleNoiseRun(const NoiseField& field, const NoiseRun& x, f32 y, NoiseRun& out, std::size_t count);

} // namespace iprop::detail
