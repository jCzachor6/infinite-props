# Infinite Props specification

These documents are the contract of the `.iprop` format and its virtual
machine. Together they define the container, every instruction and
descriptor, the numeric, random and raster algorithms, validation and what a
host sees. Each topic document defines its instructions and rules completely.

| Document | Contract |
| --- | --- |
| [Format and virtual machine](format.md) | Container, sections, types, encodings, instructions, execution, numeric, random and raster algorithms, validation, compression, mesh regions and host contracts |
| [Noise](noise.md) | Scalar noise kernels and direct noise masks |
| [Geometry handles](geometry.md) | The five handle descriptors, shared ownership, wire storage and limits |
| [Voronoi](voronoi.md) | Sites, placement, metrics, relaxation and topology |
| [Contours](contours.md) | Coverage interpolation, connectivity, holes and simplification |
| [Regions](regions.md) | Offsets, filtering, provenance, adjacency, rasterization, gaps and bevels |
| [Parts](parts.md) | Dynamic parts and typed part exports |
| [Named seeds](named-seeds.md) | The `seed` type, `seed.initial` and `.fork` |
| [Normal and material maps](maps.md) | Image kinds and their backgrounds, direction encoding and captures, orientation-aware paint, image outputs, publication, the derived normal map and host results |
| [Cancellation](cancellation.md) | How a host stops a generation |

The binary format has no version field. Product and source language are
2.1.2; the C API is 0.10 on ABI/SONAME line 0.6 and the language description
uses schema 8. These versions are independent.

An implementation must reject reserved fields, flags and instructions it
cannot honor. Exact kernels and wire encodings must match these documents;
conformance tests resolve disagreements between implementations.

The [language handbook](../docs/language/index.md) defines authoring, and
[migrating to 2.1](../docs/language/migration.md) lists what changed for
sources, programs and hosts of earlier releases. Publication requires a dated
changelog, a matching tag and the release gates in
[CI and publication](../docs/ci.md).
