# C API 0.10 and ABI line 0.6

Product 2.1.2 uses C ABI line 0.6; the earliest compatible product is 2.0.0.
Clients build with the current header. No adapter library or compatibility
aliases are shipped.

Generation options contain seed, dimensions and ordinary input overrides.
Metadata contains dimensions, origin and emission/reflection data. Result
statistics contain image bytes and output element counts. Sized descriptors
have prefix/tail canaries and complete-field reads and writes.

The shared library uses SOVERSION/install identity 0.6. Windows uses the DLL
name `ipropc-0.6.dll`; imported CMake targets resolve the current artifact.
Package version selection rejects product requests before 2.0.0. Runtime
queries report API 0.10 and ABI 0.6 independently; the file format is
unversioned, so the library's format fields are reserved zeros.

Capability bits advertise the feature groups beyond the legacy entries.
[Typed dynamic-part results](c-api-part-outputs.md) have separate sized
descriptors and resource queries; unsupported legacy result representations
fail explicitly. `IPROP_CAP_EXECUTION_LIMITS` advertises
[cancellation](execution-limits.md) through `iprop_generate_controlled` and the
sized `iprop_execution_limits_ex` descriptor; nothing else limits how long a
generation runs.

[Auxiliary images](c-api-aux-images.md) are published beside the main image:
`IPROP_CAP_AUX_IMAGES` advertises the program and result queries
(`iprop_program_aux_image_*`, `iprop_result_aux_image_*`) with their separate
sized descriptors, and `IPROP_CAP_DERIVED_NORMAL` advertises
`iprop_generate_derived_normal` with `iprop_derived_normal_ex`. The first image
kind is the normal map; `IPROP_IMAGE_ALPHA_OPAQUE` is a value of the alpha tag
reported only for auxiliary images. Programs that declare a normal output use
the [map extension](../spec/maps.md) of the unversioned file
format; a runtime without it rejects them at load.
`IPROP_CAP_MATERIAL_MAPS` advertises the
[material maps](c-api-aux-images.md#reading-a-material-map), image kinds 2
and up, in the same queries. A client that does not know a kind skips it.
`IPROP_CAP_SHARED_PROGRAM` promises that threads may
[use one loaded program at the same time](c-api-contracts.md#threads), and
`IPROP_CAP_LENT_THREADS` that `iprop_execution_limits_ex` ends with the fields
through which a host lends threads to one generation.
`IPROP_CAP_MESH_REGIONS` advertises [mesh regions](c-api-mesh.md): the
`iprop_program_mesh_*` contract queries and `iprop_generate_mesh` with the
sized `iprop_mesh_ex` descriptor.
