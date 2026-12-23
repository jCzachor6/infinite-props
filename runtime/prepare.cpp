#include "iprop/Prepared.hpp"
#include "iprop/ScalarOps.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <utility>

// The translation of one function (Prepared.hpp). It follows the typed stack
// that validation reports and remembers where each operand lies.
// An operand read from a local or a constant stays there until an instruction
// takes it, the local is written or control flow joins; only then does it move
// to the slot of its stack position.

namespace iprop::detail {
namespace {

// More distinct constants than this are loaded where they are used: a call
// copies its constants into its slots.
constexpr std::size_t kMaxConstantSlots = 1024;
constexpr u16 kNoSlot = 0xffff;
constexpr u32 kMaxSteps = 1023; // below the interval between two polls

enum class Place : u8 {
    Stack,    // in the slot of its stack position
    Local,    // in a local that has not been written since
    Constant, // in a constant's slot
    Handle,   // a Value on the frame's stack
    List,     // a list that still lies in its local
};
struct Entry {
    Place place = Place::Stack;
    u16 index = 0; // the slot of a local or constant
    ValueType type;
};

struct Block {
    Opcode kind = Opcode::Block;
    bool reachable = false;
    std::vector<Entry> stack;              // at entry, every operand in place
    u32 start = 0;                         // where a loop repeats
    std::vector<std::size_t> exits;        // the jumps to its end
    std::optional<std::size_t> otherwise;  // an if's jump past its first branch
    bool scope() const { return kind == Opcode::LayerBegin || kind == Opcode::ClipBegin; }
};

// A condition: a comparison that jumps by itself, or a value tested for zero.
struct Test {
    u16 op = 0;
    u16 a = 0;
    u16 b = 0;
};

constexpr bool isComparison(u16 op) {
    return (op >= code(Opcode::I32Eq) && op <= code(Opcode::I32GeU)) ||
        (op >= code(Opcode::F32Eq) && op <= code(Opcode::F32Ge));
}

// Operations prepared_run.cpp executes on slots. Any other one runs in its
// checked group.
constexpr bool runsOnSlots(Opcode op) {
    switch (op) {
#define IPROP_LISTED(NAME, RESULT) case Opcode::NAME:
    IPROP_I32_BINARY(IPROP_LISTED)
    IPROP_I32_COMPARE(IPROP_LISTED)
    IPROP_I32_UNARY(IPROP_LISTED)
    IPROP_F32_BINARY(IPROP_LISTED)
    IPROP_F32_COMPARE(IPROP_LISTED)
    IPROP_F32_UNARY(IPROP_LISTED)
#undef IPROP_LISTED
    case Opcode::I32Clamp: case Opcode::I32DivS: case Opcode::I32DivU: case Opcode::I32RemS: case Opcode::I32RemU:
    case Opcode::I32ToF32: case Opcode::F32ToI32:
    case Opcode::Vec2Make: case Opcode::Vec2X: case Opcode::Vec2Y: case Opcode::Vec2Add: case Opcode::Vec2Sub:
    case Opcode::Vec2Mul: case Opcode::Vec2Div: case Opcode::Vec2Neg: case Opcode::Vec2Len: case Opcode::Vec2Dot:
    case Opcode::Vec2Rot: case Opcode::Vec2Fold: case Opcode::Vec2Polar:
    case Opcode::ColorMix: case Opcode::ColorMixRgba: case Opcode::ColorShade: case Opcode::ColorSetA:
    case Opcode::ColorMul: case Opcode::ColorScale: case Opcode::ColorR: case Opcode::ColorG: case Opcode::ColorB:
    case Opcode::ColorA: case Opcode::Dither:
    case Opcode::Gain: case Opcode::Quintic: case Opcode::Smooth: case Opcode::Smoothstep: case Opcode::Clamp:
    case Opcode::Lerp: case Opcode::Remap:
    case Opcode::DistCircle: case Opcode::DistRect: case Opcode::DistRoundRect: case Opcode::DistLine: case Opcode::Fill:
    case Opcode::Hash: case Opcode::RngUnit: case Opcode::RngRange: case Opcode::RngIndex: case Opcode::RngInt:
    case Opcode::RngFloat: case Opcode::StreamState: case Opcode::SeedInitial:
    case Opcode::Noise: case Opcode::Fault: case Opcode::NoiseGrad: case Opcode::NoiseFbm: case Opcode::NoiseRidge:
    case Opcode::NoiseCell: case Opcode::NoiseCell2: case Opcode::NoiseCellId: case Opcode::CellJitter:
    case Opcode::Pixel:
        return true;
    default: return false;
    }
}

// The Frame holds saved streams and the part whose outputs may be read, so a
// function that uses either has a Frame of its own.
constexpr bool usesFrame(Opcode op) {
    return op == Opcode::StreamPush || op == Opcode::StreamPop || op == Opcode::PartDraw ||
        op == Opcode::PartGetPoint || op == Opcode::PartGetRect || op == Opcode::PartGetCircle ||
        op == Opcode::PartGetMask || op == Opcode::PartGetLayer;
}

class Translator {
public:
    Translator(const LoadedFile& file, u32 index) : file_(file), source_(file.code.functions[index]) {
        out_.index = index;
        out_.fileOffset = source_.fileOffset;
        const auto locals = source_.params.size() + source_.locals.size();
        for (std::size_t i = 0; i < locals; ++i) {
            if (fitsSlot(localType(i))) continue;
            out_.framed = true;
            out_.values = static_cast<u32>(i + 1);
            if (i < source_.params.size()) out_.handleParameters.push_back(static_cast<u16>(i));
        }
        for (const auto type : source_.results) out_.framed = out_.framed || !fitsSlot(type);
        out_.parameters = static_cast<u32>(source_.params.size());
        out_.initial.resize(source_.locals.size());
        out_.code.reserve(source_.code.size() / 4);
        out_.pcs.reserve(source_.code.size() / 4);
        collectConstants();
        stackBase_ = locals + constantCount_;
        pending_ = static_cast<u32>(locals); // a call counts the locals it sets
    }

