#include <catch2/catch_test_macros.hpp>

// Threads a host lends to a generation: whatever it does with the jobs, every
// image, output and error is the one a single thread gives.
#include "support/mesh_fixture.hpp"

#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

using namespace iprop;

namespace {

// Every operation that is split, on a canvas large enough to split it.
const char* const kEverything = R"(asset everything {
  size 640x480
  output normal relief
  draw {
    rect(0, 0, 640, 480, #3a5a78)
    broad = noise.mask({0, 0}, {640, 480}, noise.mode_fbm, {0.013, 0.021}, 0.02, seed,
                       octaves = 8, softness = 0.2, comparison = noise.above, warp_amount = 0.0)
    cracks = noise.mask({0, 0}, {640, 480}, noise.mode_cell_edge, {0.06, 0.05}, 0.12, seed,
                        octaves = 1, softness = 0.1, comparison = noise.above, warp_amount = 0.7)
    far = noise.mask({0, 0}, {640, 480}, noise.mode_cell, {0.1, 0.07}, 0.4, seed)
    surface.paint(mask.expand(broad, 9), #c0d0a0, blend = surface.source_over)
    surface.paint(mask.shrink(cracks, 2), #40201080, blend = surface.source_over)
    layer veil(alpha = surface.source_over) {
      surface.paint(broad, #ffffffa0)
      surface.paint(far, #10803060)
    }
    surface.paint(veil.blur(2.5), blend = surface.source_over)
    clip(cracks.blur(1.5)) { surface.paint(veil, blend = surface.source_over) }
    layer directions(encoding = surface.normal) { surface.paint(mask.from(veil).normal(5.0, 4.0)) }
    relief = directions
  }
})";

const char* const kMapped = R"(enable mesh_regions
asset mapped {
  size 512x512
  input mesh { region patch }
  output roughness finish
  output normal relief
  draw { rect(0, 0, 512, 512, #405060) }
  draw(patch) {
    for i in 0..300 { oval(0 to 511, 0 to 511, 14, 9, color.mix(#c08040, #4080c0, 0.0 to 1.0)) }
    layer dull(alpha = surface.source_over) { rect(0, 0, 400, 512, #808080c0) }
    finish = dull
    layer seal { oval(256, 256, 200, 180, #ffffff) }
    layer bumps(encoding = surface.normal) { surface.paint(mask.from(seal).normal(9.0, 5.0)) }
    relief = bumps
  }
})";

struct Host {
    using Run = void (*)(void* context, u32 count, ParallelHost::Job job, void* data);
    std::atomic<u32> calls{0};
    std::shared_ptr<CancellationToken> cancels; // by the second call

    static void enter(void* context) {
        auto& host = *static_cast<Host*>(context);
        if (++host.calls == 2 && host.cancels) host.cancels->cancel();
    }
    static void spread(void* context, u32 count, ParallelHost::Job job, void* data) {
        enter(context);
        std::atomic<u32> next{0};
        std::vector<std::thread> threads;
        for (int i = 0; i < 4; ++i) threads.emplace_back([&] { for (u32 at; (at = next++) < count;) job(data, at); });
        for (auto& thread : threads) thread.join();
    }
    static void backwards(void* context, u32 count, ParallelHost::Job job, void* data) {
        enter(context);
        while (count > 0) job(data, --count);
    }
    static void forgetful(void* context, u32 count, ParallelHost::Job job, void* data) {
        enter(context);
        for (u32 i = 1; i < count; i += 3) job(data, i);
    }
    static void idle(void* context, u32, ParallelHost::Job, void*) { enter(context); }
};
constexpr Host::Run kHosts[]{Host::spread, Host::backwards, Host::forgetful, Host::idle};

struct Outcome {
    GenerationResult result;
    std::string error;
    ErrorLocation location;
};

Outcome generate(const std::vector<u8>& bytes, ExecutionLimits limits, bool derive = false, const mesh::Input* mesh = nullptr) {
    const auto file = loadFile(bytes);
    validate(file);
    GenerationInputs inputs;
    inputs.seed = 5;
    inputs.limits = std::move(limits);
    inputs.mesh = mesh;
    Outcome outcome;
    try {
        VM vm(file, inputs);
        if (derive) vm.deriveNormal({});
        vm.run();
        outcome.result = vm.takeResult();
    } catch (const Trap& trap) {
        outcome.error = trap.what();
        outcome.location = trap.location;
    }
    return outcome;
}

void same(const Outcome& actual, const Outcome& expected) {
    CHECK(actual.error == expected.error);
    CHECK(actual.location.pc == expected.location.pc);
    CHECK(actual.location.functionIndex == expected.location.functionIndex);
    CHECK((actual.result.image.pixels == expected.result.image.pixels));
    REQUIRE(actual.result.images.size() == expected.result.images.size());
    for (std::size_t i = 0; i < expected.result.images.size(); ++i)
        CHECK((actual.result.images[i].image.pixels == expected.result.images[i].image.pixels));
}

void onEveryHost(const std::vector<u8>& bytes, bool derive = false, const mesh::Input* mesh = nullptr, const std::string& error = "") {
    const auto alone = generate(bytes, {}, derive, mesh);
    REQUIRE(alone.error == error);
    for (const auto run : kHosts) {
        Host host;
        ExecutionLimits limits;
        limits.parallel = {run, &host, 4};
        same(generate(bytes, limits, derive, mesh), alone);
        CHECK(host.calls > 0);
    }
}

} // namespace

TEST_CASE("lent threads change no pixel of any split operation", "[parallel]") {
    onEveryHost(mesh_test::bytesOf({{"root.ips", kEverything}}));
    std::string plain = kEverything;
    plain.replace(plain.find("  output normal relief\n"), 23, "");
    plain.replace(plain.find("    layer directions"), std::string::npos, "  }\n}");
    onEveryHost(mesh_test::bytesOf({{"root.ips", plain}}), true);
}

TEST_CASE("lent threads map a mesh region as one thread does", "[parallel]") {
    mesh_test::HostMesh host;
    host.side = 512.f;
    for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) {
        const auto left = static_cast<float>(x * 32), top = static_cast<float>(y * 32);
        const float u = static_cast<float>(x) / 16.f, v = static_cast<float>(y) / 16.f, step = 1.f / 16.f;
        host.quad({"patch"}, left, top, left + 32.f, top + 32.f, {Vec2{v, u}, Vec2{v, u + step}, Vec2{v + step, u + step}, Vec2{v + step, u}});
    }
    const auto input = host.input();
    onEveryHost(mesh_test::bytesOf({{"root.ips", kMapped}}), false, &input);
}

TEST_CASE("an error on a lent thread is the error of a single one", "[parallel]") {
    // The last rows of the mask leave the lattice.
    const auto bytes = mesh_test::bytesOf({{"root.ips", R"(asset far {
      size 640x480
      draw {
        rect(0, 0, 8, 8, #ffffff)
        surface.paint(noise.mask({0, 0}, {640, 480}, noise.mode_fbm, {0.1, 5000000.0}, 0.0, seed), #ffffff)
      }
    })"}});
    onEveryHost(bytes, false, nullptr, "noise coordinate out of range");
}

TEST_CASE("cancelling reaches lent threads and the host's poll stays on its own", "[parallel]") {
    const auto bytes = mesh_test::bytesOf({{"root.ips", kEverything}});
    for (const auto run : kHosts) {
        Host host;
        host.cancels = std::make_shared<CancellationToken>();
        ExecutionLimits limits;
        limits.cancellation = host.cancels;
        limits.parallel = {run, &host, 4};
        CHECK(generate(bytes, limits).error.find("generation cancelled") != std::string::npos);
        CHECK(host.calls == 2);
    }
    struct Poll {
        std::thread::id own = std::this_thread::get_id();
        u32 asked = 0, elsewhere = 0, until = 0;
        static bool ask(void* context) {
            auto& poll = *static_cast<Poll*>(context);
            poll.elsewhere += std::this_thread::get_id() != poll.own;
            return ++poll.asked == poll.until;
        }
    };
    Host host;
    Poll poll;
    ExecutionLimits limits;
    limits.cancelled = Poll::ask;
    limits.context = &poll;
    limits.parallel = {Host::spread, &host, 4};
    CHECK(generate(bytes, limits).error == "");
    CHECK(poll.elsewhere == 0);
    poll = {};
    poll.until = 1000;
    CHECK(generate(bytes, limits).error.find("generation cancelled") != std::string::npos);
    CHECK(poll.asked == 1000);
}
