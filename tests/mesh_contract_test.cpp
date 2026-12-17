#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "SourceCompilation.hpp"
#include "iprop/Constants.hpp"
#include "iprop/Validator.hpp"
#include "support/compiler_support.hpp"

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace iprop;

namespace {

using Files = std::map<std::string, std::string>;

SourceCompilationResult compile(const Files& files, const std::string& entry = "root.ips") {
    return compileSource(entry, [&](std::string_view path) {
        const auto found = files.find(std::string(path));
        if (found == files.end()) throw std::runtime_error("missing source " + std::string(path));
        return found->second;
    });
}

std::string messages(const SourceCompilationResult& result) {
    std::string text;
    for (const auto& diagnostic : result.diagnostics) text += diagnostic.path + ": " + diagnostic.message + "\n";
    return text;
}

void expectFailure(const Files& files, std::string_view snippet) {
    const auto result = compile(files);
    INFO(messages(result));
    CHECK_FALSE(result.succeeded());
    CHECK(result.bytes.empty());
    CHECK(messages(result).find(snippet) != std::string::npos);
}

LoadedFile accepted(const Files& files) {
    const auto result = compile(files);
    INFO(messages(result));
    REQUIRE(result.succeeded());
    auto file = loadFile(result.bytes);
    validate(file);
    return file;
}

const MeshAssetContract* assetNamed(const MeshContract& contract, std::string_view path) {
    for (const auto& asset : contract.assets)
        if (asset.path == path) return &asset;
    return nullptr;
}

std::vector<u8> expandedBytes(const LoadedFile& file) {
    return {file.bytes().begin(), file.bytes().end()};
}

u32 readU32(const std::vector<u8>& bytes, std::size_t at) {
    return u32(bytes[at]) | (u32(bytes[at + 1]) << 8) | (u32(bytes[at + 2]) << 16) | (u32(bytes[at + 3]) << 24);
}

int rectsIn(const Function& function) {
    int count = 0;
    for (std::size_t i = 0; i + 4 <= function.code.size(); i += 4)
        if (function.code[i] == static_cast<u8>(Opcode::Rect)) ++count;
    return count;
}

const char* kPart = R"(asset piece { size 4x4 draw {} })";

} // namespace

TEST_CASE("mesh_regions is a file-local preamble directive", "[mesh-stage2]") {
    expectFailure({{"root.ips", "asset t { size 4x4 }"}}, "missing 'draw");
    CHECK(accepted({{"root.ips", "asset t { size 4x4 draw {} }"}}).mesh.present == false);
    CHECK(accepted({{"root.ips", "enable mesh_regions;\nasset t { size 4x4 input mesh { region face } draw {} }"}}).mesh.present);
    // Opting in promises regions: the directive alone, or an empty block, is an error.
    expectFailure({{"root.ips", "enable mesh_regions;\nasset t { size 4x4 draw {} }"}},
                  "'enable mesh_regions;' needs an 'input mesh { region <name> }' block");
    expectFailure({{"root.ips", "enable mesh_regions;\nasset t { size 4x4 input mesh { } draw {} }"}},
                  "'input mesh' declares no region");
    expectFailure({{"root.ips", "import piece from \"part.ips\"\nasset t { size 4x4 draw { piece.draw(seed, at = {0, 0}) } }"},
                   {"part.ips", "enable mesh_regions;\nasset piece { size 4x4 draw {} }"}}, "part.ips");

    const auto commented = accepted({{"root.ips",
        "\n  /* lead */\n// note\nenable mesh_regions\nasset t { size 4x4 input mesh { region face } draw {} }\n"}});
    CHECK(commented.mesh.present);
    CHECK(commented.mesh.assets.size() == 1);
    CHECK(commented.mesh.assets[0].path.empty());

    const auto before = accepted({
        {"root.ips", "enable mesh_regions;\nimport piece from \"part.ips\"\nasset t { size 4x4 input mesh { region face } draw { piece.draw(seed, at = {0, 0}) } }"},
        {"part.ips", kPart}});
    CHECK(before.mesh.assets.size() == 1);
    CHECK(before.mesh.assets[0].path.empty());

    const auto after = accepted({
        {"root.ips", "import piece from \"part.ips\"\nenable mesh_regions;\nasset t { size 4x4 input mesh { region face } draw { piece.draw(seed, at = {0, 0}) } }"},
        {"part.ips", kPart}});
    CHECK(after.mesh.assets.size() == 1);
    CHECK(after.mesh.assets[0].path.empty());

    expectFailure({{"root.ips", "enable not_a_feature;\nasset t { size 4x4 draw {} }"}}, "unknown feature");
    expectFailure({{"root.ips", "enable mesh_regions;\nenable mesh_regions;\nasset t { size 4x4 draw {} }"}}, "duplicate");
    expectFailure({{"root.ips", "asset t { size 4x4 enable mesh_regions; draw {} }"}}, "before the asset");
    expectFailure({{"root.ips", "asset t { size 4x4 draw {} }\nenable mesh_regions;"}}, "before the asset");
    expectFailure({{"root.ips", "enable mesh_regions;\nmaterial Bark { base = #112233 }"}}, "material file");

    CHECK(accepted({{"root.ips", "asset enable { size 4x4 draw { enable() } enable() {} }"}}).mesh.present == false);
    CHECK(accepted({
        {"root.ips", "import enable from \"part.ips\"\nasset t { size 4x4 draw { enable.draw(seed, at = {0, 0}) } }"},
        {"part.ips", "asset enable { size 4x4 draw {} }"}}).mesh.present == false);

    expectFailure({{"root.ips", "asset t { size 4x4 input mesh { region face; } draw {} }"}}, "mesh_regions");
    expectFailure({{"root.ips", "asset t { size 4x4 draw(face) {} }"}}, "mesh_regions");
    expectFailure({{"root.ips", "asset t { size 4x4 draw {} draw(face) {} }"}}, "mesh_regions");
}

