#pragma once

// The mesh-region contract recorded in section 12 (spec §37). Reading it
// does not generate an image.

#include "iprop/Types.hpp"

#include <optional>
#include <string>
#include <vector>

namespace iprop {

struct MeshRegionContract {
    std::string name;
    bool optional = false;
};

struct MeshDrawContract {
    std::string region;
    std::optional<u32> width;
    std::optional<u32> height;
};

// One asset that opted in. `path` is empty for the root and the part's alias
// path otherwise. Regions and draws are in source order.
struct MeshAssetContract {
    std::string path;
    std::vector<MeshRegionContract> regions;
    std::vector<MeshDrawContract> draws;
};

// `present` is the program capability. A mesh-free file leaves it false and
// `assets` empty. `capability` is the id stored in the section.
struct MeshContract {
    bool present = false;
    u32 capability = 0;
    std::vector<MeshAssetContract> assets;
};

} // namespace iprop
