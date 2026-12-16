#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <span>
#include <string>
#include <vector>

#include "iprop/MeshMap.hpp"

using namespace iprop;
using namespace iprop::mesh;
using Catch::Matchers::ContainsSubstring;

namespace {

const Vec2 kTl{0.f, 0.f};
const Vec2 kTr{1.f, 0.f};
const Vec2 kBr{1.f, 1.f};
const Vec2 kBl{0.f, 1.f};
const Color kTlColor{10, 80, 160, 200};
const Color kTrColor{20, 90, 170, 200};
const Color kBlColor{30, 100, 180, 200};
const Color kBrColor{40, 110, 190, 200};
const std::uint32_t kSentinelIndex = 0xA5A5A5A5u;

// Cube net on a 32x32 atlas. Each face is an 8x8 block. UV (0, 0) is the
// top-left of a block and y grows downward.
//
//        E
//    D   A   B   C
//        F
struct Mesh {
    std::vector<u32> indices{kSentinelIndex};
    std::vector<Vec2> uvs{Vec2{9.f, 9.f}};
    std::vector<RegionTriangle> face;
    std::vector<RegionTriangle> hair;
    std::vector<RegionTriangle> head;
    std::vector<RegionTriangle> neck;

    std::span<const u32> indexSpan() const { return {indices.data(), indices.size() - 1}; }
    std::span<const Vec2> uvSpan() const { return {uvs.data(), uvs.size() - 1}; }
};

Vec2 atlas(float x, float y) { return {x / 32.f, y / 32.f}; }

RegionTriangle corner(u32 index, Vec2 a, Vec2 b, Vec2 c) { return {index, {a, b, c}}; }

u32 addTriangle(Mesh& mesh, Vec2 a, Vec2 b, Vec2 c) {
    const auto index = static_cast<u32>((mesh.indices.size() - 1) / 3);
    const auto base = static_cast<u32>(mesh.indices.size() - 1);
    const u32 sentinel = mesh.indices.back();
    const Vec2 uvSentinel = mesh.uvs.back();
    mesh.indices.pop_back();
    mesh.uvs.pop_back();
    mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2});
    mesh.uvs.insert(mesh.uvs.end(), {a, b, c});
    mesh.indices.push_back(sentinel);
    mesh.uvs.push_back(uvSentinel);
    return index;
}

void addQuad(Mesh& mesh, std::vector<RegionTriangle>& into, float x0, float y0, float x1, float y1, Vec2 l00,
             Vec2 l10, Vec2 l11, Vec2 l01) {
    const u32 first = addTriangle(mesh, atlas(x0, y0), atlas(x1, y0), atlas(x1, y1));
    const u32 second = addTriangle(mesh, atlas(x0, y0), atlas(x1, y1), atlas(x0, y1));
    into.push_back(corner(first, l00, l10, l11));
    into.push_back(corner(second, l00, l11, l01));
}

void addSolidQuad(Mesh& mesh, std::vector<RegionTriangle>& into, float x0, float y0, float x1, float y1, Vec2 uv) {
    addQuad(mesh, into, x0, y0, x1, y1, uv, uv, uv, uv);
}

Canvas markedCanvas() {
    Canvas canvas;
    canvas.resize(2, 2);
    canvas.at(0, 0) = kTlColor;
    canvas.at(1, 0) = kTrColor;
    canvas.at(0, 1) = kBlColor;
    canvas.at(1, 1) = kBrColor;
    return canvas;
}

Input viewOf(const Mesh& mesh, std::span<const Region> regions) {
    return Input{mesh.indexSpan(), mesh.uvSpan(), regions};
}

void expectUnchanged(const Mesh& mesh) {
    REQUIRE(mesh.indices.back() == kSentinelIndex);
    REQUIRE(mesh.uvs.back() == (Vec2{9.f, 9.f}));
}

bool faceA(u32 x, u32 y) { return x >= 8 && x < 16 && y >= 8 && y < 16; }
bool faceB(u32 x, u32 y) { return x >= 16 && x < 24 && y >= 8 && y < 16; }
bool faceC(u32 x, u32 y) { return x >= 24 && x < 32 && y >= 8 && y < 16; }
bool faceD(u32 x, u32 y) { return x < 8 && y >= 8 && y < 16; }
bool faceE(u32 x, u32 y) { return x >= 8 && x < 16 && y < 8; }
bool faceF(u32 x, u32 y) { return x >= 8 && x < 16 && y >= 16 && y < 24; }

