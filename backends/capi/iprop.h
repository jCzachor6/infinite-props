/*
 * iprop.h — the stable C interface to the infinite-props runtime.
 *
 * The C API is the shared foundation every native host (SFML, Godot,
 * tools) links against. It loads a validated `.iprop` binary, generates
 * one (seed, size, uniforms) tuple and hands back the
 * RGBA8 pixels plus the named structured outputs. Everything the host
 * receives is owned by an opaque handle and valid until that handle is
 * freed; the host never allocates on the library's behalf.
 *
 * ABI and versioning rules: see backends/capi/README.md.
 *
 * The API is C99-compatible and header-only to consume. Thread safety: a
 * loaded program never changes, so any number of threads may pass one
 * iprop_program to functions that take it as const, generation included, at
 * the same time (IPROP_CAP_SHARED_PROGRAM). Only iprop_program_free has to
 * wait until those calls have returned. Every other handle serves one thread
 * at a time. There is no global state.
 */

#ifndef IPROP_H
#define IPROP_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) && !defined(IPROP_CAPI_STATIC)
#if defined(IPROP_CAPI_BUILD)
#define IPROP_API __declspec(dllexport)
#else
#define IPROP_API __declspec(dllimport)
#endif
#else
#define IPROP_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Header API feature version, independent of the product/file versions.
 * API 0.10 uses ABI line 0.6. Declarations, enum values, layouts and
 * ownership cannot change in an additive API release. Later APIs add
 * symbols and separate sized descriptors; they do not append fields to
 * these structs. See docs/c-api-abi.md for the policy.
 * These macros describe this header, not a loaded library's capabilities. */
#define IPROP_API_VERSION_MAJOR 0
#define IPROP_API_VERSION_MINOR 10

/* Opaque handles. */
typedef struct iprop_program iprop_program; /* a loaded, validated .iprop */
typedef struct iprop_result iprop_result;   /* one generation's outputs */
typedef struct iprop_cancellation iprop_cancellation;

typedef enum {
    IPROP_OK = 0,        /* success */
    IPROP_E_OOM = 1,     /* allocation failure */
    IPROP_E_FORMAT = 2,  /* the bytes are not a valid .iprop */
    IPROP_E_TRAP = 3,    /* a runtime trap (bad operand, cancelled, ...) */
    IPROP_E_ARGUMENT = 4 /* a bad argument (null handle, null bytes, ...) */
} iprop_status;

/* The input types a uniform override may carry (the v0.1 format has no
 * i32 inputs). */
typedef enum {
    IPROP_UNIFORM_COLOR = 0,
    IPROP_UNIFORM_F32 = 1,
    IPROP_UNIFORM_U32 = 2,
} iprop_uniform_type;

/* One uniform override (spec §5.4). The name is the declared input name;
 * the value lives in the field matching `type`. */
typedef struct {
    const char* name; /* UTF-8, NUL-terminated */
    iprop_uniform_type type;
    float f;            /* the F32 value */
    uint32_t u;         /* the U32 value */
    uint8_t r, g, b, a; /* the colour value (RGBA8) */
} iprop_uniform;

typedef struct {
    uint32_t seed;
    uint32_t size_x; /* 0 = the asset's meta size */
    uint32_t size_y; /* 0 = the asset's meta size */
    const iprop_uniform* uniforms;
    uint32_t uniform_count;
} iprop_generate_options;

/* The metadata of the loaded program (spec §4). */
typedef struct {
    uint32_t size_x;
    uint32_t size_y;
    float origin_x; /* asset units, y grows downward */
    float origin_y;
} iprop_meta;

/* Structured output kinds (spec §5.4). */
typedef enum {
    IPROP_OUTPUT_POINT = 0,
    IPROP_OUTPUT_RECT = 1,
    IPROP_OUTPUT_CIRCLE = 2,
} iprop_output_kind;

/* One named structured output slot. `values` holds the packed floats:
 * two per point (x, y), four per rect (x, y, w, h), three per circle
 * (x, y, r); `count` values per slot (1 for singular slots, N for list
 * slots, in program order). `name` and `values` are borrowed from the
 * result and die with it. */
typedef struct {
    iprop_output_kind kind;
    int is_list;
    const char* name;
    uint32_t count;
    const float* values;
    uint32_t owner; /* 0 = root, N+1 = part N in the code part table */
} iprop_output;

/* The generated image plus the structured outputs. `pixels` is RGBA8,
 * row-major, top-left origin, width*height*4 bytes; `outputs` has
 * `output_count` entries in the global slot order (root outputs first,
 * then parts — spec §4.3). Both are borrowed from the result and die
 * with it. */
typedef struct {
    uint32_t width;
    uint32_t height;
    const uint8_t* pixels;
    uint32_t output_count;
    const iprop_output* outputs;
} iprop_image;

/* Loads and validates `bytes`. On failure returns the status and, when
 * `err`/`err_size` are non-null, copies a located message into `err`
 * (always NUL-terminated when err_size > 0). `out_program` is untouched
 * on failure. */
IPROP_API iprop_status iprop_program_load(const uint8_t* bytes, size_t length,
                                iprop_program** out_program,
                                char* err, size_t err_size);

/* Frees a program. NULL is accepted. Any result generated from the
 * program stays valid (the result owns its data). */
IPROP_API void iprop_program_free(iprop_program* program);

/* Copies the program's metadata. */
IPROP_API void iprop_program_meta(const iprop_program* program, iprop_meta* out);

/* Generates one image + the structured outputs for `options`. The
 * program must stay alive for the call; the returned result is
 * independent of it. On failure returns the status and, when
 * `err`/`err_size` are non-null, copies the message. */
IPROP_API iprop_status iprop_generate(const iprop_program* program,
                            const iprop_generate_options* options,
                            iprop_result** out_result,
                            char* err, size_t err_size);

/* Frees a result. NULL is accepted. */
IPROP_API void iprop_result_free(iprop_result* result);

/* Copies the result's image view (width/height/pixels/outputs). */
IPROP_API void iprop_result_image(const iprop_result* result, iprop_image* out);

/* Checked API 0.4. Fixed-width statuses leave the legacy enum unchanged. */
typedef uint32_t iprop_status_ex;
#define IPROP_EX_OK UINT32_C(0)
#define IPROP_EX_E_OOM UINT32_C(1)
#define IPROP_EX_E_FORMAT UINT32_C(2)
#define IPROP_EX_E_TRAP UINT32_C(3)
#define IPROP_EX_E_ARGUMENT UINT32_C(4)
#define IPROP_EX_E_INTERNAL UINT32_C(5)
#define IPROP_EX_E_UNSUPPORTED UINT32_C(6)

/* Fixed leaf record for byte-counted UTF-8, never an extensible descriptor.
 * No NUL terminator is required; embedded U+0000 remains part of the view.
 * NULL is valid exactly when byte_count is zero. The caller promises that
 * byte_count bytes are readable. Input views are borrowed for the call only;
 * output views belong to the handle documented by their containing query.
 * Do not free data or append fields to this record. */
typedef struct {
    const char* data;
    uint32_t byte_count;
} iprop_utf8_view;

/* New-handle/view ownership, nullability and transaction rules are specified
 * in docs/c-api-contracts.md. Handles are opaque and free(NULL) is valid.
 * Input buffers/descriptors must remain readable for the call; returned
 * borrowed views expire with their documented owner. Failed calls do not
 * replace output handles or publish partial views (error output excepted).
 * struct_size is actual allocated capacity, including at least four readable
 * bytes. A library cannot verify a caller's allocation or dangling pointer. */

