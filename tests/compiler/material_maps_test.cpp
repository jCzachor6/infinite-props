// Material maps (spec/material-maps.md): roughness, metallic, AO and
// emission outputs of a draw asset, published beside the main image.
#include <catch2/catch_test_macros.hpp>
#include "SourceCompilation.hpp"
#include "iprop/Compositor.hpp"
#include "iprop/Compression.hpp"
#include "iprop/Debug.hpp"
#include "iprop/NormalMap.hpp"
#include "iprop/VM.hpp"
#include "iprop/Validator.hpp"
#include "ips/BuiltinSpec.hpp"
#include "ips/Parser.hpp"
#include "ips/Printer.hpp"
#include "ipa.hpp"
#include "ipdis.hpp"
#include "support/compiler_support.hpp"

#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <string>
#include <vector>

using namespace iprop;
using compiler_test::compileChecked;
using compiler_test::rejectSource;

namespace {

using Sources = std::map<std::string, std::string>;
std::vector<u8> compileFiles(const Sources& sources, bool optimize = false) {
    SourceCompilationOptions options; options.optimize = optimize; options.compress = false;
    const auto result = compileSource("root.ips", [&](std::string_view path) { return sources.at(std::string(path)); }, options);
    std::string diagnostics;
    for (const auto& diagnostic : result.diagnostics) diagnostics += diagnostic.message + "\n";
    INFO(diagnostics);
    REQUIRE(result.succeeded());
    return result.bytes;
}

struct Generated { GenerationResult result; };
Generated produce(const std::vector<u8>& bytes, u32 seed = 5, bool derive = false) {
    const auto file = loadFile(bytes); validate(file);
    GenerationInputs request; request.seed = seed;
    VM vm(file, request);
    if (derive) vm.deriveNormal({});
    vm.run();
    return {vm.takeResult()};
}
std::vector<u8> reds(const Canvas& image) {
    std::vector<u8> out;
    for (const auto& pixel : image.pixels) out.push_back(pixel.r);
    return out;
}
const AuxImage& imageOf(const GenerationResult& result, AuxImageKind kind) {
    for (const auto& image : result.images) if (image.kind == kind) return image;
    FAIL("no image of the kind");
    return result.images.front();
}
std::string trapOf(const std::vector<u8>& bytes) {
    try { (void)produce(bytes); }
    catch (const Trap& error) { return error.what(); }
    return {};
}

} // namespace

TEST_CASE("material map kinds have fixed tags, names, channels and backgrounds", "[material-maps]") {
    CHECK(static_cast<u32>(AuxImageKind::Normal) == 1);
    CHECK(static_cast<u32>(AuxImageKind::Roughness) == 2);
    CHECK(static_cast<u32>(AuxImageKind::Metallic) == 3);
    CHECK(static_cast<u32>(AuxImageKind::Ao) == 4);
    CHECK(static_cast<u32>(AuxImageKind::Emission) == 5);
    CHECK(static_cast<u32>(AuxImageKind::Transmission) == 6);
    CHECK(static_cast<u32>(AuxImageKind::Subsurface) == 7);
    CHECK(static_cast<u32>(AuxImageKind::Thickness) == 8);
    CHECK(static_cast<u32>(AuxImageKind::Clearcoat) == 9);
    CHECK(static_cast<u32>(AuxImageKind::ClearcoatRoughness) == 10);
    CHECK(static_cast<u32>(AuxImageKind::Specular) == 11);
    CHECK(static_cast<u32>(AuxImageKind::Anisotropy) == 12);
    CHECK(kAuxImageKinds == 12);
    CHECK(std::string(auxImageKindName(1)) == "normal");
    for (const u32 kind : {2u, 3u, 4u}) CHECK(auxImageKindInfo(kind)->holds == AuxImageHolds::Value);
    CHECK(auxImageKindInfo(1)->holds == AuxImageHolds::Direction);
    CHECK(auxImageKindInfo(1)->background == kFlatDirection);
    CHECK(auxImageKindInfo(5)->holds == AuxImageHolds::Colour);
    CHECK(auxImageKindInfo(0) == nullptr);
    CHECK(std::string(auxImageKindName(2)) == "roughness");
    CHECK(std::string(auxImageKindName(4)) == "ao");
    CHECK(auxImageKindName(0) == nullptr);
    CHECK(auxImageKindName(13) == nullptr);
    CHECK(auxImageKindInfo(2)->background == Color{255, 255, 255, 255});
    CHECK(auxImageKindInfo(3)->background == Color{0, 0, 0, 255});
    CHECK(auxImageKindInfo(4)->background == Color{255, 255, 255, 255});
    CHECK(auxImageKindInfo(5)->background == Color{0, 0, 0, 255});
}

