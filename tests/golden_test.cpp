#include <catch2/catch_test_macros.hpp>

#include "png.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "support/test_support.hpp"

#include "ipa.hpp"

#include "Compiler.hpp"

#include "ips/Parser.hpp"
#include "ips/Semantics.hpp"

#include "iprop/VM.hpp"

// The golden corpus: every entry is a program and a seed with a committed
// golden PNG and pinned structured outputs. The images are compared exactly
// (no tolerance) and the outputs bit-exactly.
//
// Regenerate with IPROP_GOLDEN_REGENERATE=1 (only when a change is
// intentional and the spec was updated first).

using namespace iprop;
using namespace test_support;

namespace {

const std::filesystem::path root =
    std::filesystem::path(__FILE__).parent_path().parent_path();

const bool regenerate = std::getenv("IPROP_GOLDEN_REGENERATE") != nullptr;

// Every golden output is a single point.
struct ExpectedOutput {
    std::string name;
    f32 x, y;
};

struct GoldenCase {
    const char* source;
    u32 seed = 0;
    const char* goldenPng;
    std::vector<ExpectedOutput> outputs;
};

// Runs a corpus program and returns its result.
GenerationResult runCase(const GoldenCase& entry, GenerationInputs inputs = {}) {
    std::ifstream stream(root / entry.source);
    REQUIRE(stream);
    const std::string source((std::istreambuf_iterator<char>(stream)), {});
    const auto bytes = assemble(source);
    auto loaded = loadFile(bytes);
    validate(loaded);
    inputs.seed = entry.seed;
    VM vm(loaded, inputs);
    vm.run();
    return vm.result();
}

// The first pixel at which two images of one size differ, if any.
std::optional<std::size_t> firstMismatch(const tools::Image& golden, const tools::Image& actual) {
    for (std::size_t at = 0; at < golden.rgba.size(); at += 4) {
        if (!std::equal(golden.rgba.begin() + at, golden.rgba.begin() + at + 4, actual.rgba.begin() + at)) {
            return at / 4;
        }
    }
    return std::nullopt;
}

// Compares a canvas against a golden PNG, pixel by pixel (exact).
void checkImage(const Canvas& canvas, const char* goldenPng) {
    const std::string file = (root / goldenPng).string();
    const auto actual = tools::canvasImage(canvas);
    if (regenerate) {
        REQUIRE(tools::writePng(file, actual));
        return;
    }
    const auto golden = tools::readPng(file);
    REQUIRE(golden.width == actual.width);
    REQUIRE(golden.height == actual.height);
    const auto mismatch = firstMismatch(golden, actual);
    INFO("pixel " << mismatch.value_or(0) % actual.width << "," << mismatch.value_or(0) / actual.width);
    REQUIRE_FALSE(mismatch);
}

// Compares the structured outputs bit-exactly.
void checkOutputs(const GenerationResult& result,
                  const std::vector<ExpectedOutput>& expected) {
    REQUIRE(result.outputs.size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto& actual = result.outputs[i];
        const auto& want = expected[i];
        INFO("output " << i << " ('" << want.name << "')");
        REQUIRE(actual.name == want.name);
        REQUIRE(actual.kind == OutputKind::Point);
        REQUIRE_FALSE(actual.isList);
        REQUIRE(actual.rects.empty());
        REQUIRE(actual.circles.empty());
        REQUIRE(actual.points.size() == 1);
        REQUIRE(actual.points[0].x == want.x);
        REQUIRE(actual.points[0].y == want.y);
    }
}

const std::vector<GoldenCase> kCorpus = {
    // The flagship: the QuantSpace portrait at a spread of identities.
    {"examples/portrait.ipa", 0, "tests/golden/portrait-seed0.png",
     {{"pupilCenter", 27.f, 28.f}}},
    {"examples/portrait.ipa", 1, "tests/golden/portrait-seed1.png",
     {{"pupilCenter", 27.f, 28.f}}},
    {"examples/portrait.ipa", 2, "tests/golden/portrait-seed2.png",
     {{"pupilCenter", 27.f, 28.f}}},
    {"examples/portrait.ipa", 7, "tests/golden/portrait-seed7.png",
     {{"pupilCenter", 27.f, 28.f}}},
    {"examples/portrait.ipa", 26, "tests/golden/portrait-seed26.png",
     {{"pupilCenter", 27.f, 28.f}}},

    // Canvas shapes, translucent blending, weather.
    {"tests/golden/shapes.ipa", 0, "tests/golden/shapes.png",
     {{"anchor", 20.f, 20.f}}},

    // A per-pixel noise field.
    {"tests/golden/noise.ipa", 0, "tests/golden/noise.png", {}},

    // Parts composition with output propagation. Global slot order: the
    // root output first, then the part's own output.
    {"tests/golden/parts.ipa", 0, "tests/golden/parts.png",
     {{"center", 8.f, 8.f}, {"spot", 8.f, 8.f}}},
};

} // namespace

TEST_CASE("the golden corpus reproduces every committed image exactly") {
    for (const auto& entry : kCorpus) {
        INFO("program " << entry.source << " seed " << entry.seed);
        const auto result = runCase(entry);
        checkImage(result.image, entry.goldenPng);
        checkOutputs(result, entry.outputs);
    }
}

TEST_CASE("the image comparator detects a single changed pixel") {
    const auto image = tools::canvasImage(runCase(kCorpus.back()).image); // the parts case
    CHECK_FALSE(firstMismatch(image, image));
    for (const std::size_t channel : {0u, 1u, 2u, 3u}) {
        auto changed = image;
        changed.rgba[changed.rgba.size() - 4 + channel] ^= 1;
        CHECK(firstMismatch(image, changed) == changed.rgba.size() / 4 - 1);
    }
}

