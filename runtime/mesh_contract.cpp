#include "iprop/Validator.hpp"

#include "iprop/Binary.hpp"
#include "iprop/Constants.hpp"

#include <set>
#include <string>
#include <string_view>

namespace iprop {
namespace {

[[noreturn]] void bad(const Reader& reader, std::string message) {
    throw FormatError(std::move(message), reader.position(), ErrorReason::InvalidMetadata, ErrorStage::Load);
}

bool knownAssetPath(const LoadedFile& file, std::string_view path) {
    if (path.empty()) return true;
    for (const auto& part : file.code.parts) {
        if (!part.nameIndex || *part.nameIndex >= file.pool.strings.size()) continue;
        if (file.pool.strings[*part.nameIndex] == path) return true;
    }
    return false;
}

} // namespace

void parseMeshSection(std::span<const u8> data, const Section& section, LoadedFile& file) {
    if (section.id != SectionId::Mesh)
        throw FormatError("not a mesh section", section.offset, ErrorReason::InvalidMetadata);
    Reader reader = sectionReader(data, section);
    MeshContract contract;
    contract.present = true;
    if (reader.remaining() < 8) bad(reader, "mesh section is truncated");
    contract.capability = reader.readU32();
    // Draw records of the blend capability end with their blend.
    const u32 drawBytes = contract.capability == kMeshRegionBlendCapability ? 20 : 16;
    const u32 assetCount = reader.readU32();
    if (assetCount == 0) bad(reader, "mesh section names no asset");
    // Counts come from the file: each must fit the bytes left before anything is reserved.
    if (u64{assetCount} * 16 > reader.remaining()) bad(reader, "mesh asset count exceeds the section");
    std::set<std::string> assets;
    contract.assets.reserve(assetCount);
    for (u32 i = 0; i < assetCount; ++i) {
        if (reader.remaining() < 16) bad(reader, "mesh asset record is truncated");
        const u32 pathIndex = reader.readU32();
        const u32 regionCount = reader.readU32();
        const u32 drawCount = reader.readU32();
        const u32 entryPosition = reader.readU32();
        if (pathIndex >= file.pool.strings.size()) bad(reader, "mesh asset path is outside the string pool");
        MeshAssetContract asset;
        asset.path = file.pool.strings[pathIndex];
        if (regionCount == 0) bad(reader, "a mesh asset record declares no region");
        if (!asset.path.empty() && drawCount != 0) bad(reader, "only the root asset has regional draws");
        if (u64{regionCount} * 8 + u64{drawCount} * drawBytes > reader.remaining())
            bad(reader, "mesh region or draw count exceeds the section");
        if (!knownAssetPath(file, asset.path)) bad(reader, "mesh asset path is not the root or a part");
        if (!assets.insert(asset.path).second) bad(reader, "duplicate mesh asset");
        if (entryPosition > drawCount) bad(reader, "mesh entry position exceeds the draw count");
        asset.entryPosition = entryPosition;
        std::set<std::string> regions;
        asset.regions.reserve(regionCount);
        for (u32 r = 0; r < regionCount; ++r) {
            if (reader.remaining() < 8) bad(reader, "mesh region record is truncated");
            const u32 nameIndex = reader.readU32();
            const u32 flags = reader.readU32();
            if (nameIndex >= file.pool.strings.size()) bad(reader, "mesh region name is outside the string pool");
            if (flags > 1) bad(reader, "mesh region flags must be 0 or 1");
            const std::string& name = file.pool.strings[nameIndex];
            if (name.empty()) bad(reader, "mesh region name is empty");
            if (!regions.insert(name).second) bad(reader, "duplicate mesh region");
            asset.regions.push_back({name, flags == 1});
        }
        asset.draws.reserve(drawCount);
        for (u32 d = 0; d < drawCount; ++d) {
            if (reader.remaining() < drawBytes) bad(reader, "mesh draw record is truncated");
            const u32 nameIndex = reader.readU32();
            const u32 width = reader.readU32();
            const u32 height = reader.readU32();
            const u32 function = reader.readU32();
            const u32 blend = drawBytes == 20 ? reader.readU32() : 0;
            if (nameIndex >= file.pool.strings.size()) bad(reader, "mesh draw region is outside the string pool");
            const std::string& region = file.pool.strings[nameIndex];
            if (!regions.contains(region)) bad(reader, "mesh draw names a region that was not declared");
            const bool sized = width != 0 || height != 0;
            if (sized && (width < 1 || height < 1 || width > kMaxCanvasSide || height > kMaxCanvasSide))
                bad(reader, "mesh draw size must be from 1 through 16384");
            if (blend != 0 && blend != static_cast<u32>(CompositionMode::SourceOver))
                bad(reader, "mesh draw blend must be 0 or 2");
            MeshDrawContract draw;
            draw.region = region;
            draw.blend = static_cast<CompositionMode>(blend);
            draw.function = function;
            if (sized) {
                draw.width = width;
                draw.height = height;
            }
            asset.draws.push_back(std::move(draw));
        }
        contract.assets.push_back(std::move(asset));
    }
    if (!reader.empty()) bad(reader, "trailing bytes in mesh section");
    file.mesh = std::move(contract);
}

void validateMeshContract(const LoadedFile& file) {
    const bool section = file.layout.find(SectionId::Mesh) != nullptr;
    if (section != file.mesh.present)
        throw FormatError("mesh capability does not match the mesh section", ErrorReason::InvalidMetadata,
                          ErrorStage::Validate);
    if (!file.mesh.present) return;
    const auto fail = [](const std::string& message) {
        throw FormatError(message, ErrorReason::InvalidMetadata, ErrorStage::Validate);
    };
    if (file.mesh.capability != kMeshRegionsCapability && file.mesh.capability != kMeshRegionBlendCapability)
        fail("unregistered mesh capability id " + std::to_string(file.mesh.capability));
    // A regional draw function runs like the entry: the root inputs, no results.
    const auto& entry = file.code.entry();
    std::set<u32> functions;
    for (const auto& asset : file.mesh.assets) {
        for (const auto& draw : asset.draws) {
            if (draw.function == 0 || draw.function >= file.code.functions.size())
                fail("mesh draw function is outside the function table or is the entry");
            if (!functions.insert(draw.function).second) fail("two mesh draws name one function");
            for (const auto& part : file.code.parts)
                if (part.functionIndex == draw.function) fail("mesh draw function is a part's function");
            if (!file.functionOwners.empty() && file.functionOwners[draw.function] != kRootParent)
                fail("mesh draw function is a part's function");
            const auto& function = file.code.functions[draw.function];
            if (function.params != entry.params || !function.results.empty())
                fail("mesh draw function signature differs from the entry");
        }
    }
}

} // namespace iprop