void expectMask(const Canvas& image, const auto& inside, Color mark) {
    REQUIRE(image.width == 32);
    REQUIRE(image.height == 32);
    for (u32 y = 0; y < image.height; ++y) {
        for (u32 x = 0; x < image.width; ++x) {
            const Color expected = inside(x, y) ? mark : Color{};
            REQUIRE(image.at(x, y) == expected);
        }
    }
}

template <class Call>
void rejects(Call&& call, const char* text, const std::vector<u32>& indices, const std::vector<Vec2>& uvs,
             const std::vector<RegionTriangle>& triangles) {
    const auto indicesBefore = indices;
    const auto uvsBefore = uvs;
    const auto trianglesBefore = triangles;
    bool produced = false;
    REQUIRE_THROWS_WITH(
        [&] {
            const Canvas image = call();
            produced = true;
            (void)image;
        }(),
        ContainsSubstring(text));
    CHECK_FALSE(produced);
    const auto sameBytes = [](const auto& left, const auto& right) {
        return left.size() == right.size() &&
               std::memcmp(left.data(), right.data(), left.size() * sizeof(left[0])) == 0;
    };
    CHECK(sameBytes(indices, indicesBefore));
    CHECK(sameBytes(uvs, uvsBefore));
    CHECK(sameBytes(triangles, trianglesBefore));
}

} // namespace

TEST_CASE("barycentric weights 0.2, 0.3, 0.5 sample local UV (0.3, 0.5)", "[mesh]") {
    // Pixel positions (0, 0), (5, 0), (0, 5) put texel (1, 2)'s center at
    // weights 0.2, 0.3, 0.5. Local corners (0, 0), (1, 0), (0, 1) therefore
    // interpolate to (0.3, 0.5). On a 10x10 canvas that UV sits on the corner
    // shared by texels (2, 4), (3, 4), (2, 5) and (3, 5), an equal bilinear mix.
    std::vector<u32> indices{4, 5, 6, kSentinelIndex};
    std::vector<Vec2> uvs{{0.f, 0.f}, {0.625f, 0.f}, {0.f, 0.625f}, {9.f, 9.f}};
    const std::vector<RegionTriangle> triangles{corner(0, kTl, kTr, kBl)};
    const Region regions[]{Region{"nose", triangles}};
    Canvas local;
    local.resize(10, 10);
    for (Color& pixel : local.pixels) pixel = {9, 9, 9, 255};
    local.at(2, 4) = {0, 0, 0, 255};
    local.at(3, 4) = {40, 0, 0, 255};
    local.at(2, 5) = {0, 80, 0, 255};
    local.at(3, 5) = {0, 0, 120, 255};
    const auto indicesBefore = indices;
    const auto uvsBefore = uvs;

    const Canvas atlas =
        mapRegion(Input{std::span<const u32>(indices.data(), 3), std::span<const Vec2>(uvs.data(), 3), regions},
                  "nose", local, 8, 8);

    REQUIRE(atlas.at(1, 2) == (Color{10, 20, 30, 255}));
    REQUIRE(atlas.at(7, 7) == (Color{}));
    CHECK(indices == indicesBefore);
    CHECK(uvs == uvsBefore);
}

TEST_CASE("reversed winding covers the same texel and keeps sampled alpha", "[mesh]") {
    std::vector<u32> indices{1, 2, 3};
    std::vector<Vec2> uvs{{0.f, 0.f}, {0.f, 0.625f}, {0.625f, 0.f}};
    const std::vector<RegionTriangle> triangles{corner(0, kTl, kBl, kTr)};
    const Region regions[]{Region{"nose", triangles}};
    Canvas local;
    local.resize(10, 10);
    for (Color& pixel : local.pixels) pixel = {9, 9, 9, 255};
    local.at(2, 4) = {0, 0, 0, 255};
    local.at(3, 4) = {40, 0, 0, 255};
    local.at(2, 5) = {0, 80, 0, 255};
    local.at(3, 5) = {0, 0, 120, 255};

    const Canvas atlas = mapRegion(Input{indices, uvs, regions}, "nose", local, 8, 8);
    REQUIRE(atlas.at(1, 2) == (Color{10, 20, 30, 255}));
    REQUIRE(atlas.at(1, 2).a == 255);
}

