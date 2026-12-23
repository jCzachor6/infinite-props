# The HTML5 backend

The reference CPU interpreter compiled to WebAssembly, with a small
JavaScript API: `generate(fileBytes, inputs) -> {width, height, data,
outputs, ...}`. The browser executes the exact same validated bytecode as the
desktop tools, so every frame is byte-identical to the desktop output.

## Layout

| Path | What |
| ---- | ---- |
| `bindings.cpp` | the embind surface (`iprop::generate`) |
| `CMakeLists.txt` | the Emscripten build |
| `js/api.js` | the browser-facing wrapper (`Iprop.create`) |
| `js/pool.js` | a pool of workers that generate at the same time (`IpropPool.create`) |
| `demo/index.html` | a demo page: three 5×5 seed grids (portrait/noise/plant) with a Regenerate button |
| `demo/assets/noise.ips` | the seed-varying noise demo; composed plant sources live in `examples/` |
| `test/conformance.js` | the golden conformance suite with pinned FNV-1a hashes |
| `test/harness.js` | pure helpers shared by the conformance scripts (sections, instructions, output bits) |
| `test/oracle.js` | expected values computed at test time by the independent Python oracles |
| `test/run-tests.js` | the Node test runner |
| `test/native-conformance.js` | compares WASM pixels and structured outputs with fresh native renders and verifies the pins |
| `test/png.js` | RGBA8 PNG decoder for native comparisons; regression tests cover all five row filters |
| `test/fixtures/loop1.ipa` | a three-pixel control-flow regression |
| `test/fixtures/bezier.ips` | SDF bit pins, bounded quadratic/cubic distances and both stroke forms |
| `test/assets/` | the test binaries (synced by `prepare.sh`) |
| `prepare.sh` | syncs the demo/conformance assets from the repo |

## Build

Requirements: Emscripten (tested with 6.0.10), CMake, Node.js with `node:test`,
and the desktop tools (`ipa`, `ipc`, `ipdis`, `ipgen`, `ipval`).

```sh
# From the repository root:
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel --target ipa ipc ipdis ipgen ipval

# 1. Build the WASM module:
emcmake cmake -S backends/html5 -B build/wasm -DCMAKE_BUILD_TYPE=Release
cmake --build build/wasm --parallel 4

# 2. Sync the demo and test assets:
sh backends/html5/prepare.sh

# 3. Copy the module next to the demo:
cp build/wasm/iprop.js build/wasm/iprop.wasm backends/html5/demo/
```

## Run

- **Demo:** serve `backends/html5/demo/` over HTTP (browsers block raw
  `file://` module loading) — e.g. `python3 -m http.server -d backends/html5/demo 8000`
  and open `http://localhost:8000`. The portrait sheet is pixel-identical to
  `examples/portrait-sheet.png`. The plant uses `examples/plant.ips` with
  its pot and flower parts; the noise uses `demo/assets/noise.ips`. Both
  vary with the seed (the noise golden fixture is seed-independent).
- **Conformance:** `node backends/html5/test/run-tests.js build/wasm` —
  runs the seven golden entries, verifies their FNV-1a pins against
  fresh native renders and the committed golden PNGs, and compares every
  RGBA byte and structured output across both backends. It also compiles
  the loop regression, noise, shapes, portrait, plant, language, math edges,
  SDF/Bézier queries and strokes, parts, and demo noise from source and
  compares multiple seeds and scaled renders. Boundary cases compare raw vector
  and color bits; trap cases compare failure reasons separately from images.
  A second argument can override the native tools directory (`build/tools`
  by default). Missing tools or mismatches fail the run.
- **Harness tests:** `node --test backends/html5/test/*.test.js` —
  tests all PNG filters, the pixel comparator and structured output
  normalization. The PNG decoder uses reconstructed left pixels for
  Sub/Average/Paeth.

## API

