#include "iprop/VM.hpp"

#include "iprop/VmInternals.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace iprop {
namespace {

// Every frame starts each declared local with the same typed zero value.
Value zeroValue(ValueType type) {
    switch (type.kind) {
    case ValueType::I32: return Value(i32{0});
    case ValueType::F32: return Value(f32{0.f});
    case ValueType::Color: return Value(Color{});
    case ValueType::Vec2: return Value(Vec2{});
    case ValueType::Distribution: return Value(Distribution{});
    case ValueType::List: return Value(ListValue{type, {}});
    case ValueType::Sampler: return Value(SamplerValue{type, {}});
    case ValueType::Stepper: return Value(StepperValue{type, {}});
    case ValueType::Layer: return Value(LayerValue{});
    case ValueType::Mask: return Value(MaskValue{});
    case ValueType::Diagram2d: return Value(Diagram2dValue{});
    case ValueType::Contours2d: return Value(Contours2dValue{});
    case ValueType::Regions2d: return Value(Regions2dValue{});
    case ValueType::Part2d: return Value(Part2dValue{});
    case ValueType::Parts2d: return Value(Parts2dValue{});
    default: break;
    }
    return Value(i32{0});
}

} // namespace

namespace detail {

namespace {
using Step = bool (*)(Execution&, Instruction);
// Each group decides from the opcode alone and returns false before touching
// any state for opcodes it does not own.
constexpr Step kSteps[] = {stepCore, stepStack, stepControl, stepArithmetic, stepVector, stepSdf,
    stepColor, stepCurves, stepSeeded, stepCanvas, stepOutputs, stepParts, stepCollections,
    stepSamplers, stepSteppers, stepPointDistributions, stepSurfaces, stepMasks, stepBlur,
    stepResourceExports, stepVoronoi, stepContours, stepRegions, stepDynamicParts, stepNormalMap};
// The owning group per opcode, found by the first execution and then reused,
// so every later instruction costs one indexed call. Every thread computes the
// same immutable pointer; reserved opcodes never get an entry.
std::array<std::atomic<Step>, 256> handlers{};
} // namespace

bool dispatch(Execution& ex, Instruction ins) {
    auto& handler = handlers[static_cast<u8>(ins.opcode)];
    if (const auto step = handler.load(std::memory_order_relaxed)) return step(ex, ins);
    for (const auto step : kSteps) {
        if (step(ex, ins)) {
            handler.store(step, std::memory_order_relaxed);
            return true;
        }
    }
    return false;
}

namespace {
// The interpreter loop's dispatch. The inline groups come first, selected by
// opcode range; a group returns false before touching any state for an
// opcode it does not own, and those fall through to the table.
IPROP_ALWAYS_INLINE bool step(Execution& ex, Instruction ins) {
    const Opcode op = ins.opcode;
    if (op >= Opcode::ConstI32 && op <= Opcode::Dup) {
        if (stepStack(ex, ins)) return true;
    } else if (op >= Opcode::I32Add && op <= Opcode::F32Atan2) {
        if (stepArithmetic(ex, ins)) return true;
    } else if (op <= Opcode::BrIf) {
        if (stepControl(ex, ins)) return true;
    }
    return dispatch(ex, ins);
}
} // namespace

// Frame-lifecycle instructions: nop, call, return (spec §9.1).
bool stepCore(Execution& ex, Instruction ins) {
    switch (ins.opcode) {
    case Opcode::Nop:
        ++ex.frame().ip;
        return true;
    case Opcode::Call:
        ++ex.frame().ip; // the caller resumes after the call instruction
        ex.callFunction(ins.operand);
        return true;
    case Opcode::Return:
        ex.leaveFrame();
        return true;
    default:
        return false;
    }
}

void Execution::stackUnderflow() const { trap("stack underflow", ErrorReason::StackUnderflow); }
void Execution::stackLimit() const { trap("operand stack depth exceeds limit", ErrorReason::StackLimit); }
void Execution::stackType(const char* mismatch) const { trap(mismatch, ErrorReason::StackType); }

void WorkMeter::poll() const {
    if ((limits_.cancellation && limits_.cancellation->cancelled()) ||
        (limits_.cancelled && limits_.cancelled(limits_.context)))
        throw Trap("generation cancelled", ErrorReason::Cancelled, stage, location);
}

Frame Execution::spareFrame() {
    // Room to keep this frame's storage when it returns: leaveFrame must
    // not allocate.
    if (spareFrames.capacity() <= frames.size()) spareFrames.reserve(std::max<std::size_t>(8, frames.size() * 2));
    if (spareFrames.empty()) return {};
    Frame frame = std::move(spareFrames.back());
    spareFrames.pop_back();
    frame.functionIndex = 0;
    frame.stream = 0;
    frame.initialSeed = 0;
    frame.ip = 0;
    frame.shareStream = false;
    frame.isPart = false;
    frame.lastPart = kNoPartIndex;
    return frame;
}

void Execution::popArguments(Frame& next, const Function& callee) {
    auto& locals = next.locals;
    locals.reserve(callee.params.size() + callee.locals.size());
    // Pop parameters in reverse: the last parameter is on top.
    initializeWork(locals, callee.params.size(), Value{}, *workMeter);
    auto& stack = frames.back().stack;
    for (std::size_t p = callee.params.size(); p > 0; --p) {
        work();
        if (stack.empty()) stackUnderflow();
        moveValue(locals[p - 1], stack.back());
        stack.pop_back();
    }
}

void Execution::zeroLocals(Frame& next, const Function& callee) {
    for (const ValueType type : callee.locals) {
        work();
        switch (type.kind) {
        case ValueType::I32: next.locals.emplace_back(i32{0}); break;
        case ValueType::F32: next.locals.emplace_back(f32{0.f}); break;
        case ValueType::Color: next.locals.emplace_back(Color{}); break;
        case ValueType::Vec2: next.locals.emplace_back(Vec2{}); break;
        default: next.locals.push_back(zeroValue(type)); break;
        }
    }
}

void Execution::callFunction(u16 functionIndex) {
    if (frames.size() >= kMaxCallDepth) {
        trap("call depth exceeds limit", ErrorReason::CallDepth);
    }
    const auto& callee = file.code.functions[functionIndex];
    Frame next = spareFrame();
    popArguments(next, callee);
    zeroLocals(next, callee);
    next.functionIndex = functionIndex;
    next.stream = frames.back().stream; // spec §8.2: call frames share the stream
    next.shareStream = true;            // ...like a reference: state propagates back
    next.initialSeed = frames.back().initialSeed; // a helper runs in its caller's call
    frames.push_back(std::move(next));
}

void Execution::callPart(u16 partIndex, u8 transform) {
    if (partIndex >= file.code.parts.size()) {
        trap("part index out of range", ErrorReason::IndexRange);
    }
    if (frames.size() >= kMaxCallDepth) {
        trap("call depth exceeds limit", ErrorReason::CallDepth);
    }
    const auto& part = file.code.parts[partIndex];

    // Stack order (spec §9.10): uniforms…, seed, atX,
    // atY — the top is popped first.
    const f32 atY = popF32();
    const f32 atX = popF32();
    const u32 seed = static_cast<u32>(popI32());
    const auto& fn = file.code.functions[part.functionIndex];
    // A part frame receives only its declared uniforms.
    Frame next = spareFrame();
    popArguments(next, fn);

    const auto d4 = D4Transform::fromKind(transform);
    if (!d4) trap("invalid part transform", ErrorReason::InvalidPart);
    PartRenderPlan render;
    try {
        render = PartRenderPlan::create(part, {canvas().scaleX, canvas().scaleY}, {atX, atY}, *d4);
    } catch (const std::invalid_argument& error) {
        trap(error.what(), ErrorReason::InvalidPart);
    }
    const auto partBytes = static_cast<u64>(render.sourceExtent.x) * static_cast<u64>(render.sourceExtent.y) * sizeof(Color);
    allocateResource(partBytes);
    PartCallState state;
    state.partIndex = partIndex;
    state.render = render;
    auto nextTarget = RenderTarget::create(resources.makeSurface(partBytes),
        static_cast<u32>(render.sourceExtent.x), static_cast<u32>(render.sourceExtent.y),
        render.sourceScale, target.mode, workMeter.get());
    state.savedTarget = std::move(target);
    partCalls.push_back(std::move(state));

    target = std::move(nextTarget);

    // parseCode bounds the index by kMaxFunctions (1024).
    next.functionIndex = static_cast<u16>(part.functionIndex);
    zeroLocals(next, fn);
    next.stream = seed; // spec §8.2: a part frame starts its own stream
    next.initialSeed = seed; // ...and seed.initial() reads this call's seed
    next.isPart = true;
    ++frames.back().ip; // the caller resumes after the part.draw instruction
    frames.push_back(std::move(next));
}

void Execution::leaveFrame() {
    closeLayers(0);
    Frame finished = std::move(frames.back());
    frames.pop_back();
    if (frames.empty()) {
        // Entry finished; its results are discarded by design, so the stack
        // is captured as-is for tooling (debugStack) without a results check.
        entryStack = std::move(finished.stack);
        return;
    }
    const auto& fn = file.code.functions[finished.functionIndex];
    // The validated function leaves exactly its results on the stack, in
    // declared order (deepest first). Defend against unvalidated input.
    if (finished.stack.size() != fn.results.size()) {
        trap("stack does not match declared results", ErrorReason::StackType);
    }
    Frame& caller = frames.back();
    if (finished.isPart) {
        // Restore the caller's canvas and blit the sub-canvas (spec §10.5).
        PartCallState state = std::move(partCalls.back());
        partCalls.pop_back();
        const auto sub = target.view({state.render.transform, state.render.targetOrigin});
        target = std::move(state.savedTarget);
        paintSurface(*this, sub);
        caller.lastPart = state.partIndex; // the part-output register
    } else if (finished.shareStream) {
        caller.stream = finished.stream; // reference semantics (spec §8.2)
    }
    for (Value& value : finished.stack) {
        work();
        appendValue(caller.stack, value);
    }
    // Release the frame's values now, as its destruction did, and keep its
    // buffers. spareFrame() reserved the slot, so this cannot throw.
    finished.locals.clear();
    finished.stack.clear();
    finished.savedStreams.clear();
    finished.labels.clear();
    if (spareFrames.size() < spareFrames.capacity()) spareFrames.push_back(std::move(finished));
}

void Execution::scanControl(u16 functionIndex) {
    if (functionIndex >= control.size()) {
        initializeWork(control, file.code.functions.size(), std::vector<ControlInfo>{}, *workMeter);
    }
    if (!control[functionIndex].empty()) {
        return;
    }
    const auto& fn = file.code.functions[functionIndex];
    const auto count = fn.code.size() / 4;
    auto& info = control[functionIndex];
    initializeWork(info, count, ControlInfo{}, *workMeter);
    std::vector<std::size_t> open;
    for (std::size_t i = 0; i < count; ++i) {
        work();
        const auto ins = decodeInstruction(fn.code.subspan(i * 4, 4));
        switch (ins.opcode) {
        case Opcode::Block:
        case Opcode::LayerBegin:
        case Opcode::ClipBegin:
        case Opcode::Loop:
        case Opcode::If:
            appendWork(open, i, *workMeter);
            break;
        case Opcode::Else: {
            if (open.empty()) {
                break; // unbalanced; the runtime label checks trap instead
            }
            const std::size_t opener = open.back();
            info[opener].elseIndex = i;
            break;
        }
        case Opcode::End: {
            if (open.empty()) {
                break; // unbalanced; the runtime label checks trap instead
            }
            const std::size_t opener = open.back();
            open.pop_back();
            info[opener].endIndex = i;
            break;
        }
        default: break;
        }
    }
}

[[noreturn]] void Execution::trap(std::string message, ErrorReason reason) const {
    std::size_t offset = 0;
    if (!frames.empty()) {
        const auto& fn = file.code.functions[frames.back().functionIndex];
        offset = fn.fileOffset + frames.back().ip * 4;
    }
    Trap error(std::move(message), reason, ErrorStage::Execute, activeInstruction);
    error.offset = offset; // preserve existing located-message policy
    throw error;
}

} // namespace detail