TEST_CASE("material maps are published by kind, painted on their backgrounds", "[material-maps]") {
    // Declared out of order; the normal map stays first.
    const std::string source = "asset t{size 4x2 output emission e output ao a output normal n output metallic m output roughness r draw{"
        "rect(0,0,4,2,#336699)"
        "layer x(alpha=surface.source_over){rect(0,0,2,2,#40404080)pixel(3,1,#c0c0c0)}"
        "layer d(encoding=surface.normal){pixel(0,0,color.normal(0.0,0.0,1.0))}"
        "r=x m=x a=x e=x n=d}}";
    for (const bool optimize : {false, true}) {
        const auto generated = produce(compileChecked(source, optimize));
        const auto& images = generated.result.images;
        REQUIRE(images.size() == 5);
        const std::vector<AuxImageKind> order{AuxImageKind::Normal, AuxImageKind::Roughness, AuxImageKind::Metallic,
                                              AuxImageKind::Ao, AuxImageKind::Emission};
        const std::vector<std::string> names{"n", "r", "m", "a", "e"};
        for (std::size_t i = 0; i < images.size(); ++i) {
            CHECK(images[i].kind == order[i]);
            CHECK(images[i].source == AuxImageSource::Authored);
            CHECK(images[i].name == names[i]);
            CHECK(images[i].image.width == 4);
            CHECK(images[i].image.height == 2);
            for (const auto& pixel : images[i].image.pixels) CHECK(pixel.a == 255);
        }
        // 0x40 at alpha 0x80 over 255 is 159; over 0 it is 32.
        CHECK(reds(imageOf(generated.result, AuxImageKind::Roughness).image) == std::vector<u8>{159, 159, 255, 255, 159, 159, 255, 192});
        CHECK(reds(imageOf(generated.result, AuxImageKind::Metallic).image) == std::vector<u8>{32, 32, 0, 0, 32, 32, 0, 192});
        CHECK(reds(imageOf(generated.result, AuxImageKind::Ao).image) == reds(imageOf(generated.result, AuxImageKind::Roughness).image));
        for (const auto kind : {AuxImageKind::Roughness, AuxImageKind::Metallic, AuxImageKind::Ao})
            for (const auto& pixel : imageOf(generated.result, kind).image.pixels) CHECK((pixel.g == pixel.r && pixel.b == pixel.r));
        // Emission keeps the composite colour.
        const auto& emission = imageOf(generated.result, AuxImageKind::Emission).image;
        CHECK(emission.at(0, 0) == Color{32, 32, 32, 255});
        CHECK(emission.at(2, 0) == Color{0, 0, 0, 255});
        CHECK(emission.at(3, 1) == Color{192, 192, 192, 255});
    }
}

