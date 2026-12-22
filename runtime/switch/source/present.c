// SPDX-License-Identifier: MIT
// Adapted from ounce-devkit examples/vulkan-clear at
// 5e957599bd498643d82e5470aec80da67a12685d.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <switch.h>

#define VK_USE_PLATFORM_VI_NN 1
#include <vulkan/vulkan.h>

#define MAX_IMAGES 8
#define FRAME_LIMIT 300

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

static FILE *g_log;

static void log_bytes(const char *text, size_t length)
{
    if (!g_log)
        return;
    (void)fwrite(text, 1, length, g_log);
    (void)fflush(g_log);
    (void)fsync(fileno(g_log));
}

static void open_log(const char *path)
{
    g_log = fopen(path, "a");
    if (!g_log)
        return;
    (void)setvbuf(g_log, NULL, _IONBF, 0);
}

static void put_text(const char *text, size_t length)
{
    const char *start = text;
    while (length != 0) {
        ssize_t written = write(1, text, length);
        if (written <= 0)
            return;
        text += written;
        length -= (size_t)written;
    }
    log_bytes(start, (size_t)(text - start));
}

#if !defined(VKDIAG) && !defined(RUNTIME_EMBEDDED)
static void put_u32(uint32_t value)
{
    char digits[10];
    size_t length = 0;
    do {
        digits[length++] = (char)('0' + value % 10);
        value /= 10;
    } while (value != 0);
    while (length != 0)
        put_text(&digits[--length], 1);
}
#endif

static void fail(const char *stage, VkResult result)
{
#ifdef VKDIAG
    static const char prefix[] = "VK_FAIL ";
#else
    static const char prefix[] = "PRESENT_FAIL ";
#endif
    static const char hex[] = "0123456789abcdef";
    char value[8];
    uint32_t bits = (uint32_t)result;

    put_text(prefix, sizeof(prefix) - 1);
    put_text(stage, __builtin_strlen(stage));
    put_text(" 0x", 3);
    for (int i = 7; i >= 0; --i)
        value[7 - i] = hex[(bits >> (i * 4)) & 0xf];
    put_text(value, sizeof(value));
    put_text("\n", 1);
    exit(1);
}

#ifdef VKDIAG
static void diag_mark(const char *mark)
{
    put_text(mark, __builtin_strlen(mark));
    put_text("\n", 1);
}
#else
static void diag_mark(const char *mark)
{
    (void)mark;
}
#endif

static void check(VkResult result, const char *stage)
{
    if (result != VK_SUCCESS)
        fail(stage, result);
}

#if !defined(VKDIAG) && !defined(RUNTIME_EMBEDDED)
static void ok_frame(uint32_t frame)
{
    static const char prefix[] = "PRESENT_OK frame=";
    put_text(prefix, sizeof(prefix) - 1);
    put_u32(frame);
    put_text("\n", 1);
}
#endif

static void create_instance(Renderer *r)
{
    const char *extensions[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_NN_VI_SURFACE_EXTENSION_NAME,
    };
    const VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "me1-sw2-present",
        .apiVersion = VK_API_VERSION_1_3,
    };
    const VkInstanceCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
        .enabledExtensionCount = 2,
        .ppEnabledExtensionNames = extensions,
    };
    check(vkCreateInstance(&info, NULL, &r->instance), "instance");

    const VkViSurfaceCreateInfoNN surface = {
        .sType = VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN,
        .window = nwindowGetDefault(),
    };
    check(vkCreateViSurfaceNN(r->instance, &surface, NULL, &r->surface),
          "surface");
    diag_mark("VK_INSTANCE_OK");
}

