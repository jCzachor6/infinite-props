#include <catch2/catch_test_macros.hpp>

#include <initializer_list>
#include <optional>
#include <string>
#include <utility>

#include "ips/Ast.hpp"
#include "ips/Parser.hpp"
#include "ips/SourceError.hpp"

// Malformed .ips programs produce exactly one located parse error.

using namespace iprop::ips;

namespace {

std::optional<SourceError> parseError(const std::string& source) {
    try {
        (void)parse(source);
    } catch (const SourceError& error) {
        return error;
    }
    return std::nullopt;
}

// Each one-line source fails with an error on line 1 that mentions its part.
void expectErrors(std::initializer_list<std::pair<const char*, const char*>> cases) {
    for (const auto& [source, messagePart] : cases) {
        INFO(source);
        const auto error = parseError(source);
        REQUIRE(error);
        CHECK(error->location.line == 1);
        CHECK(std::string(error->message).find(messagePart) != std::string::npos);
    }
}

} // namespace

TEST_CASE("every parameter declares its type") {
    expectErrors({
        {"asset m { helper(v, a) { } }", "':' and a parameter type"},
        {"asset m { helper(v: i32, a) { } }", "':' and a parameter type"},
        {"asset m { f(x, y: f32) { } }", "':' and a parameter type"},
        {"asset m { f(x) -> i32 { return 1 } }", "':' and a parameter type"},
    });
}

TEST_CASE("u32 parameters are rejected") {
    expectErrors({{"asset u { helper(v: u32, a: i32) { } }", "u32 is only an input type"}});
}

TEST_CASE("malformed parameter types produce one located error") {
    expectErrors({
        {"asset a { helper(v:) { } }", "parameter type"},
        {"asset a { helper(v: blob) { } }", "parameter type"},
        {"asset a { helper(v: i32, a: i32) -> { } }", "parameter type"},
        {"asset a { f(x f32) { } }", "':' and a parameter type"},
    });
}

TEST_CASE("palette grammar errors are located") {
    expectErrors({
        {"asset a { size 8x8 palette = [#ffffff] }", "a palette name"},
        {"asset a { size 8x8 palette p #ffffff }", "'='"},
        {"asset a { size 8x8 palette p = #ffffff }", "'['"},
        {"asset a { size 8x8 palette p = [#ffffff }", "']'"},
        {"asset a { size 8x8 palette p = [#ffffff,", "unterminated palette"},
        {"asset a { size 8x8 palette p = [#ffffff, }", "an expression"},
        {"asset a { size 8x8 draw { c = p[ } }", "an expression"},
        {"asset a { size 8x8 draw { c = p[0 } }", "']'"},
    });
}

TEST_CASE("size values out of range are rejected") {
    expectErrors({{"asset big { size 99999999999x1 }", "does not fit in 32 bits"}});
}

TEST_CASE("an empty program is one located error") {
    const auto error = parseError("");
    REQUIRE(error);
    CHECK(error->location.column == 1);
    expectErrors({{"", "expected an 'asset' block"}});
}

TEST_CASE("malformed programs produce one located error") {
    expectErrors({
        {"asset { }", "expected an asset name"},
        {"asset rock", "expected '{'"},
        {"asset rock { size }", "expected a width"},
        {"asset rock { size 192 abc }", "height"},
        {"asset rock { input color c }", "'='"},
        {"asset rock { input bogus c = 1 }", "input type"},
        {"asset rock { output blob c }", "output kind"},
        {"asset rock { draw v }", "expected '{'"},
        {"asset rock { draw { w = } }", "expected an expression"},
        {"asset rock { draw { 5 = 3 } }", "expected a statement"},
        {"asset rock { draw { foo; } }", "must be a call"},
        {"asset rock { draw { if x { } } }", "'(' after 'if'"},
        {"asset rock { draw { if (x) 5 } }", "expected '{'"},
        {"asset rock { draw {", "unterminated"},
        {"import hair from \"hair.ips\"", "expected an 'asset' block"},
        {"import hair from 5", "quoted file path"},
        {"asset a { } asset b { }", "multiple asset blocks"},
        {"asset rock { draw { w = - } }", "expected an expression"},
        {"asset rock { draw { w = {1, 2 } }", "unterminated"},
        {"asset rock { draw { return 1 2 } }", "expected a statement"},
    });
}

TEST_CASE("parse errors point at the right line and column") {
    const std::string source = "asset rock {\n  size 192x192\n  input color c = }\n}";
    try {
        (void)parse(source);
        FAIL("expected a SourceError");
    } catch (const SourceError& error) {
        // The offending token is the `}` on line 3, column 19.
        REQUIRE(error.location.line == 3);
        REQUIRE(error.location.column == 19);

        // The caret snippet lands under the token.
        const std::string formatted = formatError(source, error);
        REQUIRE(formatted.find("3:19: error:") != std::string::npos);
        REQUIRE(formatted.find("input color c = }") != std::string::npos);
        REQUIRE(formatted.find(std::string(18, ' ') + "^") != std::string::npos);
    }
}
