#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <random>
#include <tuple>

#include "iprop/OpcodeSpec.hpp"
#include "iprop/Prepared.hpp"
#include "iprop/VM.hpp"
#include "support/compiler_support.hpp"
#include "support/test_support.hpp"

// A validated file runs in prepared form (Prepared.hpp), the same bytes without
// validation in the interpreter that checks every operand. Whatever a program
// does, both must report the same images, outputs and errors.

using namespace iprop;
using namespace test_support;

namespace {

struct Outcome {
    std::vector<Canvas> images;
    std::vector<std::tuple<std::string, std::size_t, std::vector<u32>>> outputs;
    std::string error;
    std::vector<u64> where; // reason, stage, offset and every location field

    bool operator==(const Outcome& other) const {
        const auto same = [](const Canvas& a, const Canvas& b) {
            return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
        };
        return error == other.error && where == other.where && outputs == other.outputs &&
            std::equal(images.begin(), images.end(), other.images.begin(), other.images.end(), same);
    }
};

Outcome generate(const std::vector<u8>& bytes, const GenerationInputs& inputs, bool validated) {
    Outcome outcome;
    const auto file = loadFile(bytes);
    if (validated) validate(file);
    try {
        VM vm(file, inputs);
        vm.run();
        auto result = vm.takeResult();
        outcome.images.push_back(std::move(result.image));
        for (auto& image : result.images) outcome.images.push_back(std::move(image.image));
        for (const auto& output : result.outputs) {
            std::vector<u32> bits;
            const auto add = [&](auto... values) { (bits.push_back(bitsOf(values)), ...); };
            for (const auto& p : output.points) add(p.x, p.y);
            for (const auto& r : output.rects) add(r.x, r.y, r.w, r.h);
            for (const auto& c : output.circles) add(c.x, c.y, c.r);
            for (const auto& part : output.partSnapshots()) add(part.center.x, part.center.y);
            outcome.outputs.emplace_back(output.name, output.partSnapshots().size(), std::move(bits));
        }
    } catch (const Trap& trap) {
        outcome.error = trap.what();
        outcome.where = {static_cast<u64>(trap.reason), static_cast<u64>(trap.stage), trap.offset,
            trap.location.flags, static_cast<u64>(trap.location.offsetSpace), trap.location.byteOffset,
            trap.location.functionIndex, trap.location.pc, trap.location.debugLine};
    }
    return outcome;
}

// Returns the outcome both interpreters agree on.
Outcome agree(const std::vector<u8>& bytes, const GenerationInputs& inputs = {}) {
    const auto prepared = generate(bytes, inputs, true);
    const auto checked = generate(bytes, inputs, false);
    INFO("prepared: " << prepared.error << "; checked: " << checked.error);
    CHECK(prepared == checked);
    return prepared;
}
GenerationInputs seeded(u32 seed, u32 width = 0, u32 height = 0) {
    GenerationInputs inputs;
    inputs.seed = seed;
    inputs.sizeX = width;
    inputs.sizeY = height;
    return inputs;
}

// ---- random programs ---------------------------------------------------------

constexpr u8 kI32 = 0, kF32 = 1, kColor = 2, kVec2 = 3;

// Valid bytecode without the shapes a compiler would give it: operands that
// wait on the stack while their locals change, blocks that replace what lies
// below them, branches that leave operands behind, helpers with several
// results. Loops count down, so every program ends or traps.
class RandomProgram {
public:
    explicit RandomProgram(u32 seed) : random_(seed) {}

