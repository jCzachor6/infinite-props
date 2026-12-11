# C API 0.8 and ABI line 0.6

Product 2.0.0 removes fuel, the work limit and the deadline, and uses C ABI
line 0.6. The earliest compatible product is 2.0.0. Clients must rebuild with
the current header; the ABI 0.5 layouts do not apply. No adapter library or
compatibility aliases are shipped.

Generation options contain seed, dimensions and ordinary input overrides.
Metadata contains dimensions, origin and existing emission/reflection data,
without index counts. Result statistics contain image bytes and output element
counts. Removed fields leave no compatibility padding. Unrelated status/tag
values, output ownership and transactional error behavior retain their
existing contracts. Sized descriptors retain prefix/tail canaries and
complete-field reads/writes under their new layouts.

The shared library uses SOVERSION/install identity 0.6. Windows uses the DLL
name `ipropc-0.6.dll`; imported CMake targets resolve the current artifact.
Package version selection rejects product requests before 2.0.0. Runtime
queries report API 0.8 and ABI 0.6 independently; the file format is
unversioned, so the library's format fields are reserved zeros.

Conformance checks the sizes and every field offset, shared/static clients,
descriptor boundaries, ownership, error paths and relocated SDK packages.
Headers and clients of ABI line 0.5 are historical records, not compatibility
gates for ABI line 0.6.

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
the [normal map extension](../spec/normal-maps.md) of the unversioned file
format; a runtime without it rejects them at load.
`IPROP_CAP_MATERIAL_MAPS` advertises the
[material maps](c-api-aux-images.md#reading-a-material-map), image kinds 2–5
(roughness, metallic, AO and emission), in the same queries. A client that
does not know a kind skips it.
