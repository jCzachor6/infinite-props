# Runtime benchmarks

Retained datasets are historical observations for the commits and platforms
recorded in their manifests, rather than current performance guarantees:

- [C API captures](capi/README.md): load/generation samples, allocation traffic
  and adapter comparisons with executable/input identities.
- [Operation baseline](operations/README.md): CPU, allocation traffic and peak
  live bytes for the operation families, with a retained 0.8 reference and an
  independent bit compatibility gate.
- `runtime/language-v0.5-matrix.json` and `runtime/language-v0.6-matrix.json`,
  with their matching `*-reports-macos-arm64.tar.gz` archives: compatibility
  matrix summaries and retained detailed reports. Their names identify the
  historical source contract. Data and archives remain unchanged.

## Renderer timing

```sh
cmake --build build --target iprop_render_benchmark
build/tools/ipc benchmarks/bezier.ips -o build/bezier-benchmark.iprop
build/benchmarks/iprop_render_benchmark build/bezier-benchmark.iprop 80
```

`benchmarks/interpreter.ips` measures instruction dispatch and operand-stack
traffic in the same way; it draws almost nothing.

Output includes milliseconds per generation and the FNV-1a hash of all RGBA
bytes. Compilation and validation are outside the timed interval; VM
construction, execution and hashing are inside. Compare Release builds on the
same machine with alternating runs and medians. A timing change cannot justify
changed image bits.

## Palette ramps

```sh
python3 benchmarks/ramp.py --tools build/tools --output-dir build/ramp-benchmark
```

This writes fixtures and `results.json`, recording compiled bytes, errors and
PNG hashes for constant and dynamic ramps. It does not measure CPU speed. Use
the same compiler options and inputs when comparing results.
