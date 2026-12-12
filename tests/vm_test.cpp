#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <string>
#include <variant>
#include <vector>

#include "support/test_support.hpp"

#include "iprop/Format.hpp"
#include "iprop/VM.hpp"

using namespace iprop;
using namespace test_support;

namespace {

constexpr std::size_t kNoOffset = static_cast<std::size_t>(-1);

// Validates and runs the file, returning the canvas.
Canvas runFile(const std::vector<u8>& bytes, const GenerationInputs& inputs = {}) {
    auto loaded = loadFile(bytes);
    validate(loaded);
    VM vm(loaded, inputs);
    vm.run();
    return vm.canvas();
}

// Expects run() to trap with a message mentioning `msg`; when `rel` is given,
// the trap offset must be codeSectionOffset + rel. For traps thrown before
// execution (offset 0), use expectTrapAt. VM construction happens inside the
// try: setup-time checks of the uniforms also trap.
void expectTrap(const std::vector<u8>& bytes, const GenerationInputs& inputs,
                const char* msg, std::size_t rel = kNoOffset, bool validateFirst = true) {
    auto loaded = loadFile(bytes);
    if (validateFirst) {
        validate(loaded);
    }
    bool threw = false;
    try {
        VM vm(loaded, inputs);
        vm.run();
    } catch (const Trap& error) {
        threw = true;
        CHECK(std::string(error.what()).find(msg) != std::string::npos);
        if (rel != kNoOffset) {
            const std::size_t base = loaded.layout.find(SectionId::Code)->offset;
            CHECK(error.offset == base + rel);
        }
    }
    REQUIRE(threw);
}

// Expects a trap with an exact absolute file offset (pre-execution traps
// report offset 0).
void expectTrapAt(const std::vector<u8>& bytes, const GenerationInputs& inputs,
                  const char* msg, std::size_t absoluteOffset, bool validateFirst = true) {
    auto loaded = loadFile(bytes);
    if (validateFirst) {
        validate(loaded);
    }
    bool threw = false;
    try {
        VM vm(loaded, inputs);
        vm.run();
    } catch (const Trap& error) {
        threw = true;
        REQUIRE(std::string(error.what()).find(msg) != std::string::npos);
        REQUIRE(error.offset == absoluteOffset);
    }
    REQUIRE(threw);
}

// Runs and returns the entry frame's final stack, where these programs leave
// the values under test.
std::vector<Value> stackAfter(const std::vector<u8>& bytes, const GenerationInputs& inputs = {}) {
    auto loaded = loadFile(bytes);
    VM vm(loaded, inputs);
    vm.run();
    return vm.debugStack();
}

// The i32 values of a stack, bottom first.
std::vector<i32> ints(const std::vector<Value>& stack) {
    std::vector<i32> values;
    for (const auto& value : stack) {
        REQUIRE(std::holds_alternative<i32>(value));
        values.push_back(std::get<i32>(value));
    }
    return values;
}

// A const pool with the names and the ints 42, 7 and 9.
std::vector<u8> intPool(const std::vector<std::string>& names = {"draw"}) {
    return constSection(names, {42, 7, 9}, {0.f}, {{0, 0, 0, 255}});
}

} // namespace

TEST_CASE("a trivial draw produces a transparent meta-sized canvas") {
    const auto bytes = fullFile(minimalMeta(), richPool({"draw"}), codeSection({drawSpec(retIns())}, {}));
    const auto canvas = runFile(bytes);
    REQUIRE(canvas.width == 8);
    REQUIRE(canvas.height == 8);
    REQUIRE(canvas.scaleX == 1.f);
    REQUIRE(canvas.scaleY == 1.f);
    REQUIRE(canvas.pixels.size() == 64);
    for (const auto& pixel : canvas.pixels) {
        REQUIRE(pixel == Color{0, 0, 0, 0});
    }
}

TEST_CASE("a requested size scales the canvas") {
    const auto bytes = fullFile(minimalMeta(), richPool({"draw"}), codeSection({drawSpec(retIns())}, {}));
    const auto canvas = runFile(bytes, {0,16,8,{}});
    REQUIRE(canvas.width == 16);
    REQUIRE(canvas.height == 8);
    REQUIRE(canvas.scaleX == 2.f);
    REQUIRE(canvas.scaleY == 1.f);
}

TEST_CASE("extra locals keep what local.set stores and start at zero") {
    std::vector<u8> body;
    append(body, {ins(0x10, 0, 0), ins(0x14, 0, 0), // const.i32 42; local.set 0
                  ins(0x13, 0, 0), ins(0x13, 0, 1), // local.get 0; local.get 1 (never set)
                  retIns()});
    const auto bytes = fullFile(minimalMeta(), intPool(), codeSection({{0, {}, {}, {0, 0}, body}}, {}));
    CHECK(ints(stackAfter(bytes)) == std::vector<i32>{42, 0});
}

