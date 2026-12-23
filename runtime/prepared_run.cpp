#include "iprop/Noise.hpp"
#include "iprop/Prepared.hpp"
#include "iprop/ScalarOps.hpp"
#include "iprop/VmInternals.hpp"
#include "iprop/math/Color.hpp"
#include "iprop/math/Curves.hpp"
#include "iprop/math/Sdf.hpp"
#include "iprop/math/Vector.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <stdexcept>
#include <utility>

// The interpreter of prepared functions (Prepared.hpp). An operation that
// fails is handed to its checked group with the same operands, so every error
// has one origin.

namespace iprop::detail {
namespace {

class PreparedRun {
public:
    explicit PreparedRun(Execution& ex) : ex_(ex), meter_(*ex.workMeter), program_(*ex.file.prepared) {}

    void run();

private:
    Execution& ex_;
    WorkMeter& meter_;
    PreparedProgram& program_;
    std::vector<PreparedCall> calls_; // the suspended callers, outermost first
    const PreparedFunction* function_ = nullptr;
    u32 base_ = 0; // the first slot of function_'s call

    // The instruction whose kernel counts steps, polls or fails from here on.
    void locate(const PreparedInstruction& in) const {
        const u32 pc = function_->pcs[static_cast<std::size_t>(&in - function_->code.data())];
        Frame& frame = ex_.frames.back();
        frame.functionIndex = static_cast<u16>(function_->index);
        frame.ip = pc;
        ex_.locate(ErrorLocation::instruction(function_->fileOffset + static_cast<std::size_t>(pc) * 4, function_->index, pc));
    }
    [[noreturn]] void refuse(const PreparedInstruction& in, std::initializer_list<Value> operands) const {
        locate(in);
        for (const Value& operand : operands) ex_.push(operand);
        const auto& source = ex_.file.code.functions[function_->index].code;
        dispatch(ex_, decodeInstruction(source.subspan(ex_.frames.back().ip * 4, 4)));
        throw std::logic_error("a refused operation succeeded");
    }

    // ---- calls --------------------------------------------------------------

    // The slots of a call to `callee` that starts at slot `base`, with its
    // locals at zero and its constants in place.
    Slot* enter(const PreparedFunction& callee, u32 base) {
        function_ = &callee;
        base_ = base;
        const std::size_t end = static_cast<std::size_t>(base) + callee.slots;
        if (end > ex_.slots.size()) [[unlikely]] ex_.slots.resize(std::max<std::size_t>({1024, end, ex_.slots.size() * 2}));
        Slot* const slots = ex_.slots.data() + base;
        std::copy(callee.initial.begin(), callee.initial.end(), slots + callee.parameters);
        return slots;
    }

    // Starts the function of the top frame, whose locals are all Values.
    Slot* enterFrame(u32 base) {
        Frame& frame = ex_.frames.back();
        const auto& callee = program_.function(ex_.file, frame.functionIndex);
        Slot* const slots = enter(callee, base);
        for (u32 p = 0; p < callee.parameters; ++p) store(slots[p], frame.locals[p]);
        frame.locals.resize(callee.values);
        return slots;
    }

    // A Frame for a helper that needs its own: it shares the caller's stream
    // and takes the handles among its arguments.
    void pushFrame(const PreparedFunction& callee) {
        const auto& source = ex_.file.code.functions[callee.index];
        Frame frame = ex_.spareFrame();
        for (u32 i = 0; i < callee.values; ++i)
            frame.locals.push_back(i < callee.parameters ? Value(i32{0}) : zeroValue(source.locals[i - callee.parameters]));
        Frame& caller = ex_.frames.back();
        for (auto p = callee.handleParameters.rbegin(); p != callee.handleParameters.rend(); ++p) {
            frame.locals[*p] = std::move(caller.stack.back());
            caller.stack.pop_back();
        }
        frame.functionIndex = static_cast<u16>(callee.index);
        frame.stream = caller.stream;
        frame.initialSeed = caller.initialSeed;
        frame.shareStream = true;
        ex_.frames.push_back(std::move(frame));
    }
    void popFrame() {
        ex_.closeLayers(0);
        Frame finished = std::move(ex_.frames.back());
        ex_.frames.pop_back();
        Frame& caller = ex_.frames.back();
        caller.stream = finished.stream; // reference semantics (spec §8.2)
        for (Value& handle : finished.stack) caller.stack.push_back(std::move(handle));
        ex_.recycleFrame(std::move(finished));
    }

