#pragma once

#include "iprop/Canvas.hpp"

#include <array>
#include <span>
#include <string_view>

namespace iprop::mesh {

// One triangle of a host mesh, addressed by its place in the index buffer.
// `triangleIndex` i selects indices[3i, 3i+3). `localUv` is that membership's
// three corners on the regional canvas. UV (0, 0) is the top-left corner and
// y grows downward, matching the canvas. Values are finite and in [0, 1].
struct RegionTriangle {
    u32 triangleIndex = 0;
    std::array<Vec2, 3> localUv{};

    constexpr bool operator==(const RegionTriangle&) const = default;
};

// A named region. An empty triangle list is present and draws nothing.
struct Region {
    std::string_view name;
    std::span<const RegionTriangle> triangles;
};

// Caller-owned mapping. `indices` holds three vertex indices per triangle.
// `globalUvCorners` holds one UV per index-buffer corner, in that same order,
// in the same top-left, y-down [0, 1] space as `localUv`. The mapper only
// reads these buffers.
struct Input {
    std::span<const u32> indices;
    std::span<const Vec2> globalUvCorners;
    std::span<const Region> regions;
};

// Rasterize `regionName` from `local` into a new atlas. Checks run before the
// atlas is allocated: a failure throws and the caller gets no image. Besides
// the atlas, the mapper holds one bit per atlas texel and per mesh triangle and
// a prepared copy of the region's triangles. A shared
// edge is covered once. Reversed winding covers the same texels. Samples keep
// their alpha and are composited with source-over. An empty region returns a
// transparent atlas.
Canvas mapRegion(const Input& input, std::string_view regionName, const Canvas& local,
                 u32 atlasWidth, u32 atlasHeight);

} // namespace iprop::mesh
