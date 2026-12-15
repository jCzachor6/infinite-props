#include "iprop.h"
#include "CheckedBoundary.hpp"
#include "Handles.hpp"
#include "Operations.hpp"

#include <cstddef>
#include <limits>

// Mesh regions (spec format §37): the root's contract, and the host mesh a
// generation reads before any program code runs.

static_assert(sizeof(iprop_mesh_triangle) == 28);

namespace {
using namespace iprop::capi;

const iprop::MeshAssetContract* rootContract(const iprop_program& program) noexcept {
    for (const auto& asset : program.data->mesh.assets)
        if (asset.path.empty()) return &asset;
    return nullptr;
}

template<class Descriptor>
CallOutcome checkQuery(const iprop_program* program, Descriptor* out, uint32_t& capacity) noexcept {
    if (program == nullptr) return CallOutcome::argument("program is null");
    if (!descriptorSize(out, capacity)) return CallOutcome::argument("mesh output is null or smaller than four bytes");
    if (readField<uint32_t>(out, capacity, offsetof(Descriptor, flags)) != 0)
        return CallOutcome::argument("mesh query flags are unsupported");
    return CallOutcome{};
}

bool fits(uint64_t count) noexcept { return count <= std::numeric_limits<std::size_t>::max(); }

} // namespace

namespace iprop::capi {

CallOutcome readMesh(const iprop_mesh_ex* mesh, MeshCopy& copy) {
    uint32_t size = 0;
    if (!descriptorSize(mesh, size)) return CallOutcome::argument("mesh is smaller than four bytes");
    if (readField<uint32_t>(mesh, size, offsetof(iprop_mesh_ex, flags)) != 0)
        return CallOutcome::argument("mesh flags are unsupported");
    const auto* indices = readField<const uint32_t*>(mesh, size, offsetof(iprop_mesh_ex, indices));
    const auto indexCount = readField<uint64_t>(mesh, size, offsetof(iprop_mesh_ex, index_count));
    const auto* uvs = readField<const float*>(mesh, size, offsetof(iprop_mesh_ex, global_uvs));
    const auto* regions = readField<const iprop_mesh_region*>(mesh, size, offsetof(iprop_mesh_ex, regions));
    const auto regionCount = readField<uint32_t>(mesh, size, offsetof(iprop_mesh_ex, region_count));
    // Two floats per corner: the count must fit size_t twice over.
    if (!fits(indexCount) || indexCount > std::numeric_limits<std::size_t>::max() / 2)
        return CallOutcome::argument("mesh index_count cannot be represented on this platform");
    if (indexCount != 0 && (indices == nullptr || uvs == nullptr))
        return CallOutcome::argument("mesh indices or global_uvs is null");
    if (regionCount != 0 && regions == nullptr) return CallOutcome::argument("mesh regions is null");

    const auto corners = static_cast<std::size_t>(indexCount);
    copy.uvs.resize(corners);
    for (std::size_t i = 0; i < corners; ++i) copy.uvs[i] = iprop::Vec2{uvs[2 * i], uvs[2 * i + 1]};
    copy.triangles.resize(regionCount);
    copy.regions.resize(regionCount);
    for (uint32_t r = 0; r < regionCount; ++r) {
        const iprop_mesh_region& region = regions[r];
        if (region.name.byte_count != 0 && region.name.data == nullptr)
            return CallOutcome::argument("mesh region name is null");
        if (!fits(region.triangle_count)) return CallOutcome::argument("mesh triangle_count cannot be represented on this platform");
        if (region.triangle_count != 0 && region.triangles == nullptr)
            return CallOutcome::argument("mesh region triangles is null");
        auto& triangles = copy.triangles[r];
        triangles.resize(static_cast<std::size_t>(region.triangle_count));
        for (std::size_t t = 0; t < triangles.size(); ++t) {
            const iprop_mesh_triangle& source = region.triangles[t];
            triangles[t].triangleIndex = source.triangle_index;
            for (std::size_t c = 0; c < 3; ++c)
                triangles[t].localUv[c] = iprop::Vec2{source.local_uv[2 * c], source.local_uv[2 * c + 1]};
        }
        copy.regions[r] = {std::string_view(region.name.data != nullptr ? region.name.data : "", region.name.byte_count),
                           triangles};
    }
    copy.input = {std::span<const uint32_t>(indices, corners), copy.uvs, copy.regions};
    return CallOutcome{};
}

} // namespace iprop::capi

