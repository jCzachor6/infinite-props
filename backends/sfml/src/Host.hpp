// The shared glue both the windowed SFML host and the headless SFML
// conformance use: file loading and generation through the C API.
#pragma once

#include "iprop.h"
#include "../../ResultQueries.hpp"

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace iprop::sfml_host {

using Program = std::unique_ptr<iprop_program, decltype(&iprop_program_free)>;
using Result = std::unique_ptr<iprop_result, decltype(&iprop_result_free)>;
using Parameters = std::unique_ptr<iprop_parameters, decltype(&iprop_parameters_free)>;
using Cancellation = std::shared_ptr<iprop_cancellation>;

struct ExecutionLimits {
    Cancellation cancellation;
};

// Asks for a normal image derived from the finished image when the program
// publishes none. depth is the height of full coverage and rounding a Gaussian
// sigma, both in image pixels; detail is the share of brightness in the
// height (0..1). Zero selects each default.
struct DerivedNormal {
    float depth = 0.f, rounding = 0.f, detail = 0.f;
};

// An owned image published beside the main one. A normal image stores one
// direction per pixel: R is x rightward, G is y upward, B is z toward the
// viewer, each byte b decoding as b / 127.5 - 1. A roughness, metallic or AO
// map holds one linear value in R, G and B; an emission map holds the colour
// of the glow, encoded like the main image (sRGB). Alpha is 255 everywhere.
using AuxiliaryImage = backend::AuxImage;

struct DeclaredImage {
    std::uint32_t index;
    iprop_aux_image_kind kind;
    std::string name; // Exact UTF-8 bytes.
};

class Failure : public std::runtime_error {
public:
    const iprop_status_ex status;
    const std::uint32_t reason, stage, locationFlags, pc;
    Failure(iprop_status_ex code, const iprop_error_ex& error, const std::string& message)
        : std::runtime_error(message), status(code), reason(error.reason), stage(error.stage),
          locationFlags(error.location_flags), pc(error.pc) {}
};

// Caller-owned structured error storage for one C API call. The descriptor
// points at this object's message buffer, so it is neither copied nor moved.
class Error {
public:
    Error() {
        if (iprop_error_ex_init(&value_, sizeof(value_)) != IPROP_EX_OK) {
            throw std::runtime_error("iprop error initialization failed");
        }
        value_.message_buffer = message_;
        value_.message_capacity = sizeof(message_);
    }
    Error(const Error&) = delete;
    Error& operator=(const Error&) = delete;

    iprop_error_ex* get() { return &value_; }

    // Throws the operation's message and its stable cause on failure.
    void check(iprop_status_ex status, const char* operation) const {
        if (status == IPROP_EX_OK) return;
        throw Failure(status, value_, std::string(operation) + " failed: " +
                                 (message_[0] != '\0' ? message_ : "no message") +
                                 " (reason " + std::to_string(value_.reason) + ")");
    }

private:
    iprop_error_ex value_{};
    char message_[512] = {};
};

// Shared ownership retains the handle during generation; cancellation takes
// no program lock and may arrive from another thread.
inline Cancellation createCancellation() {
    Error error;
    iprop_cancellation* token = nullptr;
    error.check(iprop_cancellation_create(&token, error.get()), "iprop_cancellation_create");
    return Cancellation(token, iprop_cancellation_free);
}

// This borrowed view is valid until result_free, including after program_free
// and later generations. The host copies byte_count bytes before releasing it.
inline iprop_image_view_ex queryImage(const iprop_result* result) {
    iprop_image_view_ex image;
    if (backend::queryImage(result, image) != IPROP_EX_OK || !backend::rgba8Image(image) ||
        image.byte_count > std::numeric_limits<std::size_t>::max()) {
        throw std::runtime_error("unsupported or invalid generated image");
    }
    return image;
}

struct OutputSlot {
    std::uint32_t index, owner;
    iprop_output_kind_ex kind;
    bool isList;
    std::string name; // Exact UTF-8 bytes, including embedded NUL.
    std::vector<float> values; // Owned leaf copies; empty declarations remain.
    std::vector<iprop_part_snapshot_ex> parts; // Exact effective typed snapshots.
    std::uint32_t count;
};

inline std::vector<OutputSlot> copyOutputs(const iprop_result* result) {
    std::uint32_t count;
    if (iprop_result_output_count(result, &count, nullptr) != IPROP_EX_OK) {
        throw std::runtime_error("iprop_result_output_count failed");
    }
    std::vector<OutputSlot> outputs;
    outputs.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        iprop_output_slot_ex view;
        if (backend::querySlot(result, i, view) != IPROP_EX_OK) throw std::runtime_error("iprop_result_output_slot failed");
        const auto components = backend::outputComponents(view.kind);
        if (view.kind != IPROP_OUTPUT_KIND_PART &&
            (components == 0 || view.element_count > std::numeric_limits<std::size_t>::max() / components)) {
            throw std::runtime_error("unsupported or oversized output");
        }
        OutputSlot slot{view.output_index, view.owner, view.kind, view.is_list != 0, {}, {}, {}, view.element_count};
        if (view.name.byte_count != 0) slot.name.assign(view.name.data, view.name.byte_count);
        if (view.kind == IPROP_OUTPUT_KIND_PART) {
            if (backend::copyParts(result, view, slot.parts) != IPROP_EX_OK) throw std::runtime_error("part snapshot read failed");
        } else {
            iprop_result_output_view_ex old;
            if (backend::queryOutput(result, i, old) != IPROP_EX_OK) throw std::runtime_error("float output read failed");
            slot.values.resize(static_cast<std::size_t>(view.element_count) * components);
            if (backend::copyOutputValues(result, old, slot.values.data()) != IPROP_EX_OK)
                throw std::runtime_error("typed result output read failed");
        }
        outputs.push_back(std::move(slot));
    }
    return outputs;
}