// One draw block of a generation. Without a mesh contract the entry is the
// only step; with one, steps follow the draw blocks' source order (spec §37).
struct DrawStep {
    bool entry = true;
    u32 function = 0;
    u32 region = 0; // index into VM::Impl::regions
    bool sized = false; // the draw states its canvas size
    u32 width = 0;
    u32 height = 0;
    Vec2 scale{};
    u32 stream = 0;
    CompositionMode blend = CompositionMode::Inherited; // how its samples enter the image
};

struct VM::Impl {
    detail::Execution ex;
    bool finished = false;
    bool failed = false;
    bool taken = false;
    std::optional<DerivedNormalRequest> derivedNormal;
    detail::Frame entryFrame;
    std::vector<Value> inputValues; // the entry's parameters, for regional frames
    std::vector<DrawStep> steps;
    u32 seed = 0; // the generation seed: every draw block's initial seed
    std::vector<mesh::PreparedRegion> regions;

    explicit Impl(const LoadedFile& file) : ex(file) {}
};

namespace {

[[noreturn]] void meshArgument(const std::string& message) {
    throw Trap(message, ErrorReason::InvalidArgument, ErrorStage::Arguments);
}

bool unplaced(const SurfaceMapping& mapping) { return mapping.transform.kind() == 0 && mapping.origin == RasterPoint{}; }

// The pixels of a `width` x `height` canvas on which `layer` lies where its
// placement puts it, for the mapper to sample: the layer painted flat onto a
// clear canvas, without making that canvas. The canvas is transparent black
// outside the layer and where the layer is transparent; source-over onto a
// clear pixel leaves every other pixel as it is stored, and a direction
// layer's D4 view re-orients its vectors as painting it would. An unplaced
// layer of the canvas's size is read as it is; `placed` holds the reader of
// any other.
mesh::Source layerOnCanvas(const LayerValue& layer, u32 width, u32 height, std::function<Color(u32, u32)>& placed) {
    const Canvas& raster = layer.buffer->raster;
    if (unplaced(layer.mapping) && raster.width == width && raster.height == height) return {&raster, nullptr};
    const u8 kind = layer.buffer->encoding == SurfaceBuffer::Encoding::Direction ? layer.mapping.transform.kind()
                                                                                 : u8{0};
    placed = [pixels = LayerPixels(layer), kind](u32 x, u32 y) {
        const Color pixel = pixels.at(x, y);
        return pixel.a == 0 ? Color{} : reorientDirection(pixel, kind);
    };
    return {nullptr, &placed};
}

// How the directions of a root image slot turn with a region's mapping: a
// normal's lean as a slope, an anisotropy direction as a vector. A value or
// colour map does not turn.
std::optional<mesh::DirectionKind> turnsAs(u32 image) {
    if (image == static_cast<u32>(AuxImageKind::Normal)) return mesh::DirectionKind::Slope;
    if (image == static_cast<u32>(AuxImageKind::Anisotropy)) return mesh::DirectionKind::Vector;
    return std::nullopt;
}

// A map a regional draw assigned: the image-size surface that holds the map,
// the assigned layer, which the mapper reads through `placed` when it does
// not lie unplaced over the whole canvas, and how its directions turn.
struct RegionalMap {
    std::size_t slot = 0;
    std::shared_ptr<SurfaceBuffer> surface;
    LayerValue assigned;
    std::function<Color(u32, u32)> placed;
    std::optional<mesh::DirectionKind> turns;
};

// The surface a regional draw paints a map on: what the map held, at the
// image's size, for the draw to composite the region's texels over. An
// unplaced, image-size layer that no other value holds is painted in place,
// so a map keeps one surface however many draws paint it; a regional draw's
// own maps are always such. Any other layer is first copied onto a new
// surface, which like the image is not generation data; a direction map's
// surface holds directions.
std::shared_ptr<SurfaceBuffer> regionalMapSurface(detail::Execution& ex, LayerValue held, bool directions) {
    const Canvas& image = ex.canvas();
    if (held.buffer && held.buffer.use_count() == 1 && unplaced(held.mapping) &&
        held.buffer->raster.width == image.width && held.buffer->raster.height == image.height) {
        // Every surface is made mutable (RenderTarget::create, makeSurface);
        // values only share it as const, and this one is shared by none.
        return std::const_pointer_cast<SurfaceBuffer>(std::move(held.buffer));
    }
    auto surface = RenderTarget::create(image.width, image.height, {image.scaleX, image.scaleY},
        CompositionMode::SourceOver, ex.workMeter.get()).buffer;
    if (directions) surface->encoding = SurfaceBuffer::Encoding::Direction;
    if (held.buffer) detail::paintFlat(ex, surface, held);
    return surface;
}

} // namespace