TEST_CASE("every material map paints its layer over its background", "[material-maps]") {
    // A covered pixel, a half-covered one and an uncovered one, for each kind
    // of the table: a direction kind takes a direction capture.
    const Color source{0x40, 0x80, 0xc0, 0xff}, half{0x40, 0x80, 0xc0, 0x80};
    for (u32 kind = static_cast<u32>(AuxImageKind::Roughness); kind <= kAuxImageKinds; ++kind) {
        const AuxImageKindInfo& info = *auxImageKindInfo(kind);
        INFO(info.name);
        const std::string capture = info.holds == AuxImageHolds::Direction ? "layer l(encoding=surface.normal)"
                                                                           : "layer l(alpha=surface.source_over)";
        const auto generated = produce(compileChecked("asset t{size 3x1 output " + std::string(info.name) + " m draw{" +
            capture + "{pixel(0,0,#4080c0) pixel(1,0,#4080c080)} m=l}}", false));
        REQUIRE(generated.result.images.size() == 1);
        const AuxImage& image = generated.result.images[0];
        CHECK(static_cast<u32>(image.kind) == kind);
        const auto published = [&](Color c) {
            return info.holds == AuxImageHolds::Value ? Color{c.r, c.r, c.r, 255} : Color{c.r, c.g, c.b, 255};
        };
        CHECK(image.image.at(0, 0) == published(source));
        CHECK(image.image.at(1, 0) == published(composePixel(info.background, half, CompositionMode::SourceOver)));
        CHECK(image.image.at(2, 0) == info.background);
    }
}

TEST_CASE("publication adds one image and changes neither the image nor the outputs", "[material-maps]") {
    const auto program = [](const std::string& kind) {
        return compileChecked("asset t{size 5x3 output " + kind + " x draw{layer l(alpha=surface.source_over){rect(1,1,2,1,#808080)} x=l}}", false);
    };
    const auto layer = produce(program("layer"));
    const auto emission = produce(program("emission"));
    CHECK(layer.result.images.empty());
    REQUIRE(emission.result.images.size() == 1);
    for (const std::string kind : {"roughness", "metallic", "ao"}) {
        const auto scalar = produce(program(kind));
        REQUIRE(scalar.result.images.size() == 1);
        CHECK(scalar.result.image.pixels == layer.result.image.pixels);
        CHECK(scalar.result.outputs.size() == layer.result.outputs.size());
    }
    // The main image and the outputs never change.
    CHECK(emission.result.image.pixels == layer.result.image.pixels);
}

TEST_CASE("an unassigned map is absent and a derived normal map comes first", "[material-maps]") {
    const auto bytes = compileChecked("asset t{size 3x3 output roughness r output emission e draw{rect(1,1,1,1,#fff)"
                                      "layer l(alpha=surface.source_over){pixel(0,0,#202020)} e=l}}", false);
    const auto plain = produce(bytes);
    REQUIRE(plain.result.images.size() == 1);
    CHECK(plain.result.images[0].kind == AuxImageKind::Emission);
    const auto derived = produce(bytes, 5, true);
    REQUIRE(derived.result.images.size() == 2);
    CHECK(derived.result.images[0].kind == AuxImageKind::Normal);
    CHECK(derived.result.images[0].source == AuxImageSource::Derived);
    CHECK(derived.result.images[1].kind == AuxImageKind::Emission);
    CHECK(derived.result.images[1].image.pixels == plain.result.images[0].image.pixels);
    CHECK(derived.result.image.pixels == plain.result.image.pixels);
}

TEST_CASE("a part's map is read in the caller's coordinates and only the root's is published", "[material-maps]") {
    const Sources sources{
        {"root.ips", "import piece from \"piece.ips\"\nasset t{size 6x4 output roughness r draw{"
                     "piece.draw(seed, at={1,1}, mirror_x=1) r=piece.outputs.gloss}}"},
        {"piece.ips", "asset piece{size 3x2 output roughness gloss output metallic shine draw{rect(0,0,3,2,#888)"
                      "layer g(alpha=surface.source_over){pixel(0,0,#101010)} gloss=g shine=g}}"}};
    for (const bool optimize : {false, true}) {
        const auto generated = produce(compileFiles(sources, optimize));
        REQUIRE(generated.result.images.size() == 1);
        const auto values = reds(generated.result.images[0].image);
        // The part's (0,0) lands at x = 1 + 2 after the mirror, y = 1.
        for (u32 i = 0; i < values.size(); ++i) CHECK(values[i] == (i == 1 * 6 + 3 ? 16 : 255));
    }
}

