// Material maps (spec/material-maps.md) through the SFML host glue against
// the CLI-rendered shared fixture, including SFML texture uploads.
//
// Usage: sfml_material_maps <binding-fixtures-dir>

#include "Host.hpp"
#include "Render.hpp"

#include <cstring>
#include <iostream>
#include <iterator>

namespace {
void require(bool condition, const std::string& message) { if (!condition) throw std::runtime_error(message); }

// The image kinds of the shared fixture in kind order: the C API kind, the
// kind name (the oracle binding-maps.<name>.rgba) and the fixture's output
// name. A new kind is one more entry.
struct KindEntry {
    iprop_aux_image_kind kind;
    const char* name;
    const char* output;
};
constexpr KindEntry kKinds[] = {
    {IPROP_AUX_IMAGE_NORMAL, "normal", "relief"},
    {IPROP_AUX_IMAGE_ROUGHNESS, "roughness", "gloss"},
    {IPROP_AUX_IMAGE_METALLIC, "metallic", "metal"},
    {IPROP_AUX_IMAGE_AO, "ao", "shade"},
    {IPROP_AUX_IMAGE_EMISSION, "emission", "glow"},
    {IPROP_AUX_IMAGE_TRANSMISSION, "transmission", "pane"},
    {IPROP_AUX_IMAGE_SUBSURFACE, "subsurface", "flesh"},
    {IPROP_AUX_IMAGE_THICKNESS, "thickness", "depth"},
    {IPROP_AUX_IMAGE_CLEARCOAT, "clearcoat", "varnish"},
    {IPROP_AUX_IMAGE_CLEARCOAT_ROUGHNESS, "clearcoat_roughness", "sheen"},
    {IPROP_AUX_IMAGE_SPECULAR, "specular", "shine"},
    {IPROP_AUX_IMAGE_ANISOTROPY, "anisotropy", "strands"},
};
constexpr std::uint32_t kCount = static_cast<std::uint32_t>(std::size(kKinds));
}

