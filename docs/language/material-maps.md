# Material maps

A prop can publish **material maps** beside its image, for engines that
light it: how rough each pixel is, how metallic, how much ambient light
reaches it, what glows, and for skin, glass and hair how light passes through
and reflects. They come from the same seed and inputs as the
image and are as reproducible, like the [normal map](relief.md). An asset that
declares none publishes none.

<!-- example: ../../examples/language/material-maps.ips -->

## At a glance

`output roughness name` declares a roughness map, and every kind of the
table below has its own `output <kind> name`; assign each a colour layer.
A map that holds a value reads the red of what the layer paints, over the
value of the table where it paints nothing; emission keeps the colour, over
black. An asset declares at most one map of each kind. Read a part's map as
`alias.outputs.name`; only the root asset's maps reach the host.

## The maps

| Output | Holds | Where the layer paints nothing |
| --- | --- | --- |
| `roughness` | 0 for a mirror, 255 for a matt surface | 255 |
| `metallic` | 0 for paint, wood or stone, 255 for bare metal | 0 |
| `ao` | 0 where no ambient light reaches, 255 where all of it does | 255 |
| `emission` | the colour of the glow | black |
| `transmission` | 0 for an opaque surface, 255 where all light passes through, as through clear glass | 0 |
| `subsurface` | 0 where no light scatters inside, 255 where it scatters through, as in an ear against the light | 0 |
| `thickness` | 0 for a thin film, 255 for the full thickness of the volume | 255 |
| `clearcoat` | 0 without a coat, 255 for a full clear coat, such as varnish or a wet film | 0 |
| `clearcoat_roughness` | the roughness of the coat: 0 for a mirror, 255 for a matt coat | 255 |
| `specular` | the strength of reflections on a surface that is not metal: 0 none, 255 the usual | 255 |
| `anisotropy` | the direction of stretched highlights and their strength | no stretch |

`output roughness name` declares a map; assign it a layer captured as
colours. A later assignment replaces the earlier one, and an asset that never
assigns a map publishes no image of that kind. The kinds are contextual
words: `roughness`, `metallic`, `ao` and `emission` stay ordinary names
everywhere else, and a map is never a list.

The host receives an image of the canvas size for each map. The layer is
painted over the background of its kind, so where it paints nothing the map
holds the value that changes nothing, and a partly covered pixel lies between
the two. Roughness, metallic and AO keep one value: the red of that result,
in red, green and blue alike. Emission keeps the colour. Alpha is 255
everywhere.

Paint a map with the same shapes as the colours, in a layer of its own:

```ips
layer paint(alpha = surface.source_over) {
  rect(0, 0, 48, 32, #d0d0d0)   // matt paint on the frame
  rect(4, 4, 40, 24, #404040)   // smooth metal inside it
}
finish = paint
```

A grey stands for its value, so `#404040` is a roughness of 64 of 255. Draw
in a `source_over` layer: a translucent shape then leans toward its value,
which is how a worn edge or a film of grime fades out.

<!-- llm: skip -->
Roughness, metallic and AO are linear data: a host uploads them without an
sRGB transfer, as it does a normal map. Emission is a colour like the image's
own. A result lists its images by kind: the normal map first, then roughness,
metallic, AO and emission, whatever the order of the declarations. See the
[material map contract](../../spec/maps.md) for the exact encoding,
and [compiler tools](tooling.md) for writing the maps to files.

<!-- example: ../../examples/language/errors/material-map-twice.ips -->
<!-- example: ../../examples/language/traps/material-map-direction.ips -->

## Glass, skin and hair

The later maps of the table serve props that let light through or that
shine in a particular way. `transmission` lets light pass through, as through
clear glass: paint it where the prop is clear, and the rest stays opaque.
`thickness` says how deep the volume under each pixel is, for the light that
passes through it: thin walls let more through than a thick base.

<!-- example: ../../examples/language/glass-maps.ips -->

`subsurface` lets light scatter inside the prop and out on the other side,
as in skin, an ear or a leaf against the light. Bevy and glTF call it diffuse
transmission and read it from alpha, so a host copies the red channel there.
`clearcoat` adds a thin clear layer over the surface, such as varnish or the
wet film on lips and eyes, and `clearcoat_roughness` says how rough that layer
is. `specular` sets how strongly a surface that is not metal reflects: 255 is
the usual reflection and less is duller. Bevy and glTF read it from alpha too.

<!-- example: ../../examples/language/skin-maps.ips -->

`anisotropy` stretches highlights along a direction, as on brushed metal or
hair. It stores a direction and a strength, so it takes a direction layer,
like a normal map, and turns and mirrors with a part. Paint it with
`color.anisotropy`; where the layer paints nothing nothing stretches.

<!-- example: ../../examples/language/brushed-metal.ips -->

### color.anisotropy
<!-- builtin: color.anisotropy -->

Returns the colour that stores an anisotropy direction and its strength. `x`
grows rightward and `y` downward like every other coordinate; the direction
is normalized for you and stored as `color.normal` stores it, and `strength`,
from 0 to 1, is stored in blue. `color.anisotropy(1, 0, 1)` stretches fully
along x. Constant arguments compile to one colour; a constant zero direction
or a constant strength outside 0 to 1 is rejected. A zero or non-finite
direction that is only known while running stores no stretch, and a strength
only known while running is clamped to 0 to 1.

<!-- example: ../../examples/language/errors/anisotropy-direction.ips -->
<!-- example: ../../examples/language/traps/anisotropy-colour-layer.ips -->

## Regions

In an asset with [mesh regions](mesh-regions.md), `draw(region)` may assign
any map. Its layer is drawn on the region's canvas and mapped over the region
alone, in the order of the draw blocks: the rest of the map keeps what
earlier blocks gave it, while `draw { }` replaces the whole map. The
directions of `normal` and `anisotropy` turn with each triangle, as they turn
with a part: paint them as they lie on the canvas, and a lean toward the
canvas's right edge leans toward wherever the triangle lays that edge in the
image. Where a triangle stretches or slants the canvas, a normal turns as the
slope of the stretched relief and an anisotropy direction as a line drawn on
it; both keep their length.

## Parts

A part declares its own maps. Its parent reads `alias.outputs.name` after
the call, as it reads any layer output, and assigns it or paints it into a
layer of its own. The part's map arrives in the parent's coordinates, placed,
turned and mirrored with the part. Only the root asset's maps reach the
host.

<!-- llm: skip -->
Whether a layer holds directions is a property of its pixels, not of its
type, so assigning a direction layer to a material map traps while running,
naming the kind; a normal map is `output normal`.