ErrorReason checkGenerationArguments(const AssetMeta& meta, u32 sizeX, u32 sizeY) noexcept {
    // The size cap is a runtime defense: a corrupt meta or host request must
    // not trigger a multi-gigabyte allocation.
    const u32 targetW = sizeX != 0 ? sizeX : meta.sizeX;
    const u32 targetH = sizeY != 0 ? sizeY : meta.sizeY;
    if (targetW > kMaxCanvasSide || targetH > kMaxCanvasSide) return ErrorReason::CanvasSize;
    return ErrorReason::None;
}

VM::VM(const LoadedFile& file, const GenerationInputs& inputs)
    : impl_(std::make_unique<Impl>(file)) {
    setup(file, inputs, nullptr);
}

VM::VM(const LoadedFile& file, const GenerationInputs& inputs, std::span<const UniformValue> rootValues)
    : impl_(std::make_unique<Impl>(file)) {
    setup(file, inputs, &rootValues);
}

void VM::setup(const LoadedFile& file, const GenerationInputs& inputs,
               const std::span<const UniformValue>* rootValues) {
    impl_->ex.workMeter = std::make_shared<detail::WorkMeter>(inputs.limits);
    impl_->ex.resources.workMeter = impl_->ex.workMeter;
    impl_->ex.workMeter->poll();

    switch (checkGenerationArguments(file.meta, inputs.sizeX, inputs.sizeY)) {
    case ErrorReason::CanvasSize:
        throw Trap("canvas too large", ErrorReason::CanvasSize, ErrorStage::Arguments);
    default: break;
    }

    // Target canvas and scale (spec §8.1), within the checked size cap.
    const u32 targetW = inputs.sizeX != 0 ? inputs.sizeX : file.meta.sizeX;
    const u32 targetH = inputs.sizeY != 0 ? inputs.sizeY : file.meta.sizeY;
    if (rootValues != nullptr && (!inputs.uniforms.empty() || rootValues->size() != file.meta.inputs.size())) {
        throw std::logic_error("resolved root values do not match the root declarations");
    }
    impl_->ex.target = RenderTarget::create(targetW, targetH,
        {static_cast<f32>(targetW) / static_cast<f32>(file.meta.sizeX),
         static_cast<f32>(targetH) / static_cast<f32>(file.meta.sizeY)},
         CompositionMode::Legacy, impl_->ex.workMeter.get());
    impl_->ex.rootTarget = impl_->ex.target;
    if (!file.resourceExports.empty()) {
        impl_->ex.allocateResource(static_cast<u64>(file.resourceExports.size()) * 64u);
        impl_->ex.resourceSlots.reserve(file.resourceExports.size());
        for (const auto& output : file.resourceExports) {
            impl_->ex.work();
            impl_->ex.resourceSlots.push_back(zeroValue(output.type));
        }
    }

    // Root frame: declared root uniforms only.
    detail::Frame root;
    root.functionIndex = 0;
    const auto& entry = file.code.entry();
    root.locals.reserve(entry.params.size() + entry.locals.size());
    for (std::size_t index = 0; index < file.meta.inputs.size(); ++index) {
        impl_->ex.work();
        const auto& decl = file.meta.inputs[index];
        const UniformValue* value = nullptr;
        if (rootValues != nullptr) {
            // Resolved by ID upstream; the binary type is an invariant here.
            value = &(*rootValues)[index];
            if (value->type != decl.type) {
                throw std::logic_error("resolved root value type differs from its declaration");
            }
        } else {
            const auto& name = file.pool.strings[decl.nameIndex];
            const auto found = inputs.uniforms.find(name);
            if (found != inputs.uniforms.end()) {
                if (found->second.type != decl.type) {
                    throw Trap("uniform override type mismatch for '" + name + "'", ErrorReason::UniformType, ErrorStage::Arguments);
                }
                value = &found->second;
            }
        }
        if (value == nullptr) {
            switch (decl.type) {
            case InputType::Color: root.locals.push_back(Value(decl.colorDefault)); break;
            case InputType::F32: root.locals.push_back(Value(decl.f32Default)); break;
            case InputType::U32:
                root.locals.push_back(Value(static_cast<i32>(decl.u32Default)));
                break;
            }
        } else {
            switch (decl.type) {
            case InputType::Color: root.locals.push_back(Value(value->color)); break;
            case InputType::F32: root.locals.push_back(Value(value->f)); break;
            case InputType::U32:
                root.locals.push_back(Value(static_cast<i32>(value->u)));
                break;
            }
        }
    }
    for (const ValueType type : entry.locals) {
        impl_->ex.work();
        root.locals.push_back(zeroValue(type));
    }
    root.stream = inputs.seed;
    root.initialSeed = inputs.seed;
    impl_->inputValues.assign(root.locals.begin(), root.locals.begin() + static_cast<std::ptrdiff_t>(file.meta.inputs.size()));
    impl_->entryFrame = std::move(root);
    impl_->seed = inputs.seed;
    planDraws(file, inputs, targetW, targetH);

    // Global output slots, resolved names, and slot owners: root outputs
    // first, then each part's outputs in part order (spec §4.3/§9.9).
    std::size_t slotCount = file.meta.outputs.size();
    for (const auto& part : file.code.parts) { impl_->ex.work(); slotCount += part.outputs.size(); }
    impl_->ex.outputSlots.reserve(slotCount);
    impl_->ex.outputNames.reserve(slotCount);
    impl_->ex.slotOwner.reserve(slotCount);
    const auto addSlot = [&](const OutputDecl& decl, const ConstPool& pool, u16 owner) {
        impl_->ex.work();
        detail::OutputSlot slot;
        slot.kind = decl.kind;
        slot.isList = decl.isList;
        impl_->ex.outputSlots.push_back(std::move(slot));
        impl_->ex.outputNames.push_back(detail::copyStringWork(pool.strings[decl.nameIndex], *impl_->ex.workMeter));
        impl_->ex.slotOwner.push_back(owner);
    };
    for (const auto& decl : file.meta.outputs) {
        addSlot(decl, file.pool, detail::kNoPartIndex);
    }
    for (std::size_t p = 0; p < file.code.parts.size(); ++p) {
        for (const auto& decl : file.code.parts[p].outputs) {
            addSlot(decl, file.pool, static_cast<u16>(p));
        }
    }
}

