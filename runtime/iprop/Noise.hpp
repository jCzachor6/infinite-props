#pragma once

#include "iprop/Types.hpp"
#include <array>
#include <limits>
#include <string_view>

namespace iprop::detail {

// Internal scalar kernels shared by VM noise instructions and A8 generation.
// Callers reserve native work before sampling; these adapters do not charge.
struct Execution;
enum class NoiseMode : i32 { Value = 0, Grad = 1, Fbm = 2, Cell = 3, CellEdge = 4, Ridge = 5 };
inline constexpr std::array<std::string_view, 6> kNoiseModeNames{
    "mode_value", "mode_grad", "mode_fbm", "mode_cell", "mode_cell_edge", "mode_ridge"};
inline constexpr i32 kNoiseAbove = 0, kNoiseBelow = 1;
f32 sampleNoise(Execution& ex, NoiseMode kind, Vec2 point, i32 octaves, u32 seed);
Vec2 warpNoisePoint(Execution& ex, Vec2 point, f32 amount, u32 seed);

// splitmix32 (spec §12.1), pinned bit-exactly.
constexpr u32 hash32(u32 x) {
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}
// [0, 1) from the top 24 bits of a hash (spec §12.2).
constexpr f32 hashUnit(u32 h) { return static_cast<f32>(h >> 8u) / 16777216.0f; }
// spec §12.6: t clamped, t*t*(3-2t).
constexpr f32 smoothStep(f32 t) {
    t = t < 0.f ? 0.f : t > 1.f ? 1.f : t;
    return t * t * (3.f - 2.f * t);
}

// The noise instructions (spec §12.4, §12.5, §12.10). They count their own
// steps and trap on a coordinate out of range.
f32 valueNoise(Execution& ex, f32 x, f32 y, u32 seed);
f32 faultNoise(Execution& ex, f32 x, f32 y, u32 seed);
f32 gradNoise(Execution& ex, f32 x, f32 y, u32 seed);
f32 fbmNoise(Execution& ex, f32 x, f32 y, i32 octaves, u32 seed);
f32 ridgeNoise(Execution& ex, f32 x, f32 y, i32 octaves, u32 seed);
struct CellSample {
    f32 first = std::numeric_limits<f32>::infinity();
    f32 second = std::numeric_limits<f32>::infinity();
    u32 winner = 0;
};
CellSample cellNoise(Execution& ex, f32 x, f32 y, u32 seed);
Vec2 cellJitter(Execution& ex, i32 cx, i32 cy, u32 seed);

// Draws from the current frame's stream (spec §12.2, v0.5 §3): unit(), an
// index below n, and uniform ranges whose bounds the caller has checked.
f32 drawUnit(Execution& ex);
i32 drawIndex(Execution& ex, u32 n);
i32 uniformInt(Execution& ex, i32 lo, i32 hi);
f32 uniformFloat(Execution& ex, f32 lo, f32 hi);

} // namespace iprop::detail