TEST_CASE("mesh_regions does not cross an import", "[mesh-stage2]") {
    expectFailure({
        {"root.ips", "enable mesh_regions;\nimport hair from \"hair.ips\"\nasset t { size 4x4 input mesh { region face } draw { hair.draw(seed, at = {0, 0}) } }"},
        {"hair.ips", "asset hair { size 4x4 input mesh { region head; } draw {} }"}},
        "mesh_regions");
    const auto parentLeak = compile({
        {"root.ips", "enable mesh_regions;\nimport hair from \"hair.ips\"\nasset t { size 4x4 input mesh { region face } draw { hair.draw(seed, at = {0, 0}) } }"},
        {"hair.ips", "asset hair { size 4x4 input mesh { region head; } draw {} }"}});
    CHECK(messages(parentLeak).find("hair.ips") != std::string::npos);

    expectFailure({
        {"root.ips", "import hair from \"hair.ips\"\nasset t { size 4x4 draw(head) {} }"},
        {"hair.ips", "enable mesh_regions;\nasset hair { size 4x4 input mesh { region head; } draw {} }"}},
        "mesh_regions");
    const auto childLeak = compile({
        {"root.ips", "import hair from \"hair.ips\"\nasset t { size 4x4 draw(head) {} }"},
        {"hair.ips", "enable mesh_regions;\nasset hair { size 4x4 input mesh { region head; } draw {} }"}});
    CHECK(messages(childLeak).find("root.ips") != std::string::npos);
    CHECK(messages(childLeak).find("not declared") == std::string::npos);
}