    PreparedFunction translate(const std::function<void(const InstructionVisitor&)>& walk) {
        bool reachable = true;
        walk([&](const InstructionEffect& effect) {
            visit(effect);
            reachable = effect.reachableAfter;
        });
        if (reachable) {
            pc_ = static_cast<u32>(source_.code.size() / 4);
            ++pending_;
            leaveFunction();
        }
        out_.slots = static_cast<u32>(stackBase_ + deepest_);
        // A copy has no spare capacity, and a program keeps it for good.
        return out_;
    }

private:
    const LoadedFile& file_;
    const Function& source_;
    PreparedFunction out_;
    std::vector<Entry> stack_;
    std::vector<Block> blocks_;
    std::vector<u16> constants_; // the slot of each constant of the pools, if it has one
    std::size_t constantCount_ = 0;
    std::size_t stackBase_ = 0;
    std::size_t deepest_ = 0;
    u32 pc_ = 0;
    u32 pending_ = 0;        // source instructions no emitted one counts yet
    std::size_t sealed_ = 0; // code before this may be reached by a jump past it

    ValueType localType(std::size_t i) const {
        return i < source_.params.size() ? source_.params[i] : source_.locals[i - source_.params.size()];
    }

    // Where a constant stands in constants_: the pools of numbers and colours,
    // one after the other. Constants are collected before the walk refuses one
    // that does not exist.
    std::optional<std::size_t> constantIndex(Instruction ins) const {
        const auto& [ints, floats, colors] = std::tie(file_.pool.ints, file_.pool.floats, file_.pool.colors);
        const std::size_t at = ins.operand;
        if (ins.opcode == Opcode::ConstI32 && at < ints.size()) return at;
        if (ins.opcode == Opcode::ConstF32 && at < floats.size()) return ints.size() + at;
        if (ins.opcode == Opcode::ConstColor && at < colors.size()) return ints.size() + floats.size() + at;
        return std::nullopt;
    }
    Slot constantValue(Instruction ins) const {
        Slot slot;
        if (ins.opcode == Opcode::ConstI32) slot.set(file_.pool.ints[ins.operand]);
        else if (ins.opcode == Opcode::ConstF32) slot.set(file_.pool.floats[ins.operand]);
        else slot.set(file_.pool.colors[ins.operand]);
        return slot;
    }