#define IPROP_CAP_LIBRARY_QUERY (UINT64_C(1) << 0)
#define IPROP_CAP_SIZED_DESCRIPTORS (UINT64_C(1) << 1)
#define IPROP_CAP_PROGRAM_LOAD_EX (UINT64_C(1) << 2)
#define IPROP_CAP_PROGRAM_QUERY (UINT64_C(1) << 3)
#define IPROP_CAP_STRUCTURED_ERRORS (UINT64_C(1) << 4)
#define IPROP_CAP_LIBRARY_QUERY_EX (UINT64_C(1) << 5)
#define IPROP_CAP_ROOT_INPUT_REFLECTION (UINT64_C(1) << 6)
#define IPROP_CAP_OUTPUT_DECLARATIONS (UINT64_C(1) << 7)
#define IPROP_CAP_PART_REFLECTION (UINT64_C(1) << 8)
#define IPROP_CAP_METADATA_EXTENDED (UINT64_C(1) << 9)
#define IPROP_CAP_PARAMETERS (UINT64_C(1) << 10)
#define IPROP_CAP_RESULT_STATISTICS (UINT64_C(1) << 11)
#define IPROP_CAP_IMAGE_VIEW (UINT64_C(1) << 12)
#define IPROP_CAP_PARAMETERS_TYPED (UINT64_C(1) << 13)
#define IPROP_CAP_PARAMETER_OVERRIDES (UINT64_C(1) << 14)
#define IPROP_CAP_GENERATE_EX (UINT64_C(1) << 15)
#define IPROP_CAP_RESULT_OUTPUTS (UINT64_C(1) << 16)
#define IPROP_CAP_TYPED_OUTPUTS (UINT64_C(1) << 17)
#define IPROP_CAP_PART_OUTPUTS (UINT64_C(1) << 18)
#define IPROP_CAP_RESULT_RESOURCES (UINT64_C(1) << 19)
#define IPROP_CAP_EXECUTION_LIMITS (UINT64_C(1) << 20)
#define IPROP_CAP_AUX_IMAGES (UINT64_C(1) << 21)
#define IPROP_CAP_DERIVED_NORMAL (UINT64_C(1) << 22)
#define IPROP_CAP_MATERIAL_MAPS (UINT64_C(1) << 23)
#define IPROP_CAP_MESH_REGIONS (UINT64_C(1) << 24)
#define IPROP_CAP_SHARED_PROGRAM (UINT64_C(1) << 25)
#define IPROP_CAP_LENT_THREADS (UINT64_C(1) << 26)

/* All fields except struct_size are output-only. Set struct_size to the
 * actual caller capacity, at least sizeof(uint32_t). Only complete fields
 * within that capacity are written; unknown tail bytes are untouched.
 * Numbers describe the loaded library, independently of this header.
 * The file format is unversioned: format_major, format_minor_min and
 * format_minor_max are reserved and always zero. Capability bits advertise
 * implemented behavior only. */
typedef struct {
    uint32_t struct_size;
    uint32_t product_major, product_minor, product_patch;
    uint32_t api_major, api_minor;
    uint32_t abi_major, abi_minor;
    uint32_t format_major, format_minor_min, format_minor_max;
    uint64_t capabilities;
} iprop_library_info_ex;

IPROP_API iprop_status_ex iprop_library_query(iprop_library_info_ex* out);

/* Initializers also take the caller capacity, rather than the library's
 * sizeof. They set struct_size and defaults for complete known fields;
 * unknown tail/padding and incomplete trailing fields remain untouched.
 * NULL or capacity < 4 fails without a write. */
IPROP_API iprop_status_ex iprop_library_info_ex_init(iprop_library_info_ex* out,
                                                   uint32_t capacity);

/* New generation options, separate from the frozen API 0.2 structure.
 * All absent optional fields default to zero: current seed/index defaults,
 * source dimensions (size_x/size_y == 0), no requested flags. API 0.5 accepts
 * IPROP_GENERATE_PART_OUTPUTS after negotiating IPROP_CAP_PART_OUTPUTS. It is
 * required for any part declaration (also empty/uncalled slots); without it
 * generate_ex returns E_UNSUPPORTED before execution or result publication.
 * Unknown flag bits are E_ARGUMENT. Future requests must negotiate a
 * capability and set a recognized flag;
 * appending a nonzero unknown tail alone never requests behavior. */
#define IPROP_GENERATE_PART_OUTPUTS UINT32_C(1)
typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t seed;
    uint32_t size_x, size_y;
} iprop_generate_options_ex;

IPROP_API iprop_status_ex iprop_generate_options_ex_init(iprop_generate_options_ex* out,
                                                       uint32_t capacity);

/* Structured errors, reported by every checked operation that takes an
 * iprop_error_ex*. Codes identify stable cause categories; they never depend
 * on message wording.
 * Fields are output-only except struct_size and the message buffer/capacity. */
typedef uint32_t iprop_error_reason;
#define IPROP_REASON_NONE UINT32_C(0)
#define IPROP_REASON_INVALID_FORMAT UINT32_C(1000)
#define IPROP_REASON_TRUNCATED_INPUT UINT32_C(1001)
#define IPROP_REASON_BAD_MAGIC UINT32_C(1002)
#define IPROP_REASON_UNSUPPORTED_VERSION UINT32_C(1003) /* retired: never reported */
#define IPROP_REASON_INVALID_HEADER UINT32_C(1004)
#define IPROP_REASON_COMPRESSION UINT32_C(1005)
#define IPROP_REASON_INVALID_LAYOUT UINT32_C(1006)
#define IPROP_REASON_INVALID_CONSTANTS UINT32_C(1007)
#define IPROP_REASON_INVALID_METADATA UINT32_C(1008)
#define IPROP_REASON_INVALID_CODE UINT32_C(1009)
#define IPROP_REASON_INVALID_DEBUG UINT32_C(1010)
#define IPROP_REASON_INVALID_INSTRUCTION UINT32_C(2000)
#define IPROP_REASON_INVALID_SIGNATURE UINT32_C(2001)
#define IPROP_REASON_PART_CYCLE UINT32_C(2002)
#define IPROP_REASON_RUNTIME_VIOLATION UINT32_C(3000)
#define IPROP_REASON_STACK_UNDERFLOW UINT32_C(3002)
#define IPROP_REASON_STACK_TYPE UINT32_C(3003)
#define IPROP_REASON_STACK_LIMIT UINT32_C(3004)
#define IPROP_REASON_CALL_DEPTH UINT32_C(3005)
#define IPROP_REASON_INDEX_RANGE UINT32_C(3006)
#define IPROP_REASON_INVALID_CONTROL UINT32_C(3007)
#define IPROP_REASON_DIVIDE_BY_ZERO UINT32_C(3008)
#define IPROP_REASON_INTEGER_OVERFLOW UINT32_C(3009)
#define IPROP_REASON_NUMERIC_RANGE UINT32_C(3010)
#define IPROP_REASON_INVALID_OUTPUT UINT32_C(3011)
#define IPROP_REASON_PART_OUTPUT_MISSING UINT32_C(3012)
#define IPROP_REASON_INVALID_PART UINT32_C(3013)
#define IPROP_REASON_STREAM_UNDERFLOW UINT32_C(3014)
#define IPROP_REASON_CANCELLED UINT32_C(3016)
#define IPROP_REASON_INVALID_ARGUMENT UINT32_C(4000)
#define IPROP_REASON_CANVAS_SIZE UINT32_C(4003)
#define IPROP_REASON_UNIFORM_TYPE UINT32_C(4004)
#define IPROP_REASON_UNKNOWN_PARAMETER UINT32_C(4005)
#define IPROP_REASON_DUPLICATE_PARAMETER UINT32_C(4006)
#define IPROP_REASON_FOREIGN_PARAMETERS UINT32_C(4007)
#define IPROP_REASON_UNSUPPORTED_FEATURE UINT32_C(4008)
#define IPROP_REASON_OUT_OF_MEMORY UINT32_C(5000)
#define IPROP_REASON_INTERNAL UINT32_C(5001)

