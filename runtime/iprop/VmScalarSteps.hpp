#pragma once

// The three instruction groups a generated program spends its instructions
// in: stack and constants, structured control flow and scalar arithmetic.
// They are defined inline so the interpreter loop reaches them through one
// jump table, without a call; every other group stays in its own source file.
// Included at the end of VmInternals.hpp, which declares Execution.

#include "iprop/ScalarOps.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace iprop::detail {

// Stack and constant instructions (spec §9.2). Returns true when handled.
IPROP_ALWAYS_INLINE bool stepStack(Execution& ex, Instruction ins) {
    Frame& frame = ex.frames.back();
    switch (ins.opcode) {
    case Opcode::ConstI32:
        if (ins.operand >= ex.file.pool.ints.size()) {
            ex.trap("i32 constant index out of range", ErrorReason::IndexRange);
        }
        ex.push(ex.file.pool.ints[ins.operand]);
        break;
    case Opcode::ConstF32:
        if (ins.operand >= ex.file.pool.floats.size()) {
            ex.trap("f32 constant index out of range", ErrorReason::IndexRange);
        }
        ex.push(ex.file.pool.floats[ins.operand]);
        break;
    case Opcode::ConstColor:
        if (ins.operand >= ex.file.pool.colors.size()) {
            ex.trap("color constant index out of range", ErrorReason::IndexRange);
        }
        ex.push(ex.file.pool.colors[ins.operand]);
        break;

    case Opcode::LocalGet: {
        if (ins.operand >= frame.locals.size()) {
            ex.trap("local index out of range", ErrorReason::IndexRange);
        }
        const Value& local = frame.locals[ins.operand];
        // Plain scalars copy without visiting the variant.
        if (const auto* i = std::get_if<i32>(&local)) { ex.push(*i); break; }
        if (const auto* f = std::get_if<f32>(&local)) { ex.push(*f); break; }
        if (const auto* c = std::get_if<Color>(&local)) { ex.push(*c); break; }
        if (const auto* v = std::get_if<Vec2>(&local)) { ex.push(*v); break; }
        if (valueType(local).isGeometry()) {
            const bool assigned = std::visit([](const auto& value) {
                if constexpr (requires { value.data; }) return static_cast<bool>(value.data);
                return false;
            }, local);
            if (!assigned) ex.trap(std::string(valueTypeName(valueType(local))) +
                " is unassigned", ErrorReason::RuntimeViolation);
        }
        ex.push(local);
        break;
    }
    case Opcode::LocalSet: {
        if (ins.operand >= frame.locals.size()) {
            ex.trap("local index out of range", ErrorReason::IndexRange);
        }
        if (frame.stack.empty()) ex.stackUnderflow();
        moveValue(frame.locals[ins.operand], frame.stack.back());
        frame.stack.pop_back();
        break;
    }
    case Opcode::LocalTee: {
        if (ins.operand >= frame.locals.size()) {
            ex.trap("local index out of range", ErrorReason::IndexRange);
        }
        if (frame.stack.empty()) ex.stackUnderflow();
        copyValue(frame.locals[ins.operand], frame.stack.back());
        break;
    }
    case Opcode::Drop:
        if (frame.stack.empty()) ex.stackUnderflow();
        frame.stack.pop_back();
        break;
    case Opcode::Dup: {
        if (frame.stack.empty()) ex.stackUnderflow();
        // Copy first: the push may move the stack's storage.
        const Value& top = frame.stack.back();
        if (const auto* i = std::get_if<i32>(&top)) ex.push(i32{*i});
        else if (const auto* f = std::get_if<f32>(&top)) ex.push(f32{*f});
        else if (const auto* c = std::get_if<Color>(&top)) ex.push(Color{*c});
        else if (const auto* v = std::get_if<Vec2>(&top)) ex.push(Vec2{*v});
        else ex.push(ex.peek());
        break;
    }

    default:
        return false;
    }
    ++frame.ip;
    return true;
}


