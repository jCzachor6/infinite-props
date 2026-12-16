# Normal and material maps

A draw asset can publish images beside its main image for a host that lights
the prop: a **normal map**, which gives every pixel a surface direction, and
**material maps**, such as roughness, metallic or emission. Each comes from a
layer output whose record in the
[resource-export table](format.md#32-internal-resource-exports) names an
**image kind**. This document defines the kinds, how a pixel stores a
direction, the buffers that hold directions, the instruction `surface.normal`
(0x6A) that turns height into directions, the image outputs and their
publication, the normal map that a host can ask the runtime to derive, and
the host results. It builds on
[shared render targets](format.md#29-shared-render-targets-and-captured-layers),
[masks](format.md#31-coverage-masks-clip-scopes-and-disk-morphology),
[resource exports](format.md#32-internal-resource-exports) and
[Gaussian blur](format.md#35-gaussian-blur).

## 1. Kinds

| Kind | Image kind | Layer | Background | Published |
| --- | --- | --- | --- | --- |
| normal | 1 | direction | `(128, 128, 255, 255)` | the composite: a direction |
| roughness | 2 | colour | `(255, 255, 255, 255)` | red of the composite in R, G and B |
| metallic | 3 | colour | `(0, 0, 0, 255)` | red of the composite in R, G and B |
| ao | 4 | colour | `(255, 255, 255, 255)` | red of the composite in R, G and B |
| emission | 5 | colour | `(0, 0, 0, 255)` | the composite's R, G and B |
| transmission | 6 | colour | `(0, 0, 0, 255)` | red of the composite in R, G and B |
| subsurface | 7 | colour | `(0, 0, 0, 255)` | red of the composite in R, G and B |
| thickness | 8 | colour | `(255, 255, 255, 255)` | red of the composite in R, G and B |
| clearcoat | 9 | colour | `(0, 0, 0, 255)` | red of the composite in R, G and B |
| clearcoat_roughness | 10 | colour | `(255, 255, 255, 255)` | red of the composite in R, G and B |
| specular | 11 | colour | `(255, 255, 255, 255)` | red of the composite in R, G and B |
| anisotropy | 12 | direction | `(128, 128, 0, 255)` | the composite: a direction and a strength |

The **layer** is the encoding of the layer an output of the kind takes
([direction buffers](#3-direction-buffers)). The **background** is the value
that changes nothing: flat, fully rough, not metal, unoccluded, dark, opaque,
no scattering, the full thickness, no coat, a matt coat, the usual
reflection, no stretch. A map published as red in R, G and B holds one linear
value from 0 to 255 that a host samples without a transfer function. Emission
is a colour encoded like the main image's colours. Normal and anisotropy
images hold directions in the [direction encoding](#2-direction-encoding).
Every kind after the normal map is a **material map**.

### 1.1 Anisotropy

An anisotropy map holds the direction along which highlights stretch and
their strength, the texture of glTF's `KHR_materials_anisotropy`: R and G a
direction in the [direction encoding](#2-direction-encoding) (x rightward, y
upward) and B the strength from 0 to 255. As its output takes a direction
layer, a part's map turns and mirrors with the part as a normal map does:
[painting a direction layer](#31-painting-a-direction-layer) re-orients R and
G and keeps B. `color.anisotropy` ([source language](#8-source-language))
stores a direction and a strength.

## 2. Direction encoding

A **direction** is a unit vector `(x, y, z)` in the tangent space of the image:
x grows rightward, y grows **upward** on the displayed image and z points
toward the viewer. One RGBA8 pixel stores it as

```
byte(v) = floor(min(128 + 127.5*v, 255))      for v >= 0
byte(v) = 255 - byte(-v)                      for v < 0
R = byte(x)   G = byte(y)   B = byte(z)
```

computed in binary64. This is the nearest stored value with ties away from
zero, so a component and its negation are exact complements; zero, including
negative zero, is 128. The flat direction `(0, 0, 1)` is `(128, 128, 255)`.
A reader decodes a byte as `b/127.5 - 1`; `255 - b` is therefore the exact
negation of a component, and no byte decodes to exactly zero. Stored data is
linear: it is not a colour and has no transfer function.

Source coordinates keep y downward, like every other `.ips` coordinate.
`color.normal(x, y, z)`, `color.anisotropy(x, y, strength)` and the height
kernel below convert to the stored y-up convention themselves.

## 3. Direction buffers

A surface buffer has an **encoding**: `colour` or `direction`. The encoding
is a property of the buffer, like its format and raster scale; it is not
part of the `layer` type and has no descriptor. A direction buffer is RGBA8,
straight alpha, and its alpha is coverage.

| Producer | Result encoding |
| --- | --- |
| `layer.begin` with aux 3 | direction |
| `surface.normal` (0x6A) | direction |
| `layer.blur` | the encoding of its input |
| the surface a regional draw paints a normal or anisotropy map on (§6) | direction |
| every other buffer, including part canvases and the root | colour |

`layer.begin` aux 3 selects a direction capture. It behaves exactly as aux 2
(source-over) and marks the captured buffer. Values 0–2 select the modes of
[captured layers](format.md#29-shared-render-targets-and-captured-layers);
any other value fails validation, also in unreachable code.
`surface.paint` and `surface.paint.mask` mode operands accept only 0–2.
Primitives, paints and part blits write a direction capture with their
ordinary source-over kernel: the capture stores whatever bytes are drawn.
`weather` traps with `RuntimeViolation` (`weather cannot run in a direction capture`)
when the active target is a direction capture, before it visits any pixel.

### 3.1 Painting a direction layer

`surface.paint` of a layer whose buffer is a direction buffer applies the
view's D4 kind to the vector of every source pixel as well as to its position.
With `c(v) = 255 - v`, the pixel `(R, G, B, A)` is painted as:

| Kind | Transform | Painted `(R, G)` |
| ---- | --------- | ---------------- |
| 0 | identity | `(R, G)` |
| 1 | rotate 90° (counterclockwise) | `(c(G), R)` |
| 2 | rotate 180° | `(c(R), c(G))` |
| 3 | rotate 270° | `(G, c(R))` |
| 4 | mirror x | `(c(R), G)` |
| 5 | mirror y | `(R, c(G))` |
| 6 | transpose | `(c(G), c(R))` |
| 7 | anti-transpose | `(G, R)` |

B and A are unchanged. The table is the linear part of the pixel mapping of
[part transforms](format.md#101-part-transforms) acting on `(x, -y)`; the
eight rows form an exact group action on bytes, so composed views agree with
their composition. The re-oriented pixel then takes the path of every paint:
the legacy mode's skip of zero-alpha source pixels, D4 pixel mapping, integer
origin, bounds, clip coverage and the active or explicit compositor. Visit
order is that of an ordinary paint. The destination's encoding is not
consulted.

The return blit of a part canvas and `surface.paint.mask` paint colour
sources and never re-orient. A dynamic part cannot hold a direction layer:
`part.create.layer` and `part.texture` trap with `RuntimeViolation`
(`dynamic parts do not support direction layers`) after their handle and
format checks. A mask that views a direction buffer is ordinary
coverage.

## 4. Height to directions (`surface.normal`, 0x6A)

| Opcode | Mnemonic | Aux | Stack |
| --- | --- | --- | --- |
| 0x6A | `surface.normal` | 0 | `[layer, f32 depth, f32 smoothing] -> [layer]` |
| 0x6A | `surface.normal` | 1 | `[mask, f32 depth, f32 smoothing] -> [layer]` |

The operand is zero; aux above 1 fails validation, also in unreachable code.
The instruction draws nothing, reads no RNG and leaves its receiver unchanged.

Checks, in order: `smoothing` finite and in 0–64, else `NumericRange`
(`normal smoothing must be finite and in 0..64`); `depth` finite and not
negative, else `NumericRange` (`normal depth must be finite and nonnegative`);
the receiver assigned and its view valid, as for blur (a mask receiver need
not match the active target's scale); a layer receiver must be a colour
buffer, else `RuntimeViolation` (`normal needs a height layer, not a direction layer`).

Let the receiver's buffer be `W × H`. All arithmetic below is binary64
without fused multiply-add. The raster scale is not consulted: the result
depends on the stored bytes alone.

1. **Height.** For a mask, `h = coverage` (the A8 byte, or the alpha of an
   RGBA8 view). For a layer, `h = (R * A) / 255.0`. Coverage `a` is that
   mask byte or the layer's `A`.
2. **Smoothing.** With `smoothing > 0`, filter the height plane with the
   Gaussian of [blur](format.md#35-gaussian-blur): radius
   `r = ceil(3 * smoothing)`, the same normalized weights, horizontal then
   vertical passes accumulating from zero in increasing offset order,
   nearest-edge repetition, no intermediate rounding. Zero skips this step.
3. **Slope.** With nearest-edge repetition,
   `gx = (h[x+1,y] - h[x-1,y]) * 0.5` and `gy = (h[x,y+1] - h[x,y-1]) * 0.5`.
4. **Direction.** `k = depth / 255.0`; `vx = -(gx * k)`, `vy = gy * k`,
   `len = sqrt((vx*vx + vy*vy) + 1.0)`; the pixel is
   `(byte(vx/len), byte(vy/len), byte(1.0/len), a)`.

`depth` is the height of full coverage and `smoothing` a sigma, both in the
receiver's raster pixels, as blur's sigma is. Relief is therefore authored
for the asset's raster, like blur and stroke thickness: a size override keeps
the pixel width and slope of a rounded edge. The result is a new direction
buffer with the receiver's dimensions and raster scale, viewed through the
receiver's placement and D4. Vectors are in the buffer's own axes; painting
re-orients them as above.

## 5. Image outputs

The `u16` at offset 10 of a resource-export record is its **image kind**
([format](format.md#32-internal-resource-exports)): 0 for an ordinary mask or
layer slot, or one of the kinds of §1. Any other value fails loading with
`InvalidMetadata` (`unknown resource export image kind`). A record with an
image kind must have type descriptor `layer` (`a normal output must be a
layer export`, `a material map output must be a layer export`), and an owner
has at most one record of each kind (`an asset declares more than one normal
output`, `an asset declares more than one material map of a kind`).

`out.layer` and `part.get.layer` address an image slot as any layer slot. A
write checks, after the handle checks, that the layer has the encoding its
kind takes, and traps with `InvalidOutput` otherwise: `KIND output needs a
direction layer` for normal and anisotropy, and `KIND output needs a colour
layer, not a direction layer` for the others, where `KIND` is the kind's
name. Mapping, ownership and the part-output register are those of any other
layer slot.

## 6. Publication

When execution completes successfully, the runtime publishes the root's
image slots **by kind**, in the order of §1, whatever the order of the
records. A slot that was never written publishes nothing. Each published
image is named by its record and has the root canvas's dimensions. It starts
as its kind's background in every pixel, and the slot's layer is painted
onto it once with the source-over kernel and no clips; a direction layer is
painted by the rules of [painting a direction layer](#31-painting-a-direction-layer).
For a kind published as red in R, G and B, every pixel is then replaced by
`(R, R, R, 255)` of the composite. Alpha is therefore 255 in every pixel,
uncovered pixels keep the background, and partial coverage interpolates bytes
without renormalizing a direction.

With a [host mesh](format.md#37-mesh-region-contracts), a regional draw may
write any of the root's image slots. A write there replaces the slot only for
that draw. When the draw ends, a written slot becomes an image-size layer:
the layer it held before (none: transparent), painted source-over, with the
written layer drawn on the regional canvas and mapped over the region's texels
as the canvas is (format §37.3), composited source-over; texels outside the
region keep the earlier layer. A normal or anisotropy sample is turned with
its triangle first (§6.1), and the layer is a direction layer. An unwritten
slot keeps its earlier layer. A write in `draw { }` replaces the slot as
without a mesh, so draw blocks combine in source order.

A [derived normal image](#91-derived-normal-map) is published only when no
authored normal image was, and is inserted first, so a normal image is
always at index 0.

Publication is part of result packing. It polls for
[cancellation](cancellation.md) as the paint does, and a cancellation during
it fails the generation: no image is published. Slots owned by parts are
never published; a parent reads them and paints or assigns them.

### 6.1 Turning directions over a region

A direction a regional draw writes lies on its canvas, and a triangle of the
region carries it into the image as it carries the canvas. Take the
triangle's corners in index order, the last two swapped when `d` below would
otherwise be negative: corner `i` lies at atlas pixel `Pi` (format §37.3) and
has local UV `Li`, on a canvas of `w × h` pixels. In binary64, each operation
rounded as written:

```
e1 = P1 - P0                              e2 = P2 - P0
f1 = ((L1.u - L0.u)*w, (L1.v - L0.v)*h)   f2 = ((L2.u - L0.u)*w, (L2.v - L0.v)*h)
d   = e1.x*e2.y - e1.y*e2.x
Kxx = (f1.x*e2.y - f2.x*e1.y) / d         Kxy = (f2.x*e1.x - f1.x*e2.x) / d
Kyx = (f1.y*e2.y - f2.y*e1.y) / d         Kyy = (f2.y*e1.x - f1.y*e2.x) / d
```

`K` is the derivative of the triangle's map from atlas pixels to canvas
pixels, y downward. Each texel's sample (format §37.3) is turned once, before
it is composited:

1. A sample of zero alpha keeps its bytes, and so does one whose R and G are
   each 127 or 128: a lean the encoding cannot tell from none.
2. Otherwise `x = R/127.5 - 1` and `y = G/127.5 - 1`. A normal's lean is a
   slope and turns with the transpose of `K`, y flipped into pixel axes and
   back: `tx = Kxx*x - Kyx*y`, `ty = Kyy*y - Kxy*x`. An anisotropy direction
   lies along the surface and turns with the inverse of `K`: with `s = -1`
   when `Kxx*Kyy - Kxy*Kyx < 0` and `s = 1` otherwise,
   `tx = s*(Kyy*x + Kxy*y)` and `ty = s*(Kyx*x + Kxx*y)`.
3. `t = sqrt(tx*tx + ty*ty)`. When `t` is 0, the canvas triangle being a point
   or a line across the lean, R and G become 128. Otherwise
   `m = sqrt(x*x + y*y) / t`, R becomes `byte(tx*m)` and G `byte(ty*m)` of
   §2: the lean keeps its length.
4. B and A are kept: a normal keeps its z, an anisotropy direction its
   strength.

A triangle that scales the canvas evenly and turns or mirrors it gives the R
and G that [painting a direction layer](#31-painting-a-direction-layer)
through the same D4 kind gives, except that rule 1 keeps the middle bytes
where painting complements them.

## 7. Memory

The result of `surface.normal` costs `128 + 4*W*H` bytes of the generation
arena until its last handle expires. A scratch plane of `8*W*H` bytes and,
with smoothing, a ring of `8*W*r` bytes are charged for the duration of the
instruction and released on success and on every error. The combined memory
is checked before allocating; a failure publishes no result.

A regional draw's canvas of the image's size stands in for the image while
the draw runs and, like the image, is not charged to the arena; a canvas with
a stated size is charged as a part's canvas
([§37.2](format.md#372-draw-order-and-regional-draws)). A written map costs
one image-size surface (§6): the layer it held
is painted in place when it is unplaced, of the image's size and held by no
other value, and copied onto a new surface otherwise. A new surface is root
storage like the image, not charged to the arena, and a slot holds at most
one. A written layer is mapped from where it lies on the canvas, whatever its
placement and size, at no further cost.

## 8. Source language

The maps use no reserved word and no namespace of their own:

- `output KIND NAME`, for each kind of §1 (`output normal relief`,
  `output roughness gloss`): a singular declaration whose kind is contextual,
  as `part` is. An asset declares at most one output of each kind
  (`an asset declares at most one normal output`,
  `an asset declares at most one KIND map`), and none is a list. Each is
  assigned a `layer`, and a part's map is read as `alias.outputs.NAME`, as any
  layer output.
- `layer NAME(encoding=surface.normal) { ... }`: a direction capture (aux 3).
  `alpha=` and `encoding=` cannot be combined.
- `receiver.normal(depth)` and `receiver.normal(depth, smoothing)` on a
  `layer` or `mask`, optionally named `depth` and `smoothing`; the short form
  passes smoothing zero. Receiver, then depth, then smoothing evaluate once.
- `color.normal(x, y, z)`: three f32 arguments in asset coordinates
  (y downward). It is a source-level expansion into ordinary instructions:

  ```
  d = (x*x + y*y) + z*z                       // f32
  if d > 0 and d - d == 0:                    // positive and finite
      len = sqrt(d)
      result = rgb(stored(x/len), stored(-(y/len)), stored(z/len))
  else:
      result = rgb(128, 128, 255)

  stored(n):  b = i32(floor(min(128 + 127.5*abs(n), 255)))
              return n < 0 ? 255 - b : b
  ```

  with binary32 operations in the written order: `stored` is the
  [direction encoding](#2-direction-encoding) evaluated in f32 by those
  instructions. Arguments evaluate once, in order. Constant arguments fold to
  the same bytes; constant arguments with `d` zero or not finite, or with
  `z <= 0`, are compile errors.
- `color.anisotropy(x, y, strength)`: three f32 arguments, a direction in
  asset coordinates (y downward) and a strength from 0 to 1. It is a
  source-level expansion into ordinary instructions:

  ```
  d = x*x + y*y                               // f32
  if d > 0 and d - d == 0:                    // positive and finite
      len = sqrt(d)
      s = min(max(strength, 0), 1)            // maxNum and minNum: NaN gives 0
      result = rgb(stored(x/len), stored(-(y/len)), i32(floor(s*255 + 0.5)))
  else:
      result = rgb(128, 128, 0)
  ```

  with binary32 operations in the written order and `stored` as for
  `color.normal`. Arguments evaluate once, in order. Constant arguments fold
  to the same bytes; constant arguments with `d` zero or not finite, or a
  strength that is not finite or outside 0 to 1, are compile errors.

Known invalid `depth` and `smoothing` constants are compile errors; dynamic
ones trap as above. Whether a layer holds directions is not part of its
static type: the checks on image outputs and height receivers are runtime
traps.

## 9. Host results

A generation result carries zero or more auxiliary images in kind order, each
with a kind (the image kind of §1), a source (1 = authored, 2 = derived), a
name and tight top-left RGBA8 pixels with alpha 255. The C API names each
kind `IPROP_AUX_IMAGE_<KIND>` with the numbers of §1
(`IPROP_AUX_IMAGE_CLEARCOAT_ROUGHNESS` for `clearcoat_roughness`);
`IPROP_CAP_AUX_IMAGES` advertises the queries, `IPROP_CAP_DERIVED_NORMAL` the
derived normal map and `IPROP_CAP_MATERIAL_MAPS` the material maps. A host
that does not know a kind skips it. No generated-result file format is
defined. The C interface is described in
[auxiliary images](../docs/c-api-aux-images.md).

### 9.1 Derived normal map

A host may ask for a normal image when the program published none. The
runtime then derives one from the finished image, outside the VM, under the
generation's [cancellation](cancellation.md). The request has three f32
parameters: `depth` (finite, not negative, in image pixels), `rounding`
(0–64, a sigma in image pixels) and `detail` (0–1). A zero selects the default of its field, so
a zeroed request is the recommended one: with `L = max(W, H)` as binary32,
depth `L / 16`, rounding `min(64, L / 32)` and detail 0.5. Depth and rounding
scale with the image, which keeps the slope of a rounded edge at every size;
the brightness share gives relief to an image that is opaque everywhere.
For the root image `W × H`:

1. `a = A`, `l = (54*R + 183*G + 19*B + 128) >> 8` in integers.
2. Pillow plane `p`: the alpha plane filtered by the Gaussian above with
   sigma `rounding`.
3. `h = (1 - detail) * p + detail * ((a * l) / 255.0)`.
4. Slope and direction as steps 3–4 of the kernel, with alpha 255.

Its scratch, `8*W*H` bytes plus the ring, must fit 64 MiB; a larger image
fails the generation with `OutOfMemory`.

An invalid parameter is a host argument error before execution. The image is
named `normal` and its source is derived. A program that published an
authored normal image ignores the request.