    // ---- Values -------------------------------------------------------------

    static void store(Slot& slot, const Value& value) {
        if (const auto* i = std::get_if<i32>(&value)) slot.set(*i);
        else if (const auto* f = std::get_if<f32>(&value)) slot.set(*f);
        else if (const auto* c = std::get_if<Color>(&value)) slot.set(*c);
        else if (const auto* v = std::get_if<Vec2>(&value)) slot.set(*v);
    }
    void push(const Slot& slot, ValueType::Kind type) const {
        switch (type) {
        case ValueType::Kind::I32: ex_.push(slot.as<i32>()); break;
        case ValueType::Kind::F32: ex_.push(slot.as<f32>()); break;
        case ValueType::Kind::Color: ex_.push(slot.as<Color>()); break;
        default: ex_.push(slot.as<Vec2>()); break;
        }
    }

    void pushOperands(const CheckedInstruction& call, const Slot* slots) const {
        const PreparedOperand* const operands = function_->operands.data() + call.operands;
        auto& stack = ex_.frames.back().stack;
        std::vector<Value> handles;
        if (!call.handlesFirst) {
            // Take the handles off to put every operand in its order.
            for (u32 i = call.inputs; i-- > 0;) {
                if (fitsSlot(operands[i].type)) continue;
                handles.push_back(std::move(stack.back()));
                stack.pop_back();
            }
        }
        for (u32 i = 0; i < call.inputs; ++i) {
            if (fitsSlot(operands[i].type)) push(slots[operands[i].slot], operands[i].type);
            else if (!call.handlesFirst) {
                stack.push_back(std::move(handles.back()));
                handles.pop_back();
            }
        }
    }
    void runChecked(const CheckedInstruction& call, Slot* slots) const {
        pushOperands(call, slots);
        if (!dispatch(ex_, call.instruction)) ex_.trap("reserved opcode", ErrorReason::RuntimeViolation);
        const PreparedOperand* const results = function_->operands.data() + call.operands + call.inputs;
        auto& stack = ex_.frames.back().stack;
        for (u32 i = call.results; i-- > 0;) {
            if (!fitsSlot(results[i].type)) continue;
            store(slots[results[i].slot], stack.back());
            stack.pop_back();
        }
    }
};

void PreparedRun::run() {
    Slot* s = enterFrame(0);
    const PreparedInstruction* next = function_->code.data();
    u64 left = meter_.untilPoll();

    for (;;) {
        const PreparedInstruction& in = *next++;
        if (in.steps >= left) [[unlikely]] {
            locate(in);
            meter_.untilPoll(left);
            meter_.add(in.steps);
            left = meter_.untilPoll();
        } else {
            left -= in.steps;
        }
        const auto jump = [&] { next += static_cast<std::int32_t>(in.word); };
        const auto i = [&](u16 slot) { return s[slot].as<i32>(); };
        const auto f = [&](u16 slot) { return s[slot].as<f32>(); };
        const auto colour = [&](u16 slot) { return s[slot].as<Color>(); };
        const auto point = [&](u16 slot) { return s[slot].as<Vec2>(); };
        // Operands beyond the third are listed with the function.
        const auto listed = [&](u32 operand) { return function_->operands[in.word + operand].slot; };
        // A kernel that counts steps, polls or fails by itself.
        const auto kernel = [&](auto&& body) {
            locate(in);
            meter_.untilPoll(left);
            body();
            left = meter_.untilPoll();
        };

        switch (in.op) {
#define IPROP_RUN(TYPE, READ, NAME, RESULT) \
        case code(Opcode::NAME): { \
            const TYPE a = READ(in.a), b = READ(in.b); \
            s[in.to].set<TYPE>(RESULT); \
            break; \
        }
#define IPROP_RUN_ONE(TYPE, READ, NAME, RESULT) \
        case code(Opcode::NAME): { \
            const TYPE a = READ(in.a); \
            s[in.to].set<TYPE>(RESULT); \
            break; \
        }
#define IPROP_RUN_TEST(TYPE, READ, NAME, RESULT) \
        case code(Opcode::NAME): { \
            const TYPE a = READ(in.a), b = READ(in.b); \
            s[in.to].set<i32>((RESULT) ? 1 : 0); \
            break; \
        } \
        case kWhen + code(Opcode::NAME): { \
            const TYPE a = READ(in.a), b = READ(in.b); \
            if (RESULT) jump(); \
            break; \
        } \
        case kUnless + code(Opcode::NAME): { \
            const TYPE a = READ(in.a), b = READ(in.b); \
            if (!(RESULT)) jump(); \
            break; \
        }
#define IPROP_RUN_I32(NAME, RESULT) IPROP_RUN(i32, i, NAME, RESULT)
#define IPROP_RUN_F32(NAME, RESULT) IPROP_RUN(f32, f, NAME, RESULT)
#define IPROP_RUN_I32_ONE(NAME, RESULT) IPROP_RUN_ONE(i32, i, NAME, RESULT)
#define IPROP_RUN_F32_ONE(NAME, RESULT) IPROP_RUN_ONE(f32, f, NAME, RESULT)
#define IPROP_RUN_I32_TEST(NAME, RESULT) IPROP_RUN_TEST(i32, i, NAME, RESULT)
#define IPROP_RUN_F32_TEST(NAME, RESULT) IPROP_RUN_TEST(f32, f, NAME, RESULT)
        IPROP_I32_BINARY(IPROP_RUN_I32)
        IPROP_I32_UNARY(IPROP_RUN_I32_ONE)
        IPROP_I32_COMPARE(IPROP_RUN_I32_TEST)
        IPROP_F32_BINARY(IPROP_RUN_F32)
        IPROP_F32_UNARY(IPROP_RUN_F32_ONE)
        IPROP_F32_COMPARE(IPROP_RUN_F32_TEST)
#undef IPROP_RUN
#undef IPROP_RUN_ONE
#undef IPROP_RUN_TEST
#undef IPROP_RUN_I32
#undef IPROP_RUN_F32
#undef IPROP_RUN_I32_ONE
#undef IPROP_RUN_F32_ONE
#undef IPROP_RUN_I32_TEST
#undef IPROP_RUN_F32_TEST

        case code(Opcode::I32Clamp): {
            const i32 a = i(in.b), b = i(in.c);
            s[in.to].set(std::clamp(i(in.a), std::min(a, b), std::max(a, b)));
            break;
        }
        case code(Opcode::I32DivS): {
            const i32 a = i(in.a), b = i(in.b);
            if (b == 0 || (b == -1 && a == std::numeric_limits<i32>::min())) [[unlikely]] refuse(in, {a, b});
            s[in.to].set(a / b);
            break;
        }
        case code(Opcode::I32RemS): {
            const i32 a = i(in.a), b = i(in.b);
            if (b == 0) [[unlikely]] refuse(in, {a, b});
            s[in.to].set(b == -1 ? i32{0} : a % b);
            break;
        }
        case code(Opcode::I32DivU):
        case code(Opcode::I32RemU): {
            const u32 a = bitsOf(i(in.a)), b = bitsOf(i(in.b));
            if (b == 0) [[unlikely]] refuse(in, {wrapped(a), wrapped(b)});
            s[in.to].set(wrapped(in.op == code(Opcode::I32DivU) ? a / b : a % b));
            break;
        }
        case code(Opcode::I32ToF32): s[in.to].set(static_cast<f32>(i(in.a))); break;
        case code(Opcode::F32ToI32): s[in.to].set(math::f32ToI32(f(in.a))); break;

        case code(Opcode::Vec2Make): s[in.to].set(Vec2{f(in.a), f(in.b)}); break;
        case code(Opcode::Vec2X): s[in.to].set(point(in.a).x); break;
        case code(Opcode::Vec2Y): s[in.to].set(point(in.a).y); break;
        case code(Opcode::Vec2Add): s[in.to].set(math::vec2Add(point(in.a), point(in.b))); break;
        case code(Opcode::Vec2Sub): s[in.to].set(math::vec2Sub(point(in.a), point(in.b))); break;
        // Operand c tells a number from a point on the right.
        case code(Opcode::Vec2Mul):
            s[in.to].set(in.c ? math::vec2Mul(point(in.a), f(in.b)) : math::vec2Mul(point(in.a), point(in.b)));
            break;
        case code(Opcode::Vec2Div):
            s[in.to].set(in.c ? math::vec2Div(point(in.a), f(in.b)) : math::vec2Div(point(in.a), point(in.b)));
            break;
        case code(Opcode::Vec2Neg): s[in.to].set(math::vec2Neg(point(in.a))); break;
        case code(Opcode::Vec2Len): s[in.to].set(math::vec2Len(point(in.a))); break;
        case code(Opcode::Vec2Dot): s[in.to].set(math::vec2Dot(point(in.a), point(in.b))); break;
        case code(Opcode::Vec2Rot): s[in.to].set(math::vec2Rot(point(in.a), f(in.b))); break;
        case code(Opcode::Vec2Fold): s[in.to].set(math::vec2Fold(point(in.a), i(in.b))); break;
        case code(Opcode::Vec2Polar): s[in.to].set(math::vec2Polar(point(in.a))); break;

        case code(Opcode::ColorMix): s[in.to].set(math::colorMix(colour(in.a), colour(in.b), f(in.c))); break;
        case code(Opcode::ColorMixRgba): s[in.to].set(math::colorMixRgba(colour(in.a), colour(in.b), f(in.c))); break;
        case code(Opcode::ColorShade): s[in.to].set(math::colorShade(colour(in.a), i(in.b))); break;
        case code(Opcode::ColorSetA): s[in.to].set(math::colorSetA(colour(in.a), i(in.b))); break;
        case code(Opcode::ColorMul): s[in.to].set(math::colorMul(colour(in.a), colour(in.b))); break;
        case code(Opcode::ColorScale): s[in.to].set(math::colorScale(colour(in.a), f(in.b))); break;
        case code(Opcode::ColorR): s[in.to].set(i32{colour(in.a).r}); break;
        case code(Opcode::ColorG): s[in.to].set(i32{colour(in.a).g}); break;
        case code(Opcode::ColorB): s[in.to].set(i32{colour(in.a).b}); break;
        case code(Opcode::ColorA): s[in.to].set(i32{colour(in.a).a}); break;
        case code(Opcode::Dither): s[in.to].set(math::ditherThreshold(f(in.a), i(in.b), i(in.c))); break;

        case code(Opcode::Gain): s[in.to].set(math::gainCurve(f(in.a), f(in.b))); break;
        case code(Opcode::Quintic): s[in.to].set(math::quinticCurve(f(in.a))); break;
        case code(Opcode::Smooth): s[in.to].set(smoothStep(f(in.a))); break;
        case code(Opcode::Smoothstep): s[in.to].set(math::smoothstepEdge(f(in.a), f(in.b), f(in.c))); break;
        case code(Opcode::Clamp): s[in.to].set(math::clampValue(f(in.a), f(in.b), f(in.c))); break;
        case code(Opcode::Lerp): s[in.to].set(math::lerp(f(in.a), f(in.b), f(in.c))); break;
        case code(Opcode::Remap):
            s[in.to].set(math::remapValue(f(listed(0)), f(listed(1)), f(listed(2)), f(listed(3)), f(listed(4))));
            break;
        case code(Opcode::DistCircle): s[in.to].set(math::distCircle(point(in.a), point(in.b), f(in.c))); break;
        case code(Opcode::DistRect): s[in.to].set(math::distRect(point(in.a), point(in.b), point(in.c))); break;
        case code(Opcode::DistRoundRect):
            s[in.to].set(math::distRoundRect(point(listed(0)), point(listed(1)), point(listed(2)), f(listed(3))));
            break;
        case code(Opcode::DistLine): s[in.to].set(math::distLine(point(in.a), point(in.b), point(in.c))); break;
        case code(Opcode::Fill): s[in.to].set(math::sdfFill(f(in.a), f(in.b))); break;

        case code(Opcode::Hash): s[in.to].set(wrapped(hash32(bitsOf(i(in.a))))); break;
        case code(Opcode::StreamState): s[in.to].set(wrapped(ex_.frames.back().stream)); break;
        case code(Opcode::SeedInitial): s[in.to].set(wrapped(ex_.frames.back().initialSeed)); break;
        case code(Opcode::RngUnit): s[in.to].set(drawUnit(ex_)); break;
        case code(Opcode::RngRange): {
            const f32 a = f(in.a), b = f(in.b);
            s[in.to].set(a + (b - a) * drawUnit(ex_));
            break;
        }
        case code(Opcode::RngIndex): s[in.to].set(drawIndex(ex_, bitsOf(i(in.a)))); break;
        case code(Opcode::RngInt): {
            const i32 lo = i(in.a), hi = i(in.b);
            if (lo > hi) [[unlikely]] refuse(in, {lo, hi});
            kernel([&] { s[in.to].set(uniformInt(ex_, lo, hi)); });
            break;
        }
        case code(Opcode::RngFloat): {
            const f32 lo = f(in.a), hi = f(in.b);
            if (!std::isfinite(lo) || !std::isfinite(hi) || lo > hi) [[unlikely]] refuse(in, {lo, hi});
            s[in.to].set(uniformFloat(ex_, lo, hi));
            break;
        }
        case code(Opcode::Noise):
            kernel([&] { s[in.to].set(valueNoise(ex_, f(in.a), f(in.b), bitsOf(i(in.c)))); });
            break;
        case code(Opcode::Fault):
            kernel([&] { s[in.to].set(faultNoise(ex_, f(in.a), f(in.b), bitsOf(i(in.c)))); });
            break;
        case code(Opcode::NoiseGrad):
            kernel([&] { s[in.to].set(gradNoise(ex_, f(in.a), f(in.b), bitsOf(i(in.c)))); });
            break;
        case code(Opcode::NoiseFbm):
            kernel([&] { s[in.to].set(fbmNoise(ex_, f(listed(0)), f(listed(1)), i(listed(2)), bitsOf(i(listed(3))))); });
            break;
        case code(Opcode::NoiseRidge):
            kernel([&] { s[in.to].set(ridgeNoise(ex_, f(listed(0)), f(listed(1)), i(listed(2)), bitsOf(i(listed(3))))); });
            break;
        case code(Opcode::NoiseCell):
            kernel([&] { s[in.to].set(cellNoise(ex_, f(in.a), f(in.b), bitsOf(i(in.c))).first); });
            break;
        case code(Opcode::NoiseCell2):
            kernel([&] { s[in.to].set(cellNoise(ex_, f(in.a), f(in.b), bitsOf(i(in.c))).second); });
            break;
        case code(Opcode::NoiseCellId):
            kernel([&] { s[in.to].set(wrapped(cellNoise(ex_, f(in.a), f(in.b), bitsOf(i(in.c))).winner)); });
            break;
        case code(Opcode::CellJitter):
            kernel([&] { s[in.to].set(cellJitter(ex_, i(in.a), i(in.b), bitsOf(i(in.c)))); });
            break;
        case code(Opcode::Pixel):
            kernel([&] { drawPixel(ex_, i(in.a), i(in.b), colour(in.c)); });
            break;

        case kNop: break;
        case kMove: s[in.to] = s[in.a]; break;
        case kConstant: s[in.to].set(in.word); break;
        case kJump: jump(); break;
        case kJumpIf: if (i(in.a) != 0) jump(); break;
        case kJumpUnless: if (i(in.a) == 0) jump(); break;
        case kListItem: {
            const auto& list = *std::get_if<ListValue>(&ex_.frames.back().locals[in.b]);
            const i32 index = i(in.a);
            if (!list.data || index < 0 || static_cast<std::size_t>(index) >= list.data->elements.size()) [[unlikely]]
                refuse(in, {list, index});
            store(s[in.to], list.data->elements[static_cast<std::size_t>(index)]);
            break;
        }
        case kChecked: kernel([&] { runChecked(function_->checked[in.word], s); }); break;
        case kOpenLayer: kernel([&] { ex_.beginLayer(in.a, static_cast<u8>(in.b), in.word); }); break;
        case kOpenClip: kernel([&] { ex_.beginClip(in.word); }); break;
        case kCloseScopes: ex_.closeLayers(in.word); break;
        case kDropHandles: {
            auto& stack = ex_.frames.back().stack;
            stack.resize(stack.size() - in.word);
            break;
        }

        case kCall: {
            const PreparedFunction& callee = program_.function(ex_.file, in.c);
            // The entry function is a call too, but no caller waits for it.
            if (calls_.size() + 1 >= kMaxCallDepth) [[unlikely]] {
                locate(in);
                ++ex_.frames.back().ip; // the caller would resume after the call
                ex_.callDepthLimit();
            }
            const PreparedOperand* const operands = function_->operands.data() + in.word;
            for (u32 p = 0; p < callee.parameters; ++p) s[in.to + p] = s[operands[p].slot];
            calls_.push_back({function_, next, base_, callee.framed ? PreparedCall::Leaves::Frame : PreparedCall::Leaves::Slots});
            if (callee.framed) pushFrame(callee);
            s = enter(callee, base_ + in.to);
            next = callee.code.data();
            break;
        }
        case kDrawPart: {
            kernel([&] {
                pushOperands(function_->checked[in.word], s);
                ex_.sharedCalls = calls_.size() + 1 - ex_.frames.size();
                ex_.callPart(in.b, static_cast<u8>(in.c));
            });
            calls_.push_back({function_, next, base_, PreparedCall::Leaves::Part});
            s = enterFrame(base_ + function_->slots);
            next = function_->code.data();
            break;
        }
        case kReturn: {
            for (u32 r = 0; r < in.word; ++r) s[r] = s[in.a + r];
            if (calls_.empty()) {
                locate(in);
                meter_.untilPoll(left);
                ex_.leaveFrame();
                return;
            }
            const PreparedCall caller = calls_.back();
            calls_.pop_back();
            if (caller.leaves != PreparedCall::Leaves::Slots) {
                kernel([&] {
                    if (caller.leaves == PreparedCall::Leaves::Part) ex_.leaveFrame();
                    else popFrame();
                });
            }
            function_ = caller.function;
            base_ = caller.base;
            s = ex_.slots.data() + base_;
            next = caller.next;
            break;
        }
        default: throw std::logic_error("unknown prepared operation");
        }
    }
}

} // namespace

void runPrepared(Execution& ex) { PreparedRun(ex).run(); }

} // namespace iprop::detail
