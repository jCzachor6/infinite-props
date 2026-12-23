// Threads and the C API: many of them generate from one loaded program at the
// same time (IPROP_CAP_SHARED_PROGRAM), and a host lends some to a single
// generation (IPROP_CAP_LENT_THREADS). Built with -fsanitize=thread this is
// the check that they share nothing that changes.
#include "iprop.h"

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

std::atomic<int> failures{0};
#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
            ++failures; \
        } \
    } while (0)

using Program = std::unique_ptr<iprop_program, decltype(&iprop_program_free)>;
using Parameters = std::unique_ptr<iprop_parameters, decltype(&iprop_parameters_free)>;
using Result = std::unique_ptr<iprop_result, decltype(&iprop_result_free)>;

Program load(const std::vector<std::uint8_t>& bytes) {
    iprop_program* program = nullptr;
    CHECK(iprop_program_load_ex(bytes.data(), bytes.size(), &program, nullptr) == IPROP_EX_OK);
    return {program, iprop_program_free};
}

// Everything a result publishes, as bytes.
std::vector<std::uint8_t> content(const iprop_result* result) {
    std::vector<std::uint8_t> bytes;
    const auto add = [&](const void* data, std::size_t size) {
        const auto* first = static_cast<const std::uint8_t*>(data);
        if (size != 0) bytes.insert(bytes.end(), first, first + size);
    };
    iprop_image_view_ex image{};
    CHECK(iprop_image_view_ex_init(&image, sizeof(image)) == IPROP_EX_OK);
    CHECK(iprop_result_query_image(result, &image, nullptr) == IPROP_EX_OK);
    add(&image.width, sizeof(image.width));
    add(&image.height, sizeof(image.height));
    add(image.pixels, static_cast<std::size_t>(image.byte_count));
    std::uint32_t count = 0;
    CHECK(iprop_result_output_count(result, &count, nullptr) == IPROP_EX_OK);
    for (std::uint32_t i = 0; i < count; ++i) {
        iprop_result_output_view_ex output{};
        CHECK(iprop_result_output_view_ex_init(&output, sizeof(output)) == IPROP_EX_OK);
        CHECK(iprop_result_output_get(result, i, &output, nullptr) == IPROP_EX_OK);
        add(output.values, sizeof(float) * output.element_count * output.stride_floats);
    }
    return bytes;
}

std::vector<std::uint8_t> generate(const iprop_program* program, std::uint32_t seed, std::uint32_t scale = 1,
                                   const iprop_execution_limits_ex* execution = nullptr) {
    iprop_program_info_ex info{};
    CHECK(iprop_program_info_ex_init(&info, sizeof(info)) == IPROP_EX_OK);
    CHECK(iprop_program_query(program, &info, nullptr) == IPROP_EX_OK && info.size_x != 0);
    iprop_parameters* raw = nullptr;
    CHECK(iprop_parameters_create(program, &raw, nullptr) == IPROP_EX_OK);
    const Parameters parameters(raw, iprop_parameters_free);
    iprop_generate_options_ex options{};
    CHECK(iprop_generate_options_ex_init(&options, sizeof(options)) == IPROP_EX_OK);
    options.flags = IPROP_GENERATE_PART_OUTPUTS;
    options.seed = seed;
    options.size_x = info.size_x * scale;
    options.size_y = info.size_y * scale;
    iprop_result* generated = nullptr;
    CHECK(iprop_generate_controlled(program, &options, parameters.get(), execution, &generated, nullptr) == IPROP_EX_OK);
    const Result result(generated, iprop_result_free);
    return generated != nullptr ? content(generated) : std::vector<std::uint8_t>{};
}

void sharedProgram(const std::vector<std::uint8_t>& bytes) {
    constexpr std::uint32_t kThreads = 8, kSeeds = 16;
    const Program program = load(bytes);
    std::vector<std::vector<std::uint8_t>> alone, together(kSeeds);
    for (std::uint32_t seed = 0; seed < kSeeds; ++seed) alone.push_back(generate(program.get(), seed));
    CHECK(alone.front() != alone.back());
    std::atomic<std::uint32_t> next{0}, ready{0};
    std::vector<std::thread> threads;
    for (std::uint32_t t = 0; t < kThreads; ++t) {
        threads.emplace_back([&] {
            ++ready;
            while (ready.load() < kThreads) std::this_thread::yield();
            for (std::uint32_t seed; (seed = next++) < kSeeds;) together[seed] = generate(program.get(), seed);
        });
    }
    for (auto& thread : threads) thread.join();
    CHECK(together == alone);
}

// Starts its threads anew for every call.
struct Host {
    static constexpr std::uint32_t kThreads = 4;
    std::uint32_t calls = 0;
    static void parallel(void* context, std::uint32_t count, iprop_parallel_job job, void* data) {
        ++static_cast<Host*>(context)->calls;
        std::atomic<std::uint32_t> next{0};
        std::vector<std::thread> threads;
        for (std::uint32_t t = 0; t < kThreads; ++t)
            threads.emplace_back([&] { for (std::uint32_t index; (index = next++) < count;) job(data, index); });
        for (auto& thread : threads) thread.join();
    }
};

void lentThreads(const std::vector<std::uint8_t>& bytes, std::uint32_t& calls) {
    const Program program = load(bytes);
    Host host;
    iprop_execution_limits_ex execution{};
    CHECK(iprop_execution_limits_ex_init(&execution, sizeof(execution)) == IPROP_EX_OK);
    execution.parallel = Host::parallel;
    execution.parallel_context = &host;
    execution.threads = Host::kThreads;
    CHECK(generate(program.get(), 3, 12, &execution) == generate(program.get(), 3, 12));
    calls += host.calls;
    // One thread is none to lend, and a descriptor may end before the fields.
    host.calls = 0;
    execution.threads = 1;
    CHECK(generate(program.get(), 3, 12, &execution) == generate(program.get(), 3, 12));
    execution.threads = Host::kThreads;
    execution.struct_size = offsetof(iprop_execution_limits_ex, parallel);
    CHECK(generate(program.get(), 3, 12, &execution) == generate(program.get(), 3, 12));
    CHECK(host.calls == 0);
}

} // namespace

int main(int argc, char** argv) {
    iprop_library_info_ex library{};
    library.struct_size = sizeof(library);
    CHECK(iprop_library_query(&library) == IPROP_EX_OK && (library.capabilities & IPROP_CAP_SHARED_PROGRAM) != 0 &&
          (library.capabilities & IPROP_CAP_LENT_THREADS) != 0);
    CHECK(argc > 1);
    std::uint32_t calls = 0;
    for (int i = 1; i < argc; ++i) {
        std::ifstream file(argv[i], std::ios::binary);
        const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(file)), {});
        CHECK(!bytes.empty());
        sharedProgram(bytes);
        lentThreads(bytes, calls);
    }
    CHECK(calls > 0);
    if (failures != 0) return 1;
    std::printf("threads: %d programs generated alike on one thread, on eight and with lent ones\n", argc - 1);
    return 0;
}