int main(int argc, char** argv) {
    using namespace iprop::sfml_host;
    try {
        require(argc == 2, "usage: sfml_material_maps binding-fixtures");
        const std::string fixtures = std::string(argv[1]) + "/";
        const auto load = [&](const std::string& name) { return readFile(fixtures + name); };
        // Kinds are numbered from 1 in kind order.
        std::vector<std::vector<std::uint8_t>> expected;
        for (std::uint32_t i = 0; i < kCount; ++i) {
            require(kKinds[i].kind == i + 1, std::string("the number of the ") + kKinds[i].name + " kind");
            expected.push_back(load(std::string("binding-maps.") + kKinds[i].name + ".rgba"));
        }
        {
            Program program(loadProgram(load("binding-maps.iprop")), iprop_program_free);
            // Declared out of order in the source; listed by kind.
            const auto declared = declaredImages(program.get());
            require(declared.size() == kCount, "every kind declared");
            for (std::uint32_t i = 0; i < kCount; ++i)
                require(declared[i].index == i && declared[i].kind == kKinds[i].kind && declared[i].name == kKinds[i].output,
                        std::string("declared ") + kKinds[i].name + " image");
            Result result(generate(program.get(), 5), iprop_result_free);
            const auto copy = copyResult(result.get());
            require(copy.pixels == load("binding-maps.rgba"), "native RGBA oracle");
            require(copy.images.size() == kCount, "every kind published");
            for (std::uint32_t i = 0; i < kCount; ++i) {
                const auto& image = copy.images[i];
                const std::string label = std::string("the ") + kKinds[i].name + " image";
                require(image.info.image_index == i && image.info.kind == kKinds[i].kind &&
                        image.info.source == IPROP_AUX_IMAGE_AUTHORED && image.name == kKinds[i].output, "tags of " + label);
                require(image.info.width == 8 && image.info.height == 4 && image.info.row_stride == 32 &&
                        image.info.pixel_format == IPROP_PIXEL_FORMAT_RGBA8 && image.info.alpha_mode == IPROP_IMAGE_ALPHA_OPAQUE &&
                        image.info.origin == IPROP_IMAGE_ORIGIN_TOP_LEFT, "layout of " + label);
                require(image.info.pixels == nullptr && image.info.name.data == nullptr, "no borrowed pointer in " + label);
                require(image.pixels == expected[i], "native oracle of " + label);
                for (std::size_t p = 3; p < image.pixels.size(); p += 4) require(image.pixels[p] == 255, "opaque " + label);
                require(copy.image(kKinds[i].kind) == &image, "lookup of " + label);
            }
            require(copy.normal() == &copy.images[0], "the normal map comes first");
            require(copy.image(0) == nullptr && copy.image(kCount + 1) == nullptr, "no image of an unknown kind");
            // The copies outlive the result and the program.
            result.reset(); program.reset();
            for (std::uint32_t i = 0; i < kCount; ++i)
                require(copy.image(kKinds[i].kind) == &copy.images[i] && copy.images[i].pixels == expected[i],
                        std::string("owned copy of the ") + kKinds[i].name + " image");
        }
        {
            Program program(loadProgram(load("binding-maps.iprop")), iprop_program_free);
            // The seed moves one roughness pixel and nothing else.
            Result moved(generate(program.get(), 6), iprop_result_free);
            const auto other = copyImages(moved.get());
            require(other.size() == kCount, "every kind at another seed");
            for (std::uint32_t i = 0; i < kCount; ++i)
                require((other[i].pixels != expected[i]) == (kKinds[i].kind == IPROP_AUX_IMAGE_ROUGHNESS),
                        std::string("the seed and the ") + kKinds[i].name + " image");
            // A size override scales every image with the main one.
            Result scaled(generate(program.get(), 5, nullptr, 16, 8), iprop_result_free);
            const auto images = copyImages(scaled.get());
            require(images.size() == kCount, "every kind scaled");
            for (const auto& image : images)
                require(image.info.width == 16 && image.info.height == 8 && image.pixels.size() == 512, "scaled image");
            // An authored normal map wins over a derive request; the maps stay.
            const DerivedNormal request{};
            Result requested(generate(program.get(), 5, nullptr, 0, 0, {}, &request), iprop_result_free);
            const auto kept = copyImages(requested.get());
            require(kept.size() == kCount, "a derive request keeps every image");
            for (std::uint32_t i = 0; i < kCount; ++i)
                require(kept[i].info.kind == kKinds[i].kind && kept[i].info.source == IPROP_AUX_IMAGE_AUTHORED && kept[i].pixels == expected[i],
                        std::string("an authored image wins: ") + kKinds[i].name);
        }
        // An sf::Texture is linear, so a map reaches a shader as stored: every
        // map's bytes survive the upload unchanged.
        sf::Texture texture; sf::Sprite sprite(texture);
        for (std::uint32_t i = 0; i < kCount; ++i) {
            uploadTexture(texture, sprite, {8, 4}, expected[i].data());
            require(!texture.isSrgb(), "a map texture is linear");
            const auto stored = texture.copyToImage();
            require(std::memcmp(stored.getPixelsPtr(), expected[i].data(), expected[i].size()) == 0,
                    std::string("SFML texture upload of the ") + kKinds[i].name + " image");
        }
        {
            // A program without maps publishes none; a derived normal map is
            // found by kind too, and brings no material map.
            Program program(loadProgram(load("bindings.iprop")), iprop_program_free);
            require(declaredImages(program.get()).empty(), "no declared image");
            Result plain(generate(program.get(), 5), iprop_result_free);
            const auto none = copyResult(plain.get());
            require(none.images.empty(), "no published image");
            for (const auto& entry : kKinds) require(none.image(entry.kind) == nullptr, std::string("no ") + entry.name + " image without maps");
            const DerivedNormal request{};
            Result derived(generate(program.get(), 5, nullptr, 0, 0, {}, &request), iprop_result_free);
            const auto lit = copyResult(derived.get());
            require(lit.images.size() == 1 && lit.normal() != nullptr && lit.image(IPROP_AUX_IMAGE_NORMAL) == lit.normal() &&
                    lit.image(IPROP_AUX_IMAGE_ROUGHNESS) == nullptr, "a derived normal map by kind");
        }
        std::cout << "SFML material maps: PASS every kind against the CLI in kind order, declarations, lookups and texture upload\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
