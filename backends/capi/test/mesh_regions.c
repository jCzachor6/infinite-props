#include "iprop.h"
#include "check.h"

/* Mesh regions (spec format §37): the capability, the root's contract, a
 * generation through a host mesh and the argument errors of the mesh. */

static int same_name(iprop_utf8_view name, const char* expected) {
    return name.byte_count == strlen(expected) && memcmp(name.data, expected, name.byte_count) == 0;
}

static int load(const char* path, iprop_program** program) {
    uint8_t* bytes; size_t length;
    CHECK(read_fixture(path, &bytes, &length) == 0);
    CHECK(iprop_program_load_ex(bytes, (uint64_t)length, program, NULL) == IPROP_EX_OK);
    free(bytes);
    return 0;
}

/* Two triangles covering the image from x0 to x1 in global UV, each corner
 * carrying the matching corner of the region's whole canvas. */
static void quad(iprop_mesh_triangle* out, uint32_t first, float* uvs, float x0, float x1) {
    static const float local[2][6] = {{0, 0, 1, 0, 1, 1}, {0, 0, 1, 1, 0, 1}};
    /* Global u per corner: 0 is x0 and 1 is x1; v is the local v. */
    static const int right[2][3] = {{0, 1, 1}, {0, 1, 0}};
    int t, c;
    for (t = 0; t < 2; ++t) {
        out[t].triangle_index = first + (uint32_t)t;
        for (c = 0; c < 6; ++c) out[t].local_uv[c] = local[t][c];
        for (c = 0; c < 3; ++c) {
            uvs[(first + (uint32_t)t) * 6 + (uint32_t)c * 2] = right[t][c] ? x1 : x0;
            uvs[(first + (uint32_t)t) * 6 + (uint32_t)c * 2 + 1] = local[t][c * 2 + 1];
        }
    }
}

/* The same quad as a fan of four triangles around its center: another
 * triangulation of the same mapping, as another level of detail has. */
static void fan(iprop_mesh_triangle* out, uint32_t first, float* uvs, float x0, float x1) {
    /* Local (u, v) of the corners, clockwise from the top-left, then the center. */
    static const float local[5][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}, {0.5f, 0.5f}};
    int t, c;
    for (t = 0; t < 4; ++t) {
        const int corner[3] = {t, (t + 1) % 4, 4};
        out[t].triangle_index = first + (uint32_t)t;
        for (c = 0; c < 3; ++c) {
            const float* uv = local[corner[c]];
            out[t].local_uv[c * 2] = uv[0];
            out[t].local_uv[c * 2 + 1] = uv[1];
            uvs[(first + (uint32_t)t) * 6 + (uint32_t)c * 2] = x0 + (x1 - x0) * uv[0];
            uvs[(first + (uint32_t)t) * 6 + (uint32_t)c * 2 + 1] = uv[1];
        }
    }
}

/* A mesh section with a capability this runtime does not know (spec format
 * §37) fails validation as a format error, as an unknown section does. The
 * fixture is uncompressed; its capability is the first field of section 12. */
static int unregistered(const char* path) {
    uint8_t* bytes; size_t length;
    uint32_t sections, s, patched = 0;
    char message[200];
    iprop_error_ex error;
    iprop_program* program = NULL;
    CHECK(read_fixture(path, &bytes, &length) == 0);
    CHECK((read_u32(bytes + 8) & 2) == 0);
    sections = read_u32(bytes + 12);
    for (s = 0; s < sections; ++s)
        if (read_u32(bytes + 20 + s * 12) == 12) {
            CHECK(read_u32(bytes + read_u32(bytes + 24 + s * 12)) == 1);
            write_u32(bytes + read_u32(bytes + 24 + s * 12), 2);
            patched = 1;
        }
    CHECK(patched);
    CHECK(iprop_error_ex_init(&error, sizeof(error)) == IPROP_EX_OK);
    error.message_buffer = message; error.message_capacity = sizeof(message);
    CHECK(iprop_program_load_ex(bytes, (uint64_t)length, &program, &error) == IPROP_EX_E_FORMAT && program == NULL);
    CHECK(error.reason == IPROP_REASON_INVALID_METADATA && error.stage == IPROP_STAGE_VALIDATE);
    CHECK(strstr(message, "unregistered mesh capability id 2") != NULL);
    free(bytes);
    return 0;
}

