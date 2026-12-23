// Public WASM generation uses the same checked C API as the native hosts.
// The low-level RGBA view expires on the next call; all typed resources are
// owned JS copies. js/api.js also copies RGBA for independently owned results.
#include <emscripten/bind.h>
#include <emscripten/val.h>
#include <emscripten.h>
#include "part_values.hpp"

#include <bit>
#include <cmath>
#include <type_traits>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using emscripten::val;
using emscripten::EM_VAL;
using u32 = std::uint32_t;
// JS exceptions must never escape through C++ frames: preserve their cleanup
// by converting a failed/throwing cancellation source into native cancellation.
EM_JS(u32, iprop_cancel_js, (EM_VAL handle), {
    try {
        const control = Emval.toValue(handle);
        return ((control.signal && control.signal.aborted) ||
            (control.cancelFlag && Atomics.load(control.cancelFlag, 0) !== 0)) ? 1 : 0;
    } catch (_) { return 1; }
});
namespace {
std::vector<std::uint8_t> g_rgba;

using Program = std::unique_ptr<iprop_program, decltype(&iprop_program_free)>;

class ApiError : public std::runtime_error {
public:
    iprop_error_ex detail;
    ApiError(const iprop_error_ex& error, const char* message) : std::runtime_error(message), detail(error) {
        detail.message_buffer = nullptr;
    }
};
struct Checked {
    iprop_error_ex error{};
    char message[8192]{};
    Checked() {
        iprop_error_ex_init(&error, sizeof(error));
        error.message_buffer = message; error.message_capacity = sizeof(message);
    }
    void operator()(iprop_status_ex status) const { if (status != IPROP_EX_OK) throw ApiError(error, message); }
};
val errorResult(const std::string& message, const iprop_error_ex* detail = nullptr) {
    auto error = val::global("Error").new_(val("iprop: " + message));
    if (detail) {
        error.set("status", detail->status); error.set("reason", detail->reason); error.set("stage", detail->stage);
        error.set("byteOffset", static_cast<double>(detail->byte_offset)); error.set("locationFlags", detail->location_flags);
        error.set("offsetSpace", detail->offset_space); error.set("functionIndex", detail->function_index);
        error.set("pc", detail->pc); error.set("debugLine", detail->debug_line);
        error.set("messageTruncated", detail->message_truncated != 0);
    }
    auto result = val::object(); result.set("__ipropError", error); return result;
}
bool hexDigit(char c, std::uint8_t& out) {
    if (c >= '0' && c <= '9') { out = static_cast<std::uint8_t>(c - '0'); return true; }
    if (c >= 'a' && c <= 'f') { out = static_cast<std::uint8_t>(c - 'a' + 10); return true; }
    if (c >= 'A' && c <= 'F') { out = static_cast<std::uint8_t>(c - 'A' + 10); return true; }
    return false;
}
bool parseColor(const std::string& text, iprop_color_rgba8& color) {
    if ((text.size() != 7 && text.size() != 9) || text[0] != '#') return false;
    std::uint8_t* channels[4] = {&color.r, &color.g, &color.b, &color.a}; color.a = 255;
    for (std::size_t i = 0; i < (text.size() - 1) / 2; ++i) {
        std::uint8_t hi = 0, lo = 0;
        if (!hexDigit(text[1 + i * 2], hi) || !hexDigit(text[2 + i * 2], lo)) return false;
        *channels[i] = static_cast<std::uint8_t>(hi * 16u + lo);
    }
    return true;
}
void readUniforms(const iprop_program* program, iprop_parameters* parameters, val uniforms, Checked& check) {
    if (uniforms.isUndefined() || uniforms.isNull()) return;
    const auto names = emscripten::vecFromJSArray<std::string>(val::global("Object").call<val>("keys", uniforms));
    for (const auto& name : names) {
        u32 index = 0;
        const iprop_utf8_view key{name.data(), static_cast<u32>(name.size())};
        if (iprop_program_input_find(program, key, &index, &check.error) != IPROP_EX_OK)
            throw std::invalid_argument("unknown uniform '" + name + "'");
        iprop_input_info_ex input{}; iprop_input_info_ex_init(&input, sizeof(input));
        check(iprop_program_input_get(program, index, &input, &check.error));
        const auto value = uniforms[name];
        if (input.type == IPROP_INPUT_COLOR) {
            iprop_color_rgba8 color{};
            if (!value.isString() || !parseColor(value.as<std::string>(), color))
                throw std::invalid_argument("uniform '" + name + "' must be a #RRGGBB or #RRGGBBAA colour");
            check(iprop_parameters_set_color(parameters, index, color, &check.error));
        } else if (input.type == IPROP_INPUT_F32) {
            if (!value.isNumber()) throw std::invalid_argument("uniform '" + name + "' must be a number");
            check(iprop_parameters_set_f32(parameters, index, static_cast<float>(value.as<double>()), &check.error));
        } else {
            const double number = value.isNumber() ? value.as<double>() : -1.0;
            if (!(number >= 0.0 && number <= 4294967295.0) || number != static_cast<double>(static_cast<u32>(number)))
                throw std::invalid_argument("uniform '" + name + "' must be an unsigned 32-bit integer");
            check(iprop_parameters_set_u32(parameters, index, static_cast<u32>(number), &check.error));
        }
    }
}
val outputs(const iprop_result* result, Checked& check) {
    u32 count = 0; check(iprop_result_output_count(result, &count, &check.error));
    auto list = val::array();
    for (u32 i = 0; i < count; ++i) {
        iprop_output_slot_ex slot{}; check(iprop::backend::querySlot(result, i, slot, &check.error));
        auto entry = val::object(), points = val::array(), rects = val::array(), circles = val::array();
        auto valueBits = val::array(), parts = val::array();
        entry.set("index", slot.output_index); entry.set("owner", slot.owner);
        entry.set("name", slot.name.byte_count ? std::string(slot.name.data, slot.name.byte_count) : std::string());
        entry.set("isList", slot.is_list != 0); entry.set("kind", slot.kind); entry.set("count", slot.element_count);
        if (slot.kind == IPROP_OUTPUT_KIND_PART) {
            std::vector<iprop_part_snapshot_ex> records;
            check(iprop::backend::copyParts(result, slot, records, &check.error));
            for (const auto& p : records) parts.call<void>("push", iprop::html5::part(p));
        } else {
            iprop_result_output_view_ex old{}; check(iprop::backend::queryOutput(result, i, old, &check.error));
            const auto stride = iprop::backend::outputComponents(slot.kind);
            const char* names[] = {"x", "y", slot.kind == IPROP_OUTPUT_KIND_RECT ? "w" : "r", "h"};
            for (u32 k = 0; k < slot.element_count; ++k) {
                auto value = val::object(), bits = val::object();
                for (u32 c = 0; c < stride; ++c) {
                    const float f = old.values[static_cast<std::size_t>(k) * stride + c];
                    bits.set(names[c], std::bit_cast<u32>(f)); value.set(names[c], f);
                }
                valueBits.call<void>("push", bits);
                if (slot.kind == IPROP_OUTPUT_KIND_POINT) points.call<void>("push", value);
                else if (slot.kind == IPROP_OUTPUT_KIND_RECT) rects.call<void>("push", value);
                else circles.call<void>("push", value);
            }
        }
        entry.set("valueBits", valueBits); entry.set("points", points); entry.set("rects", rects);
        entry.set("circles", circles); entry.set("parts", parts); list.call<void>("push", entry);
    }
    return list;
}
// Images published beside the main one, as owned JS copies in result order.
val auxImages(const iprop_result* result, Checked& check) {
    std::vector<iprop::backend::AuxImage> images;
    check(iprop::backend::copyAuxImages(result, images, &check.error));
    auto list = val::array();
    for (const auto& image : images) {
        const auto& info = image.info;
        auto entry = val::object();
        entry.set("index", info.image_index); entry.set("kind", info.kind); entry.set("source", info.source);
        entry.set("name", image.name); entry.set("width", info.width); entry.set("height", info.height);
        entry.set("rowStride", static_cast<double>(info.row_stride)); entry.set("pixelFormat", info.pixel_format);
        entry.set("alphaMode", info.alpha_mode); entry.set("storageOrigin", info.origin);
        // slice() detaches storage from both the C result and the WASM heap.
        entry.set("data", val(emscripten::typed_memory_view(image.pixels.size(), image.pixels.data())).call<val>("slice"));
        list.call<void>("push", entry);
    }
    return list;
}
// Whether a JS value is an object or array whose properties can be read.
bool isObject(val value) { return !value.isNull() && value.typeOf().as<std::string>() == "object"; }
// A JS array or typed array of numbers, copied. Indices must be whole numbers
// in 0..2^32-1; a cast of anything else would be undefined behaviour.
template<class T> std::vector<T> numbers(val source, const char* name) {
    if (!isObject(source) || !source["length"].isNumber())
        throw std::invalid_argument(std::string("mesh.") + name + " must be an array");
    const auto length = source["length"].as<std::size_t>();
    std::vector<T> values(length);
    for (std::size_t i = 0; i < length; ++i) {
        const auto value = source[i];
        if (!value.isNumber()) throw std::invalid_argument(std::string("mesh.") + name + " must hold numbers");
        const double number = value.as<double>();
        if constexpr (std::is_integral_v<T>) {
            if (!(number >= 0 && number <= 4294967295.0 && std::floor(number) == number))
                throw std::invalid_argument(std::string("mesh.") + name + " must hold whole numbers in 0..4294967295");
        }
        values[i] = static_cast<T>(number);
    }
    return values;
}
// module_api.js passes null or {indices, uvs, regions: [{name, triangles, uvs}]}.
void readMesh(val source, iprop::backend::HostMesh& mesh) {
    mesh.indices = numbers<u32>(source["indices"], "indices");
    mesh.uvs = numbers<float>(source["uvs"], "uvs");
    const auto regions = source["regions"];
    if (!isObject(regions) || !regions["length"].isNumber())
        throw std::invalid_argument("mesh.regions must be an array");
    for (std::size_t r = 0, count = regions["length"].as<std::size_t>(); r < count; ++r) {
        const auto region = regions[r];
        if (!isObject(region)) throw std::invalid_argument("mesh regions must be objects");
        if (!region["name"].isString()) throw std::invalid_argument("mesh region name must be a string");
        mesh.regions.push_back({region["name"].as<std::string>(), numbers<u32>(region["triangles"], "regions[].triangles"),
                                numbers<float>(region["uvs"], "regions[].uvs")});
    }
}
} // namespace

