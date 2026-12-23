#pragma once

#include "iprop/Code.hpp"
#include "iprop/Consts.hpp"
#include "iprop/Format.hpp"
#include "iprop/Meta.hpp"
#include "iprop/Collections.hpp"
#include "iprop/MeshContract.hpp"
#include "iprop/NormalMap.hpp"

#include <memory>
#include <span>
#include <vector>

namespace iprop {

namespace detail { class PreparedProgram; }

// The image kind of a record (u16 at offset 10): 0 for an ordinary slot, else
// an AuxImageKind. An image slot is a layer slot: a normal output's value must
// be a direction layer, a material map's a colour layer. The root's image
// slots are published beside the image.
struct ResourceExport {
    u32 owner = kRootParent;
    u32 nameIndex = 0;
    TypeDescriptor type;
    u32 image = 0;
    bool normal() const { return image == static_cast<u32>(AuxImageKind::Normal); }
};

// A fully parsed file. The LoadedFile OWNS its byte buffer: every span
// (function code, strings) points into the internal storage, so the file is
// self-contained and may be moved around freely. Move-only (a copy would
// invalidate the spans); hosts keep the LoadedFile alive for the whole
// generation.
struct LoadedFile {
    Header containerHeader; // physical encoding; layout describes the expanded file
    FileLayout layout;
    ConstPool pool;
    AssetMeta meta;
    CodeSection code;
    CollectionPool collections;
    std::vector<ResourceExport> resourceExports;
    // Parsed mesh contract. Absent (present == false) when the file has no
    // mesh section. Reading it does not generate an image.
    MeshContract mesh;
    // Present with resource exports, in function-table order. Explicit ownership
    // also validates helper functions and instructions in unreachable code.
    std::vector<u32> functionOwners;
    // The functions as generation runs them, translated when first called and
    // shared by every generation of this file, on any thread (Prepared.hpp).
    // The code they come from must not change after validation.
    std::shared_ptr<detail::PreparedProgram> prepared;

    std::span<const u8> bytes() const { return storage; }

    LoadedFile() = default;
    LoadedFile(LoadedFile&&) noexcept = default;
    LoadedFile& operator=(LoadedFile&&) noexcept = default;
    LoadedFile(const LoadedFile&) = delete;
    LoadedFile& operator=(const LoadedFile&) = delete;

private:
    friend LoadedFile loadFile(std::span<const u8> data);
    std::vector<u8> storage;
};

// Parses a complete file: layout, consts, meta, code (Phases 3-5 rules).
// Throws located FormatError on any structural violation.
LoadedFile loadFile(std::span<const u8> data);
bool hasPartOutputs(const LoadedFile& file) noexcept;
void parseResourceExports(std::span<const u8> data, const Section& section, LoadedFile& file);
void parseMeshSection(std::span<const u8> data, const Section& section, LoadedFile& file);
void validateMeshContract(const LoadedFile& file);
void validateResourceOwnership(const LoadedFile& file);

// The mesh contract of a loaded file. This does not generate an image.
inline const MeshContract& readMeshContract(const LoadedFile& file) noexcept { return file.mesh; }

// Static validation per spec §14, run to completion before any execution:
// entry naming and signature, per-function structured control flow and stack
// type checking (integer-only branch conditions), index ranges, reserved
// opcodes, part function signatures and part-graph acyclicity. Throws a
// located FormatError on the first violation; never mutates the file. A
// validated file runs in prepared form, any other in the interpreter that
// checks every operand.
void validate(const LoadedFile& file);

} // namespace iprop
