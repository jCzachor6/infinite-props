# Dynamic parts and part exports

This document defines dynamic parts and part exports: the `part2d` and
`parts2d` instructions that create immutable part instances from regions,
masks and layers, their generation-wide identity, appearance, D4 placement,
rendering and shape masks, and the `output list part` host slot that appends
immutable snapshots of those instances to the generation result, with the
checked C API queries that read the snapshots and their shared resources.
Static parts, imported assets drawn by the `part.draw name` instruction, are
defined by [parts and composition](format.md#10-parts-and-composition).

## 1. Dynamic parts

Instances share immutable [geometry](geometry.md) and A8/RGBA8 buffers.
[Part exports](#2-part-exports) define snapshots and host result APIs.

### 1.1 Creation and identity

All these instructions require zero aux and operand, including unreachable code.

| Opcode | Mnemonic | Stack |
| --- | --- | --- |
| 0x18 | `part.create.region` | regions2d i32 → part2d |
| 0x19 | `part.create.mask` | mask → part2d |
| 0x1A | `part.create.layer` | layer → part2d |
| 0x1B | `parts.from_regions` | regions2d → parts2d |
| 0x1C | `parts.count` | parts2d → i32 |
| 0x1D | `parts.get` | parts2d i32 → part2d |
| 0x1E | `part.id` | part2d → i32 |
| 0x1F | `part.source_id` | part2d → i32 |
| 0x3A | `part.center` | part2d → vec2 |
| 0x3B | `part.bounds_origin` | part2d → vec2 |
| 0x3C | `part.bounds_size` | part2d → vec2 |
| 0x3D | `part.place` | part2d vec2 i32 i32 i32 → part2d |
| 0x3E | `part.fill` | part2d color → part2d |
| 0x3F | `part.texture` | part2d layer → part2d |
| 0x67 | `part.draw.dynamic` | part2d → void |
| 0x68 | `part.mask` | part2d → mask |

`part.create(source,index)` captures one region, including holes and its cached
centroid, bounds and source ID. `part.create(source)` accepts a mask or layer.
Buffers/topology are shared, never contoured or copied by creation. Raster
creation validates storage, mapping and target scale, then scans every source
pixel once; alpha > 0 defines the bbox, including arbitrarily soft edges. The
anchor is its continuous edge-coordinate midpoint, with coordinates calculated
in binary64 then rounded to f32. Mask views of RGBA are accepted. An all-zero
alpha source traps `empty dynamic part` before publishing an instance.
Raster `source_id` is -1; regions preserve their provenance ID. A layer source
or texture cannot be a [direction layer](normal-maps.md#direction-buffers):
`part.create.layer` and `part.texture` trap with `RuntimeViolation`
(`dynamic parts do not support direction layers`) after their handle and
format checks.

One execution-wide counter supplies IDs 0..255 in evaluation order, including
helpers and statically imported components. Dropping an instance never refunds
a creation. Creating the same source twice gives different IDs. `parts.get`
shares the exact immutable view; it creates neither an instance nor geometry.
Unassigned handles and negative/out-of-range indices trap.

`parts.from_regions` checks its full count against the remaining creations
before allocation, then creates one instance per current region in order. An
empty set is valid, even when all 256 creations have been used. No partial
collection is published if allocation fails. The counter advances only after
successful construction.

Each view has a 256-byte arena header; a collection has 128 bytes plus its exact
reserved capacity at 16 bytes/entry and 32 bytes for a nonempty allocation. Shared
source buffers are charged once. ResourceAllocator/makeResource own all refunds,
including failed header/control-block allocations. No registry retains dead views.
Creation has generation effects, cannot be constant-folded, and is forbidden
in asset constants; it never draws or reads/advances RNG.

The names `part`/`parts` are contextual, not globally reserved words.
Generic helper passing, named arguments in signature order, formatter,
IPA/IPDIS and the language description use the normal builtin pipeline.

### 1.2 Immutable appearance and placement

`fill`, `texture` and `place` create a new 256-byte view, sharing the original
source and preserving identity. Fill and texture are exclusive: the last one
replaces the other. Earlier views do not change. Texture capture validates
RGBA storage and mapping. Raster shapes and explicitly placed geometry require
the texture's scale to match their original source grid. Unplaced vector geometry
can retain a texture from another grid; drawing must match that texture grid,
while shape masking remains independent of appearance. Texture is sampled in
original coordinates before placement, with transparent pixels outside its extent.

Creation caches a binary64 original pixel frame: anchor, bbox edges and f32
source scale. For geometry, the anchor is the cached f32 net-area centroid
times the capture scale; outer vertices supply exact bbox extrema once. For
rasters, the frame is the alpha-positive pixel edge rectangle, after the
source view's own mapping/D4; its center retains exact half-pixel values.
This avoids reconstructing pixel anchors from rounded local f32 coordinates.

Let B be the [D4 transform](format.md#101-part-transforms) from
`(rot,mirror_x,mirror_y)`, applied as rotation then reflections. Let L_B be its
linear action about zero (the basis is obtained from D4, not another symmetry
table). Raster source scale is intrinsic: the
target must exactly equal `B.mapExtent(sourceScale)`. Vector geometry has no
intrinsic pixel scale. Select its original raster grid as
`neededScale = B.mapExtent(targetScale)` (D4 and its inverse exchange the same
extent axes). Reframe the cached geometry anchor/edges by
`oldPixelCoordinate / oldScale * neededScale`, then store neededScale in the new
view. The original products of two f32 values were exact binary64, so division
recovers original local coordinates without drift, vertex copies or rescanning.
A retained texture must match neededScale; pixels are never resampled.

For the original anchor c in that source grid and requested local position a,
compute in binary64, independently on each axis:

```
t = floor(double(a)*targetScale - L_B(c) + 0.5)
```

Require finite arguments and i32-representable t. Every place starts from the
original frame, never from an earlier placed view. Effective center is
`(L_B(c)+t)/targetScale`; bbox is the min/max of the two opposite transformed
original bbox corners plus t, divided by target scale. Convert each final
metadata component once to finite f32. Queries read these cached values in O(1).
Default placement keeps original geometry metadata bits and location.
Explicit place freezes its effective target grid so later use cannot silently
reinterpret the rounded pixel translation at a different scale. Unplaced
geometry rasterizes at the current target grid, including after a target-scale
change; metadata remains the original local geometry. A placement flag fits the
record padding: the view header is 256 bytes.

For an original raster mapping A at origin o and mapped extent e, the placed
mapping has D4 `A.compose(B)` and integer origin
`L_B(o)+t+min(0,L_B(e))`. This uses edge extents; sampling still uses D4's
separate pixel-index mapping. Validate the complete placed raster mapping
before allocating a view. Raster rotation under unequal scales requires a
matching swapped target scale, just as for
[masks/layers](format.md#311-pixel-space-and-coverage-operations). Solid
geometry can rotate under an unchanged anisotropic target: the shared
rasterizer uses the inverse-D4 grid. There is no interpolation.
Neither appearance nor placement draws, allocates an ID, consumes RNG, modifies
source pixels/topology or incorporates the active clip.

### 1.3 Render and shape masks

`part.draw(p)` renders at the current point in execution order, using the active
[legacy/source-over mode](format.md#30-source-over-and-target-mode-inheritance)
and [clip stack](format.md#312-clip-inheritance-and-pixel-writes). It neither
allocates an instance nor exports a result. Region/mask sources without
appearance trap `dynamic part has no appearance`. Layer sources without an
override use their original RGBA, with alpha **once**, by the same
paintSurface/compositePixel pipeline as
[ordinary layers](format.md#29-shared-render-targets-and-captured-layers).
In legacy mode that paint skips zero-alpha source pixels, as for any layer.

Fill and texture render through the original shape mask. Geometry uses the
**same** [region raster kernel](regions.md#14-shared-raster-pipeline) in its
selected source grid, before pixel-preserving D4/translation. Raster shapes use
their original alpha without contouring. For positive shape coverage, fill
supplies RGBA or texture is sampled in the original mapped pixel coordinates
(outside is transparent). Multiply appearance alpha by shape coverage once with
`(a*b+127)/255`, then let the ordinary compositor apply current clips and
composition. No RGBA canvas is created per part; default layer rendering
allocates no pixel buffer and filled/textured rendering uses at most a region's
A8 mask.

`part.mask(p)` ignores fill, texture and active clip, and does not draw. Region
sources return the shared raster pipeline's A8 with placed mapping. A8 source
buffers are reused without copying. RGBA-backed sources materialize alpha in a
cropped A8 buffer covering the cached original positive-alpha bbox; source D4
is honored by maskCoverage. The returned mapping describes the effective part
D4 and translation in target scale. Holes and soft alpha are retained exactly.

No global keyword is reserved. The source builtin `part.draw(p)` has one
argument and draws a dynamic part. A static import binds its own seed/at call
through its alias, and an import alias cannot be `part` or any other builtin
namespace. The static wire instruction `part.draw name [kind]` is 0xA0; the
dynamic wire mnemonic is `part.draw.dynamic` (0x67).

In the language description, the optional `source_rules.dynamic_parts`
describes the pinned instance/view/render policy. Creation has a conservative
generation-state effect summary. Dynamic drawing advertises canvas writes and
part-render argument checks, including required appearance. The normative
runtime checks above are authoritative, including the execution-wide creation
limit and empty raster rejection. Asset constants and generic handle
containers cannot hold parts.

### 1.4 Reference matrix

[317 vectors](../tests/fixtures/dynamic-parts.json) cover every source/part
D4 pair for A8, RGBA and RGBA-backed masks; geometry includes an asymmetric
holed rectangle and a triangle with negative/fractional coordinates. Cases
include anisotropic and fractional scales, exact half-pixel anchors, negative
placement, repeated absolute placement, all appearance choices, empty/soft
clips, transparent colors and backgrounds with hidden RGB.
Of these, 42 geometry cases cover all D4 under unchanged 2×3 and
0.75×1.25 targets, matching texture grids and unplaced geometry selecting a new
target grid. Six failing raster cases ensure those sources keep their intrinsic
scale.

The [independent JS oracle](../tests/reference/dynamic-parts-reference.js) uses
explicit signed matrices, point-in-ring sampling, exact integer composition
and a naive per-pixel texture search. It imports no runtime, geometry output,
D4 helper or compositor. Analytical centroids include the subtracted hole.
All sixteen geometry subpixel samples and complete RGBA canvases are compared,
as are A8 storage/mapping, f32 metadata and binary64 original-frame bits.

Each vector stores its source and retained arena bytes and a SHA-256 over the
full RGBA canvas; the oracle derives the complete metadata, A8, creation and
release records, and the fixture's `reference_sha256` pins them. The byte counts are
implementation regression pins, **not** an independent oracle. Native and WASM
internal probes compare complete records and actual canvases, including those
bytes. In a packaged run without probes, only the public API executes; the
reference still validates the stored records. Reports distinguish these.

The public gate executes 81 raster cases through imported source/texture
layers, A8 algebra, source D4, helper passing and choices, metadata, appearance,
placement, draw/mask, clipping and both compositors. Each case uses all eight
optimization/debug/compression settings, IPA/IPDIS and formatter round trips.
It compares full native/WASM RGBA and output bits. All 16 instructions have
dead-function aux/operand and every-argument type mutations. Failure cases
publish no image. The authored [tiles](../examples/language/dynamic-tiles.ips)
use a single shared texture at 128×96.

`dynamic_parts_probe` is a test-only executable (native/WASM), not a C ABI or
SDK export. Its eighteen arguments are source kind, rot/mirror_x/mirror_y,
position f32 bits, appearance, raw X/Y scale bits, original D4, original pixel
origin X/Y, clip, composition, background, mask/draw mode, virtual occupied
quota and placement mode. Source/texture/clips are prepared before the virtual
quota is occupied; creation and all subsequent operations are charged. Mask
storage remains retained while draw runs. Virtual quota and all actual
resources are released before reporting `released=0`.
Placement modes 0/1/2 mean original/absolute/repeated absolute; mode 3 keeps
the original anisotropic target during place, and mode 4 changes the target
axes before using unplaced geometry.

### 1.5 Limits, argument effects and lifetime

The generation counter never decreases when a view is dropped. Public optimized
and unoptimized programs discard 255 instances, create ID 255 and then create
an empty collection without consuming an ID; the next nonempty creation traps.
An oversized bulk request fails before allocating/publishing its collection.
512 repetitions of get/fill/texture/place, including mask/draw, preserve IDs and
old views. A separate [source fixture](../tests/fixtures/dynamic-parts-arguments.ips)
marks all 24 argument evaluations with RNG and output effects: reversed named
arguments still execute once in signature order, including all creation
overloads and metadata calls.

Actual immutable views retain geometry, texture and A8 after execution/program
destruction and another generation. The old data is not replaced by later
generations. Transient/persistent heap-failure injections exercise twelve
creation, bulk, appearance, place, mask, draw and combined paths. Failed creation
does not consume IDs; all completed allocations and quota charges are refunded
after unwinding. Failed VM generations expose no image/result.

The internal probe measures from the arena state after source preparation.
These exact operation thresholds, pinned by the fixture's
`resource_boundaries`, pass in both native and WASM; one less available arena
byte traps without a partial record. The already-created source, texture and
clip bytes are additional, and the first mask remains retained while draw runs.
These are charged logical arena bytes, not RSS or a general benchmark.

| Probe case | Additional arena bytes needed |
| --- | ---: |
| `scaled-geometry-0-6` | 3056 |
| `matrix-3-6-3` | 656 |
| `matrix-2-1-6` | 768 |

Image and point-output paths also execute both authored examples through the
checked C API and Python; typed part results are defined by
[part exports](#2-part-exports).

## 2. Part exports

Part exports add generation results to [dynamic parts](#1-dynamic-parts).
All header/output reserved bytes are zero. There is no generated-result
serialization.

### 2.1 Declaration, validation and append

`output list part name` is a host slot, in the root-then-static-instance
[slot order](format.md#43-output-slot-numbering). `part` is contextual.
Singular `output part`, reading a slot as an expression, and `list<part2d>`
are invalid. An assignment evaluates its `part2d` once, then appends an
immutable snapshot; it does not draw or consume RNG. Rendering does not
append. Empty slots are present with zero entries.

Wire [output kind](format.md#42-output-entries-structured-output-slots) **3**
is list-only. Instruction **0x69 `out.list.part`**, zero aux and a u16 global
slot operand, pops one `part2d`. Kind, list flag, slot index, operand type and
asset ownership are checked before execution, including dead functions.

| Opcode | Mnemonic | Stack |
| --- | --- | --- |
| 0x69 | `out.list.part` | part2d → void (append to list-part slot operand) |

Output kind 3 means a part snapshot list; kinds 0 (point), 1 (rect) and 2
(circle) are the geometry outputs. IPA infers root/part function owners when
part slots require section 10; explicit `owner:` declarations identify
helpers belonging to a static asset. Root-only hand assembly needs no redundant
owner declarations.

Every generation permits **256 appended records across all slots**, independent
of the 256 instance creations. Re-exporting one ID consumes records, not IDs.
Neither counter is reset by static calls or dropping handles. Overflow traps,
without publishing a partial successful result.

Programs declaring part slots include the section 10 function-owner table of
[internal resource exports](format.md#32-internal-resource-exports) even if
they have no internal mask/layer exports: a zero resource count is permitted
exactly when part outputs exist. Function/part owners, direct static child
calls and same-owner helper calls follow that ownership validation. A part
output can be written only by its asset/helpers.

### 2.2 Snapshot coordinates and storage

`NamedOutput::partSnapshots()` returns typed C++ `OutputPart` records. Each
contains an immutable part view, slot-local append `index`, effective D4,
integer pixel translation, source and root pixel scales, center and bounds.
The part view supplies instance/source IDs, original anchor/frame, region with
holes or A8/RGBA source, original raster mapping, and absent/fill/texture
appearance. Region/mask exports without appearance are valid. Fill alpha,
soft shape alpha, hidden RGBA and texture mapping are retained unmodified.

For original geometry point q, root pixels are
`linear_D4(q * sourceScale) + translation`; divide by targetScale for root
asset coordinates. A raster's original surface mapping is applied to its
continuous pixel edges before this affine mapping; sampling uses the separate
D4 pixel-index rule. Textures are sampled in original source coordinates.
There is no resampling, contouring, per-vertex rounding, clipping or implicit
appearance materialization during append.

At append, each enclosing [static call](format.md#103-output-coordinates)
composes its D4 about its **pixel edge extent** and adds its already-rounded
blit origin. Metadata is then computed once in binary64 and converted to
finite f32. This describes the effective
root placement even for nested rotated imports and unequal scales. A later
call, draw or view mutation does not revisit previous entries. Unplaced vector
sources select the current target grid; explicit placements/rasters retain
their exact mapped source grid, as in dynamic drawing.

One nonempty slot table costs a 128-byte arena header plus 32 allocation bytes
and **128 bytes per reserved record**. Append capacity doubles deterministically;
old and new capacity are both charged during reallocation. Immutable source
views, geometry and pixels are shared and charged once. First append publishes
its table only after successful allocation. `result()` shares snapshot tables;
`takeResult()` moves them. Both retain resources after VM/program destruction
and subsequent generations; the last result/reference releases them.

Legacy float/JSON result paths explicitly reject programs/slots with this
kind instead of inventing empty float arrays. Typed host queries are the
generation-result contract. All seven maintained bindings expose this result;
see the [host integration guides](../docs/execution-limits.md).

### 2.3 Checked C result queries

The checked C API has separate sized slot/snapshot/resource/ring/region
descriptors, capabilities for typed parts and resource queries, and checked
unsupported status 6 / reason 4008. The
[host contract](../docs/c-api-part-outputs.md) defines fields,
source/appearance mapping, borrowed buffers, host copies and legacy
compatibility checks. There is no generated-result serialization.

Checked generation of any program declaring a part slot requires
`options.flags & IPROP_GENERATE_PART_OUTPUTS`, after negotiating its capability.
Absent/incomplete/zero flags yield E_UNSUPPORTED before VM/result allocation.
This also prevents a checked caller that does not request part outputs from
reaching its void legacy image accessor with an unrepresentable result. The
flag is valid for programs without part slots; unknown bits fail E_ARGUMENT.

Resources receive deterministic result-local IDs 1..N by first encounter in
global slot/append order, source before texture; zero means absent. Stores
are deduplicated by identity, not content or address-sorted order. Geometry
queries expose original ordered outer/hole rings and region metadata; raster
queries expose exact tight A8/RGBA8 bytes and source scale. Snapshot mappings
are separate from stores. Queries enumerate at most 512 sources in bounded
scratch, without heap allocation, copying topology or materializing masks.
The C adapter moves the immutable slot tables; its nonempty-slot reference
index fits the 128-byte record accounting allowance and retains no extra
pixel/vertex buffers.

### 2.4 Ownership and failure evidence

`capi_part_result_contracts` exercises descriptor/capacity/error/resource
checks, including unaligned prefixes and future tails for all five sized
records. Allocator failure remains armed during successful and invalid queries;
none allocates. 256 snapshots retain 512 distinct stores even when every byte
is identical; shared RGBA source/texture/alpha views use the same resource ID.
Pointer identity and weak references prove retention without hidden pixel copies
and final release; explicit host copies survive result destruction.

`capi_part_result_failures` injects transient/persistent allocation failures
across first append, growth, C++ result transfer, C packing and checked generation.
Failed first append publishes no table; failed growth preserves the previous
record and counter; failed generation preserves the host output handle. All
paths return to their original live-allocation and arena counts after cleanup.
First append needs 288 additional logical bytes; growth from capacity 1 to 2
needs 288 at peak while the old 160-byte allocation remains live. Each threshold
succeeds exactly and traps at one less byte, without a partial append. These
are operation-local quota boundaries, not RSS or whole-generation totals.

### 2.5 Placement, export order and static calls

The independent C++ matrix runs 4,096 generations: all eight dynamic D4 values
and all pairs of enclosing static D4, four target grids (including unequal and
fractional scales), optimized and unoptimized. Explicit signed formulas use
pixel **edge** extents, rounded static canvas sizes/origins and four transformed
bbox corners; they do not call runtime D4/placement helpers. Every center/bbox
f32 bit, effective D4/translation and source/target scale is checked. Source
geometry, raster alpha and appearance remain shared. The additional tests cover
render-only/export-only, different append/draw orders, repeated draw, empty
clips, no appearance, repeated static calls with/without a write, IDs across
imports and the shared export cap.

`part_exports_probe` is a test-only full-result observer, not an installed
serializer or binding. Native compares every declaration/owner, snapshot field,
float bit, RGBA byte, geometry ring/hole/metadata and resource byte/view/copy
against checked C API after program destruction. WASM executes the same
program and emits the same observations for conformance. The
[nested](../tests/fixtures/part-exports-nested.ips) case includes empty root/middle
and uncalled tail slots plus an uncalled import without outputs; stored slot
owners are `[0,2,3,3,4]`. The
[order](../tests/fixtures/part-exports-order.ips) case exports q/p/q while drawing
p/q/p: all records have one instance ID, while the two colored image pixels
are exactly `[18,52,86,192]` and `[255,238,204,64]`. Alpha is applied once for
default RGBA and once per shape/appearance boundary for the fill override.

### 2.6 Semantic digests and complete gate

Seven semantic-digest cases in the [fixture](../tests/fixtures/part-exports.json)
cover complete geometry/holes, soft A8/RGBA, 256 records/512 distinct stores,
empty slots, nested imports, render order, original raster/texture D4 7 at
`(-5,4)`, and region indices 0/1/2 sharing one store. These are test
observations, not a public result format.

The full gate executes 604 native/WASM pairs (1,208 complete observations) with
checked C API comparison and missing-opt-in rejection for every native case.
All eight compiler configurations, 28 IPA/IPDIS and seven formatter round-trips,
six runtime traps, 30 malformed programs and eight compiler diagnostics are
checked. Failed generations publish no result.

C99 clients opt in explicitly, including with a valid eight-byte options
prefix; incomplete/absent flags cannot request the feature.

The public web package has no result probes. Its gate verifies compile/load,
validation and round trips, reads typed parts through the public WASM binding
and checks that 57 legacy JSON requests are rejected as unsupported. Full
native/WASM/C API data is tested separately.