// The draw schedule and the host mesh checks, all before any code runs. A
// required region must be supplied with triangles; an optional one that is
// missing or empty skips its draws. Each regional draw keeps its stream
// whether or not other draws run.
void VM::planDraws(const LoadedFile& file, const GenerationInputs& inputs, u32 targetW, u32 targetH) {
    auto& impl = *impl_;
    const MeshAssetContract* contract = rootMeshContract(file.mesh);
    if (contract == nullptr) {
        if (inputs.mesh != nullptr) meshArgument("the program does not enable mesh_regions; it takes no mesh");
        impl.steps.push_back({});
        return;
    }
    const mesh::Input none{};
    const mesh::Input& input = inputs.mesh != nullptr ? *inputs.mesh : none;
    mesh::validate(input);
    std::map<std::string, u32> prepared;
    for (const auto& region : contract->regions) {
        impl.ex.work();
        const mesh::Region* supplied = mesh::findRegion(input, region.name);
        const bool present = supplied != nullptr && !supplied->triangles.empty();
        if (!present && !region.optional)
            meshArgument("mesh region '" + region.name + "' is required but " +
                         (supplied == nullptr ? "was not supplied" : "has no triangles"));
        bool drawn = false;
        for (const auto& draw : contract->draws) drawn = drawn || draw.region == region.name;
        if (!present || !drawn) continue;
        prepared.emplace(region.name, static_cast<u32>(impl.regions.size()));
        impl.regions.push_back(mesh::prepareRegion(input, *supplied, targetW, targetH));
    }
    mesh::checkOverlaps(impl.regions, [&](u64 texels) { impl.ex.work(texels); });

    std::map<std::string, u32> ordinals;
    for (std::size_t i = 0; i <= contract->draws.size(); ++i) {
        if (i == contract->entryPosition) impl.steps.push_back({});
        if (i == contract->draws.size()) break;
        const auto& draw = contract->draws[i];
        const u32 ordinal = ordinals[draw.region]++;
        const auto found = prepared.find(draw.region);
        if (found == prepared.end()) continue;
        DrawStep step;
        step.entry = false;
        step.function = draw.function;
        step.region = found->second;
        // A sized canvas is its own coordinate space; otherwise the canvas is
        // the image's size in the asset's coordinates.
        step.sized = draw.width.has_value();
        step.width = draw.width.value_or(targetW);
        step.height = draw.height.value_or(targetH);
        step.scale = step.sized ? Vec2{1.f, 1.f}
                                : Vec2{static_cast<f32>(targetW) / static_cast<f32>(file.meta.sizeX),
                                       static_cast<f32>(targetH) / static_cast<f32>(file.meta.sizeY)};
        step.stream = detail::regionalStream(inputs.seed, draw.region, ordinal);
        step.blend = draw.blend;
        impl.steps.push_back(step);
    }
}

