#include "iprop/Rows.hpp"

#include <algorithm>
#include <vector>

namespace iprop {

RenderTarget RenderTarget::create(u32 width, u32 height, Vec2 scale, CompositionMode mode, detail::WorkMeter* work) {
    return create(std::make_shared<SurfaceBuffer>(), width, height, scale, mode, work);
}

RenderTarget RenderTarget::create(std::shared_ptr<SurfaceBuffer> buffer,
        u32 width, u32 height, Vec2 scale, CompositionMode mode, detail::WorkMeter* work) {
    buffer->raster.resize(width, height, work);
    buffer->raster.scaleX = scale.x;
    buffer->raster.scaleY = scale.y;
    return {std::move(buffer), mode, {}};
}

ResourceArena::~ResourceArena() { clear(); }

std::shared_ptr<ResourceArena::SurfaceLifetime> ResourceArena::resourceLifetime() {
    if (!surfaceLifetime) surfaceLifetime = std::make_shared<SurfaceLifetime>(SurfaceLifetime{&bytes, {}, workMeter});
    return surfaceLifetime;
}

void ResourceArena::clear() {
    if (surfaceLifetime) surfaceLifetime->bytes = nullptr;
    surfaceLifetime.reset();
    lists.clear(); descriptions.clear(); constants.clear(); descriptionConstants.clear();
    distributions.clear(); distributionConstants.clear();
    bytes = 0;
}

std::shared_ptr<SurfaceBuffer> ResourceArena::makeSurface(u64 chargedBytes) {
    // The charge precedes this factory. Refund it even if allocation of the
    // lifetime token or the buffer itself fails before a deleter can own it.
    struct Refund {
        ResourceArena& arena;
        u64 bytes;
        ~Refund() { arena.release(bytes); }
    } refund{*this, chargedBytes};
    if (!surfaceLifetime) surfaceLifetime = std::make_shared<SurfaceLifetime>(SurfaceLifetime{&bytes, {}, workMeter});
    const std::weak_ptr<SurfaceLifetime> lifetime = surfaceLifetime;
    auto* raw = new SurfaceBuffer;
    refund.bytes = 0; // shared_ptr invokes the deleter if its control allocation fails
    auto buffer = std::shared_ptr<SurfaceBuffer>(raw,
        [lifetime, chargedBytes](SurfaceBuffer* value) {
            delete value;
            if (const auto live = lifetime.lock(); live && live->bytes)
                *live->bytes -= chargedBytes;
        });
    return buffer;
}

namespace detail {

LayerValue Execution::popLayer() {
    auto image = popHandle<LayerValue>("layer");
    if (image.buffer->format != SurfaceBuffer::Format::RGBA8)
        trap("layer buffer must be RGBA8", ErrorReason::RuntimeViolation);
    return image;
}

// Shared by part returns and surface.paint, including placement rounding and
// D4's distinction between pixels and edge coordinates.
void paintFlat(Execution& ex, const std::shared_ptr<SurfaceBuffer>& buffer, const LayerValue& layer) {
    RenderTarget flat{buffer, CompositionMode::SourceOver, {}};
    std::swap(ex.target, flat);
    try { paintSurface(ex, layer, CompositionMode::SourceOver); }
    catch (...) { std::swap(ex.target, flat); throw; }
    std::swap(ex.target, flat);
}

void paintSurface(Execution& ex, const LayerValue& image, CompositionMode mode) {
    mode = resolveComposition(mode, ex.target.mode);
    // A direction buffer seen through a D4 view has its vectors re-oriented.
    const u8 kind = image.buffer->encoding == SurfaceBuffer::Encoding::Direction
        ? image.mapping.transform.kind() : u8{0};
    const Canvas& target = ex.canvas();
    const ViewRows view(image.buffer->raster, image.mapping);
    const Color* const pixels = image.buffer->raster.pixels.data();
    const i64 left = std::max<i64>(view.left(), 0), right = std::min<i64>(view.right(), target.width);
    const i64 bottom = std::min<i64>(view.bottom(), target.height);
    const std::ptrdiff_t step = view.step();
    const i64 top = std::max<i64>(view.top(), 0);
    if (left >= right || top >= bottom) return;
    const auto width = static_cast<u64>(right - left);
    forBands(*ex.workMeter, static_cast<u32>(bottom - top), width * kPaintCost, 1, [&](u32 first, u32 last, WorkMeter& work, bool) {
        // A turned view's rows are gathered first; the others lie in the buffer.
        std::vector<Color> turned(step == 1 && kind == 0 ? 0 : kRunPixels);
        for (i64 y = top + first; y < top + last; ++y) {
            const Color* const row = pixels + view.at(left, y);
            for (i64 x = 0; x < right - left; x += static_cast<i64>(kRunPixels)) {
                const auto count = static_cast<std::size_t>(std::min<i64>(right - left - x, static_cast<i64>(kRunPixels)));
                const Color* const from = row + static_cast<std::ptrdiff_t>(x) * step;
                for (std::size_t i = 0; i < count && !turned.empty(); ++i)
                    turned[i] = reorientDirection(from[static_cast<std::ptrdiff_t>(i) * step], kind);
                paintRun(ex.target, work, left + x, y, count, turned.empty() ? from : turned.data(), mode);
            }
        }
        return true;
    });
}

void Execution::beginLayer(u16 local, u8 mode, std::size_t labelDepth) {
    if (!validLayerMode(mode)) trap("unknown layer alpha mode", ErrorReason::InvalidInstruction);
    // A direction capture composes source-over, whatever the active mode.
    const bool direction = mode == kDirectionLayerMode;
    const auto composition = direction ? CompositionMode::SourceOver
        : resolveComposition(static_cast<CompositionMode>(mode), target.mode);
    if (local < fn().params.size() || local >= frame().locals.size() ||
        valueType(frame().locals[local]) != ValueType::Layer)
        trap("layer destination must be a layer local", ErrorReason::StackType);
    if (layerScopes.size() >= kMaxSurfaceScopes)
        trap("surface scope depth exceeds 32", ErrorReason::RuntimeViolation);
    const auto width = canvas().width, height = canvas().height;
    const Vec2 scale{canvas().scaleX, canvas().scaleY};
    allocateResource(surfaceBytes(width, height));
    // Like a part canvas, a capture starts without the parent's clips: they
    // apply exactly once, when the snapshot is painted.
    auto next = RenderTarget::create(resources.makeSurface(surfaceBytes(width, height)), width, height, scale,
        composition, workMeter.get());
    if (direction) next.buffer->encoding = SurfaceBuffer::Encoding::Direction;
    LayerScope scope{frames.size(), labelDepth, local, std::move(target)};
    layerScopes.push_back(std::move(scope));
    target = std::move(next);
}

void Execution::closeOpenLayers(std::size_t labelDepth) {
    while (!layerScopes.empty() && layerScopes.back().frameDepth == frames.size() &&
           layerScopes.back().labelDepth > labelDepth) {
        auto scope = std::move(layerScopes.back());
        layerScopes.pop_back();
        if (scope.isClip) target.clips.resize(scope.savedClipDepth);
        else {
            frame().locals[scope.local] = target.view();
            target = std::move(scope.savedTarget);
        }
    }
}

bool stepSurfaces(Execution& ex, Instruction ins) {
    if (ins.opcode != Opcode::SurfacePaint) return false;
    if (!validCompositionMode(ins.operand)) ex.trap("unknown surface blend mode", ErrorReason::InvalidInstruction);
    const auto image = ex.popLayer();
    paintSurface(ex, image, static_cast<CompositionMode>(ins.operand));
    ++ex.frame().ip;
    return true;
}

} // namespace detail
} // namespace iprop
