# Infinite Props — Semantic Mesh Texturing

**Status:** MVP implementation plan  
**Scope:** IPS language, compiler, `.iprop3d` format, runtime, public API and bindings  
**Goal:** Apply deterministic procedural 2D textures to named regions of externally supplied 3D meshes, including meshes with different proportions, topology and vertex counts.

## 1. Motivation

Infinite Props currently renders into a rectangular 2D canvas with a known width and height. We want to preserve this model while allowing the same IPS program to texture different 3D meshes.

Consider a procedural character generator. It can produce faces with different nose shapes, jaw widths, vertex counts and triangulations. An IPS program should be able to place a mole on the nose and preserve its relative anatomical location across compatible variants, without knowing how a nose is constructed or modifying the mesh.

The host already knows which triangles represent the nose, face, hair and other parts of the model. It should communicate that information to Infinite Props. Infinite Props should not attempt to infer it.

The central idea is **Semantic Mesh Texturing**:

> A region is a logical drawing target; a canvas is a rectangular drawing space; UV mapping connects that canvas to the final texture. The host owns the geometry.

This mechanism must be generic. Names such as `nose`, `face`, `blade`, `trunk` and `roof` are user-defined identifiers, not built-in anatomical or geometric concepts.

## 2. Decisions and constraints

| Topic | Decision |
| --- | --- |
| Geometry generation, deformation and simplification | Outside Infinite Props |
| Global UV | Supplied by the host |
| Local region UV | Supplied by the host |
| Regional feature activation | Mandatory explicit file-level opt-in before declarations or executable code (proposed: `enable mesh_regions;`) |
| Region declarations in IPS | Required and optional named regions |
| Region membership | Triangle-based; overlapping and disconnected regions are allowed |
| Region canvas resolution | Default resolution with explicit IPS override |
| Composition | Existing IPS composition rules, preserving draw order |
| Region set operations | Not supported |
| 3D positions, normals and other geometric attributes in IPS | Not exposed; drawing is strictly 2D |
| Geometry LOD | Host-owned; compatible global UV required in MVP |
| Existing 2D programs | Must remain backward compatible |
| Geometry embedded in `.iprop3d` | Undecided; proposed MVP approach is external geometry only |

The exact syntax, API names, default resolution policy, cache implementation and binary encoding in this document are design proposals. Inspect the existing codebase before choosing their final representations. Do not treat illustrative snippets as existing IPS syntax or API signatures.

## 3. Example: the cube

A cube provides the simplest test of the concept. Each letter represents a face made of triangles:

```text
          +---+
          | E |
      +---+---+---+---+
      | D | A | B | C |
      +---+---+---+---+
          | F |
          +---+
```

The host describes the following regions:

```text
face = A
hair = E, C
head = D, E, A, B, C
neck = F
```

The letters are only for illustration. The actual data contains triangle references and UV coordinates.

The same triangle can belong to `head` and `face`, or to `head` and `hair`. The host supplies an independent local UV mapping for each membership. The `head` mapping need not be identical to the `face` mapping on their shared triangles.

An illustrative IPS program:

```ips
enable mesh_regions;

input mesh {
    region head;
    region face;
    region hair;
    region neck optional;
}

draw(head) {
    // Draw the base skin material.
}

draw(face) {
    // Draw facial details.
}

draw(hair) {
    // Draw the hair material over the relevant surfaces.
}

draw(neck) {
    // Draw neck details if the region exists.
}
```

The comments stand for existing IPS drawing operations. There is no need to introduce a new 3D drawing language.

## 4. Host input contract

The host supplies the mesh topology (or equivalent UV triangle data), the global UV mapping and named regions with local UV mappings.

A conceptual indexed representation in Rust:

```rust
struct MeshInput<'a> {
    indices: &'a [u32],
    global_uv_corners: &'a [[f32; 2]],
    regions: &'a [MeshRegion<'a>],
}

struct MeshRegion<'a> {
    name: &'a str,
    triangles: &'a [RegionTriangle],
}

struct RegionTriangle {
    triangle_index: u32,
    local_uv_corners: [[f32; 2]; 3],
}
```

