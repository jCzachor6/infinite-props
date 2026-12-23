#include "ipgen.hpp"

#include "json.hpp"
#include "png.hpp"

#include "iprop/VM.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace iprop {
namespace {

struct Options {
    std::string file;
    bool floatBits = false;
    bool omitPartOutputs = false;
    u32 seed = 0;
    u32 sizeX = 0; // 0 = use the meta size
    u32 sizeY = 0;
    u32 threads = 1;
    std::string output; // PNG path; empty = <stem>-<seed>.png
    // PNG path of each auxiliary image by kind (1 = normal, then the material
    // maps); empty = not written.
    std::array<std::string, kAuxImageKinds + 1> imageOutputs;
    bool deriveNormal = false;
    DerivedNormalRequest derived{};
    std::vector<std::pair<std::string, std::string>> uniforms;
};

// Lends threads to a generation. They start anew for every call: the runtime
// asks only for work that is worth it.
void lendThreads(void* threads, u32 count, ParallelHost::Job job, void* data) {
    std::atomic<u32> next{0};
    const auto work = [&] { for (u32 index; (index = next++) < count;) job(data, index); };
    std::vector<std::thread> lent;
    try {
        for (u32 i = 1; i < std::min(*static_cast<const u32*>(threads), count); ++i) lent.emplace_back(work);
    } catch (const std::exception&) {
        // The system starts no more: those that run do all the jobs.
    }
    work();
    for (auto& thread : lent) thread.join();
}

// The option that writes the image of a kind: `--roughness-output`. An
// underscore of a kind's name is a hyphen in its option.
std::string imageOutputOption(u32 kind) {
    std::string option = std::string("--") + auxImageKindName(kind) + "-output";
    std::replace(option.begin(), option.end(), '_', '-');
    return option;
}

// The kind of an `--<kind>-output` option (normal or a material map), or 0.
u32 imageOutputKind(const std::string& arg) {
    for (u32 kind = 1; kind <= kAuxImageKinds; ++kind)
        if (arg == imageOutputOption(kind)) return kind;
    return 0;
}

void printUsage(std::FILE* out) {
    std::fprintf(out,
                 "ipgen - generate a seed-based procedural asset\n"
                 "\n"
                 "Usage: ipgen <file.iprop> [options]\n"
                 "\n"
                 "Options:\n"
                 "  --seed N            generation seed (default 0)\n"
                 "  --size WxH          requested output size (default: the meta size)\n"
                 "  --threads N         threads for the long operations of a large image\n"
                 "                      (default 1); the result never depends on them\n"
                 "  --uniform name=val  uniform override (repeatable); colours are\n"
                 "                      #RRGGBB or #RRGGBBAA, numbers are decimal\n"
                 "  -o, --output PATH   PNG output path (default: <stem>-<seed>.png)\n"
                 "  --normal-output PATH  also write the normal image as a PNG\n"
                 "  --MAP-output PATH   also write a material map as a PNG; MAP is one of\n");
    std::string line = "                    ";
    for (u32 kind = 2; kind <= kAuxImageKinds; ++kind) {
        const std::string option = imageOutputOption(kind);
        const std::string word = " " + option.substr(2, option.size() - 9) + (kind < kAuxImageKinds ? "," : "");
        if (line.size() + word.size() > 78) { std::fprintf(out, "%s\n", line.c_str()); line = "                    "; }
        line += word;
    }
    std::fprintf(out, "%s\n", line.c_str());
    std::fprintf(out,
                 "  --derive-normal     derive a normal image when the program publishes none\n"
                 "  --normal-depth F    derived depth in pixels (0 = size-relative default)\n"
                 "  --normal-rounding F derived Gaussian sigma in pixels, 0-64 (0 = default)\n"
                 "  --normal-detail F   derived share of brightness in the height, 0-1\n"
                 "  --float-bits        encode output coordinates as raw binary32 bits\n"
                 "  --omit-part-outputs preview PNG/legacy outputs without typed part records\n"
                 "  -h, --help          show this help\n"
                 "\n"
                 "The result JSON (inputs and outputs) is printed to stdout.\n");
}

int fail(const std::string& message) {
    std::cerr << "ipgen: " << message << "\n";
    return 1;
}

// Strict unsigned parse: all digits, within range.
bool parseU32(const std::string& text, u32& out) {
    if (text.empty()) {
        return false;
    }
    u64 value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return false;
        }
        value = value * 10 + static_cast<u64>(c - '0');
        if (value > 0xFFFFFFFFull) {
            return false;
        }
    }
    out = static_cast<u32>(value);
    return true;
}