VM::~VM() = default;
VM::VM(VM&&) noexcept = default;
VM& VM::operator=(VM&&) noexcept = default;

void VM::deriveNormal(const DerivedNormalRequest& request) {
    if (impl_->finished || impl_->failed || impl_->taken) throw std::logic_error("VM has already run");
    if (!validDerivedNormalRequest(request))
        throw Trap("derived normal parameters out of range", ErrorReason::InvalidArgument, ErrorStage::Arguments);
    impl_->derivedNormal = request;
}

// Interprets until the frame stack is empty.
void VM::drainFrames() {
    detail::Execution& ex = impl_->ex;
    while (!ex.frames.empty()) {
        detail::Frame& frame = ex.frames.back();
        const auto& fn = ex.file.code.functions[frame.functionIndex];
        // The snapshot and the meter's copy are both written from registers:
        // copying one out of the other would wait on the stores just made.
        const auto location = ErrorLocation::instruction(fn.fileOffset + frame.ip * 4,
            frame.functionIndex, static_cast<u32>(frame.ip));
        const auto locate = [&](ErrorLocation& target) {
            target.flags = location.flags;
            target.offsetSpace = location.offsetSpace;
            target.byteOffset = location.byteOffset;
            target.functionIndex = location.functionIndex;
            target.pc = location.pc;
            target.debugLine = location.debugLine;
        };
        detail::WorkMeter& meter = *ex.workMeter;
        locate(ex.activeInstruction);
        locate(meter.location);
        meter.add();
        if (frame.ip >= fn.code.size() / 4) {
            // Implicit return: the validated function ends with its declared
            // results on the stack.
            ex.leaveFrame();
            continue;
        }
        const auto ins = decodeInstruction(fn.code.subspan(frame.ip * 4, 4));
        if (!detail::step(ex, ins)) {
            ex.trap("reserved opcode", ErrorReason::RuntimeViolation);
        }
    }
}