// Shared branch mechanics: the target label stays active (its `end` pops
// it); inner labels unwind and the stack restores the target's entry height.
IPROP_ALWAYS_INLINE void branch(Execution& ex, Frame& frame, u16 depth) {
    if (depth >= frame.labels.size()) {
        ex.trap("branch depth out of range", ErrorReason::InvalidControl);
    }
    const Label target = frame.labels[frame.labels.size() - 1 - depth];
    ex.closeLayers(frame.labels.size() - depth);
    frame.labels.resize(frame.labels.size() - depth);
    frame.stack.resize(target.stackHeight);
    frame.ip = target.kind == 1 ? target.cont : target.end;
}


// Structured control flow (spec §9.1), with WASM branch semantics.
IPROP_ALWAYS_INLINE bool stepControl(Execution& ex, Instruction ins) {
    Frame& frame = ex.frames.back();
    switch (ins.opcode) {
    case Opcode::Block:
    case Opcode::Loop:
    case Opcode::LayerBegin:
    case Opcode::ClipBegin: {
        ex.ensureControl(frame.functionIndex);
        const auto& info = ex.control[frame.functionIndex][frame.ip];
        Label label;
        if (ins.opcode == Opcode::LayerBegin) ex.beginLayer(ins.operand, ins.aux);
        if (ins.opcode == Opcode::ClipBegin) ex.beginClip();
        label.kind = ins.opcode == Opcode::Loop ? 1u : ins.opcode == Opcode::LayerBegin ? 3u :
            ins.opcode == Opcode::ClipBegin ? 4u : 0u;
        label.cont = ins.opcode == Opcode::Loop ? frame.ip + 1 : info.endIndex;
        label.end = info.endIndex;
        label.stackHeight = frame.stack.size();
        frame.labels.push_back(label);
        ++frame.ip;
        return true;
    }

    case Opcode::If: {
        ex.ensureControl(frame.functionIndex);
        const auto& info = ex.control[frame.functionIndex][frame.ip];
        const i32 condition = ex.popI32();
        Label label;
        label.kind = 2u;
        label.cont = info.endIndex;
        label.end = info.endIndex;
        label.stackHeight = frame.stack.size(); // after popping the condition
        frame.labels.push_back(label);
        if (condition != 0) {
            ++frame.ip;
        } else if (info.elseIndex != ControlInfo::kNone) {
            frame.ip = info.elseIndex + 1;
        } else {
            frame.ip = info.endIndex; // the matching `end` pops the label
        }
        return true;
    }

    case Opcode::Else: {
        if (frame.labels.empty()) {
            ex.trap("else without if", ErrorReason::InvalidControl);
        }
        // Reached by falling through the then-branch: restore the entry
        // height and skip the else body; the `end` pops the label.
        const Label label = frame.labels.back();
        frame.stack.resize(label.stackHeight);
        frame.ip = label.end;
        return true;
    }

    case Opcode::End: {
        if (frame.labels.empty()) {
            ex.trap("end without block", ErrorReason::InvalidControl);
        }
        const Label label = frame.labels.back();
        frame.labels.pop_back();
        ex.closeLayers(frame.labels.size());
        frame.stack.resize(label.stackHeight);
        ++frame.ip;
        return true;
    }

    case Opcode::Br: {
        branch(ex, frame, ins.operand);
        return true;
    }

    case Opcode::BrIf: {
        const i32 condition = ex.popI32();
        if (condition != 0) {
            branch(ex, frame, ins.operand);
        } else {
            ++frame.ip;
        }
        return true;
    }

    default:
        return false;
    }
}

// The operations that always succeed, from ScalarOps.hpp: pop, compute, push,
// advance. An operand of another type, division, conversion and the rest
// follow in stepArithmetic.
template<class Operand, class Operation> IPROP_ALWAYS_INLINE void unary(Execution& ex, Operation apply) {
    const Operand a = ex.popScalar<Operand>(operandMismatch<Operand>());
    ex.push(apply(a));
    ++ex.frame().ip;
}
template<class Operand, class Operation> IPROP_ALWAYS_INLINE void binary(Execution& ex, Operation apply) {
    const Operand b = ex.popScalar<Operand>(operandMismatch<Operand>());
    const Operand a = ex.popScalar<Operand>(operandMismatch<Operand>());
    ex.push(apply(a, b));
    ++ex.frame().ip;
}