TEST_CASE("bilinear sampling weighs color by alpha so transparent texels leave no dark rim", "[mesh]") {
    // Halfway between opaque red and transparent black: half the coverage of
    // the same red, not a darker red.
    std::vector<u32> indices{0, 1, 2};
    std::vector<Vec2> uvs{{0.f, 0.f}, {1.f, 0.f}, {0.f, 1.f}};
    const Vec2 middle{0.5f, 0.5f};
    const std::vector<RegionTriangle> triangles{corner(0, middle, middle, middle)};
    const Region regions[]{Region{"mole", triangles}};
    Canvas local;
    local.resize(2, 1);
    local.at(0, 0) = {255, 0, 0, 255};
    local.at(1, 0) = {0, 0, 0, 0};
    CHECK(mapRegion(Input{indices, uvs, regions}, "mole", local, 4, 4).at(0, 0) == (Color{255, 0, 0, 128}));

    // Unequal partial alphas: the color is the alpha-weighted mean, as in blur.
    local.at(1, 0) = {0, 0, 255, 51};
    CHECK(mapRegion(Input{indices, uvs, regions}, "mole", local, 4, 4).at(0, 0) == (Color{213, 0, 43, 153}));

    // Only transparent texels: nothing is written.
    local.at(0, 0) = {255, 0, 0, 0};
    local.at(1, 0) = {0, 0, 255, 0};
    CHECK(mapRegion(Input{indices, uvs, regions}, "mole", local, 4, 4).at(0, 0) == (Color{}));
}

TEST_CASE("a shared edge is covered once so a translucent sample is not blended twice", "[mesh]") {
    std::vector<u32> indices{0, 1, 2, 3, 4, 5};
    std::vector<Vec2> uvs{{0.f, 0.f}, {1.f, 0.f}, {1.f, 1.f}, {0.f, 0.f}, {1.f, 1.f}, {0.f, 1.f}};
    const std::vector<RegionTriangle> forward{corner(0, kTl, kTr, kBr), corner(1, kTl, kBr, kBl)};
    const std::vector<RegionTriangle> reversed{forward.rbegin(), forward.rend()};
    const Region regions[]{Region{"quad", forward}};
    Canvas local;
    local.resize(1, 1);
    local.at(0, 0) = {255, 0, 0, 128};

    const Canvas atlas = mapRegion(Input{indices, uvs, regions}, "quad", local, 4, 4);
    const Region flipped[]{Region{"quad", reversed}};
    const Canvas reordered = mapRegion(Input{indices, uvs, flipped}, "quad", local, 4, 4);
    REQUIRE(atlas.pixels == reordered.pixels);
    for (const Color pixel : atlas.pixels) REQUIRE(pixel == (Color{255, 0, 0, 128}));
}

TEST_CASE("a center within rounding of a shared edge goes to exactly one triangle", "[mesh]") {
    // Float UVs on a 512 atlas. The edge a-b passes 2^-40 texels from a texel
    // center; read from a, the edge function rounds to zero, read from b it
    // does not. The two triangles must still agree on who owns the center.
    struct Case {
        Vec2 a, b, third, fourth;
        u32 x, y;
    };
    const Case cases[]{
        // Rounding gave this center to neither triangle.
        {{0x1.e28428p-9f, 0x1.bbd894p-9f}, {0x1.d5ffd6p-4f, 0x1.d1c026p-2f}, {0.5f, 0.25f}, {0.f, 0.5f}, 37, 146},
        // Rounding gave this center to both.
        {{0x1.2622fap-9f, 0x1.6c0f62p-1f}, {0x1.aafac6p-3f, 0x1.369d02p-4f}, {0.5f, 0.75f}, {0.f, 0.f}, 57, 190},
    };
    Canvas local;
    local.resize(1, 1);
    local.at(0, 0) = {255, 0, 0, 128};
    for (const Case& c : cases) {
        INFO(c.x << ", " << c.y);
        const std::vector<u32> indices{0, 1, 2, 3, 4, 5};
        const std::vector<Vec2> uvs{c.a, c.b, c.third, c.b, c.a, c.fourth};
        const std::vector<RegionTriangle> both{corner(0, kTl, kTl, kTl), corner(1, kTl, kTl, kTl)};
        const Region regions[]{Region{"pair", both}};
        // A center claimed twice is an overlap; one claimed by neither is a hole.
        const Canvas atlas = mapRegion(Input{indices, uvs, regions}, "pair", local, 512, 512);
        for (u32 y = c.y - 1; y <= c.y + 1; ++y)
            for (u32 x = c.x - 1; x <= c.x + 1; ++x) CHECK(atlas.at(x, y) == (Color{255, 0, 0, 128}));
    }
}

