# Mesh regions

A prop can paint the texture of a 3D mesh that its host supplies. The host
groups the mesh's triangles under names, such as a bottle's glass, label and
cork. The asset declares those names as **regions** and paints each in a
`draw(region)` block, on a flat canvas of its own. The runtime then maps every
canvas onto its region's triangles in the image, which is the texture the
mesh's UV coordinates address. The geometry stays with the host, so one recipe
and seed paint every mesh that names the same regions.

<!-- example: ../../examples/language/mesh-regions.ips -->

## At a glance

- `enable mesh_regions` goes above the asset. It holds for its own file only,
  and a material file cannot have it.
- `input mesh { region glass; region label optional }` declares the regions,
  once in an asset and with at least one region. The host must supply every
  region that is not `optional`; a missing optional region skips its draws.
- `draw(glass) { ... }` paints a region. Its body is a `draw` body: it reads
  the inputs, calls helpers and parts and captures layers.
- `draw(label, width = 32, height = 16) { ... }` gives the canvas a size of
  its own.
- `draw(label, blend = surface.source_over) { ... }` lays the canvas over the
  image and keeps its translucency.
- Draw blocks run in source order, `draw { }` among them. A later block paints
  over an earlier one where their triangles meet in the image.
- A regional draw may assign the [normal map](relief.md) and
  [material maps](material-maps.md#regions), but writes no other output.

## The canvas

A regional draw starts on an empty canvas and sees nothing drawn before it:
blending and `weather` read that canvas alone. It composes as the image does,
like a part's canvas, so a translucent colour over the empty canvas disappears
unless a `surface.source_over` layer holds it and
`surface.paint(layer, blend = surface.source_over)` paints it.

Without a size the canvas has the image's size and the asset's coordinates:
in a `size 64x64` asset, `rect(0, 0, 64, 64, c)` fills it at every generated
size. With a size the canvas has exactly that many pixels and one unit is one
pixel, whatever size the host generates. Use it for artwork with a resolution
of its own, such as a label. `width` and `height` are integer literals from 1
to 16384 and come together, in either order.

A sized canvas counts toward the 64 MiB of generation data while its draw
runs, at four bytes a pixel, and a layer captured on it has its size. A canvas
of 4096 by 4096 pixels takes the whole limit; a draw that asks for more than is
left stops the generation with `generation data exceeds 64 MiB`.

The host places each triangle of a region on the canvas, from (0, 0) at the
top-left corner to (1, 1) at the bottom-right. For every image pixel a
triangle covers, the runtime reads the canvas at the matching point and
blends the four nearest canvas pixels. Regions may share triangles. Two
different triangles of drawn regions must not cover the same image pixel: the
host's mesh is refused before any code runs.

## Blending into the image

What the runtime reads from the canvas is then composited into the image
pixel. Without `blend` it is composited as the image composes, which keeps the
image's alpha: over what `draw { }` or an earlier region painted the canvas
blends in, but over an empty image a translucent canvas pixel leaves no alpha
and so nothing to see.

`blend = surface.source_over` composites the canvas over the image as
[`surface.paint`](surfaces.md) does with the same blend. Over an empty image
pixel it stores the canvas pixel as it is, alpha included, and over a
translucent one the result is more opaque than either. Use it for a region the
host lays over another texture, such as a decal, freckles or a blush.
`blend = surface.legacy` states the image's own way and compiles as a draw
without `blend` does.

```ips
draw(cheeks, blend = surface.source_over) {
  layer blush(alpha = surface.source_over) { rect(24, 34, 16, 10, #c8505040) }
  surface.paint(blush, blend = surface.source_over)
}
```

`blend` takes one of these two modes by name, not a value, and goes with a
size or without one, in any order. It decides only how the canvas enters the
image. The canvas itself still composes as the image does, so the layer above
is what holds the blush's alpha until then, and the
[maps](material-maps.md#regions) a regional draw assigns are painted the same
with any `blend`.

## Randomness

Every regional draw has a random stream of its own, made from the seed, the
region's name and the number of earlier draws of that region. Adding, removing
or skipping a draw of another region moves no stream, so a mesh without an
optional region gets the same paint everywhere else. `seed.initial()` returns
the generation's seed in every draw block.

## Limits

- Only the entry asset's regional draws run. A file imported as a part cannot
  have them.
- A regional draw, and every helper and part it calls, cannot write a point,
  rect, circle or part output, nor the asset's `mask` and `layer` outputs.
  Write those in `draw { }`. A part it calls may write its own `mask` and
  `layer` outputs.

## Without a mesh

`ipgen` and `ipsheet` take no mesh. They generate a mesh asset as a host does
that supplies none: optional regions are skipped and a required region stops
the generation before any code runs. A host supplies the mesh through the
[C API](../c-api-mesh.md) or a [binding](../native-bindings.md#mesh-regions);
the [mesh contract](../../spec/format.md#37-mesh-region-contracts) states the
exact rules.

<!-- example: ../../examples/language/traps/mesh-region-required.ips -->

<!-- example: ../../examples/language/errors/mesh-regions-directive.ips -->