TEST_CASE("call and return move results between frames") {
    std::vector<u8> body, helper;
    append(body, {ins(0x08, 0, 1), retIns()});   // call 1
    append(helper, {ins(0x10, 0, 1), retIns()}); // const.i32 7
    const auto funcs = std::vector<FuncSpec>{
        {0, {}, {}, {}, body},
        {kAnonymousName, {}, {0}, {}, helper},
    };
    const auto bytes = fullFile(minimalMeta(), intPool(), codeSection(funcs, {}));
    CHECK(ints(stackAfter(bytes)) == std::vector<i32>{7});
}

TEST_CASE("nested calls pass values through") {
    std::vector<u8> body, middle, leaf;
    append(body, {ins(0x08, 0, 1), retIns()});   // call 1
    append(middle, {ins(0x08, 0, 2), retIns()}); // call 2, then return its result
    append(leaf, {ins(0x10, 0, 2), retIns()});   // const.i32 9
    const auto funcs = std::vector<FuncSpec>{
        {0, {}, {}, {}, body},
        {kAnonymousName, {}, {0}, {}, middle},
        {kAnonymousName, {}, {0}, {}, leaf},
    };
    const auto bytes = fullFile(minimalMeta(), intPool(), codeSection(funcs, {}));
    CHECK(ints(stackAfter(bytes)) == std::vector<i32>{9});
}

TEST_CASE("a function may end without an explicit return") {
    std::vector<u8> body;
    append(body, {ins(0x08, 0, 1), ins(0x10, 0, 1), retIns()}); // call 1; const.i32 7
    const auto funcs = std::vector<FuncSpec>{
        {0, {}, {}, {}, body},
        {kAnonymousName, {}, {}, {}, ins(0x00, 0, 0)}, // just a nop, no return
    };
    const auto bytes = fullFile(minimalMeta(), intPool(), codeSection(funcs, {}));
    // The caller resumes after the call.
    CHECK(ints(stackAfter(bytes)) == std::vector<i32>{7});
}

TEST_CASE("the reserved meta bytes of a 1.x fuel budget do not limit a run") {
    // 11 nops under the budget of 10 that a 1.x runtime would enforce.
    std::vector<u8> body;
    for (int i = 0; i < 11; ++i) {
        for (const auto& b : ins(0x00, 0, 0)) body.push_back(b);
    }
    for (const u8 reserved : {u8{0}, u8{10}}) {
        auto meta = minimalMeta();
        meta[16] = reserved; // the low byte of the reserved u64
        REQUIRE_NOTHROW(runFile(fullFile(meta, richPool({"draw"}), codeSection({drawSpec(body)}, {}))));
    }
}

TEST_CASE("oversized requested dimensions trap before execution") {
    const auto bytes = fullFile(minimalMeta(), richPool({"draw"}), codeSection({drawSpec(retIns())}, {}));
    expectTrapAt(bytes, {0, kMaxCanvasSide + 1, 0, {}}, "canvas", 0);
    expectTrapAt(bytes, {0, 0, kMaxCanvasSide + 1, {}}, "canvas", 0);
}

TEST_CASE("runtime stack underflow traps with a located message") {
    // Deliberately NOT validated: the VM must still trap, never misbehave.
    const auto bytes = fullFile(minimalMeta(), richPool({"draw"}),
                                codeSection({drawSpec(ins(0x16, 0, 0))}, {}));
    expectTrap(bytes, {}, "stack underflow", 22, /*validateFirst=*/false);
}

TEST_CASE("call passes arguments into callee params") {
    std::vector<u8> body, helper;
    append(body, {ins(0x10, 0, 0), ins(0x10, 0, 1), ins(0x08, 0, 1), retIns()}); // 42, 7, call 1
    append(helper, {ins(0x13, 0, 1), ins(0x13, 0, 0), retIns()});               // param 1, param 0
    const auto funcs = std::vector<FuncSpec>{
        {0, {}, {}, {}, body},
        {kAnonymousName, {0, 0}, {0, 0}, {}, helper},
    };
    const auto bytes = fullFile(minimalMeta(), intPool(), codeSection(funcs, {}));
    CHECK(ints(stackAfter(bytes)) == std::vector<i32>{7, 42});
}

TEST_CASE("dup and local.tee copy values on the stack") {
    std::vector<u8> body;
    append(body, {ins(0x10, 0, 1), ins(0x17, 0, 0), // const.i32 7; dup
                  ins(0x10, 0, 0), ins(0x15, 0, 0), // const.i32 42; local.tee 0 (keeps 42)
                  ins(0x13, 0, 0), retIns()});      // local.get 0
    const auto bytes = fullFile(minimalMeta(), intPool(), codeSection({{0, {}, {}, {0}, body}}, {}));
    CHECK(ints(stackAfter(bytes)) == std::vector<i32>{7, 7, 42, 42});
}

