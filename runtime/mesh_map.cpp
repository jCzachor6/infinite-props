#include "iprop/MeshMap.hpp"

#include "iprop/Compositor.hpp"
#include "iprop/Constants.hpp"
#include "iprop/NormalMap.hpp"

#include <algorithm>
#include <array>
#include <bit>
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

// The four texels a sample reads on a canvas and how it weighs them. UV
// (0, 0) is the top-left corner of the canvas, not the center of texel 0:
// texel (i, j) is centered at ((i + 0.5) / width, (j + 0.5) / height).
struct Taps {
    u32 x0;
    u32 x1;
    u32 y0;
    u32 y1;
    double tx;
    double ty;
};

inline Taps taps(u32 width, u32 height, double u, double v) {
    const auto axis = [](double sample, u32 size, u32& i0, u32& i1, double& t) {
        i0 = i1 = 0;
        t = 0.0;
        if (size <= 1 || !(sample > 0.0)) return;
        if (sample >= static_cast<double>(size - 1)) {
            i0 = i1 = size - 1;
            return;
        }
        i0 = static_cast<u32>(std::floor(sample));
        i1 = i0 + 1;
        t = sample - static_cast<double>(i0);
    };
    Taps at{};
    axis(u * static_cast<double>(width) - 0.5, width, at.x0, at.x1, at.tx);
    axis(v * static_cast<double>(height) - 0.5, height, at.y0, at.y1, at.ty);
    return at;
}