TEST_CASE("material map outputs have located diagnostics", "[material-maps]") {
    rejectSource("asset t{size 1x1 output roughness a output roughness b draw{}}", "an asset declares at most one roughness map");
    rejectSource("asset t{size 1x1 output metallic a output metallic b draw{}}", "an asset declares at most one metallic map");
    rejectSource("asset t{size 1x1 output ao a output ao b draw{}}", "an asset declares at most one ao map");
    rejectSource("asset t{size 1x1 output emission a output emission b draw{}}", "an asset declares at most one emission map");
    rejectSource("asset t{size 1x1 output list roughness a draw{}}", "resource exports cannot be lists");
    rejectSource("asset t{size 1x1 output metallic m draw{layer x{pixel(0,0,#fff)} m=mask.from(x)}}", "output 'm' expects layer, got mask");
    rejectSource("asset t{size 1x1 output roughness r output layer r draw{}}", "duplicate output 'r'");
    // The kinds stay ordinary names elsewhere, and one of each kind compiles.
    compileChecked("asset t{size 1x1 output roughness r output metallic m output ao a output emission e output normal n draw{"
                   "roughness=1 metallic=2.0 ao=roughness emission=metallic pixel(0,0,#fff)}}", false);
}

TEST_CASE("a direction layer written to a material map traps with the kind's name", "[material-maps]") {
    for (const std::string kind : {"roughness", "metallic", "ao", "emission"}) {
        const auto bytes = compileChecked("asset t{size 2x2 output " + kind +
            " x draw{layer n(encoding=surface.normal){pixel(0,0,color.normal(0.0,0.0,1.0))} x=n}}", false);
        CHECK(trapOf(bytes) == kind + " output needs a colour layer, not a direction layer");
    }
}

TEST_CASE("export records name one image kind on a layer and reject the rest", "[material-maps]") {
    const auto bytes = compileChecked("asset t{size 1x1 output mask region output layer plain output layer other draw{}}", false);
    const auto section = loadFile(bytes).layout.find(SectionId::ResourceExports)->offset + 4;
    // The u16 at offset 10 of a record is its image kind.
    const auto kinded = [&](u32 index, u16 kind, std::vector<u8> data) {
        const std::size_t at = section + index * 12 + 10;
        data[at] = static_cast<u8>(kind); data[at + 1] = static_cast<u8>(kind >> 8);
        return data;
    };
    for (u32 kind = 2; kind <= kAuxImageKinds; ++kind) {
        const auto image = static_cast<u16>(kind);
        const auto loaded = loadFile(kinded(1, image, bytes));
        CHECK(loaded.resourceExports[1].image == kind);
        CHECK_FALSE(loaded.resourceExports[1].normal());
        CHECK_THROWS_AS(loadFile(kinded(0, image, bytes)), FormatError); // a mask
        CHECK_THROWS_AS(loadFile(kinded(2, image, kinded(1, image, bytes))), FormatError);
        // Two kinds on two layers are fine.
        const auto pair = loadFile(kinded(2, static_cast<u16>(kind == kAuxImageKinds ? 2 : kind + 1), kinded(1, image, bytes)));
        CHECK(pair.resourceExports[2].image != pair.resourceExports[1].image);
    }
    for (const u16 kind : {static_cast<u16>(kAuxImageKinds + 1), u16{0x20}, u16{0x100}, u16{0x8000}, u16{0xffff}})
        CHECK_THROWS_AS(loadFile(kinded(1, kind, bytes)), FormatError);
}