TEST_CASE("recursive calls trap at the call depth limit") {
    std::vector<u8> body;
    for (const auto& b : ins(0x08, 0, 1)) body.push_back(b); // call 1
    for (const auto& b : retIns()) body.push_back(b);

    std::vector<u8> recursive;
    for (const auto& b : ins(0x08, 0, 1)) recursive.push_back(b); // call 1 (self)
    for (const auto& b : retIns()) recursive.push_back(b);

    const auto funcs = std::vector<FuncSpec>{
        {0, {}, {}, {}, body},
        {kAnonymousName, {}, {}, {}, recursive},
    };
    const auto bytes = fullFile(minimalMeta(), richPool({"draw"}), codeSection(funcs, {}));
    expectTrap(bytes, {}, "call depth", kNoOffset);
}

TEST_CASE("runtime stack depth limit traps on unvalidated input") {
    // 600 pushes would exceed kMaxStackDepth; validation would reject this
    // statically, so run without it.
    std::vector<u8> body;
    for (int i = 0; i < 600; ++i) {
        for (const auto& b : ins(0x10, 0, 0)) body.push_back(b);
    }
    const auto bytes = fullFile(minimalMeta(), richPool({"draw"}),
                                codeSection({drawSpec(body)}, {}));
    expectTrap(bytes, {}, "depth exceeds limit", kNoOffset, /*validateFirst=*/false);
}

TEST_CASE("uniform defaults and overrides reach the entry params") {
    const auto meta = metaSection(8, 8, 0, 0, false, {}, 0, 0, 0,
                                  {{0, 1, {10, 20, 30, 255}, 0, 0}}, {});
    std::vector<u8> body;
    append(body, {ins(0x13, 0, 0), retIns()}); // local.get 0 (palette)
    const auto bytes = fullFile(meta, richPool({"draw", "palette"}),
                                codeSection({{0, {2}, {}, {}, body}}, {}));
    const auto palette = [&](const GenerationInputs& inputs) {
        const auto stack = stackAfter(bytes, inputs);
        REQUIRE(stack.size() == 1);
        REQUIRE(std::holds_alternative<Color>(stack[0]));
        return std::get<Color>(stack[0]);
    };
    CHECK(palette({}) == Color{10, 20, 30, 255});

    GenerationInputs inputs;
    inputs.uniforms["palette"] = {InputType::Color, {1, 2, 3, 255}, 0.f, 0};
    CHECK(palette(inputs) == Color{1, 2, 3, 255});

    // Override with the wrong type traps.
    GenerationInputs bad;
    bad.uniforms["palette"] = {InputType::F32, {}, 1.f, 0};
    expectTrapAt(bytes, bad, "uniform override type mismatch", 0, /*validateFirst=*/false);
}

TEST_CASE("f32 and u32 uniform defaults and overrides reach the entry params") {
    const auto meta = metaSection(8, 8, 0, 0, false, {}, 0, 0, 0,
                                  {{1, 1, {}, 2.5f, 0}, {2, 2, {}, 0, 7}}, {});
    std::vector<u8> body;
    append(body, {ins(0x13, 0, 0), ins(0x13, 0, 1), retIns()}); // local.get 0 (weight); local.get 1 (count)
    const auto bytes = fullFile(meta, richPool({"draw", "weight", "count"}),
                                codeSection({{0, {1, 0}, {}, {}, body}}, {}));
    const auto check = [&](const GenerationInputs& inputs, f32 weight, i32 count) {
        const auto stack = stackAfter(bytes, inputs);
        REQUIRE(stack.size() == 2);
        CHECK(std::get<f32>(stack[0]) == weight);
        CHECK(std::get<i32>(stack[1]) == count);
    };
    check({}, 2.5f, 7);

    GenerationInputs inputs;
    inputs.uniforms["weight"] = {InputType::F32, {}, 4.5f, 0};
    inputs.uniforms["count"] = {InputType::U32, {}, 0.f, 9};
    check(inputs, 4.5f, 9);
}

TEST_CASE("leaveFrame defends against mismatched results (unvalidated)") {
    // A helper declaring an i32 result but returning an empty stack.
    std::vector<u8> body;
    for (const auto& b : ins(0x08, 0, 1)) body.push_back(b); // call 1
    for (const auto& b : retIns()) body.push_back(b);
    const auto funcs = std::vector<FuncSpec>{
        {0, {}, {}, {}, body},
        {kAnonymousName, {}, {0}, {}, retIns()}, // result declared, none produced
    };
    const auto bytes = fullFile(minimalMeta(), richPool({"draw"}), codeSection(funcs, {}));
    expectTrap(bytes, {}, "does not match declared results", kNoOffset,
               /*validateFirst=*/false);
}