TEST_CASE("a mesh contract records regions and draw sizes", "[mesh-stage2]") {
    const auto file = accepted({{"root.ips", R"(
        enable mesh_regions;
        asset hero {
          size 8x8
          input color tone = #ff00ff
          input mesh {
            region face;
            region hair optional
          }
          draw(face) { pixel(1, 1, tone) }
          draw(face, width = 3, height = 2) {}
          draw(hair, height = 16384, width = 1) {}
          draw(hair) {}
          draw { rect(0, 0, 1, 1, #0000ff) }
        }
    )"}});
    const auto& contract = readMeshContract(file);
    REQUIRE(contract.present);
    CHECK(contract.capability == kMeshRegionsCapability);
    REQUIRE(contract.assets.size() == 1);
    const auto& asset = contract.assets[0];
    CHECK(asset.path.empty());
    REQUIRE(asset.regions.size() == 2);
    CHECK(asset.regions[0].name == "face");
    CHECK_FALSE(asset.regions[0].optional);
    CHECK(asset.regions[1].name == "hair");
    CHECK(asset.regions[1].optional);
    REQUIRE(asset.draws.size() == 4);
    CHECK(asset.draws[0].region == "face");
    CHECK_FALSE(asset.draws[0].width.has_value());
    CHECK_FALSE(asset.draws[0].height.has_value());
    CHECK(asset.draws[1].region == "face");
    CHECK(asset.draws[1].width == 3);
    CHECK(asset.draws[1].height == 2);
    CHECK(asset.draws[2].region == "hair");
    CHECK(asset.draws[2].width == 1);
    CHECK(asset.draws[2].height == 16384);
    CHECK(asset.draws[3].region == "hair");
    CHECK_FALSE(asset.draws[3].width.has_value());
    // Each regional draw is its own function after the entry; `draw { }` comes last in the source.
    CHECK(asset.entryPosition == 4);
    std::set<u32> functions;
    for (const auto& draw : asset.draws) {
        CHECK(draw.function > 0);
        CHECK(draw.function < file.code.functions.size());
        CHECK(file.code.functions[draw.function].params == file.code.entry().params);
        functions.insert(draw.function);
    }
    CHECK(functions.size() == 4);
    CHECK(rectsIn(file.code.entry()) == 1);
    CHECK_THROWS_WITH(compiler_test::execute(expandedBytes(file), 1),
                      Catch::Matchers::ContainsSubstring("mesh region 'face' is required but was not supplied"));

    const auto onlyRegional = accepted({{"root.ips", R"(
        enable mesh_regions
        asset t {
          size 4x4
          input color tone = #ff0000
          input mesh { region face region neck optional }
          draw(face) { rect(0, 0, 4, 4, tone) }
          draw(neck, width = 1, height = 1) { pixel(0, 0, tone) }
        }
    )"}});
    CHECK(onlyRegional.code.entry().code.empty());
    CHECK(readMeshContract(onlyRegional).assets[0].regions[1].optional);
    CHECK(readMeshContract(onlyRegional).assets[0].entryPosition == 0);

    expectFailure({{"root.ips", "enable mesh_regions;\nasset t { size 4x4 input mesh { region face; } }"}}, "missing 'draw");
    expectFailure({{"root.ips", R"(
        enable mesh_regions;
        asset t { size 4x4 input mesh { region face; region face; } draw {} }
    )"}}, "duplicate region");
    expectFailure({{"root.ips", R"(
        enable mesh_regions;
        asset t { size 4x4 input mesh { region face; } input mesh { region hair; } draw {} }
    )"}}, "only once");
    expectFailure({{"root.ips", R"(
        enable mesh_regions;
        asset t { size 4x4 input mesh { region face; } draw(missing) {} }
    )"}}, "not declared");
    expectFailure({{"root.ips", R"(
        enable mesh_regions;
        asset t { size 4x4 input mesh { region face; } draw(face) { no_such() } }
    )"}}, "no_such");
    expectFailure({{"root.ips", R"(
        enable mesh_regions;
        asset t { size 4x4 input mesh { region face; } draw(face, width = 4) {} }
    )"}}, "both width and height");
    expectFailure({{"root.ips", R"(
        enable mesh_regions;
        asset t { size 4x4 input mesh { region face; } draw(face, width = 2, width = 3) {} }
    )"}}, "duplicate mesh draw size");
    expectFailure({{"root.ips", R"(
        enable mesh_regions;
        asset t { size 4x4 input mesh { region face; } draw(face, width = (8), height = 1) {} }
    )"}}, "integer literal");
    expectFailure({{"root.ips", R"(
        enable mesh_regions;
        asset t { size 4x4 input mesh { region face; } draw(face, width = 0, height = 1) {} }
    )"}}, "1 through 16384");
    expectFailure({{"root.ips", R"(
        enable mesh_regions;
        asset t { size 4x4 input mesh { region face; } draw(face, height = 16385, width = 1) {} }
    )"}}, "1 through 16384");
}

TEST_CASE("a regional draw states its blend as a literal mode", "[mesh-stage2]") {
    const auto file = accepted({{"root.ips", R"(
        enable mesh_regions
        asset t {
          size 4x4
          input mesh { region face }
          draw(face) {}
          draw(face, blend = surface.source_over) {}
          draw(face, width = 3, blend = surface.legacy, height = 2,) {}
          draw(face, blend = surface.source_over, height = 5, width = 4) {}
        }
    )"}});
    const auto& contract = readMeshContract(file);
    CHECK(contract.capability == kMeshRegionBlendCapability);
    const auto& draws = contract.assets.at(0).draws;
    REQUIRE(draws.size() == 4);
    CHECK(draws[0].blend == CompositionMode::Inherited);
    CHECK(draws[1].blend == CompositionMode::SourceOver);
    CHECK_FALSE(draws[1].width.has_value());
    // surface.legacy is the image's own mode: recorded as no blend.
    CHECK(draws[2].blend == CompositionMode::Inherited);
    CHECK(draws[2].width == 3);
    CHECK(draws[2].height == 2);
    CHECK(draws[3].blend == CompositionMode::SourceOver);
    CHECK(draws[3].width == 4);
    CHECK(draws[3].height == 5);

    const auto refused = [](const std::string& arguments, std::string_view snippet) {
        INFO(arguments);
        expectFailure({{"root.ips", "enable mesh_regions\nasset t { size 4x4 input mesh { region face } draw(face, " +
                                    arguments + ") {} }"}}, snippet);
    };
    const char* modes = "mesh draw blend must be surface.legacy or surface.source_over";
    refused("blend = surface.over", modes);
    refused("blend = surface.normal", modes);
    refused("blend = source_over", modes);
    refused("blend = 1", modes);
    refused("blend = (surface.legacy)", modes);
    refused("blend = surface.legacy + 0", modes);
    refused("blend = surface", modes);
    refused("blend", "surface.legacy or surface.source_over");
    refused("blend = surface.legacy, blend = surface.legacy", "duplicate mesh draw argument 'blend'");
    refused("blend = surface.source_over, width = 4", "both width and height");
    refused("alpha = surface.source_over", "expected 'width', 'height' or 'blend'");
    refused("width = 2, height = 2, depth = 2", "expected 'width', 'height' or 'blend'");
    // A mode held by a name is not a literal mode.
    expectFailure({{"root.ips", "enable mesh_regions\nasset t { size 4x4 const i32 mode = surface.source_over\n"
                                "  input mesh { region face } draw(face, blend = mode) {} }"}}, modes);
}

TEST_CASE("opted-in parts are reported apart from the root", "[mesh-stage2]") {
    // A part paints into its caller's canvas, so it cannot aim a draw at the atlas.
    expectFailure({
        {"root.ips", "import hair from \"hair.ips\"\nasset t { size 4x4 draw { hair.draw(seed, at = {0, 0}) } }"},
        {"hair.ips", R"(
            enable mesh_regions;
            asset hair { size 4x4 input mesh { region head; } draw(head) {} draw {} }
        )"}}, "regional draws run only in the entry asset; 'hair' is imported as a part");

    const auto partOnly = accepted({
        {"root.ips", "import hair from \"hair.ips\"\nasset t { size 4x4 draw { hair.draw(seed, at = {0, 0}) } }"},
        {"hair.ips", R"(
            enable mesh_regions;
            asset hair {
              size 4x4
              input mesh { region head; region beard optional; }
              draw { rect(0, 0, 4, 4, #ff0000) }
            }
        )"}});
    const auto& partContract = readMeshContract(partOnly);
    REQUIRE(partContract.present);
    REQUIRE(partContract.assets.size() == 1);
    CHECK(partContract.assets[0].path == "hair");
    CHECK(assetNamed(partContract, "") == nullptr);
    REQUIRE(partContract.assets[0].regions.size() == 2);
    CHECK(partContract.assets[0].regions[0].name == "head");
    CHECK_FALSE(partContract.assets[0].regions[0].optional);
    CHECK(partContract.assets[0].regions[1].name == "beard");
    CHECK(partContract.assets[0].regions[1].optional);
    CHECK(partContract.assets[0].draws.empty());
    // Only the root's contract governs generation, and this root declares none.
    const auto partRun = compiler_test::execute(expandedBytes(partOnly), 1);
    CHECK(partRun.canvas.at(0, 0) == Color{255, 0, 0, 255});

    const auto rootOnly = accepted({
        {"root.ips", R"(
            enable mesh_regions;
            import plain from "plain.ips"
            asset t {
              size 4x4
              input mesh { region face; }
              draw(face, height = 2, width = 6) {}
              draw { plain.draw(seed, at = {0, 0}) }
            }
        )"},
        {"plain.ips", "asset plain { size 4x4 draw {} }"}});
    const auto& rootContract = readMeshContract(rootOnly);
    REQUIRE(rootContract.assets.size() == 1);
    CHECK(rootContract.assets[0].path.empty());
    CHECK(rootContract.assets[0].regions[0].name == "face");
    CHECK(rootContract.assets[0].draws[0].width == 6);
    CHECK(rootContract.assets[0].draws[0].height == 2);

    const auto both = accepted({
        {"root.ips", R"(
            import face from "face.ips"
            import helm from "helm.ips"
            asset t { size 4x4 draw {
              face.draw(seed, at = {0, 0})
              helm.draw(seed, at = {0, 0})
            } }
        )"},
        {"face.ips", "enable mesh_regions;\nasset face { size 4x4 input mesh { region skin; } draw {} }"},
        {"helm.ips", "enable mesh_regions;\nasset helm { size 4x4 input mesh { region dome optional; } draw {} }"}});
    const auto& ordered = readMeshContract(both);
    REQUIRE(ordered.assets.size() == 2);
    CHECK(ordered.assets[0].path == "face");
    CHECK(ordered.assets[0].regions[0].name == "skin");
    CHECK(ordered.assets[0].draws.empty());
    CHECK(ordered.assets[1].path == "helm");
    CHECK(ordered.assets[1].regions[0].optional);
    CHECK(ordered.assets[1].draws.empty());
    CHECK(assetNamed(ordered, "") == nullptr);
}

TEST_CASE("mesh capability is a registered section and mesh-free files omit it", "[mesh-stage2]") {
    const auto plain = accepted({{"root.ips", "asset t { size 4x4 draw {} }"}});
    CHECK_FALSE(readMeshContract(plain).present);
    for (const auto& section : plain.layout.sections) {
        const auto id = static_cast<u32>(section.id);
        CHECK(id >= 1);
        CHECK(id <= static_cast<u32>(SectionId::Steppers));
        CHECK(section.id != SectionId::Mesh);
    }

    const auto result = compile({{"root.ips", R"(
        enable mesh_regions;
        asset t { size 4x4 input mesh { region face; } draw(face) {} draw {} }
    )"}});
    REQUIRE(result.succeeded());
    auto file = loadFile(result.bytes);
    validate(file);
    auto bytes = expandedBytes(file);
    const auto* mesh = file.layout.find(SectionId::Mesh);
    const auto* meta = file.layout.find(SectionId::Meta);
    REQUIRE(mesh);
    REQUIRE(meta);
    CHECK(readU32(bytes, mesh->offset) == kMeshRegionsCapability);
    for (u32 i = 0; i < 8; ++i) CHECK(bytes[meta->offset + 16 + i] == 0);
    bytes[mesh->offset] = 99;
    auto rejected = loadFile(bytes);
    try {
        validate(rejected);
        FAIL("unregistered mesh capability was accepted");
    } catch (const FormatError& error) {
        CHECK(std::string(error.what()).find("unregistered") != std::string::npos);
    }
}

TEST_CASE("mesh section counts larger than the section are rejected before any reserve", "[mesh-stage2]") {
    const auto result = compile({{"root.ips", R"(
        enable mesh_regions;
        asset t { size 4x4 input mesh { region face; } draw(face) {} draw {} }
    )"}});
    REQUIRE(result.succeeded());
    const auto file = loadFile(result.bytes);
    const auto* mesh = file.layout.find(SectionId::Mesh);
    REQUIRE(mesh);
    const auto clean = expandedBytes(file);
    // capability, asset count, then the root record: path, region count, draw count.
    const std::pair<std::size_t, std::string_view> fields[]{
        {4, "mesh asset count exceeds the section"},
        {12, "mesh region or draw count exceeds the section"},
        {16, "mesh region or draw count exceeds the section"},
    };
    for (const auto& [field, expected] : fields) {
        auto bytes = clean;
        for (std::size_t i = 0; i < 4; ++i) bytes[mesh->offset + field + i] = 0xFF;
        try {
            (void)loadFile(bytes);
            FAIL("a mesh count of 0xFFFFFFFF was accepted");
        } catch (const FormatError& error) {
            CHECK(std::string(error.what()).find(expected) != std::string::npos);
        }
    }
}

TEST_CASE("a regional draw uses materials like draw", "[mesh-stage2]") {
    const char* bark = R"(material Bark { base = #5a4230; edge = color.mix(base, #000000, 0.5) })";
    const char* body = R"({
            m = bark.Bark()
            trim(m)
            pixel(1, 1, m.edge)
        })";
    const auto source = [&](const std::string& target) {
        return std::string(R"(enable mesh_regions;
        import bark from "bark.ips";
        asset t { size 4x4
          input mesh { region head; }
          )") + target + body + R"(
          draw {}
          trim(m: bark.Bark) { pixel(0, 0, m.base) }
        })";
    };
    for (const std::string target : {"draw(head) ", "draw(head, width = 8, height = 8) "}) {
        INFO(target);
        accepted({{"root.ips", source(target)}, {"bark.ips", bark}});
    }
}
