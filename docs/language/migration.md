# Migrating to 2.2

2.2 generates faster and lets threads work together; the language and the
results stay as they are. 2.1 added [mesh regions](mesh-regions.md) to 2.0.
2.0 removed fuel, the work limit and the deadline: nothing limits how long a
program runs, and a generation finishes, traps or is cancelled by its host.
The [specification](../../spec/README.md) describes the current contract. The
C API is **0.10** on ABI/SONAME **0.6**; the binary format has no version
field.

## From 2.1.2

Every 2.1.2 source compiles under 2.2 to the same bytes. A 2.2 runtime runs
every program that 2.1.2 compiled with the same image, outputs, random streams
and errors, and 2.1.2 runs every program that 2.2 compiles.

- C API 0.10 lets threads
  [share one loaded program](../c-api-contracts.md#threads) and appends the
  fields that lend threads to `iprop_execution_limits_ex`. It changes nothing
  else: a C client built against 0.9 runs on the 2.2 library as it is. The
  Python, Swift, Kotlin and C# wrappers of 2.2 need the 2.2 library and refuse
  an older one when they load.
- Those wrappers no longer make one generation wait for another. Closing or
  disposing a program does not wait either: it ends the program for new calls,
  and a generation that still runs finishes.
- The module functions behind the web API take a program that `load` returned
  in place of a file's bytes. `generate(bytes)` works as before and keeps the
  last program in memory.

## From 2.1.1

A regional draw may state `blend = surface.source_over`. Every 2.1.1 source
compiles under 2.1.2 to the same bytes, and a 2.1.2 runtime runs every program
that 2.1.1 compiled with the same image, outputs and random streams. A program
that states `blend = surface.source_over` needs a 2.1.2 runtime: a 2.1.1
runtime refuses to load it and reports an invalid mesh section.
`blend = surface.legacy` compiles as a draw without `blend` and needs nothing
newer.

## From 2.1.0

A regional draw may assign `normal` and `anisotropy`; 2.1.0 refused both.
Every 2.1.0 source compiles under 2.1.1 to the same bytes, and a 2.1.1 runtime
runs every program that 2.1.0 compiled with the same image, outputs and
random streams. A program whose regional draw assigns a direction map needs a
2.1.1 runtime: a 2.1.0 runtime loads it and stops its generation at that
assignment with error 3011, which names the map's kind.

## From 2.0

Every 2.0 source compiles under 2.1 to the same bytes, and a 2.1 runtime runs
every program that 2.0 compiled with the same image, outputs and random
streams.

- A program that enables mesh regions needs a 2.1 runtime: a 2.0 runtime
  rejects it while loading, with `unknown section id 12`. Any other program
  compiled by 2.1 still runs on 2.0.
- C API 0.9 adds the [mesh entries](../c-api-mesh.md) to 0.8 and changes
  nothing else: a C client built against 0.8 runs on the 2.1 library as it
  is. The Python, Swift, Kotlin and C# wrappers of 2.1 need the 2.1 library
  and refuse an older one when they load.

## From 1.1

Sources compile unchanged, and a program compiled by 1.1 keeps its image,
outputs and random streams.

### Sources

Every 1.1 source compiles to the same instructions. Only eight reserved bytes
of the program's metadata differ: 1.1 stored the default fuel budget of
25,000,000 there, 2.0 and later store zero.

A program that never ends no longer stops by running out of fuel; it runs
until its host cancels it. See [cancellation](tooling.md#cancellation).

Two operations that only fuel bounded now have memory limits:

| Operation | Limit |
| --- | --- |
| A list output | Each element charges 32 bytes to the 64 MiB generation data quota |
| `stream.push` | A call already holding 512 saved streams traps with a stack-limit error (3004) |

An `.ipa` assembly file cannot name a fuel budget: `ipa` reports
`unknown meta key 'fuel'`. Delete `fuel=` from its `meta:` line.

### Compiled programs

The runtime loads every program that 1.1 compiled and ignores its fuel
budget. Its image, outputs and random streams stay the same; only a program
that relied on running out of fuel behaves differently.

A program compiled by 2.0 or later needs a 2.0 or later runtime: a 1.1 runtime
rejects it while loading, with `fuel budget must be at least 1`. Ship the
runtime before the assets.

Runtime errors 3001 (out of fuel), 3015 (work limit) and 3017 (deadline) no
longer occur. 3016 still reports a cancelled generation.

### Hosts

Rebuild against C API 0.9. The library is `libipropc.so.0.6`,
`libipropc.0.6.dylib` or `ipropc-0.6.dll`, and CMake finds it with
`find_package(iprop 2.0 CONFIG REQUIRED)`. A wrapper refuses a 0.7 library
when it loads.

| C API 0.7 | C API 0.9 |
| --- | --- |
| `iprop_meta.fuel`, `iprop_program_info_ex` fuel fields | Removed |
| `iprop_result_stats_ex` fuel fields | Removed; image bytes and output elements remain |
| `iprop_execution_limits_ex.work_limit`, `.timeout_ns` | Removed; the cancellation handle and the poll remain |
| `iprop_work_stats_ex`, `iprop_result_query_work` | Removed |

The bindings follow the C API:

| Binding | Change |
| --- | --- |
| Python | `generate()` loses `work_limit` and `timeout_ns`; metadata and statistics lose their fuel and work fields |
| Swift | `ExecutionLimits(cancellation:)` only; `Metadata.fuel` and the fuel and work statistics are gone |
| Kotlin | `ExecutionLimits(cancellation = token)` only; the fuel and work fields are gone |
| Unity/C# | `new ExecutionLimits(token)` only; `Fuel`, `FuelBudget`, `FuelRemaining` and `FuelUsed` are gone |
| Godot | The `limits` dictionary accepts only `cancellation`; `IpropAsset` loses `fuel` and `work` |
| SFML | `ExecutionLimits` holds only the shared cancellation |
| HTML5/WASM | `generate()` rejects `workLimit` and `timeoutMs`; results carry no `fuel` or `work` |

[Cancellation](../execution-limits.md) lists each host's entry point.

A result's auxiliary images can now include [material maps](material-maps.md),
image kinds 2 and up, after the normal map. Select images by kind and skip
kinds you do not know.

### Tools

- `ipgen` loses `--work-limit`, `--timeout-ms` and `--work-stats`. Its result
  JSON reports no `fuel` and no `work`.
- `ipdis` prints no `fuel=` in the metadata line.
- `ipc --describe-language` writes schema 8; a reader of schema 7 must be
  updated. The fuel fields are gone: `random_range.with.fuel`,
  `surfaces.capture_fuel`, `surfaces.paint_fuel`,
  `surfaces.blur.positive_sigma_fuel`, `normal_maps.fuel`,
  `normal_maps.publication_fuel`, `masks.view_fuel`, `masks.algebra_fuel`,
  `masks.morphology_fuel`, `masks.clip_write_fuel` and
  `resource_exports.write_read_fuel`. The blur and normal-map `preflight` is
  `shared_arena_before_filter`, and `effect_rules.resource_traps` lists
  `call_depth_limit`, `stream_stack_limit`, `generation_data_limit` and
  `cancelled`. `source_rules.material_maps` and `normal_maps.image_kind` are
  new.
