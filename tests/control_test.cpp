#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <vector>

#include "support/test_support.hpp"

#include "iprop/VM.hpp"

using namespace iprop;
using namespace test_support;

namespace {

// Builds a single-draw file with the given body, locals and i32 constant
// pool. The float pool holds 0, 1, 2 and 3; the root declares the list
// output `trace`, where a body records the path it takes.
std::vector<u8> fileWith(const std::vector<u8>& body, const std::vector<u8>& locals = {},
                         const std::vector<i32>& ints = {0}) {
    const auto meta = metaSection(8, 8, 0, 0, 0, false, {}, 0, 0, 0, {}, {{0, 1, 1}});
    const auto pool = constSection({"draw", "trace"}, ints, {0.f, 1.f, 2.f, 3.f}, {{0, 0, 0, 255}});
    return fullFile(meta, pool, codeSection({{0, {}, {}, locals, body}}, {}));
}

// Appends the marker {value, 0} to `trace`; value is a float pool index.
void mark(std::vector<u8>& body, u16 value) {
    append(body, {ins(0x11, 0, value), ins(0x11, 0, 0), ins(0x93, 0, 0)});
}

// Validates, runs, and returns the x of every marker in program order.
std::vector<f32> trace(const std::vector<u8>& bytes) {
    auto loaded = loadFile(bytes);
    validate(loaded);
    VM vm(loaded, {});
    vm.run();
    const auto result = vm.takeResult();
    std::vector<f32> marks;
    for (const auto& point : result.outputs[0].points) marks.push_back(point.x);
    return marks;
}

} // namespace

TEST_CASE("a loop with br_if sums 1..1000 in exactly 1000 iterations") {
    std::vector<u8> body;
    const auto ci = [&](u16 idx) { for (const auto b : ins(0x10, 0, idx)) body.push_back(b); };
    const auto op = [&](u8 code, u16 operand = 0) {
        append(body, {ins(code, 0, operand)});
    };
    ci(0); op(0x14, 0);              // sum = 0
    ci(1); op(0x14, 1);              // i = 1
    op(0x02);                        // loop
    op(0x13, 0); op(0x13, 1); op(0x20); op(0x14, 0); // sum += i
    op(0x13, 1); ci(1); op(0x20); op(0x14, 1);       // i += 1
    op(0x13, 1); ci(2); op(0x36); op(0x07, 0);       // br_if 0 when i <= 1000
    op(0x05);                        // end
    for (const u16 local : {u16{0}, u16{1}}) { // trace sum, then i
        op(0x13, local); op(0x4D); op(0x11, 0); op(0x93, 0);
    }
    op(0x09);                        // return

    REQUIRE(trace(fileWith(body, {0, 0}, {0, 1, 1000})) == std::vector<f32>{500500.f, 1001.f});
}

TEST_CASE("nested if/else with an early br skips the tail") {
    const auto make = [](u16 condIndex) {
        std::vector<u8> body;
        const auto op = [&](u8 code, u16 operand = 0) {
            append(body, {ins(code, 0, operand)});
        };
        op(0x01);             // block
        op(0x10, condIndex);  // const.i32 condition
        op(0x03);             // if
        mark(body, 1); op(0x06, 1); // then: mark, br out of the block
        op(0x04);             // else
        mark(body, 2);        // else: mark
        op(0x05);             // end if
        mark(body, 3);        // tail (skipped by the early br)
        op(0x05);             // end block
        op(0x09);             // return
        return body;
    };
    REQUIRE(trace(fileWith(make(1), {}, {0, 1})) == std::vector<f32>{1.f});
    REQUIRE(trace(fileWith(make(0), {}, {0, 1})) == std::vector<f32>{2.f, 3.f});
}

TEST_CASE("if without else runs both paths correctly") {
    const auto make = [](u16 condIndex) {
        std::vector<u8> body;
        const auto op = [&](u8 code, u16 operand = 0) {
            append(body, {ins(code, 0, operand)});
        };
        op(0x10, condIndex); // const.i32 condition
        op(0x03);            // if
        mark(body, 1);       // then: mark
        op(0x05);            // end
        mark(body, 2);
        op(0x09);            // return
        return body;
    };
    REQUIRE(trace(fileWith(make(1), {}, {0, 1})) == std::vector<f32>{1.f, 2.f});
    REQUIRE(trace(fileWith(make(0), {}, {0, 1})) == std::vector<f32>{2.f});
}

TEST_CASE("an unconditional br inside a loop runs until the host cancels it") {
    std::vector<u8> body;
    const auto op = [&](u8 code, u16 operand = 0) {
        append(body, {ins(code, 0, operand)});
    };
    op(0x02); // loop
    op(0x06, 0); // br 0 → back to the loop body, forever
    op(0x05); // end (unreachable)
    const auto bytes = fileWith(body);

    auto loaded = loadFile(bytes);
    validate(loaded);
    // The run polls about once per 1024 instructions; it is cancelled at the
    // hundredth poll.
    u32 polls = 0;
    GenerationInputs inputs;
    inputs.limits.cancelled = [](void* count) { return ++*static_cast<u32*>(count) == 100; };
    inputs.limits.context = &polls;
    VM vm(loaded, inputs);
    bool threw = false;
    try {
        vm.run();
    } catch (const Trap& error) {
        threw = true;
        REQUIRE(error.reason == ErrorReason::Cancelled);
        // br 0 jumps to the loop body, which IS the br itself, at instruction
        // index 1.
        const std::size_t base = loaded.layout.find(SectionId::Code)->offset;
        REQUIRE(error.location.byteOffset == base + 26);
        REQUIRE(error.location.pc == 1);
    }
    REQUIRE(threw);
    REQUIRE(polls == 100);
}

TEST_CASE("br escapes ten nested blocks") {
    std::vector<u8> body;
    const auto op = [&](u8 code, u16 operand = 0) {
        append(body, {ins(code, 0, operand)});
    };
    for (int i = 0; i < 10; ++i) {
        op(0x01); // block
    }
    op(0x10, 1); // const.i32 1
    op(0x06, 9); // br 9 → the outermost end
    for (int i = 0; i < 10; ++i) {
        op(0x05); // end (only the outermost executes)
        if (i == 0) mark(body, 2); // skipped with the nine inner blocks
    }
    mark(body, 1);
    op(0x09); // return

    REQUIRE(trace(fileWith(body, {}, {0, 1})) == std::vector<f32>{1.f});
}
