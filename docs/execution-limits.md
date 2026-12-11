# Cancellation

Nothing limits how long a program runs: a host stops a generation by
cancelling it, and a program that never ends runs until it is cancelled. A
cancellation token is one-way and cooperative, not a reusable interrupt or a
wall-clock guarantee.

The runtime checks for cancellation about every 1024 logical work steps,
also inside long operations, and bulk copies use at most 32 KiB per chunk;
the [cancellation contract](../spec/cancellation.md#polling) states exactly
when. Allocation, scheduling and cleanup are outside a hard latency guarantee.
Successful image/output/RNG results are deterministic; cancellation instead
fails the generation with reason 3016 (cancelled). No partial result is
published. Retained previous results remain valid. Memory is bounded by the
64 MiB generation arena and canvases by 16384 pixels per side.

| Host | Entry and details |
| --- | --- |
| C/C++ | `iprop_generate_controlled` with a sized `iprop_execution_limits_ex` descriptor, a shared cancellation handle and an optional poll; [ABI policy](c-api-abi.md). |
| HTML5/WASM | Generation options and optional shared worker cancellation; [binding guide](../backends/html5/README.md). |
| Python | `generate(..., cancellation=token)`; [guide](../backends/python/README.md). |
| Swift | `generate(..., limits: ExecutionLimits(cancellation: token))`; [guide](../backends/apple/README.md). |
| Kotlin/JNI | `generate(..., limits = ExecutionLimits(cancellation = token))`; [guide](../backends/android/README.md). |
| Unity/C# | `Generate(..., limits: new ExecutionLimits(token))`; [guide](../backends/unity/README.md). |
| Godot | Optional `limits` dictionary with a `cancellation`; [guide](../backends/godot/README.md). |
| SFML | `ExecutionLimits` and shared native cancellation; [guide](../backends/sfml/README.md). |
| CLI | `ipgen` has no controls; stop the process to stop a generation. |

All bindings use the same checked C API contract (0.8 / ABI 0.6).
