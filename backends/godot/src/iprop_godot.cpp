// The GDExtension implementation (see iprop_godot.hpp).

#include "iprop_godot.hpp"
#include "part_values.hpp"
#include "../../ResultQueries.hpp"

#include <godot_cpp/classes/canvas_texture.hpp>
#include <godot_cpp/classes/file_access.hpp>
#include <godot_cpp/classes/image_texture.hpp>
#include <godot_cpp/classes/texture2d.hpp>
#include <godot_cpp/variant/utility_functions.hpp>

#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

using namespace godot;

namespace iprop_godot {

namespace {

// Godot's UTF-8 parser stops at embedded NUL even with an explicit length.
// Decode bounded non-NUL segments with its parser, then store each U+0000
// directly in the length-counted String. No UTF-8 decoder is duplicated here.
bool decodeName(iprop_utf8_view view, String& name) {
    if (view.byte_count == 0) return true;
    if (std::memchr(view.data, 0, view.byte_count) == nullptr) {
        return name.parse_utf8(view.data, view.byte_count) == OK;
    }
    if (name.resize(static_cast<int64_t>(view.byte_count) + 1) != OK) return false;
    char32_t* target = name.ptrw();
    int64_t used = 0;
    uint32_t begin = 0;
    while (begin < view.byte_count) {
        const char* zero = static_cast<const char*>(std::memchr(view.data + begin, 0, view.byte_count - begin));
        const auto end = zero == nullptr ? view.byte_count : static_cast<uint32_t>(zero - view.data);
        if (end != begin) {
            String segment;
            if (segment.parse_utf8(view.data + begin, end - begin) != OK) return false;
            std::memcpy(target + used, segment.ptr(), static_cast<size_t>(segment.length()) * sizeof(char32_t));
            used += segment.length();
        }
        if (zero == nullptr) break;
        target[used++] = 0;
        begin = end + 1;
    }
    target[used] = 0; // String::resize requires the caller to terminate storage.
    return name.resize(used + 1) == OK;
}

// A structured C API error with its own message buffer.
class Failure {
public:
    Failure() {
        iprop_error_ex_init(&error_, sizeof(error_));
        error_.message_buffer = message_;
        error_.message_capacity = sizeof(message_);
    }
    Failure(const Failure&) = delete;
    Failure& operator=(const Failure&) = delete;

    iprop_error_ex* get() { return &error_; }
    Dictionary details() const {
        Dictionary result;
        result["status"] = static_cast<int64_t>(error_.status);
        result["reason"] = static_cast<int64_t>(error_.reason);
        result["stage"] = static_cast<int64_t>(error_.stage);
        result["location_flags"] = static_cast<int64_t>(error_.location_flags);
        result["pc"] = static_cast<int64_t>(error_.pc);
        result["message"] = String::utf8(message_);
        return result;
    }

