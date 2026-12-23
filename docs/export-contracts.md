# Export contracts

The compiler exports source language **2.2.0** with product
**2.2.0**, an unversioned format, C API **0.10** and ABI **0.6**. JSON protocol versions
are independent: language-description schema **8**, diagnostic schema **1**
and documentation-manifest schema **3**.

| Payload | Formal contract | Consumer |
| --- | --- | --- |
| `ipc --describe-language` | [Language description](language-description.schema.json) | Documentation and LLM generators, catalog checks |
| `ipc --check --diagnostics=json` | [Compiler diagnostics](compiler-diagnostics.schema.json) | Executable example checks |
| Generated `docs/language-manifest.json` (schema 3) | [Documentation manifest](documentation-manifest.schema.json) | SDK/archive verification and website rendering |

The schema documents every emitted field. Builtin names, overloads, parameter
binding and effects come from the compiler's shared registries; schemas contain
no builtin signature catalogue. [Descriptive rules](language-description.md)
and [diagnostic semantics](compiler-diagnostics.md) explain their runtime meaning.

A schema version fixes known field types and meanings. Consumers accept unknown
additive fields, including additions inside signatures or diagnostics. They
reject missing required fields, malformed known fields and unsupported schema
versions. Changing a known field's type, meaning or enum domain requires a new
schema version, a documented migration and updated executable consumer cases;
changing the source-language or product version alone does not migrate JSON.

The source-rule capabilities describe materials, geometry handles, direct noise
masks, Voronoi, contours, regions, gaps/bevels, dynamic parts and typed exports.
Known optional fields are validated when present. Signatures/effects remain
registry-generated; [descriptive rules](language-description.md) define each
capability and [geometry and parts](language/geometry.md#pick-the-smallest-pipeline) explains the boundaries.

Documentation manifest schema 3 requires four independent flat strings:
`product_version` and `language_version` (major.minor.patch; `language_version`
may also be major.minor), plus `c_api_version` and `c_abi_soversion`
(major.minor).
Current values are `2.2.0`, `2.2.0`, `0.10` and `0.6`. The file format is
unversioned and has no field.
SDK/Web manifests, preflight and CI/collector reports carry the same fields.