bool parseSize(const std::string& text, u32& w, u32& h) {
    const auto x = text.find('x');
    if (x == std::string::npos || x == 0 || x + 1 >= text.size()) {
        return false;
    }
    return parseU32(text.substr(0, x), w) && parseU32(text.substr(x + 1), h) && w > 0 && h > 0;
}

bool hexDigit(char c, u8& out) {
    if (c >= '0' && c <= '9') {
        out = static_cast<u8>(c - '0');
        return true;
    }
    if (c >= 'a' && c <= 'f') {
        out = static_cast<u8>(c - 'a' + 10);
        return true;
    }
    if (c >= 'A' && c <= 'F') {
        out = static_cast<u8>(c - 'A' + 10);
        return true;
    }
    return false;
}

// Parses a colour as #RRGGBB or #RRGGBBAA. Throws std::invalid_argument.
Color parseColor(const std::string& text) {
    if (text.size() != 7 && text.size() != 9) {
        throw std::invalid_argument("colour must be #RRGGBB or #RRGGBBAA");
    }
    if (text[0] != '#') {
        throw std::invalid_argument("colour must start with '#'");
    }
    Color color;
    u8* channels[4] = {&color.r, &color.g, &color.b, &color.a};
    const int count = text.size() == 7 ? 3 : 4;
    for (int i = 0; i < count; ++i) {
        u8 hi = 0, lo = 0;
        if (!hexDigit(text[1 + i * 2], hi) || !hexDigit(text[2 + i * 2], lo)) {
            throw std::invalid_argument("invalid hex digit in colour");
        }
        *channels[i] = static_cast<u8>(hi * 16u + lo);
    }
    if (count == 3) {
        color.a = 255;
    }
    return color;
}

} // namespace