/* Runs generate_mesh and expects an argument error whose message holds `text`. */
static int refused(const iprop_program* program, const iprop_mesh_ex* mesh, const char* text) {
    char message[200];
    iprop_error_ex error;
    iprop_generate_options_ex options;
    iprop_result* kept = (iprop_result*)&message;
    CHECK(iprop_generate_options_ex_init(&options, sizeof(options)) == IPROP_EX_OK);
    CHECK(iprop_error_ex_init(&error, sizeof(error)) == IPROP_EX_OK);
    error.message_buffer = message; error.message_capacity = sizeof(message);
    CHECK(iprop_generate_mesh(program, &options, NULL, NULL, NULL, mesh, &kept, &error) == IPROP_EX_E_ARGUMENT);
    CHECK(kept == (iprop_result*)&message);
    CHECK(error.reason == IPROP_REASON_INVALID_ARGUMENT && error.stage == IPROP_STAGE_ARGUMENTS);
    if (strstr(message, text) == NULL) fprintf(stderr, "message: %s\n", message);
    CHECK(strstr(message, text) != NULL);
    return 0;
}

int main(int argc, char** argv) {
    static const uint8_t red[4] = {255, 0, 0, 255}, green[4] = {0, 255, 0, 255};
    static const uint8_t rough[4] = {0x40, 0x40, 0x40, 255}, smooth[4] = {255, 255, 255, 255};
    iprop_library_info_ex library;
    iprop_program *panel = NULL, *plain = NULL;
    iprop_result *result = NULL, *other = NULL;
    iprop_generate_options_ex options;
    iprop_generate_options legacy;
    iprop_mesh_contract_ex contract;
    iprop_mesh_region_info_ex region;
    iprop_mesh_draw_info_ex draw;
    iprop_mesh_ex mesh, fine;
    iprop_mesh_region regions[3], fine_regions[2];
    iprop_mesh_triangle left[2], right[2], twice[2], left_before[2], right_before[2], fine_left[4], fine_right[4];
    iprop_image_view_ex image, other_image;
    iprop_aux_image_view_ex map;
    uint32_t indices[12], indices_before[12], fine_indices[24], i, x, y;
    float uvs[24], uvs_before[24], fine_uvs[48];
    uint8_t kept_image[8 * 4 * 4], kept_map[8 * 4 * 4];
    char message[200];
    CHECK(argc == 3);
    CHECK(IPROP_CAP_MESH_REGIONS == (UINT64_C(1) << 24) && sizeof(iprop_mesh_triangle) == 28);
    CHECK(unregistered(argv[1]) == 0);
    CHECK(iprop_library_info_ex_init(&library, sizeof(library)) == IPROP_EX_OK);
    CHECK(iprop_library_query(&library) == IPROP_EX_OK && (library.capabilities & IPROP_CAP_MESH_REGIONS) != 0);
    CHECK(load(argv[1], &panel) == 0 && load(argv[2], &plain) == 0);

    /* The contract: regions and draws in source order, sizes zero when the
     * draw takes the image's. */
    CHECK(iprop_mesh_contract_ex_init(&contract, sizeof(contract)) == IPROP_EX_OK && contract.struct_size == sizeof(contract));
    CHECK(iprop_program_mesh_contract(plain, &contract, NULL) == IPROP_EX_OK);
    CHECK(contract.has_contract == 0 && contract.region_count == 0 && contract.draw_count == 0);
    CHECK(iprop_mesh_region_info_ex_init(&region, sizeof(region)) == IPROP_EX_OK);
    CHECK(iprop_program_mesh_region_get(plain, 0, &region, NULL) == IPROP_EX_E_ARGUMENT);
    CHECK(iprop_program_mesh_contract(panel, &contract, NULL) == IPROP_EX_OK);
    CHECK(contract.has_contract == 1 && contract.region_count == 2 && contract.draw_count == 2);
    CHECK(iprop_program_mesh_region_get(panel, 0, &region, NULL) == IPROP_EX_OK);
    CHECK(region.region_index == 0 && region.optional == 0 && same_name(region.name, "left"));
    CHECK(iprop_program_mesh_region_get(panel, 1, &region, NULL) == IPROP_EX_OK);
    CHECK(region.region_index == 1 && region.optional == 1 && same_name(region.name, "right"));
    CHECK(iprop_program_mesh_region_get(panel, 2, &region, NULL) == IPROP_EX_E_ARGUMENT);
    CHECK(iprop_mesh_draw_info_ex_init(&draw, sizeof(draw)) == IPROP_EX_OK);
    CHECK(iprop_program_mesh_draw_get(panel, 0, &draw, NULL) == IPROP_EX_OK);
    CHECK(draw.draw_index == 0 && draw.region_index == 0 && draw.width == 0 && draw.height == 0);
    CHECK(iprop_program_mesh_draw_get(panel, 1, &draw, NULL) == IPROP_EX_OK);
    CHECK(draw.draw_index == 1 && draw.region_index == 1 && draw.width == 2 && draw.height == 2);
    CHECK(iprop_program_mesh_draw_get(panel, 2, &draw, NULL) == IPROP_EX_E_ARGUMENT);
    draw.flags = 1;
    CHECK(iprop_program_mesh_draw_get(panel, 0, &draw, NULL) == IPROP_EX_E_ARGUMENT);
    CHECK(iprop_program_mesh_contract(NULL, &contract, NULL) == IPROP_EX_E_ARGUMENT);
    CHECK(iprop_program_mesh_contract(panel, NULL, NULL) == IPROP_EX_E_ARGUMENT);

    /* A mesh of two quads, the left half and the right half of the image. */
    for (i = 0; i < 12; ++i) indices[i] = i;
    quad(left, 0, uvs, 0.0f, 0.5f);
    quad(right, 2, uvs, 0.5f, 1.0f);
    regions[0].name.data = "left"; regions[0].name.byte_count = 4;
    regions[0].triangles = left; regions[0].triangle_count = 2;
    regions[1].name.data = "right"; regions[1].name.byte_count = 5;
    regions[1].triangles = right; regions[1].triangle_count = 2;
    CHECK(iprop_mesh_ex_init(&mesh, sizeof(mesh)) == IPROP_EX_OK);
    CHECK(mesh.struct_size == sizeof(mesh) && mesh.flags == 0 && mesh.indices == NULL && mesh.region_count == 0);
    mesh.indices = indices; mesh.index_count = 12; mesh.global_uvs = uvs;
    mesh.regions = regions; mesh.region_count = 2;
    memcpy(indices_before, indices, sizeof(indices));
    memcpy(uvs_before, uvs, sizeof(uvs));
    memcpy(left_before, left, sizeof(left));
    memcpy(right_before, right, sizeof(right));
    CHECK(iprop_generate_options_ex_init(&options, sizeof(options)) == IPROP_EX_OK);
    CHECK(iprop_generate_mesh(panel, &options, NULL, NULL, NULL, &mesh, &result, NULL) == IPROP_EX_OK);
    CHECK(iprop_image_view_ex_init(&image, sizeof(image)) == IPROP_EX_OK);
    CHECK(iprop_result_query_image(result, &image, NULL) == IPROP_EX_OK && image.width == 8 && image.height == 4);
    CHECK(iprop_aux_image_view_ex_init(&map, sizeof(map)) == IPROP_EX_OK);
    CHECK(iprop_result_aux_image_get(result, 0, &map, NULL) == IPROP_EX_OK && map.kind == IPROP_AUX_IMAGE_ROUGHNESS);
    for (y = 0; y < 4; ++y)
        for (x = 0; x < 8; ++x) {
            const uint8_t* pixel = image.pixels + (y * 8 + x) * 4;
            const uint8_t* value = map.pixels + (y * 8 + x) * 4;
            CHECK(memcmp(pixel, x < 4 ? red : green, 4) == 0);
            CHECK(memcmp(value, x < 4 ? rough : smooth, 4) == 0);
        }
    memcpy(kept_image, image.pixels, sizeof(kept_image));
    memcpy(kept_map, map.pixels, sizeof(kept_map));
    iprop_result_free(result);
    result = NULL;

    /* Another level of detail: each quad as a fan of four triangles over the
     * same UV chart, with other vertex numbers. It generates the same bytes,
     * so a host generates once and keeps the textures for every level whose
     * charts match. Repeating the first call returns the same bytes too. */
    for (i = 0; i < 24; ++i) fine_indices[i] = 1000 - i;
    fan(fine_left, 0, fine_uvs, 0.0f, 0.5f);
    fan(fine_right, 4, fine_uvs, 0.5f, 1.0f);
    fine_regions[0] = regions[0]; fine_regions[0].triangles = fine_left; fine_regions[0].triangle_count = 4;
    fine_regions[1] = regions[1]; fine_regions[1].triangles = fine_right; fine_regions[1].triangle_count = 4;
    CHECK(iprop_mesh_ex_init(&fine, sizeof(fine)) == IPROP_EX_OK);
    fine.indices = fine_indices; fine.index_count = 24; fine.global_uvs = fine_uvs;
    fine.regions = fine_regions; fine.region_count = 2;
    for (i = 0; i < 2; ++i) {
        CHECK(iprop_generate_mesh(panel, &options, NULL, NULL, NULL, i == 0 ? &fine : &mesh, &result, NULL) == IPROP_EX_OK);
        CHECK(iprop_result_query_image(result, &image, NULL) == IPROP_EX_OK);
        CHECK(image.byte_count == sizeof(kept_image) && memcmp(image.pixels, kept_image, sizeof(kept_image)) == 0);
        CHECK(iprop_result_aux_image_get(result, 0, &map, NULL) == IPROP_EX_OK);
        CHECK(memcmp(map.pixels, kept_map, sizeof(kept_map)) == 0);
        iprop_result_free(result);
        result = NULL;
    }

    /* The optional region may be left out: its half stays transparent. */
    mesh.region_count = 1;
    CHECK(iprop_generate_mesh(panel, &options, NULL, NULL, NULL, &mesh, &result, NULL) == IPROP_EX_OK);
    CHECK(iprop_result_query_image(result, &image, NULL) == IPROP_EX_OK);
    CHECK(memcmp(image.pixels, red, 4) == 0 && image.pixels[(1 * 8 + 6) * 4 + 3] == 0);
    iprop_result_free(result);
    result = NULL;
    mesh.region_count = 2;

    /* Without a mesh every entry generates as if no region were supplied,
     * so the required region fails as an argument; the legacy entry too. */
    CHECK(refused(panel, NULL, "mesh region 'left' is required but was not supplied") == 0);
    CHECK(iprop_generate_ex(panel, &options, NULL, &result, NULL) == IPROP_EX_E_ARGUMENT && result == NULL);
    memset(&legacy, 0, sizeof(legacy));
    CHECK(iprop_generate(panel, &legacy, &result, message, sizeof(message)) != IPROP_OK && result == NULL);
    CHECK(strstr(message, "required") != NULL);

    /* A program without a contract generates the same image with a NULL mesh
     * as through iprop_generate_ex, and refuses a mesh. */
    CHECK(iprop_generate_mesh(plain, &options, NULL, NULL, NULL, NULL, &result, NULL) == IPROP_EX_OK);
    CHECK(iprop_generate_ex(plain, &options, NULL, &other, NULL) == IPROP_EX_OK);
    CHECK(iprop_image_view_ex_init(&other_image, sizeof(other_image)) == IPROP_EX_OK);
    CHECK(iprop_result_query_image(result, &image, NULL) == IPROP_EX_OK);
    CHECK(iprop_result_query_image(other, &other_image, NULL) == IPROP_EX_OK);
    CHECK(image.width == other_image.width && image.byte_count == other_image.byte_count && image.byte_count > 0);
    CHECK(memcmp(image.pixels, other_image.pixels, (size_t)image.byte_count) == 0);
    iprop_result_free(other);
    iprop_result_free(result);
    result = NULL;
    CHECK(refused(plain, &mesh, "does not enable mesh_regions") == 0);

    /* Malformed meshes fail before any program code runs. */
    mesh.flags = 1;
    CHECK(refused(panel, &mesh, "mesh flags are unsupported") == 0);
    mesh.flags = 0;
    mesh.struct_size = 2;
    CHECK(refused(panel, &mesh, "mesh is smaller than four bytes") == 0);
    mesh.struct_size = sizeof(mesh);
    mesh.indices = NULL;
    CHECK(refused(panel, &mesh, "mesh indices or global_uvs is null") == 0);
    mesh.indices = indices;
    regions[1].triangles = NULL;
    CHECK(refused(panel, &mesh, "mesh region triangles is null") == 0);
    regions[1].triangles = right;
    regions[1].name.data = NULL;
    CHECK(refused(panel, &mesh, "mesh region name is null") == 0);
    regions[1].name.data = "right";
    mesh.index_count = 11;
    CHECK(refused(panel, &mesh, "multiple of 3") == 0);
    mesh.index_count = 12;
    uvs[3] = 1.5f;
    CHECK(refused(panel, &mesh, "UV") == 0);
    uvs[3] = 0.0f;
    right[0].triangle_index = 9;
    CHECK(refused(panel, &mesh, "triangle") == 0);
    right[0].triangle_index = 2;
    /* One name twice. Two regions may share a triangle, but two different
     * triangles must not cover one texel. */
    memcpy(twice, left, sizeof(twice));
    regions[2].name.data = "right"; regions[2].name.byte_count = 5;
    regions[2].triangles = twice; regions[2].triangle_count = 2;
    mesh.region_count = 3;
    CHECK(refused(panel, &mesh, "right") == 0);
    regions[1].triangles = twice;
    mesh.region_count = 2;
    CHECK(iprop_generate_mesh(panel, &options, NULL, NULL, NULL, &mesh, &result, NULL) == IPROP_EX_OK);
    iprop_result_free(result);
    result = NULL;
    regions[1].triangles = right;
    quad(right, 2, uvs, 0.0f, 0.5f);
    CHECK(refused(panel, &mesh, "cover the same atlas texel") == 0);
    quad(right, 2, uvs, 0.5f, 1.0f);
    /* An empty required region is missing. */
    regions[0].triangle_count = 0;
    CHECK(refused(panel, &mesh, "mesh region 'left' is required but has no triangles") == 0);
    regions[0].triangle_count = 2;
    /* No call above, accepted or refused, wrote to the host's buffers. */
    CHECK(memcmp(indices, indices_before, sizeof(indices)) == 0 && memcmp(uvs, uvs_before, sizeof(uvs)) == 0);
    CHECK(memcmp(left, left_before, sizeof(left)) == 0 && memcmp(right, right_before, sizeof(right)) == 0);
    CHECK(iprop_mesh_ex_init(NULL, sizeof(mesh)) == IPROP_EX_E_ARGUMENT);
    CHECK(iprop_mesh_ex_init(&mesh, 2) == IPROP_EX_E_ARGUMENT);

    iprop_program_free(panel);
    iprop_program_free(plain);
    return 0;
}