    void collectConstants() {
        constants_.assign(file_.pool.ints.size() + file_.pool.floats.size() + file_.pool.colors.size(), kNoSlot);
        for (std::size_t i = 0; i < source_.code.size() / 4 && constantCount_ < kMaxConstantSlots; ++i) {
            const auto ins = decodeInstruction(source_.code.subspan(i * 4, 4));
            const auto index = constantIndex(ins);
            if (!index || constants_[*index] != kNoSlot) continue;
            constants_[*index] = static_cast<u16>(source_.params.size() + out_.initial.size());
            out_.initial.push_back(constantValue(ins));
            ++constantCount_;
        }
    }

    // ---- the typed stack ----------------------------------------------------

    u16 stackSlot(std::size_t position) const { return static_cast<u16>(stackBase_ + position); }
    u16 slotAt(std::size_t position) const {
        const Entry& entry = stack_[position];
        return entry.place == Place::Stack ? stackSlot(position) : entry.index;
    }
    void push(Entry entry) {
        stack_.push_back(entry);
        deepest_ = std::max(deepest_, stack_.size());
    }
    // A result where its instruction leaves it.
    void pushResult(ValueType type) { push({fitsSlot(type) ? Place::Stack : Place::Handle, 0, type}); }

    // ---- emission -----------------------------------------------------------

    std::size_t emit(PreparedInstruction ins) {
        for (; pending_ > kMaxSteps; pending_ -= kMaxSteps) append({kNop, static_cast<u16>(kMaxSteps)});
        ins.steps = static_cast<u16>(std::exchange(pending_, 0u));
        return append(ins);
    }
    std::size_t append(PreparedInstruction ins) {
        out_.code.push_back(ins);
        out_.pcs.push_back(pc_);
        return out_.code.size() - 1;
    }
    std::size_t emit(u16 op, u16 to = 0, u16 a = 0, u16 b = 0, u16 c = 0, u32 word = 0) {
        return emit(PreparedInstruction{op, 0, to, a, b, c, word});
    }

    // Whether the last instruction computed the value of the stack position
    // that was just popped, on every way to this point.
    bool lastComputed(const Entry& popped) const {
        if (popped.place != Place::Stack || out_.code.size() <= sealed_) return false;
        const auto& last = out_.code.back();
        const bool result = last.op < kWhen || last.op == kMove || last.op == kConstant || last.op == kListItem;
        return result && last.op != code(Opcode::Pixel) && last.to == stackSlot(stack_.size());
    }

    // The next instruction can be reached by a jump. Steps still pending are
    // those of the way that falls into it; every way counts them, so polls come
    // a little early rather than late.
    u32 label() {
        sealed_ = out_.code.size();
        return static_cast<u32>(sealed_);
    }
    // Jumps are relative to the instruction after them.
    void patch(std::size_t jump, u32 target) { out_.code[jump].word = target - static_cast<u32>(jump + 1); }

    // Puts one operand into its place on the stack.
    void settle(std::size_t position) {
        Entry& entry = stack_[position];
        if (entry.place == Place::Local || entry.place == Place::Constant) {
            emit(kMove, stackSlot(position), entry.index);
        } else if (entry.place == Place::List) {
            // Handles lie on the frame's stack in order, and nothing puts one
            // there before the lists below it are in place.
            readHandle(entry.index, entry.type);
            entry.place = Place::Handle;
            return;
        } else return;
        entry.place = Place::Stack;
    }
    void settle() { for (std::size_t i = 0; i < stack_.size(); ++i) settle(i); }
    void settleLists() {
        for (std::size_t i = 0; i < stack_.size(); ++i) if (stack_[i].place == Place::List) settle(i);
    }