```js
const iprop = await Iprop.create("iprop.wasm"); // resolves to the API
const bytes = new Uint8Array(await (await fetch("portrait.iprop")).arrayBuffer());
const result = iprop.generate(bytes, { seed: 26 }); // {width, height, data, outputs}
iprop.drawToCanvas(canvas, result);                 // RGBA -> ImageData
```

`generate` inputs: `{seed, sizeX, sizeY, uniforms}` (all
optional; the numbers default to 0, and a zero size means the asset's own
size). `uniforms` sets declared inputs by name, like `ipgen --uniform`:
numbers for `u32` and `f32` inputs (a `u32` must be an integer in range; an
`f32` is rounded to binary32) and `"#RRGGBB"` or `"#RRGGBBAA"` strings for
colours. Undeclared names and mistyped values throw; omitted inputs keep their
defaults.

```js
const glow = iprop.generate(bytes, { seed: 26, uniforms: { v: 2, renderLayer: 1, magic: "#33ccff" } });
```

Loading validates a program and prepares it to run. `generate(bytes)` keeps the
last program loaded, so repeated calls with the same bytes load it once. A page
that switches between programs loads each one itself:

```js
const portrait = iprop.load(bytes);          // throws like generate for an invalid file
const other = portrait.generate({ seed: 27 }); // the same inputs, the same result
portrait.meshContract();
portrait.free();                             // or leave it to the garbage collector
```

`data` is a copied `Uint8Array` of RGBA pixels; `outputs` mirrors the desktop
`GenerationResult` (points/rects/circles/parts per named slot, with shared
`resources`). The raw module
function is `generate(fileBytes, seed, sizeX, sizeY[,
uniforms])`; `load(fileBytes)` of the module returns a program that it takes in
place of the bytes.