    std::vector<u8> bytes() {
        const u32 helpers = 1 + pick(3);
        for (u32 i = 0; i < helpers; ++i) {
            Signature signature;
            for (u32 p = pick(4); p > 0; --p) signature.params.push_back(static_cast<u8>(pick(4)));
            for (u32 r = pick(4); r > 0; --r) signature.results.push_back(static_cast<u8>(pick(4)));
            signatures_.push_back(signature);
        }
        std::vector<FuncSpec> functions;
        functions.push_back(function({}, 0));
        for (u32 i = 0; i < helpers; ++i) functions.push_back(function(signatures_[i], i + 1));
        functions[0].nameIndex = 0;
        const auto meta = metaSection(8, 8, 0, 0, false, {}, 0, 0, 0, {}, {{0, 1, 1}});
        return fullFile(meta, constSection({"draw", "dots"}, code_.ints, code_.floats, code_.colors),
                        codeSection(functions, {}));
    }

private:
    struct Signature { std::vector<u8> params, results; };
    std::mt19937 random_; // its sequence is the same everywhere, unlike a distribution's
    Prog code_;           // the function being written; its pools serve the file
    std::vector<Signature> signatures_;
    std::vector<u8> locals_;
    std::size_t counters_ = 0; // the first of three locals that count loops
    u32 self_ = 0;
    u32 labels_ = 0;
    u32 loops_ = 0;
    u32 budget_ = 0;

    u32 pick(u32 n) { return random_() % n; }
    bool chance(u32 n) { return pick(n) == 0; }
    void op(Opcode opcode, u16 operand = 0) { code_.emit(static_cast<u8>(opcode), operand); }

    FuncSpec function(const Signature& signature, u32 index) {
        self_ = index;
        locals_ = signature.params;
        std::vector<u8> declared;
        for (const u8 type : {kI32, kI32, kF32, kF32, kF32, kColor, kColor, kVec2, kVec2, kI32, kI32, kI32}) declared.push_back(type);
        counters_ = locals_.size() + declared.size() - 3;
        locals_.insert(locals_.end(), declared.begin(), declared.end());
        code_.body.clear();
        labels_ = loops_ = 0;
        budget_ = 30 + pick(50);
        for (u32 i = 3 + pick(6); i > 0; --i) statement(signature.results);
        if (index == 0) for (u16 i = 0; i < locals_.size(); ++i) publish(i);
        for (const u8 type : signature.results) value(type, 2);
        if (chance(2)) op(Opcode::Return);
        return {kAnonymousName, signature.params, signature.results, declared, code_.body};
    }

    // Every local ends in an output bit for bit, or in a pixel.
    void publish(u16 local) {
        op(Opcode::LocalGet, local);
        switch (locals_[local]) {
        case kI32: op(Opcode::I32ToF32); op(Opcode::LocalGet, local); op(Opcode::I32ToF32); break;
        case kF32: op(Opcode::LocalGet, local); break;
        case kVec2: op(Opcode::Vec2X); op(Opcode::LocalGet, local); op(Opcode::Vec2Y); break;
        default:
            op(Opcode::Drop);
            code_.I(local % 8).I(7);
            op(Opcode::LocalGet, local);
            op(Opcode::Pixel);
            return;
        }
        op(Opcode::OutListPoint, 0);
    }

    u16 local(u8 type) {
        std::vector<u16> found;
        for (std::size_t i = 0; i < counters_; ++i) if (locals_[i] == type) found.push_back(static_cast<u16>(i));
        return found[pick(static_cast<u32>(found.size()))];
    }
    void constant(u8 type) {
        static constexpr i32 ints[] = {0, 1, 2, 3, 5, 7, -1, 255, 31, -2147483647 - 1};
        static constexpr f32 floats[] = {0.f, 1.f, .5f, 2.f, 3.25f, -1.5f, .1f, 7.75f, -0.f, 1e-40f};
        const auto byte = [&] { return static_cast<u8>(random_()); };
        if (type == kI32) code_.I(ints[pick(chance(6) ? 10 : 6)]);
        else if (type == kF32) code_.F(chance(40) ? f32FromBits(0x7fc00000u) : floats[pick(chance(6) ? 10 : 7)]);
        else if (type == kColor) code_.C({byte(), byte(), byte(), chance(2) ? u8{255} : byte()});
        else {
            constant(kF32);
            constant(kF32);
            op(Opcode::Vec2Make);
        }
    }

    // An operation of the opcode table with this result. One that can fail is
    // rare: most programs should get past it.
    const OpcodeSpec* operation(ValueType result) {
        std::vector<const OpcodeSpec*> found;
        for (const auto& spec : opcodeSpecs()) {
            if (!spec.stack || spec.stack->result != result || spec.effects.writesCanvas) continue;
            const auto& inputs = spec.stack->inputs;
            if (std::any_of(inputs.begin(), inputs.begin() + static_cast<std::ptrdiff_t>(spec.stack->inputCount),
                            [](StackType type) { return type == StackType::Distribution; })) continue;
            if (spec.effects.checks != 0 && !chance(25)) continue;
            found.push_back(&spec);
        }
        return found[pick(static_cast<u32>(found.size()))];
    }

