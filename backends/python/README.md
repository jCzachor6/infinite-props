# Python

A Python 3.10+ package using stdlib `ctypes` and the native C API 0.10 / ABI 0.6.
The runtime library is loaded separately; Pillow is an optional image-export
dependency. See the [shared contract](../../docs/native-bindings.md).

## Install

Build/install the [native SDK](../capi/README.md), then from the source root:

```sh
python3 -m pip install './backends/python[images]'
```

Without Pillow use `pip install ./backends/python`. SDK installations contain
the package source under `share/iprop/backends/python` as well.
Pass `library=/absolute/path/to/library` to `Program`, set `IPROP_LIBRARY`,
or install the library on the system's normal loader path. Native library
names are `libipropc.dylib`, `libipropc.so.0.6` or `ipropc-0.6.dll`.

## Use

```python
from infinite_props import Program, Color, F32, I32

with Program("stone.iprop") as program:
    image = program.generate(7, inputs={"tint": Color(138, 146, 153)})
    origin = (program.metadata.origin_x, program.metadata.origin_y)
    print(program.inputs)

image.to_pillow().save("stone.png")
collider = image.output("collider", owner=0)
```

Overrides use explicit `Color`, `F32`, `U32` or `I32` values. Each generation
starts with defaults; values are never coerced to a different declared type.
`F32.from_bits(...)` preserves exact binary32 input bits. Outputs expose
packed `values` as Python floats and `value_bits` as exact uint32 leaves,
including NaN payloads and negative zero. Results are immutable copies and
survive context-manager exit.

Threads may generate from one `Program` at the same time, and native generation
runs outside the interpreter lock:

```python
with Program("stone.iprop") as program, ThreadPoolExecutor() as pool:
    stones = list(pool.map(program.generate, range(100)))
```

`close()` ends a program for new calls; generations that still run finish.

Only cancellation stops a running generation: a program that never ends runs
until it is cancelled. `program.cancellation_token()` returns a one-way token;
pass it as `generate(cancellation=token)` and call `token.cancel()` from
another thread while generation is running. It uses a separate native atomic
flag and is freed automatically after its last reference. A token can also be
constructed with `CancellationToken(library=...)` for the same runtime
library. A cancelled generation raises `IpropError` with reason 3016.

`output list part` slots have `kind == OutputKind.PART`, an ordered `parts`
tuple and no packed float values. Each `PartSnapshot` exposes the complete
[C API record](../../docs/c-api-part-outputs.md), including source/texture
mapping, effective D4, integer translation, scales, anchor and bounds.
`image.resource(part.shape_resource)` resolves an entry in `image.resources`;
zero denotes an absent optional texture, and `region_index == 0xffffffff`
denotes a raster shape. A resource is copied once per result-local ID and
contains either exact A8/RGBA `data`, or `rings` and `regions` with explicit
hole indices. Tuples/bytes are immutable and survive native result/program
destruction and later generations. The wrapper negotiates both capabilities
and enables typed generation automatically.

`image.normal` is the [normal map](../../docs/native-bindings.md#normal-maps-and-other-auxiliary-images)
published with the image, or `None`; `image.images` lists every auxiliary
image and `program.images` what the program declares. Each `AuxiliaryImage`
has `kind`, `source` (`ImageSource.AUTHORED` or `DERIVED`), `name`, its size
and owned `rgba` bytes, plus `to_pillow()`. `generate(derive_normal=True)`
derives one for a prop that publishes none; pass
`DerivedNormal(depth=..., rounding=..., detail=...)` to set its parameters.

```python
lit = program.generate(7, derive_normal=True)
if lit.normal:
    lit.normal.to_pillow().save("stone-normal.png")
```

The [material maps](../../docs/language/material-maps.md#the-maps) of a prop come through the same list, after any normal
map and in kind order. `image.image_of(ImageKind.ROUGHNESS)` returns the image
of a kind, or `None`. Every map is linear data except emission, the colour of
the glow in sRGB like the main image; a map that holds one value keeps it in
R, G and B. Alpha is 255 in every map.

`to_pillow()` copies top-left RGBA bytes and interprets stored channels as
straight RGBA for presentation. Raw data retains the runtime's legacy
destination alpha tag, as described in the shared guide.

The CLI accepts repeated named overrides and prints the existing
point/rect/circle geometry/statistics JSON. Programs declaring part outputs
receive an explicit error before writing an image; use the Python result API
for full typed data. No persisted result format is introduced.

```sh
iprop-python stone.iprop stone.png --seed 7 --input 'tint=#8a9299'
iprop-python stone.iprop stone.png --normal-output stone-normal.png --derive-normal
# Equivalent: python3 -m infinite_props ...
```

`--normal-output` also saves the normal map and fails before writing anything
when the prop publishes none; `--derive-normal` asks the runtime to derive
one. `--roughness-output` and the option of every other map
(`--<kind>-output`) save the material maps the same way. The JSON gains an
`images` list only when an image was published.

## Verify

Prepare shared fixtures, install the package and set the library path:

```sh
IPROP_FIXTURES="$PWD/build/binding-fixtures" \
IPROP_LIBRARY="$PWD/build/backends/capi/libipropc.dylib" \
python3 -m unittest discover -s backends/python/tests -v
```

Choose the corresponding library name on Windows/Linux. Tests use the
actual library, including Unicode/NUL names, raw f32 bits, ownership, errors,
size overrides and concurrent calls. With Pillow installed, verify image
conversion and CLI exports as well.

Replay the complete [shared pixel corpus](../../docs/native-bindings.md#required-pixel-equality-gate)
through Python and Pillow after generating it:

```sh
python3 backends/test/check-pixel-corpus.py build/backends/capi/libipropc.dylib build/pixel-corpus
```

The Linux sanitizer harness runs both allocators: `malloc` with ASan/UBSan
checks Python-owned buffer bounds, then ordinary `pymalloc` with LSan checks
native lifetime without CPython 3.12's retained small-string noise. A separate
interpreter baseline must pass; intentional native heap overflow and leak
probes must still fail with their named C++ frames. Suppressions match only
CPython allocator functions, never the native library or ctypes as a whole.
