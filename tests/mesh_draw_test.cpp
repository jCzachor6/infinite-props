#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "SourceCompilation.hpp"
#include "ipa.hpp"
#include "ipdis.hpp"
#include "iprop/VM.hpp"
#include "iprop/Validator.hpp"
#include "iprop/VmInternals.hpp"
#include "support/mesh_fixture.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <string_view>
#include <vector>

using namespace iprop;
using namespace mesh_test;
using Catch::Matchers::ContainsSubstring;

namespace {

// The cube net of the plan on a 32x32 atlas, one 8x8 block per face:
//        E
//    D   A   B   C
//        F
// face = A, hair = E + C, head = D + E + A + B + C, neck = F.
HostMesh cube(bool neck) {
    HostMesh host;
    host.quad({"head", "face"}, 8, 8, 16, 16);  // A
    host.quad({"head"}, 16, 8, 24, 16);         // B
    host.quad({"head", "hair"}, 24, 8, 32, 16); // C
    host.quad({"head"}, 0, 8, 8, 16);           // D
    host.quad({"head", "hair"}, 8, 0, 16, 8);   // E
    if (neck) host.quad({"neck"}, 8, 16, 16, 24); // F
    return host;
}

bool inBlock(u32 x, u32 y, u32 x0, u32 y0) { return x >= x0 && x < x0 + 8 && y >= y0 && y < y0 + 8; }

const Color kGrey{0x20, 0x20, 0x20, 255};
const Color kRed{255, 0, 0, 255};
const Color kGreen{0, 255, 0, 255};
const Color kBlue{0, 0, 255, 255};
const Color kYellow{255, 255, 0, 255};
const Color kWhite{255, 255, 255, 255};

const char* kCubeHeader = R"(enable mesh_regions
asset cube {
  size 32x32
  input mesh { region head; region face; region hair; region neck optional }
)";

} // namespace