extern "C" {

// Initializers write struct_size and each complete known field, as every
// sized descriptor's does; padding, partial fields and tails stay untouched.
#define IPROP_MESH_INIT(Type, FIELDS)                                                   \
    if (out == nullptr || capacity < sizeof(uint32_t)) return IPROP_EX_E_ARGUMENT;    \
    writeField(out, capacity, 0, capacity);                                            \
    const Type defaults{};                                                             \
    FIELDS                                                                             \
    return IPROP_EX_OK;
#define ZERO(Type, field) writeField(out, capacity, offsetof(Type, field), defaults.field);

iprop_status_ex iprop_mesh_contract_ex_init(iprop_mesh_contract_ex* out, uint32_t capacity) {
    IPROP_MESH_INIT(iprop_mesh_contract_ex, ZERO(iprop_mesh_contract_ex, flags) ZERO(iprop_mesh_contract_ex, has_contract)
        ZERO(iprop_mesh_contract_ex, region_count) ZERO(iprop_mesh_contract_ex, draw_count))
}
iprop_status_ex iprop_mesh_region_info_ex_init(iprop_mesh_region_info_ex* out, uint32_t capacity) {
    IPROP_MESH_INIT(iprop_mesh_region_info_ex, ZERO(iprop_mesh_region_info_ex, flags)
        ZERO(iprop_mesh_region_info_ex, region_index) ZERO(iprop_mesh_region_info_ex, optional)
        ZERO(iprop_mesh_region_info_ex, name.data) ZERO(iprop_mesh_region_info_ex, name.byte_count))
}
iprop_status_ex iprop_mesh_draw_info_ex_init(iprop_mesh_draw_info_ex* out, uint32_t capacity) {
    IPROP_MESH_INIT(iprop_mesh_draw_info_ex, ZERO(iprop_mesh_draw_info_ex, flags) ZERO(iprop_mesh_draw_info_ex, draw_index)
        ZERO(iprop_mesh_draw_info_ex, region_index) ZERO(iprop_mesh_draw_info_ex, width)
        ZERO(iprop_mesh_draw_info_ex, height))
}
iprop_status_ex iprop_mesh_ex_init(iprop_mesh_ex* out, uint32_t capacity) {
    IPROP_MESH_INIT(iprop_mesh_ex, ZERO(iprop_mesh_ex, flags) ZERO(iprop_mesh_ex, indices) ZERO(iprop_mesh_ex, index_count)
        ZERO(iprop_mesh_ex, global_uvs) ZERO(iprop_mesh_ex, regions) ZERO(iprop_mesh_ex, region_count))
}
#undef ZERO
#undef IPROP_MESH_INIT

iprop_status_ex iprop_program_mesh_contract(const iprop_program* program, iprop_mesh_contract_ex* out,
                                           iprop_error_ex* error) {
    ErrorContext context{iprop::ErrorStage::Arguments};
    return checkedBoundary(error, out, queryCapacity(out), context, [&] {
        uint32_t capacity = 0;
        const auto checked = checkQuery(program, out, capacity);
        if (!checked.succeeded) return checked;
        const auto* contract = rootContract(*program);
        const uint32_t present = contract != nullptr ? 1u : 0u;
        const auto regions = contract != nullptr ? static_cast<uint32_t>(contract->regions.size()) : 0u;
        const auto draws = contract != nullptr ? static_cast<uint32_t>(contract->draws.size()) : 0u;
        writeField(out, capacity, offsetof(iprop_mesh_contract_ex, has_contract), present);
        writeField(out, capacity, offsetof(iprop_mesh_contract_ex, region_count), regions);
        writeField(out, capacity, offsetof(iprop_mesh_contract_ex, draw_count), draws);
        return CallOutcome{};
    });
}

iprop_status_ex iprop_program_mesh_region_get(const iprop_program* program, uint32_t region_index,
                                             iprop_mesh_region_info_ex* out, iprop_error_ex* error) {
    ErrorContext context{iprop::ErrorStage::Arguments};
    return checkedBoundary(error, out, queryCapacity(out), context, [&] {
        uint32_t capacity = 0;
        const auto checked = checkQuery(program, out, capacity);
        if (!checked.succeeded) return checked;
        const auto* contract = rootContract(*program);
        if (contract == nullptr || region_index >= contract->regions.size())
            return CallOutcome::argument("mesh region index is out of range");
        const auto& region = contract->regions[region_index];
        const uint32_t optional = region.optional ? 1u : 0u;
        writeField(out, capacity, offsetof(iprop_mesh_region_info_ex, region_index), region_index);
        writeField(out, capacity, offsetof(iprop_mesh_region_info_ex, optional), optional);
        writeField(out, capacity, offsetof(iprop_mesh_region_info_ex, name) + offsetof(iprop_utf8_view, data),
                   region.name.data());
        writeField(out, capacity, offsetof(iprop_mesh_region_info_ex, name) + offsetof(iprop_utf8_view, byte_count),
                   static_cast<uint32_t>(region.name.size()));
        return CallOutcome{};
    });
}

iprop_status_ex iprop_program_mesh_draw_get(const iprop_program* program, uint32_t draw_index,
                                           iprop_mesh_draw_info_ex* out, iprop_error_ex* error) {
    ErrorContext context{iprop::ErrorStage::Arguments};
    return checkedBoundary(error, out, queryCapacity(out), context, [&] {
        uint32_t capacity = 0;
        const auto checked = checkQuery(program, out, capacity);
        if (!checked.succeeded) return checked;
        const auto* contract = rootContract(*program);
        if (contract == nullptr || draw_index >= contract->draws.size())
            return CallOutcome::argument("mesh draw index is out of range");
        const auto& draw = contract->draws[draw_index];
        // Validation rejects a draw of an undeclared region; stay in bounds anyway.
        uint32_t region = 0;
        while (region < contract->regions.size() && contract->regions[region].name != draw.region) ++region;
        if (region == contract->regions.size()) return CallOutcome::argument("mesh draw names an undeclared region");
        writeField(out, capacity, offsetof(iprop_mesh_draw_info_ex, draw_index), draw_index);
        writeField(out, capacity, offsetof(iprop_mesh_draw_info_ex, region_index), region);
        writeField(out, capacity, offsetof(iprop_mesh_draw_info_ex, width), draw.width.value_or(0));
        writeField(out, capacity, offsetof(iprop_mesh_draw_info_ex, height), draw.height.value_or(0));
        return CallOutcome{};
    });
}

} // extern "C"
