// Mesh regions (spec format §37) through the SFML host glue on the shared
// binding-mesh fixture: the contract, pinned pixels through two half-image
// quads, and the argument errors.
//
// Usage: sfml_mesh_regions <binding-fixtures-dir>

#include "Host.hpp"

#include <iostream>

namespace {
void require(bool condition, const std::string& message) { if (!condition) throw std::runtime_error(message); }

// Two triangles over global u in [x0, x1], carrying the region's whole canvas.
iprop::backend::HostMesh hostMesh(float rightFrom = 0.5f) {
    iprop::backend::HostMesh mesh;
    for (std::uint32_t i = 0; i < 12; ++i) mesh.indices.push_back(i);
    const std::vector<float> canvas{0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1};
    const auto quad = [&](float x0, float x1) {
        mesh.uvs.insert(mesh.uvs.end(), {x0, 0, x1, 0, x1, 1, x0, 0, x1, 1, x0, 1});
    };
    quad(0.0f, 0.5f);
    quad(rightFrom, rightFrom + 0.5f);
    mesh.regions.push_back({"left", {0, 1}, canvas});
    mesh.regions.push_back({"right", {2, 3}, canvas});
    return mesh;
}

// Generation fails as an argument error whose message holds `text`.
void refused(const iprop_program* program, iprop::backend::HostMesh* mesh, const std::string& text) {
    try {
        iprop_result_free(iprop::sfml_host::generate(program, 0, nullptr, 0, 0, {}, nullptr, mesh));
    } catch (const std::exception& failure) {
        const std::string message = failure.what();
        require(message.find(text) != std::string::npos, "expected '" + text + "', got: " + message);
        return;
    }
    throw std::runtime_error("expected a failure: " + text);
}
}

int main(int argc, char** argv) {
    using namespace iprop::sfml_host;
    try {
        require(argc == 2, "usage: sfml_mesh_regions binding-fixtures");
        const std::string fixtures = std::string(argv[1]) + "/";
        Program program(loadProgram(readFile(fixtures + "binding-mesh.iprop")), iprop_program_free);
        Program plain(loadProgram(readFile(fixtures + "bindings.iprop")), iprop_program_free);
        const auto contract = meshContract(program.get());
        require(contract.present && contract.regions.size() == 2 && contract.draws.size() == 2, "the contract's counts");
        require(contract.regions[0].name == "left" && !contract.regions[0].optional &&
                contract.regions[1].name == "right" && contract.regions[1].optional, "the regions");
        require(contract.draws[0].region == 0 && contract.draws[0].width == 0 && contract.draws[0].height == 0 &&
                contract.draws[1].region == 1 && contract.draws[1].width == 2 && contract.draws[1].height == 2, "the draws");
        require(!meshContract(plain.get()).present, "no contract");

        auto mesh = hostMesh();
        Result result(generate(program.get(), 3, nullptr, 0, 0, {}, nullptr, &mesh), iprop_result_free);
        const auto copy = copyResult(result.get());
        const auto* rough = copy.image(IPROP_AUX_IMAGE_ROUGHNESS);
        require(copy.width == 8 && copy.height == 4 && rough != nullptr, "the image and its roughness map");
        for (std::size_t y = 0; y < 4; ++y)
            for (std::size_t x = 0; x < 8; ++x) {
                const std::size_t at = (y * 8 + x) * 4;
                const std::vector<std::uint8_t> pixel(copy.pixels.begin() + at, copy.pixels.begin() + at + 4);
                const std::vector<std::uint8_t> value(rough->pixels.begin() + at, rough->pixels.begin() + at + 4);
                require(pixel == (x < 4 ? std::vector<std::uint8_t>{255, 0, 0, 255} : std::vector<std::uint8_t>{0, 255, 0, 255}),
                        "pixel " + std::to_string(x) + "," + std::to_string(y));
                require(value == (x < 4 ? std::vector<std::uint8_t>{0x40, 0x40, 0x40, 255} : std::vector<std::uint8_t>{255, 255, 255, 255}),
                        "roughness " + std::to_string(x) + "," + std::to_string(y));
            }

        refused(program.get(), nullptr, "mesh region 'left' is required but was not supplied");
        auto overlap = hostMesh(0.0f);
        refused(program.get(), &overlap, "cover the same atlas texel");
        refused(plain.get(), &mesh, "does not enable mesh_regions");
        auto odd = hostMesh();
        odd.uvs.pop_back();
        refused(program.get(), &odd, "two UVs per index");
        std::cout << "SFML mesh regions: PASS contract, pinned pixels and roughness, argument errors\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
