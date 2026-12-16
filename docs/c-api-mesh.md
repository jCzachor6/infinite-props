# Mesh regions

A prop whose root file starts with `enable mesh_regions` paints the regions
its `input mesh` names on a host mesh: each `draw(region)` draws on a canvas
of its own, and the runtime maps
that canvas into the image through the region's triangles. The image is the
atlas the mesh's global UVs address. See the
[mesh contract](../spec/format.md#37-mesh-region-contracts) for the exact
rules and [mesh regions](language/mesh-regions.md) for writing such a prop.
`IPROP_CAP_MESH_REGIONS` (bit 24) advertises everything below.

## What a program declares

`iprop_program_mesh_contract` tells whether the root has a contract, which it
has whenever it opted in, and how many regions and draws it has. `iprop_program_mesh_region_get` reports a
region's name and whether it is optional, and `iprop_program_mesh_draw_get` a
draw's region index and canvas size, both in source order. A width and height
of zero mean the draw takes the image's size. A canvas of a stated size
counts toward the program's 64 MiB of generation data, four bytes a pixel: a
draw that states more than is left fails when it is reached, as
`IPROP_EX_E_TRAP` with `IPROP_REASON_OUT_OF_MEMORY`. Names are byte-counted
UTF-8 borrowed from the program.

## Generating through a mesh

```c
iprop_mesh_triangle face[] = {{0, {0, 0, 1, 0, 1, 1}}, {1, {0, 0, 1, 1, 0, 1}}};
iprop_mesh_region regions[] = {{{"face", 4}, face, 2}};
iprop_mesh_ex mesh;
iprop_mesh_ex_init(&mesh, sizeof(mesh));
mesh.indices = indices;       /* three vertex indices per triangle */
mesh.index_count = 6;
mesh.global_uvs = uvs;        /* one (u, v) per index, in index order */
mesh.regions = regions;
mesh.region_count = 1;
iprop_generate_mesh(program, &options, NULL, NULL, NULL, &mesh, &result, &error);
```

A region names its triangles by their place in the index buffer, each with
the (u, v) of its three corners on the region's canvas. UV (0, 0) is the
top-left corner and v grows downward. The two leaf records,
`iprop_mesh_triangle` and `iprop_mesh_region`, are frozen; `iprop_mesh_ex` is
a sized descriptor. Every buffer is borrowed for the call and never written.

Before any program code runs, a required region must be supplied with
triangles, an optional one that is missing or empty skips its draws, a
supplied region the program does not declare is ignored, and two different
triangles of drawn regions must not cover one texel. A malformed mesh, a
missing required region, an overlap, or a mesh given to a program without a
contract fails as `IPROP_EX_E_ARGUMENT` at the `IPROP_STAGE_ARGUMENTS` stage.
A NULL mesh behaves as `iprop_generate_derived_normal`, and every other
generation entry generates a mesh program as if the host supplied no region,
so a required region fails there.

## Levels of detail

Geometry level of detail stays with the host. A mesh carries UVs only: vertex
positions are not an input, so moving vertices never changes a texture.
Generate once, from the mapping of any one level, and use the textures for
every level that keeps the same global UV charts; switching levels is not a
generation. The order of triangles and the vertex numbers do not matter, and
a mesh that spells the same mapping with other triangles generates the same
image up to rounding ([equivalent meshes](../spec/format.md#374-equivalent-meshes)).
A level whose charts moved on the atlas needs a generation of its own.

## Result

The result is that of any generation. A regional draw can paint the value and
colour [material maps](language/material-maps.md#regions) over its region; a
derived normal map is derived from the finished image.

A regional draw paints the texels whose centers its triangles cover and no
others: the runtime adds no padding around a UV island. A host that filters
or mipmaps the atlas keeps a gutter between islands or dilates the texture
itself; what `draw { }` painted shows between them.