TEST_CASE("the cube's regions paint their faces in draw order", "[mesh-stage3]") {
    const auto bytes = bytesOf({{"root.ips", std::string(kCubeHeader) + R"(
  draw { rect(0, 0, 32, 32, #202020) }
  draw(head) { rect(0, 0, 32, 32, #ff0000) }
  draw(face) { rect(0, 0, 16, 16, #00ff00) }
  draw(hair) { rect(0, 0, 32, 32, #0000ff) }
  draw(neck) { rect(0, 0, 32, 32, #ffff00) }
})"}});
    for (const bool neck : {false, true}) {
        INFO("neck supplied: " << neck);
        auto host = cube(neck);
        const auto input = host.input();
        const Canvas image = generate(bytes, &input);
        REQUIRE(image.width == 32);
        for (u32 y = 0; y < 32; ++y) {
            for (u32 x = 0; x < 32; ++x) {
                Color expected = kGrey;
                if (inBlock(x, y, 0, 8) || inBlock(x, y, 16, 8)) expected = kRed;           // D, B
                if (inBlock(x, y, 8, 0) || inBlock(x, y, 24, 8)) expected = kBlue;          // E, C: hair after head
                if (inBlock(x, y, 8, 8)) expected = x < 12 && y < 12 ? kGreen : kRed;        // A: the face's top-left quarter
                if (neck && inBlock(x, y, 8, 16)) expected = kYellow;                        // F only when supplied
                INFO(x << ", " << y);
                REQUIRE(image.at(x, y) == expected);
            }
        }
    }
}

TEST_CASE("draw blocks run in source order, the global draw included", "[mesh-stage3]") {
    auto host = cube(false);
    const auto input = host.input();
    const auto middle = generate(bytesOf({{"root.ips", std::string(kCubeHeader) + R"(
  draw(head) { rect(0, 0, 32, 32, #ff0000) }
  draw { rect(0, 0, 32, 32, #0000ff) }
  draw(face) { rect(0, 0, 32, 32, #00ff00) }
})"}}), &input);
    CHECK(middle.at(2, 10) == kBlue);   // D: head, then covered by the global draw
    CHECK(middle.at(10, 10) == kGreen); // A: the face comes last
    CHECK(middle.at(30, 30) == kBlue);

    // A region drawn again after another region: no grouping by region.
    const auto repeated = generate(bytesOf({{"root.ips", std::string(kCubeHeader) + R"(
  draw(face) { rect(0, 0, 32, 32, #00ff00) }
  draw(head) { rect(0, 0, 32, 32, #ff0000) }
  draw(face) { rect(0, 0, 16, 16, #ffffff) }
})"}}), &input);
    CHECK(repeated.at(9, 9) == kWhite);
    CHECK(repeated.at(14, 14) == kRed);
    CHECK(repeated.at(30, 30) == Color{});
}

TEST_CASE("a regional draw matches the same body drawn as a part through an identity mapping", "[mesh-stage3]") {
    const std::string body = R"({
    rect(2, 2, 10, 6, #336699)
    rect(6, 4, 8, 8, #ff000080)
    rect(0, 12, 16, 4, #00ff0040)
    line(1, 15, 15, 1, 2, #ffff00c0)
    layer glow(alpha = surface.source_over) { rect(3, 9, 6, 5, #ffffff80) }
    surface.paint(glow, blend = surface.source_over)
    weather(9, 40)
  })";
    const auto regional = bytesOf({{"root.ips", "enable mesh_regions\nasset t {\n  size 16x16\n"
                                                "  input mesh { region all }\n  draw(all) " + body + "\n}\n"}});
    const auto part = bytesOf({{"root.ips", "import body from \"body.ips\"\n"
                                            "asset t { size 16x16 draw { body.draw(seed, at = {0, 0}) } }\n"},
                               {"body.ips", "asset body {\n  size 16x16\n  draw " + body + "\n}\n"}});
    for (const u32 side : {0u, 16u, 32u, 48u}) {
        INFO("host size " << side);
        HostMesh host;
        host.side = 16.f;
        host.quad({"all"}, 0, 0, 16, 16);
        const auto input = host.input();
        const Canvas mapped = generate(regional, &input, 7, side);
        const Canvas drawn = generate(part, nullptr, 7, side);
        REQUIRE(mapped.width == drawn.width);
        CHECK(mapped.pixels == drawn.pixels);
    }
}

TEST_CASE("a sized regional canvas is its own coordinate space", "[mesh-stage3]") {
    // Without a size the canvas follows the image in asset units; with one it
    // spans its own pixels at scale 1, whatever the image's size.
    const auto bytes = bytesOf({{"root.ips", R"(enable mesh_regions
asset t {
  size 4x4
  input mesh { region big; region small }
  draw(big) { rect(0, 0, 1, 1, #ffffff) }
  draw(small, width = 2, height = 8) { rect(0, 0, 1, 4, #ff0000) }
})"}});
    for (const u32 side : {32u, 64u}) {
        INFO("atlas " << side);
        HostMesh host;
        host.side = static_cast<float>(side);
        const float half = static_cast<float>(side) / 2.f;
        host.quad({"big"}, 0, 0, half, half);
        host.quad({"small"}, half, half, static_cast<float>(side), static_cast<float>(side));
        const auto input = host.input();
        const Canvas image = generate(bytes, &input, 1, side);
        const u32 q = side / 8; // a quarter of a region's side
        // big: one asset unit of four is a quarter of the canvas, so a quarter of the region.
        CHECK(image.at(q - 1, q - 1) == kWhite);
        CHECK(image.at(q, q) == Color{});
        // small: the left half of a 2x8 canvas's top half, stretched over the region.
        const u32 s0 = side / 2;
        CHECK(image.at(s0, s0) == kRed);
        CHECK(image.at(s0 + q / 2, s0 + q) == kRed);
        CHECK(image.at(side - 1, s0) == Color{});
        CHECK(image.at(s0, side - 1) == Color{});
    }
}

TEST_CASE("a regional draw reads only its own canvas", "[mesh-stage3]") {
    // weather and blending read the canvas they draw on: a regional canvas
    // starts empty, so the image's grey base is out of their reach.
    const auto bytes = bytesOf({{"root.ips", R"(enable mesh_regions
asset t {
  size 8x8
  input mesh { region all }
  draw { rect(0, 0, 8, 8, #808080) }
  draw(all) { weather(3, 100) rect(0, 0, 8, 8, #ff000080) }
})"}});
    HostMesh host;
    host.side = 8.f;
    host.quad({"all"}, 0, 0, 8, 8);
    const auto input = host.input();
    const Canvas image = generate(bytes, &input);
    for (const Color pixel : image.pixels) CHECK(pixel == (Color{0x80, 0x80, 0x80, 255}));
    const auto direct = generate(bytesOf({{"root.ips",
        "asset t { size 8x8 draw { rect(0, 0, 8, 8, #808080) weather(3, 100) rect(0, 0, 8, 8, #ff000080) } }"}}), nullptr);
    CHECK(direct.pixels != image.pixels);
}

TEST_CASE("missing, empty and unknown regions follow the contract", "[mesh-stage3]") {
    const auto bytes = bytesOf({{"root.ips", std::string(kCubeHeader) + R"(
  draw(head) { rect(0, 0, 32, 32, #ff0000) }
  draw(neck) { rect(0, 0, 32, 32, #ffff00) }
})"}});
    const auto fails = [&](HostMesh host, std::string_view message) {
        const auto input = host.input();
        try {
            (void)generate(bytes, &input);
            FAIL("generation was accepted");
        } catch (const Trap& error) {
            CHECK(std::string(error.what()).find(message) != std::string::npos);
            CHECK(error.reason == ErrorReason::InvalidArgument);
            CHECK(error.stage == ErrorStage::Arguments);
        }
    };
    HostMesh noHair = cube(false);
    noHair.members.erase("hair");
    fails(noHair, "mesh region 'hair' is required but was not supplied");
    HostMesh emptyHair = cube(false);
    emptyHair.members["hair"].clear();
    fails(emptyHair, "mesh region 'hair' is required but has no triangles");
    CHECK_THROWS_WITH(generate(bytes, nullptr), ContainsSubstring("is required but was not supplied"));

    // An empty optional region skips its draws; extra host regions are ignored.
    HostMesh emptyNeck = cube(false);
    emptyNeck.empty("neck");
    emptyNeck.quad({"tail"}, 0, 24, 8, 32);
    const auto input = emptyNeck.input();
    const Canvas image = generate(bytes, &input);
    CHECK(image.at(10, 18) == Color{});
    CHECK(image.at(2, 26) == Color{});
    CHECK(image.at(10, 10) == kRed);

    // A mesh for a program without a contract, and an overlap across regions.
    const auto plain = bytesOf({{"root.ips", "asset t { size 32x32 draw {} }"}});
    auto host = cube(false);
    const auto cubeInput = host.input();
    CHECK_THROWS_WITH(generate(plain, &cubeInput), ContainsSubstring("does not enable mesh_regions"));
    // Overlaps count among drawn regions: head and neck are drawn, hair is not.
    HostMesh overlap = cube(false);
    overlap.quad({"neck"}, 0, 8, 8, 16); // over D, which head already holds
    fails(overlap, "cover the same atlas texel");
    HostMesh undrawn = cube(false);
    undrawn.quad({"hair"}, 0, 8, 8, 16);
    const auto undrawnInput = undrawn.input();
    CHECK(generate(bytes, &undrawnInput).at(2, 10) == kRed);
}

TEST_CASE("each regional draw keeps its own stream", "[mesh-stage3]") {
    const auto bytes = bytesOf({{"root.ips", std::string(kCubeHeader) + R"(
  draw { for i in 0..40 { rect(0 to 31, 0 to 31, 1, 1, #808080) } }
  draw(neck) { for i in 0..40 { rect(0 to 31, 0 to 31, 1, 1, #ffff00) } }
  draw(head) { for i in 0..40 { rect(0 to 31, 0 to 31, 1, 1, #ff0000) } }
  draw(face) { for i in 0..40 { rect(0 to 31, 0 to 31, 1, 1, #00ff00) } }
  draw(face) { for i in 0..40 { rect(0 to 31, 0 to 31, 1, 1, #0000ff) } }
})"}});
    auto withNeck = cube(true);
    auto withoutNeck = cube(false);
    const auto a = withNeck.input();
    const auto b = withoutNeck.input();
    const Canvas full = generate(bytes, &a);
    const Canvas skipped = generate(bytes, &b);
    // Skipping the optional neck changes only the neck's texels.
    for (u32 y = 0; y < 32; ++y)
        for (u32 x = 0; x < 32; ++x)
            if (!inBlock(x, y, 8, 16)) REQUIRE(full.at(x, y) == skipped.at(x, y));

    // Listing the triangles in another order paints the same image.
    HostMesh reversed = cube(true);
    for (auto& [name, triangles] : reversed.members) std::reverse(triangles.begin(), triangles.end());
    const auto c = reversed.input();
    CHECK(generate(bytes, &c).pixels == full.pixels);
    CHECK(generate(bytes, &a).pixels == full.pixels);
    CHECK(generate(bytes, &a, 8).pixels != full.pixels);
    // The two face draws do not repeat each other's points.
    CHECK(detail::regionalStream(7, "face", 0) != detail::regionalStream(7, "face", 1));
}

TEST_CASE("regional streams are pinned", "[mesh-stage3]") {
    // hash32(hash32(seed ^ hash32(fnv1a32("iprop.mesh.draw/region/v1") ^ fnv1a32(region)))
    //        ^ hash32(fnv1a32("iprop.seed.fork/index/v1") ^ ordinal))
    CHECK(detail::regionalStream(0, "face", 0) == 0xb96e56afu);
    CHECK(detail::regionalStream(0, "face", 1) == 0xea8fc160u);
    CHECK(detail::regionalStream(7, "face", 0) == 0x516c53adu);
    CHECK(detail::regionalStream(7, "nose", 0) == 0x4631f2e7u);
    CHECK(detail::regionalStream(7, "", 0) == 0x48464d25u);
}

TEST_CASE("regional draws see the inputs and the generation's initial seed", "[mesh-stage3]") {
    const auto bytes = bytesOf({{"root.ips", R"(enable mesh_regions
asset t {
  size 8x8
  input color tone = #ff0000
  input mesh { region all }
  draw { if (int(seed.initial()) == 7) { pixel(0, 0, tone) } }
  draw(all, width = 8, height = 8) { if (int(seed.initial()) == 7) { rect(1, 0, 7, 8, tone) } }
})"}});
    HostMesh host;
    host.side = 8.f;
    host.quad({"all"}, 0, 0, 8, 8);
    const auto input = host.input();
    UniformValue blue;
    blue.type = InputType::Color;
    blue.color = Color{0, 0, 255, 255};
    const Canvas image = generate(bytes, &input, 7, 0, {{"tone", blue}});
    CHECK(image.at(0, 0) == kBlue);
    CHECK(image.at(5, 5) == kBlue);
    CHECK(generate(bytes, &input, 8).at(5, 5) == Color{});
}

TEST_CASE("regional draws cannot write outputs or live in parts", "[mesh-stage3]") {
    const char* head = "enable mesh_regions\nasset t {\n  size 4x4\n  input mesh { region face }\n";
    rejected({{"root.ips", std::string(head) + "  output point spot\n  draw {}\n  draw(face) { spot = {1, 1} }\n}"}},
             "a regional draw cannot write outputs: 'draw(face)' writes 'spot'");
    rejected({{"root.ips", std::string(head) + R"(  output list rect boxes
  draw {}
  mark() { boxes = {0, 0, 1, 1} }
  draw(face) { mark() }
})"}}, "'mark' writes 'boxes'");
    rejected({{"root.ips", std::string("import tag from \"tag.ips\"\n") + head + R"(  draw {}
  draw(face) { tag.draw(seed, at = {0, 0}) }
})"}, {"tag.ips", "asset tag { size 2x2 output point spot draw { spot = {1, 1} } }"}},
             "'tag.draw' writes 'tag.spot'");
    rejected({{"root.ips", std::string(head) + "  output mask cut\n  draw {}\n"
                           "  draw(face) { layer m { rect(0, 0, 1, 1, #ffffff) } cut = mask.from(m) }\n}"}},
             "writes 'cut'");
    // Writing from the global draw stays allowed.
    bytesOf({{"root.ips", std::string(head) + "  output point spot\n  draw { spot = {1, 1} }\n  draw(face) {}\n}"}});
}

TEST_CASE("validation checks the regional draw functions", "[mesh-stage3]") {
    const auto write = [](std::vector<u8>& bytes, std::size_t at, u32 value) {
        for (int i = 0; i < 4; ++i) bytes[at + i] = static_cast<u8>(value >> (8 * i));
    };
    const auto fails = [&](const std::vector<u8>& clean, std::size_t at, u32 value, std::string_view message) {
        auto bytes = clean;
        write(bytes, at, value);
        try {
            const auto broken = loadFile(bytes);
            validate(broken);
            FAIL("validation accepted " << message);
        } catch (const FormatError& error) {
            CHECK(std::string(error.what()).find(message) != std::string::npos);
        }
    };
    const auto expanded = [](const std::vector<u8>& bytes, std::size_t& mesh) {
        const auto file = loadFile(bytes);
        validate(file);
        const auto* section = file.layout.find(SectionId::Mesh);
        REQUIRE(section);
        mesh = section->offset;
        return std::vector<u8>(file.bytes().begin(), file.bytes().end());
    };

    // Functions: draw 0, h 1, draw(face) 2, draw(face)#1 3. The record: path,
    // region count, draw count, entry position, one region (8 bytes), then
    // draws of region, width, height, function.
    std::size_t mesh = 0;
    const auto clean = expanded(bytesOf({{"root.ips", R"(enable mesh_regions
asset t {
  size 4x4
  input f32 k = 1.0
  input mesh { region face }
  draw(face) {}
  draw(face) {}
  draw {}
  h(x: i32, y: i32) -> i32 { return x + y }
})"}}), mesh);
    const std::size_t first = mesh + 24 + 8 + 12;
    const std::size_t second = first + 16;
    fails(clean, first, 0, "outside the function table or is the entry");
    fails(clean, first, 99, "outside the function table or is the entry");
    fails(clean, first, 1, "signature differs from the entry");
    fails(clean, second, 2, "two mesh draws name one function");
    fails(clean, mesh + 20, 3, "entry position exceeds the draw count");
    fails(clean, mesh + 12, 0, "a mesh asset record declares no region");

    std::size_t partMesh = 0;
    const auto withPart = expanded(bytesOf({{"root.ips", R"(enable mesh_regions
import p from "p.ips"
asset t { size 4x4 input mesh { region face } draw(face) {} draw { p.draw(seed, at = {0, 0}) } }
)"}, {"p.ips", "asset p { size 4x4 draw {} }"}}), partMesh);
    const auto loaded = loadFile(withPart);
    fails(withPart, partMesh + 24 + 8 + 12, loaded.code.parts.at(0).functionIndex, "a part's function");

    std::size_t partOnly = 0;
    const auto partRecord = expanded(bytesOf({{"root.ips", R"(import p from "p.ips"
asset t { size 4x4 draw { p.draw(seed, at = {0, 0}) } }
)"}, {"p.ips", "enable mesh_regions\nasset p { size 4x4 input mesh { region face } draw {} }"}}), partOnly);
    fails(partRecord, partOnly + 16, 1, "only the root asset has regional draws");
}

TEST_CASE("the mesh section survives disassembly and assembly", "[mesh-stage3]") {
    // The part's alias is `root`: its record must not read back as the root's.
    const auto bytes = bytesOf({{"root.ips", std::string("import root from \"tag.ips\"\n") + kCubeHeader + R"(
  draw(head) { rect(0, 0, 32, 32, #ff0000) }
  draw { rect(0, 0, 32, 32, #202020) root.draw(seed, at = {0, 0}) }
  draw(face, width = 4, height = 4) { rect(0, 0, 2, 2, #00ff00) }
  draw(face) { rect(0, 0, 8, 8, shade()) }
  shade() -> color { return #0000ff }
})"}, {"tag.ips", "enable mesh_regions\nasset tag { size 2x2 input mesh { region mark optional } draw { pixel(0, 0, #ffffff) } }"}});
    const auto text = disassemble(bytes);
    INFO(text);
    CHECK(text.find("mesh: draw face 4 4 ") != std::string::npos);
    CHECK(text.find("mesh: asset - ") != std::string::npos);
    CHECK(text.find("mesh: asset root ") != std::string::npos);
    const auto restored = assemble(text);
    CHECK(disassemble(restored) == text);

    const auto original = loadFile(bytes);
    const auto reassembled = loadFile(restored);
    validate(reassembled);
    const auto& before = readMeshContract(original);
    const auto& after = readMeshContract(reassembled);
    REQUIRE(after.present);
    REQUIRE(after.assets.size() == before.assets.size());
    for (std::size_t a = 0; a < before.assets.size(); ++a) {
        CHECK(after.assets[a].path == before.assets[a].path);
        CHECK(after.assets[a].entryPosition == before.assets[a].entryPosition);
        REQUIRE(after.assets[a].regions.size() == before.assets[a].regions.size());
        for (std::size_t r = 0; r < before.assets[a].regions.size(); ++r) {
            CHECK(after.assets[a].regions[r].name == before.assets[a].regions[r].name);
            CHECK(after.assets[a].regions[r].optional == before.assets[a].regions[r].optional);
        }
        REQUIRE(after.assets[a].draws.size() == before.assets[a].draws.size());
        for (std::size_t d = 0; d < before.assets[a].draws.size(); ++d) {
            CHECK(after.assets[a].draws[d].region == before.assets[a].draws[d].region);
            CHECK(after.assets[a].draws[d].width == before.assets[a].draws[d].width);
            CHECK(after.assets[a].draws[d].height == before.assets[a].draws[d].height);
            CHECK(reassembled.code.functions[after.assets[a].draws[d].function].code.size() ==
                  original.code.functions[before.assets[a].draws[d].function].code.size());
        }
    }
    auto host = cube(false);
    const auto input = host.input();
    CHECK(generate(restored, &input).pixels == generate(bytes, &input).pixels);
}

TEST_CASE("a stated blend composites a region's samples into the image", "[mesh-stage3]") {
    // The canvas holds a translucent colour in a source-over layer; the blend
    // decides what the image keeps of it. The quad maps texel centres to
    // canvas pixel centres, so a sample is a canvas pixel.
    const std::string paint = R"(
    layer veil(alpha = surface.source_over) {
      rect(0, 0, 16, 16, #a9755619)
      rect(4, 4, 8, 8, #ff000080)
      line(1, 15, 15, 1, 2, #ffff00c0)
    }
    surface.paint(veil, blend = surface.source_over)
)";
    const auto regional = [&](const std::string& arguments, const std::string& base) {
        return bytesOf({{"root.ips", "enable mesh_regions\nasset t {\n  size 16x16\n  input mesh { region all }\n"
                                     "  draw { " + base + " }\n  draw(all" + arguments + ") {" + paint + "}\n}\n"}});
    };
    const auto plain = [&](const std::string& base) {
        return bytesOf({{"root.ips", "asset t {\n  size 16x16\n  draw { " + base + paint + "}\n}\n"}});
    };
    HostMesh host;
    host.side = 16.f;
    host.quad({"all"}, 0, 0, 16, 16);
    const auto input = host.input();
    for (const std::string base : {"", "rect(0, 0, 16, 8, #204060) rect(8, 0, 8, 16, #ffffff40)"}) {
        const auto drawn = plain(base);
        const auto over = regional(", blend = surface.source_over", base);
        const auto legacy = regional(", blend = surface.legacy", base);
        const auto unstated = regional("", base);
        for (const u32 side : {0u, 16u, 32u, 48u}) {
            INFO("base '" << base << "', host size " << side);
            const Canvas reference = generate(drawn, nullptr, 7, side);
            const Canvas image = generate(over, &input, 7, side);
            REQUIRE(image.width == reference.width);
            CHECK(image.pixels == reference.pixels);
            const Canvas today = generate(unstated, &input, 7, side);
            CHECK(generate(legacy, &input, 7, side).pixels == today.pixels);
            CHECK(today.pixels != image.pixels);
        }
        // A canvas of a stated size: one unit is one pixel, as in the asset at its own size.
        CHECK(generate(regional(", width = 16, height = 16, blend = surface.source_over", base), &input).pixels ==
              generate(drawn, nullptr).pixels);
        CHECK(generate(regional(", blend = surface.legacy, height = 16, width = 16", base), &input).pixels ==
              generate(regional(", width = 16, height = 16", base), &input).pixels);
    }
    // Over the empty image source-over stores the sample; the image's own
    // mode keeps the image's alpha, which is none.
    CHECK(generate(regional(", blend = surface.source_over", ""), &input).at(0, 0) == (Color{169, 117, 86, 25}));
    CHECK(generate(regional(", blend = surface.legacy", ""), &input).at(0, 0) == (Color{16, 11, 8, 0}));
    CHECK(generate(regional("", ""), &input).at(0, 0) == (Color{16, 11, 8, 0}));
    CHECK(generate(regional(", blend = surface.source_over", ""), &input).at(5, 5) ==
          composePixel(Color{169, 117, 86, 25}, Color{255, 0, 0, 128}, CompositionMode::SourceOver));
}

TEST_CASE("a draw's blend does not change its canvas or the maps it assigns", "[mesh-stage3]") {
    // The canvas composes as the image does: a translucent rect over it keeps
    // no alpha, so its samples are transparent whatever the blend, and a
    // normal map is painted alike.
    const auto program = [](const std::string& arguments) {
        return bytesOf({{"root.ips", "enable mesh_regions\nasset t {\n  size 8x8\n  input mesh { region all }\n"
                                     "  output normal relief\n  draw(all" + arguments + R"() {
    rect(0, 0, 8, 8, #ff000080)
    rect(2, 2, 4, 4, #00ff00)
    layer bump(encoding = surface.normal) { rect(1, 1, 6, 6, #cca6e6) }
    relief = bump
  }
})"}});
    };
    HostMesh host;
    host.side = 8.f;
    host.quad({"all"}, 0, 0, 8, 8);
    const auto input = host.input();
    const auto stated = generateAll(program(", blend = surface.source_over"), &input);
    const auto unstated = generateAll(program(""), &input);
    CHECK(stated.image.at(0, 0) == Color{});
    CHECK(stated.image.at(3, 3) == (Color{0, 255, 0, 255}));
    CHECK(stated.image.pixels == unstated.image.pixels);
    const AuxImage* normal = imageOf(stated, AuxImageKind::Normal);
    REQUIRE(normal);
    CHECK(normal->image.at(3, 3) == (Color{204, 166, 230, 255}));
    CHECK(normal->image.pixels == imageOf(unstated, AuxImageKind::Normal)->image.pixels);
}

TEST_CASE("a source-over blend is a fifth value of every draw record, under its own capability", "[mesh-stage3]") {
    const auto source = [](const std::string& first, const std::string& second) {
        return bytesOf({{"root.ips", "enable mesh_regions\nasset t {\n  size 4x4\n  input mesh { region face }\n"
                                     "  draw(face" + first + ") { rect(0, 0, 4, 4, #ff0000) }\n"
                                     "  draw(face, width = 2, height = 2" + second + ") { pixel(0, 0, #00ff00) }\n}\n"}});
    };
    const auto expanded = [](const std::vector<u8>& bytes, std::size_t& mesh, std::size_t& size) {
        const auto file = loadFile(bytes);
        validate(file);
        const auto* section = file.layout.find(SectionId::Mesh);
        REQUIRE(section);
        mesh = section->offset;
        size = section->size;
        return std::vector<u8>(file.bytes().begin(), file.bytes().end());
    };
    const auto write = [](std::vector<u8> bytes, std::size_t at, u32 value) {
        for (int i = 0; i < 4; ++i) bytes[at + i] = static_cast<u8>(value >> (8 * i));
        return bytes;
    };
    const auto fails = [](const std::vector<u8>& bytes, std::string_view message) {
        try {
            const auto broken = loadFile(bytes);
            validate(broken);
            FAIL("validation accepted " << message);
        } catch (const FormatError& error) {
            INFO(error.what());
            CHECK(std::string(error.what()).find(message) != std::string::npos);
        }
    };
    HostMesh host;
    host.side = 4.f;
    host.quad({"face"}, 0, 0, 4, 4);
    const auto input = host.input();

    // No blend: capability 1 and records of four values.
    std::size_t plainMesh = 0, plainSize = 0;
    const auto plain = expanded(source("", ""), plainMesh, plainSize);
    CHECK(plainSize == 8 + 16 + 8 + 2 * 16);
    const auto plainText = disassemble(plain);
    CHECK(plainText.find("mesh: 1\n") != std::string::npos);
    CHECK(plainText.find("mesh: draw face 2 2 draw(face)#1\n") != std::string::npos);
    CHECK(disassemble(assemble(plainText)) == plainText);

    // One source-over blend widens both records; 0 is a draw without one.
    std::size_t mesh = 0, size = 0;
    const auto blended = expanded(source("", ", blend = surface.source_over"), mesh, size);
    CHECK(size == 8 + 16 + 8 + 2 * 20);
    const std::size_t first = mesh + 8 + 16 + 8;
    const auto word = [&](std::size_t at) {
        return u32(blended[at]) | (u32(blended[at + 1]) << 8) | (u32(blended[at + 2]) << 16) | (u32(blended[at + 3]) << 24);
    };
    CHECK(word(mesh) == kMeshRegionBlendCapability);
    CHECK(word(first + 16) == 0);
    CHECK(word(first + 36) == 2);
    const auto loaded = loadFile(blended);
    CHECK(readMeshContract(loaded).assets.at(0).draws.at(0).blend == CompositionMode::Inherited);
    CHECK(readMeshContract(loaded).assets.at(0).draws.at(1).blend == CompositionMode::SourceOver);

    const auto text = disassemble(blended);
    INFO(text);
    CHECK(text.find("mesh: 2\n") != std::string::npos);
    CHECK(text.find("mesh: draw face 0 0 draw(face) 0\n") != std::string::npos);
    CHECK(text.find("mesh: draw face 2 2 draw(face)#1 2\n") != std::string::npos);
    const auto restored = assemble(text);
    CHECK(disassemble(restored) == text);
    validate(loadFile(restored));
    CHECK(generate(restored, &input).pixels == generate(blended, &input).pixels);

    // surface.legacy is the image's own mode: the bytes of a draw without a blend.
    CHECK(source(", blend = surface.legacy", ", blend = surface.legacy") == source("", ""));
    CHECK(source(", blend = surface.legacy,", "") == source("", ""));
    CHECK(source("", ", blend = surface.legacy") == source("", ""));
    CHECK(source(", blend = surface.legacy", ", blend = surface.source_over") == source("", ", blend = surface.source_over"));

    for (const u32 value : {1u, 3u, 0xffffffffu}) {
        fails(write(blended, first + 16, value), "mesh draw blend must be 0 or 2");
        fails(write(blended, first + 36, value), "mesh draw blend must be 0 or 2");
    }
    // Each capability fixes the record's size: read as the other, the section does not fit.
    fails(write(blended, mesh, kMeshRegionsCapability), "mesh");
    fails(write(plain, plainMesh, kMeshRegionBlendCapability), "mesh region or draw count exceeds the section");
    // One record, read as four values, leaves its blend behind.
    std::size_t oneMesh = 0, oneSize = 0;
    const auto one = expanded(bytesOf({{"root.ips", "enable mesh_regions\nasset t { size 4x4 input mesh { region face } "
                                                    "draw(face, blend = surface.source_over) {} }"}}), oneMesh, oneSize);
    fails(write(one, oneMesh, kMeshRegionsCapability), "trailing bytes in mesh section");

    // IPA: the capability line decides whether a draw line has a blend.
    const auto line = [](std::string textOf, const std::string& from, const std::string& to) {
        const auto at = textOf.find(from);
        REQUIRE(at != std::string::npos);
        return textOf.replace(at, from.size(), to);
    };
    CHECK_THROWS_WITH(assemble(line(text, "mesh: 2\n", "mesh: 1\n")), ContainsSubstring("exactly under mesh capability 2"));
    CHECK_THROWS_WITH(assemble(line(plainText, "mesh: 1\n", "mesh: 2\n")), ContainsSubstring("exactly under mesh capability 2"));
    CHECK_THROWS_WITH(assemble(line(text, "draw(face)#1 2\n", "draw(face)#1 source_over\n")), ContainsSubstring("bad mesh declaration"));
    for (const char* value : {"1", "7"})
        CHECK_THROWS_WITH(assemble(line(text, "draw(face)#1 2\n", std::string("draw(face)#1 ") + value + "\n")),
                          ContainsSubstring("mesh draw blend must be 0 or 2"));
}

TEST_CASE("a regional draw paints maps as draw does through an identity mapping", "[mesh-stage4]") {
    const std::string declarations = "  output roughness rough\n  output emission glow\n  output metallic metal\n";
    const std::string body = R"({
    layer r(alpha = surface.source_over) { rect(0, 0, 16, 16, #c0c0c0) rect(4, 4, 6, 6, #20202080) }
    rough = r
    layer g(alpha = surface.source_over) { rect(2, 10, 8, 4, #ff800080) }
    glow = g
    layer m(alpha = surface.source_over) { rect(8, 0, 8, 16, #ffffff) line(0, 15, 15, 0, 1, #80808080) }
    metal = m
  })";
    const auto regional = bytesOf({{"root.ips", "enable mesh_regions\nasset t {\n  size 16x16\n" + declarations +
                                                    "  input mesh { region all }\n  draw(all) " + body + "\n}\n"}});
    const auto global = bytesOf({{"root.ips", "asset t {\n  size 16x16\n" + declarations + "  draw " + body + "\n}\n"}});
    HostMesh host;
    host.side = 16.f;
    host.quad({"all"}, 0, 0, 16, 16);
    const auto input = host.input();
    // At the asset's size and scaled up by a size override.
    for (const u32 size : {0u, 32u, 24u}) {
        INFO("size " << size);
        const auto mapped = generateAll(regional, &input, 7, size);
        const auto drawn = generateAll(global, nullptr, 7, size);
        REQUIRE(mapped.images.size() == 3);
        REQUIRE(drawn.images.size() == 3);
        CHECK(mapped.image.pixels == drawn.image.pixels);
        for (std::size_t i = 0; i < drawn.images.size(); ++i) {
            INFO("image " << i);
            CHECK(mapped.images[i].kind == drawn.images[i].kind);
            CHECK(mapped.images[i].name == drawn.images[i].name);
            CHECK(mapped.images[i].image.width == drawn.images[i].image.width);
            CHECK(mapped.images[i].image.pixels == drawn.images[i].image.pixels);
        }
    }
}

TEST_CASE("a regional map assignment changes only its region, in draw order", "[mesh-stage4]") {
    const auto bytes = bytesOf({{"root.ips", R"(enable mesh_regions
asset cube {
  size 32x32
  output roughness rough
  output metallic metal
  output ao occlusion
  input mesh { region head; region face; region neck optional }
  draw(head) { layer a(alpha = surface.source_over) { rect(0, 0, 32, 32, #404040) } rough = a }
  draw { layer b(alpha = surface.source_over) { rect(0, 0, 32, 32, #c0c0c0) } rough = b }
  draw(face) {
    layer c(alpha = surface.source_over) { rect(0, 0, 32, 32, #202020) }
    rough = c
    layer m(alpha = surface.source_over) { rect(0, 0, 16, 16, #ffffff) }
    metal = m
  }
  draw(neck) { layer d(alpha = surface.source_over) { rect(0, 0, 32, 32, #ffffff) } rough = d }
})"}});
    auto host = cube(false);
    host.members.erase("hair");
    const auto input = host.input();
    const auto result = generateAll(bytes, &input);
    CHECK(imageOf(result, AuxImageKind::Ao) == nullptr); // declared, never assigned
    const auto* rough = imageOf(result, AuxImageKind::Roughness);
    const auto* metal = imageOf(result, AuxImageKind::Metallic);
    REQUIRE(rough);
    REQUIRE(metal);
    const auto value = [](u8 v) { return Color{v, v, v, 255}; };
    CHECK(rough->image.at(2, 10) == value(0xc0));  // D: the global draw replaced head's 0x40
    CHECK(rough->image.at(10, 10) == value(0x20)); // A: the face drew over it
    CHECK(rough->image.at(10, 18) == value(0xc0)); // F: the neck was skipped
    CHECK(rough->image.at(30, 30) == value(0xc0));
    CHECK(metal->image.at(9, 9) == value(255));   // the face's top-left quarter
    CHECK(metal->image.at(14, 14) == value(0));   // the rest of A keeps the background
    CHECK(metal->image.at(2, 10) == value(0));
}

TEST_CASE("regional draws write every map but no other root layer, and parts keep their own maps", "[mesh-stage4]") {
    const char* head = "enable mesh_regions\nasset t {\n  size 4x4\n  input mesh { region face }\n";
    HostMesh host;
    host.side = 4.f;
    host.quad({"face"}, 0, 0, 4, 4);
    const auto input = host.input();
    // Direction maps compile and run like the others.
    const auto directions = generateAll(bytesOf({{"root.ips", std::string(head) + R"(  output normal bump
  output anisotropy grain
  draw {}
  draw(face) {
    layer n(encoding = surface.normal) { rect(0, 0, 4, 4, #cca6e6) }
    bump = n
    grain = n
  }
})"}}), &input);
    REQUIRE(imageOf(directions, AuxImageKind::Normal));
    REQUIRE(imageOf(directions, AuxImageKind::Anisotropy));
    CHECK(imageOf(directions, AuxImageKind::Normal)->image.at(1, 2) == (Color{204, 166, 230, 255}));
    CHECK(imageOf(directions, AuxImageKind::Anisotropy)->image.at(3, 0) == (Color{204, 166, 230, 255}));
    rejected({{"root.ips", std::string(head) + R"(  output layer plain
  draw {}
  draw(face) { layer l { rect(0, 0, 1, 1, #ffffff) } plain = l }
})"}}, "writes 'plain'");
    // A part's own map stays inside the regional draw that calls the part.
    const auto bytes = bytesOf({{"root.ips", std::string("import tile from \"tile.ips\"\n") + head + R"(  output roughness rough
  draw {}
  draw(face, width = 4, height = 4) {
    tile.draw(seed, at = {0, 0})
    rough = tile.outputs.finish
  }
})"}, {"tile.ips", R"(asset tile {
  size 4x4
  output roughness finish
  draw { layer f(alpha = surface.source_over) { rect(0, 0, 4, 4, #303030) } finish = f }
})"}});
    const auto result = generateAll(bytes, &input);
    const auto* rough = imageOf(result, AuxImageKind::Roughness);
    REQUIRE(rough);
    CHECK(rough->image.at(1, 1) == (Color{0x30, 0x30, 0x30, 255}));
}

TEST_CASE("the maps regional draws paint are not generation data", "[mesh-stage4]") {
    // Each 2048 x 2048 surface is 16 MiB of the 64 MiB cap. The surface a
    // regional draw paints a map on is root storage, like the image and the
    // draw's canvas: only the layers a draw captures are generation data.
    HostMesh host;
    host.side = 64.f;
    host.quad({"all"}, 0, 0, 64, 64);
    const auto input = host.input();
    const auto repainted = generateAll(bytesOf({{"root.ips", R"(enable mesh_regions
asset t {
  size 64x64
  output roughness rough
  output metallic metal
  input mesh { region all }
  draw { layer a(alpha = surface.source_over) { rect(0, 0, 64, 64, #404040) } rough = a }
  draw(all) { layer b(alpha = surface.source_over) { rect(0, 0, 32, 64, #808080) } rough = b }
  draw(all) { layer d(alpha = surface.source_over) { rect(32, 0, 32, 64, #202020) } rough = d }
  draw(all) { layer m(alpha = surface.source_over) { rect(0, 0, 64, 32, #ffffff) } metal = m }
})"}}), &input, 7, 2048);
    const auto* rough = imageOf(repainted, AuxImageKind::Roughness);
    const auto* metal = imageOf(repainted, AuxImageKind::Metallic);
    REQUIRE(rough);
    REQUIRE(metal);
    const auto value = [](u8 v) { return Color{v, v, v, 255}; };
    CHECK(rough->image.width == 2048);
    CHECK(rough->image.at(100, 1000) == value(0x80));
    CHECK(rough->image.at(1900, 1000) == value(0x20));
    CHECK(metal->image.at(1000, 100) == value(255));
    CHECK(metal->image.at(1000, 1900) == value(0));

    const auto both = generateAll(bytesOf({{"root.ips", R"(enable mesh_regions
asset t {
  size 64x64
  output roughness rough
  output metallic metal
  input mesh { region all }
  draw(all) {
    layer b(alpha = surface.source_over) { rect(0, 0, 64, 64, #808080) }
    rough = b
    layer m(alpha = surface.source_over) { rect(0, 0, 64, 64, #ffffff) }
    metal = m
  }
})"}}), &input, 7, 2048);
    REQUIRE(imageOf(both, AuxImageKind::Roughness));
    CHECK(imageOf(both, AuxImageKind::Roughness)->image.at(1000, 1000) == value(0x80));
    CHECK(imageOf(both, AuxImageKind::Metallic)->image.at(1000, 1000) == value(255));

    // The shapes a plain draw fits: three maps captured in one draw, and two
    // entry maps beside a full-size capture. Then what only regional draws
    // fit: every draw captures three layers, 48 MiB, for maps that the draws
    // before it painted, and those maps take none of the cap.
    const std::string maps = "  output roughness rough\n  output metallic metal\n  output ao occlusion\n";
    const std::string a = "layer a(alpha = surface.source_over) { rect(0, 0, 64, 64, #404040) } rough = a ";
    const std::string b = "layer b(alpha = surface.source_over) { rect(0, 0, 64, 64, #808080) } metal = b ";
    const std::string c = "layer c(alpha = surface.source_over) { rect(0, 0, 64, 64, #c0c0c0) } occlusion = c ";
    const std::string all = "  draw(all) { " + a + b + c + "}\n";
    const auto program = [&](const std::string& draws) {
        return bytesOf({{"root.ips", "enable mesh_regions\nasset t {\n  size 64x64\n" + maps +
                                         "  input mesh { region all }\n" + draws + "}\n"}});
    };
    for (const std::string& draws : {all, "  draw { " + a + b + "}\n  draw(all) { " + c + "}\n", all + all + all}) {
        INFO(draws);
        const auto three = generateAll(program(draws), &input, 7, 2048);
        REQUIRE(three.images.size() == 3);
        CHECK(imageOf(three, AuxImageKind::Roughness)->image.at(1000, 1000) == value(0x40));
        CHECK(imageOf(three, AuxImageKind::Metallic)->image.at(1000, 1000) == value(0x80));
        CHECK(imageOf(three, AuxImageKind::Ao)->image.at(1000, 1000) == value(0xc0));
    }

    // The captures stay generation data: a fourth in one draw passes the cap.
    const std::string d = "layer d(alpha = surface.source_over) { rect(0, 0, 64, 64, #101010) } ";
    CHECK_THROWS_WITH(generateAll(program("  draw(all) { " + d + a + b + c + "}\n"), &input, 7, 2048),
                      ContainsSubstring("generation data exceeds 64 MiB"));
}

TEST_CASE("a regional canvas of a stated size is generation data", "[mesh-stage4]") {
    // The host chooses the image's size and the program the size of a sized
    // canvas, so a sized canvas is charged to the 64 MiB cap while its draw
    // runs, four bytes a pixel like a part's canvas: 4096 x 4096 is the cap.
    HostMesh host;
    host.side = 8.f;
    host.quad({"all"}, 0, 0, 8, 8);
    const auto input = host.input();
    const auto program = [](const std::string& draws) {
        return bytesOf({{"root.ips", "enable mesh_regions\nasset t {\n  size 8x8\n  input mesh { region all }\n" +
                                         draws + "}\n"}});
    };
    const auto sized = [](u32 width, u32 height, const std::string& body = "") {
        return "  draw(all, width = " + std::to_string(width) + ", height = " + std::to_string(height) + ") { " +
               body + "}\n";
    };
    const auto refused = ContainsSubstring("generation data exceeds 64 MiB");

    // A canvas of exactly the cap fits and one more row does not. The charge
    // ends with the draw: a second canvas of the cap's size fits after it.
    // The image's first texel samples the canvas around (255.5, 255.5).
    const std::string mark = "rect(250, 250, 12, 12, #ff0000) ";
    CHECK(generate(program(sized(4096, 4096, mark) + sized(4096, 4096)), &input).at(0, 0) == kRed);
    CHECK_THROWS_WITH(generate(program(sized(4096, 4097)), &input), refused);
    // The largest canvas a draw can state, 1 GiB, is refused unallocated.
    CHECK_THROWS_WITH(generate(program(sized(16384, 16384)), &input), refused);

    // A capture has its canvas's size and shares the cap with it: beside a
    // 2048 x 2048 canvas, 16 MiB, two fit and a third does not. On a canvas
    // of the image's size, which is not charged, the three fit.
    const auto captures = [](int count) {
        std::string body;
        for (int i = 0; i < count; ++i)
            body += "layer l" + std::to_string(i) + "(alpha = surface.source_over) { pixel(0, 0, #ffffff) } ";
        return body;
    };
    CHECK_NOTHROW(generate(program(sized(2048, 2048, captures(2))), &input));
    CHECK_THROWS_WITH(generate(program(sized(2048, 2048, captures(3))), &input), refused);
    CHECK_NOTHROW(generate(program("  draw(all) { " + captures(3) + "}\n"), &input, 7, 2048));

    // The refusal is reported at the draw that states the canvas, not where
    // the draw before it ended.
    const auto file = loadFile(program(sized(8, 8, mark) + sized(16384, 16384)));
    validate(file);
    GenerationInputs inputs;
    inputs.mesh = &input;
    VM vm(file, inputs);
    try {
        vm.run();
        FAIL("the canvas was not refused");
    } catch (const Trap& error) {
        CHECK(error.reason == ErrorReason::OutOfMemory);
        CHECK(error.location.functionIndex == file.mesh.assets.at(0).draws.at(1).function);
        CHECK(error.location.pc == 0);
    }
}

TEST_CASE("one regional draw writing several maps equals a draw for each map", "[mesh-stage4]") {
    // A regional draw paints the image and every map it assigned in one scan
    // of the region. Here the same maps are written by one draw, and by one
    // draw for each map; the bodies draw the same opaque pixels each time, so
    // image and maps must come out equal. The region is two slanted quads,
    // which makes the mapper blend; the assigned layers are a capture, the
    // same capture again in a second map, a turned part's layer that lies
    // partly off the canvas, and a capture with translucent pixels. Before
    // them the global draw gives one layer to two maps, and after them a
    // draw repaints every map the draws before it made.
    const std::string body = "rect(0, 0, 24, 24, #c08a6a) rect(3, 5, 9, 4, #402010) oval(15, 14, 5, 3, #f0e0d0) ";
    const std::string a = "layer a(alpha = surface.source_over) { rect(0, 0, 24, 24, #404040) rect(2, 9, 17, 3, #b0b0b0) "
                          "pixel(20, 20, #ffffff) } ";
    const std::string c = "layer c(alpha = surface.source_over) { rect(1, 1, 9, 20, #20202080) oval(16, 8, 6, 6, #e0e0e0c0) } ";
    const std::string part = "tile.draw(seed, at = {17, -1}, rot = 90, mirror_x = 1) ";
    const std::string entry = "  draw { rect(0, 0, 48, 48, #101820) layer e(alpha = surface.source_over) "
                              "{ rect(0, 0, 48, 48, #606060) rect(7, 30, 30, 9, #909090) } rough = e occlusion = e }\n";
    const std::string last = "  draw(all, width = 24, height = 24) { " + body + "layer z(alpha = surface.source_over) "
                             "{ rect(4, 0, 8, 24, #d0d0d090) } rough = z metal = z glow = z occlusion = z }\n";
    const auto draw = [&](const std::string& statements) {
        return "  draw(all, width = 24, height = 24) { " + body + statements + "}\n";
    };
    const auto program = [&](const std::string& draws) {
        return bytesOf({{"root.ips", "import tile from \"tile.ips\"\nenable mesh_regions\nasset t {\n  size 48x48\n"
                                     "  output roughness rough\n  output metallic metal\n  output emission glow\n"
                                     "  output ao occlusion\n  input mesh { region all }\n" + entry + draws + last + "}\n"},
                        {"tile.ips", "asset tile {\n  size 9x6\n  output roughness finish\n  draw { "
                                     "layer f(alpha = surface.source_over) { rect(0, 0, 8, 6, #707070) "
                                     "rect(5, 2, 4, 2, #f0f0f0a0) pixel(0, 0, #000000) } finish = f }\n}\n"}});
    };
    HostMesh host;
    host.side = 48.f;
    const auto at = [](float x, float y) { return Vec2{x / 48.f, y / 48.f}; };
    const u32 first = host.triangle(at(3.25f, 2.5f), at(27.5f, 6.75f), at(24.25f, 41.5f));
    const u32 second = host.triangle(at(27.5f, 6.75f), at(45.75f, 20.25f), at(24.25f, 41.5f));
    host.members["all"].push_back({first, {Vec2{0, 0}, Vec2{.5f, 0}, Vec2{.5f, 1}}});
    host.members["all"].push_back({second, {Vec2{.5f, 0}, Vec2{1, .25f}, Vec2{.5f, 1}}});
    const auto input = host.input();
    for (const u32 side : {0u, 96u}) {
        INFO("side " << side);
        const auto fused = generateAll(program(draw(a + "rough = a metal = a " + part + "glow = tile.outputs.finish " + c +
                                                    "occlusion = c ")), &input, 7, side);
        const auto apart = generateAll(program(draw(a + "rough = a ") + draw(a + "metal = a ") +
                                               draw(part + "glow = tile.outputs.finish ") + draw(c + "occlusion = c ")),
                                       &input, 7, side);
        CHECK(fused.image.pixels == apart.image.pixels);
        REQUIRE(fused.images.size() == 4);
        REQUIRE(apart.images.size() == 4);
        for (std::size_t i = 0; i < 4; ++i) {
            INFO("map " << i);
            CHECK(fused.images[i].kind == apart.images[i].kind);
            CHECK(fused.images[i].image.pixels == apart.images[i].image.pixels);
        }
        // The maps differ from one another, and the region left its mark on each.
        const auto* rough = imageOf(fused, AuxImageKind::Roughness);
        const auto* metal = imageOf(fused, AuxImageKind::Metallic);
        const auto* glow = imageOf(fused, AuxImageKind::Emission);
        const auto* occlusion = imageOf(fused, AuxImageKind::Ao);
        REQUIRE((rough && metal && glow && occlusion));
        CHECK(rough->image.pixels != metal->image.pixels);
        CHECK(rough->image.pixels != occlusion->image.pixels);
        CHECK(glow->image.pixels != metal->image.pixels);
        const u32 scale = side == 0 ? 1 : 2;
        CHECK(rough->image.at(scale, scale) == occlusion->image.at(scale, scale));
        CHECK(rough->image.at(24 * scale, 20 * scale) != rough->image.at(scale, scale));
        CHECK(metal->image.at(24 * scale, 20 * scale) != metal->image.at(scale, scale));
    }
}

TEST_CASE("a placed, turned or smaller layer is mapped where it lies on the canvas", "[mesh-stage4]") {
    // A 4x3 part placed on a 16x16 canvas in each of the eight turns: its
    // layer is neither unplaced nor of the canvas's size. It holds opaque,
    // translucent and transparent pixels, and partly leaves the canvas when
    // placed at a corner. Through an identity quad the maps match the same
    // body in draw { }, which paints the layers flat: the normal map's
    // directions turn with the part as painting turns them.
    const auto files = [](const std::string& draw, int x, int y, int rot, int mirror) {
        return bytesOf({{"root.ips", std::string("import tile from \"tile.ips\"\n") +
                             (draw == "draw" ? "" : "enable mesh_regions\n") + "asset t {\n  size 16x16\n"
                             "  output roughness rough\n  output normal bumps\n" +
                             (draw == "draw" ? "" : "  input mesh { region all }\n") +
                             "  " + draw + " { tile.draw(seed, at = {" + std::to_string(x) + ", " + std::to_string(y) +
                             "}, rot = " + std::to_string(rot) + ", mirror_x = " + std::to_string(mirror) +
                             ") rough = tile.outputs.finish bumps = tile.outputs.relief }\n}\n"},
                        {"tile.ips", "asset tile {\n  size 4x3\n  output roughness finish\n  output normal relief\n"
                                     "  draw { layer f(alpha = surface.source_over) { rect(0, 0, 3, 3, #303030) "
                                     "rect(2, 1, 2, 1, #90909080) pixel(3, 0, #f0f0f0) } finish = f "
                                     "layer n(encoding = surface.normal) { rect(0, 0, 3, 3, #cca6e6) "
                                     "rect(2, 1, 2, 1, #4a2fd080) pixel(3, 0, #e81ab4) } relief = n }\n}\n"}});
    };
    HostMesh host;
    host.side = 16.f;
    host.quad({"all"}, 0, 0, 16, 16);
    const auto input = host.input();
    std::vector<std::vector<Color>> turns;
    std::vector<std::vector<Color>> leans;
    for (const auto& [x, y] : {std::pair{5, 7}, std::pair{-2, -1}, std::pair{14, 15}})
        for (const int rot : {0, 90, 180, 270})
            for (const int mirror : {0, 1})
                for (const u32 size : {0u, 32u}) {
                    INFO("at " << x << ", " << y << ", rot " << rot << ", mirror " << mirror << ", size " << size);
                    const auto mapped = generateAll(files("draw(all)", x, y, rot, mirror), &input, 7, size);
                    const auto drawn = generateAll(files("draw", x, y, rot, mirror), nullptr, 7, size);
                    for (const AuxImageKind kind : {AuxImageKind::Roughness, AuxImageKind::Normal}) {
                        const auto* left = imageOf(mapped, kind);
                        const auto* right = imageOf(drawn, kind);
                        REQUIRE(left);
                        REQUIRE(right);
                        CHECK(left->image.pixels == right->image.pixels);
                    }
                    if (size == 0 && x == 5) {
                        turns.push_back(imageOf(mapped, AuxImageKind::Roughness)->image.pixels);
                        leans.push_back(imageOf(mapped, AuxImageKind::Normal)->image.pixels);
                    }
                }
    // The eight maps of each kind differ from one another: every turn was
    // really made.
    REQUIRE(turns.size() == 8);
    for (std::size_t i = 0; i < turns.size(); ++i)
        for (std::size_t j = i + 1; j < turns.size(); ++j) {
            CHECK(turns[i] != turns[j]);
            CHECK(leans[i] != leans[j]);
        }
    // Unturned at (5, 7): the opaque corner, the translucent pixel over the
    // map's white ground, and the ground where the layer is transparent.
    const auto plain = generateAll(files("draw(all)", 5, 7, 0, 0), &input);
    const auto& rough = imageOf(plain, AuxImageKind::Roughness)->image;
    CHECK(rough.at(5, 7) == (Color{0x30, 0x30, 0x30, 255}));
    CHECK(rough.at(8, 7) == (Color{0xf0, 0xf0, 0xf0, 255}));
    CHECK(rough.at(8, 8) != (Color{0x90, 0x90, 0x90, 255}));
    CHECK(rough.at(8, 8) != rough.at(8, 9));
    CHECK(rough.at(8, 9) == rough.at(4, 7));
}

TEST_CASE("a regional draw repaints the layer a map holds unless a value shares it", "[mesh-stage4]") {
    const auto value = [](u8 v) { return Color{v, v, v, 255}; };
    HostMesh left;
    left.side = 64.f;
    left.quad({"left"}, 0, 0, 32, 64);
    const auto leftInput = left.input();
    // Three entry maps at 2048, one of them repainted over the left half; the
    // others, and its right half, keep what the entry wrote.
    const auto inPlace = generateAll(bytesOf({{"root.ips", R"(enable mesh_regions
asset t {
  size 64x64
  output roughness rough
  output metallic metal
  output ao occlusion
  input mesh { region left }
  draw {
    layer a(alpha = surface.source_over) { rect(0, 0, 64, 64, #404040) }
    rough = a
    layer b(alpha = surface.source_over) { rect(0, 0, 64, 64, #808080) }
    metal = b
    layer c(alpha = surface.source_over) { rect(0, 0, 64, 64, #c0c0c0) }
    occlusion = c
  }
  draw(left, width = 64, height = 64) { layer d(alpha = surface.source_over) { rect(0, 0, 64, 64, #202020) } rough = d }
})"}}), &leftInput, 7, 2048);
    const auto* rough = imageOf(inPlace, AuxImageKind::Roughness);
    REQUIRE(rough);
    CHECK(rough->image.at(500, 1000) == value(0x20));
    CHECK(rough->image.at(1500, 1000) == value(0x40));
    CHECK(imageOf(inPlace, AuxImageKind::Metallic)->image.at(500, 1000) == value(0x80));
    CHECK(imageOf(inPlace, AuxImageKind::Ao)->image.at(500, 1000) == value(0xc0));

    // One layer in two maps: repainting one must leave the other alone.
    const auto shared = generateAll(bytesOf({{"root.ips", R"(enable mesh_regions
asset t {
  size 64x64
  output roughness rough
  output metallic metal
  input mesh { region left }
  draw { layer a(alpha = surface.source_over) { rect(0, 0, 64, 64, #404040) } rough = a metal = a }
  draw(left) { layer d(alpha = surface.source_over) { rect(0, 0, 64, 64, #202020) } rough = d }
})"}}), &leftInput);
    CHECK(imageOf(shared, AuxImageKind::Roughness)->image.at(10, 30) == value(0x20));
    CHECK(imageOf(shared, AuxImageKind::Roughness)->image.at(50, 30) == value(0x40));
    CHECK(imageOf(shared, AuxImageKind::Metallic)->image.at(10, 30) == value(0x40));
    CHECK(imageOf(shared, AuxImageKind::Metallic)->image.at(50, 30) == value(0x40));

    // A layer of the image's size that no value shares, but turned and moved:
    // the part made a new layer since. The map keeps it as it was placed.
    const auto placed = generateAll(bytesOf({{"root.ips", R"(import tile from "tile.ips"
enable mesh_regions
asset t {
  size 64x64
  output roughness rough
  input mesh { region left }
  draw {
    tile.draw(seed, at = {5, 0}, rot = 180)
    rough = tile.outputs.finish
    tile.draw(seed, at = {0, 0})
  }
  draw(left) { layer d(alpha = surface.source_over) { rect(0, 0, 64, 64, #202020) } rough = d }
})"},
                                             {"tile.ips", R"(asset tile {
  size 64x64
  output roughness finish
  draw { layer f(alpha = surface.source_over) { rect(0, 0, 64, 64, #404040) rect(4, 10, 8, 8, #c0c0c0) } finish = f }
})"}}), &leftInput);
    const auto& turned = imageOf(placed, AuxImageKind::Roughness)->image;
    CHECK(turned.at(10, 30) == value(0x20));
    CHECK(turned.at(40, 50) == value(0x40));
    CHECK(turned.at(60, 50) == value(0xc0));
    CHECK(turned.at(60, 13) == value(0x40));
}

namespace {

// A 16x16 part with a picture that no turn or mirror leaves alike, a normal
// map and an anisotropy map. Every lean is clear of the middle bytes 127 and
// 128, which a turn keeps and the painting of a turned part does not.
const char* kRelief = R"(asset relief {
  size 16x16
  output normal bumps
  output anisotropy grain
  draw {
    rect(0, 0, 16, 16, #202020)
    rect(0, 0, 9, 4, #ff0000)
    rect(12, 3, 4, 13, #00ff00)
    pixel(1, 14, #0000ff)
    layer n(encoding = surface.normal) { rect(0, 0, 16, 16, #cca6e6) rect(3, 5, 6, 6, #4a2fd0) pixel(14, 1, #e81ab4) }
    bumps = n
    layer a(encoding = surface.normal) { rect(0, 0, 16, 16, #cca6c8) rect(8, 8, 8, 8, #3dd09f) }
    grain = a
  }
})";

std::vector<u8> reliefProgram(const std::string& call) {
    return bytesOf({{"root.ips", "import relief from \"relief.ips\"\nenable mesh_regions\nasset t {\n  size 16x16\n"
                                 "  output normal bumps\n  output anisotropy grain\n  input mesh { region all optional }\n  " +
                                 call + " bumps = relief.outputs.bumps grain = relief.outputs.grain }\n}\n"},
                    {"relief.ips", kRelief}});
}

} // namespace

TEST_CASE("a turned or mirrored quad turns directions as the same placement in draw { } does", "[mesh-stage4]") {
    // Each of the eight ways to lay the canvas on a quad is a part placement
    // that paints the same picture. Painting a turned part re-orients its
    // directions by the D4 rule; the mapping must turn them alike.
    std::vector<GenerationResult> placed;
    for (const int rot : {0, 90, 180, 270})
        for (const int mirror : {0, 1})
            placed.push_back(generateAll(reliefProgram("draw { relief.draw(seed, at = {0, 0}, rot = " +
                                                       std::to_string(rot) + ", mirror_x = " + std::to_string(mirror) + ")"),
                                         nullptr));
    const auto mapped = reliefProgram("draw(all) { relief.draw(seed, at = {0, 0})");
    const Vec2 corners[]{{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    std::vector<int> matched;
    for (u32 first = 0; first < 4; ++first)
        for (const u32 step : {1u, 3u}) {
            INFO("corner " << first << ", step " << step);
            HostMesh host;
            host.side = 16.f;
            host.quad({"all"}, 0, 0, 16, 16, {corners[first], corners[(first + step) % 4],
                                              corners[(first + 2 * step) % 4], corners[(first + 3 * step) % 4]});
            const auto input = host.input();
            const auto result = generateAll(mapped, &input);
            int match = -1;
            for (std::size_t i = 0; i < placed.size(); ++i)
                if (placed[i].image.pixels == result.image.pixels) {
                    CHECK(match == -1);
                    match = static_cast<int>(i);
                }
            REQUIRE(match >= 0);
            matched.push_back(match);
            for (const AuxImageKind kind : {AuxImageKind::Normal, AuxImageKind::Anisotropy}) {
                INFO("kind " << static_cast<int>(kind));
                REQUIRE(imageOf(result, kind));
                CHECK(imageOf(result, kind)->image.pixels == imageOf(placed[static_cast<std::size_t>(match)], kind)->image.pixels);
            }
        }
    std::sort(matched.begin(), matched.end());
    CHECK(std::unique(matched.begin(), matched.end()) == matched.end());
}

TEST_CASE("a regional draw turns normals as slopes and anisotropy as vectors", "[mesh-stage4]") {
    // Directions painted over the whole canvas, through a quad half as wide
    // as the canvas (K = [2, 0; 0, 1]) and a sheared one, canvas x = atlas
    // x + atlas y (K = [1, 1; 0, 1]). The expected bytes are derived in the
    // mapper's unit test of the same turns.
    const auto bytes = bytesOf({{"root.ips", R"(enable mesh_regions
asset t {
  size 16x16
  output normal bumps
  output anisotropy grain
  input mesh { region all }
  draw(all) {
    layer n(encoding = surface.normal) { rect(0, 0, 16, 16, #cca6e6) }
    bumps = n
    layer a(encoding = surface.normal) { rect(0, 0, 16, 16, #cca6c8) }
    grain = a
  }
})"}});
    struct Case {
        const char* name;
        u32 width, height;
        std::array<Vec2, 4> local;
        Color normal, grain;
    };
    for (const Case& c : {Case{"narrow", 8, 16, {Vec2{0, 0}, Vec2{1, 0}, Vec2{1, 1}, Vec2{0, 1}},
                               {211, 148, 230, 255}, {188, 188, 200, 255}},
                          Case{"sheared", 8, 8, {Vec2{0, 0}, Vec2{0.5f, 0}, Vec2{1, 0.5f}, Vec2{0.5f, 0.5f}},
                               {204, 89, 230, 255}, {209, 155, 200, 255}}}) {
        INFO(c.name);
        HostMesh host;
        host.side = 16.f;
        host.quad({"all"}, 0, 0, static_cast<float>(c.width), static_cast<float>(c.height), c.local);
        const auto input = host.input();
        const auto result = generateAll(bytes, &input);
        const auto& normal = imageOf(result, AuxImageKind::Normal)->image;
        const auto& grain = imageOf(result, AuxImageKind::Anisotropy)->image;
        for (u32 y = 0; y < 16; ++y)
            for (u32 x = 0; x < 16; ++x) {
                INFO(x << ", " << y);
                const bool inside = x < c.width && y < c.height;
                REQUIRE(normal.at(x, y) == (inside ? c.normal : Color{128, 128, 255, 255}));
                REQUIRE(grain.at(x, y) == (inside ? c.grain : Color{128, 128, 0, 255}));
            }
    }
}

TEST_CASE("a regional direction write paints its region over what the map held", "[mesh-stage4]") {
    // Face A, the 8x8 block at (8, 8), takes the whole 32x32 canvas: four
    // canvas pixels to an atlas texel each way, which keeps directions as
    // they are. The global draw gives the map a turned part's layer, which
    // the regional draw first copies; over A it paints an opaque band, a
    // translucent one and nothing.
    const std::string header = std::string("import tile from \"tile.ips\"\n") + kCubeHeader + "  output normal bumps\n";
    const std::string tile = "asset tile {\n  size 32x32\n  output normal relief\n  draw { layer r(encoding = surface.normal) {"
                             " rect(0, 0, 32, 32, #cca6e6) rect(0, 0, 16, 8, #3dd09f) } relief = r }\n}\n";
    const std::string global = "  draw { tile.draw(seed, at = {0, 0}, rot = 90) bumps = tile.outputs.relief }\n";
    const std::string face = "  draw(face) { layer n(encoding = surface.normal) { rect(0, 0, 16, 32, #4a2fd0)"
                             " rect(16, 0, 8, 32, #e81ab480) } bumps = n }\n";
    const std::string flat = "  draw { layer m(encoding = surface.normal) { rect(0, 0, 32, 32, #3dd09f) } bumps = m }\n";
    auto host = cube(false);
    const auto input = host.input();
    const auto normalOf = [&](const std::string& draws) {
        const auto result = generateAll(bytesOf({{"root.ips", header + draws + "}\n"}, {"tile.ips", tile}}), &input);
        REQUIRE(imageOf(result, AuxImageKind::Normal));
        return imageOf(result, AuxImageKind::Normal)->image;
    };
    const Canvas held = normalOf(global);
    const Canvas painted = normalOf(global + face);
    const Color band{232, 26, 180, 128};
    for (u32 y = 0; y < 32; ++y)
        for (u32 x = 0; x < 32; ++x) {
            INFO(x << ", " << y);
            Color expected = held.at(x, y);
            if (inBlock(x, y, 8, 8) && x < 12) expected = {74, 47, 208, 255};
            if (inBlock(x, y, 8, 8) && x >= 12 && x < 14) expected = composePixel(held.at(x, y), band, CompositionMode::SourceOver);
            REQUIRE(painted.at(x, y) == expected);
        }
    // The turned part's layer was really turned, and a draw { } write after
    // the regional one replaces the whole map.
    CHECK(held.at(2, 2) != Color{204, 166, 230, 255});
    const Canvas replaced = normalOf(face + flat);
    for (const Color texel : replaced.pixels) REQUIRE(texel == Color{61, 208, 159, 255});
}

TEST_CASE("every spelling of a mapping turns directions alike", "[mesh-stage4]") {
    // A square of the atlas onto a turned and shrunk square of the canvas,
    // K = [1, -1/3; 1/3, 1], spelled from other corners, wound the other way
    // and split along the other diagonal. On the 1/64 and 1/256 grids every
    // spelling gives the same maps to the bit.
    const auto bytes = bytesOf({{"root.ips", R"(enable mesh_regions
asset t {
  size 32x32
  output normal bumps
  output anisotropy grain
  input mesh { region all }
  draw(all) {
    rect(0, 0, 32, 32, #406080)
    rect(8, 4, 12, 20, #c08040)
    layer n(encoding = surface.normal) { rect(0, 0, 32, 32, #cca6e6) rect(8, 4, 12, 20, #4a2fd0) rect(20, 20, 9, 5, #e81ab4) }
    bumps = n
    layer a(encoding = surface.normal) { rect(0, 0, 32, 32, #cca6c8) rect(4, 16, 20, 9, #3dd09f) }
    grain = a
  }
})"}});
    struct Corner {
        Vec2 atlas, local;
    };
    const Corner tl{{4, 4}, {0.25f, 0}}, tr{{28, 4}, {1, 0.25f}}, br{{28, 28}, {0.75f, 1}}, bl{{4, 28}, {0, 0.75f}};
    using Triangle = std::array<Corner, 3>;
    const std::vector<std::vector<Triangle>> spellings{{{tl, tr, br}, {tl, br, bl}},
                                                       {{tl, br, tr}, {tl, bl, br}},
                                                       {{tr, br, tl}, {br, bl, tl}},
                                                       {{tl, tr, bl}, {tr, br, bl}},
                                                       {{bl, tr, tl}, {br, tr, bl}}};
    std::vector<GenerationResult> results;
    for (const auto& spelling : spellings) {
        HostMesh host;
        for (const Triangle& t : spelling) {
            const auto at = [&](Vec2 p) { return Vec2{p.x / host.side, p.y / host.side}; };
            const u32 index = host.triangle(at(t[0].atlas), at(t[1].atlas), at(t[2].atlas));
            host.members["all"].push_back({index, {t[0].local, t[1].local, t[2].local}});
        }
        const auto input = host.input();
        results.push_back(generateAll(bytes, &input));
    }
    for (std::size_t i = 1; i < results.size(); ++i) {
        INFO("spelling " << i);
        CHECK(results[i].image.pixels == results[0].image.pixels);
        for (const AuxImageKind kind : {AuxImageKind::Normal, AuxImageKind::Anisotropy})
            CHECK(imageOf(results[i], kind)->image.pixels == imageOf(results[0], kind)->image.pixels);
    }
    // The square was really turned: no texel keeps the lean painted most.
    const auto& normal = imageOf(results[0], AuxImageKind::Normal)->image.pixels;
    CHECK(std::count(normal.begin(), normal.end(), Color{204, 166, 230, 255}) == 0);
}
