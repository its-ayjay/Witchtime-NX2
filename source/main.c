/* SPDX-License-Identifier: GPL-3.0-or-later
 * Witch Time Switch 2 probe: step 1 of the port. Checks the dump, then what the port needs from the console. */
#include <malloc.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <switch.h>
#include <kaihen.h>

#include "dump.h"
#include "screen.h"

#define GUEST_BASE 0x7100000000ULL   /* Witch Time runtime/hostrt.h */
#define SDK_BASE   0x7500000000ULL   /* Witch Time runtime/sdklift.h */

static FILE *g_report;

static void say(const char *fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (g_report) {          /* on the card at once: a later test may crash */
        fprintf(g_report, "%s\n", line);
        fflush(g_report);
        fsync(fileno(g_report));
        fsdevCommitDevice("sdmc");
    }
}

/* ---- memory and addresses */

static u64 info(u32 id) {
    u64 v = 0;
    svcGetInfo(&v, id, CUR_PROCESS_HANDLE, 0);
    return v;
}

static int is_free(u64 addr, u64 size) {
    for (u64 at = addr; at < addr + size;) {
        MemoryInfo mi;
        u32 page;
        if (R_FAILED(svcQueryMemory(&mi, &page, at)) || mi.type != MemType_Unmapped) return 0;
        at = mi.addr + mi.size;
    }
    return 1;
}

static void memory_report(u64 main_span, u64 sdk_span) {
    say("Memory: %llu MiB total, %llu MiB in use (hbloader's heap included)",
        (unsigned long long)(info(InfoType_TotalMemorySize) >> 20),
        (unsigned long long)(info(InfoType_UsedMemorySize) >> 20));
    say("  alias region %010llx + %llx, heap region %010llx + %llx",
        (unsigned long long)info(InfoType_AliasRegionAddress), (unsigned long long)info(InfoType_AliasRegionSize),
        (unsigned long long)info(InfoType_HeapRegionAddress), (unsigned long long)info(InfoType_HeapRegionSize));
    say("  main: %llu MiB at %010llx is %s", (unsigned long long)(main_span >> 20), GUEST_BASE,
        is_free(GUEST_BASE, main_span) ? "free" : "TAKEN");
    say("  sdk:  %llu MiB at %010llx is %s", (unsigned long long)(sdk_span >> 20), SDK_BASE,
        is_free(SDK_BASE, sdk_span) ? "free" : "TAKEN");
}

/* ---- code mapping: an image of the game's size, code in its first page, data in its last */

typedef struct { void *src; u64 dst, size; int mapped; } Image;

static int map_test(const char *name, u64 addr, u64 size, Image *im) {
    static const u32 code[] = {0x52800540, 0xd65f03c0};     /* mov w0, #42; ret */
    im->dst = addr;
    im->size = size;
    im->mapped = 0;
    im->src = memalign(0x1000, size);
    if (!im->src) {
        say("Map %s: FAIL, no %llu MiB of heap", name, (unsigned long long)(size >> 20));
        return 0;
    }
    memset(im->src, 0, size);
    memcpy(im->src, code, sizeof code);
    armDCacheFlush(im->src, size);

    const KaihenJitImageRange ranges[] = {
        {0, 0x1000, Perm_Rx, 0},
        {size - 0x1000, 0x1000, Perm_Rw, 0},
    };
    virtmemLock();
    Result rc = kaihenMapJitImage((void *)addr, im->src, size, ranges, 2);
    virtmemUnlock();
    if (R_FAILED(rc)) {
        say("Map %s at %010llx: FAIL 0x%x", name, (unsigned long long)addr, rc);
        free(im->src);
        return 0;
    }
    im->mapped = 1;
    armICacheInvalidate((void *)addr, 0x1000);
    say("Map %s at %010llx: mapped, calling it...", name, (unsigned long long)addr);
    int got = ((int (*)(void))addr)();
    volatile u64 *data = (volatile u64 *)(addr + size - 0x1000);
    *data = 0x1234;
    int ok = got == 42 && *data == 0x1234;
    say("Map %s: %s (code returned %d)", name, ok ? "PASS" : "FAIL", got);
    return ok;
}

static void unmap(Image *im) {
    if (!im->mapped) return;
    if (R_SUCCEEDED(kaihenUnmapJitImage((void *)im->dst, im->src, im->size))) free(im->src);
    else say("warning: unmap at %010llx failed; close the app fully", (unsigned long long)im->dst);
}

/* No text console: it registers with the display service, and the Vulkan driver then cannot (seen in 0.2).
 * Everything goes to the report; the screen turns green or red at the end. */
int main(void) {
    mkdir("sdmc:/switch", 0777);
    mkdir(WT_ROOT, 0777);
    mkdir(WT_DUMP, 0777);
    g_report = fopen(WT_ROOT "/probe-report.txt", "w");

    say("Witch Time Switch 2 probe 0.3 (does not run the game yet)");
    if (appletGetAppletType() != AppletType_Application)
        say("WARNING: applet mode. Open hbmenu by holding R while starting a game.");

    WtDump dump = wt_dump_check(WT_DUMP, say);
    int program1 = wt_program1_check(WT_DUMP, say);
    /* without a readable dump, test with sizes of the right order */
    u64 main_span = dump.main_span ? dump.main_span : 64ULL << 20;
    u64 sdk_span = dump.sdk_span ? dump.sdk_span : 16ULL << 20;

    say("Heap given to this app: %llu MiB", (unsigned long long)(envGetHeapOverrideSize() >> 20));
    memory_report(main_span, sdk_span);

    /* both images stay mapped while the GPU runs, as in the game */
    Image main_im = {0}, sdk_im = {0};
    int mapped = map_test("main", GUEST_BASE, main_span, &main_im);
    mapped &= map_test("sdk", SDK_BASE, sdk_span, &sdk_im);
    wt_screen_test(say, dump.ok && program1 && mapped);
    unmap(&sdk_im);
    unmap(&main_im);

    if (g_report) fclose(g_report);
    return 0;
}