TEST_CASE("reordering separated triangles does not change the atlas", "[mesh]") {
    Mesh mesh;
    std::vector<RegionTriangle> leftTris;
    std::vector<RegionTriangle> rightTris;
    addSolidQuad(mesh, leftTris, 0, 0, 8, 8, kTl);
    addSolidQuad(mesh, rightTris, 16, 16, 24, 24, kBr);
    std::vector<RegionTriangle> forward = leftTris;
    forward.insert(forward.end(), rightTris.begin(), rightTris.end());
    std::vector<RegionTriangle> backward = rightTris;
    backward.insert(backward.end(), leftTris.begin(), leftTris.end());
    const Region regions[]{Region{"forward", forward}, Region{"backward", backward}};
    const Canvas local = markedCanvas();
    const Canvas left = mapRegion(viewOf(mesh, regions), "forward", local, 32, 32);
    const Canvas right = mapRegion(viewOf(mesh, regions), "backward", local, 32, 32);
    REQUIRE(left.pixels == right.pixels);
    REQUIRE(left.at(1, 1) == kTlColor);
    REQUIRE(left.at(18, 18) == kBrColor);
    REQUIRE(left.at(10, 10) == (Color{}));
}

TEST_CASE("the cube net maps each region's mark and leaves other faces untouched", "[mesh]") {
    Mesh mesh;
    // face = A, hair = E + C, head = D + E + A + B + C, neck = F.
    addSolidQuad(mesh, mesh.face, 8, 8, 16, 16, kTl);
    addSolidQuad(mesh, mesh.hair, 8, 0, 16, 8, kTl);
    addSolidQuad(mesh, mesh.hair, 24, 8, 32, 16, kBr);
    addSolidQuad(mesh, mesh.head, 0, 8, 8, 16, kBl);
    mesh.head.insert(mesh.head.end(), mesh.hair.begin(), mesh.hair.begin() + 2);
    mesh.head.insert(mesh.head.end(), mesh.face.begin(), mesh.face.end());
    addSolidQuad(mesh, mesh.head, 16, 8, 24, 16, kBl);
    mesh.head.insert(mesh.head.end(), mesh.hair.begin() + 2, mesh.hair.end());
    // Hair's C triangles were given kBr above, but head must carry its own local UV.
    for (RegionTriangle& triangle : mesh.head) triangle.localUv = {kBl, kBl, kBl};
    addSolidQuad(mesh, mesh.neck, 8, 16, 16, 24, kBr);

    const Region regions[]{Region{"face", mesh.face}, Region{"hair", mesh.hair}, Region{"head", mesh.head},
                           Region{"neck", mesh.neck}};
    const Canvas local = markedCanvas();
    const auto indicesBefore = mesh.indices;
    const auto uvsBefore = mesh.uvs;
    const Canvas face = mapRegion(viewOf(mesh, regions), "face", local, 32, 32);
    const Canvas hair = mapRegion(viewOf(mesh, regions), "hair", local, 32, 32);
    const Canvas head = mapRegion(viewOf(mesh, regions), "head", local, 32, 32);
    const Canvas neck = mapRegion(viewOf(mesh, regions), "neck", local, 32, 32);

    expectMask(face, faceA, kTlColor);
    for (u32 y = 0; y < hair.height; ++y) {
        for (u32 x = 0; x < hair.width; ++x) {
            const Color expected = faceE(x, y) ? kTlColor : faceC(x, y) ? kBrColor : Color{};
            REQUIRE(hair.at(x, y) == expected);
        }
    }
    expectMask(head, [](u32 x, u32 y) { return faceD(x, y) || faceE(x, y) || faceA(x, y) || faceB(x, y) || faceC(x, y); },
               kBlColor);
    expectMask(neck, faceF, kBrColor);
    REQUIRE(face.at(8, 8).a == 200);
    CHECK(mesh.indices == indicesBefore);
    CHECK(mesh.uvs == uvsBefore);
    expectUnchanged(mesh);
}