    // Prints "iprop: <operation> failed: <message> (reason N)".
    void print(const char* operation, const char* fallback = "unknown error") const {
        UtilityFunctions::printerr("iprop: ", operation, " failed: ",
            String::utf8(message_[0] != '\0' ? message_ : fallback),
            " (reason ", static_cast<int64_t>(error_.reason), ")");
    }

private:
    iprop_error_ex error_;
    char message_[512] = {};
};

const char* typeName(iprop_input_type type) {
    switch (type) {
    case IPROP_INPUT_COLOR: return "color";
    case IPROP_INPUT_F32: return "f32";
    default: return "u32";
    }
}

Variant inputValue(iprop_input_type type, iprop_color_rgba8 color, float f32, uint32_t u32) {
    switch (type) {
    case IPROP_INPUT_COLOR: return Color::from_rgba8(color.r, color.g, color.b, color.a);
    case IPROP_INPUT_F32: return f32;
    default: return static_cast<int64_t>(u32);
    }
}

} // namespace

void IpropCancellation::_bind_methods() {
    ClassDB::bind_method(D_METHOD("is_valid"), &IpropCancellation::is_valid);
    ClassDB::bind_method(D_METHOD("cancel"), &IpropCancellation::cancel);
    ClassDB::bind_method(D_METHOD("is_cancelled"), &IpropCancellation::is_cancelled);
}
IpropCancellation::IpropCancellation() {
    Failure failure;
    if (iprop_cancellation_create(&token_, failure.get()) != IPROP_EX_OK)
        failure.print("cancellation setup");
}
IpropCancellation::~IpropCancellation() { iprop_cancellation_free(token_); }

// ---- IpropAsset -----------------------------------------------------------

void IpropAsset::_bind_methods() {
    ClassDB::bind_method(D_METHOD("load_file", "path"), &IpropAsset::load_file);
    ClassDB::bind_method(D_METHOD("is_loaded"), &IpropAsset::is_loaded);
    ClassDB::bind_method(D_METHOD("get_inputs"), &IpropAsset::get_inputs);
    ClassDB::bind_method(D_METHOD("set_input", "name", "value"), &IpropAsset::set_input);
    ClassDB::bind_method(D_METHOD("reset_inputs"), &IpropAsset::reset_inputs);
    ClassDB::bind_method(D_METHOD("generate", "seed", "width", "height", "limits"),
                         &IpropAsset::generate, DEFVAL(0), DEFVAL(0), DEFVAL(Dictionary()));
    ClassDB::bind_method(D_METHOD("get_size"), &IpropAsset::get_size);
    ClassDB::bind_method(D_METHOD("get_origin"), &IpropAsset::get_origin);
    ClassDB::bind_method(D_METHOD("get_outputs"), &IpropAsset::get_outputs);
    ClassDB::bind_method(D_METHOD("get_part_outputs"), &IpropAsset::get_part_outputs);
    ClassDB::bind_method(D_METHOD("get_output_slots"), &IpropAsset::get_output_slots);
    ClassDB::bind_method(D_METHOD("get_resources"), &IpropAsset::get_resources);
    ClassDB::bind_method(D_METHOD("get_last_error"), &IpropAsset::get_last_error);
    ClassDB::bind_method(D_METHOD("get_resource", "id"), &IpropAsset::get_resource);
    ClassDB::bind_method(D_METHOD("get_declared_images"), &IpropAsset::get_declared_images);
    ClassDB::bind_method(D_METHOD("get_images"), &IpropAsset::get_images);
    ClassDB::bind_method(D_METHOD("get_normal_image"), &IpropAsset::get_normal_image);
    ClassDB::bind_method(D_METHOD("get_image", "kind"), &IpropAsset::get_image);
    ClassDB::bind_method(D_METHOD("set_derive_normal", "enabled"), &IpropAsset::set_derive_normal);
    ClassDB::bind_method(D_METHOD("get_derive_normal"), &IpropAsset::get_derive_normal);
    ClassDB::bind_method(D_METHOD("set_normal_depth", "value"), &IpropAsset::set_normal_depth);
    ClassDB::bind_method(D_METHOD("get_normal_depth"), &IpropAsset::get_normal_depth);
    ClassDB::bind_method(D_METHOD("set_normal_rounding", "value"), &IpropAsset::set_normal_rounding);
    ClassDB::bind_method(D_METHOD("get_normal_rounding"), &IpropAsset::get_normal_rounding);
    ClassDB::bind_method(D_METHOD("set_normal_detail", "value"), &IpropAsset::set_normal_detail);
    ClassDB::bind_method(D_METHOD("get_normal_detail"), &IpropAsset::get_normal_detail);
    ClassDB::bind_method(D_METHOD("get_mesh_contract"), &IpropAsset::get_mesh_contract);
    ClassDB::bind_method(D_METHOD("set_mesh", "mesh"), &IpropAsset::set_mesh);
    ClassDB::bind_method(D_METHOD("get_mesh"), &IpropAsset::get_mesh);
    BIND_CONSTANT(IMAGE_NORMAL);
    BIND_CONSTANT(IMAGE_ROUGHNESS);
    BIND_CONSTANT(IMAGE_METALLIC);
    BIND_CONSTANT(IMAGE_AO);
    BIND_CONSTANT(IMAGE_EMISSION);
    BIND_CONSTANT(IMAGE_TRANSMISSION);
    BIND_CONSTANT(IMAGE_SUBSURFACE);
    BIND_CONSTANT(IMAGE_THICKNESS);
    BIND_CONSTANT(IMAGE_CLEARCOAT);
    BIND_CONSTANT(IMAGE_CLEARCOAT_ROUGHNESS);
    BIND_CONSTANT(IMAGE_SPECULAR);
    BIND_CONSTANT(IMAGE_ANISOTROPY);
    BIND_CONSTANT(SOURCE_AUTHORED);
    BIND_CONSTANT(SOURCE_DERIVED);

    ADD_PROPERTY(PropertyInfo(Variant::VECTOR2I, "size"), "", "get_size");
    ADD_PROPERTY(PropertyInfo(Variant::VECTOR2, "origin"), "", "get_origin");
    ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "inputs"), "", "get_inputs");
    ADD_PROPERTY(PropertyInfo(Variant::DICTIONARY, "outputs"), "",
                 "get_outputs");
    ADD_PROPERTY(PropertyInfo(Variant::DICTIONARY, "part_outputs"), "",
                 "get_part_outputs");
    ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "output_slots"), "",
                 "get_output_slots");
    ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "resources"), "", "get_resources");
    ADD_PROPERTY(PropertyInfo(Variant::DICTIONARY, "last_error"), "", "get_last_error");
    ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "declared_images"), "", "get_declared_images");
    ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "images"), "", "get_images");
    ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "normal_image", PROPERTY_HINT_RESOURCE_TYPE, "Image"), "", "get_normal_image");
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "derive_normal"), "set_derive_normal", "get_derive_normal");
    ADD_PROPERTY(PropertyInfo(Variant::DICTIONARY, "mesh_contract"), "", "get_mesh_contract");
    ADD_PROPERTY(PropertyInfo(Variant::DICTIONARY, "mesh"), "set_mesh", "get_mesh");
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "normal_depth"), "set_normal_depth", "get_normal_depth");
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "normal_rounding"), "set_normal_rounding", "get_normal_rounding");
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "normal_detail"), "set_normal_detail", "get_normal_detail");
}