namespace {
// A file's bytes, copied out of JavaScript; at least one, so that an empty
// file has an address too.
struct File {
    std::vector<std::uint8_t> bytes;
    std::size_t length = 0;
    explicit File(val source) : length(source["byteLength"].as<std::size_t>()) {
        bytes.resize(length ? length : 1);
        val(emscripten::typed_memory_view(length, bytes.data())).call<void>("set", source);
    }
    bool operator==(const File&) const = default;
    Program load() const {
        Checked check;
        iprop_program* program = nullptr; check(iprop_program_load_ex(bytes.data(), length, &program, &check.error));
        return {program, iprop_program_free};
    }
};
struct Loaded { File file; Program program; };
std::shared_ptr<const Loaded> g_recent;

// A program's handle in JavaScript is its address.
val handleOf(const iprop_program* program) { return val(static_cast<u32>(reinterpret_cast<std::uintptr_t>(program))); }
iprop_program* programOf(u32 handle) { return reinterpret_cast<iprop_program*>(static_cast<std::uintptr_t>(handle)); }
} // namespace

// Loads a program that lives until freeProgram.
val loadProgram(val fileBytes) {
    try { return handleOf(File(fileBytes).load().release()); }
    catch (const ApiError& error) { return errorResult(error.what(), &error.detail); }
    catch (const std::exception& error) { return errorResult(error.what()); }
}
void freeProgram(u32 handle) { iprop_program_free(programOf(handle)); }
// The program of a caller that passes bytes with every call. The last one
// stays loaded, so the same bytes are loaded once.
val recentProgram(val fileBytes) {
    try {
        File file(fileBytes);
        if (!g_recent || !(g_recent->file == file)) {
            auto program = file.load();
            g_recent = std::make_shared<const Loaded>(Loaded{std::move(file), std::move(program)});
        }
        return handleOf(g_recent->program.get());
    } catch (const ApiError& error) { return errorResult(error.what(), &error.detail); }
      catch (const std::exception& error) { return errorResult(error.what()); }
}