`images` lists the images published beside the main one and `normal` is the
[normal map](../../docs/native-bindings.md#normal-maps-and-other-auxiliary-images)
among them, or `null`. Each entry is `{index, kind, source, name, width,
height, rowStride, pixelFormat, alphaMode, storageOrigin, data}` with an owned
`Uint8Array`; `kind` is `iprop.IMAGE_NORMAL` or a material map kind (below)
and `source` is `iprop.SOURCE_AUTHORED` or `iprop.SOURCE_DERIVED`. Pass
`deriveNormal: true` to derive one for a prop that publishes none, or
`{depth, rounding, detail}` to set its parameters (zero keeps a default):

```js
const lit = iprop.generate(bytes, { seed: 26, deriveNormal: true });
if (lit.normal) gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, lit.normal.width, lit.normal.height, 0,
                              gl.RGBA, gl.UNSIGNED_BYTE, lit.normal.data); // linear data, not sRGB
```

The raw module function takes the request as a seventh argument:
`generate(fileBytes, seed, sizeX, sizeY, uniforms, execution, deriveNormal)`,
where `execution` is `null` or `{signal, cancelFlag}`.

A prop that declares [material maps](../../docs/language/material-maps.md#the-maps) publishes them after its normal map, in
kind order, each with its kind constant (`iprop.IMAGE_ROUGHNESS` and so on).
Every map is linear data except emission, the colour of the glow, encoded like
`data` (sRGB); a map that holds one value keeps it in R, G and B:

```js
const gloss = result.images.find(image => image.kind === iprop.IMAGE_ROUGHNESS); // undefined without one
```

Two inputs cancel a generation: `signal`, any object with a boolean `aborted`
such as an `AbortSignal`, and `cancelFlag`, an `Int32Array` over a
`SharedArrayBuffer` whose first element another thread sets to nonzero. The
runtime reads both while the program runs, also inside long operations.
`generate` is synchronous, so only a worker can set `cancelFlag` during the
call; shared memory needs a cross-origin isolated page. A cancelled generation
throws an `Error` with `reason` 3016 at `stage` 4 and publishes no result.
Nothing else limits how long a program runs.

```js
const flag = new Int32Array(new SharedArrayBuffer(4));
worker.postMessage(flag);                 // the worker calls Atomics.store(flag, 0, 1)
try { iprop.generate(bytes, { seed: 26, cancelFlag: flag }); }
catch (error) { if (error.reason === 3016) { /* cancelled */ } }
```

## Several workers

`pool.js` generates on as many workers as you like, without blocking the page
and without shared memory. Serve it next to `api.js`, `iprop.js` and
`iprop.wasm`, as the WASM package has them:

```js
const pool = IpropPool.create();             // or { workers: 4, base: "/wasm/" }
const stone = pool.load(bytes);
const images = await Promise.all([1, 2, 3, 4].map(seed => stone.generate({ seed })));
stone.free();
pool.close();
```

`generate` takes the inputs of the API above and resolves to the same result; the
pixels are handed over, not copied. Every worker loads a program once, when it first
needs it. An error rejects as `generate` throws it. An aborted `signal` rejects
at once: a job that has not started never will, and one that runs finishes
unheard.

## Typed part results

Generation uses the same checked C API 0.10 (ABI 0.6) implementation as native hosts.
Every output has `index`, `owner`, `count` and an ordered `parts` array in
addition to its existing fields. Kind 3 denotes `output list part`; old float
outputs retain their exact `valueBits`. Empty declarations remain present.
Each snapshot exposes every [C API part field](../../docs/c-api-part-outputs.md)
using camelCase names, with `{x,y}` points and four tint bytes. D4 and integer
translation are already effective, including enclosing static imports.

`result.resources[id - 1]` resolves each nonzero resource ID. One table entry
holds exact A8/RGBA `data`, or ordered `rings`/`regions` with explicit holes.
IDs are local to one result; zero means an absent optional texture and
`regionIndex == 0xffffffff` denotes a raster shape. Resources and snapshots
are owned JavaScript values, surviving later calls and WASM heap growth.
The public `Iprop` wrapper also owns its RGBA copy. Only the low-level module's
RGBA view remains borrowed until the next call. No persisted result format
is introduced. Checked errors additionally expose status/reason/stage and
location fields.

## Notes

- The module is built with `MODULARIZE=1` and `ENVIRONMENT=web,node`, so the
  same build serves the demo page and the Node test runner.
- The WASM heap is reused between `generate` calls; `js/api.js` copies the
  result so earlier results stay valid.
- C++ exceptions use native WebAssembly exception handling
  (`-fwasm-exceptions`) at compilation and linking, so validation failures and
  runtime traps become catchable JavaScript `Error` objects without routing
  every throwing call through JavaScript. It needs Chrome 95, Firefox 100,
  Safari 15.2, Node 17 or later; the butterfly benchmark generates about 3x
  faster than with Emscripten's JavaScript-based `-fexceptions`.
- Rebuild the pinned hashes in `test/conformance.js` whenever the semantics
  change intentionally (spec update first).

The native/WASM conformance compares every structured coordinate as raw
binary32 bits. `ipgen --float-bits` emits those bits as JSON integers; the
WASM binding exposes them in each slot's `valueBits` array before JS number
conversion. The math edge fixture pins NaN signs, infinities, signed zero,
infinite powers and unequal-magnitude angles.

The noise v2 fixture covers all six primitives, their raw binary32 pins,
the Worley feature two cells away, jitter at rounding boundaries and safe
lattice limits. A separate input-driven fixture checks matching native/WASM
traps for nonfinite inputs, octave/warp overflow and unrepresentable jitter
cells. Error comparisons are reported separately from image comparisons.

The curves fixture pins gain/quintic values, the finite `k = 1` limit,
color interpolation at gain endpoints and color/f32 ramps. Singleton
ramps are checked for helper drawing effects and exactly one RNG draw per
argument. Two error input values verify that a singleton f32 or color ramp
still executes an argument that traps.
