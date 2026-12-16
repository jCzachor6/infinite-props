#pragma once

#include <catch2/catch_test_macros.hpp>

#include "SourceCompilation.hpp"
#include "iprop/VM.hpp"
#include "iprop/Validator.hpp"

#include <array>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// Compiling and generating mesh-region programs, and a host mesh to give them.
namespace mesh_test {

using namespace iprop;

using Files = std::map<std::string, std::string>;

inline SourceCompilationResult compile(const Files& files) {
    return compileSource("root.ips", [&](std::string_view path) {
        const auto found = files.find(std::string(path));
        if (found == files.end()) throw std::runtime_error("missing source " + std::string(path));
        return found->second;
    });
}

inline std::string messages(const SourceCompilationResult& result) {
    std::string text;
    for (const auto& diagnostic : result.diagnostics) text += diagnostic.message + "\n";
    return text;
}

inline std::vector<u8> bytesOf(const Files& files) {
    const auto result = compile(files);
    INFO(messages(result));
    REQUIRE(result.succeeded());
    return result.bytes;
}

inline void rejected(const Files& files, std::string_view snippet) {
    const auto result = compile(files);
    INFO(messages(result));
    CHECK_FALSE(result.succeeded());
    CHECK(messages(result).find(snippet) != std::string::npos);
}

// A host mesh on a square atlas of `side` pixels. `quad` adds an axis-aligned
// quad of two triangles whose local UVs span the whole regional canvas, or
// take the local UVs `local` gives its top-left, top-right, bottom-right and
// bottom-left corners.
struct HostMesh {
    float side = 32.f;
    std::vector<u32> indices;
    std::vector<Vec2> uvs;
    std::map<std::string, std::vector<mesh::RegionTriangle>> members;
    std::vector<mesh::Region> regions;

    u32 triangle(Vec2 a, Vec2 b, Vec2 c) {
        const auto base = static_cast<u32>(indices.size());
        indices.insert(indices.end(), {base, base + 1, base + 2});
        uvs.insert(uvs.end(), {a, b, c});
        return base / 3;
    }
    void quad(std::initializer_list<const char*> names, float x0, float y0, float x1, float y1,
              std::array<Vec2, 4> local = {Vec2{0, 0}, Vec2{1, 0}, Vec2{1, 1}, Vec2{0, 1}}) {
        const auto at = [&](float x, float y) { return Vec2{x / side, y / side}; };
        const u32 first = triangle(at(x0, y0), at(x1, y0), at(x1, y1));
        const u32 second = triangle(at(x0, y0), at(x1, y1), at(x0, y1));
        for (const char* name : names) {
            members[name].push_back({first, {local[0], local[1], local[2]}});
            members[name].push_back({second, {local[0], local[2], local[3]}});
        }
    }
    void empty(const char* name) { members[name]; }
    mesh::Input input() {
        regions.clear();
        for (const auto& [name, triangles] : members) regions.push_back({name, triangles});
        return {indices, uvs, regions};
    }
};

inline GenerationResult generateAll(const std::vector<u8>& bytes, const mesh::Input* input, u32 seed = 7, u32 side = 0,
                                    std::map<std::string, UniformValue> uniforms = {}) {
    const auto file = loadFile(bytes);
    validate(file);
    GenerationInputs inputs;
    inputs.seed = seed;
    inputs.sizeX = side;
    inputs.sizeY = side;
    inputs.mesh = input;
    inputs.uniforms = std::move(uniforms);
    VM vm(file, inputs);
    vm.run();
    return vm.takeResult();
}

inline Canvas generate(const std::vector<u8>& bytes, const mesh::Input* input, u32 seed = 7, u32 side = 0,
                       std::map<std::string, UniformValue> uniforms = {}) {
    return generateAll(bytes, input, seed, side, std::move(uniforms)).image;
}

inline const AuxImage* imageOf(const GenerationResult& result, AuxImageKind kind) {
    for (const auto& image : result.images)
        if (image.kind == kind) return &image;
    return nullptr;
}

} // namespace mesh_test