// The root's mesh-region contract, or null when it does not enable mesh_regions.
val meshContract(u32 handle) {
    try {
        Checked check;
        iprop::backend::MeshContract contract;
        check(iprop::backend::copyMeshContract(programOf(handle), contract, &check.error));
        if (!contract.present) return val::null();
        auto regions = val::array(), draws = val::array();
        for (const auto& region : contract.regions) {
            auto entry = val::object();
            entry.set("name", region.name); entry.set("optional", region.optional);
            regions.call<void>("push", entry);
        }
        for (const auto& draw : contract.draws) {
            auto entry = val::object();
            entry.set("region", draw.region); entry.set("width", draw.width); entry.set("height", draw.height);
            draws.call<void>("push", entry);
        }
        auto object = val::object();
        object.set("regions", regions); object.set("draws", draws);
        return object;
    } catch (const ApiError& error) { return errorResult(error.what(), &error.detail); }
      catch (const std::exception& error) { return errorResult(error.what()); }
}

val generate(u32 handle, u32 seed, u32 sizeX, u32 sizeY, val uniforms, val execution, val derived, val meshSource) {
    try {
        Checked check;
        const iprop_program* const program = programOf(handle);
        // Reading `uniforms` may run a getter that generates from other bytes.
        const auto kept = g_recent;
        iprop_parameters* rawParameters = nullptr;
        check(iprop_parameters_create(program, &rawParameters, &check.error));
        const std::unique_ptr<iprop_parameters, decltype(&iprop_parameters_free)> parameters(rawParameters, iprop_parameters_free);
        readUniforms(program, parameters.get(), uniforms, check);
        iprop_generate_options_ex options{}; iprop_generate_options_ex_init(&options, sizeof(options));
        options.flags = IPROP_GENERATE_PART_OUTPUTS; options.seed = seed; options.size_x = sizeX; options.size_y = sizeY;
        // module_api.js passes null or {signal, cancelFlag}; both are polled.
        iprop_execution_limits_ex limits{}; iprop_execution_limits_ex_init(&limits, sizeof(limits));
        if (!execution.isUndefined() && !execution.isNull()) {
            limits.poll_context = &execution;
            limits.poll = [](void* context) -> u32 { return iprop_cancel_js(static_cast<val*>(context)->as_handle()); };
        }
        // module_api.js passes null or three numbers; the C API checks their ranges.
        iprop_derived_normal_ex request{}; iprop_derived_normal_ex_init(&request, sizeof(request));
        const bool derive = !derived.isUndefined() && !derived.isNull();
        if (derive) {
            const auto field = [&](const char* name) {
                const auto value = derived[name];
                if (value.isUndefined()) return 0.0f;
                if (!value.isNumber()) throw std::invalid_argument(std::string("deriveNormal.") + name + " must be a number");
                return static_cast<float>(value.as<double>());
            };
            request.depth = field("depth"); request.rounding = field("rounding"); request.detail = field("detail");
        }
        iprop::backend::HostMesh hostMesh;
        iprop_mesh_ex mesh{};
        const bool meshed = !meshSource.isUndefined() && !meshSource.isNull();
        if (meshed) {
            readMesh(meshSource, hostMesh);
            if (!hostMesh.descriptor(mesh))
                throw std::invalid_argument("mesh.uvs must hold two numbers per index and a region's uvs six per triangle");
        }
        iprop_result* rawResult = nullptr;
        check(iprop_generate_mesh(program, &options, parameters.get(), &limits,
                                  derive ? &request : nullptr, meshed ? &mesh : nullptr, &rawResult, &check.error));
        const std::unique_ptr<iprop_result, decltype(&iprop_result_free)> result(rawResult, iprop_result_free);
        iprop_image_view_ex image{}; check(iprop::backend::queryImage(result.get(), image, &check.error));
        g_rgba.assign(image.pixels, image.pixels + image.byte_count);
        std::vector<iprop::backend::ResultResource> stores;
        check(iprop::backend::copyResources(result.get(), stores, &check.error));
        auto object = val::object();
        object.set("width", image.width); object.set("height", image.height);
        object.set("rowStride", static_cast<double>(image.row_stride)); object.set("pixelFormat", image.pixel_format);
        object.set("alphaMode", image.alpha_mode); object.set("storageOrigin", image.origin);
        object.set("outputs", outputs(result.get(), check)); object.set("resources", iprop::html5::resources(stores));
        object.set("images", auxImages(result.get(), check));
        object.set("data", val(emscripten::typed_memory_view(g_rgba.size(), g_rgba.data())));
        return object;
    // Return normally through the WASM/C++ frames, including catch cleanup.
    // module_api.js throws the owned JS Error only after this call completes.
    } catch (const ApiError& error) { return errorResult(error.what(), &error.detail); }
      catch (const std::exception& error) { return errorResult(error.what()); }
}
EMSCRIPTEN_BINDINGS(iprop) {
    emscripten::function("_loadProgram", &loadProgram);
    emscripten::function("_freeProgram", &freeProgram);
    emscripten::function("_recentProgram", &recentProgram);
    emscripten::function("_generate", &generate);
    emscripten::function("_meshContract", &meshContract);
}
