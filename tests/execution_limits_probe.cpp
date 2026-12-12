// The same public C entry used by WASM, for pixel and output parity gates:
// one generation at seed 26, its RGBA hash and every output as raw bits.
// A second argument `derive` asks for a derived normal image with defaults.
#include "iprop.h"
#include <bit>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string_view>
#include <vector>

namespace {
uint64_t fnv(const uint8_t* bytes, uint64_t count) {
    uint64_t hash = UINT64_C(14695981039346656037);
    for (uint64_t i = 0; i < count; ++i) hash = (hash ^ bytes[i]) * UINT64_C(1099511628211);
    return hash;
}
// Each slot as [kind, list, count, [value bits...]]; part slots carry no bits.
bool outputs(const iprop_result* result) {
    uint32_t count = 0;
    if (iprop_result_output_count(result, &count, nullptr) != IPROP_EX_OK) return false;
    std::cout << ",\"outputs\":[";
    for (uint32_t i = 0; i < count; ++i) {
        iprop_output_slot_ex slot{}; iprop_output_slot_ex_init(&slot, sizeof(slot));
        if (iprop_result_output_slot(result, i, &slot, nullptr) != IPROP_EX_OK) return false;
        std::cout << (i ? "," : "") << "[" << slot.kind << "," << slot.is_list << "," << slot.element_count << ",[";
        if (slot.kind != IPROP_OUTPUT_KIND_PART) {
            iprop_result_output_view_ex view{}; iprop_result_output_view_ex_init(&view, sizeof(view));
            if (iprop_result_output_get(result, i, &view, nullptr) != IPROP_EX_OK) return false;
            for (uint64_t k = 0; k < uint64_t{view.element_count} * view.stride_floats; ++k)
                std::cout << (k ? "," : "") << std::bit_cast<uint32_t>(view.values[k]);
        }
        std::cout << "]]";
    }
    std::cout << "]";
    return true;
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2 && !(argc == 3 && std::string_view(argv[2]) == "derive")) return 2;
    std::ifstream input(argv[1], std::ios::binary);
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), {});
    iprop_program* raw = nullptr;
    if (iprop_program_load_ex(bytes.data(), bytes.size(), &raw, nullptr) != IPROP_EX_OK) return 3;
    std::unique_ptr<iprop_program, decltype(&iprop_program_free)> program(raw, iprop_program_free);
    iprop_execution_limits_ex limits{}; iprop_execution_limits_ex_init(&limits, sizeof(limits));
    iprop_generate_options_ex options{}; iprop_generate_options_ex_init(&options, sizeof(options));
    options.flags = IPROP_GENERATE_PART_OUTPUTS; options.seed = 26;
    iprop_error_ex error{}; iprop_error_ex_init(&error, sizeof(error));
    iprop_result* result = nullptr;
    iprop_derived_normal_ex derived{}; iprop_derived_normal_ex_init(&derived, sizeof(derived));
    const auto status = iprop_generate_derived_normal(program.get(), &options, nullptr, &limits,
                                                      argc == 3 ? &derived : nullptr, &result, &error);
    std::cout << "{\"status\":" << status << ",\"reason\":" << error.reason << ",\"stage\":" << error.stage
        << ",\"pc\":" << error.pc << ",\"locationFlags\":" << error.location_flags;
    if (result) {
        iprop_image_view_ex image{}; iprop_image_view_ex_init(&image, sizeof(image));
        if (iprop_result_query_image(result, &image, nullptr) != IPROP_EX_OK) { iprop_result_free(result); return 4; }
        std::cout << ",\"rgbaHash\":\"" << std::hex << fnv(image.pixels, image.byte_count) << std::dec << "\"";
        if (!outputs(result)) { iprop_result_free(result); return 4; }
        // Auxiliary images are reported only when a result carries one.
        uint32_t images = 0, index = 0;
        iprop_aux_image_view_ex normal{}; iprop_aux_image_view_ex_init(&normal, sizeof(normal));
        if (iprop_result_aux_image_count(result, &images, nullptr) != IPROP_EX_OK) { iprop_result_free(result); return 4; }
        if (images != 0) {
            if (iprop_result_aux_image_find(result, IPROP_AUX_IMAGE_NORMAL, &index, nullptr) != IPROP_EX_OK ||
                iprop_result_aux_image_get(result, index, &normal, nullptr) != IPROP_EX_OK) { iprop_result_free(result); return 4; }
            std::cout << ",\"auxImages\":" << images << ",\"normalSource\":" << normal.source << ",\"normalHash\":\""
                << std::hex << fnv(normal.pixels, normal.byte_count) << std::dec << "\"";
        }
        iprop_result_free(result);
    }
    std::cout << "}\n";
    return 0;
}