static void create_device(Renderer *r)
{
    uint32_t count = 0;
    check(vkEnumeratePhysicalDevices(r->instance, &count, NULL), "physical");
    if (count == 0)
        fail("physical", VK_ERROR_INITIALIZATION_FAILED);
    if (count > 1)
        count = 1;
    check(vkEnumeratePhysicalDevices(r->instance, &count, &r->physical_device),
          "physical");

    uint32_t family_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(r->physical_device,
                                             &family_count, NULL);
    VkQueueFamilyProperties families[16];
    if (family_count > 16)
        family_count = 16;
    vkGetPhysicalDeviceQueueFamilyProperties(r->physical_device,
                                             &family_count, families);
    r->queue_family = UINT32_MAX;
    for (uint32_t i = 0; i < family_count; ++i) {
        VkBool32 present = VK_FALSE;
        check(vkGetPhysicalDeviceSurfaceSupportKHR(r->physical_device, i,
                                                   r->surface, &present),
              "queue");
        if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
            r->queue_family = i;
            break;
        }
    }
    if (r->queue_family == UINT32_MAX)
        fail("queue", VK_ERROR_INITIALIZATION_FAILED);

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
          "device");
    vkGetDeviceQueue(r->device, r->queue_family, 0, &r->queue);
    diag_mark("VK_DEVICE_OK");
}

static void create_swapchain(Renderer *r)
{
    VkSurfaceCapabilitiesKHR caps;
    check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(r->physical_device,
                                                    r->surface, &caps),
          "capabilities");

    uint32_t format_count = 0;
    check(vkGetPhysicalDeviceSurfaceFormatsKHR(r->physical_device, r->surface,
                                               &format_count, NULL),
          "formats");
    if (format_count == 0)
        fail("image", VK_ERROR_FORMAT_NOT_SUPPORTED);
    VkSurfaceFormatKHR formats[16];
    if (format_count > 16)
        format_count = 16;
    check(vkGetPhysicalDeviceSurfaceFormatsKHR(r->physical_device, r->surface,
                                               &format_count, formats),
          "formats");
    VkSurfaceFormatKHR format = formats[0];
    for (uint32_t i = 0; i < format_count; ++i) {
        if (formats[i].format == VK_FORMAT_R8G8B8A8_UNORM &&
            formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            format = formats[i];
            break;
        }
    }

    VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if ((caps.supportedUsageFlags & usage) != usage)
        fail("image", VK_ERROR_FORMAT_NOT_SUPPORTED);
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {
        uint32_t width = 1280, height = 720;
        check(nwindowGetDimensions(nwindowGetDefault(), &width, &height),
              "extent");
        extent.width = width;
        extent.height = height;
    }
    uint32_t image_count = 3;
    if (image_count < caps.minImageCount)
        image_count = caps.minImageCount;
    if (caps.maxImageCount != 0 && image_count > caps.maxImageCount)
        image_count = caps.maxImageCount;

    uint32_t mode_count = 0;
    check(vkGetPhysicalDeviceSurfacePresentModesKHR(r->physical_device,
                                                     r->surface, &mode_count,
                                                     NULL),
          "present-mode");
    VkPresentModeKHR modes[16];
    if (mode_count > 16)
        mode_count = 16;
    check(vkGetPhysicalDeviceSurfacePresentModesKHR(r->physical_device,
                                                     r->surface, &mode_count,
                                                     modes),
          "present-mode");
    VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR;
    for (uint32_t i = 0; i < mode_count; ++i)
        if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR)
            present_mode = VK_PRESENT_MODE_MAILBOX_KHR;

    VkSurfaceTransformFlagBitsKHR transform = caps.currentTransform;
    if (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
        transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(caps.supportedCompositeAlpha & alpha))
        alpha = (VkCompositeAlphaFlagBitsKHR)(caps.supportedCompositeAlpha &
                                              -caps.supportedCompositeAlpha);
    const VkSwapchainCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = r->surface,
        .minImageCount = image_count,
        .imageFormat = format.format,
        .imageColorSpace = format.colorSpace,
        .imageExtent = extent,
        .imageArrayLayers = 1,
        .imageUsage = usage,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = transform,
        .compositeAlpha = alpha,
        .presentMode = present_mode,
        .clipped = VK_TRUE,
    };
    check(vkCreateSwapchainKHR(r->device, &info, NULL, &r->swapchain),
          "swapchain");
    r->image_count = MAX_IMAGES;
    check(vkGetSwapchainImagesKHR(r->device, r->swapchain, &r->image_count,
                                  r->images),
          "image");
    if (r->image_count == 0 || r->image_count > MAX_IMAGES)
        fail("image", VK_ERROR_INITIALIZATION_FAILED);
    diag_mark("VK_SWAPCHAIN_OK");
}