void VM::run() {
    if (impl_->taken) throw std::logic_error("VM result already consumed");
    if (impl_->failed) throw std::logic_error("VM generation failed");
    if (impl_->finished) return;
    detail::Execution& ex = impl_->ex;
    try {
    ex.workMeter->stage = ErrorStage::Execute;
    ex.workMeter->poll();
    for (const DrawStep& step : impl_->steps) {
        if (step.entry) {
            ex.frames.push_back(std::move(impl_->entryFrame));
            drainFrames();
        } else {
            runRegionalDraw(step);
        }
    }
    ex.workMeter->poll();
    if (!ex.resourceSlots.empty() || impl_->derivedNormal)
        detail::publishAuxImages(ex, impl_->derivedNormal ? &*impl_->derivedNormal : nullptr);
    impl_->finished = true;
    ex.resourceSlots.clear();
    ex.resources.clear();
    } catch (...) {
        {
            impl_->failed = true;
            ex.regionalDraw = false;
            ex.frames.clear(); ex.entryStack.clear(); ex.partCalls.clear(); ex.layerScopes.clear();
            ex.target = ex.rootTarget;
            ex.resourceSlots.clear();
            ex.auxImages.clear();
            for (auto& slot : ex.outputSlots) slot.parts.reset();
            ex.resources.clear();
        }
        throw;
    }
}