TEST_CASE("corner colors follow local UV across the cube face and a moved atlas", "[mesh]") {
    // Face A uses the full local square. Texel centers:
    // (8, 8) clamps to local (0, 0), (15, 8) to (1, 0), (8, 15) to (0, 1),
    // (15, 15) to (1, 1). Center (11, 11) is local UV 0.4375, an exact mix of
    // the four corners: (21, 91, 171, 200).
    Mesh here;
    addQuad(here, here.face, 8, 8, 16, 16, kTl, kTr, kBr, kBl);
    const Region regions[]{Region{"face", here.face}};
    const Canvas local = markedCanvas();
    const Canvas image = mapRegion(viewOf(here, regions), "face", local, 32, 32);
    REQUIRE(image.at(8, 8) == kTlColor);
    REQUIRE(image.at(15, 8) == kTrColor);
    REQUIRE(image.at(8, 15) == kBlColor);
    REQUIRE(image.at(15, 15) == kBrColor);
    REQUIRE(image.at(11, 11) == (Color{21, 91, 171, 200}));
    REQUIRE(image.at(7, 8) == (Color{}));
    REQUIRE(image.at(8, 7) == (Color{}));
    REQUIRE(image.at(16, 8) == (Color{}));

    Mesh moved;
    addQuad(moved, moved.face, 0, 0, 8, 8, kTl, kTr, kBr, kBl);
    const Region movedRegions[]{Region{"face", moved.face}};
    const Canvas relocated = mapRegion(viewOf(moved, movedRegions), "face", local, 32, 32);
    REQUIRE(relocated.at(0, 0) == kTlColor);
    REQUIRE(relocated.at(3, 3) == (Color{21, 91, 171, 200}));
    REQUIRE(relocated.at(8, 8) == (Color{}));
    REQUIRE(relocated.at(11, 11) == (Color{}));
    REQUIRE(image.at(11, 11) != relocated.at(11, 11));
}

TEST_CASE("one triangle can belong to two regions with different local UVs", "[mesh]") {
    std::vector<u32> indices{0, 1, 2};
    std::vector<Vec2> uvs{atlas(8, 8), atlas(16, 8), atlas(16, 16)};
    const std::vector<RegionTriangle> asFace{corner(0, kTl, kTl, kTl)};
    const std::vector<RegionTriangle> asHead{corner(0, kBr, kBr, kBr)};
    const Region regions[]{Region{"face", asFace}, Region{"head", asHead}};
    const Canvas local = markedCanvas();
    const Canvas face = mapRegion(Input{indices, uvs, regions}, "face", local, 32, 32);
    const Canvas head = mapRegion(Input{indices, uvs, regions}, "head", local, 32, 32);
    REQUIRE(face.at(14, 10) == kTlColor);
    REQUIRE(head.at(14, 10) == kBrColor);
    REQUIRE(face.at(0, 0) == (Color{}));
    REQUIRE(head.at(0, 0) == (Color{}));
}

TEST_CASE("an empty region writes nothing", "[mesh]") {
    std::vector<u32> indices{0, 1, 2};
    std::vector<Vec2> uvs{{0.f, 0.f}, {1.f, 0.f}, {0.f, 1.f}};
    const std::vector<RegionTriangle> none;
    const Region regions[]{Region{"gap", none}};
    const Canvas local = markedCanvas();
    const Canvas image = mapRegion(Input{indices, uvs, regions}, "gap", local, 4, 4);
    REQUIRE(image.width == 4);
    REQUIRE(image.height == 4);
    for (const Color pixel : image.pixels) REQUIRE(pixel == (Color{}));
}