IpropAsset::IpropAsset() = default;

IpropAsset::~IpropAsset() {
    iprop_parameters_free(parameters_);
    iprop_program_free(program_);
}

Error IpropAsset::load_file(const String& path) {
    if (!FileAccess::file_exists(path)) {
        UtilityFunctions::printerr("iprop: no such file: ", path);
        return ERR_FILE_NOT_FOUND;
    }
    const PackedByteArray bytes = FileAccess::get_file_as_bytes(path);
    if (bytes.is_empty()) {
        UtilityFunctions::printerr("iprop: empty file: ", path);
        return ERR_INVALID_DATA;
    }
    Failure failure;
    iprop_program* loaded = nullptr;
    if (iprop_program_load_ex(bytes.ptr(), static_cast<uint64_t>(bytes.size()), &loaded,
                              failure.get()) != IPROP_EX_OK) {
        failure.print("load");
        return ERR_INVALID_DATA;
    }
    std::unique_ptr<iprop_program, decltype(&iprop_program_free)> candidate(loaded, iprop_program_free);
    iprop_program_info_ex meta;
    if (iprop_program_info_ex_init(&meta, sizeof(meta)) != IPROP_EX_OK ||
        iprop_program_query(candidate.get(), &meta, failure.get()) != IPROP_EX_OK) {
        failure.print("metadata query");
        return ERR_INVALID_DATA;
    }
    iprop_parameters* parameters = nullptr;
    if (iprop_parameters_create(candidate.get(), &parameters, failure.get()) != IPROP_EX_OK) {
        failure.print("parameter setup");
        return ERR_INVALID_DATA;
    }
    iprop_parameters_free(parameters_);
    iprop_program_free(program_);
    parameters_ = parameters;
    program_ = candidate.release();
    // Replace shared containers; retained previous results must survive reload.
    outputs_ = Dictionary();
    part_outputs_ = Dictionary();
    output_slots_ = Array();
    resources_ = Array();
    last_error_ = Dictionary();
    images_ = Array();
    normal_ = Ref<Image>();
    size_ = Vector2i(static_cast<int>(meta.size_x),
                     static_cast<int>(meta.size_y));
    origin_ = Vector2(meta.origin_x, meta.origin_y);
    emit_changed();
    return OK;
}