Each consecutive group of three indices represents one triangle. `triangle_index` identifies that triangle within this input, not a persistent identity across mesh variants. `global_uv_corners` contains one UV pair per index-buffer corner, in matching order. This supports UV seams even when multiple corners share the same position index.

The host may also supply positions as part of a conventional mesh descriptor, but the mapping algorithm does not require XYZ positions. An even simpler runtime representation could consist entirely of global UV triangles and corresponding regional UV triangles. Prefer the smallest representation that integrates cleanly with the existing API. Infinite Props must never alter host-owned mesh buffers.

### 4.1 Global UV

Global UV determines where a triangle is located in the final rectangular output texture (atlas). It is the mapping that the host's mesh renderer will use to sample that texture.

### 4.2 Region UV

Region UV determines where to sample the independently generated rectangular canvas for a named region. It is defined per triangle corner and per region, not merely per mesh vertex.

Both UV spaces should use a documented normalized coordinate convention. For MVP, propose finite coordinates in `[0, 1]`, a single atlas per output, no tiled/UDIM UVs, and an explicitly documented image-axis convention. UV orientation, texel centers and boundary handling must be consistent across all bindings.

**A region is not just a bounding box in global UV space.** Automatically normalizing its bounding box does not establish a stable anatomical coordinate system. The host is responsible for making Region UV semantically consistent across compatible meshes.

If a region contains multiple disconnected surfaces, the host decides whether their local UV charts occupy different portions of the canvas or intentionally reuse the same content. Infinite Props does not infer a chart layout.

## 5. IPS language changes

### 5.0 Explicit feature activation

Semantic Mesh Texturing must be an explicitly enabled language feature. Every IPS source file that declares a mesh input contract or uses regional drawing must begin with a file-level feature directive, analogous to an import or feature declaration in other languages.

Proposed syntax:

```ips
enable mesh_regions;

input mesh {
    region face;
    region nose;
}

draw(nose) {
    // Existing 2D drawing operations.
}
```

The exact keyword and feature identifier (`enable mesh_regions;`) are provisional; follow existing IPS conventions if an equivalent mechanism already exists. The mandatory explicit opt-in is the requirement, not the illustrative spelling.

- Place the directive in the source preamble, before ordinary declarations and executable statements. Leading whitespace and comments are allowed. If IPS already defines a mandatory header or import ordering, integrate the directive into that preamble.
- The directive enables the mesh-region language extension for the containing source file. It does not import geometry, load external files, generate UVs, or change the renderer into a 3D engine.
- Without the directive, mesh input declarations and regional `draw` syntax must fail at compile time with an actionable diagnostic explaining how to enable the feature. Do not silently enable it based on syntax, filename or extension.
- Existing 2D programs do not need the directive and must preserve their current behavior. A global `draw { ... }` remains valid with or without the feature enabled.
- Reject unknown feature identifiers and misplaced directives. Define duplicate-directive behavior consistently with existing language conventions; rejecting duplicates is the proposed default.
- Record the enabled extension and actual runtime requirements in compiled metadata using the existing feature/versioning mechanism. A runtime must validate required capabilities rather than relying on the source directive being present at execution time.
- This is a source-level opt-in, not a dependency resolver. It must not introduce network access or module loading. If IPS supports multiple source files or parts, explicitly define feature scope and propagate compiled runtime requirements; do not silently enable syntax in unrelated source files.

Subsequent short IPS snippets are fragments of an already enabled file unless shown as a complete program.

### 5.1 Region declarations

Proposed syntax:

```ips
enable mesh_regions;

input mesh {
    region head;
    region face;
    region nose;
    region lips;
    region hair;
    region beard optional;
}
```

Rules:

- Region identifiers must be unique within the contract.
- A missing required region is a validation error before generation.
- A missing optional region skips draw operations targeting it.
- Unknown region references in the IPS source are compilation errors.
- Additional host regions not referenced by the program are ignored for rendering.
- Define and test empty-region behavior. Recommended MVP policy: treat an empty required region as unavailable; skip an empty optional region.
- Preserve the contract in compiled program metadata so it can be inspected before generation.

