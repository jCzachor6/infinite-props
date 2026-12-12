# Material maps

A draw asset can publish material maps beside its image, the textures an
engine needs to light it: roughness, metallic, ambient occlusion, emission and
the others of the table below. Each is a layer output whose record in the
[resource-export table](format.md#32-internal-resource-exports) names an
**image kind**; the [normal map](normal-maps.md) is kind 1. No opcode or
section is added for them.

## 1. Kinds

| Kind | Image kind | Background | Published |
| --- | --- | --- | --- |
| normal | 1 | `(128, 128, 255, 255)` | directions ([normal maps](normal-maps.md)) |
| roughness | 2 | `(255, 255, 255, 255)` | red of the composite in R, G and B |
| metallic | 3 | `(0, 0, 0, 255)` | red of the composite in R, G and B |
| ao | 4 | `(255, 255, 255, 255)` | red of the composite in R, G and B |
| emission | 5 | `(0, 0, 0, 255)` | the composite's R, G and B |
| transmission | 6 | `(0, 0, 0, 255)` | red of the composite in R, G and B |
| subsurface | 7 | `(0, 0, 0, 255)` | red of the composite in R, G and B |
| thickness | 8 | `(255, 255, 255, 255)` | red of the composite in R, G and B |
| clearcoat | 9 | `(0, 0, 0, 255)` | red of the composite in R, G and B |
| clearcoat_roughness | 10 | `(255, 255, 255, 255)` | red of the composite in R, G and B |
| specular | 11 | `(255, 255, 255, 255)` | red of the composite in R, G and B |

The background of a map is the value that changes nothing: fully rough, not
metal, unoccluded, dark. Roughness, metallic and AO are linear values from 0
to 255 (255 is fully rough, metal, unoccluded): a host samples them without a
transfer function. Emission is a colour encoded like the main image's colours.

## 2. Export records

The `u16` at offset 10 of a resource-export record is its image kind: 0 for
an ordinary mask or layer slot, or one of the kinds above. Any other value
fails loading with `InvalidMetadata` (`unknown resource export image kind`).
A record with a material map kind must have type descriptor `layer` (`a
material map output must be a layer export`), and an owner has at most one
record of each kind (`an asset declares more than one material map of a
kind`).

`out.layer` and `part.get.layer` address a map slot as any layer slot.
Writing a direction layer to it traps with `InvalidOutput`, after the handle
checks, with the message `KIND output needs a colour layer, not a direction
layer`, where `KIND` is the kind's name. Mapping, ownership and the
part-output register are those of any layer slot.

## 3. Publication

When execution completes successfully, the runtime publishes the root's
image slots **by kind**: normal, roughness, metallic, ao, emission, whatever
the order of the records. A slot that was never written publishes nothing.
A [derived normal image](normal-maps.md#derived-normal-map) is published only
when no authored normal image was, and is inserted first, so a normal image
is always at index 0.

A map image has the root canvas's dimensions and starts as its kind's
background in every pixel. The slot's layer is painted onto it once with the
source-over kernel and no clips, exactly as a normal image is painted. For
roughness, metallic and AO every pixel is then replaced by `(R, R, R, 255)`
of the composite. Alpha is 255 in every published pixel.

Publication is part of result packing and polls for
[cancellation](cancellation.md); a cancelled generation publishes no image.
Slots owned by parts are never published; a parent reads them and paints or
assigns them.

## 4. Source language

`output roughness NAME`, `output metallic NAME`, `output ao NAME` and
`output emission NAME` declare singular outputs whose kinds are contextual,
as `normal` is: none is a reserved word. An asset declares at most one output
of each kind (`an asset declares at most one KIND map`), and none is a list.
Each is assigned a `layer`.

A part's map is read as `alias.outputs.NAME`, as any layer output. Whether a
layer holds directions is not part of its static type, so the check on map
outputs is a runtime trap.

## 5. Host results

A generation result lists its auxiliary images in kind order. A material map
has its kind, source authored, the name of its record and tight top-left
RGBA8 pixels with alpha 255. The C API (`IPROP_CAP_MATERIAL_MAPS`, bit 23)
names each kind `IPROP_AUX_IMAGE_<KIND>`, with the numbers of the table above
(`IPROP_AUX_IMAGE_CLEARCOAT_ROUGHNESS` for `clearcoat_roughness`). A host that does not know a
kind skips it. The C interface is described in
[auxiliary images](../docs/c-api-aux-images.md).
