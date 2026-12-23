# The C API (`backends/capi/`)

The stable C interface every native host links against: SFML, Godot (the
GDExtension wraps this library), the tools and any engine integration. It
ships as a shared library and a static twin, both named `ipropc`.
Results carry [typed dynamic-part results](../../docs/c-api-part-outputs.md),
shared geometry with holes and exact A8/RGBA resources.
`IPROP_CAP_EXECUTION_LIMITS` advertises `iprop_generate_controlled`, which
accepts a cancellation token and an optional poll; nothing else limits how
long a generation runs. Its descriptor uses the same sized-prefix/canary rules
as the queries, and a cancelled generation preserves the caller's result
pointer. `IPROP_CAP_AUX_IMAGES` and `IPROP_CAP_DERIVED_NORMAL` advertise
[auxiliary images](../../docs/c-api-aux-images.md), the first kind being the
normal map of a prop that declares `output normal`;
`iprop_generate_derived_normal` asks the runtime to derive one for a prop that
does not. `IPROP_CAP_MATERIAL_MAPS` adds the
[material maps](../../docs/c-api-aux-images.md#reading-a-material-map) of a
prop (kinds 2 and up), after its normal map; a client that does not know a
kind skips it. `IPROP_CAP_MESH_REGIONS` advertises
[mesh regions](../../docs/c-api-mesh.md): `iprop_generate_mesh` paints the
named regions of a host mesh into the image.
On Windows the static archive is named `ipropc_static` to avoid colliding
with the DLL's import library. Shared consumers use the header's DLL import
annotations; static consumers define `IPROP_CAPI_STATIC` (the CMake target
propagates it automatically).

## Installation

```sh
cmake --build build --parallel
cmake --install build --prefix /path/to/iprop
```

An external CMake project uses `find_package(iprop 2.0 CONFIG REQUIRED)`
with that prefix in `CMAKE_PREFIX_PATH`, then links `iprop::capi` (shared)
or `iprop::capi_static`. The shared target can be consumed by a C-only
project. Static consumers enable C and C++ in `project(... LANGUAGES C CXX)`
and use the C++ linker (`LINKER_LANGUAGE CXX`) for the C++ runtime.
The installed DLL/import library and static archive have distinct names.
The shared library uses ABI line / SONAME `0.6`, with product compatibility
floor `2.0.0`. Build every C client with the current header. Windows uses `ipropc-0.6.dll`; ELF and
macOS use the 0.6 loader identity. Product, source, file, API and ABI versions
are independent. Requests below product 2.0 are rejected by the installed
CMake package. See the
[ABI contract](../../docs/c-api-abi.md).

The prefix includes all six CLI tools, examples, specifications, language/
optimization/release documentation and the
enabled SFML/Godot integrations. Shared SFML libraries are included;
Linux graphics/font libraries and the Godot engine/export templates are
system dependencies. Godot's installed preset has empty template paths;
set them locally before exporting, following its README.

The documentation manifest records separate product, source language, C API
and C ABI versions. The generated handbook is
`share/iprop/docs/language-v2.1.2.md`, named after the source language. See
[current export contracts](../../docs/export-contracts.md).

The file format is unversioned, in plain or compressed form: the header bytes
after the magic are reserved zeros in the compressed envelope and in the
expanded payload. Loading validates
the complete file before generation and the program owns the expanded bytes.
Untyped and checked entry points share the current layouts; there is no
adapter for other ABI layouts. CMake consumers
also need zlib 1.2.9 or newer; Windows CI
links static zlib with the shared MSVC runtime (`x64-windows-static-md`).
When using this vcpkg triplet, set `ZLIB_USE_STATIC_LIBS=ON` and include its
prefix in `CMAKE_PREFIX_PATH` for both the library and external consumers.
This also recognizes the `zs`/`zsd` names used by zlib 1.3.2 on Windows.

## C99 examples

[`examples/c/parameter_panel.c`](../../examples/c/parameter_panel.c) builds a
host-owned model from root-input reflection. Rows keep the resolved root ID,
stored type, exact default bits and a copy of every name byte. The example
frees the program before printing those rows. Empty names and embedded NUL
are preserved; names are displayed as hex with a byte count. Source `i32`
aliases appear as U32 bit patterns. The schema supplies no UI ranges or
recoverable signed source type. Borrowed program views expire at
`iprop_program_free`, even if a parameter handle retains internal program data.

[`examples/c/render_inputs.c`](../../examples/c/render_inputs.c) renders an
asset with host-chosen inputs: `iprop_program_load_ex`, one parameter set
filled from `name=value` arguments through the typed named setters (by the
type `iprop_parameters_get_named` reports), `iprop_generate_ex`, the borrowed
image view written as an RGBA PAM file and the result statistics. Every
failure prints the structured status, reason, stage and VM location, e.g.
`missing=1 failed: input name was not found (status 4, reason 4005, stage 3)`.

The sources and their standalone CMake project ship in
`share/iprop/examples/c` in the installed SDK. Build them from a relocated SDK,
compile a real source fixture and run both linkages (`SDK` is the relocated
prefix):

```sh
cmake -S "$SDK/share/iprop/examples/c" -B panel-build -DCMAKE_PREFIX_PATH="$SDK"
cmake --build panel-build --config Release
"$SDK/bin/ipc" "$SDK/share/iprop/examples/recipes/24-uniform-emblem.ips" -o panel.iprop
./panel-build/parameter_panel_shared panel.iprop
./panel-build/parameter_panel_static panel.iprop
./panel-build/render_inputs_shared panel.iprop emblem.pam accent=#ff8800 density=3
```

With a multi-configuration generator the executables are under
`panel-build/Release`; Windows shared execution also needs the SDK's `bin`
directory in `PATH`. The static target propagates `IPROP_CAPI_STATIC` and its
runtime dependencies. The panel reflects declarations without generating an
image or constructing parameter handles.

The standalone project uses `find_package(iprop 2.0 CONFIG REQUIRED)` and
links `iprop::capi` / `iprop::capi_static`; the static executable selects the
C++ linker, while its source is still compiled as C99.

## The surface

`iprop.h` is the whole contract — C99, no C++ in the ABI:

- `iprop_program_load(bytes, length, &program, err, err_size)` — loads and
  validates an `.iprop` binary. The program handle owns its buffer; it is
  reusable across generations.
- `iprop_program_meta(program, &meta)` — the declared size and origin.
- `iprop_generate(program, &options, &result, err, err_size)` — one
  (seed, size, uniforms) tuple → RGBA8 pixels plus the
  named structured outputs.
- `iprop_result_image(result, &image)` — a borrowed view: width/height,
  the row-major RGBA8 pixels and the output slots (name, kind, list flag,
  packed float values and owner, in the global slot order of spec §4.3).
  `owner == 0` identifies the root; `owner == N+1` identifies part N.
- `iprop_program_free` / `iprop_result_free`.
- `iprop_image_view_ex_init` / `iprop_result_query_image` — sized borrowed
  image storage under `IPROP_CAP_IMAGE_VIEW`, with actual dimensions, byte
  count, tight row stride, RGBA8 format and explicit top-left/legacy alpha
  semantics. The pointer and bytes match the unchanged legacy image view.
  See [image views](../../docs/c-api-images.md).
- `iprop_result_aux_image_count/get/find` — sized borrowed views of the images
  published beside the main one under `IPROP_CAP_AUX_IMAGES`: kind (normal or
  a material map), source, name and opaque top-left RGBA8 pixels of the main
  image's size.
  `iprop_program_aux_image_count/get` list what a program declares, and
  `iprop_generate_derived_normal` adds an opt-in derived normal image. See
  [auxiliary images](../../docs/c-api-aux-images.md).
- `iprop_program_mesh_contract`, `iprop_program_mesh_region_get` and
  `iprop_program_mesh_draw_get` — the root's mesh regions and draws under
  `IPROP_CAP_MESH_REGIONS`; `iprop_generate_mesh` generates through a host
  mesh. See [mesh regions](../../docs/c-api-mesh.md).

- `iprop_result_output_count/get/find` — every generated slot in original
  global order, exact owner/name lookup and sized views of legacy pointers.
  `iprop_result_output_point/rect/circle` copy one checked typed element with
  explicit capacity. See [result outputs](../../docs/c-api-result-outputs.md).

Every pointer the host receives (pixels, output names, values) is borrowed
from the result handle and valid until `iprop_result_free`; the host never
allocates on the library's behalf. Failures return a status code
(`IPROP_OK` / `IPROP_E_OOM` / `IPROP_E_FORMAT` / `IPROP_E_TRAP` /
`IPROP_E_ARGUMENT`) and, when the caller passes a buffer, a located
message.

## The ABI policy

1. **One stable surface.** The C API is the only ABI the project
   guarantees; the C++ runtime, compiler and tools are implementation
   details and may change freely.
2. **Independent versions.** `IPROP_API_VERSION_MAJOR`/`_MINOR` describe
   the header's API feature set, currently `0.10`. Product, source language,
   binary format and ABI loader identity are separate contracts. API `0.10`
   uses ABI line `0.6`; clients build with its header.
3. **Opaque handles.** `iprop_program`/`iprop_result` are incomplete
   types to consumers; their layout is private.
4. **Borrowed, not owned.** Pointers delivered to the host are valid
   until the owning handle's `_free`.
   [Threads may share a program](../../docs/c-api-contracts.md#threads);
   every other handle serves one at a time. There is no global state.
5. **Current layouts.** API 0.10 layouts belong to ABI 0.6. Field offsets and
   array strides are checked by C99 clients against shared and static libraries.
6. **Ownership is explicit.** Success hands exactly one handle to the
   caller to free; failure hands none.

The [ABI contract](../../docs/c-api-abi.md) records the current loader line,
supported layouts, generation behavior and rules for sized descriptors, UTF-8
views, collection strides and safe initialization. The capability query
identifies the loaded library's functions.

## The loaded library

Header macros identify the API used to compile a client. Query the actual
loaded library before choosing optional behavior:

```c
iprop_library_info_ex info = {0};
info.struct_size = sizeof(info);
if (iprop_library_query(&info) == IPROP_EX_OK) {
    /* product_major/minor/patch, api_major/minor, abi_major/minor,
       capabilities; the format_* fields are reserved zeros */
}
```

The descriptor may be a shorter prefix or a larger future allocation. The
query requires four bytes for `struct_size`, preserves that value and writes
only complete known fields inside the declared capacity. Unknown tail bytes
are untouched; failure leaves the descriptor unchanged. There is no borrowed
storage or global error state. Initialize it with caller-side zeroing plus
the actual capacity, or with `iprop_library_info_ex_init(&info, sizeof(info))`.
The initializer also writes only complete known fields in that allocation.

`iprop_generate_options_ex` is separate from the old generation options.
Use `iprop_generate_options_ex_init(&options, sizeof(options))` to initialize
seed and dimensions to zero (source dimensions), with
no requested flags. The common options reader supplies these defaults for
absent fields and rejects unknown flag bits. It requires
`IPROP_GENERATE_PART_OUTPUTS` (after negotiating `IPROP_CAP_PART_OUTPUTS`)
for any part output declaration, including empty and uncalled slots. Without
that opt-in, checked generation returns `E_UNSUPPORTED` before execution or
result allocation. It snapshots values
before passing them to execution; failed validation publishes no partial
options. The public consumer is `iprop_generate_ex`.
Future input fields requesting behavior must use a recognized flag and
negotiated capability. A nonzero unknown tail alone does not request behavior.

`iprop_error_ex` establishes typed status/reason/stage and optional location
fields. `iprop_error_ex_init(&error, sizeof(error))` initializes success with
absent locations. Container and expanded offsets have explicit coordinate
spaces; function/PC and a usable debug line have presence bits. No filename
or column is invented. See the [error contract](../../docs/runtime-errors.md).
The descriptor accepts a caller-owned `message_buffer`/`message_capacity`
and reports full `message_required_bytes` (excluding NUL) and truncation.
The common error sink clears success and renders argument/OOM/runtime messages
without allocating. Checked load/program/library queries use this
policy, as does `iprop_generate_ex`. See the
[implemented checked operations](../../docs/c-api-checked.md).

The shared new-operation boundary distinguishes typed argument/setup errors,
load/validation errors, actual execution traps, OOM and unexpected internal
exceptions. Legacy calls retain their old classification. See the
[status policy](../../docs/runtime-errors.md#new-status-policy-and-exception-boundary);
the shared runtime core is consumed by checked load/query adapters and the
legacy adapters, each with its documented policy.

New collections use count/get/find accessors returning one caller-sized
descriptor at a time. They do not return arrays whose stride depends on a
newer `sizeof`. All initializers reject null or capacities below four without
a write, preserve unknown tail/padding bytes, and require no allocation.

The development API reports library-query/sized-descriptor capabilities and
`IPROP_CAP_PROGRAM_LOAD_EX`, `IPROP_CAP_PROGRAM_QUERY`,
`IPROP_CAP_STRUCTURED_ERRORS`, `IPROP_CAP_LIBRARY_QUERY_EX` for implemented
checked load/metadata queries. `IPROP_CAP_ROOT_INPUT_REFLECTION` advertises
implemented root-input count/get/find and its sized declaration initializer;
see [exact name/default reflection](../../docs/c-api-reflection.md).
`IPROP_CAP_OUTPUT_DECLARATIONS` advertises the stored root/part output schema,
including empty slots, through count/get/find by owner and exact name; see
[output declarations](../../docs/c-api-output-declarations.md).
`IPROP_CAP_PART_REFLECTION` advertises the stored part table and its input
signatures; see [part geometry and signatures](../../docs/c-api-parts.md).
`IPROP_CAP_METADATA_EXTENDED` advertises appended emission and physical
container fields in the existing program descriptor; see
[extended metadata](../../docs/c-api-metadata.md).
`IPROP_CAP_RESULT_STATISTICS` advertises the sized completed-result query for
owned pixel bytes and output element count; see
[result statistics](../../docs/c-api-statistics.md).
`IPROP_CAP_RESULT_OUTPUTS` and `IPROP_CAP_TYPED_OUTPUTS` independently advertise
the [generated slot views and typed copies](../../docs/c-api-result-outputs.md).
`IPROP_CAP_PARAMETERS` advertises retained root parameter handles with generic
get/set, clone and reset; see [parameter values](../../docs/c-api-parameters.md).
`IPROP_CAP_PARAMETERS_TYPED` separately advertises scalar/RGBA8 setters by
resolved ID or exact UTF-8 name, including the U32 bit helper for signed i32.
`IPROP_CAP_PARAMETER_OVERRIDES` advertises strict override lists with an
explicit element stride: unknown, duplicate, mistyped or malformed elements are
rejected with stable reasons before any value changes.
`IPROP_CAP_GENERATE_EX` advertises checked generation from those validated
parameters. Typed output value accessors receive capabilities only when
implemented.
`IPROP_CAP_AUX_IMAGES` advertises the auxiliary-image queries on programs and
results, and `IPROP_CAP_DERIVED_NORMAL` the generation entry that can derive a
normal image; see [auxiliary images](../../docs/c-api-aux-images.md).
`IPROP_CAP_SHARED_PROGRAM` promises that threads may
[use one loaded program at the same time](../../docs/c-api-contracts.md#threads),
and `IPROP_CAP_LENT_THREADS` that a host may lend threads to one generation.
Host memory limits are not advertised by this API. A larger API minor number
alone does not imply a capability.

## The conformance

`test/conformance.c` runs C-only suites in `test/golden.c`, `test/errors.c`
and `test/generation.c`; common assertions and fixtures live in
`test/test_support.{h,c}`. The golden corpus (the portrait at five seeds,
shapes, noise, parts) is assembled to `.iprop` at build
time and driven through the C entry point, compared pixel-exactly against
the committed golden PNGs and the pinned structured outputs, and the
error paths are exercised (junk bytes → `IPROP_E_FORMAT` with a message;
null arguments → `IPROP_E_ARGUMENT`). Current `.ips` sources also cover
typed helpers, palettes, loop control, pinned math bits, empty lists,
output owners, plant composition, authored input combinations and
size/uniform overrides. It runs under `ctest` as
`capi_conformance`.