### 5.2 Regional draw

```ips
draw {
    // Existing global canvas operations.
}

draw(head) {
    // Existing drawing operations in the head canvas.
}

draw(nose) {
    // Existing drawing operations in the nose canvas.
}
```

`draw { ... }` retains its existing semantics. `draw(region) { ... }` targets a declared named region and evaluates its contents in a local rectangular canvas.

No union, intersection or subtraction syntax for regions is required. If a program needs a combined region, the host can supply it as another named region.

### 5.3 Canvas resolution

Every local drawing context still exposes a rectangular `width` and `height`. Existing coordinate-based samplers and drawing operations continue to work in that space.

```ips
draw(face, width = 512, height = 512) {
    // Facial details.
}

draw(nose, width = 128, height = 128) {
    // A mole or freckles.
}
```

The approved policy is a default resolution with an IPS override. The proposed initial default is to inherit the main canvas width and height; verify that this is sensible for the existing runtime and enforce allocation limits. Do not derive the resolution implicitly from triangle counts, world-space dimensions or active geometry LOD.

The local canvas resolution and the final atlas resolution are independent. Changing a canvas resolution can change pixel-based drawing results; it must not happen silently because the mesh changes.

## 6. Rendering architecture

```text
Host mesh / UV triangles                 Compiled IPS program + seed
          |                                         |
          +-------------------+---------------------+
                              v
                      Input validation
                              |
                              v
                   Existing IPS 2D renderer
                global and regional draw contexts
                              |
                              v
                       Region mapper
                  local UV -> global UV
                              |
                              v
              Existing output composition semantics
                              |
                              v
                  Final rectangular material maps
                              |
                              v
                    Host material / mesh LODs
```

The intention is to reuse the current 2D renderer, not to rewrite every drawing primitive for arbitrary polygon shapes.

A regional canvas can be rendered as an intermediate rectangular image or equivalent layer representation. It may contain pixels that are never used by the target region. Only texels covered by the region's global UV triangles are affected during mapping.

Before implementation, audit the semantics of layers, parts, captured samplers, `density`, `stepper`, filters, blending, reads of earlier outputs, and any shared mutable state. A regional draw block cannot simply start with an empty transparent bitmap if it needs to read existing destination content. Preserve existing behavior where it can be defined consistently in local coordinates; otherwise reject unsupported combinations explicitly for the first milestone. Do not silently change existing semantics.

## 7. Region mapping algorithm

The mapper is a 2D rasterizer/resampler. It does not need to reconstruct or analyze the 3D object.

For every triangle in a region:

1. Read the triangle's three global UV corners `g0`, `g1`, `g2`.
2. Read the corresponding local UV corners `r0`, `r1`, `r2` from that region.
3. Convert the global triangle to final-atlas pixel coordinates.
4. Rasterize the triangle, visiting covered output texels.
5. Calculate barycentric weights `(a, b, c)` at each covered texel center.
6. Interpolate local region coordinates:

   ```text
   a + b + c = 1
   local_uv = a * r0 + b * r1 + c * r2
   ```

7. Sample the rectangular regional canvas at `local_uv`.
8. Composite the sampled value into the relevant output according to the active draw operation's composition semantics.

Example: a global UV texel has barycentric weights `(0.2, 0.3, 0.5)` and the corresponding local triangle corners are `(0,0)`, `(1,0)`, `(0,1)`. The regional canvas is sampled at `(0.3,0.5)` regardless of the positions of that triangle in 3D.

Use a consistent shared-edge coverage rule (such as a top-left convention), account for reversed triangle winding, and handle degenerate triangles explicitly. A shared edge must not create cracks or blend a translucent operation twice. Specify deterministic sampling and appropriate filtering; bilinear filtering is a reasonable starting point when compatible with the map type.

The mapper must never write outside the output image. Apply UV island padding after composition using an island-aware method that does not overwrite unrelated covered texels. A production-quality mipmap workflow also requires suitable atlas gutters from the host.

