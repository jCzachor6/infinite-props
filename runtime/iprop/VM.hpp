#pragma once

#include "iprop/Canvas.hpp"
#include "iprop/MeshMap.hpp"
#include "iprop/NormalMap.hpp"
#include "iprop/Outputs.hpp"
#include "iprop/PartOutput.hpp"
#include "iprop/Validator.hpp"
#include "iprop/Value.hpp"
#include "iprop/ExecutionLimits.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace iprop {

// Host-supplied uniform override (spec §5.4).
struct UniformValue {
    InputType type = InputType::Color;
    Color color{};
    f32 f = 0.f;
    u32 u = 0;
};

// One named output slot as delivered to the host (spec §5.4: "the name is
// the contract"). Singular slots hold at most one value; list slots hold
// every appended value in program order.
struct NamedOutput {
    std::string name;
    OutputKind kind = OutputKind::Point;
    bool isList = false;
    std::vector<OutputPoint> points;
    std::vector<OutputRect> rects;
    std::vector<OutputCircle> circles;
    std::shared_ptr<const PartOutputData> parts;
    std::span<const OutputPart> partSnapshots() const {
        return parts ? std::span<const OutputPart>(parts->records.data(), parts->records.size()) : std::span<const OutputPart>{};
    }
};

// The generation result (spec §8.1/§5.4): the image plus every declared
// structured output, in global slot order (root outputs first, then parts,
// spec §4.3).
struct GenerationResult {
    Canvas image;
    std::vector<NamedOutput> outputs;
    // Images published beside the main one, in publication order (spec normal
    // maps v1.1). Empty unless the program or the host request produced one.
    std::vector<AuxImage> images;

    const NamedOutput* find(std::string_view name) const;
};

// Host invocation inputs (spec §8.1). sizeX/sizeY = 0 means "use meta size".
struct GenerationInputs {
    u32 seed = 0;
    u32 sizeX = 0;
    u32 sizeY = 0;
    std::map<std::string, UniformValue> uniforms;
    ExecutionLimits limits{};
    // The host mesh of a program whose root declares `input mesh` (spec §37).
    // The canvas is the atlas its global UVs address. Read only while the VM
    // is constructed; null supplies no region.
    const mesh::Input* mesh = nullptr;
};

// Host-argument checks of spec §8.1, for the requested canvas size;
// then the target canvas (zero dimensions select the meta size). Shared by the
// VM constructor, which keeps its legacy Trap, and strict C entries, which
// reject before VM setup. Returns ErrorReason::None; never allocates or throws.
ErrorReason checkGenerationArguments(const AssetMeta& meta, u32 sizeX, u32 sizeY) noexcept;

struct DrawStep;

// The VM executes a LoadedFile. The caller MUST have run validate() first
// (spec §14: validation completes before execution); the VM does not
// re-validate. Execution raises Trap (a FormatError) with located messages on
// runtime violations; only the host's cancellation stops it otherwise.
class VM {
public:
    // Root uniforms come from `inputs.uniforms`, looked up by declared name.
    VM(const LoadedFile& file, const GenerationInputs& inputs);
    // Root uniforms already resolved by root-input ID: exactly one value per
    // root declaration, in declaration order, each with its declared binary
    // type (for example a validated C parameter set). No name is looked up;
    // `inputs.uniforms` must be empty. A mismatch is a caller bug and throws
    // std::logic_error after the host-argument checks.
    VM(const LoadedFile& file, const GenerationInputs& inputs, std::span<const UniformValue> rootValues);
    ~VM();

    VM(VM&&) noexcept;
    VM& operator=(VM&&) noexcept;

    VM(const VM&) = delete;
    VM& operator=(const VM&) = delete;

    // Asks for a normal image derived from the finished one when the program
    // publishes none (spec normal maps v1.1). Call before run(). Throws a Trap
    // with InvalidArgument at the Arguments stage for parameters out of range.
    void deriveNormal(const DerivedNormalRequest& request);

    // Executes the entry function. Throws Trap on runtime errors.
    void run();

    const Canvas& canvas() const;
    // Shared through final host packing, which polls the same cancellation.
    // Retaining this owner does not retain VM data.
    std::shared_ptr<detail::WorkMeter> workMeter() const;

    // Tooling hook: the entry frame's operand stack as it was when run()
    // finished (empty for a validated draw, which has no results). Useful
    // for debuggers and the IDE inspector; not part of the generation
    // contract.
    const std::vector<Value>& debugStack() const;

    // The generation result (spec §5.4/§8.1): the canvas plus every
    // declared structured output, named, in global slot order. Call after
    // run().
    GenerationResult result() const;

    // Consumes the successful generation once, moving its canvas, names and
    // output payloads. Throws std::logic_error before a successful run or
    // after consumption. If allocating the output table fails, the VM remains
    // intact and this call can be retried. After success, run(), canvas() and
    // result() reject further access; debugStack remains available.
    GenerationResult takeResult();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;

    void setup(const LoadedFile& file, const GenerationInputs& inputs,
               const std::span<const UniformValue>* rootValues);
    void planDraws(const LoadedFile& file, const GenerationInputs& inputs, u32 targetW, u32 targetH);
    void drainFrames();
    void runRegionalDraw(const DrawStep& step);
};

} // namespace iprop