TEST_CASE("material map sources survive formatting, tools, debug stripping and compression", "[material-maps]") {
    const std::string source = "asset t{size 4x4 output roughness gloss output ao shade output emission glow draw{"
        "rect(0,0,4,4,#556677)layer g(alpha=surface.source_over){rect(0,0,2,4,#303030)}"
        "layer e(alpha=surface.source_over){pixel(3,3,#ff8000)}gloss=g shade=g glow=e}}";
    const auto bytes = compileChecked(source, false);
    const auto expected = produce(bytes).result.images;
    REQUIRE(expected.size() == 3);
    const auto same = [&](const std::vector<u8>& data) {
        const auto images = produce(data).result.images;
        REQUIRE(images.size() == expected.size());
        for (std::size_t i = 0; i < images.size(); ++i) {
            CHECK(images[i].kind == expected[i].kind);
            CHECK(images[i].name == expected[i].name);
            CHECK(images[i].image.pixels == expected[i].image.pixels);
        }
    };
    same(compileChecked(source, true));

    auto program = ips::parse(source);
    const auto formatted = ips::formatProgram(program);
    CHECK(formatted.find("output roughness gloss") != std::string::npos);
    CHECK(formatted.find("output ao shade") != std::string::npos);
    CHECK(formatted.find("output emission glow") != std::string::npos);
    auto again = ips::parse(formatted);
    CHECK(ips::formatProgram(again) == formatted);
    same(compileChecked(formatted, false));

    const auto stripped = stripDebug(bytes);
    const auto text = disassemble(stripped);
    CHECK(text.find("export: roughness gloss root") != std::string::npos);
    CHECK(text.find("export: ao shade root") != std::string::npos);
    CHECK(text.find("export: emission glow root") != std::string::npos);
    const auto restored = assemble(text);
    CHECK(disassemble(restored) == text);
    same(restored);
    same(stripped);
    same(compressFile(bytes));
    CHECK_THROWS(assemble("meta: size=1x1\ntypes: layer\nexport: glossy a root\n"));
    CHECK_THROWS(assemble("meta: size=1x1\ntypes: mask\nexport: roughness a root\n"));
}

namespace {

GenerationResult produceWith(const std::vector<u8>& bytes, const std::map<std::string, f32>& inputs) {
    const auto file = loadFile(bytes); validate(file);
    GenerationInputs request; request.seed = 5;
    for (const auto& [name, value] : inputs) {
        UniformValue uniform; uniform.type = InputType::F32; uniform.f = value;
        request.uniforms.emplace(name, uniform);
    }
    VM vm(file, request); vm.run();
    return vm.takeResult();
}

// An independent reference of color.anisotropy (spec/material-maps.md):
// binary32 in the written order, maxNum/minNum for the clamp.
Color anisotropyColour(f32 x, f32 y, f32 strength) {
    const f32 d = x * x + y * y;
    if (!(d > 0.f) || !(d - d == 0.f)) return Color{128, 128, 0, 255};
    const f32 length = std::sqrt(d);
    const auto stored = [](f32 n) {
        const i32 b = static_cast<i32>(std::floor(std::fmin(128.f + 127.5f * std::fabs(n), 255.f)));
        return static_cast<u8>(n < 0.f ? 255 - b : b);
    };
    const f32 s = std::fmin(std::fmax(strength, 0.f), 1.f);
    const i32 b = static_cast<i32>(std::floor(s * 255.f + 0.5f));
    return Color{stored(x / length), stored(-(y / length)), static_cast<u8>(b), 255};
}

} // namespace