Array IpropAsset::get_inputs() const {
    Array inputs;
    if (program_ == nullptr) return inputs;
    Failure failure;
    uint32_t count = 0;
    if (iprop_program_input_count(program_, &count, failure.get()) != IPROP_EX_OK) {
        failure.print("input query");
        return inputs;
    }
    for (uint32_t i = 0; i < count; ++i) {
        iprop_input_info_ex info;
        iprop_parameter_value_ex value;
        String name;
        if (iprop_input_info_ex_init(&info, sizeof(info)) != IPROP_EX_OK ||
            iprop_parameter_value_ex_init(&value, sizeof(value)) != IPROP_EX_OK ||
            iprop_program_input_get(program_, i, &info, failure.get()) != IPROP_EX_OK ||
            iprop_parameters_get(parameters_, info.input_index, &value, failure.get()) != IPROP_EX_OK ||
            !decodeName(info.name, name)) {
            failure.print("input query");
            return Array();
        }
        Dictionary entry;
        entry["index"] = static_cast<int64_t>(info.input_index);
        entry["name"] = name;
        entry["type"] = typeName(info.type);
        entry["default"] = inputValue(info.type, info.color_default, info.f32_default, info.u32_default);
        entry["value"] = inputValue(value.type, value.color, value.f32, value.u32);
        inputs.append(entry);
    }
    return inputs;
}

Error IpropAsset::set_input(const String& name, const Variant& value) {
    if (parameters_ == nullptr) {
        UtilityFunctions::printerr("iprop: set_input before load_file");
        return ERR_UNCONFIGURED;
    }
    const CharString bytes = name.utf8();
    const iprop_utf8_view view{bytes.get_data(), static_cast<uint32_t>(bytes.length())};
    Failure failure;
    iprop_parameter_value_ex current;
    if (iprop_parameter_value_ex_init(&current, sizeof(current)) != IPROP_EX_OK ||
        iprop_parameters_get_named(parameters_, view, &current, failure.get()) != IPROP_EX_OK) {
        failure.print("set_input");
        return ERR_INVALID_PARAMETER;
    }
    // The declared type picks the setter; u32 inputs also take negative i32 bits.
    const Variant::Type kind = value.get_type();
    iprop_status_ex status;
    if (current.type == IPROP_INPUT_COLOR && kind == Variant::COLOR) {
        const Color color = value;
        const iprop_color_rgba8 rgba{static_cast<uint8_t>(color.get_r8()), static_cast<uint8_t>(color.get_g8()),
                                     static_cast<uint8_t>(color.get_b8()), static_cast<uint8_t>(color.get_a8())};
        status = iprop_parameters_set_color_named(parameters_, view, rgba, failure.get());
    } else if (current.type == IPROP_INPUT_F32 && (kind == Variant::FLOAT || kind == Variant::INT)) {
        status = iprop_parameters_set_f32_named(parameters_, view, static_cast<float>(static_cast<double>(value)),
                                                failure.get());
    } else if (const int64_t number = kind == Variant::INT ? static_cast<int64_t>(value) : -1;
               current.type == IPROP_INPUT_U32 && kind == Variant::INT &&
               number >= std::numeric_limits<int32_t>::min() && number <= std::numeric_limits<uint32_t>::max()) {
        status = number < 0
            ? iprop_parameters_set_i32_named(parameters_, view, static_cast<int32_t>(number), failure.get())
            : iprop_parameters_set_u32_named(parameters_, view, static_cast<uint32_t>(number), failure.get());
    } else {
        const char* expected = current.type == IPROP_INPUT_COLOR ? "a Color"
                             : current.type == IPROP_INPUT_F32   ? "a number"
                                                                 : "an int in -2147483648..4294967295";
        UtilityFunctions::printerr("iprop: set_input failed: ", name, " takes ", expected);
        return ERR_INVALID_PARAMETER;
    }
    if (status != IPROP_EX_OK) {
        failure.print("set_input");
        return ERR_INVALID_PARAMETER;
    }
    emit_changed();
    return OK;
}

Ref<Image> IpropAsset::get_image(int64_t kind) const {
    for (int64_t i = 0; i < images_.size(); ++i) {
        const Dictionary entry = images_[i];
        if (static_cast<int64_t>(entry["kind"]) == kind) return entry["image"];
    }
    return Ref<Image>();
}