typedef uint32_t iprop_error_stage;
#define IPROP_STAGE_NONE UINT32_C(0)
#define IPROP_STAGE_LOAD UINT32_C(1)
#define IPROP_STAGE_VALIDATE UINT32_C(2)
#define IPROP_STAGE_ARGUMENTS UINT32_C(3)
#define IPROP_STAGE_EXECUTE UINT32_C(4)

#define IPROP_LOCATION_BYTE_OFFSET (UINT32_C(1) << 0)
#define IPROP_LOCATION_FUNCTION (UINT32_C(1) << 1)
#define IPROP_LOCATION_PC (UINT32_C(1) << 2)
#define IPROP_LOCATION_DEBUG_LINE (UINT32_C(1) << 3)
#define IPROP_OFFSET_NONE UINT32_C(0)
#define IPROP_OFFSET_EXPANDED_FILE UINT32_C(1)
#define IPROP_OFFSET_CONTAINER UINT32_C(2)

/* location_flags is authoritative: a zero numeric value may be a real file
 * offset, function or PC. Absent fields are zero with their flag cleared.
 * byte_offset is absolute in offset_space: parsed payload/VM errors use the
 * expanded file, container/header/decompression errors identify the physical
 * input. PC is a zero-based instruction index within function_index (a code
 * table index). debug_line is one-based and present only with a usable map.
 * No filename or column is claimed by this binary's debug data.
 * Prefix writers clear presence bits whose complete values do not fit. */
typedef struct {
    uint32_t struct_size;
    iprop_status_ex status;
    iprop_error_reason reason;
    iprop_error_stage stage;
    uint64_t byte_offset;
    uint32_t location_flags;
    uint32_t offset_space;
    uint32_t function_index;
    uint32_t pc;
    uint32_t debug_line;
    /* Optional caller-owned writable buffer, borrowed for this call only.
     * NULL is valid exactly when message_capacity is zero. A non-null buffer
     * with zero capacity is also valid; neither case reads/writes the buffer.
     * Buffer storage must not overlap this descriptor. Absent fields default
     * to NULL/zero. Reporting preserves these input fields and struct_size. */
    char* message_buffer;
    uint32_t message_capacity;
    /* Required text bytes, excluding the terminating NUL; allocate +1 for
     * the full message. Capacity > 0 always produces NUL. Truncated is 1 iff
     * some message bytes were omitted, including length-only queries.
     * Success clears text (when writable), required length and truncation.
     * New text truncation keeps complete UTF-8 characters when text is UTF-8. */
    uint64_t message_required_bytes;
    uint32_t message_truncated;
} iprop_error_ex;

/* Initializes success/none and absent locations using bounded field writes.
 * A NULL descriptor or capacity < 4 fails without a write. Unknown tail,
 * padding and incomplete fields are untouched, like the other initializers. */
IPROP_API iprop_status_ex iprop_error_ex_init(iprop_error_ex* out, uint32_t capacity);

/* Checked API 0.4 operations share the structured status/message policy.
 * Optional error output is initialized on every completed call, including
 * success. Its descriptor/message storage must not overlap out_program or a
 * query output, or its own message buffer overlap its descriptor. Overlap is
 * rejected as E_ARGUMENT without modifying either output. NULL error is valid.
 * Malformed error storage stops the operation before any handle/view write. */

/* Loads once and validates once. byte_count is fixed-width and must fit the
 * platform's size_t. bytes must be non-null, even when byte_count is zero;
 * non-null empty input is a format error. The caller provides readable bytes
 * for the call; the program owns its loaded copy. out_program is required.
 * Success publishes exactly one new handle and does not free an old value;
 * failure leaves the caller's existing pointer untouched. */
IPROP_API iprop_status_ex iprop_program_load_ex(const uint8_t* bytes, uint64_t byte_count,
                                              iprop_program** out_program, iprop_error_ex* error);

/* Frozen leaf RGBA8 record. All four channels are exact stored bytes. */
typedef struct {
    uint8_t r, g, b, a;
} iprop_color_rgba8;

/* Program metadata query, separate from frozen iprop_meta. Only struct_size
 * is input; minimum capacity is four bytes. Success writes complete known
 * fields, preserving size, partial fields, padding and unknown tail. Failure
 * leaves the output untouched.
 * METADATA_EXTENDED advertises the appended emission/physical format fields.
 * has_emission is 0 or 1; when zero all emission fields are zero, otherwise
 * channels and binary32 bits are exact. container_flags describe the actual
 * loaded physical container, including compression/debug bits; format_major
 * and format_minor are reserved and always zero, as the format is
 * unversioned. No flags are query inputs. */
typedef struct {
    uint32_t struct_size;
    uint32_t size_x, size_y;
    float origin_x, origin_y;
    uint32_t has_emission;
    iprop_color_rgba8 emission_color;
    float emission_offset_x, emission_offset_y, emission_radius;
    uint32_t format_major, format_minor, container_flags;
} iprop_program_info_ex;