// Color is filtered premultiplied by alpha, as blur does, so a transparent
// texel's RGB does not darken its neighbours. When the four alphas match,
// that equals filtering each channel alone, which is done directly.
Color mixTexels(Color c00, Color c10, Color c01, Color c11, double tx, double ty) {
    const auto mix = [&](double a, double b, double c, double d) {
        const double top = a * (1.0 - tx) + b * tx;
        const double bottom = c * (1.0 - tx) + d * tx;
        return top * (1.0 - ty) + bottom * ty;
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

// Four equal texels blend to that texel whatever the weights: each mix misses
// its channel by rounding far below the half that would move it. The four are
// compared as words, which is what makes this test cheaper than the mix.
IPROP_ALWAYS_INLINE Color blend(Color c00, Color c10, Color c01, Color c11, double tx, double ty) {
    const auto word = [](Color color) { return std::bit_cast<std::uint32_t>(color); };
    if (((word(c00) ^ word(c10)) | (word(c00) ^ word(c01)) | (word(c00) ^ word(c11))) == 0)
        return c00.a == 0 ? Color{} : c00;
    return mixTexels(c00, c10, c01, c11, tx, ty);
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

void paintRegionRuns(const PreparedRegion& region, u32 width, u32 height, std::span<const Source> sources,
                     const PaintRuns& paint, const Work& work, std::size_t from, std::size_t to) {
    checkSide(width, height, "local canvas");
    for (const Source& source : sources) {
        if (source.canvas == nullptr) {
            if (source.pixel == nullptr || !*source.pixel) invalid("mesh source has no pixels");
        } else if (source.canvas->pixels.size() !=
                   static_cast<std::size_t>(source.canvas->width) * source.canvas->height) {
            invalid("mesh local canvas pixel count does not match its dimensions");
        } else if (source.canvas->width != width || source.canvas->height != height) {
            invalid("mesh sources are not of one canvas size");
        }
    }
    if (sources.empty()) return;
    // The scan fills a batch: the taps of each covered texel, and the runs
    // those texels form, a run being the neighbouring texels of one row that
    // one triangle covers. A full batch is sampled, source by source, and
    // handed over; so is what is left at the end.
    constexpr std::size_t kBatch = kMaxRun;
    std::array<Taps, kBatch> taken;
    std::array<Run, kBatch> rows;
    std::vector<Color> samples(sources.size() * kBatch);
    std::vector<std::span<const Color>> spans(sources.size());
    for (std::size_t s = 0; s < sources.size(); ++s) spans[s] = {samples.data() + s * kBatch, kBatch};
    const auto hand = [&](std::size_t texels, std::size_t runs) {
        for (std::size_t s = 0; s < sources.size(); ++s) {
            Color* const out = samples.data() + s * kBatch;
            if (sources[s].canvas != nullptr) {
                const Color* const pixels = sources[s].canvas->pixels.data();
                for (std::size_t i = 0; i < texels; ++i) {
                    const Taps& at = taken[i];
                    const Color* const top = pixels + static_cast<std::size_t>(at.y0) * width;
                    const Color* const bottom = pixels + static_cast<std::size_t>(at.y1) * width;
                    out[i] = blend(top[at.x0], top[at.x1], bottom[at.x0], bottom[at.x1], at.tx, at.ty);
                }
            } else {
                const auto& pixel = *sources[s].pixel;
                for (std::size_t i = 0; i < texels; ++i) {
                    const Taps& at = taken[i];
                    out[i] = blend(pixel(at.x0, at.y0), pixel(at.x1, at.y0), pixel(at.x0, at.y1),
                                   pixel(at.x1, at.y1), at.tx, at.ty);
                }
            }
        }
        paint(std::span<const Run>(rows.data(), runs), spans);
    };
    std::size_t texels = 0; // in the open batch
    std::size_t runs = 0;   // closed in the open batch
    Weights w{};
    for (std::size_t place = from; place < std::min(to, region.triangles.size()); ++place) {
        const Prepared& triangle = region.triangles[place];
        const TexelRange range = texelRange(triangle, region.atlasWidth, region.atlasHeight);
        for (int y = range.yBegin; y <= range.yEnd; ++y) {
            const RowSpan span = rowSpan(triangle, range, y);
            // The open run holds the batch's texels from `first` on; it starts at `left`.
            std::size_t first = texels;
            int left = span.begin;
            const auto close = [&] {
                if (texels == first) return;
                rows[runs++] = {static_cast<u32>(left), static_cast<u32>(y), static_cast<u32>(first),
                                static_cast<u32>(texels - first), static_cast<u32>(place)};
                first = texels;
            };
            for (int x = span.begin; x <= span.end; ++x) {
                if (!weigh(triangle, x, y, w)) {
                    close();
                    continue;
                }
                if (texels == first) left = x;
                const double u = (w[0] * triangle.v[0].u + w[1] * triangle.v[1].u + w[2] * triangle.v[2].u) /
                                 (w[0] + w[1] + w[2]);
                const double v = (w[0] * triangle.v[0].v + w[1] * triangle.v[1].v + w[2] * triangle.v[2].v) /
                                 (w[0] + w[1] + w[2]);
                // Every source is read at the same taps: they share the canvas's size.
                taken[texels++] = taps(width, height, u, v);
                if (texels == kBatch) {
                    close();
                    hand(texels, runs);
                    texels = runs = first = 0;
                }
            }
            close();
            if (work && range.xEnd >= range.xBegin) work(static_cast<u64>(range.xEnd - range.xBegin + 1));
        }
    }
    if (texels != 0) hand(texels, runs);
}

Turn turnOf(const AtlasTriangle& triangle, u32 width, u32 height) {
    // The edges from corner 0 on the atlas and on the canvas; a prepared
    // triangle is wound so that its doubled area `d` is positive. On the
    // grids of spec format §37.4 every product and difference is exact, so
    // each entry is one rounding of a number the mapping alone decides,
    // whatever corner the triangle starts at and however a quad is split.
    const AtlasCorner& a = triangle.v[0];
    const AtlasCorner& b = triangle.v[1];
    const AtlasCorner& c = triangle.v[2];
    const double w = static_cast<double>(width);
    const double h = static_cast<double>(height);
    const double e1x = b.x - a.x, e1y = b.y - a.y, e2x = c.x - a.x, e2y = c.y - a.y;
    const double f1x = (b.u - a.u) * w, f1y = (b.v - a.v) * h;
    const double f2x = (c.u - a.u) * w, f2y = (c.v - a.v) * h;
    const double d = e1x * e2y - e1y * e2x;
    return {(f1x * e2y - f2x * e1y) / d, (f2x * e1x - f1x * e2x) / d,
            (f1y * e2y - f2y * e1y) / d, (f2y * e1x - f1y * e2x) / d};
}

Color turnDirection(Color sample, const Turn& k, DirectionKind kind) {
    // R and G each 127 or 128 hold a lean the encoding cannot tell from none.
    const auto small = [](u8 value) { return value == 127 || value == 128; };
    if (sample.a == 0 || (small(sample.r) && small(sample.g))) return sample;
    // The lean, y upward, as a reader decodes it.
    const double x = static_cast<double>(sample.r) / 127.5 - 1.0;
    const double y = static_cast<double>(sample.g) / 127.5 - 1.0;
    double tx = 0.0;
    double ty = 0.0;
    if (kind == DirectionKind::Slope) {
        // A slope is a gradient: it maps through the transpose of K, with y
        // flipped on the way into pixel axes and back.
        tx = k.xx * x - k.yx * y;
        ty = k.yy * y - k.xy * x;
    } else {
        // A vector along the surface maps through the inverse of K: its
        // adjugate, signed by its determinant.
        const double sign = k.xx * k.yy - k.xy * k.yx < 0.0 ? -1.0 : 1.0;
        tx = sign * (k.yy * x + k.xy * y);
        ty = sign * (k.yx * x + k.xx * y);
    }
    const double turned = std::sqrt(tx * tx + ty * ty);
    // A triangle whose canvas corners are collinear can take the lean to
    // nothing: no lean is left to turn.
    if (!(turned > 0.0)) return {128, 128, sample.b, sample.a};
    const double scale = std::sqrt(x * x + y * y) / turned;
    return {detail::directionByte(tx * scale), detail::directionByte(ty * scale), sample.b, sample.a};
}

void paintRegion(const PreparedRegion& region, const Canvas& local, const Paint& paint, const Work& work) {
    const Source source{&local, nullptr};
    paintRegionRuns(region, local.width, local.height, std::span<const Source>(&source, 1),
                    [&](std::span<const Run> runs, std::span<const std::span<const Color>> samples) {
                        for (const Run& run : runs)
                            for (u32 i = 0; i < run.count; ++i) paint(run.x + i, run.y, samples[0][run.first + i]);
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
