#pragma once

// The mesh-region contract recorded in section 12 (spec §37). Reading it
// does not generate an image.

#include "iprop/Compositor.hpp"
#include "iprop/Types.hpp"

#include <optional>
#include <string>
#include <vector>

namespace iprop {

struct MeshRegionContract {
    std::string name;
    bool optional = false;
};

// A regional draw: its region, its canvas size when the source gave one, how
// its samples are composited into the image (SourceOver, or Inherited: in the image's mode)
// and the draw-like function that paints that canvas.
struct MeshDrawContract {
    std::string region;
    std::optional<u32> width;
    std::optional<u32> height;
    CompositionMode blend = CompositionMode::Inherited;
    u32 function = 0;
};

// One asset that opted in. `path` is empty for the root and the part's alias
// path otherwise. Regions and draws are in source order; only the root has
// draws. `entryPosition` draws run before the entry function.
struct MeshAssetContract {
    std::string path;
    std::vector<MeshRegionContract> regions;
    std::vector<MeshDrawContract> draws;
    u32 entryPosition = 0;
};

// `present` is the program capability. A mesh-free file leaves it false and
// `assets` empty. `capability` is the id stored in the section.
struct MeshContract {
    bool present = false;
    u32 capability = 0;
    std::vector<MeshAssetContract> assets;
};

// The root's record, or null when the root did not opt in.
inline const MeshAssetContract* rootMeshContract(const MeshContract& mesh) {
    for (const auto& asset : mesh.assets)
        if (asset.path.empty()) return &asset;
    return nullptr;
}

} // namespace iprop