IPROP_API iprop_status_ex iprop_program_info_ex_init(iprop_program_info_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_program_query(const iprop_program* program,
                                            iprop_program_info_ex* out, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_library_query_ex(iprop_library_info_ex* out, iprop_error_ex* error);

/* Binary input types, independent of the legacy ABI-sized enum and any
 * source-language aliases. Source i32 declarations are stored/reported U32;
 * their default is the unchanged uint32_t bit pattern. No signed binary tag
 * is introduced. These fixed-width values match the binary metadata tags. */
typedef uint32_t iprop_input_type;
#define IPROP_INPUT_COLOR UINT32_C(0)
#define IPROP_INPUT_F32 UINT32_C(1)
#define IPROP_INPUT_U32 UINT32_C(2)

/* Input declaration, in the selected root/part collection's stored order.
 * struct_size and flags are input;
 * minimum capacity is four bytes and absent flags mean zero. No flags are
 * supported; a nonzero complete flags field is E_ARGUMENT. Other complete
 * fields are outputs. Queries preserve size/flags, padding, partial fields
 * and unknown tail. name.data and name.byte_count are bounded independently;
 * inspect both only when both fields fit. The UTF-8 view includes embedded
 * NUL bytes and belongs to the program until program_free. Retaining parameter
 * handles does not extend this public view lifetime; copy names when needed.
 * input_index is local to the selected collection of this load. Part-input indices identify
 * part signature entries; root parameters use root-input indices. Resolve
 * indices again for each load/compilation. The matching
 * default field is exact (including f32 bits); inactive defaults are zero. */
typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t input_index;
    iprop_input_type type;
    iprop_utf8_view name;
    iprop_color_rgba8 color_default;
    float f32_default;
    uint32_t u32_default;
} iprop_input_info_ex;

IPROP_API iprop_status_ex iprop_input_info_ex_init(iprop_input_info_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_program_input_count(const iprop_program* program,
                                                   uint32_t* out_count, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_program_input_get(const iprop_program* program, uint32_t input_index,
                                                 iprop_input_info_ex* out, iprop_error_ex* error);
/* Exact byte-counted UTF-8 match, without normalization or sentinel reads.
 * NULL/zero names are valid empty strings; NULL/nonzero or malformed UTF-8,
 * an unknown name, out-of-range index or null required output is E_ARGUMENT.
 * Count/find/get leave their output unchanged on failure and accept NULL error.
 * Error/output storage follows the same checked overlap policy above. */
IPROP_API iprop_status_ex iprop_program_input_find(const iprop_program* program, iprop_utf8_view name,
                                                  uint32_t* out_index, iprop_error_ex* error);

/* Root parameter copies retain immutable program data and remain usable after
 * program_free. IDs are root-input indices; part signature IDs do not grant
 * host overrides. Clones own independent values but share program identity.
 * A separate load, even of identical bytes, has a different identity, checked
 * by iprop_generate_ex. This capability alone does not promise generation.
 * A set is a single-user mutable builder. Every update is all-or-nothing: a
 * failed call changes no value. Clone takes an independent value snapshot;
 * generation only reads a const set. No set may be used by two threads at
 * once; sets of one program are independent of each other. */
typedef struct iprop_parameters iprop_parameters;

/* Getter: minimum four-byte prefix; absent flags mean zero; nonzero
 * complete flags are E_ARGUMENT. Preserve size/flags/padding/partial/tail and
 * zero inactive values. Output values are caller-owned copies, not views.
 * Init writes capacity and zeroes complete known fields, preserving partial
 * fields, padding and unknown tail; null or capacity below four writes nothing.
 * Setter: complete type and selected complete active field required; exact
 * binary type membership and declaration match; inactive fields never read.
 * F32 representations are preserved, including negative zero and NaN bits. */
typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    iprop_input_type type;
    iprop_color_rgba8 color;
    float f32;
    uint32_t u32;
} iprop_parameter_value_ex;

IPROP_API iprop_status_ex iprop_parameter_value_ex_init(iprop_parameter_value_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_parameters_create(const iprop_program* program,
                                                 iprop_parameters** out, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_parameters_reset(iprop_parameters* parameters, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_parameters_clone(const iprop_parameters* parameters,
                                                iprop_parameters** out, iprop_error_ex* error);
IPROP_API void iprop_parameters_free(iprop_parameters* parameters);
IPROP_API iprop_status_ex iprop_parameters_get(const iprop_parameters* parameters, uint32_t input_id,
                                              iprop_parameter_value_ex* out, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_parameters_get_named(const iprop_parameters* parameters, iprop_utf8_view name,
                                                    iprop_parameter_value_ex* out, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_parameters_set(iprop_parameters* parameters, uint32_t input_id,
                                              const iprop_parameter_value_ex* value, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_parameters_set_named(iprop_parameters* parameters, iprop_utf8_view name,
                                                    const iprop_parameter_value_ex* value, iprop_error_ex* error);
/* Typed conveniences reuse the generic setter's exact declaration check and
 * transaction/error policy. Named variants resolve the exact UTF-8 view once.
 * F32 bits are copied without arithmetic. I32 is a representation helper for
 * stored U32 declarations, including source i32: it copies all 32 bits and adds
 * no binary type tag, signedness inference, coercion or range restriction.
 * Values are passed by value; callers need no descriptor/inactive fields. */
IPROP_API iprop_status_ex iprop_parameters_set_f32(iprop_parameters* parameters, uint32_t input_id,
                                                 float value, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_parameters_set_u32(iprop_parameters* parameters, uint32_t input_id,
                                                 uint32_t value, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_parameters_set_i32(iprop_parameters* parameters, uint32_t input_id,
                                                 int32_t value, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_parameters_set_color(iprop_parameters* parameters, uint32_t input_id,
                                                   iprop_color_rgba8 value, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_parameters_set_f32_named(iprop_parameters* parameters, iprop_utf8_view name,
                                                       float value, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_parameters_set_u32_named(iprop_parameters* parameters, iprop_utf8_view name,
                                                       uint32_t value, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_parameters_set_i32_named(iprop_parameters* parameters, iprop_utf8_view name,
                                                       int32_t value, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_parameters_set_color_named(iprop_parameters* parameters, iprop_utf8_view name,
                                                         iprop_color_rgba8 value, iprop_error_ex* error);
/* Optional errors follow the checked policy. Failed create/clone preserve an
 * existing out handle; success publishes one without freeing the old pointer.
 * Failed get preserves output; failed set/reset preserve all values. Error
 * output cannot overlap caller inputs/outputs or parameter storage. Get_named
 * output cannot overlap name bytes. Aliases fail without error/input/output
 * writes. Set_named may share readable name/value bytes. Required handles and
 * outputs are non-null; free accepts NULL. No shared-builder thread guarantee.
 * A well-formed ID or name absent from the root inputs is UNKNOWN_PARAMETER;
 * malformed views/descriptors remain INVALID_ARGUMENT. */

/* Override list targets. Zero is never valid, so every element names its
 * selector explicitly; an empty byte-counted name is a valid name. */
typedef uint32_t iprop_parameter_target;
#define IPROP_PARAMETER_TARGET_ID UINT32_C(1)
#define IPROP_PARAMETER_TARGET_NAME UINT32_C(2)

/* One element of a strict override list. struct_size is the element's actual
 * capacity: at least four bytes and at most the list stride. Absent flags mean
 * zero; nonzero complete flags are rejected. target selects input_id (a root
 * input ID) or name (exact byte-counted UTF-8); the other selector is never
 * read. type and its active value follow iprop_parameter_value_ex: exact
 * binary tag, complete active field, inactive fields never read, F32 bits
 * preserved. Init writes capacity and zeroes complete known fields, preserving
 * partial fields, padding and tail; NULL or capacity below four writes nothing. */
typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    iprop_parameter_target target;
    uint32_t input_id;
    iprop_utf8_view name;
    iprop_input_type type;
    iprop_color_rgba8 color;
    float f32;
    uint32_t u32;
} iprop_parameter_override_ex;

IPROP_API iprop_status_ex iprop_parameter_override_ex_init(iprop_parameter_override_ex* out, uint32_t capacity);
/* Applies count elements placed every stride bytes from overrides; the stride
 * is never inferred from struct_size or this header's sizeof. Count zero is a
 * successful no-op that reads no element (overrides may be NULL). Elements
 * are validated in list order before any value changes. Malformed list,
 * size, flags, target, type, view or active field: INVALID_ARGUMENT. Unknown
 * ID/name: UNKNOWN_PARAMETER. Type differing from the declaration:
 * UNIFORM_TYPE. A later element resolving to an input already listed, by ID
 * or name: DUPLICATE_PARAMETER. Each is E_ARGUMENT at ARGUMENTS stage and
 * changes no value. Success replaces exactly the listed values. A separate
 * call, like a repeated setter, updates a value again; only one list cannot
 * name an input twice. Error storage cannot overlap the list, its name bytes
 * or parameter storage, and the list cannot overlap parameter storage; such
 * aliases fail without writes. The call allocates nothing. */
IPROP_API iprop_status_ex iprop_parameters_set_overrides(iprop_parameters* parameters,
                                                       const iprop_parameter_override_ex* overrides,
                                                       uint32_t count, uint32_t stride,
                                                       iprop_error_ex* error);

/* Fixed-width declaration tags, separate from the frozen legacy enum. */
typedef uint32_t iprop_output_kind_ex;
#define IPROP_OUTPUT_KIND_POINT UINT32_C(0)
#define IPROP_OUTPUT_KIND_RECT UINT32_C(1)
#define IPROP_OUTPUT_KIND_CIRCLE UINT32_C(2)
#define IPROP_OUTPUT_KIND_PART UINT32_C(3)

/* Output schema available before generation, including unassigned singular
 * slots and empty lists. Global output_index follows stored root declarations,
 * then each stored part's declarations; it is local to this loaded program.
 * owner 0 is root; owner N+1 is part N, including parts with no outputs.
 * is_list is exactly 0 (singular) or 1 (list). Names may repeat under different
 * owners. name is an exact UTF-8 view borrowed until program_free.
 * struct_size/flags have the same bounded input/output policy as input info:
 * minimum four bytes, absent flags zero, any nonzero complete flags rejected;
 * size/flags, padding, partial fields and unknown tails are preserved. The
 * name pointer/byte_count are bounded separately; inspect both only when both
 * fit. This is a declaration, not a generated-value/result view. */
typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t output_index;
    uint32_t owner;
    iprop_output_kind_ex kind;
    uint32_t is_list;
    iprop_utf8_view name;
} iprop_output_info_ex;

IPROP_API iprop_status_ex iprop_output_info_ex_init(iprop_output_info_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_program_output_count(const iprop_program* program,
                                                    uint32_t* out_count, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_program_output_get(const iprop_program* program, uint32_t output_index,
                                                  iprop_output_info_ex* out, iprop_error_ex* error);
/* Lookup is exact by (owner, UTF-8 name); it never chooses a different owner
 * with the same name. Invalid owner/index/name/flags/null arguments return
 * E_ARGUMENT. Outputs are preserved on failure; optional errors and aliases
 * follow the same checked policy as input reflection. */
IPROP_API iprop_status_ex iprop_program_output_find(const iprop_program* program, uint32_t owner,
                                                   iprop_utf8_view name, uint32_t* out_index,
                                                   iprop_error_ex* error);

/* Stored part table. part_index N maps to owner N+1, including empty parts.
 * input_count describes the part's own input signature; output_begin/count
 * select its contiguous geometry output range for program_output_get, and
 * exclude internal format-0.6 mask/layer resource exports. All output_count
 * fields and output indices include point/rect/circle/part declarations.
 * program_output_find uses this owner. An empty part may have the same
 * output_begin as the following part while keeping its own owner.
 * Files with a v0.5 parts section store each part's instance name, its alias
 * path from the root ("hilt.grip"): name_present=1. Older files store none:
 * name_present=0, name=NULL/0. A stored function name is not a part/import
 * name. name_present distinguishes availability from an empty name.
 * Fields except size/flags are outputs, with the existing sized/flag/padding
 * policy. Name pointer/count are bounded separately. Names, if available,
 * would be immutable program-owned UTF-8 views until program_free. */
typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t part_index;
    uint32_t owner;
    uint32_t size_x, size_y;
    float origin_x, origin_y;
    uint32_t input_count;
    uint32_t output_begin;
    uint32_t output_count;
    uint32_t name_present;
    iprop_utf8_view name;
} iprop_part_info_ex;

IPROP_API iprop_status_ex iprop_part_info_ex_init(iprop_part_info_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_program_part_count(const iprop_program* program,
                                                 uint32_t* out_count, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_program_part_get(const iprop_program* program, uint32_t part_index,
                                               iprop_part_info_ex* out, iprop_error_ex* error);
/* Signature reflection only: no host part-input override is introduced.
 * Input indices and find results are local to the selected part signature,
 * and cannot identify a root parameter. All types/defaults/name lengths use
 * the same input declaration record/writer as root inputs. Invalid arguments,
 * optional bounded errors and output preservation follow the checked policy. */
IPROP_API iprop_status_ex iprop_program_part_input_count(const iprop_program* program, uint32_t part_index,
                                                       uint32_t* out_count, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_program_part_input_get(const iprop_program* program, uint32_t part_index,
                                                     uint32_t input_index, iprop_input_info_ex* out,
                                                     iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_program_part_input_find(const iprop_program* program, uint32_t part_index,
                                                      iprop_utf8_view name, uint32_t* out_index,
                                                      iprop_error_ex* error);

/* Copies statistics from a completed result, without executing or allocating.
 * struct_size/flags are input: minimum four bytes, absent flags zero; any
 * nonzero complete flags field is E_ARGUMENT. Complete scalar outputs only;
 * size/flags, padding, partial fields and unknown tail remain untouched.
 * image_byte_count is owned RGBA8 pixel storage, excluding metadata/outputs.
 * output_element_count sums all generated values across root/part slots;
 * empty/unset slots add zero, singular values one, lists their element count.
 * Copies remain valid independently of the result. Required result/out must
 * be non-null. Failure preserves out; optional errors use the checked policy.
 * A result and all its views survive program_free and later generations. */
typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t image_byte_count;
    uint64_t output_element_count;
} iprop_result_stats_ex;

IPROP_API iprop_status_ex iprop_result_stats_ex_init(iprop_result_stats_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_result_query_stats(const iprop_result* result,
                                                 iprop_result_stats_ex* out, iprop_error_ex* error);

/* Fixed-width image tags, separate from any ABI-sized enum. */
typedef uint32_t iprop_pixel_format;
#define IPROP_PIXEL_FORMAT_RGBA8 UINT32_C(1)
typedef uint32_t iprop_image_alpha_mode;
#define IPROP_IMAGE_ALPHA_LEGACY_DESTINATION UINT32_C(1)
typedef uint32_t iprop_image_origin;
#define IPROP_IMAGE_ORIGIN_TOP_LEFT UINT32_C(1)

/* Borrowed generated pixel storage; no allocation, copy or conversion.
 * struct_size/flags are input: minimum four bytes, absent flags zero; any
 * nonzero complete flags field is E_ARGUMENT. Other complete fields are
 * outputs; size/flags, padding, partial fields and unknown tail are preserved.
 * width/height are the actual generated canvas dimensions (including size
 * overrides), not source metadata. byte_count counts owned pixel bytes;
 * row_stride is tight width*4 bytes, without row padding. Pixel format RGBA8
 * means exact channel byte order R,G,B,A, one byte per channel.
 * TOP_LEFT means row zero at the top with x rightward and y downward; this
 * storage origin is independent of the asset's declared geometric origin.
 * LEGACY_DESTINATION names the frozen compositor: an alpha-255 source
 * replaces all RGBA bytes; otherwise each RGB channel becomes
 * (src.channel*src.a + dst.channel*(255-src.a))/255 with integer truncation,
 * while destination alpha stays unchanged. The canvas starts at RGBA 0.
 * This is neither standard straight-alpha nor premultiplied-alpha blending;
 * RGB can be nonzero when stored alpha is zero. No alpha conversion occurs.
 * pixels equals the legacy iprop_result_image pointer, owned by result until
 * result_free; do not write/free it. It survives program_free and later
 * generations. Inspect a returned field only when its whole field fits.
 * Required result/out must be non-null. Failure preserves out; optional error
 * descriptors/messages follow the same checked bounds and overlap policy. */
typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t width, height;
    uint64_t byte_count;
    uint64_t row_stride;
    iprop_pixel_format pixel_format;
    iprop_image_alpha_mode alpha_mode;
    iprop_image_origin origin;
    const uint8_t* pixels;
} iprop_image_view_ex;

IPROP_API iprop_status_ex iprop_image_view_ex_init(iprop_image_view_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_result_query_image(const iprop_result* result,
                                                 iprop_image_view_ex* out, iprop_error_ex* error);

/* Generated output slot, in exactly the legacy root -> parts global order.
 * Every declaration is present, including unassigned singular slots (count
 * zero) and empty lists. A singular element_count is zero or one. Owner zero
 * is root; owner N+1 is part N, including parts with no output declarations.
 * output_index matches program_output_get for the program that generated this
 * result. kind/is_list/name describe the declaration, element_count its values.
 * stride_floats is 2/4/3 for point/rect/circle; values is exactly the legacy
 * packed-float pointer, including count-zero slots whose pointer may be
 * non-NULL. Never dereference values when element_count is zero.
 * Name is exact byte-counted UTF-8, including embedded NUL; inspect its pointer
 * and length only when both complete fields fit. Names/values belong to result
 * until result_free and survive program_free and other generations.
 * Sized view policy is identical to image view: four-byte minimum, absent
 * flags zero, nonzero complete flags rejected, only complete output fields
 * written, size/flags/partial fields/padding/future tail unchanged. */
typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t output_index;
    uint32_t owner;
    iprop_output_kind_ex kind;
    uint32_t is_list;
    uint32_t element_count;
    uint32_t stride_floats;
    iprop_utf8_view name;
    const float* values;
} iprop_result_output_view_ex;

IPROP_API iprop_status_ex iprop_result_output_view_ex_init(iprop_result_output_view_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_result_output_count(const iprop_result* result,
                                                   uint32_t* out_count, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_result_output_get(const iprop_result* result, uint32_t output_index,
                                                 iprop_result_output_view_ex* out, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_result_output_find(const iprop_result* result, uint32_t owner,
                                                  iprop_utf8_view name, uint32_t* out_index,
                                                  iprop_error_ex* error);

/* Fixed leaf records, not sized/extensible descriptors. Each float is the
 * exact stored IEEE binary32 value: no arithmetic, normalization or conversion.
 * Typed accessors require out_capacity >= sizeof(the corresponding record),
 * publish the complete record only on success, and preserve any extra bytes.
 * Wrong slot/kind/element index, null result/out or insufficient capacity is
 * E_ARGUMENT. A count-zero slot has no valid element index. The caller owns
 * the copied record, which remains valid after result_free. out_capacity is
 * actual writable allocation capacity; the library cannot verify false claims.
 * All result output operations preserve output on failure; optional bounded
 * errors and descriptor/message overlaps follow the checked query policy. */
typedef struct { float x, y; } iprop_point_value;
typedef struct { float x, y, w, h; } iprop_rect_value;
typedef struct { float x, y, radius; } iprop_circle_value;

IPROP_API iprop_status_ex iprop_result_output_point(const iprop_result* result, uint32_t output_index,
                                                   uint32_t element_index, iprop_point_value* out,
                                                   uint32_t out_capacity, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_result_output_rect(const iprop_result* result, uint32_t output_index,
                                                  uint32_t element_index, iprop_rect_value* out,
                                                  uint32_t out_capacity, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_result_output_circle(const iprop_result* result, uint32_t output_index,
                                                    uint32_t element_index, iprop_circle_value* out,
                                                    uint32_t out_capacity, iprop_error_ex* error);

/* API 0.5 additive typed part results. Existing structs/enums are frozen.
 * Every new descriptor has the same complete-field, four-byte minimum,
 * flags-zero, preserved-tail and transactional failure policy as image views.
 * Resource IDs are result-local: 1..resource_count; 0 means absent. They are
 * deterministic in global slot/append order, source before optional texture.
 * The same immutable store has one ID, independently of mappings and IDs of
 * part instances. All borrowed bytes/names live until result_free, including
 * after program_free and later generations. Copy calls fill host-owned storage.
 * No pointer or resource ID is portable to another result or persistent file.
 */
#define IPROP_PART_SHAPE_REGION UINT32_C(1)
#define IPROP_PART_SHAPE_MASK UINT32_C(2)
#define IPROP_PART_SHAPE_LAYER UINT32_C(3)
#define IPROP_PART_APPEARANCE_NONE UINT32_C(0)
#define IPROP_PART_APPEARANCE_FILL UINT32_C(1)
#define IPROP_PART_APPEARANCE_TEXTURE UINT32_C(2)
#define IPROP_PART_APPEARANCE_SOURCE_RGBA UINT32_C(3)
#define IPROP_RESOURCE_GEOMETRY UINT32_C(1)
#define IPROP_RESOURCE_RASTER UINT32_C(2)
#define IPROP_PIXEL_FORMAT_A8 UINT32_C(2)
#define IPROP_NO_REGION UINT32_MAX

/* Kind-neutral slot metadata, including empty part slots. The older
 * result_output_get (packed floats) returns E_UNSUPPORTED for part slots.
 * count/find and program declaration queries include every kind unchanged. */
typedef struct {
    uint32_t struct_size, flags;
    uint32_t output_index, owner;
    iprop_output_kind_ex kind;
    uint32_t is_list, element_count;
    iprop_utf8_view name;
} iprop_output_slot_ex;

/* Geometry q maps to root pixels as linear_D4(q*source_scale)+translation.
 * Raster edges first use source_d4/source_origin on the buffer's dimensions,
 * then this affine map. Divide root pixels by target_scale for root units.
 * D4 kind uses the existing 0..7 contract; translation is already rounded.
 * source_anchor is in original source units; center/bounds are effective root
 * units. Texture mapping samples in original source pixels, before placement.
 * Shape MASK may refer to A8 or a zero-copy RGBA alpha view. Source RGBA
 * appearance uses alpha once; fill/texture multiply their alpha by shape alpha.
 * region_index is IPROP_NO_REGION for raster shapes; zero resource IDs and
 * tint fields are used for absent appearance. element_index is append order.
 */
typedef struct {
    uint32_t struct_size, flags;
    uint32_t output_index, element_index;
    int32_t id, source_id;
    uint32_t shape_kind, appearance_kind;
    uint32_t shape_resource, region_index, texture_resource;
    iprop_color_rgba8 tint;
    uint32_t d4;
    int32_t translation_x, translation_y;
    iprop_point_value source_scale, target_scale, source_anchor;
    iprop_point_value center, bounds_origin, bounds_size;
    uint32_t source_d4;
    int32_t source_origin_x, source_origin_y;
    uint32_t texture_d4;
    int32_t texture_origin_x, texture_origin_y;
} iprop_part_snapshot_ex;

/* Geometry exposes topology through ring/region queries, without flattening
 * holes. Raster data is tight A8 or straight RGBA8, top-left row order, with
 * exact soft alpha/hidden RGB. Mapping belongs to the snapshot, not this
 * shared store. Geometry-only fields are zero for rasters and vice versa. */
typedef struct {
    uint32_t struct_size, flags;
    uint32_t resource_id, kind;
    uint32_t pixel_format, width, height;
    uint64_t row_stride, byte_count;
    const uint8_t* data;
    iprop_point_value scale;
    uint32_t vertex_count, edge_count, ring_count, region_count;
} iprop_resource_info_ex;

typedef struct {
    uint32_t struct_size, flags;
    uint32_t ring_index, vertex_count;
    uint32_t parent_ring; /* UINT32_MAX = none */
    uint32_t is_hole;
} iprop_ring_info_ex;

typedef struct {
    uint32_t struct_size, flags;
    uint32_t region_index, outer_ring, hole_count;
    int32_t source_id;
    float area;
    iprop_point_value center, bounds_origin, bounds_size;
} iprop_region_info_ex;

IPROP_API iprop_status_ex iprop_output_slot_ex_init(iprop_output_slot_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_part_snapshot_ex_init(iprop_part_snapshot_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_resource_info_ex_init(iprop_resource_info_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_ring_info_ex_init(iprop_ring_info_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_region_info_ex_init(iprop_region_info_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_result_output_slot(const iprop_result* result, uint32_t output_index,
                                                  iprop_output_slot_ex* out, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_result_output_part(const iprop_result* result, uint32_t output_index,
                                                  uint32_t element_index, iprop_part_snapshot_ex* out,
                                                  iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_result_resource_count(const iprop_result* result, uint32_t* out_count,
                                                     iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_result_resource_get(const iprop_result* result, uint32_t resource_id,
                                                   iprop_resource_info_ex* out, iprop_error_ex* error);
/* Copies all raster bytes or all ordered vertices of a ring (without repeating
 * its first vertex). Capacity is actual writable BYTES, may exceed required
 * size, and extra bytes are preserved. Null/short/overlapping source storage,
 * wrong resource kind/index, and invalid flags fail before any payload write. */
IPROP_API iprop_status_ex iprop_result_resource_copy_pixels(const iprop_result* result, uint32_t resource_id,
                                                           uint8_t* out, uint64_t out_capacity,
                                                           iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_result_resource_ring(const iprop_result* result, uint32_t resource_id,
                                                    uint32_t ring_index, iprop_ring_info_ex* out,
                                                    iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_result_resource_ring_copy_vertices(const iprop_result* result,
                                                                  uint32_t resource_id, uint32_t ring_index,
                                                                  iprop_point_value* out, uint64_t out_capacity,
                                                                  iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_result_resource_region(const iprop_result* result, uint32_t resource_id,
                                                      uint32_t region_index, iprop_region_info_ex* out,
                                                      iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_result_resource_region_hole(const iprop_result* result, uint32_t resource_id,
                                                           uint32_t region_index, uint32_t hole_index,
                                                           uint32_t* out_ring, iprop_error_ex* error);
/* An explicit compatibility check for void legacy result_image. It returns
 * E_UNSUPPORTED on ANY part declaration, including empty slots. Legacy load
 * and generate reject such programs too. result_image requires this check to
 * pass; on an incompatible checked result it preserves its entire output.
 * query_image remains available for every successful typed result. */
IPROP_API iprop_status_ex iprop_result_check_legacy(const iprop_result* result, iprop_error_ex* error);

/* Checked generation from validated parameters. program, options and
 * out_result are required. parameters is optional: NULL selects the stored
 * defaults, and a set must come from this program load (FOREIGN_PARAMETERS
 * otherwise, even for identical bytes). options follow
 * iprop_generate_options_ex: a four-byte prefix suffices, absent fields are
 * zero; complete flags accept IPROP_GENERATE_PART_OUTPUTS and reject other
 * bits. Every part declaration requires this opt-in. Before VM setup, invalid
 * options, foreign parameters and CANVAS_SIZE
 * fail as E_ARGUMENT at ARGUMENTS stage. Parameter IDs, names, types and
 * duplicates were enforced when the values were set; generation only reads
 * the set, passing values by root-input ID without another name lookup. A VM
 * trap is E_TRAP at EXECUTE stage with its location; allocation failure is
 * E_OOM. Success publishes exactly one new, independent result and does not
 * free a previous pointer in out_result; failure leaves out_result untouched.
 * The result survives program_free, later parameter changes or free, and
 * later generations. Error storage cannot overlap out_result, options, the
 * program or parameter storage. Legacy iprop_generate keeps its own unknown,
 * duplicate and type policy for named uniforms. */
IPROP_API iprop_status_ex iprop_generate_ex(const iprop_program* program,
                                          const iprop_generate_options_ex* options,
                                          const iprop_parameters* parameters,
                                          iprop_result** out_result, iprop_error_ex* error);

/* IPROP_CAP_EXECUTION_LIMITS: the host stops a generation by cancelling it.
 * Nothing else limits how long a program runs: a program that never ends
 * runs until it is cancelled. Cancellation is one-way and thread safe. Keep
 * the token handle alive for every call using it; execution retains the
 * shared flag during the call. An optional poll returns nonzero to cancel.
 * It runs on the generation's thread, must be bounded, and must not throw
 * or reenter generation. It can read host-owned atomic/shared memory.
 * poll_context is borrowed for the call. The runtime polls at least once
 * every 1024 steps, also inside long operations and copies; OS allocation,
 * scheduling and host callback time cannot be bounded by the interpreter.
 * flags must be zero. Sized descriptors use the existing complete-field and
 * unknown-tail policy. A null limits pointer means no cancellation.
 * Failure preserves *out_result, publishes no partial result and returns a
 * structured reason; CANCELLED is E_TRAP at Execute stage, including
 * generation setup, without a fabricated PC.
 *
 * IPROP_CAP_LENT_THREADS: a host may lend threads to one generation, which
 * helps with large images. The library starts no thread of its own. Inside a
 * long pixel operation it calls parallel(context, count, job, data) on the
 * generation's thread; the host calls job(data, i) once for every i below
 * count, on any threads and in any order, and returns when all of those calls
 * have returned. It must not throw or reenter generation. `threads` tells how
 * many jobs the host runs at the same time; below two, or with a null
 * `parallel`, the generation's own thread does all the work. Images, outputs
 * and errors are the same either way. parallel_context is borrowed for the
 * call. While jobs run, poll is asked between two calls to `parallel`, every
 * few milliseconds, and the cancellation token as often as always. */
typedef uint32_t (*iprop_cancel_poll)(void* context);
typedef void (*iprop_parallel_job)(void* data, uint32_t index);
typedef void (*iprop_parallel)(void* context, uint32_t count, iprop_parallel_job job, void* data);
typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    const iprop_cancellation* cancellation;
    iprop_cancel_poll poll;
    void* poll_context;
    iprop_parallel parallel;
    void* parallel_context;
    uint32_t threads;
} iprop_execution_limits_ex;
IPROP_API iprop_status_ex iprop_execution_limits_ex_init(iprop_execution_limits_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_cancellation_create(iprop_cancellation** out, iprop_error_ex* error);
IPROP_API void iprop_cancellation_cancel(iprop_cancellation* token);
IPROP_API uint32_t iprop_cancellation_is_cancelled(const iprop_cancellation* token);
IPROP_API void iprop_cancellation_free(iprop_cancellation* token);
IPROP_API iprop_status_ex iprop_generate_controlled(const iprop_program* program,
    const iprop_generate_options_ex* options, const iprop_parameters* parameters,
    const iprop_execution_limits_ex* limits, iprop_result** out_result, iprop_error_ex* error);

/* API 0.7 additive auxiliary images, IPROP_CAP_AUX_IMAGES. A generation may
 * publish images beside the main one. The first kind is the normal map of a
 * program whose root declares `output normal` (spec normal maps v1.1).
 * Existing structures, enums and layouts are unchanged, and a result without
 * auxiliary images reports a count of zero through every entry, including
 * results of the legacy and API 0.4-0.6 generation calls.
 * A normal image is tight top-left RGBA8 with the main image's dimensions.
 * R, G and B store a unit direction as x rightward, y upward and z toward
 * the viewer; a byte b decodes as b/127.5 - 1 and (128,128,255) is flat. The
 * bytes are linear data, not colour: upload them without an sRGB transfer.
 * Alpha is 255 in every pixel, tagged IPROP_IMAGE_ALPHA_OPAQUE. `source`
 * tells an image the program authored from one the runtime derived.
 * program_aux_image_* describe what a program declares: the root asset's
 * image outputs, at most one of each kind, in kind order. A declared image is absent from the result of a
 * generation that never assigned it, so index results by result_aux_image_*.
 * Descriptors follow the sized policy of image views: four-byte minimum,
 * flags input and zero, only complete output fields written, size/flags,
 * padding, partial fields and unknown tail preserved, failure leaves the
 * output unchanged. Names are exact byte-counted UTF-8. Pixels and names are
 * borrowed from their owner (result or program) until it is freed; a
 * result's survive program_free and later generations. find reports the
 * first image of a kind and fails with E_ARGUMENT when there is none. */
typedef uint32_t iprop_aux_image_kind;
#define IPROP_AUX_IMAGE_NORMAL UINT32_C(1)
/* IPROP_CAP_MATERIAL_MAPS: the material maps a root declares with
 * `output <kind> name` (spec/maps.md). Each is tight top-left RGBA8
 * with the main image's dimensions and alpha 255, tagged
 * IPROP_IMAGE_ALPHA_OPAQUE. A map that holds a value keeps it in R, G and B
 * as linear data: upload it without an sRGB transfer, like a normal image. A
 * result lists its images in kind order, so a normal image is always the
 * first. A host that does not know a kind can skip it. The kind numbers are
 * the image kinds of the format's resource-export records. */
#define IPROP_AUX_IMAGE_ROUGHNESS UINT32_C(2) /* value: 0 a mirror, 255 matt */
#define IPROP_AUX_IMAGE_METALLIC UINT32_C(3) /* value: 0 not metal, 255 metal */
#define IPROP_AUX_IMAGE_AO UINT32_C(4) /* value: 0 no ambient light, 255 all of it */
#define IPROP_AUX_IMAGE_EMISSION UINT32_C(5) /* colour of the glow, sRGB like the main image */
#define IPROP_AUX_IMAGE_TRANSMISSION UINT32_C(6) /* one value in R, G and B: 0 opaque, 255 all light passes through */
#define IPROP_AUX_IMAGE_SUBSURFACE UINT32_C(7) /* one value in R, G and B: 0 none, 255 all light scatters through */
#define IPROP_AUX_IMAGE_THICKNESS UINT32_C(8) /* one value in R, G and B: 0 a thin film, 255 the full thickness */
#define IPROP_AUX_IMAGE_CLEARCOAT UINT32_C(9) /* one value in R, G and B: 0 no coat, 255 a full coat */
#define IPROP_AUX_IMAGE_CLEARCOAT_ROUGHNESS UINT32_C(10) /* one value in R, G and B: 0 a mirror coat, 255 a matt coat */
#define IPROP_AUX_IMAGE_SPECULAR UINT32_C(11) /* one value in R, G and B: 0 no reflection, 255 the usual reflection */
#define IPROP_AUX_IMAGE_ANISOTROPY UINT32_C(12) /* a direction in R and G, as a normal map's, and the strength in B */
typedef uint32_t iprop_aux_image_source;
#define IPROP_AUX_IMAGE_AUTHORED UINT32_C(1)
#define IPROP_AUX_IMAGE_DERIVED UINT32_C(2)
#define IPROP_IMAGE_ALPHA_OPAQUE UINT32_C(2)

typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t image_index;
    iprop_aux_image_kind kind;
    iprop_utf8_view name;
} iprop_aux_image_info_ex;

typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t image_index;
    iprop_aux_image_kind kind;
    iprop_aux_image_source source;
    uint32_t width, height;
    uint64_t byte_count;
    uint64_t row_stride;
    iprop_pixel_format pixel_format;
    iprop_image_alpha_mode alpha_mode;
    iprop_image_origin origin;
    iprop_utf8_view name;
    const uint8_t* pixels;
} iprop_aux_image_view_ex;

IPROP_API iprop_status_ex iprop_aux_image_info_ex_init(iprop_aux_image_info_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_aux_image_view_ex_init(iprop_aux_image_view_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_program_aux_image_count(const iprop_program* program,
    uint32_t* out_count, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_program_aux_image_get(const iprop_program* program, uint32_t image_index,
    iprop_aux_image_info_ex* out, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_result_aux_image_count(const iprop_result* result,
    uint32_t* out_count, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_result_aux_image_get(const iprop_result* result, uint32_t image_index,
    iprop_aux_image_view_ex* out, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_result_aux_image_find(const iprop_result* result, iprop_aux_image_kind kind,
    uint32_t* out_index, iprop_error_ex* error);

/* API 0.7, IPROP_CAP_DERIVED_NORMAL. generate_derived_normal is
 * generate_controlled with one more optional descriptor. A non-NULL request
 * asks for a normal image derived from the finished image when the program
 * publishes none: a pillow of the alpha plane blended with alpha-weighted
 * brightness. It is deterministic like every result and runs under the
 * cancellation of the generation. An
 * authored normal image wins; the request is then ignored. depth is the
 * height of full coverage and rounding a Gaussian sigma, both in image
 * pixels; detail is the share of brightness in the height. A zero field
 * selects its default (the image's longer side / 16, / 32 capped at 64, and
 * 0.5), so an initialized request is the recommended one. depth must be
 * finite and not negative, rounding in 0-64 and detail in 0-1; flags must be
 * zero. Invalid values fail as E_ARGUMENT at the ARGUMENTS stage before VM
 * setup. A NULL request behaves exactly as generate_controlled. */
typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    float depth;
    float rounding;
    float detail;
} iprop_derived_normal_ex;
IPROP_API iprop_status_ex iprop_derived_normal_ex_init(iprop_derived_normal_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_generate_derived_normal(const iprop_program* program,
    const iprop_generate_options_ex* options, const iprop_parameters* parameters,
    const iprop_execution_limits_ex* limits, const iprop_derived_normal_ex* derived,
    iprop_result** out_result, iprop_error_ex* error);

/* API 0.9, IPROP_CAP_MESH_REGIONS (spec format §37). A program whose root file
 * starts with `enable mesh_regions` paints the regions its `input mesh`
 * names on a host mesh: each `draw(region)` draws on a canvas of its own
 * that is mapped into the image through the region's triangles, and the
 * image is the atlas the mesh's global UVs address. program_mesh_* describe
 * the root's contract, so a host can see what to supply before generating:
 * has_contract is 1 when the root opted in, with at least one region, and
 * 0 otherwise, regions
 * and draws are in source order, a draw names its region by index, and a
 * draw's width and height are both zero when it takes the image's size.
 * Descriptors follow the sized policy of the auxiliary image descriptors;
 * names are byte-counted UTF-8 borrowed from the program until it is freed. */
typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t has_contract;
    uint32_t region_count;
    uint32_t draw_count;
} iprop_mesh_contract_ex;

typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t region_index;
    uint32_t optional; /* 0 required, 1 optional */
    iprop_utf8_view name;
} iprop_mesh_region_info_ex;

typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t draw_index;
    uint32_t region_index;
    uint32_t width, height;
} iprop_mesh_draw_info_ex;

IPROP_API iprop_status_ex iprop_mesh_contract_ex_init(iprop_mesh_contract_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_mesh_region_info_ex_init(iprop_mesh_region_info_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_mesh_draw_info_ex_init(iprop_mesh_draw_info_ex* out, uint32_t capacity);
IPROP_API iprop_status_ex iprop_program_mesh_contract(const iprop_program* program,
    iprop_mesh_contract_ex* out, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_program_mesh_region_get(const iprop_program* program, uint32_t region_index,
    iprop_mesh_region_info_ex* out, iprop_error_ex* error);
IPROP_API iprop_status_ex iprop_program_mesh_draw_get(const iprop_program* program, uint32_t draw_index,
    iprop_mesh_draw_info_ex* out, iprop_error_ex* error);

/* A host mesh. indices hold three vertex indices per triangle; global_uvs
 * hold one (u, v) pair per index, in the same order. A region names its
 * triangles by their place in the index buffer, each with its three corners'
 * (u, v) on the region's canvas. UV (0, 0) is an image's top-left corner and
 * v grows downward; every UV is finite and in [0, 1]. Region names are
 * unique, and a region lists a triangle at most once. The two leaf records
 * are frozen. Every buffer is borrowed for the call, read before any program
 * code runs and never written; a pointer may be NULL only with a zero count,
 * and every count must fit the platform's size_t. flags must be zero. */
typedef struct {
    uint32_t triangle_index;
    float local_uv[6];
} iprop_mesh_triangle;

typedef struct {
    iprop_utf8_view name;
    const iprop_mesh_triangle* triangles;
    uint64_t triangle_count;
} iprop_mesh_region;

typedef struct {
    uint32_t struct_size;
    uint32_t flags;
    const uint32_t* indices;
    uint64_t index_count;
    const float* global_uvs;
    const iprop_mesh_region* regions;
    uint32_t region_count;
} iprop_mesh_ex;

IPROP_API iprop_status_ex iprop_mesh_ex_init(iprop_mesh_ex* out, uint32_t capacity);

/* generate_mesh is generate_derived_normal with one more optional descriptor.
 * Before any program code runs, a required region must be supplied with
 * triangles (an optional one that is missing or empty skips its draws),
 * supplied regions the program does not declare are ignored, and two
 * different triangles of drawn regions must not cover one image texel. A
 * malformed mesh, a missing required region, an overlap, or a mesh given to
 * a program without a contract fails as E_ARGUMENT at the ARGUMENTS stage.
 * A NULL mesh behaves exactly as generate_derived_normal, which, like every
 * other generation entry, generates a program with a contract as if the host
 * supplied no region. */
IPROP_API iprop_status_ex iprop_generate_mesh(const iprop_program* program,
    const iprop_generate_options_ex* options, const iprop_parameters* parameters,
    const iprop_execution_limits_ex* limits, const iprop_derived_normal_ex* derived,
    const iprop_mesh_ex* mesh, iprop_result** out_result, iprop_error_ex* error);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* IPROP_H */