## 8. Composition and overlapping regions

Logical region overlap is intentional. For example, `head` establishes a base skin tone, then `nose` adds a mole, then `face` adds other details.

```ips
draw(head) { /* base */ }
draw(nose) { /* mole */ }
draw(face) { /* additional details */ }
draw(nose) { /* another detail */ }
```

Apply operations in the same execution order as the existing renderer, within the relevant output/layer context. Do not reorder or group operations by region name if doing so changes the result. Multiple draws targeting the same region are valid.

Map coverage and source alpha are separate: being inside the region does not automatically make a source pixel opaque. Preserve existing alpha, blend and channel-write semantics, including the distinction between an untouched channel and an explicitly written default value.

**Logical region overlap is not the same as global UV overlap.** Two regions sharing the same triangle is supported. Two distinct mesh surfaces occupying the same atlas texel cannot carry different material values in a single texture. Conflicting global UV overlaps are unsupported in the MVP; reject them or document/enforce a stricter non-overlapping atlas contract. Adjacent triangles sharing edges are not conflicts. A local region UV overlap can intentionally reuse the same source artwork.

## 9. Material maps

Apply regional mapping to the image outputs actually supported by the current `.iprop3d` implementation. Integrate with its existing output kinds, channel conventions, defaults and export pipeline rather than inventing a parallel PBR system.

The intended coverage includes albedo/color, roughness, metallic, ambient occlusion and emission, where these exist in the current runtime. Keep existing color-space and data-map sampling rules. Ambient occlusion here means a procedurally authored AO output, not geometry-derived AO baking.

Normal maps, if supported or planned, need special handling: a local tangent-space normal image cannot always be resampled as ordinary RGB when the UV basis changes, rotates or mirrors. Correct conversion may need tangent-basis information unavailable in the agreed 2D-only design. Do not add incorrect regional normal mapping simply to claim full PBR support. Treat it as a separate follow-up unless the existing implementation can supply a mathematically correct solution within the agreed contract.

## 10. Determinism and mesh variation

A regional procedural result must depend on its IPS program, seed, relevant parameters, drawing context and resolution — not on the number, order or identity of mesh vertices or triangles.

For example, `draw(nose)` produces a mole centered at local UV `(0.65, 0.55)`. A host can provide three different nose meshes with distinct triangulations and global UV layouts. If their Region UV mappings preserve the same anatomical location, the mole remains at that location on all three.

The local source image can remain identical; the global output atlas may differ because the region is mapped differently. Infinite Props guarantees consistency relative to the supplied mapping, not automatic anatomical equivalence or preservation of the mole's physical diameter in world units. The host controls stretching and distortion through its UV mapping.

Preserve existing 2D random-number behavior. For new regional execution, ensure that skipping an optional region or changing triangle iteration does not change independent random details. Inspect the existing RNG model before choosing stable draw identifiers, scoped streams or another deterministic mechanism. Do not introduce a breaking global RNG redesign.

## 11. LOD policy

Geometry LOD is entirely host-owned. All LOD variants of a generated object must preserve a compatible global texture mapping in the MVP. They can have different vertex counts, triangle counts and geometry positions.

Generate the material maps once from a representative mesh mapping, usually LOD0, and reuse the same textures for compatible LODs. A LOD switch is not an IPS execution or texture generation event. The host does not need to submit every LOD to Infinite Props if the generated material can be reused directly.

Texture mipmaps are independent of geometry LOD. The rendering engine chooses the appropriate mip level; Infinite Props does not use camera distance or introduce an IPS LOD directive.

Preserving a UV attribute is not sufficient if mesh simplification substantially distorts the actual surface-to-texture correspondence. The host must preserve the relevant UV charts and feature placement. Very coarse LODs may naturally lose fine visual detail.

LOD variants with incompatible global UV layouts are outside the MVP. A later extension could remap cached local images into separate atlases, but it is not required now.

## 12. Caching and invalidation