    void readHandle(u16 local, ValueType type) {
        const auto operands = static_cast<u32>(out_.operands.size());
        out_.operands.push_back({0, type.kind});
        emitChecked({{Opcode::LocalGet, 0, local}, operands, 0, 1, true});
    }
    void emitChecked(CheckedInstruction checked, u16 op = kChecked, u16 b = 0, u16 c = 0) {
        out_.checked.push_back(checked);
        emit(op, 0, 0, b, c, static_cast<u32>(out_.checked.size() - 1));
    }

    // ---- instructions -------------------------------------------------------

    void visit(const InstructionEffect& effect) {
        pc_ = effect.pc;
        const Instruction ins = effect.instruction;
        switch (ins.opcode) {
        case Opcode::Block: case Opcode::Loop: case Opcode::If: case Opcode::LayerBegin: case Opcode::ClipBegin:
            return open(effect);
        case Opcode::Else: return otherwise(effect);
        case Opcode::End: return close(effect);
        default: break;
        }
        if (!effect.reachable) return;
        ++pending_;
        if (usesFrame(ins.opcode)) out_.framed = true;
        switch (ins.opcode) {
        case Opcode::Nop: return;
        case Opcode::ConstI32: case Opcode::ConstF32: case Opcode::ConstColor: return constant(effect);
        case Opcode::LocalGet:
            if (const auto type = localType(ins.operand); fitsSlot(type)) return push({Place::Local, ins.operand, type});
            else if (type.isList()) return push({Place::List, ins.operand, type});
            return checked(effect);
        case Opcode::LocalSet: case Opcode::LocalTee:
            if (fitsSlot(localType(ins.operand))) return store(ins.operand, ins.opcode == Opcode::LocalTee);
            return checked(effect);
        case Opcode::Drop:
            if (!fitsSlot(stack_.back().type)) return checked(effect);
            stack_.pop_back();
            return;
        case Opcode::Dup: return duplicate(effect);
        case Opcode::ListGet: return listItem(effect);
        case Opcode::Br: settle(); leave(ins.operand); jump(ins.operand); return;
        case Opcode::BrIf: return branch(ins.operand);
        case Opcode::Call: return call(ins.operand);
        case Opcode::Return: return leaveFunction();
        case Opcode::PartDraw: return drawPart(effect);
        default:
            return runsOnSlots(ins.opcode) ? onSlots(effect) : checked(effect);
        }
    }

    void constant(const InstructionEffect& effect) {
        const auto type = effect.results[0];
        const u16 slot = constants_[*constantIndex(effect.instruction)];
        if (slot != kNoSlot) return push({Place::Constant, slot, type});
        emit(kConstant, stackSlot(stack_.size()), 0, 0, 0, constantValue(effect.instruction).as<u32>());
        push({Place::Stack, 0, type});
    }

    void store(u16 local, bool keep) {
        const Entry value = stack_.back();
        stack_.pop_back();
        const std::size_t position = stack_.size();
        if (value.place != Place::Local || value.index != local) {
            // Operands that still read the local keep its present value.
            bool read = false;
            for (std::size_t i = 0; i < position; ++i) {
                if (stack_[i].place != Place::Local || stack_[i].index != local) continue;
                settle(i);
                read = true;
            }
            if (!read && lastComputed(value) && out_.code.back().steps + pending_ <= kMaxSteps) {
                out_.code.back().to = local;
                out_.code.back().steps = static_cast<u16>(out_.code.back().steps + std::exchange(pending_, 0u));
            } else {
                emit(kMove, local, value.place == Place::Stack ? stackSlot(position) : value.index);
            }
        }
        if (keep) push({Place::Local, local, value.type});
    }

    void duplicate(const InstructionEffect& effect) {
        const Entry top = stack_.back();
        if (top.place == Place::Handle) return checked(effect);
        if (top.place == Place::Stack) emit(kMove, stackSlot(stack_.size()), stackSlot(stack_.size() - 1));
        push(top);
    }

