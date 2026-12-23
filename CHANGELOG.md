# Changelog

## v2.2.0 — 2026-12-23

Product/source, website, Unity/Python packages: **2.2.0**. C API **0.10**,
ABI/SONAME **0.6**; binary format remains unversioned. Language-description
schema **8**. The language does not change: 2.1.2 sources compile to the same
bytes, and every program keeps its image, outputs, random streams and errors.
See [migrating to 2.2](docs/language/migration.md#from-212).

### Added

- **Threads share one loaded program.** Load a prop once and generate its
  seeds on every core. `IPROP_CAP_SHARED_PROGRAM` promises that any number of
  threads may use one `iprop_program` at the same time, and the Python, Swift,
  Kotlin and C# programs no longer make one generation wait for another. See
  [threads](docs/c-api-contracts.md#threads).
- **A host can lend threads to one large image.** Noise masks, blur, normal
  maps, mask expansion and shrinking, painting and mesh regions then run on
  the threads that three new fields of `iprop_execution_limits_ex` provide
  (`IPROP_CAP_LENT_THREADS`). The runtime starts none itself, and the image,
  the outputs and an error stay those of a single thread. `ipgen --threads N`
  lends them on the command line.
- **The browser loads a prop once.** `iprop.load(bytes)` returns a program to
  generate from many times, and `generate(bytes)` keeps the last one loaded.
  `pool.js`, new in the WASM package, generates on several workers at the same
  time and needs no shared memory. See the
  [web guide](backends/html5/README.md#several-workers).

### Changed

- **Generation is several times faster.** On 277 different props at their own
  size it takes 5.9 times fewer processor instructions than 2.1.2 altogether,
  and 3.8 times fewer for the median prop. Textures made of noise, blur, masks
  or curves gain most, up to ten times; a few tiny images that were quick
  already gain nothing. Programs run from a prepared form instead of their
  bytecode, and pixels are worked on a row at a time.
- **Loading also prepares a program to run**, so it takes about twice as long
  as before: well under a millisecond for most props, which the first image
  usually more than makes up for. Load a prop once and keep it.
- **Closing a program no longer waits for a generation on another thread.** The
  Python, Swift, Kotlin and C# programs end for new calls at once; a
  generation that still runs finishes and releases the native program.

### Fixed

- **`noise.value` and `noise.fault` agree on every processor at any
  coordinate.** Beyond ±2³¹ x86 processors gave other values than ARM and the
  browser. They now use the last cell of the lattice everywhere, as ARM and
  the browser did.

## v2.1.2 — 2026-12-17

Product/source, website, Unity/Python packages: **2.1.2**. C API **0.9**,
ABI/SONAME **0.6**; binary format remains unversioned. Language-description
schema **8**. 2.1.1 sources compile to the same bytes, and programs compiled
by 2.1.1 keep their image, outputs and random streams. See
[migrating to 2.1](docs/language/migration.md#from-211).

### Added

- **A regional draw states how it blends into the image.**
  `draw(region, blend = surface.source_over)` composites the region's canvas
  over the image with source-over, so a translucent canvas keeps its alpha
  over an empty image: a decal, freckles or a blush painted through a mesh.
  `blend = surface.legacy` names the image's own way and compiles as a draw
  without `blend` does. The blend decides only how the canvas enters the
  image; the canvas and the maps a draw assigns are painted as before. See
  [mesh regions](docs/language/mesh-regions.md#blending-into-the-image) and
  the [rule](spec/format.md#373-mapping).

### Changed

- **A program that states `blend = surface.source_over` needs a 2.1.2
  runtime.** Its mesh section has capability 2 and a fifth value in every draw
  record; a 2.1.1 runtime refuses to load it and reports an invalid mesh
  section. Every other program still runs on 2.1.1.

## v2.1.1 — 2026-12-16

Product/source, website, Unity/Python packages: **2.1.1**. C API **0.9**,
ABI/SONAME **0.6**; binary format remains unversioned. Language-description
schema **8**. 2.1.0 sources compile to the same bytes, and programs compiled
by 2.1.0 keep their image, outputs and random streams. See
[migrating to 2.1](docs/language/migration.md#from-210).

### Added

- **Regional draws write normal and anisotropy maps.** `draw(region)` may
  assign `normal` and `anisotropy` as it assigns every other map. Each
  direction turns with the triangle that maps it into the image: a normal's
  lean as a slope, an anisotropy direction as a line along the surface, both
  keeping their length; texels outside the region keep the earlier map. See
  [material maps](docs/language/material-maps.md#regions) and the
  [rule](spec/maps.md#61-turning-directions-over-a-region).

### Changed

- **A program that assigns a direction map in a regional draw needs a 2.1.1
  runtime.** A 2.1.0 runtime loads it and stops its generation at that
  assignment with error 3011, which names the map's kind. Every other program
  still runs on 2.1.0.

## v2.1.0 — 2026-12-16

Product/source, website, Unity/Python packages: **2.1.0**. C API **0.9**,
ABI/SONAME **0.6**; binary format remains unversioned. Language-description
schema **8**. Nothing is renamed or removed: 2.0 sources compile to the same
bytes, and programs compiled by 2.0 keep their image, outputs and random
streams. See [migrating to 2.1](docs/language/migration.md).

### Added

- **Mesh regions.** A prop can paint the texture of a 3D mesh that its host
  supplies. The host names groups of the mesh's triangles; the asset declares
  them under `enable mesh_regions` with
  `input mesh { region glass; region label optional }` and paints each in a
  `draw(region)` block on a flat canvas of its own, which the runtime maps
  onto the region's triangles in the image. `draw(region, width = 32,
  height = 16)` gives a canvas a size of its own. Draw blocks run in source
  order, every regional draw has its own random stream, and one recipe and
  seed paint every mesh that names the same regions. A regional draw may
  assign the material maps that hold a value or a colour. `ipgen` and
  `ipsheet` take no mesh. See [mesh regions](docs/language/mesh-regions.md)
  and the [contract](spec/format.md#37-mesh-region-contracts).
- **Section 12** records the regions and regional draws of a program that
  enables them; no other program has it. `ipa` and `ipdis` carry it as
  `mesh:` lines.
- **C API 0.9** adds `IPROP_CAP_MESH_REGIONS` (bit 24),
  `iprop_program_mesh_contract`, `iprop_program_mesh_region_get` and
  `iprop_program_mesh_draw_get` for what a program declares, and
  `iprop_generate_mesh` with the sized `iprop_mesh_ex` descriptor. A mesh the
  program cannot take is an argument error before any code runs. See the
  [C API guide](docs/c-api-mesh.md).
- **Every binding** reports the contract and generates through a host mesh:
  Python, Swift, Kotlin/Android, C#/Unity, Godot, SFML and HTML5/WASM. See
  [native bindings](docs/native-bindings.md#mesh-regions).

### Changed

- **C API 0.9 on ABI 0.6** only adds to 0.8: a client built against 0.8 runs
  on the 2.1 library as it is. The Python, Swift, Kotlin and C# wrappers need
  the 2.1 library and refuse an older one.
- **Faster source-over compositing.** An opaque source replaces the pixel
  below it and a transparent one leaves it, without the division, and every
  image keeps its bytes. A 1024-pixel asset with three material maps
  generates in 16.9 ms instead of 22.5 ms on an Apple M5.

## v2.0.0 — 2026-12-12

Product/source, website, Unity/Python packages: **2.0.0**. C API **0.8**,
ABI/SONAME **0.6**; binary format remains unversioned. Language-description
schema **8**.

### Added

- **Material maps.** A draw asset can publish material maps beside its image
  for engines that light it: `output roughness name`, `output metallic name`,
  `output ao name` and `output emission name`, each assigned a colour layer.
  Roughness, metallic and AO publish the red channel of what the layer paints
  as one linear value in R, G and B; emission keeps the colour. Where the
  layer paints nothing a map holds the value that changes nothing (fully
  rough, not metal, unoccluded, dark). A part's map is read as
  `alias.outputs.name`; only the root's maps reach the host. See
  [material maps](docs/language/material-maps.md) and the
  [contract](spec/maps.md).
- **One image-kind field.** The `u16` at offset 10 of a resource-export record
  is the record's image kind, the same number as the C API's
  `IPROP_AUX_IMAGE_*` tag: 1 normal, 2 roughness, 3 metallic, 4 AO,
  5 emission and 6–12 the maps below. A 1.1 normal-map program keeps its
  bytes.
  `IPROP_CAP_MATERIAL_MAPS` (bit 23) advertises the kinds; no structure or
  entry point changes. Every binding names the kinds and finds an image by
  kind, and `ipgen --roughness-output` (and the option of every other map),
  `ipsheet --image roughness`, `ipa` and `ipdis` handle them.
- **Maps for skin, glass and hair**, each with its image kind, for engines
  such as Bevy that read them:
  - `transmission` (6): 0 for an opaque surface, 255 where all light passes
    through, as through clear glass.
  - `subsurface` (7): 0 where no light scatters inside, 255 where it scatters
    through, as in an ear against the light.
  - `thickness` (8): 0 for a thin film, 255 for the full thickness of the
    volume.
  - `clearcoat` (9): 0 without a coat, 255 for a full clear coat, such as
    varnish or a wet film.
  - `clearcoat_roughness` (10): the roughness of the coat: 0 for a mirror, 255
    for a matt coat.
  - `specular` (11): the strength of reflections on a surface that is not
    metal: 0 none, 255 the usual.
  - `anisotropy` (12): the direction of stretched highlights and their
    strength. It takes a direction layer, like a normal map, painted with the
    new `color.anisotropy(x, y, strength)`.

### Removed

- The VS Code extension (`editor/`). The compiler's own checks, formatter and
  JSON diagnostics (`ipc --check`, `--format-only`, `--diagnostics=json`) stay.
- Fuel, the work limit and the deadline. Nothing limits how long a program
  runs: a host stops a generation by cancelling it. Sources compile unchanged,
  and programs compiled by 1.x load and keep their image, outputs and RNG; the
  runtime ignores their fuel budget. Programs compiled by 2.0 write zero there,
  so 1.x runtimes reject them. Traps 3001 (fuel), 3015 (work) and 3017
  (deadline) are retired. `ipgen` loses `--work-limit`, `--timeout-ms` and
  `--work-stats`, and its JSON reports no fuel. The bindings' execution limits
  hold only a cancellation.
- The examples that ran out of fuel, the 0.6 preview scenes and `benchmarks/`:
  its timing and allocation tools and its historical measurements of 0.5 to
  0.8 remain in the history.

### Changed

- **C API 0.8 on ABI 0.6**, product floor 2.0.0: `iprop_meta`,
  `iprop_program_info_ex` and `iprop_result_stats_ex` lose their fuel fields,
  `iprop_execution_limits_ex` keeps only the cancellation and its poll, and
  `iprop_work_stats_ex` with `iprop_result_query_work` is gone. Windows loads
  `ipropc-0.6.dll`.
- **Language description schema 8** has no fuel formulas; its
  `resource_traps` are `call_depth_limit`, `stream_stack_limit`,
  `generation_data_limit` and `cancelled`.
- **Bounds that fuel used to provide.** A list output charges 32 bytes per
  element to the 64 MiB generation arena, and `stream.push` traps with a stack
  limit error when a frame already holds 512 saved streams.
- **One current specification.** [`spec/`](spec/README.md) states the contract
  without history: `format.md` for the container and the VM, and one document
  per topic. The versioned baseline, extensions, deltas, fuel tariff and
  verification archives are gone; a release needs no specification file of its
  own. One guide, [migrating from 1.1 to 2.0](docs/language/migration.md),
  replaces the five older ones. Test fixtures, conformance scripts and test
  names lose their version numbers (`tests/fixtures/regions.json`, ctest
  `regions`).

### Website

- The forest's lamp shines through the leaves: every tree also publishes a
  subsurface map, and the light a crown lets through, tinted by its leaves,
  lights the shaded side of the crowns near the lamp. The forest's code box
  shows 20 lines and unfolds the whole file.
- The Catemon page (`/catemon/`) and its program `catemon-1.iprop` are gone.

## v1.1.0 — 2026-11-15

Product/source and editor, website, Unity/Python packages: **1.1.0**.
C API **0.7**, ABI/SONAME **0.5**; binary format remains unversioned.
Language-description schema **7**. Nothing is renamed or removed: 1.0 sources
compile to the same bytes, and existing `.iprop` files keep their image,
outputs, RNG, fuel and work. See [1.0 to 1.1 migration](https://github.com/jCzachor6/infinite-props/blob/v1.1.0/docs/language/migration-v1.1.md)
and the [frozen contract set](https://github.com/jCzachor6/infinite-props/blob/v1.1.0/spec/iprop-v1.1.md). Release/tag publication is separate.

### Normal maps for lit sprites (additive)

A prop can publish a normal map beside its image, generated from the same seed
with the same guarantee: every backend returns the same bytes. Existing sources
compile to identical bytecode and existing programs keep their image, outputs,
RNG, fuel and work. See [relief and normal maps](docs/language/relief.md), the
[1.0 to 1.1 migration](https://github.com/jCzachor6/infinite-props/blob/v1.1.0/docs/language/migration-v1.1.md) and the
[contract](https://github.com/jCzachor6/infinite-props/blob/v1.1.0/spec/normal-maps-v1.1.md).

- **Language.** `output normal name` declares the map. `mask.normal(depth,
  smoothing)` and `layer.normal(depth, smoothing)` turn a height into round
  relief, `layer n(encoding = surface.normal) { ... }` captures directions, and
  `color.normal(x, y, z)` is the colour of one direction, for flat faces. A
  part declares its own normal output; painting a direction layer turns its
  vectors with its pixels, so rotated and mirrored parts stay correct. Neither
  `normal` nor `encoding` is reserved.
- **Format and VM.** One opcode, `surface.normal` (0x6A); `layer.begin` mode 3
  for a direction capture; bit 0 of the resource-export flags marks a normal
  output. A 1.0 runtime rejects a program that uses any of them while loading.
- **Fuel and work.** A conversion is charged at 60% of
  `1 + K + W*H*(5 + 2*K)` units, about the cost of a blur. Publication and the
  derived map cost work, not fuel.
- **C API 0.7 on ABI 0.5.** `iprop_result_aux_image_count/get/find` return the
  images published beside the main one, `iprop_program_aux_image_count/get`
  what a program declares, and `iprop_generate_derived_normal` can derive a map
  for a prop without relief. No existing structure, enum value or entry point
  changes. See [auxiliary images](docs/c-api-aux-images.md).
- **Bindings.** HTML5/WASM, Python, Swift, C#/Unity, Kotlin/Android, Godot and
  SFML expose the image list, the normal map and the derive request; see
  [native bindings](docs/native-bindings.md#normal-maps-and-other-auxiliary-images).
  Godot's `IpropSprite2D` sets a `CanvasTexture` so `Light2D` lights the
  sprite; Unity gets a linear texture and a `_NormalMap` binding helper. The
  wrappers now require C API 0.7.
- **Tools.** `ipgen --normal-output` and `--derive-normal`; `ipsheet --image
  normal|lit`; `ipa`/`ipdis` round-trip the additions; `ipc
  --describe-language` reports them under `source_rules.normal_maps`.
- **Verification.** An independent JavaScript model pins the kernel, the
  colour encoding, publication and the derived map in
  `tests/fixtures/normal-map-v1.1.json`; native and WASM agree on every byte,
  on fuel and on work. The shared pixel corpus becomes `IPXCRP02` and carries
  every auxiliary image through all seven bindings.

### Named seeds (additive)

`seed.initial().fork("leaves")` replaces hand-picked keys such as
`hash(start ^ 0x6e1d3b07)`: a branch of the random structure named in the
source, which keeps its values when draws are added elsewhere. Existing
sources compile to identical bytecode and existing programs keep their image,
outputs, RNG, fuel and work. See [named seeds](docs/language/random.md#named-seeds)
and the [contract](https://github.com/jCzachor6/infinite-props/blob/v1.1.0/spec/named-seeds-v1.1.md).

- **Language.** `seed.initial()` reads the seed the running asset or part call
  started with; draws and `stream.push` never change it. `x.fork("name")` and
  `x.fork(i)` derive a seed from an `i32` or a seed, and chain:
  `seed.initial().fork("clump").fork(ring).fork(i)`. `seed` is a new source
  type for locals, helper parameters and results; every seed argument (`roll`,
  `choose`, noise, `voronoi`, `weather`, `stream.push`, part calls) takes it as
  well as an `i32`. Seeds compare with `==`/`!=` and convert only through
  `int(s)`. `seed` itself still reads the stream state, and `fork`/`initial`
  are not reserved.
- **Format and VM.** One opcode, `seed.initial` (0x6B), one fuel. `.fork`
  compiles to existing instructions (`i32.xor` and `hash`, with a name hashed
  while compiling), so a program that only forks still loads on a 1.0 runtime.
  Eleven opcode values remain unassigned.
- **Language description.** Schema 7: the type `seed`, the effect
  `read_initial`, `"role": "seed"` on seed parameters and
  `source_rules.named_seeds`.
- **Verification.** Vectors from an independent implementation of FNV-1a 32,
  the domain tags and splitmix32 pin every fork; the website tree now forks
  its rim, gap and clump seeds by name.

### Website

- "What's your Catemon?" (`/catemon/`): a name, hashed in the browser, picks one
  of 27 cat monsters drawn by the frozen program `catemon-1.iprop`; a card can be
  shared or downloaded, and nothing is sent to a server.
- The forest is lit: every tree publishes a normal map, and a lamp that follows
  the pointer (or a tap) shades the canopy with it. The tree forks its seeds by
  name.
- The butterflies and the four showcase weapons are rebuilt from the current
  props with named seeds, so every seed looks different. The weapons, until
  now 0.9 builds, also gain what the props added since: frost, moss,
  verdigris and new blades, heads and points. The portraits and the frozen
  Catemon season 1 are unchanged.
- The "Roll a legendary" weapon case and "Make It Swarm" with its 128x128
  butterfly are gone; a `#roll/...` link opens the home page.
- The handbook and the LLM reference are shorter, and the repeated page markup
  is built from partials.

## v1.0.0 — 2026-11-10

Product/source and editor, website, Unity/Python packages: **1.0.0**.
C API **0.6**, ABI/SONAME **0.5**; binary format remains unversioned.
See [0.9 to 1.0 migration](https://github.com/jCzachor6/infinite-props/blob/v1.0.0/docs/language/migration-v1.0.md) and the
[frozen contract set](https://github.com/jCzachor6/infinite-props/blob/v1.0.0/spec/iprop-v1.0.md). Release/tag publication is separate.

### Language 1.0: one spelling and one rule (breaking for sources)

The VM, the binary format and the fuel tariff are unchanged: existing `.iprop`
files run as before, and a migrated source compiles to the bytecode it produced
before. Nothing is aliased; an old spelling is a compile error that names its
replacement. See [0.9 to 1.0 migration](https://github.com/jCzachor6/infinite-props/blob/v1.0.0/docs/language/migration-v1.0.md).

- **Renamed builtins.** `noise` is `noise.value`, `fault` is `noise.fault`,
  `warp` is `noise.warp`, `fold` and `polar` are `vec2.fold` and `vec2.polar`,
  `fill` is `dist.fill`, `color.set.a` is `color.set_a`, and `stream_push` and
  `stream_pop` are `stream.push` and `stream.pop`. Every builtin is now a bare
  word or one namespace and one member.
- **Renamed named arguments.** `noise.mask(mode)`, `vec2.rot(angle)`,
  `vec2.fold(sectors)`, `dist.fill(distance, width)`, `surface.paint(source)`,
  and the handle of `part.*`, `regions.*`, `diagram.*` and `parts.*` accessors
  is `part`, `regions`, `diagram` and `parts`.
- **Removed duplicates.** `i32trunc(x)` was `int(x)`; `pick(n)` was `index(n)`;
  the variadic `poly` takes its color last, like every other drawing call.
- **Names.** A helper cannot take a builtin's name: before, it was silently
  never called, except for six constructor names where the helper won. Inputs,
  outputs, palettes, constants, helpers and import aliases share one namespace.
  An import alias cannot be a builtin namespace. `seed` and `draw` cannot be
  declared; `at`, `rot`, `mirror_x` and `mirror_y` are reserved for inputs only.
  A parameter cannot take the name of a palette or an output.
- **Operators.** Bitwise operators bind more tightly than comparisons, so
  `flags & 1 == 0` tests the masked value. `a < b < c` and `a == b == c` are
  rejected instead of comparing a 0/1 result.
- **Literals.** `010` was octal 8 and `4294967296` wrapped to 0; both are now
  errors, as are a float literal outside `f32` and a word attached to a number.
- **Declarations.** `size` and `origin` are declared once. A spare `;` is
  accepted between declarations, as it was between statements. A `for` counter
  can take any name a local can.
- **Earlier and clearer errors.** A value-returning helper that can reach its
  end, more than 1024 locals, a call on a value (`v.len()`), a read of an
  output, and a `to` range or distribution constructor whose constant operands
  always trap are reported where they are written. A binary operator's
  diagnostic location no longer depends on the host compiler.
- **No crash on deep nesting.** The compiler overflowed its stack on source
  nested a few thousand levels deep (a few hundred in a sanitizer build), and
  on a chain of a few thousand helpers calling one another. Expressions and
  blocks now nest at most 256 levels, with a located error beyond that; a
  chain such as `a + b + c` counts one level per operator. The limit of 1024
  functions is reported before any helper body is checked.
- The editor grammar highlights every builtin the compiler reports; a test
  keeps the two in step.

### A larger default fuel budget

- The compiler and assembler default fuel budget rises from 5,000,000 to
  25,000,000. Recompiled assets record the new budget in `meta.fuel`; existing
  binaries keep the budget they were built with. Instruction costs, images,
  outputs and RNG are unchanged. The host's independent work guard keeps its
  100,000,000-unit default. A program made mostly of discounted kernels can
  now reach that guard before its fuel: full-canvas four-octave noise masks
  do at about 16,000,000 fuel. A host that runs such programs passes a larger
  work limit.

### Performance

- Faster generation with unchanged images, outputs, fuel and work totals;
  existing `.iprop` files need no recompilation. The interpreter keeps its
  per-instruction accounting and its stack, control and scalar instructions
  inline and reuses call frames; polygons, Bézier strokes, blurs, ovals and
  layer/mask painting do the same pixel tests with less work per pixel.
  On an Apple M-series Mac the showcase weapons and portraits generate
  2.0-2.5x faster, the 256x256 butterfly parts of 0.9.0 3.6-5.4x (hindwing
  58 ms to 11 ms) and thin strokes about 5x. In WebAssembly (Node 26) those
  three butterfly parts take 23 ms instead of 94 ms; `iprop.wasm` is 7% larger
  (5% gzipped).
- The optimizing compiler emits four fewer instructions around every `for`
  iteration and two fewer around every `while` and `!`: a comparison tested
  against zero becomes the opposite comparison (never for ordered float
  comparisons, whose negation is true for NaN), and a `for` body without
  `continue` loses its unused label. Recompiled loop-heavy programs spend
  7-20% less fuel and run 3-12% faster with the same images and outputs.
- The row-wise blur above computed a pointer outside the row for a surface
  narrower than its kernel. It was never read, and images, fuel and work are
  the same, but it was undefined behaviour that UBSan reports; it is gone.

### Platforms

- Macs with Intel processors get an SDK of their own. CI builds and tests on
  an Intel macOS runner beside the Apple silicon one, and a release carries
  `macos-x86_64` next to `macos-arm64`, Linux and Windows: four native SDKs,
  fifteen assets. The Apple package and the Unity plugin were already
  universal, and the Godot extension builds for either processor.

### Website

- The butterfly benchmark draws a new butterfly. Every wing is
  shaded scale by scale from its own polar coordinates, with veins in relief,
  an anti-aliased outline traced from its silhouette and soft shadows; the
  body is furred and shaded as bodies of revolution. The thirteen species
  looks now come in twelve wing forms (classic, rounded, hooked, toothed,
  tailed, twin-tailed, hairstreak, narrow, birdwing, notched, ribbon-tailed,
  broad), and wear their natural colours a little under half the time. The three
  programs are 40 KB together; a 256x256 butterfly takes about 68 ms in
  WebAssembly on an Apple M-series Mac (113 ms at most over 1000 seeds, a
  wing spending up to 10 million fuel). They are
  written in the 1.0 language and need the larger default budget above.
- The README's butterfly collection and the website's social preview are
  drawn again from the same sixteen seeds, so they show the new butterflies.

## v0.9.0 — 2026-11-05

Product/source and editor, website, Unity/Python packages: **0.9.0**.
C API **0.6**, ABI/SONAME **0.5**; binary format remains unversioned.
See [0.8 to 0.9 migration](https://github.com/jCzachor6/infinite-props/blob/v0.9.0/docs/language/migration-v0.9.md) and the
[frozen contract set](https://github.com/jCzachor6/infinite-props/blob/v0.9.0/spec/iprop-v0.9.md). Release/tag publication is separate.

- Configurable scalar noise and direct warped noise masks; bounded Voronoi,
  contours with holes, region offsets, gaps, bevels and rasterization.
- Immutable dynamic parts with shared sources, D4 placement, appearance and
  explicit typed exports in C++, C API and all seven maintained bindings.
  Generated results have no new persisted format.
- Shared fuel discounts and exact disk-morphology optimization; unchanged
  image/RNG semantics and independent work, cancellation and deadline controls.
- Catalog-backed editor hints, checked texture/geometry/export workflows,
  handbook/LLM/host documentation and language-description schema **6**.
  Diagnostic schema **1** and documentation-manifest schema **3** are unchanged.
- The WebAssembly module uses native WebAssembly exceptions instead of
  JavaScript-based ones: the website butterfly generates about 3x faster
  (0.8: ~190 ms, 0.9 before the change: ~330 ms, now ~110 ms in Node 22) and
  `iprop.wasm` is ~17% smaller. Browsers need Chrome 95, Firefox 100 or
  Safari 15.2.


## v0.8.0 — 2026-10-28

Product, editor, website, Unity and Python packages: **0.8.0**. Source
language: **0.8.0**. The unversioned binary format, C API **0.4** and
ABI / SONAME **0.5** remain unchanged. Existing 0.7 binaries do not need
recompilation. See the [0.7 to 0.8 migration guide](https://github.com/jCzachor6/infinite-props/blob/v0.8.0/docs/language/migration-v0.8.md)
and [release preparation guide](https://github.com/jCzachor6/infinite-props/blob/v0.8.0/docs/release-v0.8.md).

### Language: materials

- New `material Name { ... }` definitions in material files (files with no
  asset), imported with the ordinary `import` syntax and named by the import
  alias (`forest.Bark`). `base` is the only required field; other fields are
  author-named `color`/`i32`/`f32`/`vec2` constants or ranges and may read
  the fields before them. The file's own `palette`/`const` stay private.
- `m = forest.Bark()` creates an instance, rolling each field once in the
  order written; `forest.Bark(base = #2a1a10)` overrides fields by name.
  Each definition is a distinct helper parameter type (`m: forest.Bark`);
  instances are immutable and cannot be host inputs. See the
  [materials handbook chapter](docs/language/materials.md) and the
  [0.8 materials contract](https://github.com/jCzachor6/infinite-props/blob/v0.8.0/spec/materials-0.8.md).
- Material replacement preserves the old value while evaluating overrides;
  lowering retains nominal types and read-only bindings, keeps generated
  names private, and preserves the library's builtin resolution. Material
  files support standalone checks and source-only formatting in the CLI
  and editor.

### Authoring and documentation

- `ipc --describe-language` exposes the optional `source_rules.materials`
  capability in schema 4, with matching formal schema and reader validation.
- Frozen 0.8 format/VM and material contracts, a 0.7-to-0.8 migration guide,
  updated grammar, and offline release notes in the generated documentation.
- The complete coding-agent reference includes material libraries and their
  importing assets, with an explicit 128 KiB budget and executable checks.
- Optimization acceptance validates source-only material libraries separately
  from assets while retaining exact rejection, image and output comparisons.
- SDK installation retains the verified, LF-normalized documentation on
  Windows instead of overwriting it with CRLF source files.

### Website

- The home-page forest example uses an imported foliage material to keep
  each tree's base, shadow, light and rim colors together.
- The butterfly benchmark precedes the forest, shows mobile results above
  the animation and restores a fresh preview after a run. Butterflies keep
  flying along their final heading for two more seconds before fading.
- Browsers revalidate stable paths outside Vite's hashed `assets/`, including
  WASM/runtime files, showcase manifests and documentation data.
- The built website includes the 0.8 specification and retains the frozen 0.7
  contract for historical migration links. Release notes remain readable offline.

## v0.7.2 — 2026-10-25

Product, editor, website and native binding packages: **0.7.2**. Source language:
**0.7.2**, including the vector overloads below. C API **0.4**, ABI / SONAME
**0.5** and the unversioned format remain unchanged. Language exports and
JSON diagnostics now include the source-version patch component.

### Language: vector overloads

Added **20 `vec2` overloads across 16 existing functions**. The complete list of
new signatures follows; all existing scalar and color overloads remain available.

| Area | Added overload |
| --- | --- |
| Drawing | `pixel(p: vec2, color: color) -> void` |
| Drawing | `rect(position: vec2, size: vec2, color: color) -> void` |
| Drawing | `rect(position: vec2, w: f32, h: f32, color: color) -> void` |
| Drawing | `rect(x: f32, y: f32, size: vec2, color: color) -> void` |
| Drawing | `line(a: vec2, b: vec2, thickness: i32, color: color) -> void` |
| Drawing | `oval(center: vec2, radii: vec2, color: color) -> void` |
| Drawing | `oval(center: vec2, rx: f32, ry: f32, color: color) -> void` |
| Drawing | `oval(x: f32, y: f32, radii: vec2, color: color) -> void` |
| Noise and procedural utilities | `noise(p: vec2, seed: i32) -> f32` |
| Noise and procedural utilities | `fault(p: vec2, seed: i32) -> f32` |
| Noise and procedural utilities | `noise.grad(p: vec2, seed: i32) -> f32` |
| Noise and procedural utilities | `noise.fbm(p: vec2, octaves: i32, seed: i32) -> f32` |
| Noise and procedural utilities | `noise.cell(p: vec2, seed: i32) -> f32` |
| Noise and procedural utilities | `noise.ridge(p: vec2, octaves: i32, seed: i32) -> f32` |
| Noise and procedural utilities | `warp(p: vec2, amount: f32, seed: i32) -> f32` |
| Noise and procedural utilities | `cell.jitter(cell: vec2, seed: i32) -> vec2` |
| Noise and procedural utilities | `dither(t: f32, p: vec2) -> f32` |
| Masks | `mask.offset(source: mask, offset: vec2) -> mask` |
| Math | `lerp(a: vec2, b: vec2, t: f32) -> vec2` |
| Math | `atan2(v: vec2) -> f32` |

Arguments evaluate once in signature order, including named and mixed calls.
`pixel`, `cell.jitter`, `dither` and `mask.offset` convert vector coordinates
exactly as `int()`: truncate toward zero, saturate to i32 and map NaN to zero.
`atan2(v)` is `atan2(v.y, v.x)`; vector `lerp` applies the existing clamped
scalar interpolation independently to x and y. Existing pixel results, C API
and binary format are unchanged.

### Native integrations

- Every backend consumes the shared Native/WASM pixel corpus, comparing all
  RGBA bytes and structured output bits. Unity Editor Gamma/Linear GPU checks
  remain local; standalone C# binding checks run in CI.
- Android `toBitmap()` preserves raw unpremultiplied RGBA. Use the explicit
  `toPremultipliedBitmap()` helper for Android Canvas/View drawing.
- Apple Swift package and multiplatform XCFramework builder, with CGImage,
  SpriteKit and Metal adapters independent of game code.
- Unity UPM package with native C# bindings, `.iprop` import previews,
  Texture2D/Sprite helpers and per-platform plugin builds.
- Android Kotlin/JNI AAR with a Bitmap adapter and host/device conformance.
- Python package with typed inputs, exact output bits, Pillow export and CLI.
- Shared native binding contracts, SDK source-package installation and
  runtime-only CMake builds for mobile and plugin cross-compilation.
- Strict zlib decoding through baseline inflate APIs for Android API 23
  compatibility, preserving decoded-size, checksum and trailing-byte checks.

### Website

- Asset Store links point to [iprop.store](https://iprop.store/) and show that
  the store is available.
- All seven pages ship unique descriptions, canonical URLs, Open Graph and
  X/Twitter cards, and structured data in static HTML. The build generates
  `robots.txt` and the sitemap from its page inventory.
- A shared link-preview image features the generated butterfly collection.

### Documentation

- Redesigned README with centered branding, a 4×4 collector display of the
  website's generated butterflies, and clearer integration and documentation
  navigation. The installed SDK includes its preview assets and license notice.

## v0.7.1 — 2026-10-15

Product/editor/website version: 0.7.1. Source language 0.7, the frozen
[0.7 specification](https://github.com/jCzachor6/infinite-props/blob/v0.7.1/spec/iprop-v0.7.md), C API 0.4 and ABI line 0.5 are
unchanged.

- The compiler and assembler default fuel budget rises from 2,000,000 to
  5,000,000. Recompiled assets record the new budget in `meta.fuel`; existing
  binaries keep the budget they were built with. Instruction costs, images,
  outputs and RNG are unchanged.

## v0.7.0 — 2026-10-15

Product/editor/website version: 0.7.0. Source language: 0.7. The binary format
is unversioned and specified by the frozen [0.7 specification](https://github.com/jCzachor6/infinite-props/blob/v0.7.0/spec/iprop-v0.7.md).
C API: 0.4, on ABI line / SONAME 0.5. Migration:
[from 0.6](https://github.com/jCzachor6/infinite-props/blob/v0.7.0/docs/language/migration-v0.7.md).

- Exact integer bounds, stable vector normalization and typed asset constants.
- Immutable lists with distinct/sort, captured samplers, sampling palettes,
  weighted/density distributions and deterministic steppers.
- Captured layers, explicit source-over, masks, clipping, morphology, internal
  resource exports and Gaussian blur.
- Unversioned binary format: the former header version bytes are reserved
  zeros, so earlier binaries need recompiling; implicit variant/archetype
  controls removed. C API 0.4 uses ABI 0.5; language-description schema 4
  describes explicit asset inputs; documentation manifest schema 3 drops
  `format_version`.
- Reserved source keywords require renaming before recompilation. See
  [migration from 0.6](https://github.com/jCzachor6/infinite-props/blob/v0.7.0/docs/language/migration-v0.7.md).
- Compiler: statically known invalid values are reported by the checker in
  source order with `IPS-CONST-003`; pure traps in unreached code stay runtime
  traps; nesting past 32 surface scopes and unstorable slots are located
  errors. Constant folding runs the VM's own operations.
- Runtime: opcode-indexed dispatch, one checked truncated draw for samplers and
  stepper quantiles, and layer captures that no longer inherit clips, so a
  painted layer is clipped exactly once.

## v0.6.0 — 2026-10-08

- Color channel reads, inclusive random ranges, analytic distributions and
  shared-coefficient color/vector gradients; binary format 0.5.
- Nested part instances with names/parents and caller/root-coordinate outputs.
- Extended language exports and Windows tool stack reservation.

## v0.5.0 — 2026-10-08

- Signed defaults, input i32, mixed palettes, declaration semicolons and
  consistent positional/named argument binding and evaluation.
- Full in-memory checking, structured diagnostics and comment-preserving
  atomic source formatting; lexer emoji aliases removed.
- C API 0.3 reflection, checked operations, retained parameters, typed outputs,
  image views and statistics on ABI 0.4.
- Compiler-backed LLM reference, export schemas and shared SDK/web documentation.

## v0.4.0 — 2026-10-05

- Simplified draw syntax, named builtins, numeric/color constructors and
  seed-isolated selection helpers.
- Compiler optimizations, bounded lossless zlib containers and production
  debug stripping, with explicit inspection flags.
- Language handbook, canonical formatter, 24 recipes and release packaging.

## v0.3.0 — 2026-10-02

- Vectors, distance fields, Bézier strokes, procedural noise, color/curve
  utilities, palette ramps and D4 part transforms.
- Typed control-flow validation, numeric boundary fixes and native/WASM parity.

## v0.2.0 — prepared for release, 2026-09-30

- Typed helpers, palettes, loops and pinned trigonometry/math.
- C API, SFML and Godot integrations; relocatable native SDKs and conformance.

## v0.1.0 — 2026-09-29

- Initial binary format, validated VM, seeded primitives, raster operations,
  structured outputs and linked parts.
- Source compiler, inspection/render tools, HTML5/WASM, editor and website.