Caching is an optimization, not a substitute for correct rendering. Start with a correct uncached implementation and add caching once dependencies are understood.

Two proposed cache levels:

- **Regional render cache:** stores reusable local draw results. Its key includes the program, seed, operation identity, parameters, canvas resolution and all relevant input/layer dependencies. Do not cache a destination-dependent operation as if it were independent.
- **Mapped texture cache:** stores final material maps. Its key includes the rendering inputs plus atlas dimensions, global and regional UV triangle mappings, region membership, output configuration, composition semantics and mapper version.

XYZ positions are not part of rendering keys under the 2D-only contract. Avoid invalidating cached materials merely because vertex positions change. Equivalent retriangulations may produce equivalent mappings but different conservative cache keys; proving equivalence is not required for MVP.

| Change | Expected action |
| --- | --- |
| Vertex positions only, same UV correspondence | Reuse material |
| Compatible geometry LOD switch | Reuse material |
| Different global or region UV mapping | Re-map/recompose; reuse local results where valid |
| Region membership changes | Re-map/recompose |
| Seed or drawing parameters change | Re-render affected procedural results |
| Local canvas resolution changes | Re-render affected regional operations |
| Output atlas resolution changes | Re-map and recompose; re-render if local defaults depend on it |

## 13. Compiler, binary format and public API

Inspect the current language parser, IR, bytecode, runtime and `.iprop3d` feature support before implementation.

The compiler must recognize and validate the explicit feature directive in the source preamble, gate mesh-region syntax on that opt-in, and emit the appropriate feature/capability metadata. The compiled program needs to represent the input region contract, required/optional flags, regional draw references, and resolution overrides. Preserve existing program resources and material output declarations.

The proposed MVP does not embed any mesh, indices or UV data in `.iprop3d`; the host supplies mapping data at execution time. Whether a future file may contain an optional preview/default mesh is an explicitly open product decision. Do not make embedded geometry a dependency of this feature.

Extend the existing APIs to support:

- Discovering whether a runtime supports semantic mesh texturing.
- Inspecting a compiled asset's region contract before generation.
- Supplying a validated regional mapping when running a mesh-aware program.
- Retrieving results through the current image/material output API.
- Returning clear errors for invalid data or unsupported program capabilities.

Prefer additive APIs and preserve existing ABI where possible. Specify pointer ownership, lengths, lifetime requirements, synchronous/asynchronous behavior and resource release in the C API. Extend maintained language and engine bindings consistently. Older programs must continue to run unchanged; older runtimes must reject unsupported new binaries safely according to existing versioning policy.

## 14. Validation and safety limits

Validate all externally supplied data before rasterization or large allocations:

- Triangle index validity, buffer lengths and per-corner UV correspondence.
- Unique region names, duplicate triangle membership within a single region, required region presence and empty-region policy.
- Finite UV values, documented range and atlas conventions.
- Degenerate triangles, conflicting atlas overlaps and unsupported mapping configurations.
- Canvas and output dimensions, maximum triangles/regions, memory limits and checked arithmetic.

Repeated references to a triangle across different regions are valid. Repeated references within the same region must not cause accidental double composition; reject duplicates or canonicalize them with a documented rule.

The runtime should report actionable errors instead of guessing missing mappings, modifying geometry, allocating unbounded resources or silently producing invalid textures.

## 15. Implementation milestones

### Stage 0 — Audit the existing codebase

Document the renderer's canvas abstraction, draw/layer semantics, RNG behavior, material outputs, compiler IR, binary compatibility rules and public API. Resolve exact syntax and representation choices. Establish regression fixtures for existing 2D assets.

### Stage 1 — Input contract and mapper prototype

Implement host-side region/UV data structures, validation, and a standalone 2D mapping prototype. Use the cube to verify mapping independently of changes to the IPS compiler. Demonstrate a marked local canvas being mapped into different global UV triangles.

### Stage 2 — IPS and compiler integration

Implement the mandatory file-level feature directive, feature-gated named required/optional region declarations, regional draw syntax, compile-time validation and region/capability metadata in the compiled representation.