TEST_CASE("invalid mesh input is rejected before an image exists", "[mesh]") {
    std::vector<u32> indices{0, 1, 2, kSentinelIndex};
    std::vector<Vec2> uvs{{0.f, 0.f}, {1.f, 0.f}, {0.f, 1.f}, {9.f, 9.f}};
    std::vector<RegionTriangle> triangles{corner(0, kTl, kTr, kBl)};
    const Canvas local = markedCanvas();
    const auto indicesBefore = indices;
    const auto uvsBefore = uvs;
    const auto trianglesBefore = triangles;

    const auto call = [&](std::span<const u32> usedIndices, std::span<const Vec2> usedUvs,
                          std::span<const RegionTriangle> usedTriangles, std::string_view name, u32 side = 8) {
        const Region regions[]{Region{name, usedTriangles}};
        return mapRegion(Input{usedIndices, usedUvs, regions}, name, local, side, side);
    };

    const auto indexSpan = [&](std::size_t count) { return std::span<const u32>(indices.data(), count); };
    const auto uvSpan = [&](std::size_t count) { return std::span<const Vec2>(uvs.data(), count); };
    rejects([&] { return call(indexSpan(2), uvSpan(2), triangles, "face"); }, "not a multiple of 3", indices, uvs,
            triangles);
    rejects([&] { return call(indexSpan(3), uvSpan(2), triangles, "face"); }, "does not match the index count", indices,
            uvs, triangles);
    triangles[0].triangleIndex = 9;
    rejects([&] { return call(indexSpan(3), uvSpan(3), triangles, "face"); }, "outside the index buffer", indices, uvs,
            triangles);
    triangles = trianglesBefore;
    triangles[0].localUv[1].x = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { return call(indexSpan(3), uvSpan(3), triangles, "face"); }, "not finite", indices, uvs, triangles);
    triangles = trianglesBefore;
    uvs[1].y = 1.5f;
    rejects([&] { return call(indexSpan(3), uvSpan(3), triangles, "face"); }, "outside [0, 1]", indices, uvs, triangles);
    uvs = uvsBefore;
    uvs[0] = uvs[1] = uvs[2] = Vec2{0.25f, 0.25f};
    rejects([&] { return call(indexSpan(3), uvSpan(3), triangles, "face"); }, "degenerate", indices, uvs, triangles);
    uvs = uvsBefore;
    triangles = {corner(0, kTl, kTr, kBl), corner(0, kTl, kTr, kBl)};
    rejects([&] { return call(indexSpan(3), uvSpan(3), triangles, "face"); }, "listed more than once", indices, uvs,
            triangles);
    triangles = trianglesBefore;

    std::vector<u32> overlapIndices{0, 1, 2, 3, 4, 5};
    std::vector<Vec2> overlapUvs{{0.f, 0.f}, {1.f, 0.f}, {0.f, 1.f}, {0.f, 0.f}, {1.f, 0.f}, {0.f, 1.f}};
    const std::vector<RegionTriangle> overlap{corner(0, kTl, kTr, kBl), corner(1, kBr, kBr, kBr)};
    rejects(
        [&] {
            const Region regions[]{Region{"face", overlap}};
            return mapRegion(Input{overlapIndices, overlapUvs, regions}, "face", local, 4, 4);
        },
        "same atlas texel", overlapIndices, overlapUvs, overlap);

    rejects(
        [&] {
            const Region regions[]{Region{"other", triangles}};
            return mapRegion(Input{indexSpan(3), uvSpan(3), regions}, "face", local, 8, 8);
        },
        "was not supplied", indices, uvs, triangles);

    CHECK(indices == indicesBefore);
    CHECK(uvs == uvsBefore);
}

TEST_CASE("an overlap names the earlier triangle that covers the texel", "[mesh]") {
    // Triangle 0 sits apart. Triangle 2 covers triangle 1's texels, so the
    // conflict is between 1 and 2, found after 0 and 1 were both accepted.
    std::vector<u32> indices{0, 1, 2, 3, 4, 5, 6, 7, 8};
    std::vector<Vec2> uvs{{0.f, 0.f},  {0.25f, 0.f}, {0.f, 0.25f}, {0.5f, 0.5f},  {1.f, 0.5f},
                          {0.5f, 1.f}, {0.5f, 0.5f}, {1.f, 0.5f},  {0.5f, 1.f}};
    const std::vector<RegionTriangle> triangles{corner(0, kTl, kTr, kBl), corner(1, kTl, kTr, kBl),
                                                corner(2, kTl, kTr, kBl)};
    const Region regions[]{Region{"face", triangles}};
    REQUIRE_THROWS_WITH(mapRegion(Input{indices, uvs, regions}, "face", markedCanvas(), 8, 8),
                        ContainsSubstring("mesh triangles 1 and 2 cover the same atlas texel"));
}