TEST_CASE("color.anisotropy stores a direction and a strength, folds constants and never traps", "[material-maps]") {
    const std::string dynamic = "asset t{size 1x1 input f32 x=1 input f32 y=0 input f32 s=1 output anisotropy a draw{"
        "layer n(encoding=surface.normal){pixel(0,0,color.anisotropy(x,y,s))}a=n}}";
    const auto infinity = std::numeric_limits<f32>::infinity(), nan = std::numeric_limits<f32>::quiet_NaN();
    const std::vector<std::array<f32, 3>> vectors{
        {1,0,1}, {-1,0,1}, {0,1,1}, {0,-1,1}, {1,1,0.5f}, {-0.6f,0.3f,0.75f}, {3,-4,0.2f}, {1e-20f,0,1}, {1e20f,1,1},
        {0,0,1}, {-0.f,0,0.5f}, {infinity,0,1}, {nan,0,1}, {1,0,-0.5f}, {1,0,1.5f}, {1,0,nan}, {1,0,infinity},
        {1,0,0.0019f}, {1,0,0.998f}, {7,-11,0.5f}};
    for (const bool optimize : {false, true}) {
        const auto bytes = compileChecked(dynamic, optimize);
        for (const auto& v : vectors) {
            CAPTURE(optimize, v[0], v[1], v[2]);
            const auto expected = anisotropyColour(v[0], v[1], v[2]);
            const auto result = produceWith(bytes, {{"x", v[0]}, {"y", v[1]}, {"s", v[2]}});
            REQUIRE(result.images.size() == 1);
            CHECK(result.images[0].kind == AuxImageKind::Anisotropy);
            CHECK(result.images[0].image.at(0, 0) == expected);
            CHECK(ips::anisotropyColorValue(v[0], v[1], v[2]).color == expected);
        }
    }
    // Hand-computed bytes: stored y is upward, strength in blue, no direction stores no stretch.
    CHECK(anisotropyColour(1, 0, 1) == Color{255, 128, 255, 255});
    CHECK(anisotropyColour(0, 1, 0.5f) == Color{128, 0, 128, 255});
    CHECK(anisotropyColour(0, 0, 1) == Color{128, 128, 0, 255});
    CHECK(anisotropyColour(1, 0, nan) == Color{255, 128, 0, 255});
    CHECK(ips::anisotropyColorValue(0, 0, 1).none);
    CHECK_FALSE(ips::anisotropyColorValue(1, 0, 1).none);

    // Constant arguments fold to one colour constant with the same bytes.
    for (const bool optimize : {false, true}) {
        const auto folded = compileChecked("asset t{size 1x1 const f32 tilt=-0.6 const color stored=color.anisotropy(1,1,1) "
            "output anisotropy a draw{layer n(encoding=surface.normal){pixel(0,0,color.anisotropy(tilt,0.3,0.75))}a=n}}", optimize);
        const auto text = disassemble(stripDebug(folded));
        CHECK(text.find("f32.sqrt") == std::string::npos);
        CHECK(produce(folded).result.images[0].image.at(0, 0) == anisotropyColour(-0.6f, 0.3f, 0.75f));
    }
    // Known arguments that cannot be stored are compile errors.
    rejectSource("asset t{size 1x1 draw{x=color.anisotropy(0,0,1)}}", "color.anisotropy needs a finite nonzero direction and a strength from 0 to 1");
    rejectSource("asset t{size 1x1 draw{x=color.anisotropy(1,0,1.5)}}", "color.anisotropy needs a finite nonzero direction and a strength from 0 to 1");
    rejectSource("asset t{size 1x1 draw{x=color.anisotropy(1,0,-0.1)}}", "color.anisotropy needs a finite nonzero direction and a strength from 0 to 1");
    rejectSource("asset t{size 1x1 const color c=color.anisotropy(0,0,1) draw{}}", "color.anisotropy needs a finite nonzero direction and a strength from 0 to 1");
}

TEST_CASE("an anisotropy map takes a direction layer and turns with its part", "[material-maps]") {
    const auto colour = compileChecked("asset t{size 2x2 output anisotropy a draw{layer c(alpha=surface.source_over){pixel(0,0,#fff)}a=c}}", false);
    CHECK(trapOf(colour) == "anisotropy output needs a direction layer");
    // A part's directions are re-oriented by its placement; the strength stays.
    const Sources sources{
        {"root.ips", "import piece from \"piece.ips\" asset t{size 4x2 output anisotropy a draw{"
                     "piece.draw(seed, at={0,0}, mirror_x=1) a=piece.outputs.s}}"},
        {"piece.ips", "asset piece{size 4x2 output anisotropy s draw{layer n(encoding=surface.normal){"
                      "pixel(0,0,color.anisotropy(1,0,0.5))}s=n}}"}};
    const auto mirrored = produce(compileFiles(sources));
    REQUIRE(mirrored.result.images.size() == 1);
    const Canvas& image = mirrored.result.images[0].image;
    // The pixel moves to the mirrored column; x is complemented, y and the strength are kept.
    CHECK(image.at(3, 0) == Color{0, 128, 128, 255});
    CHECK(image.at(0, 0) == Color{128, 128, 0, 255});
}