IPROP_ALWAYS_INLINE bool stepArithmetic(Execution& ex, Instruction ins) {
    switch (ins.opcode) {
#define IPROP_UNARY(TYPE, NAME, RESULT) \
    case Opcode::NAME: unary<TYPE>(ex, [](TYPE a) -> TYPE { return RESULT; }); return true;
#define IPROP_BINARY(TYPE, NAME, RESULT) \
    case Opcode::NAME: binary<TYPE>(ex, [](TYPE a, TYPE b) -> TYPE { return RESULT; }); return true;
#define IPROP_COMPARE(TYPE, NAME, RESULT) \
    case Opcode::NAME: binary<TYPE>(ex, [](TYPE a, TYPE b) -> i32 { return RESULT ? 1 : 0; }); return true;
#define IPROP_I32(NAME, RESULT) IPROP_BINARY(i32, NAME, RESULT)
#define IPROP_F32(NAME, RESULT) IPROP_BINARY(f32, NAME, RESULT)
#define IPROP_I32_TEST(NAME, RESULT) IPROP_COMPARE(i32, NAME, (RESULT))
#define IPROP_F32_TEST(NAME, RESULT) IPROP_COMPARE(f32, NAME, (RESULT))
#define IPROP_I32_ONE(NAME, RESULT) IPROP_UNARY(i32, NAME, RESULT)
#define IPROP_F32_ONE(NAME, RESULT) IPROP_UNARY(f32, NAME, RESULT)
    IPROP_I32_BINARY(IPROP_I32)
    IPROP_I32_COMPARE(IPROP_I32_TEST)
    IPROP_I32_UNARY(IPROP_I32_ONE)
    IPROP_F32_BINARY(IPROP_F32)
    IPROP_F32_COMPARE(IPROP_F32_TEST)
    IPROP_F32_UNARY(IPROP_F32_ONE)
#undef IPROP_UNARY
#undef IPROP_BINARY
#undef IPROP_COMPARE
#undef IPROP_I32
#undef IPROP_F32
#undef IPROP_I32_TEST
#undef IPROP_F32_TEST
#undef IPROP_I32_ONE
#undef IPROP_F32_ONE

    case Opcode::I32Clamp: {
        const i32 b = ex.popI32();
        const i32 a = ex.popI32();
        const i32 x = ex.popI32();
        ex.push(std::clamp(x, std::min(a, b), std::max(a, b)));
        break;
    }
    case Opcode::I32DivS: {
        const i32 b = ex.popI32();
        const i32 a = ex.popI32();
        if (b == 0) ex.trap("divide by zero", ErrorReason::DivideByZero);
        if (a == std::numeric_limits<i32>::min() && b == -1) ex.trap("integer overflow", ErrorReason::IntegerOverflow);
        ex.push(a / b);
        break;
    }
    case Opcode::I32RemS: {
        const i32 b = ex.popI32();
        const i32 a = ex.popI32();
        if (b == 0) ex.trap("divide by zero", ErrorReason::DivideByZero);
        // The one quotient that overflows has remainder zero.
        ex.push(a == std::numeric_limits<i32>::min() && b == -1 ? i32{0} : a % b);
        break;
    }
    case Opcode::I32DivU:
    case Opcode::I32RemU: {
        const u32 b = bitsOf(ex.popI32());
        const u32 a = bitsOf(ex.popI32());
        if (b == 0) ex.trap("divide by zero", ErrorReason::DivideByZero);
        ex.push(wrapped(ins.opcode == Opcode::I32DivU ? a / b : a % b));
        break;
    }
    case Opcode::I32ToF32: ex.push(static_cast<f32>(ex.popI32())); break;
    case Opcode::F32ToI32: ex.push(math::f32ToI32(ex.popF32())); break;

    default: return false;
    }
    ++ex.frame().ip;
    return true;
}

} // namespace iprop::detail
