# Noise and noise masks

This document defines the scalar noise instructions `noise.cell2`,
`noise.cell_id`, `noise.warp_vec` and `noise.fbm_config` with their Worley,
configurable fBm and coordinate-warp kernels, and the `noise.mask`
instructions, which sample a noise kernel into an A8 mask. The hash, cell
jitter, gradient, fBm and ridge kernels they build on are defined in
[format §12.10](format.md#1210-gradient-and-cellular-noise), value noise in
[format §12.4](format.md#124-noisex-y-seed).

## 1. Instructions and language calls

Inputs below are listed deepest first; aux is zero and the unused operand
has `OperandKind::None` behavior (ignored by the VM; tools emit zero). All
four instructions are pure seeded computations, may trap with `NumericRange`,
consume no stream draws, and can be evaluated by the constant evaluator.
Scalar and vec2 forms share the same instruction after extracting x and y
once in signature order.

| Opcode | Mnemonic | Stack inputs | Result | IPS call |
| --- | --- | --- | --- | --- |
| 0xDF | `noise.cell2` | f32 x, f32 y, i32 seed | f32 | `noise.cell2(x,y,seed)` / `noise.cell2(p,seed)` |
| 0xE0 | `noise.cell_id` | f32 x, f32 y, i32 seed | i32 | `noise.cell_id(x,y,seed)` / `noise.cell_id(p,seed)` |
| 0xE1 | `noise.warp_vec` | f32 x, f32 y, f32 amount, i32 seed | vec2 | `noise.warp_vec(x,y,amount,seed)` / `noise.warp_vec(p,amount,seed)` |
| 0xE2 | `noise.fbm_config` | f32 x, f32 y, i32 octaves, f32 lacunarity, f32 gain, i32 seed | f32 | `noise.fbm(x,y,octaves,lacunarity,gain,seed)` / `noise.fbm(p,octaves,lacunarity,gain,seed)` |

The catalog lists the four `noise.fbm` overloads in this order:
`noise.fbm(x,y,octaves,seed)` and `noise.fbm(p,octaves,seed)` with opcode
0x8A, then the two overloads above with opcode 0xE2. Nonzero aux is invalid on
all fixed instructions, including in unreachable code.

Constant evaluation uses the same bounded kernels; no runtime sample is
emitted for folded calls. Failed generation exposes no successful result.

## 2. Arithmetic and domains

Each arithmetic operation below rounds to binary32; contraction is disabled.
The hash and jitter formulas, gradient table, interpolation and octave seed
salt `0x9e3779b9` are exactly those of
[format §12.10](format.md#1210-gradient-and-cellular-noise). Integer seed
products and additions wrap modulo 2^32.

### 2.1 Worley F1, F2 and winner

Require finite x/y with floors in `[-16777214,16777214]`, then scan cy from
`floor(y)-2` through `floor(y)+2`, and cx from `floor(x)-2` through
`floor(x)+2`. Jitter clamps a rounded upper endpoint with
`nextafter(coordinate,-infinity)`; origins must be exactly representable.
For each distinct source cell compute `rx=px-x`, `ry=py-y`, and
`d=sqrt(rx*rx+ry*ry)` in this order. Do not sort squared distances or
postpone sqrt: rounding can create an observable tie.

Initialize F1/F2 to positive infinity. If `d<F1`, move F1 into F2, then set
F1=d and winner=`cellHash(seed,cx,cy)`. Otherwise if `d<F2`, set F2=d.
An equal F1 therefore counts as the second distance, without replacing the
winner. Ascending `(cy,cx)` determines ownership. `cell_id` reinterprets the
winner hash bits as signed i32, with collisions allowed. All 25 candidates
are visited in a single scan. `noise.cell` returns F1 from this kernel,
with the arithmetic and traps of format §12.10.

The three equal-distance witnesses in the
`tests/fixtures/compatibility.json` vectors have winners
`(0,0)` rather than `(1,0)`; their IDs are therefore `hash32(seed)`.

### 2.2 Configurable fBm

Validate lacunarity first (finite, `0<lacunarity<=8`), then gain (finite,
`0<=gain<=1`), reporting `fbm lacunarity out of range` / `fbm gain out of range`.
Clamp octaves to 1–8. If gain compares equal to zero, sample exactly one
octave, including for negative zero; otherwise sample the clamped count.
Start sum=0, total=0, amplitude=1, frequency=1. In ascending octave index i:

```text
g = grad(x*frequency, y*frequency, seed + u32(i)*0x9e3779b9)
sum = sum + amplitude*g
total = total + amplitude
amplitude = amplitude*gain
frequency = frequency*lacunarity
result = sum/total
```

Every performed gradient sample validates each scaled coordinate as finite
with floor in `[-2147483648,2147483646]`. Zero amplitude caused by later
underflow does not skip samples; only the explicit gain-zero path does.
Frequency underflow to zero is valid. Lacunarity 2 and gain 0.5 give the bits
and domain checks of `noise.fbm` (0x8A), which is a separate instruction.

### 2.3 Coordinate warp

Validate finite amount first (`warp amount out of range`), then x/y in the
base gradient domain. If amount compares equal to zero, return x/y bits
without any arithmetic, offset or samples. This accepts a base-domain point
whose unexecuted higher octaves or offset would have failed. It still rejects
invalid base coordinates. Otherwise compute, in order:

```text
qx = noise.fbm(x, y, 4, seed)
qy = noise.fbm(x + 3.7f, y + 9.1f, 4, seed)
wx = x + amount*qx
wy = y + amount*qy
```

Validate wx, then wy in the base gradient domain and return `{wx,wy}`.
Each performed inner octave also validates its scaled coordinates. There
is no outer fBm and thus no validation of hypothetical outer octaves.
Coordinate-domain failures report `noise coordinate out of range`.
The scalar `warp` of format §12.10 computes all three fBms, even at zero
amount, with the order of checks defined there. It does not call `warp_vec`.

## 3. Noise masks

The two mask instructions sample one of the noise kernels into a standard A8
mask ([format §31](format.md#31-coverage-masks-clip-scopes-and-disk-morphology)).

| Opcode | Mnemonic | Stack inputs, deepest first | Result |
| --- | --- | --- | --- |
| 0xE3 | `noise.mask` | vec2 origin, vec2 size, i32 kind, vec2 frequency, f32 threshold, i32 seed | mask |
| 0xE4 | `noise.mask_config` | vec2 origin, vec2 size, i32 kind, vec2 frequency, f32 threshold, i32 seed, i32 octaves, f32 softness, i32 comparison, f32 warp_amount | mask |

Aux must be zero. Unused u16 operands have `OperandKind::None` behavior
(ignored by the VM; tools emit zero). The IPS name is `noise.mask` for both
overloads. Arguments evaluate once in signature order, including named calls.
The result depends on generation scale and resources, so it is never folded
or accepted in asset constants. It has no intrinsic RNG/canvas/output writes.

### 3.1 Parameters and validation

Kinds are consecutive i32 constants: `noise.mode_value=0`, `mode_grad=1`,
`mode_fbm=2`, `mode_cell=3`, `mode_cell_edge=4`, `mode_ridge=5`. Comparisons
are `noise.above=0`, `noise.below=1`. Other integers trap. These namespace
constants may themselves be used in scalar asset constants and expressions.

Validation order is rectangle, kind, frequency, threshold, octaves, softness,
comparison, warp amount, target scale, raster bounds, memory, then
sampling in increasing target pixel y and x. All numeric failures use
`NumericRange`. The local rectangle needs finite origin and positive finite
size; binary32 `end=origin+size` must be finite and strictly greater than
origin on both axes. Frequency and target scale must be finite and positive.
Threshold and warp amount must be finite. Octaves must be 1–8 in every mode
(no clamping). Softness must be finite and nonnegative; either sign of zero
has the hard-threshold behavior. The short call supplies 4, 0, above, 0.

### 3.2 Raster and field

All arithmetic below is binary32 in the written order, without contraction,
except conversion of already-rounded raster edges to exact integer bounds.
The buffer bounding box uses `left=floor(origin.x*scale.x)`,
`top=floor(origin.y*scale.y)`, `right=max(left+1,ceil(end.x*scale.x))` and
`bottom=max(top+1,ceil(end.y*scale.y))`. Its last pixels and placement fit i32;
positive width/height fit i32. Unrepresentable bounds trap. Tiny rectangles
can have a transparent one-pixel buffer when they contain no pixel centers.
No clipping against the active canvas, active clips or existing alpha occurs.

The view has identity D4 and origin `(left,top)` in target pixels. Its A8
buffer records the active raster scale, without allocating RGBA storage.
For target integer pixel `(px,py)`, the local center is
`((f32(px)+0.5)/scale.x,(f32(py)+0.5)/scale.y)`.
Only centers in `[origin.x,end.x) × [origin.y,end.y)` are sampled; other buffer
bytes are zero. Multiply the center by frequency componentwise. Origin only
crops this field; it adds no phase offset. Negative and off-target coordinates
are sampled like all others.

For nonzero warp amount, apply the exact `noise.warp_vec` kernel to those
scaled coordinates before the selected scalar sample. Zero skips that kernel
entirely, including its gradient-domain validation. Then sample the
value, gradient, fBm, Worley F1, Worley F2−F1, or ridge kernel. F2−F1
uses one shared 25-candidate scan. fBm/ridge use the declared octaves and the
amplitude/frequency/seed arithmetic of format §12.10. The other modes ignore
octaves after validation. Value noise additionally guards both coordinates in
the gradient lattice domain before calling the value kernel of format §12.4.
Every actually performed gradient/Worley/warped sample uses its documented
domain checks; finite multiplication inputs can still overflow or leave that
domain.

For zero softness, alpha is 1 iff `value>=threshold` for above, or
`value<=threshold` for below. Both include equality. For positive softness:
`t=clamp((value-threshold)/softness+0.5,0,1)`,
`a=t*t*(3-2*t)`, then alpha is a for above, `1-a` for below.
A8 is `floor(alpha*255+0.5)`. No supersampling or edge antialiasing is added.

### 3.3 Resources and integration

The shared 64 MiB resource arena charges `128+width*height` bytes,
including the complete off-target bounding box. Immutable buffers are shared,
released on the last reference, and may survive VM completion through exports.
The result is an ordinary mask: there is no field object, geometry or IPS
lowering loop. Paint, clips, algebra, offset, morphology, blur and exports use
the ordinary mask paths, including their scale checks and D4 mapping rules.

These bytes are reserved before allocation and sampling; insufficient memory
traps before any result is pushed. A later sample-domain trap releases the
provisional buffer. A failed VM publishes no successful image, mask or
resource export.

## 4. Conformance

The vectors in `tests/fixtures/noise.json` pin exact argument
and result encodings. An independent binary32 JS reference recomputes them,
including sorting Worley candidates rather than sharing the runtime's scan.
The runner `backends/html5/test/noise-conformance.js`
checks runtime scalar/vec2 calls, constant scalar/vec2 calls, compiler
configurations, assembly roundtrips, boundary traps and malformed bytecode
on native and WASM. Native tests in `tests/math/noise_extensions_test.cpp`
also check clamping, recurrence, signed zero and evaluation order.

`tests/compiler/noise_masks_test.cpp` exercises scalar/manual equivalence,
validation, mapping, integration, lifetimes, argument order and failed results.
`backends/html5/test/noise-mask-reference.js` independently models binary32
sampling and A8. `tests/fixtures/noise-mask.json` pins its images.
`backends/html5/test/noise-mask-conformance.js` checks them against native and
WASM, with optimizer/debug/compression round trips and malformed bytecode.