static void create_frame_objects(Renderer *r)
{
    const VkCommandPoolCreateInfo pool = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = r->queue_family,
    };
    check(vkCreateCommandPool(r->device, &pool, NULL, &r->command_pool),
          "command-pool");
    const VkCommandBufferAllocateInfo buffer = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = r->command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    check(vkAllocateCommandBuffers(r->device, &buffer, &r->command_buffer),
          "command-buffer");
    const VkSemaphoreCreateInfo semaphore = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
    };
    check(vkCreateSemaphore(r->device, &semaphore, NULL, &r->acquired),
          "semaphore");
    check(vkCreateSemaphore(r->device, &semaphore, NULL, &r->rendered),
          "semaphore");
    const VkFenceCreateInfo fence = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };
    check(vkCreateFence(r->device, &fence, NULL, &r->frame_done), "fence");
}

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
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0,
                         NULL, 1, &barrier);
}

static void draw_frame(Renderer *r, uint32_t frame)
{
    check(vkWaitForFences(r->device, 1, &r->frame_done, VK_TRUE,
                          1000000000ULL), "fence-wait");
    check(vkResetFences(r->device, 1, &r->frame_done), "fence-reset");
    uint32_t index = 0;
    VkResult result = vkAcquireNextImageKHR(r->device, r->swapchain,
                                            1000000000ULL, r->acquired,
                                            VK_NULL_HANDLE, &index);
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
        fail("acquire", result);

    const float t = (float)frame / 60.0f;
    const VkClearColorValue color = {{
        0.5f + 0.5f * sinf(t),
        0.5f + 0.5f * sinf(t + 2.094f),
        0.5f + 0.5f * sinf(t + 4.189f),
        1.0f,
    }};
    const VkImageSubresourceRange range = {
        VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1
    };
    const VkCommandBufferBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    check(vkResetCommandBuffer(r->command_buffer, 0), "command-reset");
    check(vkBeginCommandBuffer(r->command_buffer, &begin), "command-begin");
    transition(r->command_buffer, r->images[index], VK_IMAGE_LAYOUT_UNDEFINED,
               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
               VK_ACCESS_TRANSFER_WRITE_BIT);
    vkCmdClearColorImage(r->command_buffer, r->images[index],
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1,
                         &range);
    transition(r->command_buffer, r->images[index],
               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
               VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_WRITE_BIT,
               0);
    check(vkEndCommandBuffer(r->command_buffer), "command-end");
    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    const VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &r->acquired,
        .pWaitDstStageMask = &wait_stage,
        .commandBufferCount = 1,
        .pCommandBuffers = &r->command_buffer,
        .signalSemaphoreCount = 1,
        .pSignalSemaphores = &r->rendered,
    };
    check(vkQueueSubmit(r->queue, 1, &submit, r->frame_done), "submit");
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
        fail("present", result);
    if (frame == 0)
        diag_mark("VK_FRAME_OK");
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

#if !defined(VKDIAG) && !defined(RUNTIME_EMBEDDED)
int main(void)
{
    smInitialize();
    Result nx_rc = nxlinkStdio();
    Result fs_rc = fsdevMountSdmc();
    if (R_SUCCEEDED(fs_rc))
        open_log("sdmc:/present.log");
    if (R_FAILED(fs_rc))
        put_text("PRESENT_FS_FAIL\n", sizeof("PRESENT_FS_FAIL\n") - 1);
    if (R_FAILED(nx_rc))
        put_text("PRESENT_NXLINK_FAIL\n", sizeof("PRESENT_NXLINK_FAIL\n") - 1);

    Renderer renderer = {0};
    create_instance(&renderer);
    create_device(&renderer);
    create_swapchain(&renderer);
    create_frame_objects(&renderer);
    for (uint32_t frame = 0; frame < FRAME_LIMIT && appletMainLoop(); ++frame) {
        draw_frame(&renderer, frame);
        if (frame % 60 == 59)
            ok_frame(frame + 1);
        svcSleepThread(16666666ULL);
    }
    destroy(&renderer);
    if (g_log) {
        fclose(g_log);
        g_log = NULL;
    }
    fsdevUnmountDevice("sdmc");
    return 0;
}
#endif