Array IpropAsset::get_declared_images() const {
    Array images;
    if (program_ == nullptr) return images;
    Failure failure;
    uint32_t count = 0;
    if (iprop_program_aux_image_count(program_, &count, failure.get()) != IPROP_EX_OK) {
        failure.print("image query");
        return images;
    }
    for (uint32_t i = 0; i < count; ++i) {
        iprop_aux_image_info_ex info;
        String name;
        if (iprop_aux_image_info_ex_init(&info, sizeof(info)) != IPROP_EX_OK ||
            iprop_program_aux_image_get(program_, i, &info, failure.get()) != IPROP_EX_OK ||
            !decodeName(info.name, name)) {
            failure.print("image query");
            return Array();
        }
        Dictionary entry;
        entry["index"] = static_cast<int64_t>(info.image_index);
        entry["kind"] = static_cast<int64_t>(info.kind);
        entry["name"] = name;
        images.append(entry);
    }
    return images;
}

Dictionary IpropAsset::get_mesh_contract() const {
    Dictionary contract;
    if (program_ == nullptr) return contract;
    Failure failure;
    iprop::backend::MeshContract copied;
    if (iprop::backend::copyMeshContract(program_, copied, failure.get()) != IPROP_EX_OK) {
        failure.print("mesh contract query");
        return contract;
    }
    if (!copied.present) return contract;
    Array regions, draws;
    for (const auto& region : copied.regions) {
        Dictionary entry;
        String name;
        if (!decodeName({region.name.data(), static_cast<uint32_t>(region.name.size())}, name)) return Dictionary();
        entry["name"] = name;
        entry["optional"] = region.optional;
        regions.push_back(entry);
    }
    for (const auto& draw : copied.draws) {
        Dictionary entry;
        entry["region"] = static_cast<int64_t>(draw.region);
        entry["width"] = static_cast<int64_t>(draw.width);
        entry["height"] = static_cast<int64_t>(draw.height);
        draws.push_back(entry);
    }
    contract["regions"] = regions;
    contract["draws"] = draws;
    return contract;
}

void IpropAsset::set_mesh(const Dictionary& mesh) {
    mesh_ = mesh.duplicate(true);
    emit_changed();
}

void IpropAsset::set_derive_normal(bool enabled) {
    if (derive_normal_ == enabled) return;
    derive_normal_ = enabled;
    emit_changed();
}

void IpropAsset::set_normal_depth(double value) {
    if (normal_depth_ == value) return;
    normal_depth_ = value;
    emit_changed();
}

void IpropAsset::set_normal_rounding(double value) {
    if (normal_rounding_ == value) return;
    normal_rounding_ = value;
    emit_changed();
}

void IpropAsset::set_normal_detail(double value) {
    if (normal_detail_ == value) return;
    normal_detail_ = value;
    emit_changed();
}

Error IpropAsset::reset_inputs() {
    if (parameters_ == nullptr) {
        UtilityFunctions::printerr("iprop: reset_inputs before load_file");
        return ERR_UNCONFIGURED;
    }
    Failure failure;
    if (iprop_parameters_reset(parameters_, failure.get()) != IPROP_EX_OK) {
        failure.print("reset_inputs");
        return FAILED;
    }
    emit_changed();
    return OK;
}

