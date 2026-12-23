# Cancellation

A host stops a running generation by cancelling it. Nothing else limits how
long a program runs: a program that never ends runs until it is cancelled.
Cancellation is cooperative: the host sets a one-way token or answers a poll,
and the runtime checks at bounded intervals, also inside long operations.
This document defines the cancellation sources, where the runtime polls them,
the failure of a cancelled generation, recovery and reuse, and the C API
entry.

## Sources

The execution limits of a generation (`ExecutionLimits`, passed as
`GenerationInputs.limits`) hold two optional cancellation sources:

- a shared `CancellationToken`, an atomic flag. Cancelling it is one-way: a
  cancelled token never becomes uncancelled. Any thread may cancel it.
- a synchronous host poll with a context pointer, which returns true to
  cancel. It runs on the generation's thread, must be bounded, and must not
  throw, reenter the VM or modify the generation's inputs. It serves
  cancellation that lives in host-owned memory, such as a shared-memory flag
  set by a WebAssembly worker.

A poll reads the token first and calls the host poll only when the token is
not cancelled; either source cancels. Without either source, nothing cancels
the generation.

Cancellation only terminates execution. It never changes random draws,
arithmetic, or the pixels, outputs or metadata of a generation that succeeds.
The runtime reads no clock.

## Polling

The runtime counts **logical work steps** and polls the sources at least once
every 1024 steps (`kWorkPollInterval`), also inside long operations. It also
polls when setup begins, when execution begins, after the last instruction
and, in the C API, after the result is packed. One count spans the whole
generation: setup, helpers, nested static parts, geometry, dynamic parts and
result packing share it, and neither a builtin call nor a helper return
resets it.

A logical step is a bounded unit of work, not a machine instruction: it may
contain bounded scalar math, including at most 25 curve Newton evaluations.
Long algorithms poll before their next bounded step. An operation may count a
bounded batch of steps, such as one row of a pass, before doing them; a poll
that the batch brings due happens before the batch.

### Work steps

These count as logical steps:

- every VM dispatch and implicit return, every input, local and output that
  setup traverses, and every instruction of a control-table scan;
- four corners for value and gradient noise and three for fault; one step
  per fBm octave besides that octave's gradient corners; 25 candidates and
  five row steps for Worley. An eight-octave `noise.fbm` or `noise.ridge`
  therefore counts 40 kernel steps, and the three four-octave fBm calls of
  `warp` count 60. `noise.warp_vec` with amount zero samples nothing, and
  `noise.fbm_config` with gain zero samples one octave only;
- raster rows, pixels, polygon edges, morphology samples, blur taps and
  channels, the height, smoothing and direction steps of normal maps,
  clipping, painting, and texture and part scans; a curve or distance query
  counts 25 steps (five candidates of at most five Newton evaluations);
- contour, Voronoi, offset, raster and bevel iterations, sorting and sifting,
  topology validation, and region and part metadata traversals;
- distribution iterations and point scans, list comparisons, comparisons of
  referenced distribution points, and sampler and stepper batch elements;
- buffer initialization and copy slots, UTF-8 name bytes, the elements that
  geometry storage relocates when it doubles its capacity, and result records
  and float leaves.

### Chunks and bounded calls

Initialization and copies of buffers proceed in chunks of at most 1024
elements and at most 32 KiB, whatever the element width, and strings in
chunks of at most 1024 bytes; the runtime polls after each chunk. Growing
control tables count a step for each element they move, and geometry storage
counts a step for each element it constructs, also inside loops whose steps
were counted in advance.

### Lent threads

A host may lend threads to a generation. A long pixel operation then runs in
bands, and each band counts its own steps and polls the token at least once
every 1024 of them. The host poll belongs to the generation's thread, which
asks it between two calls to the host's threads. Lent threads change no pixel,
output or random draw, nor which error a generation reports.

Fixed bounded scalar kernels and fixed automatic workspaces run as single
calls between polls. The largest fixed Voronoi workspace is statically capped
at 32 KiB; lists and distributions hold at most 256 elements, call depth is
at most 256, locals at most 1024 and operand depth at most 512.

### Outside the guarantee

1024 is a count of logical steps, not a time. Allocation, system scheduling,
cleanup after a cancellation and the time a host poll takes have no portable
wall-clock bound. Loading and validation, later standalone result queries and
host rendering or encoding are not part of a generation and never poll. The
VM result copy and the C result packing that deliver a generation are part of
it and poll before the result is published.

## Failure