// A regional draw paints a fresh canvas in the image's composition mode, as a
// part does; the mapper then composites its samples into the image like a
// part's pixels, or with the blend the draw states, and the layers the draw
// assigned to maps into those maps, in one scan of the region. A canvas of
// the image's size stands in for the image while the draw runs and, like the
// image, is not generation data. A canvas whose size the draw states is the
// program's choice, not the host's: it is generation data like a part's
// canvas, charged while the draw runs.
void VM::runRegionalDraw(const DrawStep& step) {
    detail::Execution& ex = impl_->ex;
    const auto& fn = ex.file.code.functions[step.function];
    // Nothing of the draw has run yet: what fails before its first
    // instruction is reported there, not where the draw before it ended.
    ex.activeInstruction = ErrorLocation::instruction(fn.fileOffset, step.function, 0);
    std::shared_ptr<SurfaceBuffer> buffer;
    if (step.sized) {
        const u64 bytes = static_cast<u64>(step.width) * step.height * sizeof(Color);
        ex.allocateResource(bytes);
        buffer = ex.resources.makeSurface(bytes);
    } else {
        buffer = std::make_shared<SurfaceBuffer>();
    }
    RenderTarget local = RenderTarget::create(std::move(buffer), step.width, step.height, step.scale,
        ex.target.mode, ex.workMeter.get());
    RenderTarget image = std::move(ex.target);
    ex.target = std::move(local);

    detail::Frame frame = ex.spareFrame();
    frame.locals.reserve(impl_->inputValues.size() + fn.locals.size());
    for (const Value& value : impl_->inputValues) { ex.work(); frame.locals.push_back(value); }
    ex.zeroLocals(frame, fn);
    frame.functionIndex = static_cast<u16>(step.function);
    frame.stream = step.stream;
    frame.initialSeed = impl_->seed;
    std::vector<Value> entryStack = std::move(ex.entryStack);
    // The root's maps start each regional draw unassigned; what they held
    // waits in `before` until the draw ends.
    std::vector<std::pair<std::size_t, Value>> before;
    for (std::size_t i = 0; i < ex.file.resourceExports.size() && i < ex.resourceSlots.size(); ++i) {
        if (!regionalMap(ex.file.resourceExports[i].owner, ex.file.resourceExports[i].image)) continue;
        before.emplace_back(i, std::exchange(ex.resourceSlots[i], Value(LayerValue{})));
    }
    ex.regionalDraw = true;
    ex.frames.push_back(std::move(frame));
    drainFrames();
    ex.regionalDraw = false;
    ex.entryStack = std::move(entryStack);

    RenderTarget painted = std::move(ex.target);
    ex.target = std::move(image);
    // The maps the draw assigned, each with the surface it is painted on; a
    // map it left alone gets back what it held. What a slot held is released
    // before the next slot is looked at, so of two slots that held one layer
    // the first is copied and the second keeps the layer. The assigned layers
    // all live until the pass ends: none can be a surface painted in place.
    std::vector<RegionalMap> maps;
    maps.reserve(before.size());
    for (auto& [index, held] : before) {
        LayerValue assigned = std::get<LayerValue>(std::exchange(ex.resourceSlots[index], Value(LayerValue{})));
        if (!assigned.buffer) {
            ex.resourceSlots[index] = std::move(held);
            continue;
        }
        const auto turns = turnsAs(ex.file.resourceExports[index].image);
        maps.push_back({index, regionalMapSurface(ex, std::get<LayerValue>(std::move(held)), turns.has_value()),
                        std::move(assigned), {}, turns});
    }
    // One scan of the region paints the image and every map: the first source
    // is the draw's canvas, the others the assigned layers where they lie on
    // it. A reader refers to its entry of `maps`, which no longer moves. A
    // direction map's samples turn with the triangle of their run.
    std::vector<mesh::Source> sources;
    sources.reserve(maps.size() + 1);
    sources.push_back({&painted.canvas(), nullptr});
    for (RegionalMap& map : maps) sources.push_back(layerOnCanvas(map.assigned, step.width, step.height, map.placed));
    // The region lies on the image, so with no clip a run is composited
    // straight into its row, as compositePixel would one texel at a time.
    Canvas& atlas = ex.canvas();
    const bool unclipped = ex.target.clips.empty();
    const CompositionMode blend = resolveComposition(step.blend, ex.target.mode);
    const mesh::PreparedRegion& region = impl_->regions[step.region];
    mesh::paintRegionRuns(region, step.width, step.height, sources,
        [&](std::span<const mesh::Run> runs, std::span<const std::span<const Color>> samples) {
            for (const mesh::Run& run : runs) {
                ex.work(static_cast<u64>(run.count) * samples.size());
                const Color* sample = samples[0].data() + run.first;
                if (unclipped) {
                    Color* texel = &atlas.at(run.x, run.y);
                    for (u32 i = 0; i < run.count; ++i) texel[i] = composePixel(texel[i], sample[i], blend);
                } else {
                    for (u32 i = 0; i < run.count; ++i)
                        detail::compositePixel(ex, static_cast<i32>(run.x + i), static_cast<i32>(run.y), sample[i], blend);
                }
                for (std::size_t m = 0; m < maps.size(); ++m) {
                    sample = samples[m + 1].data() + run.first;
                    Color* texel = &maps[m].surface->raster.at(run.x, run.y);
                    if (const auto& turns = maps[m].turns) {
                        const mesh::Turn turn = mesh::turnOf(region.triangles[run.triangle], step.width, step.height);
                        for (u32 i = 0; i < run.count; ++i)
                            texel[i] = composePixel(texel[i], mesh::turnDirection(sample[i], turn, *turns),
                                                    CompositionMode::SourceOver);
                    } else {
                        for (u32 i = 0; i < run.count; ++i)
                            texel[i] = composePixel(texel[i], sample[i], CompositionMode::SourceOver);
                    }
                }
            }
        }, [&](u64 texels) { ex.work(texels); });
    for (RegionalMap& map : maps) ex.resourceSlots[map.slot] = LayerValue{std::move(map.surface), {}};
}