Ref<Image> IpropAsset::generate(int64_t seed, int64_t width, int64_t height, const Dictionary& limits) {
    last_error_ = Dictionary();
    const auto invalid = [&](const char* message) -> Ref<Image> {
        last_error_["status"] = static_cast<int64_t>(IPROP_EX_E_ARGUMENT);
        last_error_["reason"] = static_cast<int64_t>(IPROP_REASON_INVALID_ARGUMENT);
        last_error_["stage"] = static_cast<int64_t>(IPROP_STAGE_ARGUMENTS);
        last_error_["location_flags"] = 0;
        last_error_["pc"] = 0;
        last_error_["message"] = message;
        UtilityFunctions::printerr("iprop: ", message);
        return {};
    };
    iprop_execution_limits_ex execution;
    iprop_execution_limits_ex_init(&execution, sizeof(execution));
    Ref<IpropCancellation> cancellation;
    const Array keys = limits.keys();
    for (int64_t i = 0; i < keys.size(); ++i) {
        const Variant key = keys[i];
        if (key.get_type() != Variant::STRING && key.get_type() != Variant::STRING_NAME)
            return invalid("execution limit keys must be strings");
        const String name = key;
        const Variant value = limits[key];
        if (name == "cancellation") {
            if (value.get_type() != Variant::OBJECT)
                return invalid("cancellation requires IpropCancellation");
            cancellation = Ref<IpropCancellation>(Object::cast_to<IpropCancellation>(static_cast<Object*>(value)));
            if (cancellation.is_null() || !cancellation->is_valid())
                return invalid("cancellation requires a valid IpropCancellation");
            execution.cancellation = cancellation->handle();
        } else return invalid("unknown execution limit");
    }
    if (width < 0 || height < 0 || width > UINT32_MAX || height > UINT32_MAX) {
        return invalid("width/height must be in 0..4294967295");
    }
    const auto validU32 = [](int64_t value) {
        return value >= 0 && value <= std::numeric_limits<uint32_t>::max();
    };
    if (!validU32(seed)) {
        return invalid("seed must fit u32");
    }
    if (program_ == nullptr) {
        return invalid("generate before load_file");
    }
    iprop_generate_options_ex options;
    iprop_generate_options_ex_init(&options, sizeof(options));
    options.flags = IPROP_GENERATE_PART_OUTPUTS;
    options.seed = static_cast<uint32_t>(seed);
    options.size_x = static_cast<uint32_t>(width);
    options.size_y = static_cast<uint32_t>(height);
    // The C API checks the request's ranges; a null request derives nothing.
    iprop_derived_normal_ex request;
    iprop_derived_normal_ex_init(&request, sizeof(request));
    request.depth = static_cast<float>(normal_depth_);
    request.rounding = static_cast<float>(normal_rounding_);
    request.detail = static_cast<float>(normal_detail_);
    // The host mesh, copied out of its packed arrays; the C API checks the rest.
    iprop::backend::HostMesh hostMesh;
    iprop_mesh_ex mesh;
    const bool meshed = !mesh_.is_empty();
    if (meshed) {
        if (mesh_.get("indices", Variant()).get_type() != Variant::PACKED_INT32_ARRAY ||
            mesh_.get("uvs", Variant()).get_type() != Variant::PACKED_FLOAT32_ARRAY ||
            mesh_.get("regions", Variant()).get_type() != Variant::ARRAY)
            return invalid("mesh needs indices (PackedInt32Array), uvs (PackedFloat32Array) and regions (Array)");
        const PackedInt32Array indices = mesh_["indices"];
        const PackedFloat32Array uvs = mesh_["uvs"];
        for (int64_t i = 0; i < indices.size(); ++i) {
            if (indices[i] < 0) return invalid("mesh indices must not be negative");
            hostMesh.indices.push_back(static_cast<uint32_t>(indices[i]));
        }
        hostMesh.uvs.assign(uvs.ptr(), uvs.ptr() + uvs.size());
        const Array regions = mesh_["regions"];
        for (int64_t r = 0; r < regions.size(); ++r) {
            if (regions[r].get_type() != Variant::DICTIONARY) return invalid("mesh regions must be dictionaries");
            const Dictionary region = regions[r];
            if (region.get("name", Variant()).get_type() != Variant::STRING ||
                region.get("triangles", Variant()).get_type() != Variant::PACKED_INT32_ARRAY ||
                region.get("uvs", Variant()).get_type() != Variant::PACKED_FLOAT32_ARRAY)
                return invalid("a mesh region needs name (String), triangles (PackedInt32Array) and uvs (PackedFloat32Array)");
            const String regionName = region["name"];
            const CharString name = regionName.utf8();
            const PackedInt32Array triangles = region["triangles"];
            const PackedFloat32Array local = region["uvs"];
            iprop::backend::HostMeshRegion copied{std::string(name.get_data(), static_cast<std::size_t>(name.length())), {}, {}};
            for (int64_t t = 0; t < triangles.size(); ++t) {
                if (triangles[t] < 0) return invalid("mesh triangles must not be negative");
                copied.triangles.push_back(static_cast<uint32_t>(triangles[t]));
            }
            copied.uvs.assign(local.ptr(), local.ptr() + local.size());
            hostMesh.regions.push_back(std::move(copied));
        }
        if (!hostMesh.descriptor(mesh)) return invalid("a mesh needs two UVs per index and six per region triangle");
    }
    Failure failure;
    iprop_result* result = nullptr;
    if (iprop_generate_mesh(program_, &options, parameters_, &execution, derive_normal_ ? &request : nullptr,
                            meshed ? &mesh : nullptr, &result, failure.get()) != IPROP_EX_OK) {
        last_error_ = failure.details();
        failure.print("generate");
        return Ref<Image>();
    }
    const std::unique_ptr<iprop_result, decltype(&iprop_result_free)> owned(result, iprop_result_free);
    const auto readFailure = [&]() {
        last_error_ = failure.details();
        if (failure.get()->status == IPROP_EX_OK) {
            last_error_["status"] = static_cast<int64_t>(IPROP_EX_E_INTERNAL);
            last_error_["reason"] = static_cast<int64_t>(IPROP_REASON_INTERNAL);
            last_error_["stage"] = static_cast<int64_t>(IPROP_STAGE_ARGUMENTS);
            last_error_["message"] = "unsupported result or allocation failure";
        }
        failure.print("result read", "unsupported result or allocation failure");
        return Ref<Image>();
    };
    iprop_image_view_ex image;
    if (iprop::backend::queryImage(result, image, failure.get()) != IPROP_EX_OK ||
        !iprop::backend::rgba8Image(image) ||
        image.width > static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
        image.height > static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
        image.byte_count > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) ||
        image.byte_count > std::numeric_limits<size_t>::max()) {
        return readFailure();
    }

    PackedByteArray bytes;
    if (bytes.resize(static_cast<int64_t>(image.byte_count)) != OK) return readFailure();
    if (image.byte_count != 0) {
        std::memcpy(bytes.ptrw(), image.pixels, static_cast<size_t>(image.byte_count));
    }
    const Ref<Image> candidate_image = Image::create_from_data(static_cast<int>(image.width),
        static_cast<int>(image.height), false, Image::FORMAT_RGBA8, bytes);
    if (candidate_image.is_null() || candidate_image->is_empty()) return readFailure();

    try {
    Dictionary candidate_outputs, candidate_parts;
    Array candidate_slots;
    uint32_t output_count;
    if (iprop_result_output_count(result, &output_count, failure.get()) != IPROP_EX_OK) return readFailure();
    for (uint32_t i = 0; i < output_count; ++i) {
        iprop_output_slot_ex slot;
        if (iprop::backend::querySlot(result, i, slot, failure.get()) != IPROP_EX_OK) return readFailure();
        String name;
        if (!decodeName(slot.name, name)) {
            return readFailure();
        }
        Dictionary entry;
        entry["kind"] = static_cast<int64_t>(slot.kind);
        entry["list"] = slot.is_list != 0;
        const auto components = iprop::backend::outputComponents(slot.kind);
        PackedFloat32Array values;
        Array pieces;
        if (slot.kind == IPROP_OUTPUT_KIND_PART) {
            std::vector<iprop_part_snapshot_ex> records;
            if (iprop::backend::copyParts(result, slot, records, failure.get()) != IPROP_EX_OK) return readFailure();
            for (const auto& p : records) {
                Dictionary value;
                if (!partValue(p, value)) return readFailure();
                pieces.append(value);
            }
        } else {
            if (components == 0) return readFailure();
            iprop_result_output_view_ex old;
            if (iprop::backend::queryOutput(result, i, old, failure.get()) != IPROP_EX_OK ||
                values.resize(static_cast<int64_t>(slot.element_count) * components) != OK ||
                iprop::backend::copyOutputValues(result, old, values.ptrw(), failure.get()) != IPROP_EX_OK) return readFailure();
        }
        entry["values"] = values;
        entry["parts"] = pieces;
        entry["count"] = static_cast<int64_t>(slot.element_count);
        entry["name"] = name;
        entry["index"] = static_cast<int64_t>(slot.output_index);
        entry["owner"] = static_cast<int64_t>(slot.owner);
        candidate_slots.append(entry);
        if (slot.owner == 0) {
            candidate_outputs[name] = entry;
        } else {
            const int64_t owner = slot.owner;
            Dictionary part = candidate_parts.get(owner, Dictionary());
            part[name] = entry;
            candidate_parts[owner] = part;
        }
    }
    std::vector<iprop::backend::ResultResource> stores;
    Array candidate_resources;
    if (iprop::backend::copyResources(result, stores, failure.get()) != IPROP_EX_OK ||
        !resourceValues(stores, candidate_resources)) return readFailure();
    // Images published beside the main one, each an owned Godot Image.
    std::vector<iprop::backend::AuxImage> auxiliary;
    if (iprop::backend::copyAuxImages(result, auxiliary, failure.get()) != IPROP_EX_OK) return readFailure();
    Array candidate_images;
    Ref<Image> candidate_normal;
    for (const auto& item : auxiliary) {
        if (item.info.width > static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
            item.info.height > static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
            item.pixels.size() > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) return readFailure();
        PackedByteArray data;
        if (data.resize(static_cast<int64_t>(item.pixels.size())) != OK) return readFailure();
        if (!item.pixels.empty()) std::memcpy(data.ptrw(), item.pixels.data(), item.pixels.size());
        const Ref<Image> picture = Image::create_from_data(static_cast<int>(item.info.width),
            static_cast<int>(item.info.height), false, Image::FORMAT_RGBA8, data);
        if (picture.is_null() || picture->is_empty()) return readFailure();
        String name;
        if (!decodeName({item.name.data(), static_cast<uint32_t>(item.name.size())}, name)) return readFailure();
        Dictionary entry;
        entry["index"] = static_cast<int64_t>(item.info.image_index);
        entry["kind"] = static_cast<int64_t>(item.info.kind);
        entry["source"] = static_cast<int64_t>(item.info.source);
        entry["name"] = name;
        entry["image"] = picture;
        candidate_images.append(entry);
        if (candidate_normal.is_null() && item.info.kind == IPROP_AUX_IMAGE_NORMAL) candidate_normal = picture;
    }
    images_ = candidate_images;
    normal_ = candidate_normal;
    outputs_ = candidate_outputs;
    part_outputs_ = candidate_parts;
    output_slots_ = candidate_slots;
    resources_ = candidate_resources;
    return candidate_image;
    } catch (const std::exception&) { return readFailure(); }
}

