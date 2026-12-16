#include "iprop/MeshMap.hpp"

#include "iprop/Compositor.hpp"
#include "iprop/Constants.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace iprop::mesh {
namespace {

void invalid(const std::string& message) {
    throw Trap(message, ErrorReason::InvalidArgument, ErrorStage::Arguments);
}

void checkUv(Vec2 uv, const char* where) {
    if (!std::isfinite(uv.x) || !std::isfinite(uv.y))
        invalid(std::string("mesh ") + where + " UV is not finite");
    if (uv.x < 0.f || uv.y < 0.f || uv.x > 1.f || uv.y > 1.f)
        invalid(std::string("mesh ") + where + " UV is outside [0, 1]");
}

void checkSide(u32 width, u32 height, const char* where) {
    if (width == 0 || height == 0 || width > kMaxCanvasSide || height > kMaxCanvasSide)
        invalid(std::string("mesh ") + where + " size is invalid");
}

using Vert = AtlasCorner;
using Prepared = AtlasTriangle;

double cross(const Vert& a, const Vert& b, const Vert& c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

// Fill rule for a positive screen-CCW triangle (y down). A sample that lands
// on an edge is kept when that edge is a top edge (horizontal and pointing
// right) or a left edge (pointing up). The opposite edge of a neighbour is
// then rejected, so a shared edge is covered once.
bool topOrLeft(const Vert& a, const Vert& b) {
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    return (dy == 0.0 && dx > 0.0) || dy < 0.0;
}

bool accepts(double weight, const Vert& a, const Vert& b) {
    if (weight > 0.0) return true;
    if (weight < 0.0) return false;
    return topOrLeft(a, b);
}

// UV (0, 0) is the top-left corner of the image, not the center of texel 0.
// Texel (i, j) is centered at ((i + 0.5) / width, (j + 0.5) / height).
// Color is filtered premultiplied by alpha, as blur does, so a transparent
// texel's RGB does not darken its neighbours. When the four alphas match,
// that equals filtering each channel alone, which is done directly.
Color sampleBilinear(const Canvas& source, double u, double v) {
    const auto axis = [](double sample, u32 size) {
        struct Axis {
            u32 i0;
            u32 i1;
            double t;
        };
        if (size <= 1) return Axis{0, 0, 0.0};
        const double limit = static_cast<double>(size - 1);
        if (!(sample > 0.0)) return Axis{0, 0, 0.0};
        if (sample >= limit) return Axis{size - 1, size - 1, 0.0};
        const auto i0 = static_cast<u32>(std::floor(sample));
        return Axis{i0, i0 + 1, sample - static_cast<double>(i0)};
    };
    const auto x = axis(u * static_cast<double>(source.width) - 0.5, source.width);
    const auto y = axis(v * static_cast<double>(source.height) - 0.5, source.height);
    const Color c00 = source.at(x.i0, y.i0);
    const Color c10 = source.at(x.i1, y.i0);
    const Color c01 = source.at(x.i0, y.i1);
    const Color c11 = source.at(x.i1, y.i1);
    // Four equal texels blend to that texel whatever the weights: each mix
    // misses its channel by rounding far below the half that would move it.
    if (c00 == c10 && c00 == c01 && c00 == c11) return c00.a == 0 ? Color{} : c00;
    const auto mix = [&](double a, double b, double c, double d) {
        const double top = a * (1.0 - x.t) + b * x.t;
        const double bottom = c * (1.0 - x.t) + d * x.t;
        return top * (1.0 - y.t) + bottom * y.t;
    };
    const auto byte = [](double value) { return static_cast<u8>(std::floor(std::clamp(value, 0.0, 255.0) + 0.5)); };
    if (c00.a == c10.a && c00.a == c01.a && c00.a == c11.a) {
        if (c00.a == 0) return Color{};
        const auto channel = [&](u8 a, u8 b, u8 c, u8 d) { return byte(mix(a, b, c, d)); };
        return {channel(c00.r, c10.r, c01.r, c11.r), channel(c00.g, c10.g, c01.g, c11.g),
                channel(c00.b, c10.b, c01.b, c11.b), c00.a};
    }
    const double alpha = mix(c00.a, c10.a, c01.a, c11.a);
    const u8 coverage = byte(alpha);
    if (coverage == 0) return Color{};
    const auto weighted = [](u8 value, u8 a) { return static_cast<double>(value) * static_cast<double>(a) / 255.0; };
    const auto channel = [&](u8 a, u8 b, u8 c, u8 d) {
        return byte(mix(weighted(a, c00.a), weighted(b, c10.a), weighted(c, c01.a), weighted(d, c11.a)) * 255.0 /
                    alpha);
    };
    return {channel(c00.r, c10.r, c01.r, c11.r), channel(c00.g, c10.g, c01.g, c11.g),
            channel(c00.b, c10.b, c01.b, c11.b), coverage};
}

void validateInput(const Input& input) {
    if (input.indices.size() % 3 != 0) invalid("mesh index count is not a multiple of 3");
    if (input.globalUvCorners.size() != input.indices.size())
        invalid("mesh global UV count does not match the index count");
    if (input.indices.size() / 3 > std::numeric_limits<u32>::max())
        invalid("mesh index buffer holds more triangles than a u32 index reaches");
    const auto triangleCount = static_cast<u32>(input.indices.size() / 3);
    for (const Vec2 uv : input.globalUvCorners) checkUv(uv, "global");

    std::unordered_set<std::string_view> names;
    // One bit per mesh triangle, cleared after each region.
    std::vector<bool> listed(triangleCount);
    for (const Region& region : input.regions) {
        if (!names.insert(region.name).second)
            invalid("mesh region name \"" + std::string(region.name) + "\" is duplicated");
        for (const RegionTriangle& triangle : region.triangles) {
            if (triangle.triangleIndex >= triangleCount)
                invalid("mesh triangle index " + std::to_string(triangle.triangleIndex) +
                        " is outside the index buffer");
            if (listed[triangle.triangleIndex])
                invalid("mesh triangle " + std::to_string(triangle.triangleIndex) +
                        " is listed more than once in a region");
            listed[triangle.triangleIndex] = true;
            for (const Vec2 uv : triangle.localUv) checkUv(uv, "local");
        }
        for (const RegionTriangle& triangle : region.triangles) listed[triangle.triangleIndex] = false;
    }
}

Prepared prepare(const Input& input, const RegionTriangle& triangle, u32 atlasWidth, u32 atlasHeight) {
    Prepared prepared;
    prepared.index = triangle.triangleIndex;
    const std::size_t corner = static_cast<std::size_t>(triangle.triangleIndex) * 3;
    for (int i = 0; i < 3; ++i) {
        const Vec2 global = input.globalUvCorners[corner + static_cast<std::size_t>(i)];
        const Vec2 local = triangle.localUv[static_cast<std::size_t>(i)];
        prepared.v[i] = Vert{static_cast<double>(global.x) * atlasWidth,
                             static_cast<double>(global.y) * atlasHeight,
                             static_cast<double>(local.x), static_cast<double>(local.y)};
    }
    // One winding from here on, so reversed input covers the same edges.
    if (cross(prepared.v[0], prepared.v[1], prepared.v[2]) < 0.0) std::swap(prepared.v[1], prepared.v[2]);
    if (cross(prepared.v[0], prepared.v[1], prepared.v[2]) == 0.0)
        invalid("mesh triangle " + std::to_string(triangle.triangleIndex) + " is degenerate");
    return prepared;
}

// The atlas texels whose centers a triangle's bounding box can reach.
struct TexelRange {
    int xBegin;
    int xEnd;
    int yBegin;
    int yEnd;

    bool contains(int x, int y) const { return x >= xBegin && x <= xEnd && y >= yBegin && y <= yEnd; }
};

TexelRange texelRange(const Prepared& triangle, u32 atlasWidth, u32 atlasHeight) {
    double minX = triangle.v[0].x, maxX = minX, minY = triangle.v[0].y, maxY = minY;
    for (int i = 1; i < 3; ++i) {
        minX = std::min(minX, triangle.v[i].x);
        maxX = std::max(maxX, triangle.v[i].x);
        minY = std::min(minY, triangle.v[i].y);
        maxY = std::max(maxY, triangle.v[i].y);
    }
    return {std::max(0, static_cast<int>(std::floor(minX))),
            std::min(static_cast<int>(atlasWidth) - 1, static_cast<int>(std::floor(maxX))),
            std::max(0, static_cast<int>(std::floor(minY))),
            std::min(static_cast<int>(atlasHeight) - 1, static_cast<int>(std::floor(maxY)))};
}

using Weights = std::array<double, 3>;

// The edge function of a→b at `point`. Two triangles walk a shared edge in
// opposite directions, and the rounded products depend on which end they
// start from. Starting from the same end for both makes their values exact
// opposites, so a center within rounding of the edge goes to exactly one.
double edge(const Vert& a, const Vert& b, const Vert& point) {
    const bool forward = a.x < b.x || (a.x == b.x && a.y <= b.y);
    return forward ? cross(a, b, point) : -cross(b, a, point);
}

// Edge weights at texel (x, y)'s center; false when the fill rule leaves it out.
bool weigh(const Prepared& triangle, int x, int y, Weights& w) {
    const Vert point{static_cast<double>(x) + 0.5, static_cast<double>(y) + 0.5, 0, 0};
    w[0] = edge(triangle.v[1], triangle.v[2], point);
    w[1] = edge(triangle.v[2], triangle.v[0], point);
    w[2] = edge(triangle.v[0], triangle.v[1], point);
    return accepts(w[0], triangle.v[1], triangle.v[2]) && accepts(w[1], triangle.v[2], triangle.v[0]) &&
           accepts(w[2], triangle.v[0], triangle.v[1]);
}

// The texels of one row whose centers the triangle can hold; empty when
// `begin > end`.
struct RowSpan {
    int begin;
    int end;
};

// Where row y's line of centers crosses the triangle, as texels. The bounds
// lean outward by a millionth of a texel, far more than rounding moves a
// crossing or an edge test, so the span only leaves out texels that `weigh`
// refuses. It decides nothing itself.
RowSpan rowSpan(const Prepared& triangle, const TexelRange& range, int y) {
    const double line = static_cast<double>(y) + 0.5;
    double low = std::numeric_limits<double>::infinity();
    double high = -low;
    for (int i = 0; i < 3; ++i) {
        const Vert& a = triangle.v[i];
        const Vert& b = triangle.v[(i + 1) % 3];
        if ((a.y < line && b.y < line) || (a.y > line && b.y > line)) continue;
        const double left = std::min(a.x, b.x);
        const double right = std::max(a.x, b.x);
        if (a.y == b.y) {
            low = std::min(low, left);
            high = std::max(high, right);
            continue;
        }
        const double x = std::clamp(a.x + (line - a.y) * (b.x - a.x) / (b.y - a.y), left, right);
        low = std::min(low, x);
        high = std::max(high, x);
    }
    if (low > high) return {1, 0};
    const double slack = 1e-6;
    return {std::max(range.xBegin, static_cast<int>(std::ceil(low - 0.5 - slack))),
            std::min(range.xEnd, static_cast<int>(std::floor(high - 0.5 + slack)))};
}

// Visits each covered texel; `row` hears the texels of each row of the
// triangle's bounding box, whether or not the triangle reaches them.
template <class Visit, class Row>
void forEachTexel(const Prepared& triangle, u32 atlasWidth, u32 atlasHeight, Visit&& visit, Row&& row) {
    const TexelRange range = texelRange(triangle, atlasWidth, atlasHeight);
    Weights w{};
    for (int y = range.yBegin; y <= range.yEnd; ++y) {
        const RowSpan span = rowSpan(triangle, range, y);
        for (int x = span.begin; x <= span.end; ++x)
            if (weigh(triangle, x, y, w)) visit(x, y, w);
        if (range.xEnd >= range.xBegin) row(static_cast<u64>(range.xEnd - range.xBegin + 1));
    }
}

// The earlier triangle that covers texel (x, y). Only an error is built from it.
u32 earlierOwner(const std::vector<Prepared>& triangles, std::size_t before, int x, int y, u32 atlasWidth,
                 u32 atlasHeight) {
    Weights w{};
    for (std::size_t i = 0; i < before; ++i)
        if (texelRange(triangles[i], atlasWidth, atlasHeight).contains(x, y) && weigh(triangles[i], x, y, w))
            return triangles[i].index;
    return triangles[before].index;
}

// One bit per atlas texel: a texel that a second triangle also covers is a conflict.
void checkOverlap(const std::vector<Prepared>& triangles, u32 atlasWidth, u32 atlasHeight, const Work& work) {
    std::vector<std::uint64_t> covered((static_cast<std::size_t>(atlasWidth) * atlasHeight + 63) / 64);
    for (std::size_t i = 0; i < triangles.size(); ++i) {
        forEachTexel(triangles[i], atlasWidth, atlasHeight, [&](int x, int y, const Weights&) {
            const std::size_t texel = static_cast<std::size_t>(y) * atlasWidth + static_cast<std::size_t>(x);
            const std::uint64_t bit = std::uint64_t{1} << (texel % 64);
            if ((covered[texel / 64] & bit) == 0) {
                covered[texel / 64] |= bit;
                return;
            }
            invalid("mesh triangles " + std::to_string(earlierOwner(triangles, i, x, y, atlasWidth, atlasHeight)) +
                    " and " + std::to_string(triangles[i].index) + " cover the same atlas texel");
        }, [&](u64 texels) { if (work) work(texels); });
    }
}

} // namespace

void validate(const Input& input) { validateInput(input); }

const Region* findRegion(const Input& input, std::string_view name) {
    for (const Region& region : input.regions)
        if (region.name == name) return &region;
    return nullptr;
}

PreparedRegion prepareRegion(const Input& input, const Region& region, u32 atlasWidth, u32 atlasHeight) {
    checkSide(atlasWidth, atlasHeight, "atlas");
    PreparedRegion prepared;
    prepared.atlasWidth = atlasWidth;
    prepared.atlasHeight = atlasHeight;
    prepared.triangles.reserve(region.triangles.size());
    for (const RegionTriangle& triangle : region.triangles)
        prepared.triangles.push_back(prepare(input, triangle, atlasWidth, atlasHeight));
    return prepared;
}

void checkOverlaps(std::span<const PreparedRegion> regions, const Work& work) {
    if (regions.empty()) return;
    const u32 atlasWidth = regions.front().atlasWidth;
    const u32 atlasHeight = regions.front().atlasHeight;
    // A triangle shared by several regions covers its texels once.
    std::vector<bool> seen;
    std::vector<Prepared> distinct;
    for (const PreparedRegion& region : regions) {
        if (region.atlasWidth != atlasWidth || region.atlasHeight != atlasHeight)
            invalid("mesh regions were prepared for different atlas sizes");
        for (const Prepared& triangle : region.triangles) {
            if (triangle.index >= seen.size()) seen.resize(static_cast<std::size_t>(triangle.index) + 1);
            if (seen[triangle.index]) continue;
            seen[triangle.index] = true;
            distinct.push_back(triangle);
        }
    }
    checkOverlap(distinct, atlasWidth, atlasHeight, work);
}

void paintRegionRuns(const PreparedRegion& region, const Canvas& local, const PaintRun& paint, const Work& work) {
    checkSide(local.width, local.height, "local canvas");
    if (local.pixels.size() != static_cast<std::size_t>(local.width) * local.height)
        invalid("mesh local canvas pixel count does not match its dimensions");
    // The samples of one run: neighbours in a row, in the order they are covered.
    std::array<Color, 256> samples;
    std::size_t count = 0;
    u32 runX = 0;
    u32 runY = 0;
    const auto flush = [&] {
        if (count != 0) paint(runX, runY, std::span<const Color>(samples.data(), count));
        count = 0;
    };
    for (const Prepared& triangle : region.triangles) {
        forEachTexel(triangle, region.atlasWidth, region.atlasHeight, [&](int x, int y, const Weights& w) {
            const double u = (w[0] * triangle.v[0].u + w[1] * triangle.v[1].u + w[2] * triangle.v[2].u) /
                             (w[0] + w[1] + w[2]);
            const double v = (w[0] * triangle.v[0].v + w[1] * triangle.v[1].v + w[2] * triangle.v[2].v) /
                             (w[0] + w[1] + w[2]);
            const auto ux = static_cast<u32>(x);
            const auto uy = static_cast<u32>(y);
            if (count == samples.size() || (count != 0 && (uy != runY || ux != runX + count))) flush();
            if (count == 0) {
                runX = ux;
                runY = uy;
            }
            samples[count++] = sampleBilinear(local, u, v);
        }, [&](u64 texels) {
            flush();
            if (work) work(texels);
        });
    }
}

void paintRegion(const PreparedRegion& region, const Canvas& local, const Paint& paint, const Work& work) {
    paintRegionRuns(region, local, [&](u32 x, u32 y, std::span<const Color> samples) {
        for (const Color sample : samples) paint(x++, y, sample);
    }, work);
}

Canvas mapRegion(const Input& input, std::string_view regionName, const Canvas& local, u32 atlasWidth,
                 u32 atlasHeight) {
    checkSide(atlasWidth, atlasHeight, "atlas");
    checkSide(local.width, local.height, "local canvas");
    if (local.pixels.size() != static_cast<std::size_t>(local.width) * local.height)
        invalid("mesh local canvas pixel count does not match its dimensions");
    validateInput(input);
    const Region* region = findRegion(input, regionName);
    if (region == nullptr)
        invalid("mesh region \"" + std::string(regionName) + "\" was not supplied");

    const PreparedRegion prepared = prepareRegion(input, *region, atlasWidth, atlasHeight);
    // Conflict checks finish before the atlas exists, so a rejection publishes nothing.
    checkOverlaps(std::span(&prepared, 1));

    Canvas atlas;
    atlas.resize(atlasWidth, atlasHeight);
    paintRegion(prepared, local, [&](u32 x, u32 y, Color sample) {
        Color& destination = atlas.at(x, y);
        destination = composePixel(destination, sample, CompositionMode::SourceOver);
    });
    return atlas;
}

} // namespace iprop::mesh
