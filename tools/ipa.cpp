#include "ipa.hpp"

#include "iprop/Code.hpp"
#include "iprop/Compositor.hpp"
#include "iprop/Constants.hpp"
#include "iprop/Consts.hpp"
#include "iprop/Format.hpp"
#include "iprop/Instruction.hpp"
#include "iprop/OpcodeSpec.hpp"
#include "iprop/Meta.hpp"
#include "iprop/Validator.hpp"

#include <algorithm>
#include <set>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace iprop {
namespace {

// ---------------------------------------------------------------------------
// .ipa text format:
//
//   ; comments
//   meta: size=64x64 origin=32,60
//   input: color skin = #d9b58c          (type: color|f32|u32)
//   output: point pupilCenter            (kind: point|rect|circle, opt. "list")
//   output: list rect colliders
//   part hair:                           (a part: meta/input/output/fn inside)
//     ...
//   end
//   part hilt instance:                  (v0.5 named instance drawn by the root)
//   part hilt.grip instance hilt:        (v0.5 named instance, child of hilt)
//   fn draw ( i32, i32, color ) -> ( ):  (types: i32|f32|color)
//     locals: i32 f32                    (optional extra locals)
//     const.i32 5
//     const.f32 2.5
//     const.color #RRGGBBAA
//     local.get 2
//     call helper
//     part.draw hair
//     part.draw hair 4                  (optional D4 transform kind, 0–7)
//     out.point pupil                   (slot names resolve to global indices)
//     poly 3                            (vertex count operand)
//     br 1                              (depth operand)
//     return
//   end
// ---------------------------------------------------------------------------

struct SourceError : std::runtime_error {
    SourceError(int line, const std::string& message)
        : std::runtime_error("line " + std::to_string(line) + ": " + message) {}
};

struct AsmInstruction {
    Opcode opcode;
    u8 aux = 0;
    OperandKind operand = OperandKind::None;
    std::string operandText;
    int line = 0;
};

struct AsmFunction {
    std::string name;
    std::vector<ValueType> params;
    std::vector<ValueType> results;
    std::vector<ValueType> locals;
    std::vector<AsmInstruction> instructions;
};

struct AsmInput {
    InputType type;
    std::string name;
    std::string defaultValue;
};

struct AsmOutput {
    OutputKind kind;
    bool isList = false;
    std::string name;
};

struct AsmPart {
    std::string name;
    bool instance = false;      // stored in the v0.5 parts section
    std::string parent;         // empty: drawn by the root
    u32 sizeX = 0, sizeY = 0;
    f32 originX = 0.f, originY = 0.f;
    std::vector<AsmInput> inputs;
    std::vector<AsmOutput> outputs;
    AsmFunction function;
};

struct Program {
    u32 sizeX = 0, sizeY = 0;
    f32 originX = 0.f, originY = 0.f;
    std::vector<AsmInput> inputs;
    std::vector<AsmOutput> outputs;
    std::vector<AsmFunction> functions;
    std::vector<AsmPart> parts;
    std::vector<TypeDescriptor> types;
    struct Collection { TypeDescriptor type; std::vector<u8> bytes; u16 count; };
    std::vector<Collection> collections;
    std::vector<Collection> samplers;
    std::vector<Collection> steppers;
    std::vector<std::vector<u8>> distributions;
    // `image` is the AuxImageKind a normal or material map output publishes.
    struct Export { TypeDescriptor type; std::string name; u32 owner; u32 image = 0; };
    std::vector<Export> resourceExports;
    std::map<std::string, u32> functionOwners;
    // Section 12 (spec §37), written when `mesh: <capability>` is present.
    struct MeshDraw { std::string region; u32 width = 0, height = 0; std::string function; std::optional<u32> blend; };
    struct MeshAsset {
        std::string path; // empty: the root
        u32 entryPosition = 0;
        std::vector<std::pair<std::string, bool>> regions; // name, optional
        std::vector<MeshDraw> draws;
    };
    std::optional<u32> meshCapability;
    std::vector<MeshAsset> meshAssets;
};

std::vector<std::string> tokens(const std::string& line) {
    std::istringstream stream(line);
    std::vector<std::string> result;
    std::string token;
    while (stream >> token) {
        result.push_back(token);
    }
    return result;
}

// Removes '(' ')' ',' ':' from a token so signatures parse as plain type
// lists.
std::string clean(const std::string& token) {
    std::string result;
    for (const char c : token) {
        if (c != '(' && c != ')' && c != ',' && c != ':') {
            result.push_back(c);
        }
    }
    return result;
}

bool parseValueType(const std::string& text, ValueType& out) {
    if (text == "layer") { out = ValueType::Layer; return true; }
    if (text == "mask") { out = ValueType::Mask; return true; }
    for (const auto type : {ValueType::Diagram2d, ValueType::Contours2d, ValueType::Regions2d,
                            ValueType::Part2d, ValueType::Parts2d}) {
        if (text == valueTypeName(type)) { out = type; return true; }
    }
    if (text.starts_with("list<") && text.ends_with(">")) {
        ValueType item;
        if (!parseValueType(text.substr(5, text.size() - 6), item) || (!item.isScalar() && !item.isDescription())) return false;
        out = ValueType::list(item);
        return true;
    }
    if (text.starts_with("sampler<") && text.ends_with(">")) {
        ValueType item;
        if (!parseValueType(text.substr(8, text.size() - 9), item) || !item.isScalar() || item == ValueType::Distribution) return false;
        out = ValueType::sampler(item);
        return true;
    }
    if (text.starts_with("stepper<") && text.ends_with(">")) {
        ValueType item;
        if (!parseValueType(text.substr(8, text.size() - 9), item) || !item.isScalar() || item == ValueType::Distribution) return false;
        out = ValueType::stepper(item);
        return true;
    }
    if (text == "i32") {
        out = ValueType::I32;
        return true;
    }
    if (text == "f32") {
        out = ValueType::F32;
        return true;
    }
    if (text == "color") {
        out = ValueType::Color;
        return true;
    }
    if (text == "vec2") {
        out = ValueType::Vec2;
        return true;
    }
    if (text == "distribution") {
        out = ValueType::Distribution;
        return true;
    }
    return false;
}

bool parseInputType(const std::string& text, InputType& out) {
    if (text == "color") {
        out = InputType::Color;
        return true;
    }
    if (text == "f32") {
        out = InputType::F32;
        return true;
    }
    if (text == "u32") {
        out = InputType::U32;
        return true;
    }
    return false;
}

bool parseOutputKind(const std::string& text, OutputKind& out) {
    if (text == "part") { out = OutputKind::Part; return true; }
    if (text == "point") {
        out = OutputKind::Point;
        return true;
    }
    if (text == "rect") {
        out = OutputKind::Rect;
        return true;
    }
    if (text == "circle") {
        out = OutputKind::Circle;
        return true;
    }
    return false;
}

bool parseSize(const std::string& text, u32& w, u32& h) {
    const auto x = text.find('x');
    if (x == std::string::npos) {
        return false;
    }
    try {
        w = static_cast<u32>(std::stoul(text.substr(0, x)));
        h = static_cast<u32>(std::stoul(text.substr(x + 1)));
    } catch (...) {
        return false;
    }
    return w > 0 && h > 0;
}

bool parseU32Text(const std::string& text, u32& out) {
    try {
        std::size_t used = 0;
        const unsigned long long value = std::stoull(text, &used, 0);
        if (used != text.size() || value > 0xFFFFFFFFull) {
            return false;
        }
        out = static_cast<u32>(value);
        return true;
    } catch (...) {
        return false;
    }
}

// Integer literal (decimal or 0x hex, optionally negative) → 32-bit pattern.
bool parseIntBits(const std::string& text, u32& bits) {
    try {
        std::size_t used = 0;
        const long long value = std::stoll(text, &used, 0);
        if (used != text.size()) {
            return false;
        }
        bits = static_cast<u32>(static_cast<unsigned long long>(value));
        return true;
    } catch (...) {
        return false;
    }
}

// Decimal literals retain ips::parseFloatBits acceptance. Assembly additionally
// admits exact raw encodings; their bits are already the binary32 value.
bool parseFloatBits(const std::string& text, u32& bits) {
    if (text.starts_with("bits:0x")) {
        if (text.size() != 15) return false;
        u32 result = 0;
        for (const char c : std::string_view(text).substr(7)) {
            const int digit = c >= '0' && c <= '9' ? c - '0' :
                c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (digit < 0) return false;
            result = (result << 4) | static_cast<u32>(digit);
        }
        bits = result;
        return true;
    }
    char* end = nullptr;
    const f32 value = std::strtof(text.c_str(), &end);
    if (end == text.c_str() || end != text.c_str() + text.size()) {
        return false;
    }
    const int kind = std::fpclassify(value);
    if (kind == FP_SUBNORMAL) return false;
    // Overflow; a spelled-out infinity (or NaN) stays valid.
    if (kind == FP_INFINITE && text.find_first_of("iI") == std::string::npos) return false;
    if (kind == FP_ZERO) {
        // Underflow to zero: a nonzero digit before the exponent.
        const std::size_t x = text.find_first_of("xX");
        const std::size_t begin = x == std::string::npos ? 0 : x + 1;
        const std::size_t exponent = text.find_first_of(x == std::string::npos ? "eE" : "pP", begin);
        const std::string_view mantissa = std::string_view(text).substr(begin, exponent - begin);
        if (mantissa.find_first_of(x == std::string::npos ? "123456789" : "123456789abcdefABCDEF") !=
            std::string_view::npos)
            return false;
    }
    std::memcpy(&bits, &value, sizeof(bits));
    return true;
}

// Preserve the legacy decimal-origin parser while accepting the lossless
// raw-bit spelling emitted for subnormal/nonfinite binary coordinates.
f32 parseOriginFloat(const std::string& text) {
    if (!text.starts_with("bits:")) return std::stof(text);
    u32 bits = 0;
    if (!parseFloatBits(text, bits)) throw std::invalid_argument("bad raw float bits");
    f32 value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

bool parseColor(const std::string& text, Color& out) {
    if ((text.size() != 7 && text.size() != 9) || text[0] != '#') {
        return false;
    }
    const int count = text.size() == 7 ? 3 : 4;
    u8 channels[4] = {0, 0, 0, 255};
    for (int i = 0; i < count; ++i) {
        const auto hex = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        const int hi = hex(text[1 + i * 2]);
        const int lo = hex(text[2 + i * 2]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        channels[i] = static_cast<u8>(hi * 16 + lo);
    }
    out = {channels[0], channels[1], channels[2], channels[3]};
    return true;
}

} // namespace

std::vector<u8> assemble(const std::string& source) {
    Program program;
    AsmPart* currentPart = nullptr;
    AsmFunction* function = nullptr;
    int lineNumber = 0;

    std::istringstream stream(source);
    std::string line;
    while (std::getline(stream, line)) {
        ++lineNumber;
        // Strip comments.
        if (const auto comment = line.find(';'); comment != std::string::npos) {
            line.resize(comment);
        }
        auto words = tokens(line);
        if (words.empty()) {
            continue;
        }

        const auto error = [&](const std::string& message) -> SourceError {
            return SourceError(lineNumber, message);
        };

        if (words[0] == "meta:") {
            if (function != nullptr) {
                throw error("meta inside a function");
            }
            for (std::size_t i = 1; i < words.size(); ++i) {
                const auto eq = words[i].find('=');
                if (eq == std::string::npos) {
                    throw error("bad meta pair '" + words[i] + "'");
                }
                const std::string key = words[i].substr(0, eq);
                const std::string value = words[i].substr(eq + 1);
                if (currentPart == nullptr) {
                    if (key == "size" && !parseSize(value, program.sizeX, program.sizeY)) {
                        throw error("bad size");
                    } else if (key == "origin") {
                        const auto comma = value.find(',');
                        if (comma == std::string::npos) {
                            throw error("bad origin");
                        }
                        try {
                            program.originX = parseOriginFloat(value.substr(0, comma));
                            program.originY = parseOriginFloat(value.substr(comma + 1));
                        } catch (...) {
                            throw error("bad origin");
                        }
                    } else if (key != "size" && key != "origin") {
                        throw error("unknown meta key '" + key + "'");
                    }
                } else {
                    if (key == "size") {
                        if (!parseSize(value, currentPart->sizeX, currentPart->sizeY)) {
                            throw error("bad size");
                        }
                    } else if (key == "origin") {
                        const auto comma = value.find(',');
                        if (comma == std::string::npos) {
                            throw error("bad origin");
                        }
                        try {
                            currentPart->originX = parseOriginFloat(value.substr(0, comma));
                            currentPart->originY = parseOriginFloat(value.substr(comma + 1));
                        } catch (...) {
                            throw error("bad origin");
                        }
                    } else {
                        throw error("unknown part meta key '" + key + "'");
                    }
                }
            }
            continue;
        }

        if (words[0] == "input:") {
            if (function != nullptr || words.size() != 5 || words[3] != "=") {
                throw error("bad input declaration (expected: input: <type> <name> = <default>)");
            }
            AsmInput input;
            if (!parseInputType(words[1], input.type)) {
                throw error("unknown input type '" + words[1] + "'");
            }
            input.name = words[2];
            input.defaultValue = words[4];
            (currentPart != nullptr ? currentPart->inputs : program.inputs).push_back(input);
            continue;
        }

        if (words[0] == "types:") {
            if (function || currentPart || words.size() < 2) throw error("bad type descriptor declaration");
            for (std::size_t i = 1; i < words.size(); ++i) {
                ValueType type;
                if (!parseValueType(words[i], type) || !type.needsDescriptor()) throw error("bad value descriptor");
                if (std::find(program.types.begin(), program.types.end(), type) != program.types.end()) throw error("duplicate type descriptor");
                program.types.push_back(type);
            }
            continue;
        }
        if (words[0] == "collection:" || words[0] == "sampler:" || words[0] == "stepper:" || words[0] == "distribution:") {
            const bool stepper = words[0] == "stepper:", sampler = words[0] == "sampler:";
            const bool description = sampler || stepper, points = words[0] == "distribution:";
            ValueType type;
            if (function || currentPart || (points ? words.size() != 2 :
                (words.size() != 3 || !parseValueType(words[1], type) || (description ? (stepper ? !type.isStepper() : !type.isSampler()) : !type.isList()))))
                throw error("bad resource constant declaration");
            const auto& text = words[points ? 1 : 2];
            const bool variable = !points && !description && type.element == ValueType::Distribution;
            const auto stride = (description || points || variable) ? 1u : type.item().isDescription() ? 2u :
                type.element == ValueType::Vec2 ? 8u : 4u;
            if (text != "-" && (text.size() % (2 * stride) || (!description && !points && !variable && text.size() / (2 * stride) > kMaxListElements)))
                throw error("bad collection size");
            std::vector<u8> bytes;
            if (text != "-") for (std::size_t i = 0; i < text.size(); i += 2) {
                const auto digit = [](char c) -> int {
                    if (c >= '0' && c <= '9') return c - '0';
                    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                    return -1;
                };
                const auto hi = digit(text[i]), lo = digit(text[i + 1]);
                if (hi < 0 || lo < 0) throw error("bad collection hex data");
                bytes.push_back(static_cast<u8>(hi * 16 + lo));
            }
            if (points) { program.distributions.push_back(std::move(bytes)); continue; }
            u16 count = description ? u16{0} : static_cast<u16>(bytes.size() / stride);
            if (variable) {
                count = 0;
                for (std::size_t at = 0; at < bytes.size();) {
                    const auto length = (bytes[at] == static_cast<u8>(DistributionFamily::Weighted) || bytes[at] == static_cast<u8>(DistributionFamily::Density)) ? 3u : 17u;
                    if (length > bytes.size() - at || count == kMaxListElements) throw error("bad distribution collection size");
                    ++count; at += length;
                }
            }
            (description ? (stepper ? program.steppers : program.samplers) : program.collections).push_back({type, std::move(bytes), count});
            continue;
        }

        if (words[0] == "export:" || words[0] == "owner:") {
            if (function || currentPart) throw error("resource ownership declarations must be global");
            const bool output = words[0] == "export:";
            if (words.size() != (output ? 4u : 3u)) throw error("bad resource ownership declaration");
            u32 owner = kRootParent;
            if (words.back() != "root" && !parseU32Text(words.back(), owner)) throw error("bad resource owner");
            if (output) {
                // An image kind's name (`normal`, `roughness`, ...) declares a
                // layer export of that image kind.
                u32 image = 0;
                for (u32 kind = 1; kind <= kAuxImageKinds; ++kind)
                    if (words[1] == auxImageKindName(kind)) image = kind;
                ValueType type = ValueType::Layer;
                if (!image && (!parseValueType(words[1], type) || (type != ValueType::Mask && type != ValueType::Layer))) {
                    std::string kinds = "resource exports must be mask, layer";
                    for (u32 kind = 1; kind <= kAuxImageKinds; ++kind)
                        kinds += std::string(kind == kAuxImageKinds ? " or " : ", ") + auxImageKindName(kind);
                    throw error(kinds);
                }
                program.resourceExports.push_back({type, words[2], owner, image});
            } else if (!program.functionOwners.emplace(words[1], owner).second) throw error("duplicate function owner");
            continue;
        }

        if (words[0] == "mesh:") {
            if (function || currentPart) throw error("mesh declarations must be global");
            u32 number = 0, width = 0, height = 0, blend = 0;
            if (words.size() == 2 && parseU32Text(words[1], number)) {
                if (program.meshCapability) throw error("duplicate mesh capability");
                program.meshCapability = number;
            } else if (words.size() == 4 && words[1] == "asset" && parseU32Text(words[3], number)) {
                if (!program.meshCapability) throw error("mesh asset before the mesh capability");
                program.meshAssets.push_back({words[2] == "-" ? std::string() : words[2], number, {}, {}});
            } else if (words.size() == 4 && words[1] == "region" && (words[3] == "required" || words[3] == "optional")) {
                if (program.meshAssets.empty()) throw error("mesh region before a mesh asset");
                program.meshAssets.back().regions.emplace_back(words[2], words[3] == "optional");
            } else if ((words.size() == 6 || (words.size() == 7 && parseU32Text(words[6], blend))) && words[1] == "draw" &&
                       parseU32Text(words[3], width) && parseU32Text(words[4], height)) {
                if (program.meshAssets.empty()) throw error("mesh draw before a mesh asset");
                // The capability line decides whether a draw record has a blend.
                if ((*program.meshCapability == kMeshRegionBlendCapability) != (words.size() == 7))
                    throw error("a mesh draw has a blend exactly under mesh capability 2");
                program.meshAssets.back().draws.push_back(
                    {words[2], width, height, words[5], words.size() == 7 ? std::optional<u32>(blend) : std::nullopt});
            } else {
                throw error("bad mesh declaration");
            }
            continue;
        }

        if (words[0] == "output:") {
            if (function != nullptr || words.size() < 3) {
                throw error("bad output declaration");
            }
            AsmOutput output;
            std::size_t at = 1;
            if (words[at] == "list") {
                output.isList = true;
                ++at;
            }
            if (at + 1 >= words.size() || !parseOutputKind(words[at], output.kind)) {
                throw error("bad output declaration");
            }
            output.name = words[at + 1];
            if (output.kind == OutputKind::Part && !output.isList) throw error("part outputs must be lists");
            (currentPart != nullptr ? currentPart->outputs : program.outputs).push_back(output);
            continue;
        }

        if (words[0] == "part") {
            const bool instance = words.size() >= 3 && clean(words[2]) == "instance";
            if ((words.size() != 2 && !(instance && words.size() <= 4)) || function != nullptr ||
                currentPart != nullptr) {
                throw error("bad part declaration");
            }
            program.parts.push_back({});
            currentPart = &program.parts.back();
            currentPart->name = clean(words[1]);
            currentPart->instance = instance;
            if (words.size() == 4) currentPart->parent = clean(words[3]);
            continue;
        }

        if (words[0] == "endfn") {
            if (function == nullptr) {
                throw error("endfn without an open function");
            }
            function = nullptr;
            continue;
        }
        if (words[0] == "endpart") {
            if (function != nullptr) {
                throw error("endpart inside a function");
            }
            if (currentPart == nullptr) {
                throw error("endpart without an open part");
            }
            currentPart = nullptr;
            continue;
        }

        if (words[0] == "fn") {
            if (function != nullptr) {
                throw error("nested function");
            }
            // fn name ( types ) -> ( types )
            AsmFunction parsed;
            parsed.name = words[1];
            // Signature tokens have punctuation stripped; empty tokens from
            // the parens are dropped.
            std::vector<std::string> sig;
            for (std::size_t i = 2; i < words.size(); ++i) {
                const std::string cleaned = clean(words[i]);
                if (!cleaned.empty()) {
                    sig.push_back(cleaned);
                }
            }
            const auto arrow = std::find(sig.begin(), sig.end(), "->");
            if (arrow == sig.end()) {
                throw error("missing -> in signature");
            }
            for (auto it = sig.begin(); it != arrow; ++it) {
                ValueType type;
                if (!parseValueType(*it, type)) {
                    throw error("unknown type '" + *it + "'");
                }
                parsed.params.push_back(type);
            }
            for (auto it = arrow + 1; it != sig.end(); ++it) {
                ValueType type;
                if (!parseValueType(*it, type)) {
                    throw error("unknown type '" + *it + "'");
                }
                parsed.results.push_back(type);
            }
            if (currentPart != nullptr) {
                currentPart->function = std::move(parsed);
                function = &currentPart->function;
            } else {
                program.functions.push_back(std::move(parsed));
                function = &program.functions.back();
            }
            continue;
        }

        if (words[0] == "locals:") {
            if (function == nullptr) {
                throw error("locals outside a function");
            }
            for (std::size_t i = 1; i < words.size(); ++i) {
                ValueType type;
                if (!parseValueType(words[i], type)) {
                    throw error("unknown local type '" + words[i] + "'");
                }
                function->locals.push_back(type);
            }
            continue;
        }

        // Otherwise: an instruction.
        if (function == nullptr) {
            throw error("instruction outside a function: '" + words[0] + "'");
        }
        const OpcodeSpec* def = findOpcode(words[0]);
        if (def == nullptr) {
            throw error("unknown instruction '" + words[0] + "'");
        }
        AsmInstruction instruction;
        instruction.opcode = def->opcode;
        instruction.operand = def->operand;
        instruction.line = lineNumber;
        if (instruction.opcode == Opcode::PartDraw && words.size() == 3) {
            u32 kind = 0;
            if (!parseU32Text(words[2], kind) || kind > 7) {
                throw error("part transform kind must be 0 through 7");
            }
            instruction.aux = static_cast<u8>(kind);
            words.pop_back();
        }
        if (instruction.opcode == Opcode::LayerBegin && words.size() == 3) {
            u32 mode = 0;
            if (!parseU32Text(words[2], mode) || mode > kDirectionLayerMode)
                throw error("layer mode must be 0 (inherited), 1 (legacy), 2 (source_over) or 3 (direction)");
            instruction.aux = static_cast<u8>(mode);
            words.pop_back();
        }
        if (instruction.opcode == Opcode::SurfaceNormal && words.size() == 2) {
            u32 receiver = 0;
            if (!parseU32Text(words[1], receiver) || receiver > 1)
                throw error("surface.normal receiver must be 0 (layer) or 1 (mask)");
            instruction.aux = static_cast<u8>(receiver);
            words.pop_back();
        }
        if (def->operand != OperandKind::None && def->operand != OperandKind::Zero) {
            if (words.size() != 2) {
                throw error("instruction '" + words[0] + "' expects one operand");
            }
            instruction.operandText = words[1];
        } else if (words.size() != 1) {
            throw error("instruction '" + words[0] + "' takes no operand");
        }
        function->instructions.push_back(std::move(instruction));
    }

    if (function != nullptr || currentPart != nullptr) {
        throw SourceError(lineNumber, "unclosed function or part");
    }
    if (program.functions.empty()) {
        throw SourceError(0, "no draw function");
    }
    {
        const bool hasDraw = std::any_of(program.functions.begin(), program.functions.end(),
                                         [](const AsmFunction& fn) { return fn.name == "draw"; });
        if (!hasDraw) {
            throw SourceError(0, "no function named 'draw'");
        }
    }
    if (program.sizeX == 0 || program.sizeY == 0) {
        throw SourceError(0, "missing meta size");
    }

    // ---- Constant pools: dedupe strings, ints, floats, colours ----
    std::vector<std::string> strings;
    std::map<std::string, u32> stringIndex;
    const auto addString = [&](const std::string& text) -> u32 {
        const auto found = stringIndex.find(text);
        if (found != stringIndex.end()) {
            return found->second;
        }
        const u32 index = static_cast<u32>(strings.size());
        strings.push_back(text);
        stringIndex[text] = index;
        return index;
    };

    std::vector<u32> intBits;
    std::map<u32, u32> intIndex;
    const auto addInt = [&](u32 bits) -> u32 {
        const auto found = intIndex.find(bits);
        if (found != intIndex.end()) {
            return found->second;
        }
        const u32 index = static_cast<u32>(intBits.size());
        intBits.push_back(bits);
        intIndex[bits] = index;
        return index;
    };
    std::vector<u32> floatBits;
    std::map<u32, u32> floatIndex;
    const auto addFloat = [&](u32 bits) -> u32 {
        const auto found = floatIndex.find(bits);
        if (found != floatIndex.end()) {
            return found->second;
        }
        const u32 index = static_cast<u32>(floatBits.size());
        floatBits.push_back(bits);
        floatIndex[bits] = index;
        return index;
    };
    std::vector<Color> colors;
    std::map<std::array<u8, 4>, u32> colorIndex;
    const auto addColor = [&](const Color& color) -> u32 {
        const std::array<u8, 4> key = {color.r, color.g, color.b, color.a};
        const auto found = colorIndex.find(key);
        if (found != colorIndex.end()) {
            return found->second;
        }
        const u32 index = static_cast<u32>(colors.size());
        colors.push_back(color);
        colorIndex[key] = index;
        return index;
    };

    // Names that must exist in the string pool: function names, input names,
    // output names.
    for (const auto& fn : program.functions) {
        addString(fn.name);
    }
    std::map<std::string, u32> partIndex;
    for (std::size_t i = 0; i < program.parts.size(); ++i) {
        partIndex[program.parts[i].name] = static_cast<u32>(i);
        addString(program.parts[i].function.name);
    }

    // Global slot numbering (spec §4.3): root outputs first, then parts.
    std::map<std::string, u32> slotIndex;
    std::size_t slotCount = 0;
    for (const auto& output : program.outputs) {
        slotIndex[output.name] = static_cast<u32>(slotCount++);
        addString(output.name);
    }
    // Part slots are also reachable as `part.output`; a bare part slot name
    // resolves only when no root or other part slot shares it.
    std::set<std::string> ambiguous;
    for (const auto& part : program.parts) {
        for (const auto& output : part.outputs) {
            const auto slot = static_cast<u32>(slotCount++);
            const auto existing = slotIndex.find(output.name);
            if (existing == slotIndex.end()) slotIndex.emplace(output.name, slot);
            else if (existing->second >= program.outputs.size()) ambiguous.insert(output.name);
            slotIndex[part.name + "." + output.name] = slot;
            addString(output.name);
        }
    }
    for (const auto& name : ambiguous) slotIndex.erase(name);
    for (const auto& output : program.resourceExports) addString(output.name);
    for (const auto& asset : program.meshAssets) {
        addString(asset.path);
        for (const auto& region : asset.regions) addString(region.first);
        for (const auto& draw : asset.draws) addString(draw.region);
    }
    // Named instances (v0.5 parts section): all or none, parents first.
    const bool instances = !program.parts.empty() && program.parts.front().instance;
    std::map<std::string, u32> instanceIndex;
    for (std::size_t i = 0; i < program.parts.size(); ++i) {
        const auto& part = program.parts[i];
        if (part.instance != instances) throw SourceError(0, "either every part or none is an instance");
        if (!instances) continue;
        if (!part.parent.empty() && !instanceIndex.contains(part.parent))
            throw SourceError(0, "part instance '" + part.name + "' names an unknown or later parent");
        instanceIndex.emplace(part.name, static_cast<u32>(i));
        addString(part.name);
    }
    for (const auto& input : program.inputs) {
        addString(input.name);
    }
    for (const auto& part : program.parts) {
        for (const auto& input : part.inputs) {
            addString(input.name);
        }
    }

    // ---- Emit ----
    Writer meta;
    meta.writeU32(program.sizeX);
    meta.writeU32(program.sizeY);
    meta.writeF32(program.originX);
    meta.writeF32(program.originY);
    meta.writeU64(0); // reserved
    meta.writeU16(0); // no emission in the assembler v1
    for (int i = 0; i < 6; ++i) {
        meta.writeU8(0);
    }
    meta.writeU16(static_cast<u16>(program.inputs.size()));
    for (const auto& input : program.inputs) {
        meta.writeU8(static_cast<u8>(input.type));
        meta.writeU32(stringIndex[input.name]);
        switch (input.type) {
        case InputType::Color: {
            Color color;
            if (!parseColor(input.defaultValue, color)) {
                throw SourceError(0, "bad colour default for input '" + input.name + "'");
            }
            meta.writeColor(color);
            break;
        }
        case InputType::F32: {
            u32 bits = 0;
            if (!parseFloatBits(input.defaultValue, bits)) {
                throw SourceError(0, "bad f32 default for input '" + input.name + "'");
            }
            meta.writeU32(bits);
            break;
        }
        case InputType::U32: {
            u32 value = 0;
            if (!parseU32Text(input.defaultValue, value)) {
                throw SourceError(0, "bad u32 default for input '" + input.name + "'");
            }
            meta.writeU32(value);
            break;
        }
        }
    }
    meta.writeU16(static_cast<u16>(program.outputs.size()));
    for (const auto& output : program.outputs) {
        meta.writeU8(static_cast<u8>(output.kind));
        meta.writeU8(output.isList ? 1 : 0);
        meta.writeU8(0);
        meta.writeU8(0);
        meta.writeU32(stringIndex[output.name]);
    }

    // Resolve an instruction operand to a u16 index.
    std::map<std::string, u32> functionIndex; // populated once `ordered` exists
    const auto resolve = [&](const AsmInstruction& instruction) -> u16 {
        switch (instruction.operand) {
        case OperandKind::None:
        case OperandKind::Zero: return 0;
        case OperandKind::IntConst: {
            u32 bits = 0;
            if (!parseIntBits(instruction.operandText, bits)) {
                throw SourceError(instruction.line, "bad integer literal");
            }
            return static_cast<u16>(addInt(bits));
        }
        case OperandKind::FloatConst: {
            u32 bits = 0;
            if (!parseFloatBits(instruction.operandText, bits)) {
                throw SourceError(instruction.line, "bad float literal");
            }
            return static_cast<u16>(addFloat(bits));
        }
        case OperandKind::ColorConst: {
            Color color;
            if (!parseColor(instruction.operandText, color)) {
                throw SourceError(instruction.line, "bad colour literal");
            }
            return static_cast<u16>(addColor(color));
        }
        case OperandKind::Local:
        case OperandKind::TypeDescriptor:
        case OperandKind::ListConst:
        case OperandKind::SamplerConst:
        case OperandKind::StepperConst:
        case OperandKind::DistributionConst:
        case OperandKind::ResourceExport:
        case OperandKind::Immediate:
        case OperandKind::Depth:
        case OperandKind::Count: {
            u32 value = 0;
            if (!parseU32Text(instruction.operandText, value) || value > 65535) {
                throw SourceError(instruction.line, "bad index operand");
            }
            return static_cast<u16>(value);
        }
        case OperandKind::Name: {
            const auto& name = instruction.operandText;
            if (instruction.opcode == Opcode::Call) {
                const auto found = functionIndex.find(name);
                if (found == functionIndex.end()) {
                    throw SourceError(instruction.line, "unknown function '" + name + "'");
                }
                return static_cast<u16>(found->second);
            }
            if (instruction.opcode == Opcode::PartDraw) {
                const auto found = partIndex.find(name);
                if (found == partIndex.end()) {
                    throw SourceError(instruction.line, "unknown part '" + name + "'");
                }
                return static_cast<u16>(found->second);
            }
            const auto found = slotIndex.find(name);
            if (found == slotIndex.end()) {
                throw SourceError(instruction.line, "unknown output slot '" + name + "'");
            }
            return static_cast<u16>(found->second);
        }
        }
        return 0;
    };

    // Functions in index order: draw first, then the remaining root
    // functions, then the part functions (spec §6.1: function 0 is draw).
    std::vector<const AsmFunction*> ordered;
    for (const auto& fn : program.functions) {
        if (fn.name == "draw") {
            ordered.push_back(&fn);
        }
    }
    for (const auto& fn : program.functions) {
        if (fn.name != "draw") {
            ordered.push_back(&fn);
        }
    }
    for (const auto& part : program.parts) {
        ordered.push_back(&part.function);
    }
    for (std::size_t i = 0; i < ordered.size(); ++i) {
        functionIndex[ordered[i]->name] = static_cast<u32>(i);
    }

    const auto addType = [&](ValueType type) {
        if (!type.needsDescriptor()) return;
        if (type.isList() && type.item().isDescription() &&
            std::find(program.types.begin(), program.types.end(), type.item()) == program.types.end()) program.types.push_back(type.item());
        if (std::find(program.types.begin(), program.types.end(), type) == program.types.end()) program.types.push_back(type);
    };
    for (const auto* fn : ordered) for (const auto* slots : {&fn->params, &fn->results, &fn->locals})
        for (const auto type : *slots) addType(type);
    for (const auto& collection : program.collections) addType(collection.type);
    for (const auto& sampler : program.samplers) addType(sampler.type);
    for (const auto& stepper : program.steppers) addType(stepper.type);
    for (const auto& output : program.resourceExports) addType(output.type);
    Writer descriptors;
    if (!program.types.empty()) {
        writeTypeDescriptors(descriptors, program.types);
    }
    Writer collections;
    Writer samplers;
    Writer steppers;
    Writer distributions;
    if (!program.distributions.empty()) {
        if (program.distributions.size() > kMaxConstPoolEntries) throw SourceError(0, "too many distribution constants");
        distributions.writeU32(static_cast<u32>(program.distributions.size()));
        for (const auto& bytes : program.distributions) distributions.writeBytes(bytes);
    }
    if (!program.collections.empty()) {
        if (program.collections.size() > kMaxConstPoolEntries) throw SourceError(0, "too many collections");
        collections.writeU32(static_cast<u32>(program.collections.size()));
        for (const auto& collection : program.collections) {
            const auto found = std::find(program.types.begin(), program.types.end(), collection.type);
            collections.writeU16(static_cast<u16>(found - program.types.begin()));
            collections.writeU16(collection.count); collections.writeBytes(collection.bytes);
        }
    }
    if (!program.samplers.empty()) {
        if (program.samplers.size() > kMaxConstPoolEntries) throw SourceError(0, "too many sampler constants");
        samplers.writeU32(static_cast<u32>(program.samplers.size()));
        for (const auto& sampler : program.samplers) {
            const auto found = std::find(program.types.begin(), program.types.end(), sampler.type);
            samplers.writeU16(static_cast<u16>(found - program.types.begin())); samplers.writeBytes(sampler.bytes);
        }
    }
    if (!program.steppers.empty()) {
        if (program.steppers.size() > kMaxConstPoolEntries) throw SourceError(0, "too many stepper constants");
        steppers.writeU32(static_cast<u32>(program.steppers.size()));
        for (const auto& stepper : program.steppers) {
            const auto found = std::find(program.types.begin(), program.types.end(), stepper.type);
            steppers.writeU16(static_cast<u16>(found - program.types.begin())); steppers.writeBytes(stepper.bytes);
        }
    }

    // Resolve every operand first: the const pools must be complete when
    // the const section is written.
    std::vector<std::vector<u16>> operands(ordered.size());
    for (std::size_t i = 0; i < ordered.size(); ++i) {
        for (const auto& instruction : ordered[i]->instructions) {
            operands[i].push_back(resolve(instruction));
        }
    }

    Writer consts;
    consts.writeU32(static_cast<u32>(strings.size()));
    for (const auto& text : strings) {
        consts.writeU32(static_cast<u32>(text.size()));
        consts.writeBytes({reinterpret_cast<const u8*>(text.data()), text.size()});
    }
    consts.writeU32(static_cast<u32>(intBits.size()));
    for (const u32 bits : intBits) {
        consts.writeU32(bits);
    }
    consts.writeU32(static_cast<u32>(floatBits.size()));
    for (const u32 bits : floatBits) {
        consts.writeU32(bits);
    }
    consts.writeU32(static_cast<u32>(colors.size()));
    for (const Color& color : colors) {
        consts.writeColor(color);
    }


    // Function table + streams.
    Writer table;
    Writer streams;
    const u32 functionCount = static_cast<u32>(ordered.size());
    for (std::size_t i = 0; i < ordered.size(); ++i) {
        const AsmFunction& fn = *ordered[i];
        constexpr auto maxStreamSize = std::numeric_limits<u32>::max();
        if (fn.instructions.size() > maxStreamSize / 4 ||
            streams.size() > maxStreamSize - fn.instructions.size() * 4) {
            throw SourceError(0, "instruction streams exceed u32 size limit");
        }
        table.writeU32(stringIndex.at(fn.name));
        table.writeU32(static_cast<u32>(streams.size()));
        table.writeU32(static_cast<u32>(fn.instructions.size()) * 4);
        table.writeU16(static_cast<u16>(fn.params.size()));
        for (const ValueType type : fn.params) {
            writeTypeReference(table, type, program.types);
        }
        table.writeU16(static_cast<u16>(fn.results.size()));
        for (const ValueType type : fn.results) {
            writeTypeReference(table, type, program.types);
        }
        table.writeU16(static_cast<u16>(fn.locals.size()));
        for (const ValueType type : fn.locals) {
            writeTypeReference(table, type, program.types);
        }
        for (std::size_t j = 0; j < fn.instructions.size(); ++j) {
            streams.writeU8(static_cast<u8>(fn.instructions[j].opcode));
            streams.writeU8(fn.instructions[j].aux);
            streams.writeU16(operands[i][j]);
        }
    }

    Writer code;
    code.writeU32(functionCount);
    code.writeBytes(table.data());
    code.writeBytes(streams.data());
    code.writeU32(static_cast<u32>(program.parts.size()));
    // Recompute part function indices: root functions first.
    for (std::size_t i = 0; i < program.parts.size(); ++i) {
        const u32 partFunctionIndex =
            static_cast<u32>(program.functions.size() + i);
        code.writeU32(partFunctionIndex);
        const AsmPart& part = program.parts[i];
        code.writeU32(part.sizeX);
        code.writeU32(part.sizeY);
        code.writeF32(part.originX);
        code.writeF32(part.originY);
        code.writeU16(static_cast<u16>(part.inputs.size()));
        for (const auto& input : part.inputs) {
            code.writeU8(static_cast<u8>(input.type));
            code.writeU32(stringIndex[input.name]);
            switch (input.type) {
            case InputType::Color: {
                Color color;
                if (!parseColor(input.defaultValue, color)) {
                    throw SourceError(0, "bad colour default for part input '" + input.name + "'");
                }
                code.writeColor(color);
                break;
            }
            case InputType::F32: {
                u32 bits = 0;
                if (!parseFloatBits(input.defaultValue, bits)) {
                    throw SourceError(0, "bad f32 default for part input '" + input.name + "'");
                }
                code.writeU32(bits);
                break;
            }
            case InputType::U32: {
                u32 value = 0;
                if (!parseU32Text(input.defaultValue, value)) {
                    throw SourceError(0, "bad u32 default for part input '" + input.name + "'");
                }
                code.writeU32(value);
                break;
            }
            }
        }
        code.writeU16(static_cast<u16>(part.outputs.size()));
        for (const auto& output : part.outputs) {
            code.writeU8(static_cast<u8>(output.kind));
            code.writeU8(output.isList ? 1 : 0);
            code.writeU8(0);
            code.writeU8(0);
            code.writeU32(stringIndex[output.name]);
        }
    }

    Writer partInstances;
    if (instances) {
        partInstances.writeU32(static_cast<u32>(program.parts.size()));
        for (const auto& part : program.parts) {
            partInstances.writeU32(stringIndex[part.name]);
            partInstances.writeU32(part.parent.empty() ? kRootParent : instanceIndex.at(part.parent));
        }
    }

    Writer exports;
    const auto containsPart = [](const auto& outputs) {
        return std::any_of(outputs.begin(), outputs.end(), [](const auto& output) { return output.kind == OutputKind::Part; });
    };
    bool partOutputs = containsPart(program.outputs);
    for (const auto& part : program.parts) partOutputs = partOutputs || containsPart(part.outputs);
    if (!program.resourceExports.empty() || !program.functionOwners.empty() || partOutputs) {
        if (program.resourceExports.size() > kMaxConstPoolEntries) throw SourceError(0, "too many resource exports");
        exports.writeU32(static_cast<u32>(program.resourceExports.size()));
        for (const auto& output : program.resourceExports) {
            exports.writeU32(output.owner); exports.writeU32(stringIndex.at(output.name));
            const auto type = std::find(program.types.begin(), program.types.end(), output.type);
            exports.writeU16(static_cast<u16>(type - program.types.begin()));
            exports.writeU16(static_cast<u16>(output.image)); // image kind, 0 for none
        }
        for (const auto& [name, owner] : program.functionOwners) {
            (void)owner;
            if (!functionIndex.contains(name)) throw SourceError(0, "unknown function owner declaration");
        }
        exports.writeU32(static_cast<u32>(ordered.size()));
        for (const auto* fn : ordered) {
            u32 owner = kRootParent;
            for (u32 p = 0; p < program.parts.size(); ++p)
                if (fn == &program.parts[p].function) owner = p;
            if (const auto found = program.functionOwners.find(fn->name); found != program.functionOwners.end()) owner = found->second;
            exports.writeU32(owner);
        }
    }

    Writer mesh;
    if (program.meshCapability) {
        mesh.writeU32(*program.meshCapability);
        mesh.writeU32(static_cast<u32>(program.meshAssets.size()));
        for (const auto& asset : program.meshAssets) {
            mesh.writeU32(stringIndex.at(asset.path));
            mesh.writeU32(static_cast<u32>(asset.regions.size()));
            mesh.writeU32(static_cast<u32>(asset.draws.size()));
            mesh.writeU32(asset.entryPosition);
            for (const auto& [name, optional] : asset.regions) {
                mesh.writeU32(stringIndex.at(name));
                mesh.writeU32(optional ? 1u : 0u);
            }
            for (const auto& draw : asset.draws) {
                const auto found = functionIndex.find(draw.function);
                if (found == functionIndex.end()) throw SourceError(0, "mesh draw names unknown function '" + draw.function + "'");
                mesh.writeU32(stringIndex.at(draw.region));
                mesh.writeU32(draw.width);
                mesh.writeU32(draw.height);
                mesh.writeU32(found->second);
                if (draw.blend) mesh.writeU32(*draw.blend);
            }
        }
    }

    // ---- Assemble the file ----
    Writer file;
    for (const u8 magic : kMagic) {
        file.writeU8(magic);
    }
    const u32 sections = (instances ? 4u : 3u) + (descriptors.size() ? 1u : 0u) +
        (collections.size() ? 1u : 0u) + (samplers.size() ? 1u : 0u) + (steppers.size() ? 1u : 0u) + (distributions.size() ? 1u : 0u) + (exports.size() ? 1u : 0u) +
        (mesh.size() ? 1u : 0u);
    file.writeU32(0); // reserved
    file.writeU32(0);
    file.writeU32(sections);
    file.writeU32(0);
    u32 offset = kHeaderSize + sections * 12;
    const auto section = [&](u32 id, const std::vector<u8>& bytes) {
        file.writeU32(id);
        file.writeU32(offset);
        file.writeU32(static_cast<u32>(bytes.size()));
        offset += static_cast<u32>(bytes.size());
    };
    section(1, meta.data());
    section(2, consts.data());
    section(3, code.data());
    if (instances) section(5, partInstances.data());
    if (descriptors.size()) section(6, descriptors.data());
    if (collections.size()) section(7, collections.data());
    if (samplers.size()) section(8, samplers.data());
    if (distributions.size()) section(9, distributions.data());
    if (exports.size()) section(10, exports.data());
    if (steppers.size()) section(11, steppers.data());
    if (mesh.size()) section(12, mesh.data());
    file.writeBytes(meta.data());
    file.writeBytes(consts.data());
    file.writeBytes(code.data());
    if (instances) file.writeBytes(partInstances.data());
    file.writeBytes(descriptors.data()); file.writeBytes(collections.data()); file.writeBytes(samplers.data()); file.writeBytes(distributions.data());
    file.writeBytes(exports.data()); file.writeBytes(steppers.data()); file.writeBytes(mesh.data());

    const auto bytes = file.data();

    // Dogfood: the assembled file must pass the runtime validator.
    try {
        const auto loaded = loadFile(bytes);
        validate(loaded);
    } catch (const FormatError& error) {
        throw SourceError(0, std::string("assembled program failed validation at byte ") +
                                 std::to_string(error.offset) + ": " + error.what());
    }
    return bytes;
}

int ipaMain(int argc, char* argv[]) {
    std::string input;
    std::string output;
    bool help = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            help = true;
        } else if (arg == "-o" || arg == "--output") {
            if (i + 1 >= argc) {
                std::cerr << "ipa: missing value for " << arg << "\n";
                return 1;
            }
            output = argv[++i];
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "ipa: unknown option '" << arg << "'\n";
            return 1;
        } else if (input.empty()) {
            input = arg;
        } else {
            std::cerr << "ipa: multiple input files\n";
            return 1;
        }
    }
    if (help) {
        std::cout << "ipa - assemble .ipa text into .iprop binary\n\n"
                  << "Usage: ipa <file.ipa> -o <out.iprop>\n";
        return 0;
    }
    if (input.empty()) {
        std::cerr << "ipa: no input file\n";
        return 1;
    }
    if (output.empty()) {
        output = input.substr(0, input.rfind('.')) + ".iprop";
    }

    std::ifstream stream(input);
    if (!stream) {
        std::cerr << "ipa: cannot open '" << input << "'\n";
        return 1;
    }
    std::string source((std::istreambuf_iterator<char>(stream)), {});
    try {
        const auto bytes = assemble(source);
        std::ofstream out(output, std::ios::binary);
        if (!out) {
            std::cerr << "ipa: cannot write '" << output << "'\n";
            return 1;
        }
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    } catch (const std::exception& error) {
        std::cerr << "ipa: " << error.what() << "\n";
        return 1;
    }
    std::cout << "assembled " << input << " -> " << output << "\n";
    return 0;
}

} // namespace iprop