const Canvas& VM::canvas() const {
    if (impl_->taken) throw std::logic_error("VM result already consumed");
    return impl_->ex.canvas();
}
std::shared_ptr<detail::WorkMeter> VM::workMeter() const { return impl_->ex.workMeter; }
const std::vector<Value>& VM::debugStack() const { return impl_->ex.entryStack; }

GenerationResult VM::result() const {
    if (impl_->failed) throw std::logic_error("VM generation failed");
    if (impl_->taken) throw std::logic_error("VM result already consumed");
    GenerationResult result;
    auto& work = *impl_->ex.workMeter;
    const auto& canvas = impl_->ex.canvas();
    result.image.width = canvas.width; result.image.height = canvas.height;
    result.image.scaleX = canvas.scaleX; result.image.scaleY = canvas.scaleY;
    detail::copyWork(result.image.pixels, canvas.pixels, work);
    const auto& slots = impl_->ex.outputSlots;
    result.outputs.reserve(slots.size());
    for (std::size_t i = 0; i < slots.size(); ++i) {
        work.add();
        NamedOutput output;
        output.name = detail::copyStringWork(impl_->ex.outputNames[i], work);
        output.kind = slots[i].kind;
        output.isList = slots[i].isList;
        detail::copyWork(output.points, slots[i].points, work);
        detail::copyWork(output.rects, slots[i].rects, work);
        detail::copyWork(output.circles, slots[i].circles, work);
        output.parts = slots[i].parts;
        result.outputs.push_back(std::move(output));
    }
    result.images.reserve(impl_->ex.auxImages.size());
    for (const auto& published : impl_->ex.auxImages) {
        work.add();
        AuxImage image;
        image.kind = published.kind;
        image.source = published.source;
        image.name = detail::copyStringWork(published.name, work);
        image.image.width = published.image.width; image.image.height = published.image.height;
        image.image.scaleX = published.image.scaleX; image.image.scaleY = published.image.scaleY;
        detail::copyWork(image.image.pixels, published.image.pixels, work);
        result.images.push_back(std::move(image));
    }
    return result;
}

GenerationResult VM::takeResult() {
    if (impl_->taken) throw std::logic_error("VM result already consumed");
    if (!impl_->finished) throw std::logic_error("VM has not completed successfully");
    static_assert(std::is_nothrow_move_assignable_v<Canvas>);
    static_assert(std::is_nothrow_move_assignable_v<std::string>);
    static_assert(std::is_nothrow_move_assignable_v<std::vector<OutputPoint>>);
    static_assert(std::is_nothrow_move_assignable_v<std::vector<OutputRect>>);
    static_assert(std::is_nothrow_move_assignable_v<std::vector<OutputCircle>>);
    auto& ex = impl_->ex;
    GenerationResult result;
    // The only allocation happens before any ownership is transferred.
    // Everything after resize is nonthrowing, including returning the result.
    detail::initializeWork(result.outputs, ex.outputSlots.size(), NamedOutput{}, *ex.workMeter);
    ex.workMeter->poll();
    result.image = std::move(ex.canvas());
    ex.target = {};
    ex.rootTarget = {};
    for (std::size_t i = 0; i < ex.outputSlots.size(); ++i) {
        auto& output = result.outputs[i];
        auto& slot = ex.outputSlots[i];
        output.name = std::move(ex.outputNames[i]);
        output.kind = slot.kind;
        output.isList = slot.isList;
        output.points = std::move(slot.points);
        output.rects = std::move(slot.rects);
        output.circles = std::move(slot.circles);
        output.parts = std::move(slot.parts);
    }
    static_assert(std::is_nothrow_move_assignable_v<std::vector<AuxImage>>);
    result.images = std::move(ex.auxImages);
    impl_->taken = true;
    return result;
}

const NamedOutput* GenerationResult::find(std::string_view name) const {
    for (const auto& output : outputs) {
        if (output.name == name) {
            return &output;
        }
    }
    return nullptr;
}

} // namespace iprop
