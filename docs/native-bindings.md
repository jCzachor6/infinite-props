# Native language and engine bindings

The [Apple](../backends/apple/README.md), [Unity](../backends/unity/README.md),
[Android](../backends/android/README.md) and [Python](../backends/python/README.md)
packages call the same [C API](../backends/capi/README.md). They require C API
0.10 / ABI 0.6 and load compiled `.iprop` files. Compile `.ips` with `ipc` before
shipping assets. No compiler, server or network connection is needed at runtime.

## Shared contract

- Every generation supplies a uint32 seed, optional uint32 dimensions (zero
  selects the asset's declared dimension), and typed named root inputs.
- Inputs start at their declared defaults on every call. Overrides require an
  exact declared binary type. Source `i32` and `u32` both reflect as uint32;
  signed helpers preserve the integer's 32-bit representation.
- Metadata includes declared dimensions, geometric origin,
  emission metadata and physical container flags. Actual generated dimensions
  belong to the result.
- Results own copied RGBA8 pixels, actual row stride, pixel/alpha/storage tags,
  statistics and ordered geometry slots. Closing the program or generating
  again leaves older results intact. No borrowed native pointer escapes.
- Output identity is `(owner, name)`. Root owner is zero; part N has owner N+1.
  Every declared slot remains present, including empty lists and unset singular
  values. Points, rectangles and circles contain packed binary32 components
  already in caller coordinates. Adapters apply no second geometry transform.
- Names use exact byte-counted UTF-8, including empty names and embedded NUL.
  Float arrays retain their storage bits (inspect without floating-point
  operations that can quiet signaling NaNs); Python additionally exposes `value_bits`
  because Python floats use binary64.
- Threads may generate from one program at the same time: load it once and
  spread its seeds over a worker pool. Closing or disposing a program ends it
  for new calls; generations that still run finish, and the last one releases
  the native program.
- Native failures include status, reason, stage and location presence flags.
  Only fields selected by `location_flags` identify a valid VM/file location.
  Messages use an 8192-byte buffer and expose a truncation indicator.

See the [ownership and error contracts](c-api-contracts.md) and
[ABI policy](c-api-abi.md).

## Typed part results

`output list part` uses the typed-part C API contract.
Managed wrappers negotiate both typed-part/resource capabilities and enable
`IPROP_GENERATE_PART_OUTPUTS`. Each part slot keeps its declaration index,
static owner, exact name and append order, including empty slots. Old packed
float fields remain available for point/rect/circle slots; parts have their own
records. They are never encoded as float arrays or a flattened image.

| Host | Snapshots | Shared result-local resource table |
| --- | --- | --- |
| Python | `output.parts` | `image.resources`, `image.resource(id)` |
| Swift | `output.parts` | `image.resources`, `image.resource(id)` |
| C#/Unity | `output.Parts` | `image.Resources`, `image.Resource(id)` |
| Kotlin/Android | `output.parts` | `image.resources`, `image.resource(id)` |
| HTML5/WASM | `result.outputs[i].parts` | `result.resources[id - 1]` |
| Godot | `asset.get_output_slots()[i].parts` | `asset.get_resources()`, `asset.get_resource(id)` |
| SFML | `copyResult(result).outputs[i].parts` | `copyResult(result).resources` |

Snapshots carry all [C API part fields](c-api-part-outputs.md), using each host's
normal naming style. Resource IDs start at one, are local to one generation,
and share one owned table entry across snapshots and mappings. Zero denotes an
absent optional texture; `0xffffffff` denotes no region for a raster shape.
Geometry keeps ordered rings, parents, hole assignments and region metadata.
Raster resources retain exact top-left A8 or straight RGBA bytes, including
soft alpha and hidden RGB. Geometry vertices and source/texture mappings stay
in their original source space; effective D4/translation and root metadata
are copied without applying a second transform.

Every host makes one owned copy per resource ID. Old results survive native
result/program destruction and later generations. Godot also preserves retained
arrays across asset reload; SFML's complete `copyResult` is optional for the
image-only viewer. The low-level WASM module's RGBA image view remains borrowed
until its next call, while `Iprop.generate` owns that image copy. Typed WASM
resources are owned in both interfaces. No new persisted result format is added.

The shared part gate has 23 complete C++/checked-C observations covering holes,
soft A8/RGBA, shared resources, 256 snapshots/512 stores, empty and mixed slots,
all dynamic/static D4 and retained data. These are test fixtures, separate from
the image corpus and from any public export format. The pixel corpus keeps
part kind/count with zero float leaves; full snapshots/resources use this gate.

## Normal maps and other auxiliary images

A generation can publish images beside the main one: the normal map of a prop
that declares `output normal` ([authoring](language/relief.md),
[C API](c-api-aux-images.md)), then its
[material maps](language/material-maps.md). Every binding exposes the full
list, a lookup by kind, a convenience for the normal map and the opt-in
request for a derived one; a result without auxiliary images has an empty
list.

| Host | All images | Normal map | Image of a kind | Derive one | Declared by the program |
| --- | --- | --- | --- | --- | --- |
| Python | `image.images` | `image.normal` | `image.image_of(ImageKind.ROUGHNESS)` | `generate(derive_normal=True)` or a `DerivedNormal` | `program.images` |
| Swift | `image.images` | `image.normal` | `image.image(.roughness)` | `generate(deriveNormal: DerivedNormal())` | `program.images` |
| C#/Unity | `image.Images` | `image.Normal` | `image.Image(ImageKind.Roughness)` | `Generate(deriveNormal: new DerivedNormal())` | `program.Images` |
| Kotlin/Android | `image.images` | `image.normal` | `image.image(ImageKind.ROUGHNESS)` | `generate(deriveNormal = DerivedNormal())` | `program.images` |
| HTML5/WASM | `result.images` | `result.normal` | `result.images.find(i => i.kind === iprop.IMAGE_ROUGHNESS)` | `generate(bytes, {deriveNormal: true})` | — |
| Godot | `asset.images` | `asset.normal_image` | `asset.get_image(IpropAsset.IMAGE_ROUGHNESS)` | `asset.derive_normal = true` | `asset.declared_images` |
| SFML | `copyResult(result).images` | `copyResult(result).normal()` | `copyResult(result).image(IPROP_AUX_IMAGE_ROUGHNESS)` | `generate(..., &request)` | `declaredImages(program)` |

Each image carries its kind (1 = normal, then the material maps, numbered as
in the [C API](c-api-aux-images.md#reading-a-material-map)), its source
(1 = authored by the program, 2 = derived by the runtime), its name and owned
top-left RGBA8 bytes of the main image's size. A result lists its images in
kind order. An authored image always wins over a request, so one
code path serves both kinds of program. A kind or source a wrapper does not
know is skipped, never an error.

A normal map stores one direction per pixel: R is x rightward, G is y
**upward** and B is z toward the viewer, each byte `b` decoding as
`b / 127.5 - 1`. The bytes are linear data: upload them without an sRGB
transfer, and normalize after decoding. Alpha is 255 everywhere (alpha tag 2);
coverage is the main image's alpha. Green-up is the convention of Godot's
`CanvasTexture.normal_texture` and of Unity's normal maps, so neither needs a
channel flip: Unity flips only the row order on upload, as for the main image,
which leaves "up on the displayed sprite" unchanged.

Material maps are linear data too, except emission, a colour encoded like the
main image (sRGB); a map that holds one value keeps it in R, G and B. Their
contents, backgrounds and the channels engines read are listed with the
[C API](c-api-aux-images.md#reading-a-material-map).

| Host | Presentation helper |
| --- | --- |
| Godot | `IpropSprite2D` sets a `CanvasTexture` with the normal map, lit by `Light2D` |
| Unity | `image.Normal.ToTexture2D()` is a linear texture; `AuxiliaryImage.Bind(renderer, texture)` sets it as `_NormalMap` |
| Swift | `makeCGImage()`, `makeSKTexture()` for `SKSpriteNode.normalTexture`, `makeMetalTexture(device:)` |
| Kotlin/Android | `toBitmap()` keeps the exact bytes |
| Python | `to_pillow()` |
| HTML5/WASM | `drawToCanvas(canvas, result.normal)` shows the stored bytes |

The derived request has three numbers, each defaulting when zero: `depth`
(longer side / 16) and `rounding` (longer side / 32, at most 64) in image
pixels, and `detail` (0.5), the share of brightness in the height. It leaves
the main image and outputs untouched. Values out of
range are argument errors before execution.

## Mesh regions

A prop whose root enables `mesh_regions` paints the named regions of a host
mesh ([C API](c-api-mesh.md)). Every binding reports the program's contract, its
regions and regional draws in source order, and takes a mesh for a
generation: three vertex indices per triangle, one global (u, v) per index,
and per region its name, its triangles' places in the index buffer and six
local UVs per triangle.

| Host | Contract | Generate through a mesh |
| --- | --- | --- |
| Python | `program.mesh` | `generate(mesh=HostMesh(indices, uvs, [HostMeshRegion(name, triangles, uvs)]))` |
| Swift | `program.mesh` | `generate(mesh: HostMesh(indices:uvs:regions:))` |
| C#/Unity | `program.Mesh` | `Generate(mesh: new HostMesh(indices, uvs, regions))` |
| Kotlin/Android | `program.mesh` | `generate(mesh = HostMesh(indices, uvs, regions))` |
| HTML5/WASM | `meshContract(bytes)` | `generate(bytes, {mesh: {indices, uvs, regions: [{name, triangles, uvs}]}})` |
| Godot | `asset.mesh_contract` | `asset.mesh = {indices, uvs, regions}` with packed arrays |
| SFML | `meshContract(program)` | `generate(..., &mesh)` with `iprop::backend::HostMesh` |

A program whose root does not enable `mesh_regions` reports no contract
(null, nil or empty) and refuses a mesh; a program with one generates without a mesh only when every region is
optional. Mesh errors are argument errors before execution.

## Pixels and presentation

Raw images preserve the runtime's **legacy destination** alpha tag (1).
Its compositor is specified in the [C header](../backends/capi/iprop.h): it is
neither standard straight-alpha nor premultiplied-alpha compositing. In
particular, RGB can be nonzero where stored alpha is zero. Adapters leave raw
pixels unchanged and report this tag.

CGImage/SpriteKit, Unity and Pillow convenience helpers interpret stored
channels as straight RGBA for presentation. Android `toBitmap()` instead
provides lossless, unpremultiplied RGBA storage; use the explicit
`toPremultipliedBitmap()` conversion for Android Canvas/View drawing. That
conversion can quantize translucent RGB and is excluded from raw pixel equality.
Host APIs can
then premultiply them internally. This interpretation cannot recover source
colours or coverage from an already composited legacy image. Metal upload
copies stored channels unchanged and leaves blending to the application.
Unity flips rows only in its texture helper; raw data and geometry retain
top-left storage and coordinates. Create engine/UI objects on the engine's
required thread.

## Build and verification

`-DIPROP_RUNTIME_ONLY=ON` builds the runtime and the C ABI without configuring
host tools, documentation, engine dependencies or tests. Mobile builds use
this mode; it is a library build, not a complete installed SDK. Full native
SDKs additionally include the binding source packages and a relocatable
`ipropc.pc` for Apple system-library consumption.

From a source checkout, prepare cross-binding fixtures:

```sh
cmake --build build --target ipc ipgen iprop_capi --parallel 4
python3 backends/test/prepare-bindings.py build/tools build/binding-fixtures
```

Fixtures compare pixels against the CLI PNG renderer and cover typed inputs,
negative zero, high seeds, geometry kinds, lists, unset slots, repeated calls,
size overrides, errors, ownership and concurrent calls. Binary fixtures cover
embedded NUL/Unicode names, exact special float bits and part-owner numbering.
Backend guides provide executable verification commands and state which
platform SDKs are required. Host C#/JNI tests exercise actual native calls;
Unity editor and Android device tests are separate verification steps.

## Required pixel equality gate

Every backend must return identical dimensions and **every RGBA byte** for the
same compiled program, uint32 seed, dimensions and typed inputs. Auxiliary
images are part of the gate: the corpus (format `IPXCRP02`) records the
derived-normal request of each case and every published image with its kind,
source and name. There is no
tolerance, perceptual metric, alpha-channel exemption or backend-specific golden.
This includes RGB underneath zero alpha. Ordered geometry values are compared
by their binary32 bits as well; the focused fixtures separately verify owner IDs
and Unicode/NUL names not exposed in WASM reflection.

The complete Native/WASM suite records every successful generation made
without a host mesh, including all specialist suites and host overrides; a
case carries no mesh, and each binding pins its own generation through one.
It publishes `pixel-corpus.bin` and a SHA-256/count manifest only after all
native CLI comparisons and independent pins pass. At this revision it contains
22,330 cases from 5,319 programs; future cases automatically enter the same
artifact. Generate it with:

```sh
IPROP_PIXEL_CORPUS_DIR=build/pixel-corpus \
node backends/html5/test/run-tests.js build/wasm build/tools
```

CI distributes this one artifact to Python/Pillow and production C# on Windows,
Linux and macOS, Swift/CGImage on macOS (plus Metal where available), packaged
Android JNI/Bitmap on an emulator, SFML texture/render readback and Godot
Image/texture readback. All cases must be consumed; a byte difference fails the job.

Unity Editor texture/render tests run locally in both Gamma and Linear color
spaces. Their CI automation is deferred until a CI license is configured, as
tracked in the repository's `TODO.md`. The production C# binding continues to
consume the full corpus in the native CI matrix. See the
[Unity verification commands](../backends/unity/README.md#verify) for the separate
Editor/GPU checks.

Exact render tests use native size, point sampling and no blending. Scene
scaling, filtering, lighting, color grading and platform display conversion are
application rendering operations; compare the generated buffer or the tested
unblended texture path when checking the format's deterministic pixel contract.
