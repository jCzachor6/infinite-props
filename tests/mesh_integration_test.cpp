#include <catch2/catch_test_macros.hpp>

#include "iprop/Compositor.hpp"
#include "iprop/MeshMap.hpp"
#include "support/mesh_fixture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <numeric>
#include <string>
#include <string_view>
#include <vector>

using namespace iprop;
using namespace mesh_test;

namespace {

// xorshift64*: the same values on every platform.
struct Random {
    u64 state;
    u64 next() {
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        return state * 0x2545F4914F6CDD1Dull;
    }
    u32 below(u32 bound) { return static_cast<u32>((next() >> 33) % bound); }
};

// ---- The mapping of spec format §37.3, written texel by texel from its text.
// It shares no code with the runtime's mapper. Corners lie on a 1/64 texel
// grid, where whole numbers decide exactly which triangle owns a center.

constexpr long long kGrid = 64;

struct RefCorner {
    long long x = 0; // atlas position in 1/64 texel
    long long y = 0;
    double u = 0; // local UV
    double v = 0;
};
using RefTriangle = std::array<RefCorner, 3>;

long long sideOf(const RefCorner& a, const RefCorner& b, long long x, long long y) {
    return (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
}

// A top edge is horizontal with the triangle below it; a left edge has the
// triangle to its right.
bool topOrLeft(const RefCorner& a, const RefCorner& b, const RefCorner& opposite) {
    if (a.y == b.y) return opposite.y > a.y;
    const long long across = (opposite.x - a.x) * (b.y - a.y) - (b.x - a.x) * (opposite.y - a.y);
    return b.y > a.y ? across > 0 : across < 0;
}

// Whether texel (x, y) belongs to the triangle and the local UV at its center.
bool owns(const RefTriangle& t, u32 x, u32 y, double& u, double& v) {
    const long long px = kGrid * x + kGrid / 2;
    const long long py = kGrid * y + kGrid / 2;
    const long long area = sideOf(t[0], t[1], t[2].x, t[2].y);
    double weight[3];
    for (std::size_t i = 0; i < 3; ++i) {
        const RefCorner& a = t[(i + 1) % 3];
        const RefCorner& b = t[(i + 2) % 3];
        const long long side = area > 0 ? sideOf(a, b, px, py) : -sideOf(a, b, px, py);
        if (side < 0 || (side == 0 && !topOrLeft(a, b, t[i]))) return false;
        weight[i] = static_cast<double>(side) / static_cast<double>(std::llabs(area));
    }
    u = weight[0] * t[0].u + weight[1] * t[1].u + weight[2] * t[2].u;
    v = weight[0] * t[0].v + weight[1] * t[1].v + weight[2] * t[2].v;
    return true;
}

// Bilinear between texel centers, clamped at the borders, color weighted by
// alpha; a sample whose alpha rounds to zero is transparent black.
Color sampleReference(const Canvas& canvas, double u, double v) {
    struct Axis {
        u32 low;
        u32 high;
        double t;
    };
    const auto axis = [](double at, u32 size) {
        const double position = std::clamp(at * size - 0.5, 0.0, static_cast<double>(size - 1));
        const auto low = static_cast<u32>(std::floor(position));
        return Axis{low, std::min(low + 1, size - 1), position - low};
    };
    const Axis x = axis(u, canvas.width);
    const Axis y = axis(v, canvas.height);
    const double weights[4]{(1 - x.t) * (1 - y.t), x.t * (1 - y.t), (1 - x.t) * y.t, x.t * y.t};
    const Color texels[4]{canvas.at(x.low, y.low), canvas.at(x.high, y.low), canvas.at(x.low, y.high),
                          canvas.at(x.high, y.high)};
    double alpha = 0, red = 0, green = 0, blue = 0;
    for (int i = 0; i < 4; ++i) {
        const double w = weights[i] * texels[i].a;
        alpha += w;
        red += w * texels[i].r;
        green += w * texels[i].g;
        blue += w * texels[i].b;
    }
    const auto byte = [](double value) { return static_cast<u8>(std::floor(value + 0.5)); };
    if (byte(alpha) == 0) return {};
    return {byte(red / alpha), byte(green / alpha), byte(blue / alpha), byte(alpha)};
}

// Hands `paint` every texel a triangle of the region owns, in region order,
// with its sample. Returns how many triangles own each texel.
template <class Paint>
std::vector<u8> mapReference(const mesh::Input& input, std::string_view name, const Canvas& canvas, u32 width,
                             u32 height, Paint&& paint) {
    std::vector<u8> owners(static_cast<std::size_t>(width) * height);
    for (const mesh::Region& region : input.regions) {
        if (region.name != name) continue;
        for (const mesh::RegionTriangle& member : region.triangles) {
            RefTriangle t;
            for (std::size_t i = 0; i < 3; ++i) {
                const Vec2 global = input.globalUvCorners[static_cast<std::size_t>(member.triangleIndex) * 3 + i];
                const double gx = static_cast<double>(global.x) * width * kGrid;
                const double gy = static_cast<double>(global.y) * height * kGrid;
                REQUIRE(gx == std::floor(gx));
                REQUIRE(gy == std::floor(gy));
                t[i] = {static_cast<long long>(gx), static_cast<long long>(gy), member.localUv[i].x,
                        member.localUv[i].y};
            }
            REQUIRE(sideOf(t[0], t[1], t[2].x, t[2].y) != 0);
            for (u32 y = 0; y < height; ++y)
                for (u32 x = 0; x < width; ++x) {
                    double u = 0, v = 0;
                    if (!owns(t, x, y, u, v)) continue;
                    ++owners[static_cast<std::size_t>(y) * width + x];
                    paint(x, y, sampleReference(canvas, u, v));
                }
        }
    }
    return owners;
}

// The rounding two equivalent mappings may differ by (spec format §37.4): one
// step in each 8-bit channel. A sample that faint may round to nothing on one
// side.
bool withinAStep(Color got, Color want) {
    if (got.a <= 1 && want.a <= 1) return true;
    const auto close = [](u8 a, u8 b) { return std::abs(static_cast<int>(a) - static_cast<int>(b)) <= 1; };
    return close(got.r, want.r) && close(got.g, want.g) && close(got.b, want.b) && close(got.a, want.a);
}

Canvas randomCanvas(Random& random, u32 width, u32 height, bool opaque) {
    Canvas canvas;
    canvas.resize(width, height);
    for (Color& pixel : canvas.pixels) {
        const u32 kind = random.below(4);
        const u8 alpha = opaque || kind == 0 ? 255 : kind == 1 ? 0 : static_cast<u8>(random.below(256));
        pixel = {static_cast<u8>(random.below(256)), static_cast<u8>(random.below(256)),
                 static_cast<u8>(random.below(256)), alpha};
    }
    return canvas;
}

// ---- Host meshes

using Triple = std::array<Vec2, 3>;
using Quad = std::array<Vec2, 4>; // top-left, top-right, bottom-right, bottom-left

Quad box(float x0, float y0, float x1, float y1) { return {Vec2{x0, y0}, Vec2{x1, y0}, Vec2{x1, y1}, Vec2{x0, y1}}; }
const Quad kWhole = box(0, 0, 1, 1);

struct Member {
    const char* region;
    Quad local;
};

enum class Split { Forward, Backward, Fan };

Vec2 middle(Vec2 a, Vec2 b) { return {(a.x + b.x) / 2, (a.y + b.y) / 2}; }

// Adds a quad whose corners are atlas pixels. Each member region reads its
// own local quad there. Every split is the same mapping when the quad and its
// local quads are parallelograms; otherwise only Forward is used.
void addQuad(HostMesh& host, const Quad& atlas, std::initializer_list<Member> members, Split split = Split::Forward) {
    std::vector<std::array<std::size_t, 3>> corners;
    if (split == Split::Forward) corners = {{0, 1, 2}, {0, 2, 3}};
    if (split == Split::Backward) corners = {{0, 1, 3}, {1, 2, 3}};
    if (split == Split::Fan) corners = {{0, 1, 4}, {1, 2, 4}, {2, 3, 4}, {3, 0, 4}};
    const auto withCenter = [](const Quad& quad) {
        return std::array<Vec2, 5>{quad[0], quad[1], quad[2], quad[3], middle(middle(quad[0], quad[2]),
                                                                              middle(quad[1], quad[3]))};
    };
    const auto pixels = withCenter(atlas);
    for (const auto& c : corners) {
        const auto at = [&](std::size_t i) { return Vec2{pixels[c[i]].x / host.side, pixels[c[i]].y / host.side}; };
        const u32 index = host.triangle(at(0), at(1), at(2));
        for (const Member& member : members) {
            const auto local = withCenter(member.local);
            host.members[member.region].push_back({index, {local[c[0]], local[c[1]], local[c[2]]}});
        }
    }
}

// The next finer level of detail of the same mapping: every triangle becomes
// four through its edge midpoints, in every region that lists it.
HostMesh subdivided(const HostMesh& coarse) {
    HostMesh fine;
    fine.side = coarse.side;
    const auto split = [](const Triple& t) {
        const Vec2 ab = middle(t[0], t[1]), bc = middle(t[1], t[2]), ca = middle(t[2], t[0]);
        return std::array<Triple, 4>{Triple{t[0], ab, ca}, Triple{ab, t[1], bc}, Triple{ca, bc, t[2]},
                                     Triple{ab, bc, ca}};
    };
    for (std::size_t i = 0; i < coarse.uvs.size(); i += 3)
        for (const Triple& t : split({coarse.uvs[i], coarse.uvs[i + 1], coarse.uvs[i + 2]}))
            fine.triangle(t[0], t[1], t[2]);
    for (const auto& [name, triangles] : coarse.members) {
        auto& into = fine.members[name];
        for (const mesh::RegionTriangle& member : triangles) {
            u32 piece = 0;
            for (const Triple& local : split(member.localUv)) into.push_back({member.triangleIndex * 4 + piece++, local});
        }
    }
    return fine;
}

// The same mapping as another mesh would spell it: triangles in another order
// in the buffers and in each region, corners rotated, half the triangles wound
// the other way, and vertex numbers that mean nothing.
HostMesh respelled(const HostMesh& source, Random& random) {
    const auto count = static_cast<u32>(source.uvs.size() / 3);
    std::vector<u32> order(count);
    std::iota(order.begin(), order.end(), 0u);
    for (u32 i = count; i > 1; --i) std::swap(order[i - 1], order[random.below(i)]);
    std::vector<u32> movedTo(count);
    std::vector<std::array<std::size_t, 3>> corners(count);
    HostMesh out;
    out.side = source.side;
    for (u32 slot = 0; slot < count; ++slot) {
        const u32 from = order[slot];
        const std::size_t first = random.below(3);
        std::array<std::size_t, 3> c{first, (first + 1) % 3, (first + 2) % 3};
        if (random.below(2) == 1) std::swap(c[1], c[2]);
        corners[from] = c;
        movedTo[from] = slot;
        for (const std::size_t corner : c) {
            out.uvs.push_back(source.uvs[static_cast<std::size_t>(from) * 3 + corner]);
            out.indices.push_back(random.below(100000));
        }
    }
    for (const auto& [name, triangles] : source.members) {
        auto& into = out.members[name];
        for (const mesh::RegionTriangle& member : triangles) {
            const auto& c = corners[member.triangleIndex];
            into.push_back({movedTo[member.triangleIndex],
                            {member.localUv[c[0]], member.localUv[c[1]], member.localUv[c[2]]}});
        }
        for (std::size_t i = into.size(); i > 1; --i) std::swap(into[i - 1], into[random.below(static_cast<u32>(i))]);
    }
    return out;
}

u64 fnv1a(const Canvas& image) {
    u64 hash = 0xcbf29ce484222325ull;
    for (const Color pixel : image.pixels)
        for (const u8 byte : {pixel.r, pixel.g, pixel.b, pixel.a}) hash = (hash ^ byte) * 0x100000001b3ull;
    return hash;
}

// ---- A face on a 64x64 atlas. The head is four quads around a center the
// host pulled off the grid; the face is its lower half and the nose its lower
// right quad, each with a canvas of its own. The beard is a slanted island.

const char* kFace = R"(enable mesh_regions
asset face {
  size 64x64
  output roughness rough
  input mesh { region head; region face; region nose; region beard optional }
  draw { rect(0, 0, 64, 64, #101820) }
  draw(head) {
    rect(0, 0, 64, 64, #c08a6a)
    for i in 0..60 { rect(0 to 63, 0 to 63, 1, 1, #a06a4a) }
    layer r(alpha = surface.source_over) {
      rect(0, 0, 64, 64, #909090)
      for i in 0..40 { rect(0 to 63, 0 to 63, 2, 2, #303030) }
    }
    rough = r
  }
  draw(nose, width = 16, height = 16) {
    rect(0, 0, 16, 16, #d09a7a)
    rect(10, 8, 2, 2, #402010)
    layer r(alpha = surface.source_over) { rect(0, 0, 16, 16, #404040) }
    rough = r
  }
  draw(face, width = 32, height = 32) { for i in 0..30 { rect(0 to 31, 0 to 31, 2, 1, #e0b090) } }
  draw(nose, width = 16, height = 16) { for i in 0..6 { rect(0 to 15, 0 to 15, 1, 1, #201008) } }
  draw(beard, width = 16, height = 32) {
    rect(0, 0, 16, 32, #302010)
    for i in 0..40 { rect(0 to 15, 0 to 31, 1, 3, #604020) }
  }
})";

HostMesh face(Split beard = Split::Forward) {
    HostMesh host;
    host.side = 64.f;
    const Vec2 center{22, 26};
    addQuad(host, {Vec2{4, 4}, Vec2{24, 4}, center, Vec2{4, 24}}, {{"head", box(0, 0, .5f, .5f)}});
    addQuad(host, {Vec2{24, 4}, Vec2{44, 4}, Vec2{44, 24}, center}, {{"head", box(.5f, 0, 1, .5f)}});
    addQuad(host, {Vec2{4, 24}, center, Vec2{24, 44}, Vec2{4, 44}},
            {{"head", box(0, .5f, .5f, 1)}, {"face", box(0, 0, .5f, 1)}});
    addQuad(host, {center, Vec2{44, 24}, Vec2{44, 44}, Vec2{24, 44}},
            {{"head", box(.5f, .5f, 1, 1)}, {"face", box(.5f, 0, 1, 1)}, {"nose", kWhole}});
    addQuad(host, {Vec2{48, 8}, Vec2{60, 12}, Vec2{58, 36}, Vec2{46, 32}}, {{"beard", kWhole}}, beard);
    return host;
}

void sameResult(const GenerationResult& got, const GenerationResult& want) {
    CHECK(got.image.pixels == want.image.pixels);
    REQUIRE(got.images.size() == want.images.size());
    for (std::size_t i = 0; i < want.images.size(); ++i) {
        INFO("image " << i);
        CHECK(got.images[i].kind == want.images[i].kind);
        CHECK(got.images[i].image.pixels == want.images[i].image.pixels);
    }
}

// The canvas a region's only draw painted, read back through a mapping that
// puts canvas pixel (x, y) on atlas texel (x, y).
Canvas canvasOf(const std::vector<u8>& bytes, const char* region, u32 width, u32 height, float side, u32 seed = 7) {
    HostMesh host;
    host.side = side;
    addQuad(host, box(0, 0, static_cast<float>(width), static_cast<float>(height)), {{region, kWhole}});
    const auto input = host.input();
    const Canvas image = generate(bytes, &input, seed);
    Canvas canvas;
    canvas.resize(width, height);
    for (u32 y = 0; y < height; ++y)
        for (u32 x = 0; x < width; ++x) canvas.at(x, y) = image.at(x, y);
    return canvas;
}

} // namespace

TEST_CASE("the mapper agrees with a texel-by-texel reference on random meshes", "[mesh-stage5]") {
    // A watertight sheet of 128 triangles over a 64x64 atlas: an 8x8 grid
    // whose inner corners move by less than a quarter cell, so every cell
    // stays convex. Each cell is split along either diagonal; each triangle
    // starts at any corner, winds either way and reads any local UVs. Corners
    // on half texels put many centers exactly on edges and corners.
    Random random{0x5eed0005ull};
    for (const u32 unit : {32u, 1u}) {
        for (int round = 0; round < 4; ++round) {
            INFO("corner grid 1/" << kGrid / unit << " texel, round " << round);
            const auto corner = [&](u32 i, u32 j) {
                const auto nudge = [&](u32 at) {
                    if (at == 0 || at == 8) return 0;
                    const u32 steps = 128 / unit;
                    return (static_cast<int>(random.below(2 * steps - 1)) - static_cast<int>(steps - 1)) *
                           static_cast<int>(unit);
                };
                return Vec2{static_cast<float>(static_cast<int>(i * 512) + (j == 0 || j == 8 ? 0 : nudge(i))) / 4096.f,
                            static_cast<float>(static_cast<int>(j * 512) + (i == 0 || i == 8 ? 0 : nudge(j))) / 4096.f};
            };
            std::array<std::array<Vec2, 9>, 9> grid;
            for (u32 j = 0; j <= 8; ++j)
                for (u32 i = 0; i <= 8; ++i) grid[j][i] = corner(i, j);
            std::vector<u32> indices;
            std::vector<Vec2> uvs;
            std::vector<mesh::RegionTriangle> triangles;
            const auto localUv = [&] {
                return Vec2{static_cast<float>(random.below(65)) / 64.f, static_cast<float>(random.below(65)) / 64.f};
            };
            for (u32 j = 0; j < 8; ++j)
                for (u32 i = 0; i < 8; ++i) {
                    const Quad cell{grid[j][i], grid[j][i + 1], grid[j + 1][i + 1], grid[j + 1][i]};
                    const bool forward = random.below(2) == 0;
                    const std::array<std::array<std::size_t, 3>, 2> halves =
                        forward ? std::array<std::array<std::size_t, 3>, 2>{{{0, 1, 2}, {0, 2, 3}}}
                                : std::array<std::array<std::size_t, 3>, 2>{{{0, 1, 3}, {1, 2, 3}}};
                    for (auto c : halves) {
                        std::rotate(c.begin(), c.begin() + random.below(3), c.end());
                        if (random.below(2) == 1) std::swap(c[1], c[2]);
                        triangles.push_back({static_cast<u32>(indices.size() / 3), {localUv(), localUv(), localUv()}});
                        for (const std::size_t at : c) {
                            indices.push_back(random.below(1000));
                            uvs.push_back(cell[at]);
                        }
                    }
                }
            for (std::size_t i = triangles.size(); i > 1; --i)
                std::swap(triangles[i - 1], triangles[random.below(static_cast<u32>(i))]);
            const mesh::Region regions[]{mesh::Region{"sheet", triangles}};
            const mesh::Input input{indices, uvs, regions};

            for (const bool opaque : {true, false}) {
                const Canvas canvas = randomCanvas(random, 8, 8, opaque);
                const Canvas got = mesh::mapRegion(input, "sheet", canvas, 64, 64);
                Canvas want;
                want.resize(64, 64);
                const auto owners =
                    mapReference(input, "sheet", canvas, 64, 64, [&](u32 x, u32 y, Color s) { want.at(x, y) = s; });
                bool onceEach = true;
                bool agree = true;
                bool covered = true;
                for (u32 y = 0; y < 64; ++y)
                    for (u32 x = 0; x < 64; ++x) {
                        onceEach = onceEach && owners[y * 64 + x] == 1;
                        agree = agree && withinAStep(got.at(x, y), want.at(x, y));
                        covered = covered && (!opaque || got.at(x, y).a == 255);
                    }
                // The sheet covers the atlas: one owner per texel, no hole.
                CHECK(onceEach);
                CHECK(covered);
                CHECK(agree);
            }
        }
    }
}

TEST_CASE("either diagonal of a parallelogram paints the same texels within one step per channel", "[mesh-stage5]") {
    // Corners with full 24-bit mantissas on a 256 atlas: no product here is
    // exact, so the two triangulations round differently. They still agree on
    // every texel's owner, and on each sample within one step (spec format §37.4).
    Random random{0x5eed0105ull};
    const auto coordinate = [&] { return 0.5 + static_cast<double>(random.below(1u << 23)) / 16777216.0; };
    int compared = 0;
    for (int round = 0; round < 400 && compared < 24; ++round) {
        const double ax = coordinate(), ay = coordinate(), bx = coordinate(), by = coordinate();
        const double cx = coordinate(), cy = coordinate();
        const double dx = ax + cx - bx, dy = ay + cy - by;
        const double area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
        if (dx < 0.5 || dx >= 1.0 || dy < 0.5 || dy >= 1.0 || std::abs(area) < 0.02) continue;
        const auto corner = [](double x, double y) { return Vec2{static_cast<float>(x), static_cast<float>(y)}; };
        const Vec2 a = corner(ax, ay), b = corner(bx, by), c = corner(cx, cy), d = corner(dx, dy);
        REQUIRE(static_cast<double>(d.x) == dx);
        REQUIRE(static_cast<double>(d.y) == dy);
        const std::vector<u32> indices{0, 1, 2, 3, 4, 5};
        const std::vector<Vec2> forward{a, b, c, a, c, d};
        const std::vector<Vec2> backward{a, b, d, b, c, d};
        const std::vector<mesh::RegionTriangle> forwardLocal{{0, {kWhole[0], kWhole[1], kWhole[2]}},
                                                             {1, {kWhole[0], kWhole[2], kWhole[3]}}};
        const std::vector<mesh::RegionTriangle> backwardLocal{{0, {kWhole[0], kWhole[1], kWhole[3]}},
                                                              {1, {kWhole[1], kWhole[2], kWhole[3]}}};
        const mesh::Region one[]{mesh::Region{"quad", forwardLocal}};
        const mesh::Region two[]{mesh::Region{"quad", backwardLocal}};
        const Canvas canvas = randomCanvas(random, 16, 16, true);
        const Canvas first = mesh::mapRegion({indices, forward, one}, "quad", canvas, 256, 256);
        const Canvas second = mesh::mapRegion({indices, backward, two}, "quad", canvas, 256, 256);
        bool sameOwners = true;
        bool agree = true;
        std::size_t painted = 0;
        for (std::size_t i = 0; i < first.pixels.size(); ++i) {
            sameOwners = sameOwners && first.pixels[i].a == second.pixels[i].a;
            agree = agree && withinAStep(first.pixels[i], second.pixels[i]);
            painted += first.pixels[i].a == 255;
        }
        INFO("round " << round);
        CHECK(sameOwners);
        CHECK(agree);
        CHECK(painted > 100u);
        ++compared;
    }
    CHECK(compared == 24);
}

TEST_CASE("on the documented grids either diagonal paints identical bytes across a 16384 atlas", "[mesh-stage5]") {
    // Corners on 1/64 texel and local UVs on 1/256 (spec format §37.4), on a
    // parallelogram as wide as the largest atlas: every product stays exact.
    const auto corner = [](double x, double y) {
        return Vec2{static_cast<float>(x / 16384.0), static_cast<float>(y / 64.0)};
    };
    const Vec2 a = corner(0.015625, 0.5), b = corner(16300.25, 3.140625), c = corner(16383.984375, 60.5);
    const Vec2 d = corner(0.015625 + 16383.984375 - 16300.25, 0.5 + 60.5 - 3.140625);
    const auto local = [](int u, int v) { return Vec2{static_cast<float>(u) / 256.f, static_cast<float>(v) / 256.f}; };
    const Quad uv{local(3, 250), local(255, 241), local(254, 7), local(2, 16)};
    const std::vector<u32> indices{0, 1, 2, 3, 4, 5};
    const std::vector<Vec2> forward{a, b, c, a, c, d};
    const std::vector<Vec2> backward{a, b, d, b, c, d};
    const std::vector<mesh::RegionTriangle> forwardLocal{{0, {uv[0], uv[1], uv[2]}}, {1, {uv[0], uv[2], uv[3]}}};
    const std::vector<mesh::RegionTriangle> backwardLocal{{0, {uv[0], uv[1], uv[3]}}, {1, {uv[1], uv[2], uv[3]}}};
    const mesh::Region one[]{mesh::Region{"quad", forwardLocal}};
    const mesh::Region two[]{mesh::Region{"quad", backwardLocal}};
    Random random{0x5eed0305ull};
    const Canvas canvas = randomCanvas(random, 16, 16, false);
    const Canvas first = mesh::mapRegion({indices, forward, one}, "quad", canvas, 16384, 64);
    const Canvas second = mesh::mapRegion({indices, backward, two}, "quad", canvas, 16384, 64);
    CHECK(first.pixels == second.pixels);
    std::size_t painted = 0;
    for (const Color pixel : first.pixels) painted += pixel.a != 0;
    CHECK(painted > 400000u);
}

TEST_CASE("triangulations and levels of detail of one mapping generate the same textures", "[mesh-stage5]") {
    const auto bytes = bytesOf({{"root.ips", kFace}});
    HostMesh lod2 = face();
    const auto coarse = lod2.input();
    const GenerationResult want = generateAll(bytes, &coarse);
    REQUIRE(want.images.size() == 1);
    // The beard island is a parallelogram: either diagonal and a center fan
    // are the same mapping.
    for (const Split split : {Split::Backward, Split::Fan}) {
        INFO("beard split " << static_cast<int>(split));
        HostMesh other = face(split);
        const auto input = other.input();
        sameResult(generateAll(bytes, &input), want);
    }
    // Finer levels of detail keep every UV chart: 4 and 16 times the triangles.
    // The host generates from any one of them and reuses the textures for all.
    HostMesh lod1 = subdivided(lod2);
    HostMesh lod0 = subdivided(lod1);
    REQUIRE(lod0.indices.size() == lod2.indices.size() * 16);
    for (HostMesh* level : {&lod1, &lod0}) {
        INFO(level->indices.size() / 3 << " triangles");
        const auto input = level->input();
        sameResult(generateAll(bytes, &input), want);
    }
    // The beard is optional: without it the island stays as the global draw left it.
    HostMesh shaved = face();
    shaved.members.erase("beard");
    const auto input = shaved.input();
    const Canvas image = generate(bytes, &input);
    for (u32 y = 0; y < 64; ++y)
        for (u32 x = 0; x < 64; ++x) {
            const bool head = x < 45 && image.at(x, y) == want.image.at(x, y);
            const bool bare = x >= 45 && image.at(x, y) == (Color{0x10, 0x18, 0x20, 255});
            REQUIRE((head || bare));
        }
}

TEST_CASE("the image does not depend on triangle order, corner order, winding or vertex numbers", "[mesh-stage5]") {
    const auto bytes = bytesOf({{"root.ips", kFace}});
    HostMesh base = face();
    const auto input = base.input();
    const GenerationResult want = generateAll(bytes, &input);
    Random random{0x5eed0205ull};
    for (int round = 0; round < 6; ++round) {
        INFO("round " << round);
        HostMesh other = respelled(round < 3 ? base : subdivided(base), random);
        const auto indices = other.indices;
        const auto uvs = other.uvs;
        const auto members = other.members;
        const auto otherInput = other.input();
        sameResult(generateAll(bytes, &otherInput), want);
        // The host's buffers are only read.
        CHECK(other.indices == indices);
        CHECK(other.uvs == uvs);
        CHECK(other.members == members);
    }
    // The same seed repeats; another seed moves the random marks.
    CHECK(generate(bytes, &input).pixels == want.image.pixels);
    CHECK(generate(bytes, &input, 8).pixels != want.image.pixels);
    // A refused mesh is left as it was, too.
    HostMesh overlapping = face();
    addQuad(overlapping, box(4, 4, 12, 12), {{"nose", kWhole}});
    const auto uvs = overlapping.uvs;
    const auto members = overlapping.members;
    const auto refused = overlapping.input();
    CHECK_THROWS(generate(bytes, &refused));
    CHECK(overlapping.uvs == uvs);
    CHECK(overlapping.members == members);
}

TEST_CASE("a face generation is pinned", "[mesh-stage5]") {
    // Regression pins of the image and the roughness map: FNV-1a 64 over RGBA.
    const auto bytes = bytesOf({{"root.ips", kFace}});
    HostMesh host = face();
    const auto input = host.input();
    const GenerationResult seven = generateAll(bytes, &input, 7);
    const GenerationResult zero = generateAll(bytes, &input, 0);
    REQUIRE(seven.images.size() == 1);
    CHECK(fnv1a(seven.image) == 0xb0828da7d77e0b47ull);
    CHECK(fnv1a(seven.images[0].image) == 0x967664f8bc9d4273ull);
    CHECK(fnv1a(zero.image) == 0xa290155ff2eeb151ull);
    CHECK(fnv1a(zero.images[0].image) == 0x9119a3e536814656ull);
}

TEST_CASE("a mole keeps its place on a short, a long, a slanted and a bent nose", "[mesh-stage5]") {
    // The nose's canvas is 40x40 with a 4x4 mole centered on local UV
    // (0.65, 0.55). Whatever quad the host maps the nose to, the mole's
    // centroid is where that mapping puts (0.65, 0.55), within a quarter texel.
    const auto bytes = bytesOf({{"root.ips", R"(enable mesh_regions
asset face {
  size 64x64
  input mesh { region nose }
  draw { rect(0, 0, 64, 64, #ffffff) }
  draw(nose, width = 40, height = 40) { rect(24, 20, 4, 4, #000000) }
})"}});
    struct Nose {
        const char* name;
        Quad atlas;
        double x, y; // where the mapping puts local (0.65, 0.55)
    };
    // Local (0.65, 0.55) lies in the first triangle (top-left, top-right,
    // bottom-right) with weights 0.35, 0.10 and 0.55.
    const Nose noses[]{
        {"short", box(24, 24, 40, 40), 34.4, 32.8},
        {"long", box(24, 8, 40, 56), 34.4, 34.4},
        {"slanted", {Vec2{10, 12}, Vec2{42, 20}, Vec2{50, 52}, Vec2{18, 44}}, 35.2, 34.8},
        {"bent", {Vec2{20, 8}, Vec2{44, 8}, Vec2{40, 56}, Vec2{28, 56}}, 33.4, 34.4},
    };
    for (const Nose& nose : noses) {
        INFO(nose.name);
        const double expectedX = 0.35 * nose.atlas[0].x + 0.10 * nose.atlas[1].x + 0.55 * nose.atlas[2].x;
        const double expectedY = 0.35 * nose.atlas[0].y + 0.10 * nose.atlas[1].y + 0.55 * nose.atlas[2].y;
        CHECK(std::abs(expectedX - nose.x) < 1e-9);
        CHECK(std::abs(expectedY - nose.y) < 1e-9);
        for (const int detail : {0, 1}) {
            HostMesh host;
            host.side = 64.f;
            addQuad(host, nose.atlas, {{"nose", kWhole}});
            if (detail == 1) host = subdivided(host);
            const auto input = host.input();
            const Canvas image = generate(bytes, &input);
            double weight = 0, sumX = 0, sumY = 0;
            for (u32 y = 0; y < 64; ++y)
                for (u32 x = 0; x < 64; ++x) {
                    const double dark = 255.0 - image.at(x, y).r;
                    weight += dark;
                    sumX += dark * (x + 0.5);
                    sumY += dark * (y + 0.5);
                }
            REQUIRE(weight > 255.0);
            CHECK(std::abs(sumX / weight - nose.x) < 0.25);
            CHECK(std::abs(sumY / weight - nose.y) < 0.25);
        }
    }
}

TEST_CASE("the same local artwork lands wherever the atlas layout puts the region", "[mesh-stage5]") {
    const auto bytes = bytesOf({{"root.ips", R"(enable mesh_regions
asset patch {
  size 64x64
  input mesh { region patch }
  draw(patch, width = 16, height = 16) {
    rect(0, 0, 16, 16, #204060)
    for i in 0..30 { rect(0 to 15, 0 to 15, 1 to 4, 1 to 3, #e0a040) }
    for i in 0..30 { rect(0 to 15, 0 to 15, 1, 1, #40c080) }
  }
})"}});
    const Canvas art = canvasOf(bytes, "patch", 16, 16, 64.f);
    std::size_t marks = 0;
    for (const Color pixel : art.pixels) marks += pixel != (Color{0x20, 0x40, 0x60, 255});
    REQUIRE(marks > 40u);

    // Canvas pixel (ax, ay) read by block texel (i, j) of a 16x16 block.
    struct Layout {
        const char* name;
        Quad local;
        u32 (*ax)(u32 i, u32 j);
        u32 (*ay)(u32 i, u32 j);
    };
    const Layout layouts[]{
        {"moved", kWhole, [](u32 i, u32) { return i; }, [](u32, u32 j) { return j; }},
        {"mirrored", {Vec2{1, 0}, Vec2{0, 0}, Vec2{0, 1}, Vec2{1, 1}}, [](u32 i, u32) { return 15 - i; },
         [](u32, u32 j) { return j; }},
        {"quarter turn", {Vec2{1, 0}, Vec2{1, 1}, Vec2{0, 1}, Vec2{0, 0}}, [](u32, u32 j) { return 15 - j; },
         [](u32 i, u32) { return i; }},
    };
    for (const Layout& layout : layouts) {
        INFO(layout.name);
        HostMesh host;
        host.side = 64.f;
        addQuad(host, box(40, 24, 56, 40), {{"patch", layout.local}});
        const auto input = host.input();
        const Canvas image = generate(bytes, &input);
        for (u32 y = 0; y < 64; ++y)
            for (u32 x = 0; x < 64; ++x) {
                const bool inside = x >= 40 && x < 56 && y >= 24 && y < 40;
                const Color expected = inside ? art.at(layout.ax(x - 40, y - 24), layout.ay(x - 40, y - 24)) : Color{};
                REQUIRE(image.at(x, y) == expected);
            }
    }

    // Stretched to 32x48 texels the block is the canvas resampled, as the
    // reference mapper reads it.
    HostMesh host;
    host.side = 64.f;
    addQuad(host, box(8, 8, 40, 56), {{"patch", kWhole}});
    const auto input = host.input();
    const Canvas image = generate(bytes, &input);
    Canvas want;
    want.resize(64, 64);
    mapReference(input, "patch", art, 64, 64, [&](u32 x, u32 y, Color sample) { want.at(x, y) = sample; });
    bool agree = true;
    for (std::size_t i = 0; i < want.pixels.size(); ++i) agree = agree && withinAStep(image.pixels[i], want.pixels[i]);
    CHECK(agree);
    CHECK(image.at(8, 8) == art.at(0, 0));
    CHECK(image.at(39, 55) == art.at(15, 15));
    CHECK(image.at(7, 8) == Color{});
}

TEST_CASE("a region split across islands keeps its seam, its pieces and a single blend", "[mesh-stage5]") {
    // The band's canvas is 16x8. Its left half goes to one island and its
    // right half to another that is mirrored, so the seam between canvas
    // columns 7 and 8 is the right edge of the first island and of the second.
    const auto bytes = bytesOf({{"root.ips", R"(enable mesh_regions
asset band {
  size 64x64
  input mesh { region band; region veil optional }
  draw { rect(0, 0, 64, 64, #806040) }
  draw(band, width = 16, height = 8) {
    rect(0, 0, 16, 8, #102030)
    for i in 0..8 { rect(2 * i, 0, 1, 8, #f0f0f0) }
    for i in 0..12 { rect(0 to 15, 0 to 7, 1, 1, #c03030) }
  }
  draw(veil, width = 16, height = 8) {
    layer glass(alpha = surface.source_over) { rect(0, 0, 16, 8, #ffffff80) }
    surface.paint(glass, blend = surface.source_over)
  }
})"}});
    const auto bandOnly = bytesOf({{"root.ips", R"(enable mesh_regions
asset band {
  size 64x64
  input mesh { region band }
  draw(band, width = 16, height = 8) {
    rect(0, 0, 16, 8, #102030)
    for i in 0..8 { rect(2 * i, 0, 1, 8, #f0f0f0) }
    for i in 0..12 { rect(0 to 15, 0 to 7, 1, 1, #c03030) }
  }
})"}});
    const Canvas art = canvasOf(bandOnly, "band", 16, 8, 64.f);
    REQUIRE(art.at(0, 0) != art.at(1, 0));

    const Color base{0x80, 0x60, 0x40, 255};
    const Quad left = box(0, 0, .5f, 1);
    const Quad rightMirrored{Vec2{1, 0}, Vec2{.5f, 0}, Vec2{.5f, 1}, Vec2{1, 1}};
    for (const bool veiled : {false, true}) {
        INFO("veil " << veiled);
        HostMesh host;
        host.side = 64.f;
        if (veiled) {
            addQuad(host, box(4, 4, 12, 12), {{"band", left}, {"veil", left}});
            addQuad(host, box(40, 30, 48, 38), {{"band", rightMirrored}, {"veil", rightMirrored}});
        } else {
            addQuad(host, box(4, 4, 12, 12), {{"band", left}});
            addQuad(host, box(40, 30, 48, 38), {{"band", rightMirrored}});
        }
        const auto input = host.input();
        const Canvas image = generate(bytes, &input);
        const auto shown = [&](Color paint) {
            // The veil is one translucent white layer, blended once.
            return veiled ? composePixel(paint, Color{255, 255, 255, 0x80}, CompositionMode::Legacy) : paint;
        };
        for (u32 y = 0; y < 64; ++y)
            for (u32 x = 0; x < 64; ++x) {
                Color expected = base;
                if (x >= 4 && x < 12 && y >= 4 && y < 12) expected = shown(art.at(x - 4, y - 4));
                if (x >= 40 && x < 48 && y >= 30 && y < 38) expected = shown(art.at(15 - (x - 40), y - 30));
                INFO(x << ", " << y);
                REQUIRE(image.at(x, y) == expected);
            }
        // Across the seam the islands show neighbouring canvas columns.
        CHECK(image.at(11, 6) == shown(art.at(7, 2)));
        CHECK(image.at(47, 32) == shown(art.at(8, 2)));
    }
}

TEST_CASE("regions that share triangles blend in draw order, each through its own local UVs", "[mesh-stage5]") {
    // Quad A belongs to head, face and spot; quad B to head alone. The face
    // reads its whole canvas on A, the spot only the top-left quarter of its
    // own, and the head its left half on A and its right half on B.
    const auto bytes = bytesOf({{"root.ips", R"(enable mesh_regions
asset overlap {
  size 32x32
  input mesh { region head; region face; region spot }
  draw(head, width = 16, height = 8) { rect(0, 0, 8, 8, #804020) rect(8, 0, 8, 8, #204080) }
  draw(spot, width = 16, height = 16) {
    layer veil(alpha = surface.source_over) { rect(0, 0, 8, 8, #ffffff80) rect(8, 0, 8, 16, #ff0000) rect(0, 8, 8, 8, #ff0000) }
    surface.paint(veil, blend = surface.source_over)
  }
  draw(face, width = 8, height = 8) {
    layer tint(alpha = surface.source_over) { rect(0, 0, 4, 8, #00ff0040) }
    surface.paint(tint, blend = surface.source_over)
  }
  draw(spot, width = 16, height = 16) {
    layer shade(alpha = surface.source_over) { rect(0, 0, 8, 4, #00000080) }
    surface.paint(shade, blend = surface.source_over)
  }
})"}});
    HostMesh host;
    addQuad(host, box(8, 8, 16, 16), {{"head", box(0, 0, .5f, 1)}, {"face", kWhole}, {"spot", box(0, 0, .5f, .5f)}});
    addQuad(host, box(16, 8, 24, 16), {{"head", box(.5f, 0, 1, 1)}});
    const auto input = host.input();
    const Canvas image = generate(bytes, &input);
    const auto over = [](Color under, Color paint) { return composePixel(under, paint, CompositionMode::Legacy); };
    for (u32 y = 0; y < 32; ++y)
        for (u32 x = 0; x < 32; ++x) {
            Color expected{};
            if (x >= 16 && x < 24 && y >= 8 && y < 16) expected = {0x20, 0x40, 0x80, 255};
            if (x >= 8 && x < 16 && y >= 8 && y < 16) {
                expected = over({0x80, 0x40, 0x20, 255}, {255, 255, 255, 0x80}); // the spot's veil, never its red
                if (x < 12) expected = over(expected, {0, 255, 0, 0x40});         // the face's left half
                if (y < 12) expected = over(expected, {0, 0, 0, 0x80});           // the spot again, its top half
            }
            INFO(x << ", " << y);
            REQUIRE(image.at(x, y) == expected);
        }
    // (128 * 127 + 255 * 128) / 255 = 191, and so on: white at 128 over the head.
    CHECK(image.at(14, 14) == (Color{191, 159, 143, 255}));
    CHECK(image.at(9, 9) == (Color{71, 91, 53, 255}));
}

TEST_CASE("enabling mesh_regions leaves a global draw, its stream and its maps as they were", "[mesh-stage5]") {
    const std::string body = R"(
  size 32x32
  output roughness rough
  output point tip
  draw {
    rect(0, 0, 32, 32, #303840)
    for i in 0..50 { rect(0 to 31, 0 to 31, 1 to 3, 1, #d0c080) }
    tip = {0 to 31, 0 to 31}
    layer r(alpha = surface.source_over) { for i in 0..20 { rect(0 to 31, 0 to 31, 2, 2, #808080) } }
    rough = r
  }
)";
    const auto plain = bytesOf({{"root.ips", "asset t {" + body + "}"}});
    const auto opted = bytesOf({{"root.ips", "enable mesh_regions\nasset t {\n  input mesh { region extra optional }" +
                                                 body + "  draw(extra) { rect(0, 0, 32, 32, #ff0000) }\n}"}});
    const mesh::Input none{};
    for (const u32 seed : {0u, 7u, 12345u}) {
        INFO("seed " << seed);
        const GenerationResult want = generateAll(plain, nullptr, seed);
        for (const mesh::Input* input : {static_cast<const mesh::Input*>(nullptr), &none}) {
            const GenerationResult got = generateAll(opted, input, seed);
            sameResult(got, want);
            REQUIRE(got.outputs.size() == 1);
            REQUIRE(want.outputs.size() == 1);
            REQUIRE(got.outputs[0].points.size() == 1);
            REQUIRE(want.outputs[0].points.size() == 1);
            CHECK(got.outputs[0].points[0].x == want.outputs[0].points[0].x);
            CHECK(got.outputs[0].points[0].y == want.outputs[0].points[0].y);
        }
    }
    // Supplying the region paints over the same global draw.
    HostMesh host;
    addQuad(host, box(0, 0, 16, 32), {{"extra", kWhole}});
    const auto input = host.input();
    const Canvas half = generate(opted, &input);
    const Canvas want = generate(plain, nullptr);
    for (u32 y = 0; y < 32; ++y)
        for (u32 x = 0; x < 32; ++x) REQUIRE(half.at(x, y) == (x < 16 ? Color{255, 0, 0, 255} : want.at(x, y)));

    // A regional draw ahead of the global one, run or skipped, uses its own
    // stream: the global draw repaints the image and draws the same marks.
    const auto leading = bytesOf({{"root.ips", "enable mesh_regions\nasset t {\n  input mesh { region extra optional }\n"
                                                   "  draw(extra) { for i in 0..30 { rect(0 to 31, 0 to 31, 2, 2, #ff0000) } }" +
                                                   body + "}"}});
    HostMesh whole;
    addQuad(whole, box(0, 0, 32, 32), {{"extra", kWhole}});
    const auto all = whole.input();
    for (const u32 seed : {0u, 7u, 12345u}) {
        INFO("leading regional draw, seed " << seed);
        const GenerationResult plainResult = generateAll(plain, nullptr, seed);
        for (const mesh::Input* supplied : {static_cast<const mesh::Input*>(nullptr), &all}) {
            const GenerationResult got = generateAll(leading, supplied, seed);
            sameResult(got, plainResult);
            REQUIRE(got.outputs.size() == 1);
            REQUIRE(got.outputs[0].points.size() == 1);
            CHECK(got.outputs[0].points[0].x == plainResult.outputs[0].points[0].x);
            CHECK(got.outputs[0].points[0].y == plainResult.outputs[0].points[0].y);
        }
    }
}