    void onSlots(const InstructionEffect& effect) {
        const std::size_t count = effect.inputs.size(), first = stack_.size() - count;
        std::array<u16, 3> direct{};
        const auto operands = static_cast<u32>(out_.operands.size());
        for (std::size_t i = 0; i < count; ++i) {
            if (count <= direct.size()) direct[i] = slotAt(first + i);
            else out_.operands.push_back({slotAt(first + i), effect.inputs[i].kind});
        }
        const Opcode op = effect.instruction.opcode;
        // The right operand of these is a point or a number.
        if ((op == Opcode::Vec2Mul || op == Opcode::Vec2Div) && effect.inputs[1] == ValueType::F32) direct[2] = 1;
        stack_.resize(first);
        emit(code(op), stackSlot(first), direct[0], direct[1], direct[2], operands);
        for (const auto type : effect.results) pushResult(type);
    }

    void listItem(const InstructionEffect& effect) {
        const Entry list = stack_[stack_.size() - 2];
        const auto type = effect.results[0];
        if (list.place != Place::List || !fitsSlot(type)) return checked(effect);
        const u16 index = slotAt(stack_.size() - 1);
        stack_.resize(stack_.size() - 2);
        emit(kListItem, stackSlot(stack_.size()), index, list.index, static_cast<u16>(type.kind));
        pushResult(type);
    }

    CheckedInstruction operandsOf(const InstructionEffect& effect) {
        settleLists();
        const std::size_t first = stack_.size() - effect.inputs.size();
        CheckedInstruction call{effect.instruction, static_cast<u32>(out_.operands.size()),
            static_cast<u16>(effect.inputs.size()), static_cast<u16>(effect.results.size()), true};
        bool slot = false;
        for (std::size_t i = first; i < stack_.size(); ++i) {
            const bool handle = stack_[i].place == Place::Handle;
            out_.framed = out_.framed || handle;
            if (handle && slot) call.handlesFirst = false;
            slot = slot || !handle;
            out_.operands.push_back({handle ? u16{0} : slotAt(i), stack_[i].type.kind});
        }
        stack_.resize(first);
        return call;
    }

    void checked(const InstructionEffect& effect) {
        const auto call = operandsOf(effect);
        for (const auto type : effect.results) {
            out_.framed = out_.framed || !fitsSlot(type);
            out_.operands.push_back({stackSlot(stack_.size()), type.kind});
            pushResult(type);
        }
        emitChecked(call);
    }

    void drawPart(const InstructionEffect& effect) {
        emitChecked(operandsOf(effect), kDrawPart, effect.instruction.operand, effect.instruction.aux);
    }

    void call(u16 function) {
        settleLists();
        const auto& callee = file_.code.functions[function];
        const std::size_t first = stack_.size() - callee.params.size();
        const auto operands = static_cast<u32>(out_.operands.size());
        for (std::size_t i = first; i < stack_.size(); ++i) {
            const bool handle = stack_[i].place == Place::Handle;
            out_.operands.push_back({handle ? stackSlot(i) : slotAt(i), stack_[i].type.kind});
        }
        stack_.resize(first);
        emit(kCall, stackSlot(first), 0, 0, function, operands);
        // The callee's slots start where the first argument lies, and so do
        // its results.
        for (const auto type : callee.results) pushResult(type);
        deepest_ = std::max(deepest_, first + callee.params.size());
    }

    // The caller finds the results where it put the first argument, in slot 0.
    void leaveFunction() {
        const auto& results = source_.results;
        if (results.size() > 1) {
            settle();
            emit(kReturn, 0, stackSlot(0), 0, 0, static_cast<u32>(results.size()));
            return;
        }
        settleLists();
        const u16 from = !results.empty() && fitsSlot(results[0]) ? slotAt(0) : u16{0};
        emit(kReturn, 0, from, 0, 0, from == 0 ? 0u : 1u);
    }

    // ---- control flow -------------------------------------------------------