A poll that finds a cancellation fails the generation with reason 3016
(`Cancelled`), an Execute-stage trap (stage 4), also during setup and result
packing. A cancellation during execution reports the location of the
executing instruction; one during setup or result packing reports no
instruction location. A cancelled generation publishes no result, partial or
complete: the failed VM rejects access to its result and releases the arena
resources it has not published. Results of earlier generations stay valid. A
cancellation that arrives after the final poll is not observed: the
generation completes and publishes its result.

## Recovery and reuse

Cancellation changes neither the program nor its parameters. After a
cancelled generation the same program generates again, and a generation that
is not cancelled gives the same result as if no generation had been
cancelled. A token cannot be reset: every generation that uses a cancelled
token fails at the first poll of its setup. Create a new token for each
operation that is to be cancelled on its own. A token may serve several
calls; keep it alive until every call that uses it has returned.

## C API

`IPROP_CAP_EXECUTION_LIMITS` (bit 20) advertises these entries:

```c
typedef uint32_t (*iprop_cancel_poll)(void* context);
typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    const iprop_cancellation* cancellation;
    iprop_cancel_poll poll;
    void* poll_context;
    iprop_parallel parallel; /* IPROP_CAP_LENT_THREADS from here on */
    void* parallel_context;
    uint32_t threads;
} iprop_execution_limits_ex;

iprop_status_ex iprop_execution_limits_ex_init(iprop_execution_limits_ex* out, uint32_t capacity);
iprop_status_ex iprop_cancellation_create(iprop_cancellation** out, iprop_error_ex* error);
void iprop_cancellation_cancel(iprop_cancellation* token);
uint32_t iprop_cancellation_is_cancelled(const iprop_cancellation* token);
void iprop_cancellation_free(iprop_cancellation* token);
iprop_status_ex iprop_generate_controlled(const iprop_program* program,
    const iprop_generate_options_ex* options, const iprop_parameters* parameters,
    const iprop_execution_limits_ex* limits, iprop_result** out_result, iprop_error_ex* error);
```

`iprop_generate_controlled` generates as `iprop_generate_ex` does, under the
cancellation that `limits` describes; a null `limits` means no cancellation.
`iprop_generate_derived_normal` takes the same descriptor for a
[derived normal map](maps.md#91-derived-normal-map).

The descriptor follows the
[sized-descriptor rules](../docs/c-api-contracts.md#sized-descriptors-and-failures):
`struct_size` is the caller's capacity, at least four bytes; a field is read
only when it lies completely within `struct_size`, an absent field is null,
and bytes past the known fields are never read. `flags` must be zero. A
descriptor smaller than four bytes or nonzero `flags` fail the call with
`IPROP_EX_E_ARGUMENT` at the Arguments stage, before setup.
`iprop_execution_limits_ex_init` fails with `IPROP_EX_E_ARGUMENT` and writes
nothing when `out` is null or `capacity` is below four; otherwise it sets
`struct_size` to `capacity` and every other field that lies completely within
`capacity` to zero, and leaves all other bytes untouched.

- `cancellation` is a token from `iprop_cancellation_create`, or null.
  `iprop_cancellation_cancel` cancels it from any thread; cancelling it again
  changes nothing. `iprop_cancellation_is_cancelled` returns 1 for a
  cancelled token and 0 otherwise, also for null. `iprop_cancellation_cancel`
  and `iprop_cancellation_free` do nothing for null. The call retains the
  token's flag while it runs; keep the handle alive until every call that
  uses it has returned.
- `poll`, when not null, is the host poll: the runtime calls it with
  `poll_context`, and a nonzero result cancels. It runs on the generation's
  thread, must be bounded, must not throw or reenter generation, and may read
  host-owned atomic or shared memory. `poll_context` is borrowed for the
  call.
- `parallel`, `parallel_context` and `threads`
  [lend threads](../docs/c-api-contracts.md#threads) to the generation.

A cancelled call returns `IPROP_EX_E_TRAP` with reason
`IPROP_REASON_CANCELLED` (3016) and stage `IPROP_STAGE_EXECUTE` (4), leaves
`*out_result` unchanged and publishes nothing. A result of an earlier call
stays valid until the host frees it.

## Hosts

The bindings listed in the [host guide](../docs/execution-limits.md) cancel
through this C API. A WebAssembly generation is one synchronous call: an abort
signal that is already aborted cancels at the first poll, but an event queued
on the same JavaScript event loop cannot run during the call. To cancel a
running generation, another worker stores a nonzero value in the first
element of an `Int32Array` over a `SharedArrayBuffer` (`cancelFlag`), which
every poll loads. A cancellation source that throws counts as cancelled, so
no JavaScript exception crosses native frames.
