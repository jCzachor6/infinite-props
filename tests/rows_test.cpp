#include <catch2/catch_test_macros.hpp>

// The row kernels against the single pixels and samples they stand for.
#include "iprop/NoiseRows.hpp"
#include "iprop/Rows.hpp"

#include <bit>
#include <cmath>
#include <vector>

using namespace iprop;
using namespace iprop::detail;

namespace {

struct Random {
    u32 state = 1;
    u32 below(u32 limit) { return hash32(state += 0x9e3779b9u) % limit; }
    u8 byte() { return static_cast<u8>(below(256)); }
    // Often one of the ends, where the kernels have rules of their own.
    u8 coverage() { return below(3) == 0 ? byte() : below(2) == 0 ? u8{0} : u8{255}; }
    Color colour(u8 alpha) { return {byte(), byte(), byte(), alpha}; }
};

// Long stretches of opaque, transparent and mixed pixels.
std::vector<Color> destination(Random& random, std::size_t width) {
    std::vector<Color> pixels;
    while (pixels.size() < width) {
        const u32 kind = random.below(4);
        for (u32 left = 1 + random.below(200); left > 0 && pixels.size() < width; --left)
            pixels.push_back(random.colour(kind < 2 ? u8{255} : kind == 2 ? u8{0} : random.byte()));
    }
    return pixels;
}

MaskValue clip(Random& random, u32 width) {
    auto buffer = std::make_shared<SurfaceBuffer>();
    buffer->format = SurfaceBuffer::Format::A8;
    buffer->raster.width = width;
    buffer->raster.height = 1;
    for (u32 i = 0; i < width; ++i) buffer->coverage.push_back(random.coverage());
    return {std::move(buffer), {{}, {static_cast<i32>(random.below(20)) - 10, 0}}};
}

} // namespace

TEST_CASE("coverage products divide by 255 exactly", "[rows]") {
    u32 wrong = 0;
    for (u32 v = 0; v <= 65279; ++v) wrong += by255(v) != v / 255u;
    CHECK(wrong == 0);
}

TEST_CASE("a painted row is its pixels composed one by one", "[rows]") {
    LoadedFile file;
    Random random;
    std::size_t wrong = 0, painted = 0;
    for (u32 round = 0; round < 1200; ++round) {
        const auto width = 1 + random.below(round % 4 == 0 ? 40 : 1400);
        Execution ex(file);
        ex.target = RenderTarget::create(width, 1, {1.f, 1.f});
        ex.canvas().pixels = destination(random, width);
        for (u32 clips = round % 3; clips > 0; --clips) ex.target.clips.push_back(clip(random, width));
        const auto mode = round % 2 == 0 ? CompositionMode::SourceOver : CompositionMode::Legacy;
        const std::size_t x = random.below(width), count = std::min<std::size_t>(1 + random.below(width - static_cast<u32>(x)), kRunPixels);
        const u32 variant = round / 6 % 3; // one colour, one under a coverage, a row of colours
        const Color colour = random.colour(random.coverage());
        std::vector<Color> colours;
        std::vector<u8> coverage;
        for (std::size_t i = 0; i < count; ++i) {
            colours.push_back(random.colour(random.coverage()));
            coverage.push_back(random.coverage());
        }
        auto expected = ex.canvas().pixels;
        for (std::size_t i = 0; i < count; ++i) {
            Color source = variant == 2 ? colours[i] : colour;
            u8 clipped = 255;
            for (const auto& mask : ex.target.clips)
                clipped = multiplyCoverage(clipped, maskCoverage(mask, static_cast<i64>(x + i), 0));
            if (clipped == 0 || (variant == 1 && coverage[i] == 0)) continue;
            if (variant == 1) source.a = multiplyCoverage(source.a, coverage[i]);
            source.a = multiplyCoverage(source.a, clipped);
            expected[x + i] = composePixel(expected[x + i], source, mode);
        }
        const auto at = static_cast<i64>(x);
        if (variant == 0) paintRun(ex.target, *ex.workMeter, at, 0, static_cast<i64>(count), colour, mode);
        else if (variant == 1) paintRun(ex.target, *ex.workMeter, at, 0, count, colour, coverage.data(), mode);
        else paintRun(ex.target, *ex.workMeter, at, 0, count, colours.data(), mode);
        for (std::size_t i = 0; i < width; ++i) wrong += !(ex.canvas().pixels[i] == expected[i]);
        painted += count;
    }
    CHECK(wrong == 0);
    CHECK(painted > 100000);
}

TEST_CASE("a row of noise is its points sampled one by one", "[rows]") {
    LoadedFile file;
    Execution ex(file);
    Random random;
    std::size_t wrong = 0, sampled = 0, refused = 0;
    for (u32 round = 0; round < 6000; ++round) {
        NoiseField field;
        field.mode = static_cast<NoiseMode>(round % kNoiseModeNames.size());
        field.octaves = 1 + static_cast<i32>(random.below(8));
        field.seed = random.below(4) == 0 ? 0u : hash32(round);
        field.warp = random.below(3) == 0 ? (static_cast<f32>(random.below(800)) - 400.f) / 100.f : 0.f;
        // From several cells a pixel to hundreds of pixels a cell, near zero
        // and where neighbouring numbers are far apart.
        const f32 spacing = std::exp2(static_cast<f32>(random.below(1200)) / 100.f - 10.f);
        const bool distant = random.below(8) == 0;
        const f32 start = (static_cast<f32>(random.below(20001)) - 10000.f) * (distant ? 3000.f : 0.01f);
        const f32 y = (static_cast<f32>(random.below(20001)) - 10000.f) * (distant ? 3000.f : 0.01f);
        const std::size_t count = random.below(3) == 0 ? 1 + random.below(20) : 1 + random.below(kNoiseRun);
        NoiseRun x{}, out{};
        for (std::size_t i = 0; i < count; ++i) x[i] = start + static_cast<f32>(i) * spacing;
        if (!sampleNoiseRun(field, x, y, out, count)) {
            ++refused;
            CHECK(distant);
            continue;
        }
        for (std::size_t i = 0; i < count; ++i) {
            Vec2 point{x[i], y};
            if (field.warp != 0.f) point = warpNoisePoint(ex, point, field.warp, field.seed);
            const f32 expected = sampleNoise(ex, field.mode, point, field.octaves, field.seed);
            wrong += std::bit_cast<u32>(expected) != std::bit_cast<u32>(out[i]);
        }
        sampled += count;
    }
    CHECK(wrong == 0);
    CHECK(sampled > 300000);
    CHECK(refused > 0);
}