TEST_CASE("a uniform the program does not declare is ignored") {
    const auto& entry = kCorpus.front();
    const auto result = runCase(entry, {0, 0, 0, {{"undeclared", {InputType::U32, {}, 0.f, 7}}}});
    checkImage(result.image, entry.goldenPng);
    checkOutputs(result, entry.outputs);
}

TEST_CASE("the .ips portrait port reproduces the golden images exactly") {
    // Compile the composed .ips examples (portrait + hair/eyes parts) and
    // check the same seeds as the golden .ipa entries — pixel-exact and
    // with the pupil anchor propagated through eyes.outputs.pupil.
    const auto readFile = [](const std::filesystem::path& path) {
        std::ifstream stream(root / path);
        REQUIRE(stream);
        return std::string((std::istreambuf_iterator<char>(stream)), {});
    };
    const ips::Program hair = ips::parse(readFile("examples/hair.ips"));
    const ips::Program eyes = ips::parse(readFile("examples/eyes.ips"));
    const ips::Program portrait = ips::parse(readFile("examples/portrait.ips"));
    ips::checkAsset(hair, {});
    ips::checkAsset(eyes, {});
    ips::checkAsset(portrait, {{"hair", partInfoOf(hair.asset)},
                               {"eyes", partInfoOf(eyes.asset)}});

    const auto bytes =
        compileProgram(portrait, {{"hair", &hair}, {"eyes", &eyes}});
    auto loaded = loadFile(bytes);
    validate(loaded);

    for (const u32 seed : {0u, 1u, 2u, 7u, 26u}) {
        INFO("seed " << seed);
        VM vm(loaded, {seed, 0, 0, {}});
        vm.run();
        const GenerationResult result = vm.result();
        checkImage(result.image,
                   ("tests/golden/portrait-seed" + std::to_string(seed) + ".png").c_str());
        // The composed asset exposes the root output first, then the part
        // slots: the propagated pupilCenter plus the eyes part's own pupil
        // anchor.
        checkOutputs(result, {{"pupilCenter", 27.f, 28.f}, {"pupil", 27.f, 28.f}});
    }
}

TEST_CASE("portrait inverse CDF selects every age and respects threshold boundaries") {
    std::ifstream stream(root / "examples/portrait.ips");
    REQUIRE(stream);
    auto portrait = ips::parse(std::string((std::istreambuf_iterator<char>(stream)), {}));
    auto probe = ips::parse(R"(asset t { size 8x8 input f32 u = 0
        output point sampled
        draw { sampled = {ageFromUnit(u), 0} } })");
    const auto helper = std::find_if(portrait.asset.functions.begin(), portrait.asset.functions.end(),
        [](const auto& fn) { return fn.name == "ageFromUnit"; });
    REQUIRE(helper != portrait.asset.functions.end());
    probe.asset.functions.push_back(std::move(*helper));
    ips::checkAsset(probe, {});
    std::ifstream assemblyStream(root / "examples/portrait.ipa");
    REQUIRE(assemblyStream);
    const std::string assembly((std::istreambuf_iterator<char>(assemblyStream)), {});
    const auto start = assembly.find("fn ageFromUnit");
    REQUIRE(start != std::string::npos);
    const auto end = assembly.find("endfn", start);
    const std::string reference = "meta: size=8x8\n"
        "input: f32 u = 0\noutput: point sampled\n" +
        assembly.substr(start, end + 5 - start) +
        "\nfn draw ( f32 ) -> ( ):\n"
        "local.get 0\ncall ageFromUnit\ni32.to.f32\n"
        "const.f32 0\nout.point sampled\nendfn\n";
    std::vector<LoadedFile> recipes;
    recipes.push_back(loadFile(compileProgram(probe, {})));
    recipes.push_back(loadFile(assemble(reference)));
    for (const auto& loaded : recipes) {
        validate(loaded);
        const auto ageAt = [&](f32 value) {
            UniformValue uniform;
            uniform.type = InputType::F32;
            uniform.f = value;
            VM vm(loaded, GenerationInputs{0,0,0,{{"u",uniform}}});
            vm.run();
            return static_cast<i32>(vm.result().outputs[0].points[0].x);
        };
        REQUIRE(ageAt(0.01f) == 18);
        REQUIRE(ageAt(0.5f) == 29);
        REQUIRE(ageAt(0.f) == 18);
        REQUIRE(ageAt(1.f) == 40);
        const f32 thresholds[] = {
            0.02280424168746939f, 0.049674205008708304f, 0.08084390776683863f,
            0.1164408256424196f, 0.15646351621446092f, 0.20076459628511978f,
            0.2490411763163319f, 0.3008343862121714f, 0.35553891819389627f,
            0.412422630991341f, 0.47065530216358203f, 0.529344697836418f,
            0.5875773690086589f, 0.6444610818061037f, 0.6991656137878286f,
            0.7509588236836681f, 0.7992354037148802f, 0.8435364837855391f,
            0.8835591743575805f, 0.9191560922331614f, 0.9503257949912918f,
            0.9771957583125306f};
        for (std::size_t i = 0; i < std::size(thresholds); ++i) {
            INFO("age threshold " << i);
            REQUIRE(ageAt(std::nextafter(thresholds[i], 0.f)) == 18 + static_cast<i32>(i));
            REQUIRE(ageAt(thresholds[i]) == 19 + static_cast<i32>(i));
        }
        std::set<i32> ages;
        for (u32 i = 0; i < 1000; ++i) {
            ages.insert(ageAt(static_cast<f32>(i) / 1000.f));
        }
        REQUIRE(ages.size() == 23);
    }
}