int ipgenMain(int argc, char* argv[]) {
    Options options;
    bool wantHelp = false;
    bool derivedParameters = false;
    std::string invalid;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const auto next = [&](const char* what) -> const char* {
            if (i + 1 >= argc) {
                invalid = std::string("missing value for ") + what;
                return "";
            }
            return argv[++i];
        };
        if (arg == "-h" || arg == "--help") {
            wantHelp = true;
        } else if (arg == "--float-bits") {
            options.floatBits = true;
        } else if (arg == "--omit-part-outputs") {
            options.omitPartOutputs = true;
        } else if (arg == "--seed") {
            if (!parseU32(next("--seed"), options.seed)) invalid = "bad --seed value";
        } else if (arg == "--size") {
            if (!parseSize(next("--size"), options.sizeX, options.sizeY)) invalid = "bad --size value";
        } else if (arg == "--threads") {
            if (!parseU32(next("--threads"), options.threads) || options.threads == 0) invalid = "bad --threads value";
        } else if (arg == "--uniform") {
            const std::string pair = next("--uniform");
            const auto eq = pair.find('=');
            if (eq == std::string::npos || eq == 0) {
                invalid = "bad --uniform value (expected name=value)";
            } else {
                options.uniforms.emplace_back(pair.substr(0, eq), pair.substr(eq + 1));
            }
        } else if (arg == "-o" || arg == "--output") {
            options.output = next("--output");
        } else if (const u32 kind = imageOutputKind(arg); kind != 0) {
            options.imageOutputs[kind] = next(arg.c_str());
            if (invalid.empty() && options.imageOutputs[kind].empty()) invalid = "empty " + arg + " path";
        } else if (arg == "--derive-normal") {
            options.deriveNormal = true;
        } else if (arg == "--normal-depth" || arg == "--normal-rounding" || arg == "--normal-detail") {
            const std::string text = next(arg.c_str());
            f32& field = arg == "--normal-depth" ? options.derived.depth
                : arg == "--normal-rounding" ? options.derived.rounding : options.derived.detail;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), field);
            if (invalid.empty() && (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()))
                invalid = "bad " + arg + " value";
            derivedParameters = true;
        } else if (!arg.empty() && arg[0] == '-') {
            invalid = "unknown option '" + arg + "'";
        } else if (options.file.empty()) {
            options.file = arg;
        } else {
            invalid = "multiple input files";
        }
        if (!invalid.empty()) {
            return fail(invalid);
        }
    }

    if (wantHelp) {
        printUsage(stdout);
        return 0;
    }
    if (options.file.empty()) {
        printUsage(stderr);
        return fail("no input file");
    }
    if (derivedParameters && !options.deriveNormal)
        return fail("--normal-depth, --normal-rounding and --normal-detail need --derive-normal");
    if (options.deriveNormal && !validDerivedNormalRequest(options.derived))
        return fail("derived normal parameters out of range (depth >= 0, rounding 0-64, detail 0-1)");

    // Read the file; the buffer must outlive the LoadedFile (zero-copy).
    std::ifstream stream(options.file, std::ios::binary);
    if (!stream) {
        return fail("cannot open '" + options.file + "'");
    }
    std::vector<u8> bytes((std::istreambuf_iterator<char>(stream)), {});
    if (bytes.empty()) {
        return fail("empty file '" + options.file + "'");
    }

    LoadedFile loaded;
    try {
        loaded = loadFile(bytes);
        validate(loaded);
    } catch (const FormatError& error) {
        return fail("invalid .iprop at byte offset " + std::to_string(error.offset) + ": " +
                    error.what());
    }

    GenerationInputs inputs;
    if (hasPartOutputs(loaded) && !options.omitPartOutputs)
        return fail("part outputs are unsupported by the legacy JSON result; use the typed host API");
    inputs.seed = options.seed;
    inputs.sizeX = options.sizeX;
    inputs.sizeY = options.sizeY;
    inputs.limits.parallel = {lendThreads, &options.threads, options.threads};

    // Uniform overrides: parse per the declared input type.
    for (const auto& [name, value] : options.uniforms) {
        const InputDecl* decl = loaded.meta.findInput(name, loaded.pool);
        if (decl == nullptr) {
            return fail("unknown uniform '" + name + "'");
        }
        try {
            UniformValue uniform;
            switch (decl->type) {
            case InputType::Color:
                uniform.type = InputType::Color;
                uniform.color = parseColor(value);
                break;
            case InputType::F32:
                uniform.type = InputType::F32;
                uniform.f = std::stof(value);
                break;
            case InputType::U32: {
                u32 parsed = 0;
                if (!parseU32(value, parsed)) {
                    throw std::invalid_argument("not an unsigned integer");
                }
                uniform.type = InputType::U32;
                uniform.u = parsed;
                break;
            }
            }
            inputs.uniforms[name] = uniform;
        } catch (const std::exception& error) {
            return fail("bad value for uniform '" + name + "': " + error.what());
        }
    }

    GenerationResult result;
    try {
        VM vm(loaded, inputs); // setup traps (canvas size) throw here too
        if (options.deriveNormal) vm.deriveNormal(options.derived);
        vm.run();
        result = vm.result();
    } catch (const Trap& error) {
        return fail("generation failed at byte offset " + std::to_string(error.offset) + ": " +
                    error.what());
    }

    const std::string pngPath = !options.output.empty()
                                    ? options.output
                                    : options.file.substr(0, options.file.rfind('.')) + "-" +
                                          std::to_string(options.seed) + ".png";
    const Canvas& canvas = result.image;
    std::array<const AuxImage*, kAuxImageKinds + 1> published{};
    for (const auto& image : result.images) {
        const u32 kind = static_cast<u32>(image.kind);
        if (kind <= kAuxImageKinds && !published[kind]) published[kind] = &image;
    }
    // Checked before anything is written: a missing image leaves no file.
    for (u32 kind = 1; kind <= kAuxImageKinds; ++kind)
        if (!options.imageOutputs[kind].empty() && !published[kind])
            return fail(kind == static_cast<u32>(AuxImageKind::Normal)
                            ? std::string("no normal image: the program publishes none; --derive-normal derives one")
                            : std::string("no ") + auxImageKindName(kind) + " image: the program publishes none");
    if (!tools::writePng(pngPath, tools::canvasImage(canvas))) {
        return fail("cannot write PNG '" + pngPath + "'");
    }
    for (u32 kind = 1; kind <= kAuxImageKinds; ++kind)
        if (!options.imageOutputs[kind].empty() &&
            !tools::writePng(options.imageOutputs[kind], tools::canvasImage(published[kind]->image)))
            return fail("cannot write PNG '" + options.imageOutputs[kind] + "'");

    // Result JSON to stdout: the declared inputs (for uniform editors) and
    // the structured outputs.
    std::ostringstream json;
    json << "{\n  \"seed\": " << options.seed << ",\n  \"size\": {\"x\": "
         << canvas.width << ", \"y\": " << canvas.height << "}";
    json << ",\n  \"inputs\": [";
    for (std::size_t i = 0; i < loaded.meta.inputs.size(); ++i) {
        if (i != 0) {
            json << ",";
        }
        const InputDecl& input = loaded.meta.inputs[i];
        json << "\n    {\"name\": \"" << loaded.pool.strings.at(input.nameIndex) << "\", \"type\": \"";
        switch (input.type) {
        case InputType::Color: {
            const Color& c = input.colorDefault;
            char hex[16];
            std::snprintf(hex, sizeof(hex), "#%02x%02x%02x%02x", c.r, c.g, c.b, c.a);
            json << "color\", \"default\": \"" << hex << "\"";
            break;
        }
        case InputType::F32:
            json << "f32\", \"default\": " << input.f32Default;
            break;
        case InputType::U32:
            json << "u32\", \"default\": " << input.u32Default;
            break;
        }
        json << "}";
    }
    json << "\n  ],\n  \"outputs\": [";
    bool firstOutput = true;
    for (std::size_t i = 0; i < result.outputs.size(); ++i) {
        if (options.omitPartOutputs && result.outputs[i].kind == OutputKind::Part) continue;
        if (!firstOutput) {
            json << ",";
        }
        json << "\n    ";
        firstOutput = false;
        tools::writeOutputJson(json, result.outputs[i], options.floatBits);
    }
    json << "\n  ]";
    if (options.omitPartOutputs && hasPartOutputs(loaded)) json << ",\n  \"part_outputs_omitted\": true";
    // Present only when the generation published an image beside the main one.
    if (!result.images.empty()) {
        json << ",\n  \"images\": [";
        for (std::size_t i = 0; i < result.images.size(); ++i) {
            const auto& image = result.images[i];
            const u32 kind = static_cast<u32>(image.kind);
            json << (i ? "," : "") << "\n    {\"kind\": \"" << auxImageKindName(kind) << "\", \"source\": \""
                 << (image.source == AuxImageSource::Authored ? "authored" : "derived") << "\", \"name\": ";
            json << '"' << tools::jsonEscape(image.name) << '"';
            if (&image == published[kind] && !options.imageOutputs[kind].empty()) {
                json << ", \"path\": ";
                json << '"' << tools::jsonEscape(options.imageOutputs[kind]) << '"';
            }
            json << "}";
        }
        json << "\n  ]";
    }
    json << "\n}\n";
    std::cout << json.str();

    return 0;
}

} // namespace iprop