TEST_CASE("runs arrive in batches, each texel once and in its place, from every source", "[mesh]") {
    // Atlas texel (x, y) reads canvas pixel (x, y), so every sample names the
    // texel it belongs to, and every run the triangle that covers it. The rows
    // are 600 texels, more than one batch holds. A second source reads the
    // same canvas one pixel at a time, mirrored: the region is scanned once
    // and both are sampled at every texel.
    Canvas local;
    local.resize(600, 5);
    for (u32 y = 0; y < 5; ++y)
        for (u32 x = 0; x < 600; ++x) local.at(x, y) = {static_cast<u8>(x), static_cast<u8>(x >> 8), static_cast<u8>(y), 255};
    const std::vector<u32> indices{0, 1, 2, 3, 4, 5};
    const std::vector<Vec2> uvs{kTl, kTr, kBr, kTl, kBr, kBl};
    const std::vector<RegionTriangle> quad{corner(0, kTl, kTr, kBr), corner(1, kTl, kBr, kBl)};
    const Region regions[]{Region{"quad", quad}};
    const Input input{indices, uvs, regions};
    validate(input);
    const PreparedRegion prepared = prepareRegion(input, regions[0], 600, 5);
    const std::function<Color(u32, u32)> mirrored = [&](u32 x, u32 y) { return local.at(599 - x, y); };
    const Source sources[]{Source{&local, nullptr}, Source{nullptr, &mirrored}};
    std::vector<int> seen(600 * 5);
    std::size_t batches = 0;
    std::size_t longest = 0;
    bool inPlace = true;
    u64 scanned = 0;
    paintRegionRuns(prepared, 600, 5, sources, [&](std::span<const Run> runs, std::span<const std::span<const Color>> samples) {
        ++batches;
        if (samples.size() != 2) inPlace = false;
        std::size_t texels = 0;
        for (const Run& run : runs) {
            texels += run.count;
            for (u32 i = 0; inPlace && i < run.count; ++i) {
                const u32 x = run.x + i;
                // Triangle 0 lies above the diagonal from (0, 0) to (600, 5),
                // which no texel center touches.
                const u32 triangle = (2 * x + 1) * 5 > (2 * run.y + 1) * 600 ? 0 : 1;
                if (x >= 600 || run.y >= 5 || run.first + i >= samples[0].size() || run.triangle != triangle ||
                    samples[0][run.first + i] != local.at(x, run.y) || samples[1][run.first + i] != local.at(599 - x, run.y)) {
                    inPlace = false;
                    break;
                }
                ++seen[run.y * 600 + x];
            }
        }
        longest = std::max(longest, texels);
    }, [&](u64 texels) { scanned += texels; });
    CHECK(inPlace);
    CHECK(longest == 256u);
    CHECK(batches == 12u);
    CHECK(scanned == 2u * 600u * 5u);
    for (const int count : seen) REQUIRE(count == 1);

    // Sources of another size, or with nothing to read, are refused.
    Canvas small;
    small.resize(2, 2);
    const Source wrong[]{Source{&local, nullptr}, Source{&small, nullptr}};
    const Source empty[]{Source{}};
    const PaintRuns nothing = [](std::span<const Run>, std::span<const std::span<const Color>>) {};
    CHECK_THROWS_WITH(paintRegionRuns(prepared, 600, 5, wrong, nothing), ContainsSubstring("not of one canvas size"));
    CHECK_THROWS_WITH(paintRegionRuns(prepared, 600, 5, empty, nothing), ContainsSubstring("has no pixels"));
}

TEST_CASE("painting a region charges every scanned row, covered or not", "[mesh]") {
    // A sliver from (0, 0) to the far corner spans the whole 256 x 256 atlas
    // but covers few texel centres: cancellation must still be polled for the
    // texels it scans, as checkOverlaps charges them.
    std::vector<u32> indices{0, 1, 2};
    std::vector<Vec2> uvs{{0.f, 0.f}, {1.f, 1.f}, {1.f, 0.999f}};
    const std::vector<RegionTriangle> triangles{corner(0, kTl, kTr, kBl)};
    const Region regions[]{Region{"sliver", triangles}};
    const Input input{indices, uvs, regions};
    const PreparedRegion prepared = prepareRegion(input, regions[0], 256, 256);
    Canvas local;
    local.resize(4, 4);
    u64 scanned = 0, overlapScanned = 0, painted = 0;
    paintRegion(prepared, local, [&](u32, u32, Color) { ++painted; }, [&](u64 texels) { scanned += texels; });
    checkOverlaps(std::span(&prepared, 1), [&](u64 texels) { overlapScanned += texels; });
    CHECK(painted < 1024);
    CHECK(scanned > 16 * painted);
    CHECK(scanned == overlapScanned);
}

namespace {

// A triangle wound as prepareRegion leaves it, from atlas pixels and local
// UVs: {x, y, u, v} per corner.
AtlasTriangle atlasTriangle(AtlasCorner a, AtlasCorner b, AtlasCorner c) { return {0, {a, b, c}}; }

// A lean of x = 204 / 127.5 - 1 = 0.6 and y = 166 / 127.5 - 1 = 0.30196,
// length 0.67171; B and A must come through every turn.
const Color kNormal{204, 166, 230, 255};
const Color kGrain{204, 166, 200, 255};

} // namespace

