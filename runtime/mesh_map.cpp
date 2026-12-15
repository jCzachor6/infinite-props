#include "iprop/MeshMap.hpp"

#include "iprop/Compositor.hpp"
#include "iprop/Constants.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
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

// Screen corner of a prepared triangle. x/y are atlas pixels (y down).
// u/v are the regional canvas coordinates carried by that corner.
struct Vert {
    double x = 0;
    double y = 0;
    double u = 0;
    double v = 0;
};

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

struct Prepared {
    u32 index = 0;
    Vert v[3]{};
};

void validateInput(const Input& input) {
    if (input.indices.size() % 3 != 0) invalid("mesh index count is not a multiple of 3");
    if (input.globalUvCorners.size() != input.indices.size())
        invalid("mesh global UV count does not match the index count");
    const auto triangleCount = static_cast<u32>(input.indices.size() / 3);
    for (const Vec2 uv : input.globalUvCorners) checkUv(uv, "global");

    std::unordered_set<std::string_view> names;
    for (const Region& region : input.regions) {
        if (!names.insert(region.name).second)
            invalid("mesh region name \"" + std::string(region.name) + "\" is duplicated");
        std::unordered_set<u32> seen;
        for (const RegionTriangle& triangle : region.triangles) {
            if (triangle.triangleIndex >= triangleCount)
                invalid("mesh triangle index " + std::to_string(triangle.triangleIndex) +
                        " is outside the index buffer");
            if (!seen.insert(triangle.triangleIndex).second)
                invalid("mesh triangle " + std::to_string(triangle.triangleIndex) +
                        " is listed more than once in a region");
            for (const Vec2 uv : triangle.localUv) checkUv(uv, "local");
        }
    }
}

const Region* findRegion(const Input& input, std::string_view name) {
    for (const Region& region : input.regions)
        if (region.name == name) return &region;
    return nullptr;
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

struct Paint {
    u32 x;
    u32 y;
    Color color;
};

std::vector<Paint> cover(const std::vector<Prepared>& triangles, const Canvas& local, u32 atlasWidth,
                         u32 atlasHeight) {
    std::unordered_map<std::uint64_t, u32> owner;
    std::vector<Paint> paints;
    for (const Prepared& triangle : triangles) {
        double minX = triangle.v[0].x, maxX = minX, minY = triangle.v[0].y, maxY = minY;
        for (int i = 1; i < 3; ++i) {
            minX = std::min(minX, triangle.v[i].x);
            maxX = std::max(maxX, triangle.v[i].x);
            minY = std::min(minY, triangle.v[i].y);
            maxY = std::max(maxY, triangle.v[i].y);
        }
        const int xBegin = std::max(0, static_cast<int>(std::floor(minX)));
        const int yBegin = std::max(0, static_cast<int>(std::floor(minY)));
        const int xEnd = std::min(static_cast<int>(atlasWidth) - 1, static_cast<int>(std::floor(maxX)));
        const int yEnd = std::min(static_cast<int>(atlasHeight) - 1, static_cast<int>(std::floor(maxY)));
        for (int y = yBegin; y <= yEnd; ++y) {
            for (int x = xBegin; x <= xEnd; ++x) {
                const Vert point{static_cast<double>(x) + 0.5, static_cast<double>(y) + 0.5, 0, 0};
                const double w0 = cross(triangle.v[1], triangle.v[2], point);
                const double w1 = cross(triangle.v[2], triangle.v[0], point);
                const double w2 = cross(triangle.v[0], triangle.v[1], point);
                if (!accepts(w0, triangle.v[1], triangle.v[2]) || !accepts(w1, triangle.v[2], triangle.v[0]) ||
                    !accepts(w2, triangle.v[0], triangle.v[1]))
                    continue;
                const auto key = (static_cast<std::uint64_t>(static_cast<u32>(y)) << 32) |
                                 static_cast<u32>(x);
                const auto [it, inserted] = owner.emplace(key, triangle.index);
                if (!inserted) {
                    invalid("mesh triangles " + std::to_string(it->second) + " and " +
                            std::to_string(triangle.index) + " cover the same atlas texel");
                }
                const double u = (w0 * triangle.v[0].u + w1 * triangle.v[1].u + w2 * triangle.v[2].u) /
                                 (w0 + w1 + w2);
                const double v = (w0 * triangle.v[0].v + w1 * triangle.v[1].v + w2 * triangle.v[2].v) /
                                 (w0 + w1 + w2);
                paints.push_back(Paint{static_cast<u32>(x), static_cast<u32>(y), sampleBilinear(local, u, v)});
            }
        }
    }
    return paints;
}

} // namespace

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

    std::vector<Prepared> triangles;
    triangles.reserve(region->triangles.size());
    for (const RegionTriangle& triangle : region->triangles)
        triangles.push_back(prepare(input, triangle, atlasWidth, atlasHeight));
    // Conflict checks finish before the atlas exists, so a rejection publishes nothing.
    const std::vector<Paint> paints = cover(triangles, local, atlasWidth, atlasHeight);

    Canvas atlas;
    atlas.resize(atlasWidth, atlasHeight);
    for (const Paint& paint : paints) {
        Color& destination = atlas.at(paint.x, paint.y);
        destination = composePixel(destination, paint.color, CompositionMode::SourceOver);
    }
    return atlas;
}

} // namespace iprop::mesh