### Stage 3 — Local rendering and ordered composition

Execute regional operations using existing rectangular rendering contexts, with default/override dimensions. Integrate mapping into the existing output pipeline, preserving draw order, alpha and channel semantics. Resolve or explicitly gate destination-dependent operations identified in Stage 0.

### Stage 4 — Material outputs and runtime APIs

Integrate supported material maps, binary version/capability handling, C API and bindings. Preserve legacy behavior. Add clear validation and capability errors.

### Stage 5 — Integration and correctness testing

Test the cube, deformable face-like meshes, different triangulations, seams, disconnected regions, overlapping logical regions and shared-UV LODs. Add deterministic and backward-compatibility regression tests.

### Stage 6 — Optimization

Profile local rendering, rasterization, sampling, composition and allocations separately. Add dependency-aware caching, reusable buffers and mapping acceleration where justified. Keep reference correctness tests when introducing optimizations. No GPU backend or performance target is assumed without profiling the current architecture.

## 16. Acceptance tests

| Test | Expected result |
| --- | --- |
| Existing 2D asset corpus | Existing outputs and RNG behavior preserved under the same runtime conditions; no feature directive required |
| Explicit mesh-region opt-in | A valid preamble enables mesh declarations and regional draw syntax |
| Missing, unknown or misplaced feature directive | Clear compile-time error for unsupported or unenabled feature syntax; no implicit activation |
| Compiled feature capability | Runtime detects required extension and rejects unsupported binaries safely |
| Cube with regions A, E+C, D+E+A+B+C | Correct target coverage and overlay order |
| Two draws on the same region separated by another draw | Original execution order preserved |
| Region with disconnected triangles | Each mapped component rendered correctly |
| Missing required/optional region | Required fails clearly; optional skips without affecting independent RNG |
| Same seed, different triangle iteration order | Same output for an equivalent non-conflicting mapping |
| Short vs long nose with corresponding local UV | Mole remains at the designated local anatomical coordinates |
| Different triangulation of an equivalent mapping | Same coverage and appearance within documented numerical/sampling tolerance |
| Different atlas layouts, same region UV | Same local artwork mapped to different output positions |
| UV seams, shared edges, reversed winding | No accidental cracks, double blending or orientation errors |
| Conflicting global UV overlap | Rejected or handled according to the explicit MVP validation policy |
| Material outputs | Existing defaults, color spaces and channel semantics preserved |
| Compatible LOD switch | Host reuses the same generated textures without invoking IPS again |
| Invalid indices, non-finite UV, oversized canvases | Safe, actionable errors |
| Binary and API compatibility | Legacy programs work; unsupported new programs fail safely |

Use synthetic fixtures with known UV coordinates and distinguishable corner colors to verify the mapper numerically; visual inspection alone is insufficient. Verify seed stability and unchanged geometry buffers in integration tests.

## 17. Explicitly out of scope

- Procedural mesh generation, deformation, simplification and retopology.
- Automatic UV unwrapping or automatic semantic region detection.
- AI-based mesh analysis or canonical face fitting.
- Region set operations and built-in anatomical meanings.
- 3D samplers, XYZ access in IPS, world-space texturing and geometry-dependent baking.
- Geometry LOD generation and automatic remapping of incompatible LOD atlases.
- Mandatory embedded mesh assets, rigging, skinning or animation systems.

## 18. Open decisions and implementation guardrails

The only unresolved product decision from the design discussion is whether `.iprop3d` may eventually store geometry. Proceed with externally supplied mappings for the MVP; this does not decide the future preview/default geometry feature.

The implementation team must also verify the illustrative feature-directive spelling, grammar, default canvas dimensions, layer/read semantics, exact format encoding, overlap policy, normal-map scope and cache dependencies against the actual repository. These are engineering choices, not authorization to expand the agreed feature into 3D modeling.

The success condition is straightforward: **the same IPS material program and seed can paint many different host meshes that obey the same region contract, while the existing 2D renderer remains the foundation and the host retains complete control of geometry.**
