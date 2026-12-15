/* SPDX-License-Identifier: GPL-3.0-or-later AND MIT
 * The Vulkan clear-screen code is from ounce-devkit's examples/vulkan-clear (MIT). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include <switch.h>

#define VK_USE_PLATFORM_VI_NN 1
#include <vulkan/vulkan.h>

#include "screen.h"

#define MAX_IMAGES 8

typedef struct {
    VkInstance instance;
    VkSurfaceKHR surface;
    VkPhysicalDevice physical_device;
    uint32_t queue_family;
    VkDevice device;
    VkQueue queue;
    VkSwapchainKHR swapchain;
    uint32_t image_count;
    VkImage images[MAX_IMAGES];
    VkCommandPool command_pool;
    VkCommandBuffer command_buffer;
    VkSemaphore acquired;
    VkSemaphore rendered;
    VkFence frame_done;
} Renderer;

static WtLog g_say;

#define check(call, what) do { VkResult check_r = (call); \
    if (check_r != VK_SUCCESS) { g_say("Screen: FAIL, %s returned %d", what, check_r); return 0; } } while (0)

static VKAPI_ATTR VkBool32 VKAPI_CALL vk_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT type, const VkDebugUtilsMessengerCallbackDataEXT *data, void *user) {
    (void)severity, (void)type, (void)user;
    g_say("  driver: %s", data->pMessage);
    return VK_FALSE;
}

static int create_instance(Renderer *r)
{
    const char *extensions[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_NN_VI_SURFACE_EXTENSION_NAME,
        VK_EXT_DEBUG_UTILS_EXTENSION_NAME,
    };
    const VkDebugUtilsMessengerCreateInfoEXT dbg = {
        .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = vk_message,
    };
    const VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "vulkan-clear",
        .apiVersion = VK_API_VERSION_1_3,
    };
    const VkInstanceCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
        .pNext = &dbg,
        .enabledExtensionCount = 3,
        .ppEnabledExtensionNames = extensions,
    };
    check(vkCreateInstance(&info, NULL, &r->instance), "vkCreateInstance");

    const VkViSurfaceCreateInfoNN surface = {
        .sType = VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN,
        .window = nwindowGetDefault(),
    };
    check(vkCreateViSurfaceNN(r->instance, &surface, NULL, &r->surface),
          "vkCreateViSurfaceNN");
    return 1;
}

static int create_device(Renderer *r)
{
    uint32_t count = 1;
    VkResult found = vkEnumeratePhysicalDevices(r->instance, &count, &r->physical_device);
    if ((found != VK_SUCCESS && found != VK_INCOMPLETE) || !count) {
        g_say("Screen: FAIL, no GPU (%d)", found);
        return 0;
    }
    VkPhysicalDeviceProperties p;
    VkPhysicalDeviceFeatures f;
    VkPhysicalDeviceMemoryProperties m;
    vkGetPhysicalDeviceProperties(r->physical_device, &p);
    vkGetPhysicalDeviceFeatures(r->physical_device, &f);
    vkGetPhysicalDeviceMemoryProperties(r->physical_device, &m);
    g_say("Vulkan: %s, %u.%u (need 1.3: %s)", p.deviceName, VK_API_VERSION_MAJOR(p.apiVersion),
          VK_API_VERSION_MINOR(p.apiVersion), p.apiVersion >= VK_API_VERSION_1_3 ? "PASS" : "FAIL");
    g_say("  tessellation %u, ASTC %u, BC %u", f.tessellationShader, f.textureCompressionASTC_LDR, f.textureCompressionBC);
    for (uint32_t i = 0; i < m.memoryHeapCount; i++)
        g_say("  GPU heap %u: %llu MiB", i, (unsigned long long)(m.memoryHeaps[i].size >> 20));
    r->queue_family = 0;

    const float priority = 1.0f;
    const VkDeviceQueueCreateInfo queue = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = r->queue_family,
        .queueCount = 1,
        .pQueuePriorities = &priority,
    };
    const char *extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    const VkDeviceCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue,
        .enabledExtensionCount = 1,
        .ppEnabledExtensionNames = extensions,
    };
    check(vkCreateDevice(r->physical_device, &info, NULL, &r->device),
          "vkCreateDevice");
    vkGetDeviceQueue(r->device, r->queue_family, 0, &r->queue);
    return 1;
}

static int create_swapchain(Renderer *r)
{
    VkSurfaceCapabilitiesKHR caps;
    check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(r->physical_device,
                                                    r->surface, &caps),
          "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");

    uint32_t format_count = 1;
    VkSurfaceFormatKHR format;
    vkGetPhysicalDeviceSurfaceFormatsKHR(r->physical_device, r->surface,
                                         &format_count, &format);

    const VkSwapchainCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = r->surface,
        .minImageCount = caps.minImageCount,
        .imageFormat = format.format,
        .imageColorSpace = format.colorSpace,
        .imageExtent = caps.currentExtent,
        .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode = VK_PRESENT_MODE_FIFO_KHR,
        .clipped = VK_TRUE,
    };
    check(vkCreateSwapchainKHR(r->device, &info, NULL, &r->swapchain),
          "vkCreateSwapchainKHR");

    r->image_count = MAX_IMAGES;
    check(vkGetSwapchainImagesKHR(r->device, r->swapchain, &r->image_count,
                                  r->images),
          "vkGetSwapchainImagesKHR");
    g_say("Swapchain: %ux%u, %u images", caps.currentExtent.width,
          caps.currentExtent.height, r->image_count);
    return 1;
}

static int create_frame_objects(Renderer *r)
{
    const VkCommandPoolCreateInfo pool = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = r->queue_family,
    };
    check(vkCreateCommandPool(r->device, &pool, NULL, &r->command_pool),
          "vkCreateCommandPool");

    const VkCommandBufferAllocateInfo buffer = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = r->command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    check(vkAllocateCommandBuffers(r->device, &buffer, &r->command_buffer),
          "vkAllocateCommandBuffers");

    const VkSemaphoreCreateInfo semaphore = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
    };
    check(vkCreateSemaphore(r->device, &semaphore, NULL, &r->acquired),
          "vkCreateSemaphore");
    check(vkCreateSemaphore(r->device, &semaphore, NULL, &r->rendered),
          "vkCreateSemaphore");

    const VkFenceCreateInfo fence = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };
    check(vkCreateFence(r->device, &fence, NULL, &r->frame_done),
          "vkCreateFence");
    return 1;
}

// Records a layout change of IMAGE from OLD_LAYOUT to NEW_LAYOUT.
static void transition(VkCommandBuffer cmd, VkImage image,
                       VkImageLayout old_layout, VkImageLayout new_layout,
                       VkAccessFlags src_access, VkAccessFlags dst_access)
{
    const VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = src_access,
        .dstAccessMask = dst_access,
        .oldLayout = old_layout,
        .newLayout = new_layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL,
                         1, &barrier);
}

static int draw_frame(Renderer *r, int ok)
{
    check(vkWaitForFences(r->device, 1, &r->frame_done, VK_TRUE, UINT64_MAX),
          "vkWaitForFences");
    vkResetFences(r->device, 1, &r->frame_done);

    uint32_t index;
    VkResult result = vkAcquireNextImageKHR(r->device, r->swapchain,
                                            UINT64_MAX, r->acquired,
                                            VK_NULL_HANDLE, &index);
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
        check(result, "vkAcquireNextImageKHR");

    const VkClearColorValue color = {{ok ? 0.0f : 0.6f, ok ? 0.5f : 0.0f, 0.0f, 1.0f}};
    const VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    VkCommandBuffer cmd = r->command_buffer;
    const VkCommandBufferBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vkResetCommandBuffer(cmd, 0);
    vkBeginCommandBuffer(cmd, &begin);
    transition(cmd, r->images[index], VK_IMAGE_LAYOUT_UNDEFINED,
               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
               VK_ACCESS_TRANSFER_WRITE_BIT);
    vkCmdClearColorImage(cmd, r->images[index],
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1,
                         &range);
    transition(cmd, r->images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
               VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_WRITE_BIT,
               0);
    check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");

    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    const VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &r->acquired,
        .pWaitDstStageMask = &wait_stage,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
        .signalSemaphoreCount = 1,
        .pSignalSemaphores = &r->rendered,
    };
    check(vkQueueSubmit(r->queue, 1, &submit, r->frame_done), "vkQueueSubmit");

    const VkPresentInfoKHR present = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &r->rendered,
        .swapchainCount = 1,
        .pSwapchains = &r->swapchain,
        .pImageIndices = &index,
    };
    result = vkQueuePresentKHR(r->queue, &present);
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
        check(result, "vkQueuePresentKHR");
    return 1;
}

static void destroy(Renderer *r)
{
    vkDeviceWaitIdle(r->device);
    vkDestroyFence(r->device, r->frame_done, NULL);
    vkDestroySemaphore(r->device, r->rendered, NULL);
    vkDestroySemaphore(r->device, r->acquired, NULL);
    vkDestroyCommandPool(r->device, r->command_pool, NULL);
    vkDestroySwapchainKHR(r->device, r->swapchain, NULL);
    vkDestroyDevice(r->device, NULL);
    vkDestroySurfaceKHR(r->instance, r->surface, NULL);
    vkDestroyInstance(r->instance, NULL);
}

void wt_screen_test(WtLog say, int ok_so_far) {
    g_say = say;
    setenv("MESA_LOG_LEVEL", "debug", 1);
    if (freopen(WT_ROOT "/vulkan-log.txt", "w", stderr)) setvbuf(stderr, NULL, _IONBF, 0);

    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);

    static Renderer r;
    if (!create_instance(&r) || !create_device(&r) || !create_swapchain(&r) || !create_frame_objects(&r)) {
        say("Done (with a failure). Report: " WT_ROOT "/probe-report.txt");
        return;         /* nothing on screen to wait on: back to hbmenu */
    }
    for (uint32_t frame = 0; appletMainLoop(); frame++) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        if (!draw_frame(&r, ok_so_far)) break;
        if (frame == 60) say("Screen: PASS, 60 frames shown. Press + to exit.");
    }
    destroy(&r);
    say("Done.");
}