    Test condition() {
        const Entry value = stack_.back();
        stack_.pop_back();
        if (lastComputed(value) && isComparison(out_.code.back().op) &&
            out_.code.back().steps + pending_ <= kMaxSteps) {
            const auto comparison = out_.code.back();
            out_.code.pop_back();
            out_.pcs.pop_back();
            pending_ += comparison.steps;
            return {comparison.op, comparison.a, comparison.b};
        }
        return {0, value.place == Place::Stack ? stackSlot(stack_.size()) : value.index, 0};
    }
    std::size_t emitTest(Test test, bool when) {
        if (test.op == 0) return emit(when ? kJumpIf : kJumpUnless, 0, test.a);
        return emit(static_cast<u16>(test.op + (when ? kWhen : kUnless)), 0, test.a, test.b);
    }

    void open(const InstructionEffect& effect) {
        const Instruction ins = effect.instruction;
        Block block;
        block.kind = ins.opcode;
        block.reachable = effect.reachable;
        if (effect.reachable) {
            ++pending_;
            const auto depth = static_cast<u32>(blocks_.size() + 1);
            if (ins.opcode == Opcode::If) {
                const Test test = condition();
                settle();
                block.otherwise = emitTest(test, false);
            } else {
                settle();
            }
            if (block.scope()) out_.framed = true;
            if (ins.opcode == Opcode::LayerBegin) emit(kOpenLayer, 0, ins.operand, ins.aux, 0, depth);
            if (ins.opcode == Opcode::ClipBegin) {
                stack_.pop_back();
                emit(kOpenClip, 0, 0, 0, 0, depth);
            }
            if (ins.opcode == Opcode::Loop) block.start = label();
            block.stack = stack_;
        }
        blocks_.push_back(std::move(block));
    }

    void otherwise(const InstructionEffect& effect) {
        Block& block = blocks_.back();
        if (!block.reachable) return;
        if (effect.reachable) {
            ++pending_;
            settle();
            block.exits.push_back(emit(kJump));
        }
        patch(*block.otherwise, label());
        block.otherwise.reset();
        stack_ = block.stack;
    }

    void close(const InstructionEffect& effect) {
        const Block block = std::move(blocks_.back());
        blocks_.pop_back();
        if (!block.reachable) return;
        if (effect.reachable) settle();
        const u32 here = label();
        if (block.otherwise) patch(*block.otherwise, here);
        for (const auto exit : block.exits) patch(exit, here);
        stack_ = block.stack;
        if (!effect.reachableAfter) return;
        ++pending_; // every way out runs the `end`
        if (block.scope()) emit(kCloseScopes, 0, 0, 0, 0, static_cast<u32>(blocks_.size()));
    }

    // What a branch leaves behind: scopes inside the target and the handles
    // above the target's stack.
    std::size_t handlesLeft(u16 depth) const {
        const auto& target = blocks_[blocks_.size() - 1 - depth];
        return static_cast<std::size_t>(std::count_if(stack_.begin() + static_cast<std::ptrdiff_t>(target.stack.size()),
            stack_.end(), [](const Entry& entry) { return entry.place == Place::Handle; }));
    }
    bool leavesScope(u16 depth) const {
        return std::any_of(blocks_.end() - depth, blocks_.end(), [](const Block& block) { return block.scope(); });
    }
    void leave(u16 depth) {
        if (leavesScope(depth)) emit(kCloseScopes, 0, 0, 0, 0, static_cast<u32>(blocks_.size() - depth));
        if (const auto handles = handlesLeft(depth)) emit(kDropHandles, 0, 0, 0, 0, static_cast<u32>(handles));
    }
    void jump(u16 depth, std::optional<Test> test = {}) {
        Block& target = blocks_[blocks_.size() - 1 - depth];
        const auto at = test ? emitTest(*test, true) : emit(kJump);
        if (target.kind == Opcode::Loop) patch(at, target.start);
        else target.exits.push_back(at);
    }
    void branch(u16 depth) {
        const Test test = condition();
        settle();
        if (!leavesScope(depth) && handlesLeft(depth) == 0) return jump(depth, test);
        const auto stay = emitTest(test, false);
        leave(depth);
        jump(depth);
        patch(stay, label());
    }
};

} // namespace

PreparedFunction prepareFunction(const LoadedFile& file, u32 index,
                                 const std::function<void(const InstructionVisitor&)>& walk) {
    return Translator(file, index).translate(walk);
}

} // namespace iprop::detail