    // Leaves one value of `type` on the stack.
    void value(u8 type, u32 depth) {
        if (budget_ > 0) --budget_;
        if (depth == 0 || budget_ == 0 || chance(3)) {
            if (chance(3)) constant(type);
            else op(Opcode::LocalGet, local(type));
            return;
        }
        if (chance(8)) { // a local that is written while it waits as an operand
            const u16 target = local(type);
            op(Opcode::LocalGet, target);
            value(type, depth - 1);
            op(Opcode::LocalSet, target);
            return;
        }
        if (chance(8)) {
            value(type, depth - 1);
            op(Opcode::LocalTee, local(type));
            return;
        }
        if (chance(10)) {
            value(type, depth - 1);
            op(Opcode::Dup);
            op(Opcode::Drop);
            return;
        }
        if (chance(10)) { // a block that replaces the operand below it
            value(type, depth - 1);
            open(Opcode::Block);
            op(Opcode::Drop);
            value(type, depth - 1);
            close();
            return;
        }
        static const ValueType types[] = {ValueType::I32, ValueType::F32, ValueType::Color, ValueType::Vec2};
        const auto& spec = *operation(types[type]);
        for (std::size_t i = 0; i < spec.stack->inputCount; ++i) {
            const auto input = spec.stack->inputs[i];
            value(input == StackType::I32 ? kI32 : input == StackType::F32 ? kF32 : input == StackType::Color ? kColor
                  : input == StackType::Vec2 || chance(2) ? kVec2 : kF32, depth - 1);
        }
        op(spec.opcode);
    }

    void open(Opcode kind) { op(kind); ++labels_; }
    void close() { op(Opcode::End); --labels_; }

    void statements(const std::vector<u8>& results, u32 count) { for (; count > 0; --count) statement(results); }
    void statement(const std::vector<u8>& results) {
        if (budget_ == 0) return;
        const u8 type = static_cast<u8>(pick(4));
        switch (pick(11)) {
        case 0: case 1: case 2:
            value(type, 3);
            op(Opcode::LocalSet, local(type));
            return;
        case 3:
            value(kI32, 2);
            open(Opcode::If);
            statements(results, 1 + pick(2));
            if (chance(2)) {
                op(Opcode::Else);
                statements(results, 1 + pick(2));
            }
            close();
            return;
        case 4: return loop(results);
        case 5: // branches that leave operands on the stack
            open(Opcode::Block);
            value(type, 1);
            value(kI32, 1);
            value(kI32, 2);
            op(Opcode::BrIf, 0);
            op(Opcode::Drop);
            op(Opcode::LocalSet, local(type));
            if (chance(3)) {
                value(kF32, 1);
                op(Opcode::Br, 0);
            }
            close();
            return;
        case 6:
            value(kI32, 2);
            value(kI32, 2);
            value(kColor, 2);
            op(Opcode::Pixel);
            return;
        case 7:
            for (u32 i = 0; i < 4; ++i) constant(kF32);
            value(kColor, 1);
            op(chance(2) ? Opcode::Rect : Opcode::Oval);
            return;
        case 8: return call();
        case 9: // a stream of its own around some draws
            value(kI32, 1);
            op(Opcode::StreamPush);
            value(kF32, 2);
            op(Opcode::LocalSet, local(kF32));
            op(Opcode::StreamPop);
            return;
        default:
            if (self_ == 0 || !chance(3)) return;
            value(kI32, 1);
            open(Opcode::If);
            for (const u8 result : results) value(result, 1);
            op(Opcode::Return);
            close();
        }
    }
    void loop(const std::vector<u8>& results) {
        if (loops_ == 3) return;
        const auto counter = static_cast<u16>(counters_ + loops_);
        ++loops_;
        code_.I(static_cast<i32>(1 + pick(4)));
        op(Opcode::LocalSet, counter);
        open(Opcode::Block);
        open(Opcode::Loop);
        op(Opcode::LocalGet, counter);
        code_.I(0);
        op(Opcode::I32LeS);
        op(Opcode::BrIf, 1);
        op(Opcode::LocalGet, counter);
        code_.I(1);
        op(Opcode::I32Sub);
        op(Opcode::LocalSet, counter);
        statements(results, 1 + pick(3));
        if (chance(3)) {
            value(kI32, 1);
            op(Opcode::BrIf, static_cast<u16>(pick(2)));
        }
        op(Opcode::Br, 0);
        close();
        close();
        --loops_;
    }
    void call() {
        // Only later functions: the call graph has no cycle.
        if (self_ >= signatures_.size()) return;
        const u32 callee = self_ + 1 + pick(static_cast<u32>(signatures_.size()) - self_);
        const auto& signature = signatures_[callee - 1];
        for (const u8 type : signature.params) value(type, 1);
        op(Opcode::Call, static_cast<u16>(callee));
        for (auto type = signature.results.rbegin(); type != signature.results.rend(); ++type) {
            if (chance(4)) op(Opcode::Drop);
            else op(Opcode::LocalSet, local(*type));
        }
    }
};

} // namespace

