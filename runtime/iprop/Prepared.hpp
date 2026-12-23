#pragma once

// The prepared form of a validated program's functions. Internal, like
// VmInternals.hpp.
//
// Validation proves the type and the stack position of every operand, so a
// function is translated, once per program, into instructions that name their
// operands. A local, a constant and a stack position are numbered slots of the
// call; reading a local or a constant costs no instruction of its own, and a
// comparison jumps by itself. Numbers, colours and points are untagged bytes in
// a slot. Lists, layers and every other handle stay Values of the call's Frame,
// and the instructions that take them run in the checked groups.
//
// Results, errors, their locations and the steps between two polls are those
// of the checked interpreter (vm.cpp), which runs programs nobody validated.

#include "iprop/Instruction.hpp"
#include "iprop/Validator.hpp"

#include <atomic>
#include <cstring>
#include <functional>
#include <memory>
#include <type_traits>
#include <vector>

namespace iprop::detail {

struct Execution;

// What one instruction does to the typed operand stack, as validation sees it.
// The types are listed deepest first; an unreachable instruction has none.
struct InstructionEffect {
    u32 pc = 0;
    Instruction instruction;
    bool reachable = false;
    bool reachableAfter = false;
    std::span<const ValueType> inputs;
    std::span<const ValueType> results;
};
using InstructionVisitor = std::function<void(const InstructionEffect&)>;
// Visits every instruction of a function of a validated file, in order.
void visitInstructions(const LoadedFile& file, u32 function, const InstructionVisitor& visit);

// An i32, an f32, a colour or a point. Its type is known where it is used.
struct Slot {
    u64 bits = 0;
    template<class T> T as() const {
        static_assert(std::is_trivially_copyable_v<T> && sizeof(T) <= sizeof(u64));
        T value;
        std::memcpy(&value, &bits, sizeof value);
        return value;
    }
    template<class T> void set(T value) {
        static_assert(std::is_trivially_copyable_v<T> && sizeof(T) <= sizeof(u64));
        std::memcpy(&bits, &value, sizeof value);
    }
};
constexpr bool fitsSlot(ValueType type) { return type.isScalar() && type.kind <= ValueType::Kind::Vec2; }

// Operation codes. Below 256 an operation is the source opcode over slots. A
// comparison also exists as a jump taken when it holds or when it does not.
inline constexpr u16 kWhen = 0x100;
inline constexpr u16 kUnless = 0x200;
enum PreparedOp : u16 {
    kNop = 0x300, // only counts its steps
    kMove,        // to = a
    kConstant,    // to = the bits of `word`
    kJump,        // by `word` instructions from the next one
    kJumpIf,      // ... when a is not zero
    kJumpUnless,  // ... when a is zero
    kCall,        // function c with the operands from operands[word] on, put
                  // into the slots from `to` on, where the callee's begin
    kReturn,      // `word` results from slot a on, moved to slot 0 on
    kChecked,     // a checked instruction on Values: checked[word]
    kListItem,    // to = item a of the list in local b
    kOpenLayer,   // local a, mode b, label depth `word`
    kOpenClip,    // label depth `word`
    kCloseScopes, // every layer and clip scope deeper than `word`
    kDropHandles, // the top `word` handles of the frame
    kDrawPart,    // part b under transform c; checked[word] has its operands
};
constexpr u16 code(Opcode op) { return static_cast<u16>(op); }

struct PreparedInstruction {
    u16 op = kNop;
    u16 steps = 0; // the source instructions this one stands for
    u16 to = 0;
    u16 a = 0;
    u16 b = 0;
    u16 c = 0;
    u32 word = 0;
};
static_assert(sizeof(PreparedInstruction) == 16);

// An operand by its slot. The slot of a handle is unused: the handle is a
// Value on the frame's stack.
struct PreparedOperand {
    u16 slot = 0;
    ValueType::Kind type = ValueType::Kind::I32;
};

// An instruction for the checked groups: `inputs` operands followed by
// `results` ones in the function's operand list.
struct CheckedInstruction {
    Instruction instruction;
    u32 operands = 0;
    u16 inputs = 0;
    u16 results = 0;
    // No handle lies above a slot, so the handles already are where the
    // instruction expects them.
    bool handlesFirst = true;
};

struct PreparedFunction {
    u32 index = 0; // in the program's function table
    std::size_t fileOffset = 0;
    std::vector<PreparedInstruction> code;
    std::vector<u32> pcs; // the source instruction of each, for errors
    std::vector<PreparedOperand> operands;
    std::vector<CheckedInstruction> checked;
    // The slots of a call: parameters, locals, constants, stack positions.
    // `initial` holds those after the parameters that start with a value.
    std::vector<Slot> initial;
    u32 slots = 0;
    u32 parameters = 0;
    // Handles, a saved stream or parts need a Frame of the call's own. Any
    // other function shares its caller's.
    bool framed = false;
    std::vector<u16> handleParameters;
    u32 values = 0; // locals the Frame holds: up to the last handle
};

// Where a caller resumes, and what its callee has to leave: nothing but its
// slots, a Frame, or a part's Frame and canvas.
struct PreparedCall {
    enum class Leaves : u8 { Slots, Frame, Part };
    const PreparedFunction* function = nullptr;
    const PreparedInstruction* next = nullptr;
    u32 base = 0; // the caller's first slot
    Leaves leaves = Leaves::Slots;
};

// The prepared functions of one loaded file. Any thread may ask for one: the
// first translation published is the one every generation uses.
class PreparedProgram {
public:
    explicit PreparedProgram(std::size_t functions) : functions_(functions) {}
    ~PreparedProgram();
    PreparedProgram(const PreparedProgram&) = delete;
    PreparedProgram& operator=(const PreparedProgram&) = delete;

    void markValidated() { validated_.store(true, std::memory_order_release); }
    bool validated() const { return validated_.load(std::memory_order_acquire); }
    const PreparedFunction& function(const LoadedFile& file, u32 index) {
        const auto* ready = functions_[index].load(std::memory_order_acquire);
        return ready ? *ready : prepare(file, index);
    }

private:
    const PreparedFunction& prepare(const LoadedFile& file, u32 index);

    std::atomic<bool> validated_{false};
    std::vector<std::atomic<const PreparedFunction*>> functions_;
};

PreparedFunction prepareFunction(const LoadedFile& file, u32 index);

// Runs the top frame of a validated program, and every call it makes, until it
// returns.
void runPrepared(Execution& ex);

} // namespace iprop::detail