// Owned copies of every image published beside the main one, in result
// order; they survive result_free. Empty for most programs.
inline std::vector<AuxiliaryImage> copyImages(const iprop_result* result) {
    std::vector<AuxiliaryImage> images;
    if (backend::copyAuxImages(result, images) != IPROP_EX_OK) {
        throw std::runtime_error("unsupported or invalid auxiliary image");
    }
    return images;
}

// The auxiliary images a program can publish: the image outputs of its root
// (a normal map and material maps), in kind order.
inline std::vector<DeclaredImage> declaredImages(const iprop_program* program) {
    std::uint32_t count = 0;
    if (iprop_program_aux_image_count(program, &count, nullptr) != IPROP_EX_OK) {
        throw std::runtime_error("iprop_program_aux_image_count failed");
    }
    std::vector<DeclaredImage> images;
    for (std::uint32_t i = 0; i < count; ++i) {
        iprop_aux_image_info_ex info;
        if (iprop_aux_image_info_ex_init(&info, sizeof(info)) != IPROP_EX_OK ||
            iprop_program_aux_image_get(program, i, &info, nullptr) != IPROP_EX_OK) {
            throw std::runtime_error("iprop_program_aux_image_get failed");
        }
        images.push_back({info.image_index, info.kind,
                          info.name.byte_count != 0 ? std::string(info.name.data, info.name.byte_count) : std::string()});
    }
    return images;
}

struct GeneratedResult {
    std::uint32_t width, height;
    std::uint64_t rowStride;
    std::uint32_t pixelFormat, alphaMode, storageOrigin;
    std::vector<std::uint8_t> pixels;
    std::vector<OutputSlot> outputs;
    std::vector<backend::ResultResource> resources;
    iprop_result_stats_ex statistics;
    std::vector<AuxiliaryImage> images;
    // The normal image published with this result, authored or derived.
    const AuxiliaryImage* normal() const { return backend::normalImage(images); }
    // The image of a kind published with this result, or null:
    // IPROP_AUX_IMAGE_NORMAL or a material map (IPROP_AUX_IMAGE_ROUGHNESS,
    // _METALLIC, _AO, _EMISSION). Images are listed in that order.
    const AuxiliaryImage* image(iprop_aux_image_kind kind) const { return backend::findAuxImage(images, kind); }
};