// ---- IpropSprite2D --------------------------------------------------------

void IpropSprite2D::_bind_methods() {
    ClassDB::bind_method(D_METHOD("refresh"), &IpropSprite2D::refresh);
    ClassDB::bind_method(D_METHOD("set_asset", "asset"),
                         &IpropSprite2D::set_asset);
    ClassDB::bind_method(D_METHOD("get_asset"), &IpropSprite2D::get_asset);
    ClassDB::bind_method(D_METHOD("set_seed", "seed"),
                         &IpropSprite2D::set_seed);
    ClassDB::bind_method(D_METHOD("get_seed"), &IpropSprite2D::get_seed);

    ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "asset",
                              PROPERTY_HINT_RESOURCE_TYPE, "IpropAsset"),
                 "set_asset", "get_asset");
    ADD_PROPERTY(PropertyInfo(Variant::INT, "seed"), "set_seed", "get_seed");
}

void IpropSprite2D::_ready() {
    refresh();
}

void IpropSprite2D::refresh() {
    if (asset_.is_null() || !asset_->is_loaded()) {
        set_texture(Ref<Texture2D>());
        return;
    }
    const Ref<Image> image = asset_->generate(seed_);
    if (image.is_null()) {
        set_texture(Ref<Texture2D>());
        return;
    }
    const Ref<ImageTexture> colour = ImageTexture::create_from_image(image);
    const Ref<Image> normal = asset_->get_normal_image();
    if (normal.is_null()) {
        set_texture(colour);
        return;
    }
    // Light2D nodes light a CanvasTexture through its normal map. Godot reads
    // normal maps as X+, Y+, Z+, which is how the runtime stores them.
    Ref<CanvasTexture> lit;
    lit.instantiate();
    lit->set_diffuse_texture(colour);
    lit->set_normal_texture(ImageTexture::create_from_image(normal));
    set_texture(lit);
}

void IpropSprite2D::set_asset(const Ref<IpropAsset>& asset) {
    const Callable changed(this, "refresh");
    if (asset_.is_valid() && asset_->is_connected("changed", changed)) {
        asset_->disconnect("changed", changed);
    }
    asset_ = asset;
    if (asset_.is_valid()) {
        asset_->connect("changed", changed);
    }
    refresh();
}

void IpropSprite2D::set_seed(int64_t seed) {
    seed_ = seed;
    refresh();
}



} // namespace iprop_godot
