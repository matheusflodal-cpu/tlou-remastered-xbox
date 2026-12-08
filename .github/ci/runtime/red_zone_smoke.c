/* Synthetic test for the original TLOU red-zone table reader and patcher.
 * No game bytes, no executable memory, no game files required. */
#include "red_zone.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
static void put32(unsigned char *p, uint32_t x) {
    for (unsigned i = 0; i < 4; ++i) p[i] = (unsigned char)(x >> (8 * i));
}
static void put64(unsigned char *p, uint64_t x) {
    put32(p, (uint32_t)x); put32(p + 4, (uint32_t)(x >> 32));
}
static void release_table(RedZoneTable *t) {
    free(t->rz_applied); free(t->rz); free(t);
}
int main(void) {
    const char *path = "synthetic-red-zone-test.bin";
    unsigned char header[56] = {0}, section[113] = {0};
    const unsigned char sha_abc[32] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
    };
    memcpy(header, "G3RZTAB1", 8); put64(header + 8, 3);
    memcpy(header + 16, sha_abc, 32); put64(header + 48, sizeof section);
    memcpy(section, "G3RZONE1", 8); put64(section + 8, 16);
    put32(section + 16, 1); put32(section + 20, 1);
    put32(section + 24, 32); put32(section + 28, 1);
    section[80] = 0x90; /* stub is copied but never executed */
    unsigned char *g = section + 81;
    put64(g, 1); put32(g + 8, 0); put32(g + 12, 1);
    g[16] = 1; g[18] = 1;
    put64(g + 20, 1); g[28] = 1; g[30] = 'b'; g[31] = 'x';
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    CHECK(fwrite(header, 1, sizeof header, f) == sizeof header);
    CHECK(fwrite(section, 1, sizeof section, f) == sizeof section);
    CHECK(fclose(f) == 0);
    RedZoneTable *t = red_zone_load(path);
    CHECK(t != NULL);
    unsigned char image[32] = {'a','b','c'};
    CHECK(red_zone_matches(t, image, 3));
    CHECK(!red_zone_matches(t, image, 2));
    CHECK(red_zone_code_size(t) == 1);
    RedZoneReport report = red_zone_apply(t, image, image + 15);
    CHECK(report.skipped == 1 && image[1] == 'b');
    report = red_zone_apply(t, image, image + 16);
    CHECK(report.groups == 1 && report.protected_instructions == 1 && report.skipped == 0);
    CHECK(image[1] == 'x' && image[16] == 0x90);
    uint64_t site = 0;
    CHECK(red_zone_site_of_stub(t, (uintptr_t)(image + 16), &site) && site == 1);
    CHECK(!red_zone_matches(t, image, 3));
    report = red_zone_apply(t, image, image + 16);
    CHECK(report.groups == 0 && report.skipped == 1);
    release_table(t);
    /* An extra byte must be rejected. */
    f = fopen(path, "ab");
    CHECK(f != NULL);
    CHECK(fputc(0, f) != EOF);
    CHECK(fclose(f) == 0);
    CHECK(red_zone_load(path) == NULL);
    CHECK(remove(path) == 0);
    puts("PASS: original TLOU red-zone table validation, SHA-256, patch and rejection");
    return 0;
}