TEST_CASE("both interpreters run random programs alike", "[prepared]") {
    u32 finished = 0;
    for (u32 seed = 0; seed < 3000; ++seed) {
        INFO("random program " << seed);
        const auto bytes = RandomProgram(seed).bytes();
        const auto file = loadFile(bytes);
        REQUIRE_NOTHROW(validate(file));
        finished += agree(bytes, seeded(seed * 7919u)).error.empty() ? 1 : 0;
        if (seed % 8 == 0) agree(bytes, seeded(seed, 13, 21));
    }
    CHECK(finished > 1500); // the others stop at the same trap in both
}

TEST_CASE("both interpreters run the showcase props alike", "[prepared]") {
    const auto folder = std::filesystem::path(__FILE__).parent_path().parent_path() / "examples/showcase";
    u32 props = 0;
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
        if (entry.path().extension() != ".iprop") continue;
        INFO(entry.path().filename().string());
        std::ifstream in(entry.path(), std::ios::binary);
        const std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), {});
        for (const u32 seed : {1u, 2024u}) CHECK(agree(bytes, seeded(seed)).error.empty());
        ++props;
    }
    CHECK(props == 10);
}

TEST_CASE("both interpreters run handles, scopes and errors alike", "[prepared]") {
    const struct { const char* source; const char* error; } programs[] = {
        // Lists as locals, arguments and results; items read where they lie.
        {R"(asset lists { size 16x16 output list point dots
            at(values: list<f32>, i: i32) -> f32 { return values[i] * 2.0 }
            pair(v: f32) -> list<f32> { return [v, v + 1.0] }
            draw {
              a = [1.0, 2.5, unit()]
              b = a
              a = [9.0, 8.0]
              for i in 0..3 { dots = {b[i], at(b, i)} }
              dots = {float(list.len(a)), a[1] + at(a, 0)}
              dots = {pair(3.0)[1], at(pair(unit()), 1)}
            } })", ""},
        {R"(asset outside { size 8x8 output point p draw { a = [1.0, 2.0] i = 2 + (seed & 1) p = {a[i], 0.0} } })",
         "list index out of range"},
        {R"(asset divides { size 8x8 output point p
            half(a: i32, b: i32) -> i32 { return a / b }
            draw { for i in 0..4 { p = {float(half(12, 3 - i)), unit()} } } })", "divide by zero"},
        // Leaving a loop from inside layers and clips closes their scopes.
        {R"(asset scopes { size 24x24
            draw {
              for i in 0..6 {
                layer paint(alpha = surface.source_over) {
                  oval(12, 12, 10 - i, 8, #3a5ac8)
                  if (i == 4) { break }
                  if (i == 1) { continue }
                  rect(i, i, 3, 3, #ffcc00)
                }
                clip(mask.from(paint)) {
                  rect(0, 0, 24, 6 + i, #20a060)
                  if (i == 3) { continue }
                  pixel(12, 12 + i, #ffffff)
                }
              }
            } })", ""},
        {R"(asset wide { size 8x8 draw { pixel(3, 3, #abcdef) x = 1.0 / float(seed & 0) oval(x, 2, 3, 3, #fff) } })",
         "coordinate out of range (oval x)"},
        {R"(asset noisy { size 8x8 output point p draw { p = {noise.fbm(1.0 / float(seed & 0), 2.0, 3, seed), 0.0} } })",
         "noise coordinate out of range"},
        {R"(asset ranges { size 8x8 output point p draw { a = 5 b = 2 + (seed & 1) p = {float(a to b), 0.0} } })",
         "random range lower bound exceeds the upper bound"},
    };
    for (const auto& program : programs) {
        INFO(program.source);
        const auto bytes = compiler_test::compileFiles({{"root.ips", program.source}}, true);
        for (const u32 seed : {0u, 7u, 99u}) {
            const auto outcome = agree(bytes, seeded(seed));
            CHECK(outcome.error == program.error);
        }
    }
}

TEST_CASE("recursion stops at the call depth in both interpreters", "[prepared]") {
    const auto call = [](u16 function) { return ins(static_cast<u8>(Opcode::Call), 0, function); };
    std::vector<u8> draw, recursive;
    append(draw, {call(1), retIns()});
    append(recursive, {call(1), retIns()});
    const auto bytes = fullFile(minimalMeta(), richPool({"draw"}),
        codeSection({{0, {}, {}, {}, draw}, {kAnonymousName, {}, {}, {0, 1}, recursive}}, {}));
    CHECK(agree(bytes).error == "call depth exceeds limit");
}

TEST_CASE("a prepared loop polls for cancellation", "[prepared]") {
    struct Third {
        u32 calls = 0;
        static bool stop(void* context) { return ++static_cast<Third*>(context)->calls == 3; }
    };
    const auto bytes = compiler_test::compileFiles({{"root.ips",
        "asset spins { size 8x8 draw { i = 0; while (1) { i = i + 1 } } }"}});
    for (const bool validated : {true, false}) {
        Third third;
        GenerationInputs inputs;
        inputs.limits.cancelled = Third::stop;
        inputs.limits.context = &third;
        const auto outcome = generate(bytes, inputs, validated);
        CHECK(outcome.error == "generation cancelled");
        CHECK(outcome.where.at(0) == static_cast<u64>(ErrorReason::Cancelled));
        CHECK(third.calls == 3);
    }
}

TEST_CASE("translation reads operands where they lie", "[prepared]") {
    // x = x * 0.5 + 1.0; if (x < 3.0) { pixel(0, 0, c) }
    Prog program;
    const auto op = [&](Opcode opcode, u16 operand = 0) { program.emit(static_cast<u8>(opcode), operand); };
    op(Opcode::LocalGet, 0);
    program.F(.5f);
    op(Opcode::F32Mul);
    program.F(1.f);
    op(Opcode::F32Add);
    op(Opcode::LocalTee, 0);
    program.F(3.f);
    op(Opcode::F32Lt);
    op(Opcode::If);
    program.I(0).I(0).C({1, 2, 3, 255});
    op(Opcode::Pixel);
    op(Opcode::End);
    op(Opcode::Return);
    const auto file = loadFile(fullFile(minimalMeta(),
        constSection({"draw"}, program.ints, program.floats, program.colors), codeSection({{0, {}, {}, {1}, program.body}}, {})));
    CHECK_FALSE(file.prepared->validated());
    validate(file);
    CHECK(file.prepared->validated());
    const auto& prepared = file.prepared->function(file, 0);
    CHECK(&prepared == &file.prepared->function(file, 0));
    std::vector<u16> ops;
    u32 steps = 0;
    for (const auto& instruction : prepared.code) {
        ops.push_back(instruction.op);
        steps += instruction.steps;
    }
    CHECK(ops == std::vector<u16>{detail::code(Opcode::F32Mul), detail::code(Opcode::F32Add),
                                  static_cast<u16>(detail::kUnless + detail::code(Opcode::F32Lt)),
                                  detail::code(Opcode::Pixel), detail::kReturn});
    CHECK(steps == program.body.size() / 4 + 1); // and one for the local it sets
    CHECK(prepared.code[1].to == 0);
    CHECK_FALSE(prepared.framed);
}
