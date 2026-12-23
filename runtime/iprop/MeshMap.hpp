#pragma once

#include "iprop/Canvas.hpp"

#include <array>
#include <functional>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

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

// A named region. Mapping an empty triangle list paints nothing; generation
// treats an empty region like a missing one (spec §37.1).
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

// A triangle corner on the atlas: x/y in atlas pixels (y down), u/v the
// regional canvas UV that corner carries.
struct AtlasCorner {
    double x = 0;
    double y = 0;
    double u = 0;
    double v = 0;
};

// One region triangle placed on an atlas, wound one way.
struct AtlasTriangle {
    u32 index = 0;
    AtlasCorner v[3]{};
};

// A region's triangles placed on an atlas of one size, in region order.
struct PreparedRegion {
    u32 atlasWidth = 0;
    u32 atlasHeight = 0;
    std::vector<AtlasTriangle> triangles;
};

using Work = std::function<void(u64 texels)>;
using Paint = std::function<void(u32 x, u32 y, Color sample)>;

// The pixels of a regional canvas for the mapper to sample: a canvas as it
// is, or pixels read one at a time, as for a layer that lies somewhere on the
// canvas. `pixel` is read when `canvas` is null.
struct Source {
    const Canvas* canvas = nullptr;
    const std::function<Color(u32 x, u32 y)>* pixel = nullptr;
};
// Neighbouring texels of one row, (x, y) to (x + count - 1, y), that one
// triangle covers: the region's triangle at `triangle`. Their samples are the
// `count` entries from `first` on in each source's span, at most kMaxRun.
inline constexpr std::size_t kMaxRun = 256;
struct Run {
    u32 x = 0;
    u32 y = 0;
    u32 first = 0;
    u32 count = 0;
    u32 triangle = 0;
};
// A batch of runs in the order their texels are covered, with one span of
// samples for each source: texel (run.x + i, run.y) gets
// samples[s][run.first + i] from source s.
using PaintRuns = std::function<void(std::span<const Run> runs, std::span<const std::span<const Color>> samples)>;

// Checks the whole mapping: buffer lengths, finite UVs in [0, 1], unique
// region names, triangle indices, and no triangle twice in one region.
void validate(const Input& input);

// The supplied region named `name`, or null.
const Region* findRegion(const Input& input, std::string_view name);

// Places a validated region on an atlas; rejects a degenerate triangle.
PreparedRegion prepareRegion(const Input& input, const Region& region, u32 atlasWidth, u32 atlasHeight);

// Rejects two different triangles of `regions` that cover one atlas texel. A
// triangle in several regions counts once. One bit per atlas texel; `work`
// hears each row of every triangle's bounding box.
void checkOverlaps(std::span<const PreparedRegion> regions, const Work& work = {});

// Samples `local` at every atlas texel the region covers, once each, and hands
// the sample to `paint` in region and row order. `work` is charged with each
// row of every triangle's bounding box, covered or not, as checkOverlaps
// charges them.
void paintRegion(const PreparedRegion& region, const Canvas& local, const Paint& paint, const Work& work = {});

// The same samples in the same order from several sources at once, each the
// pixels of a `width` x `height` canvas, handed over in batches of runs. The
// region is scanned once however many sources there are; `work` may hear a
// row before the batch that holds its texels is handed over. The triangles
// `from` to `to` - 1 are painted, by default all; no two of a region cover one
// texel.
void paintRegionRuns(const PreparedRegion& region, u32 width, u32 height, std::span<const Source> sources,
                     const PaintRuns& paint, const Work& work = {}, std::size_t from = 0,
                     std::size_t to = std::numeric_limits<std::size_t>::max());

// K, the derivative of a triangle's map from atlas pixels to canvas pixels:
// constant on the triangle, it turns the directions sampled there into the
// atlas (spec maps §6.1). Pixel axes, y downward.
struct Turn {
    double xx = 1.0; // canvas x per atlas x
    double xy = 0.0; // canvas x per atlas y
    double yx = 0.0; // canvas y per atlas x
    double yy = 1.0; // canvas y per atlas y

    constexpr bool operator==(const Turn&) const = default;
};

// The turn of a placed triangle for a canvas of `width` x `height` pixels.
Turn turnOf(const AtlasTriangle& triangle, u32 width, u32 height);

// A normal's lean turns as a slope, an anisotropy direction as a vector along
// the surface.
enum class DirectionKind : u8 { Slope, Vector };

// A direction sample turned into the atlas: R and G turn, keeping the length
// of the lean; B and A stay. A transparent sample, and one whose R and G are
// each 127 or 128 (no lean the encoding can tell), keep their bytes.
Color turnDirection(Color sample, const Turn& k, DirectionKind kind);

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
