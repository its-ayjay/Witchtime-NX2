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
#include <vulkan/vulkan.h>

#include "dump.h"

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
    printf("%s\n", line);
    consoleUpdate(NULL);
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

/* ---- Vulkan */

static VKAPI_ATTR VkBool32 VKAPI_CALL vk_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT type, const VkDebugUtilsMessengerCallbackDataEXT *data, void *user) {
    (void)severity, (void)type, (void)user;
    say("  driver: %s", data->pMessage);
    return VK_FALSE;
}

static void vulkan_report(void) {
    setenv("MESA_LOG_LEVEL", "debug", 1);
    if (freopen(WT_ROOT "/vulkan-log.txt", "w", stderr)) setvbuf(stderr, NULL, _IONBF, 0);
    VkDebugUtilsMessengerCreateInfoEXT dbg = {
        .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT,
        .pfnUserCallback = vk_message,
    };
    static const char *const extensions[] = {VK_EXT_DEBUG_UTILS_EXTENSION_NAME};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
                               .pNext = &dbg, .enabledExtensionCount = 1, .ppEnabledExtensionNames = extensions};
    VkInstance inst;
    VkResult r = vkCreateInstance(&ci, NULL, &inst);
    if (r != VK_SUCCESS) { say("Vulkan: FAIL, vkCreateInstance %d", r); return; }
    PFN_vkCreateDebugUtilsMessengerEXT make =
        (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(inst, "vkCreateDebugUtilsMessengerEXT");
    PFN_vkDestroyDebugUtilsMessengerEXT drop =
        (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(inst, "vkDestroyDebugUtilsMessengerEXT");
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    if (make) make(inst, &dbg, NULL, &messenger);
    uint32_t n = 1;
    VkPhysicalDevice dev;
    r = vkEnumeratePhysicalDevices(inst, &n, &dev);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || !n) {
        say("Vulkan: FAIL, no device (%d)", r);
    } else {
        VkPhysicalDeviceProperties p;
        VkPhysicalDeviceFeatures f;
        VkPhysicalDeviceMemoryProperties m;
        vkGetPhysicalDeviceProperties(dev, &p);
        vkGetPhysicalDeviceFeatures(dev, &f);
        vkGetPhysicalDeviceMemoryProperties(dev, &m);
        say("Vulkan: %s, %u.%u (need 1.3: %s)", p.deviceName, VK_API_VERSION_MAJOR(p.apiVersion),
            VK_API_VERSION_MINOR(p.apiVersion), p.apiVersion >= VK_API_VERSION_1_3 ? "PASS" : "FAIL");
        say("  tessellation %u, ASTC %u, BC %u", f.tessellationShader, f.textureCompressionASTC_LDR, f.textureCompressionBC);
        for (uint32_t i = 0; i < m.memoryHeapCount; i++)
            say("  GPU heap %u: %llu MiB", i, (unsigned long long)(m.memoryHeaps[i].size >> 20));
    }
    if (messenger && drop) drop(inst, messenger, NULL);
    vkDestroyInstance(inst, NULL);
}

/* ---- write fault and resume (the runtime's fallback for tracking GPU memory writes) */

extern void wt_probe_store(u64 *p, u64 v);
extern void wt_resume(ThreadExceptionDump *ctx) __attribute__((noreturn));

_Static_assert(offsetof(ThreadExceptionDump, cpu_gprs) == 16 && offsetof(ThreadExceptionDump, sp) == 264 &&
               offsetof(ThreadExceptionDump, pc) == 272, "offsets used by fault.s");

alignas(16) u8 __nx_exception_stack[0x8000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
u32 __nx_exception_ignoredebug = 1;

static u64 *g_page;
static volatile int g_faults;

void __libnx_exception_handler(ThreadExceptionDump *ctx) {
    say("  handler reached: error 0x%x pc %llx (expected %llx) address %llx (expected %llx)", ctx->error_desc,
        (unsigned long long)ctx->pc.x, (unsigned long long)wt_probe_store,
        (unsigned long long)ctx->far.x, (unsigned long long)g_page);
    if (ctx->pc.x == (u64)wt_probe_store && ctx->far.x == (u64)g_page && !g_faults) {
        g_faults = 1;
        Result rc = svcSetMemoryPermission(g_page, 0x1000, Perm_Rw);
        say("  unprotect: 0x%x, resuming", rc);
        if (R_SUCCEEDED(rc)) wt_resume(ctx);
    }
    say("CRASH: not recoverable");
    svcExitProcess();
}

static void fault_test(void) {
    g_page = memalign(0x1000, 0x1000);
    if (!g_page) { say("Fault test: FAIL, no memory"); return; }
    *g_page = 0;
    Result rc = svcSetMemoryPermission(g_page, 0x1000, Perm_R);
    if (R_FAILED(rc)) { say("Fault test: FAIL, cannot protect heap 0x%x", rc); free(g_page); return; }
    say("Fault test: writing to a read-only page (if the app closes here, the test failed)...");
    wt_probe_store(g_page, 0x5a);
    say("Fault test: %s", g_faults == 1 && *g_page == 0x5a ? "PASS" : "FAIL");
    free(g_page);
}

int main(void) {
    consoleInit(NULL);
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);

    mkdir("sdmc:/switch", 0777);
    mkdir(WT_ROOT, 0777);
    mkdir(WT_DUMP, 0777);
    g_report = fopen(WT_ROOT "/probe-report.txt", "w");

    say("Witch Time Switch 2 probe 0.2 (does not run the game yet)");
    if (appletGetAppletType() != AppletType_Application)
        say("WARNING: applet mode. Open hbmenu by holding R while starting a game.");

    WtDump dump = wt_dump_check(WT_DUMP, say);
    /* without a readable dump, test with sizes of the right order */
    u64 main_span = dump.main_span ? dump.main_span : 64ULL << 20;
    u64 sdk_span = dump.sdk_span ? dump.sdk_span : 16ULL << 20;

    say("Heap given to this app: %llu MiB", (unsigned long long)(envGetHeapOverrideSize() >> 20));
    memory_report(main_span, sdk_span);
    vulkan_report();

    wt_program1_check(WT_DUMP, say);

    Image main_im = {0}, sdk_im = {0};
    map_test("main", GUEST_BASE, main_span, &main_im);
    map_test("sdk", SDK_BASE, sdk_span, &sdk_im);
    unmap(&sdk_im);
    unmap(&main_im);

    fault_test();           /* last: the one most likely to crash */

    say("Done. Report: " WT_ROOT "/probe-report.txt   Press + to exit.");
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(NULL);
    }
    if (g_report) fclose(g_report);
    consoleExit(NULL);
    return 0;
}