// Optional complete owned handoff for engine integration. Image-only viewers
// can keep using queryImage without copying geometry and raster resources.
inline GeneratedResult copyResult(const iprop_result* result) {
    const auto image = queryImage(result);
    GeneratedResult candidate{};
    candidate.width = image.width; candidate.height = image.height; candidate.rowStride = image.row_stride;
    candidate.pixelFormat = image.pixel_format; candidate.alphaMode = image.alpha_mode; candidate.storageOrigin = image.origin;
    candidate.pixels.assign(image.pixels, image.pixels + image.byte_count);
    candidate.outputs = copyOutputs(result);
    Error error;
    error.check(backend::copyResources(result, candidate.resources, error.get()), "copyResources");
    error.check(iprop_result_stats_ex_init(&candidate.statistics, sizeof(candidate.statistics)), "stats init");
    error.check(iprop_result_query_stats(result, &candidate.statistics, error.get()), "stats query");
    candidate.images = copyImages(result);
    return candidate;
}

// A callable avoids carrying glibc's function attributes into a template
// argument, which GCC rejects under -Werror=ignored-attributes.
struct FileCloser {
    void operator()(std::FILE* file) const noexcept { std::fclose(file); }
};

// Reads a whole file; throws std::runtime_error on failure.
inline std::vector<std::uint8_t> readFile(const std::string& path) {
    const std::unique_ptr<std::FILE, FileCloser> file(std::fopen(path.c_str(), "rb"));
    if (file == nullptr) {
        throw std::runtime_error("cannot open " + path);
    }
    if (std::fseek(file.get(), 0, SEEK_END) != 0) {
        throw std::runtime_error("cannot seek " + path);
    }
    const long size = std::ftell(file.get());
    if (size < 0 || std::fseek(file.get(), 0, SEEK_SET) != 0) {
        throw std::runtime_error("cannot size " + path);
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    const std::size_t got = std::fread(bytes.data(), 1, bytes.size(), file.get());
    if (got != bytes.size()) {
        throw std::runtime_error("short read of " + path);
    }
    return bytes;
}

// Loads and validates the file; throws with the located message on
// failure. The returned handle must be freed by the caller.
inline iprop_program* loadProgram(const std::vector<std::uint8_t>& bytes) {
    Error error;
    iprop_program* program = nullptr;
    error.check(iprop_program_load_ex(bytes.data(), bytes.size(), &program, error.get()),
                "iprop_program_load_ex");
    return program;
}

// Copies metadata through the sized contract; no borrowed views escape.
inline iprop_program_info_ex queryProgram(const iprop_program* program) {
    iprop_program_info_ex info;
    Error error;
    error.check(iprop_program_info_ex_init(&info, sizeof(info)), "iprop_program_info_ex_init");
    error.check(iprop_program_query(program, &info, error.get()), "iprop_program_query");
    return info;
}

// A parameter set holding the program's declared defaults.
inline Parameters createParameters(const iprop_program* program) {
    Error error;
    iprop_parameters* parameters = nullptr;
    error.check(iprop_parameters_create(program, &parameters, error.get()), "iprop_parameters_create");
    return Parameters(parameters, iprop_parameters_free);
}

// Sets one input from text, typed by its declaration: #RRGGBB or #RRGGBBAA
// colours, decimal f32 and decimal u32 (a leading minus stores i32 bits).
inline void setParameter(iprop_parameters* parameters, std::string_view name, std::string_view text) {
    const iprop_utf8_view view{name.data(), static_cast<std::uint32_t>(name.size())};
    Error error;
    iprop_parameter_value_ex current;
    error.check(iprop_parameter_value_ex_init(&current, sizeof(current)), "iprop_parameter_value_ex_init");
    error.check(iprop_parameters_get_named(parameters, view, &current, error.get()), "iprop_parameters_get_named");
    const auto invalid = [&] { return std::runtime_error("invalid value '" + std::string(text) + "' for input " + std::string(name)); };
    const char* end = text.data() + text.size();
    switch (current.type) {
    case IPROP_INPUT_COLOR: {
        if ((text.size() != 7 && text.size() != 9) || text[0] != '#') throw invalid();
        std::uint8_t channels[4] = {0, 0, 0, 255};
        for (std::size_t i = 0; i < (text.size() - 1) / 2; ++i) {
            const char* at = text.data() + 1 + i * 2;
            if (std::from_chars(at, at + 2, channels[i], 16).ptr != at + 2) throw invalid();
        }
        error.check(iprop_parameters_set_color_named(parameters, view,
                    {channels[0], channels[1], channels[2], channels[3]}, error.get()), "iprop_parameters_set_color_named");
        return;
    }
    case IPROP_INPUT_F32: {
        const std::string copy(text);
        char* parsed = nullptr;
        const float value = std::strtof(copy.c_str(), &parsed);
        if (copy.empty() || parsed != copy.c_str() + copy.size()) throw invalid();
        error.check(iprop_parameters_set_f32_named(parameters, view, value, error.get()), "iprop_parameters_set_f32_named");
        return;
    }
    case IPROP_INPUT_U32:
        if (!text.empty() && text[0] == '-') {
            std::int32_t value = 0;
            if (std::from_chars(text.data(), end, value).ptr != end) throw invalid();
            error.check(iprop_parameters_set_i32_named(parameters, view, value, error.get()), "iprop_parameters_set_i32_named");
        } else {
            std::uint32_t value = 0;
            if (std::from_chars(text.data(), end, value).ptr != end) throw invalid();
            error.check(iprop_parameters_set_u32_named(parameters, view, value, error.get()), "iprop_parameters_set_u32_named");
        }
        return;
    default:
        throw std::runtime_error("unsupported input type for " + std::string(name));
    }
}

// The regions a program paints through a host mesh and its regional draws,
// in source order; `present` is false when the root does not enable mesh_regions.
inline backend::MeshContract meshContract(const iprop_program* program) {
    Error error;
    backend::MeshContract contract;
    error.check(backend::copyMeshContract(program, contract, error.get()), "iprop_program_mesh_contract");
    return contract;
}

// Generates one seed tuple from the given parameters,
// or the stored defaults when none are given; throws on failure. The
// returned handle must be freed by the caller. A non-null `derive` asks for a
// derived normal image when the program publishes none of its own, and a
// non-null `mesh` paints the regions of a program with a mesh contract.
inline iprop_result* generate(const iprop_program* program, std::uint32_t seed,
                              const iprop_parameters* parameters = nullptr,
                              std::uint32_t width = 0, std::uint32_t height = 0,
                              ExecutionLimits limits = {}, const DerivedNormal* derive = nullptr,
                              backend::HostMesh* mesh = nullptr) {
    Error error;
    iprop_generate_options_ex options;
    error.check(iprop_generate_options_ex_init(&options, sizeof(options)), "iprop_generate_options_ex_init");
    options.flags = IPROP_GENERATE_PART_OUTPUTS;
    options.seed = seed;
    options.size_x = width; options.size_y = height;
    iprop_execution_limits_ex execution;
    error.check(iprop_execution_limits_ex_init(&execution, sizeof(execution)), "execution init");
    execution.cancellation = limits.cancellation.get();
    iprop_derived_normal_ex request;
    error.check(iprop_derived_normal_ex_init(&request, sizeof(request)), "derived normal init");
    if (derive != nullptr) {
        request.depth = derive->depth; request.rounding = derive->rounding; request.detail = derive->detail;
    }
    iprop_mesh_ex descriptor;
    if (mesh != nullptr && !mesh->descriptor(descriptor))
        throw std::invalid_argument("a mesh needs two UVs per index and six per region triangle");
    iprop_result* result = nullptr;
    // Null requests behave exactly as iprop_generate_controlled.
    error.check(iprop_generate_mesh(program, &options, parameters, &execution, derive != nullptr ? &request : nullptr,
                                    mesh != nullptr ? &descriptor : nullptr, &result, error.get()),
                "iprop_generate_mesh");
    return result;
}

} // namespace iprop::sfml_host
