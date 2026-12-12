/*
 * The C-API conformance: fixtures assembled or compiled to .iprop at build
 * time, loaded and generated here through iprop.h only, and compared
 * against pinned pixels and structured outputs.
 *
 * Usage: capi_conformance <iprop-dir>
 */

#include "test_support.h"

int failures = 0;

int main(int argc, char** argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: capi_conformance <iprop-dir>\n");
        return 2;
    }
    check_generation(argv[1]);

    if (failures != 0) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("capi conformance: PASS\n");
    return 0;
}