TEST_CASE("a triangle's turn is the derivative of its map from atlas to canvas pixels", "[mesh]") {
    // Atlas (0, 0), (16, 0), (16, 16) onto the canvas's top-right half.
    const AtlasTriangle half = atlasTriangle({0, 0, 0, 0}, {16, 0, 1, 0}, {16, 16, 1, 1});
    CHECK(turnOf(half, 16, 16) == Turn{1, 0, 0, 1});
    CHECK(turnOf(half, 32, 8) == Turn{2, 0, 0, 0.5});
    // Turned a quarter: atlas right is canvas down, atlas down is canvas left.
    CHECK(turnOf(atlasTriangle({0, 0, 1, 0}, {16, 0, 1, 1}, {16, 16, 0, 1}), 16, 16) == Turn{0, -1, 1, 0});
    // A square of the atlas onto a turned and shrunk square of the canvas:
    // atlas (24, 0) is canvas (24, 8) and atlas (0, 24) is canvas (-8, 24), so
    // K = [1, -1/3; 1/3, 1]. Every spelling of the quad, from any corner and
    // split along either diagonal, gives the same entries to the last bit.
    const AtlasCorner tl{4, 4, 0.25, 0}, tr{28, 4, 1, 0.25}, br{28, 28, 0.75, 1}, bl{4, 28, 0, 0.75};
    const Turn k = turnOf(atlasTriangle(tl, tr, br), 32, 32);
    CHECK(k == Turn{1, -1.0 / 3.0, 1.0 / 3.0, 1});
    for (const AtlasTriangle& triangle : {atlasTriangle(tr, br, tl), atlasTriangle(br, tl, tr), atlasTriangle(tl, br, bl),
                                          atlasTriangle(bl, tl, br), atlasTriangle(tl, tr, bl), atlasTriangle(tr, br, bl),
                                          atlasTriangle(br, bl, tr)})
        CHECK(turnOf(triangle, 32, 32) == k);
}

TEST_CASE("a direction turns as a slope or as a vector, keeping its length", "[mesh]") {
    const auto both = [](Color sample, const Turn& k, Color slope, Color vector) {
        INFO("turn " << k.xx << " " << k.xy << " " << k.yx << " " << k.yy);
        CHECK(turnDirection(sample, k, DirectionKind::Slope) == slope);
        CHECK(turnDirection(sample, k, DirectionKind::Vector) == vector);
    };
    both(kNormal, {1, 0, 0, 1}, kNormal, kNormal);
    // A quarter turn (canvas right is atlas up) and a mirror (canvas right is
    // atlas left) turn slopes and vectors alike: (x, y) to (-y, x) and (-x, y).
    both(kNormal, {0, -1, 1, 0}, {89, 204, 230, 255}, {89, 204, 230, 255});
    both(kGrain, {-1, 0, 0, 1}, {51, 166, 200, 255}, {51, 166, 200, 255});
    // An atlas quad half the canvas's width: K = [2, 0; 0, 1]. The height
    // h_atlas(p) = h_canvas(K p) has gradient K^T g, so the slope's x doubles,
    // (1.2, 0.302) rescaled to (0.6514, 0.1639); a vector v_atlas with
    // K v_atlas = v_canvas halves along x, (0.3, 0.302) to (0.4734, 0.4765).
    both(kNormal, {2, 0, 0, 1}, {211, 148, 230, 255}, {188, 188, 230, 255});
    // A shear, canvas x = atlas x + atlas y: K = [1, 1; 0, 1]. In pixel axes
    // (y down) the lean is (x, -y); K^T takes it to (x, x - y), y up (0.6,
    // -0.298), rescaled to (0.6016, -0.2988). K^-1 = [1, -1; 0, 1] takes
    // (x, -y) to (x + y, -y), y up (0.902, 0.302), rescaled to (0.6370, 0.2133).
    both(kGrain, {1, 1, 0, 1}, {204, 89, 200, 255}, {209, 155, 200, 255});
    // R and G each 127 or 128, a lean the encoding cannot tell from none,
    // and a transparent sample keep their bytes.
    for (const Color kept : {Color{128, 128, 255, 255}, Color{127, 128, 255, 255}, Color{127, 127, 40, 90},
                             Color{128, 127, 0, 255}, Color{}})
        for (const Turn& k : {Turn{0, -1, 1, 0}, Turn{-1, 0, 0, 1}, Turn{1, 1, 0, 1}, Turn{0, 0, 0, 0}})
            both(kept, k, kept, kept);
    // A canvas triangle that is a point leaves no lean, and one on a line no
    // lean along the direction it flattens; B and A stay.
    both(kNormal, {0, 0, 0, 0}, {128, 128, 230, 255}, {128, 128, 230, 255});
    const Color diagonal{204, 204, 230, 255};
    CHECK(turnDirection(diagonal, {1, -1, 1, -1}, DirectionKind::Slope) == Color{128, 128, 230, 255});
    CHECK(turnDirection(diagonal, {1, 1, -1, -1}, DirectionKind::Vector) == Color{128, 128, 230, 255});
    // On a line otherwise: the slope keeps its x, the vector its y, at full
    // length (0.6717 is 213); a zero determinant counts as positive.
    both(kNormal, {1, 0, 0, 0}, {213, 128, 230, 255}, {128, 213, 230, 255});
}
