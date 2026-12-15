/* SPDX-License-Identifier: GPL-3.0-or-later
 * Looks for an extracted Bayonetta 3 dump. Reads only, never writes. Plain C library, so it also runs on a PC. */
#include "dump.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

/* main of update 1.2.0, as Witch Time's tools/wtbuild/src/setup.rs expects */
static const uint8_t MAIN_BUILD_ID[20] = {0xb4, 0x7c, 0xc7, 0x9b, 0x88, 0xb7, 0x09, 0x1e, 0xa5, 0x14,
                                          0xb2, 0xb7, 0x25, 0xc5, 0x0a, 0xe0, 0x1c, 0x6f, 0x00, 0xdf};

static uint32_t le32(const uint8_t *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int read_header(const char *dir, const char *name, uint8_t *h, size_t n) {
    char path[512];
    snprintf(path, sizeof path, "%s/exefs/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t got = fread(h, 1, n, f);
    fclose(f);
    return got == n;
}

/* NSO header: .data's memory offset at 0x34, its size at 0x38, the bss size at 0x3c, the build ID at 0x40 */
static uint64_t nso_span(const uint8_t *h) {
    uint64_t end = (uint64_t)le32(h + 0x34) + le32(h + 0x38) + le32(h + 0x3c);
    return (end + 0xfff) & ~(uint64_t)0xfff;
}

static int has_suffix(const char *s, const char *suffix) {
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && !strcasecmp(s + a - b, suffix);
}

WtDump wt_dump_check(const char *dir, WtLog log) {
    WtDump r = {0, 0, 0};
    int missing = 0;
    static const char *const names[] = {"main", "sdk", "subsdk0", "rtld", "main.npdm"};

    log("Dump folder: %s", dir);
    for (int i = 0; i < 5; i++) {
        uint8_t h[0x60];
        const char *magic = i == 4 ? "META" : "NSO0";
        if (!read_header(dir, names[i], h, sizeof h)) {
            log("  MISSING  exefs/%s", names[i]);
            missing++;
            continue;
        }
        if (memcmp(h, magic, 4)) {
            log("  BAD      exefs/%s is not a %s file (still encrypted or packed?)", names[i], magic);
            missing++;
            continue;
        }
        log("  ok       exefs/%s", names[i]);
        if (i == 0) {
            r.main_span = nso_span(h);
            if (memcmp(h + 0x40, MAIN_BUILD_ID, sizeof MAIN_BUILD_ID)) {
                log("  WRONG    main is not update 1.2.0 (build ID %02x%02x%02x%02x..., need b47cc79b...)",
                    h[0x40], h[0x41], h[0x42], h[0x43]);
                missing++;
            }
        }
        if (i == 1) r.sdk_span = nso_span(h);
    }

    char path[512];
    snprintf(path, sizeof path, "%s/romfs", dir);
    int pkz = 0, movie = 0;
    DIR *d = opendir(path);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            if (has_suffix(e->d_name, ".pkz")) pkz++;
            if (!strcasecmp(e->d_name, "movie")) movie = 1;
        }
        closedir(d);
    }
    log("  romfs: %d .pkz archives, movie folder %s", pkz, movie ? "present" : "missing");
    if (!pkz || !movie) missing++;

    if (missing && (d = opendir(dir))) {
        struct dirent *e;
        while ((e = readdir(d)))
            if (has_suffix(e->d_name, ".nsp") || has_suffix(e->d_name, ".xci")) {
                log("  note: %s must be extracted first; this needs exefs/ and romfs/ folders", e->d_name);
            }
        closedir(d);
    }
    r.ok = !missing;
    log("Dump: %s", r.ok ? "PASS" : "FAIL");
    return r;
}
