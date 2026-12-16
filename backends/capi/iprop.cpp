// C adapters share one decoder/validator/VM core and retain distinct policies.
#include "iprop.h"
#include "CheckedBoundary.hpp"
#include "LegacyBoundary.hpp"
#include "Operations.hpp"
#include "ExecutionOptions.hpp"

#include <array>
#include <limits>
#include <memory>

extern "C" {

iprop_status iprop_program_load(const uint8_t* bytes, size_t length,
                                iprop_program** out_program,
                                char* err, size_t err_size) {
    return iprop::capi::legacyBoundary(iprop::capi::LegacyOperation::Load, err, err_size, [&] {
        if (bytes == nullptr || out_program == nullptr)
            return iprop::capi::CallOutcome::argument();
        auto program = std::make_unique<iprop_program>();
        iprop::capi::ErrorContext context;
        iprop::capi::loadProgram(*program, {bytes, length}, context);
        if (iprop::hasPartOutputs(*program->data))
            throw iprop::FormatError("part outputs are unsupported by legacy load; use checked API 0.5",
                                    iprop::ErrorReason::UnsupportedFeature, iprop::ErrorStage::Arguments);
        *out_program = program.release();
        return iprop::capi::CallOutcome{};
    });
}

iprop_status_ex iprop_program_load_ex(const uint8_t* bytes, uint64_t byte_count,
                                     iprop_program** out_program, iprop_error_ex* error) {
    // This owner survives the guarded callable and every diagnostic catch.
    std::unique_ptr<iprop_program> program;
    iprop::capi::ErrorContext context{iprop::ErrorStage::Load};
    return iprop::capi::checkedBoundary(error, out_program, sizeof(iprop_program*), context, [&] {
        if (bytes == nullptr) return iprop::capi::CallOutcome::argument("bytes is null");
        if (out_program == nullptr) return iprop::capi::CallOutcome::argument("out_program is null");
        if (byte_count > std::numeric_limits<std::size_t>::max())
            return iprop::capi::CallOutcome::argument("byte_count cannot be represented on this platform");
        program = std::make_unique<iprop_program>();
        iprop::capi::loadProgram(*program, {bytes, static_cast<std::size_t>(byte_count)}, context);
        *out_program = program.release();
        return iprop::capi::CallOutcome{};
    });
}

void iprop_program_free(iprop_program* program) { delete program; }

void iprop_program_meta(const iprop_program* program, iprop_meta* out) {
    if (program != nullptr && out != nullptr) *out = iprop::capi::legacyMeta(*program);
}

iprop_status_ex iprop_program_query(const iprop_program* program, iprop_program_info_ex* out,
                                   iprop_error_ex* error) {
    iprop::capi::ErrorContext context{iprop::ErrorStage::Arguments};
    return iprop::capi::checkedBoundary(error, out, iprop::capi::queryCapacity(out), context, [&] {
        if (program == nullptr) return iprop::capi::CallOutcome::argument("program is null");
        uint32_t size = 0;
        if (!iprop::capi::descriptorSize(out, size))
            return iprop::capi::CallOutcome::argument("program query output is null or smaller than four bytes");
        const auto info = iprop::capi::programInfo(*program);
#define WRITE(field) iprop::capi::writeField(out, size, offsetof(iprop_program_info_ex, field), info.field)
        WRITE(size_x); WRITE(size_y); WRITE(origin_x); WRITE(origin_y);
        WRITE(has_emission); WRITE(emission_color);
        WRITE(emission_offset_x); WRITE(emission_offset_y); WRITE(emission_radius);
        WRITE(format_major); WRITE(format_minor); WRITE(container_flags);
#undef WRITE
        return iprop::capi::CallOutcome{};
    });
}

iprop_status iprop_generate(const iprop_program* program,
                            const iprop_generate_options* options,
                            iprop_result** out_result,
                            char* err, size_t err_size) {
    return iprop::capi::legacyBoundary(iprop::capi::LegacyOperation::Generate, err, err_size, [&] {
        if (program == nullptr || options == nullptr || out_result == nullptr)
            return iprop::capi::CallOutcome::argument();
        if (options->uniform_count != 0 && options->uniforms == nullptr)
            return iprop::capi::CallOutcome::argument();
        if (iprop::hasPartOutputs(*program->data))
            throw iprop::FormatError("part outputs are unsupported by legacy generate; use checked API 0.5",
                                    iprop::ErrorReason::UnsupportedFeature, iprop::ErrorStage::Arguments);
        iprop::GenerationInputs inputs;
        const auto read = iprop::capi::legacyInputs(*options, inputs);
        if (!read.succeeded) return read;
        auto result = std::make_unique<iprop_result>();
        iprop::capi::ErrorContext context;
        iprop::capi::generateProgram(*program, inputs, *result, context);
        *out_result = result.release();
        return iprop::capi::CallOutcome{};
    });
}

static iprop_status_ex generateChecked(const iprop_program* program, const iprop_generate_options_ex* options,
    const iprop_parameters* parameters, const iprop_execution_limits_ex* limits,
    const iprop_derived_normal_ex* derived, const iprop_mesh_ex* mesh, iprop_result** out_result,
    iprop_error_ex* error) {
    using namespace iprop::capi;
    // These owners survive the guarded callable and every diagnostic catch.
    std::unique_ptr<iprop_result> result;
    ErrorContext context{iprop::ErrorStage::Arguments, program != nullptr ? program->data.get() : nullptr};
    const std::array spans{ProtectedSpan{program, program != nullptr ? sizeof(*program) : 0},
        ProtectedSpan{options, queryCapacity(options)},
        ProtectedSpan{parameters, parameters != nullptr ? sizeof(*parameters) : 0},
        ProtectedSpan{parameters != nullptr ? parameters->values.data() : nullptr,
                      parameters != nullptr ? parameters->values.size() * sizeof(iprop::UniformValue) : 0},
        ProtectedSpan{limits, queryCapacity(limits)},
        ProtectedSpan{derived, queryCapacity(derived)},
        ProtectedSpan{mesh, queryCapacity(mesh)}};
    return checkedBoundary(error, out_result, sizeof(iprop_result*), context, [&] {
        if (program == nullptr) return CallOutcome::argument("program is null");
        if (out_result == nullptr) return CallOutcome::argument("out_result is null");
        GenerateOptions request;
        const auto checked = checkGenerationRequest(*program, options, parameters, request);
        if (!checked.succeeded) return checked;
        ExecutionRequest execution;
        const auto control = readExecutionRequest(limits, execution);
        if (!control.succeeded) return control;
        // The derived request is copied out of the caller's descriptor before
        // any VM state exists: an invalid one fails as an argument.
        iprop::DerivedNormalRequest derivation;
        if (derived != nullptr) {
            uint32_t size = 0;
            if (!descriptorSize(derived, size))
                return CallOutcome::argument("derived normal request is smaller than four bytes");
            if (readField<uint32_t>(derived, size, offsetof(iprop_derived_normal_ex, flags)) != 0)
                return CallOutcome::argument("derived normal request flags are unsupported");
            derivation.depth = readField<float>(derived, size, offsetof(iprop_derived_normal_ex, depth));
            derivation.rounding = readField<float>(derived, size, offsetof(iprop_derived_normal_ex, rounding));
            derivation.detail = readField<float>(derived, size, offsetof(iprop_derived_normal_ex, detail));
            if (!iprop::validDerivedNormalRequest(derivation))
                return CallOutcome::argument("derived normal depth, rounding or detail is out of range");
        }
        // The host mesh is copied out before any VM state exists, too.
        MeshCopy meshCopy;
        if (mesh != nullptr) {
            const auto read = readMesh(mesh, meshCopy);
            if (!read.succeeded) return read;
        }
        iprop::GenerationInputs inputs;
        inputs.mesh = mesh != nullptr ? &meshCopy.input : nullptr;
        inputs.seed = request.seed;
        inputs.sizeX = request.sizeX;
        inputs.sizeY = request.sizeY;
        inputs.limits = execution.limits;
        result = std::make_unique<iprop_result>();
        // Parameters are read only, by root-input ID; NULL selects defaults.
        generateProgram(*program, inputs, *result, context, parameters, derived != nullptr ? &derivation : nullptr);
        *out_result = result.release();
        return CallOutcome{};
    }, spans);
}

iprop_status_ex iprop_generate_ex(const iprop_program* program, const iprop_generate_options_ex* options,
    const iprop_parameters* parameters, iprop_result** out_result, iprop_error_ex* error) {
    return generateChecked(program, options, parameters, nullptr, nullptr, nullptr, out_result, error);
}

iprop_status_ex iprop_generate_controlled(const iprop_program* program, const iprop_generate_options_ex* options,
    const iprop_parameters* parameters, const iprop_execution_limits_ex* limits,
    iprop_result** out_result, iprop_error_ex* error) {
    return generateChecked(program, options, parameters, limits, nullptr, nullptr, out_result, error);
}

iprop_status_ex iprop_generate_derived_normal(const iprop_program* program, const iprop_generate_options_ex* options,
    const iprop_parameters* parameters, const iprop_execution_limits_ex* limits,
    const iprop_derived_normal_ex* derived, iprop_result** out_result, iprop_error_ex* error) {
    return generateChecked(program, options, parameters, limits, derived, nullptr, out_result, error);
}

iprop_status_ex iprop_generate_mesh(const iprop_program* program, const iprop_generate_options_ex* options,
    const iprop_parameters* parameters, const iprop_execution_limits_ex* limits,
    const iprop_derived_normal_ex* derived, const iprop_mesh_ex* mesh, iprop_result** out_result,
    iprop_error_ex* error) {
    return generateChecked(program, options, parameters, limits, derived, mesh, out_result, error);
}

void iprop_result_free(iprop_result* result) { delete result; }

void iprop_result_image(const iprop_result* result, iprop_image* out) {
    if (result == nullptr || out == nullptr) return;
    if (iprop_result_check_legacy(result, nullptr) != IPROP_EX_OK) return;
    const auto image = iprop::capi::resultImage(*result);
    out->width = image.width;
    out->height = image.height;
    out->pixels = image.pixels;
    out->output_count = image.output_count;
    out->outputs = image.outputs;
}

} // extern "C"
