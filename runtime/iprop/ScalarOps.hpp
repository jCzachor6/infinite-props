#pragma once

// The scalar operations of spec §9.3 and §9.4 that always succeed, as
// expressions over their operands `a` and `b`. The checked interpreter
// (VmScalarSteps.hpp) and the prepared one (prepared_run.cpp) both expand
// these lists, so an operation has one definition.

#include "iprop/math/Scalar.hpp"

#include <algorithm>
#include <cmath>

namespace iprop::detail {

// i32 arithmetic wraps: it is computed on the operands' 32 bits.
constexpr i32 wrapped(u32 bits) { return static_cast<i32>(bits); }
constexpr u32 bitsOf(i32 value) { return static_cast<u32>(value); }

// (i32 a, i32 b) -> i32
#define IPROP_I32_BINARY(X) \
    X(I32Add, wrapped(bitsOf(a) + bitsOf(b))) \
    X(I32Sub, wrapped(bitsOf(a) - bitsOf(b))) \
    X(I32Mul, wrapped(bitsOf(a) * bitsOf(b))) \
    X(I32And, wrapped(bitsOf(a) & bitsOf(b))) \
    X(I32Or, wrapped(bitsOf(a) | bitsOf(b))) \
    X(I32Xor, wrapped(bitsOf(a) ^ bitsOf(b))) \
    X(I32Shl, wrapped(bitsOf(a) << (bitsOf(b) & 31u))) \
    X(I32ShrS, math::shiftRightSigned(a, bitsOf(b) & 31u)) \
    X(I32ShrU, wrapped(bitsOf(a) >> (bitsOf(b) & 31u))) \
    X(I32Min, std::min(a, b)) \
    X(I32Max, std::max(a, b))

// (i32 a, i32 b) -> bool, stored as 1 or 0
#define IPROP_I32_COMPARE(X) \
    X(I32Eq, a == b) \
    X(I32Ne, a != b) \
    X(I32LtS, a < b) \
    X(I32LtU, bitsOf(a) < bitsOf(b)) \
    X(I32GtS, a > b) \
    X(I32GtU, bitsOf(a) > bitsOf(b)) \
    X(I32LeS, a <= b) \
    X(I32LeU, bitsOf(a) <= bitsOf(b)) \
    X(I32GeS, a >= b) \
    X(I32GeU, bitsOf(a) >= bitsOf(b))

// (i32 a) -> i32
#define IPROP_I32_UNARY(X) \
    X(I32Neg, wrapped(0u - bitsOf(a))) \
    X(I32Not, wrapped(~bitsOf(a)))

// (f32 a, f32 b) -> f32. Division follows IEEE: x/0 is an infinity. The
// first operand of atan2 is y.
#define IPROP_F32_BINARY(X) \
    X(F32Add, a + b) \
    X(F32Sub, a - b) \
    X(F32Mul, a * b) \
    X(F32Div, a / b) \
    X(F32Min, math::f32MinMax(a, b, false)) \
    X(F32Max, math::f32MinMax(a, b, true)) \
    X(F32Pow, math::f32Pow(a, b)) \
    X(F32Atan2, math::f32Atan2(a, b))

// (f32 a, f32 b) -> bool, stored as 1 or 0. A NaN operand makes every
// comparison false except `ne`.
#define IPROP_F32_COMPARE(X) \
    X(F32Eq, a == b) \
    X(F32Ne, a != b) \
    X(F32Lt, a < b) \
    X(F32Gt, a > b) \
    X(F32Le, a <= b) \
    X(F32Ge, a >= b)

// (f32 a) -> f32
#define IPROP_F32_UNARY(X) \
    X(F32Neg, -a) \
    X(F32Abs, std::fabs(a)) \
    X(F32Sqrt, std::sqrt(a)) \
    X(F32Sin, math::f32Sin(a)) \
    X(F32Cos, math::f32Cos(a)) \
    X(F32Floor, std::floor(a)) \
    X(F32Ceil, std::ceil(a)) \
    X(F32Exp, math::f32Exp(a))

} // namespace iprop::detail
