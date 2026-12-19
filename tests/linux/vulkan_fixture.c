// SPDX-License-Identifier: GPL-2.0-only
// Exercise the Linux Vulkan loader and GPU transfer path without a game runtime.
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { \
    VkResult result = (call); \
    if (result != VK_SUCCESS) { \
        fprintf(stderr, "%s failed with VkResult %d\n", #call, result); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

enum { AMD = 0x1002, INTEL = 0x8086, WIDTH = 13, HEIGHT = 7, LAYERS = 2 };

static VkPhysicalDevice select_gpu(VkInstance instance, const char *request) {
    uint32_t count = 0;
    CHECK(vkEnumeratePhysicalDevices(instance, &count, NULL));
    if (!count) {
        fprintf(stderr, "No Vulkan devices enumerated\n");
        exit(EXIT_FAILURE);
    }
    VkPhysicalDevice *devices = calloc(count, sizeof(*devices));
    if (!devices) exit(EXIT_FAILURE);
    CHECK(vkEnumeratePhysicalDevices(instance, &count, devices));
    VkPhysicalDevice selected = VK_NULL_HANDLE;
    for (uint32_t i = 0; i < count; ++i) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(devices[i], &p);
        bool hardware = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ||
                        p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
        printf("Device %u: %s (Vulkan %u.%u.%u%s)\n", i, p.deviceName, VK_API_VERSION_MAJOR(p.apiVersion),
               VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion),
               p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? ", software" : "");
        if (p.apiVersion < VK_API_VERSION_1_2) continue;
        if (!strcmp(request, "software")) {
            if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) selected = devices[i];
        } else if (hardware && ((!strcmp(request, "amd") && p.vendorID == AMD) ||
                               (!strcmp(request, "intel") && p.vendorID == INTEL) ||
                               (!strcmp(request, "auto") && (!selected || p.vendorID == AMD)))) {
            selected = devices[i];
        }
    }
    free(devices);
    if (!selected) {
        fprintf(stderr, "No matching Vulkan 1.2 %s device (selection: %s)\n",
                !strcmp(request, "software") ? "software" : "hardware", request);
        exit(EXIT_FAILURE);
    }
    VkPhysicalDeviceDriverProperties driver = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 properties = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
                                               .pNext = &driver};
    vkGetPhysicalDeviceProperties2(selected, &properties);
    printf("Selected %s, driver %s (%s)\n", properties.properties.deviceName, driver.driverName, driver.driverInfo);
    return selected;
}

static uint32_t graphics_family(VkPhysicalDevice gpu, VkSurfaceKHR surface) {
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, NULL);
    VkQueueFamilyProperties *families = calloc(count, sizeof(*families));
    if (!families) exit(EXIT_FAILURE);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families);
    uint32_t i = 0;
    for (; i < count; ++i) {
        if (!(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
        VkBool32 present = VK_TRUE;
        if (surface) CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, surface, &present));
        if (present) break;
    }
    free(families);
    if (i == count) {
        fprintf(stderr, "Selected device has no graphics queue\n");
        exit(EXIT_FAILURE);
    }
    return i;
}

static VkDeviceMemory allocate(VkDevice device, VkPhysicalDevice gpu,
                               VkMemoryRequirements req, VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(gpu, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        if (!(req.memoryTypeBits & (1u << i)) || (props.memoryTypes[i].propertyFlags & flags) != flags) continue;
        VkMemoryAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                     .allocationSize = req.size, .memoryTypeIndex = i};
        VkDeviceMemory memory;
        CHECK(vkAllocateMemory(device, &info, NULL, &memory));
        return memory;
    }
    fprintf(stderr, "No compatible Vulkan memory type for flags 0x%x\n", flags);
    exit(EXIT_FAILURE);
}

static void record(VkCommandBuffer cmd, VkImage image, VkBuffer buffer) {
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                     .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, LAYERS},
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &barrier);

    // Distinct, asymmetric integer colors catch channel swaps and wrong layer offsets.
    const VkClearColorValue colors[LAYERS] = {
        {.uint32 = {17, 63, 129, 255}}, {.uint32 = {201, 15, 7, 96}},
    };
    for (uint32_t i = 0; i < LAYERS; ++i) {
        VkImageSubresourceRange layer = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, i, 1};
        vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &colors[i], 1, &layer);
    }
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &barrier);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, LAYERS},
                                .imageExtent = {WIDTH, HEIGHT, 1}};
    vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);
    VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                         0, 1, &host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
}

static void *readback(VkDevice device, VkDeviceMemory memory) {
    void *mapped;
    CHECK(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapped));
    VkMappedMemoryRange range = {.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                                 .memory = memory, .size = VK_WHOLE_SIZE};
    CHECK(vkInvalidateMappedMemoryRanges(device, 1, &range));
    return mapped;
}

static int verify(VkDevice device, VkDeviceMemory memory) {
    void *mapped = readback(device, memory);
    const uint8_t expected[LAYERS][4] = {{17, 63, 129, 255}, {201, 15, 7, 96}};
    const uint8_t *pixels = mapped;
    for (unsigned i = 0; i < WIDTH * HEIGHT * LAYERS; ++i) {
        unsigned layer = i / (WIDTH * HEIGHT);
        const uint8_t *rgba = pixels + 4 * i;
        if (memcmp(rgba, expected[layer], 4)) {
            fprintf(stderr, "Mismatch in layer %u at (%u,%u): read RGBA %u %u %u %u\n",
                    layer, i % WIDTH, i / WIDTH % HEIGHT, rgba[0], rgba[1], rgba[2], rgba[3]);
            vkUnmapMemory(device, memory);
            return EXIT_FAILURE;
        }
    }
    vkUnmapMemory(device, memory);
    return EXIT_SUCCESS;
}

#ifdef TEST_WINDOW
#include "vulkan_window.h"
#include <SDL3/SDL.h>
#define SDL_CHECK(call) do { if (!(call)) { fprintf(stderr, "%s failed: %s\n", #call, SDL_GetError()); exit(1); } } while (0)

// A compositor can acknowledge a state change after SDL_SyncWindow returns.
static bool wait_minimized(SDL_Window *window, bool expected) {
    Uint64 deadline = SDL_GetTicks() + 1500;
    do {
        SDL_PumpEvents();
        if (!!(SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) == expected) return true;
        SDL_Delay(10);
    } while (SDL_GetTicks() < deadline);
    return false;
}

// Use a fresh swapchain for each size, with just one outstanding frame.
// Check the image we actually queue for presentation, including channel order.
static VkExtent2D present(LinuxVulkanWindow *window, VkPhysicalDevice gpu, VkDevice device, VkQueue queue,
                          VkCommandPool pool, VkCommandBuffer cmd, VkBuffer buffer, VkDeviceMemory memory,
                          unsigned frame) {
    SDL_Event event;
    while (SDL_PollEvent(&event))
        if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) exit(1);
    VkSurfaceCapabilitiesKHR caps;
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, window->surface, &caps));
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {
        int width, height;
        SDL_CHECK(SDL_GetWindowSizeInPixels(window->window, &width, &height));
        extent = (VkExtent2D){width, height};
    }
    VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (!extent.width || !extent.height || (caps.supportedUsageFlags & usage) != usage ||
        !(caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)) {
        fprintf(stderr, "Surface lacks a drawable extent, opaque alpha or transfer support\n");
        exit(1);
    }
    uint32_t count = 0;
    CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, window->surface, &count, NULL));
    VkSurfaceFormatKHR *formats = calloc(count, sizeof(*formats));
    if (!formats) exit(1);
    CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, window->surface, &count, formats));
    VkSurfaceFormatKHR format = {0};
    for (uint32_t i = 0; i < count; ++i) {
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM || formats[i].format == VK_FORMAT_R8G8B8A8_UNORM) {
            format = formats[i];
            break;
        }
    }
    free(formats);
    if (!format.format) {
        fprintf(stderr, "No 8-bit RGBA or BGRA UNORM surface format\n");
        exit(1);
    }
    VkSwapchainCreateInfoKHR info = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = window->surface, .minImageCount = caps.minImageCount, .imageFormat = format.format,
        .imageColorSpace = format.colorSpace, .imageExtent = extent, .imageArrayLayers = 1, .imageUsage = usage,
        .preTransform = caps.currentTransform, .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_FALSE};
    VkSwapchainKHR swap;
    CHECK(vkCreateSwapchainKHR(device, &info, NULL, &swap));
    CHECK(vkGetSwapchainImagesKHR(device, swap, &count, NULL));
    VkImage *images = calloc(count, sizeof(*images));
    if (!images) exit(1);
    CHECK(vkGetSwapchainImagesKHR(device, swap, &count, images));
    VkSemaphoreCreateInfo semaphore = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore acquired, rendered;
    CHECK(vkCreateSemaphore(device, &semaphore, NULL, &acquired));
    CHECK(vkCreateSemaphore(device, &semaphore, NULL, &rendered));
    uint32_t index;
    CHECK(vkAcquireNextImageKHR(device, swap, 3000000000ULL, acquired, VK_NULL_HANDLE, &index));
    CHECK(vkResetCommandPool(device, pool, 0));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = images[index],
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &barrier);
    VkClearColorValue color = {.float32 = {frame ? 1.f : 0.f, 0.f, frame ? 0.f : 1.f, 1.f}};
    vkCmdClearColorImage(cmd, images[index], barrier.newLayout, &color, 1, &barrier.subresourceRange);
    barrier.oldLayout = barrier.newLayout;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &barrier);
    VkBufferImageCopy pixel = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageOffset = {(int32_t)(extent.width / 2), (int32_t)(extent.height / 2), 0}, .imageExtent = {1, 1, 1}};
    vkCmdCopyImageToBuffer(cmd, images[index], barrier.newLayout, buffer, 1, &pixel);
    barrier.oldLayout = barrier.newLayout;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = 0;
    VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         0, 1, &host, 0, NULL, 1, &barrier);
    CHECK(vkEndCommandBuffer(cmd));
    VkPipelineStageFlags wait = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1,
        .pWaitSemaphores = &acquired, .pWaitDstStageMask = &wait, .commandBufferCount = 1,
        .pCommandBuffers = &cmd, .signalSemaphoreCount = 1, .pSignalSemaphores = &rendered};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));
    void *mapped = readback(device, memory);
    uint8_t expected[4] = {0, 0, 0, 255};
    unsigned channel = frame ? 0 : 2; // red or blue in RGBA order
    if (format.format == VK_FORMAT_B8G8R8A8_UNORM) channel = 2 - channel;
    expected[channel] = 255;
    if (memcmp(mapped, expected, 4)) {
        fprintf(stderr, "Swapchain pixel mismatch on frame %u\n", frame);
        exit(1);
    }
    vkUnmapMemory(device, memory);
    VkPresentInfoKHR present_info = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1, .pWaitSemaphores = &rendered, .swapchainCount = 1,
        .pSwapchains = &swap, .pImageIndices = &index};
    CHECK(vkQueuePresentKHR(queue, &present_info));
    CHECK(vkQueueWaitIdle(queue));
    printf("Verified %s center pixel and queued %ux%u presentation\n", frame ? "red" : "blue",
           extent.width, extent.height);
    SDL_Delay(120);
    vkDestroySemaphore(device, rendered, NULL);
    vkDestroySemaphore(device, acquired, NULL);
    vkDestroySwapchainKHR(device, swap, NULL);
    free(images);
    return extent;
}
#endif

int main(int argc, char **argv) {
    if (argc < 2 || argc > 3) return EXIT_FAILURE;
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_2};
    VkInstanceCreateInfo create = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkSurfaceKHR surface = VK_NULL_HANDLE;
#ifdef TEST_WINDOW
    SDL_CHECK(SDL_Init(SDL_INIT_VIDEO));
    LinuxVulkanWindow window = {0};
    SDL_CHECK(linux_window_open(&window, "Linux Vulkan test", 360, 240));
    printf("SDL3 video driver: %s\n", SDL_GetCurrentVideoDriver());
    create.enabledExtensionCount = window.extension_count;
    create.ppEnabledExtensionNames = window.extensions;
#endif
    VkInstance instance;
    CHECK(vkCreateInstance(&create, NULL, &instance));
#ifdef TEST_WINDOW
    SDL_CHECK(linux_window_attach(&window, instance));
    surface = window.surface;
#endif
    VkPhysicalDevice gpu = select_gpu(instance, argv[1]);
    uint32_t family = graphics_family(gpu, surface);
    float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = family, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                                      .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue_info};
#ifdef TEST_WINDOW
    const char *swapchain = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    device_info.enabledExtensionCount = 1;
    device_info.ppEnabledExtensionNames = &swapchain;
#endif
    VkDevice device;
    CHECK(vkCreateDevice(gpu, &device_info, NULL, &device));
    VkQueue queue;
    vkGetDeviceQueue(device, family, 0, &queue);

    VkImageCreateInfo image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UINT, .extent = {WIDTH, HEIGHT, 1}, .mipLevels = 1,
        .arrayLayers = LAYERS, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
    };
    VkImage image;
    CHECK(vkCreateImage(device, &image_info, NULL, &image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device, image, &req);
    VkDeviceMemory image_mem = allocate(device, gpu, req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    CHECK(vkBindImageMemory(device, image, image_mem, 0));
    VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = WIDTH * HEIGHT * LAYERS * 4, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer buffer;
    CHECK(vkCreateBuffer(device, &buffer_info, NULL, &buffer));
    vkGetBufferMemoryRequirements(device, buffer, &req);
    VkDeviceMemory buffer_mem = allocate(device, gpu, req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    CHECK(vkBindBufferMemory(device, buffer, buffer_mem, 0));

    VkCommandPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                         .queueFamilyIndex = family};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(device, &pool_info, NULL, &pool));
    VkCommandBufferAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(device, &alloc, &cmd));
    record(cmd, image, buffer);
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));
    int status = verify(device, buffer_mem);
#ifdef TEST_WINDOW
    if (status == EXIT_SUCCESS) {
        VkExtent2D first = present(&window, gpu, device, queue, pool, cmd, buffer, buffer_mem, 0);
        SDL_CHECK(SDL_SetWindowSize(window.window, 480, 300));
        SDL_CHECK(SDL_SyncWindow(window.window));
        VkExtent2D next = present(&window, gpu, device, queue, pool, cmd, buffer, buffer_mem, 1);
        if (argc == 3) {
            SDL_CHECK(SDL_MinimizeWindow(window.window));
            SDL_CHECK(SDL_SyncWindow(window.window));
            if (!wait_minimized(window.window, true)) {
                fprintf(stderr, "SDL could not confirm minimization on this compositor\n");
                status = EXIT_FAILURE;
            } else {
                SDL_CHECK(SDL_RestoreWindow(window.window));
                SDL_CHECK(SDL_RaiseWindow(window.window));
                SDL_CHECK(SDL_SyncWindow(window.window));
                if (!wait_minimized(window.window, false)) {
                    fprintf(stderr, "Window remained minimized\n");
                    status = EXIT_FAILURE;
                } else {
                    present(&window, gpu, device, queue, pool, cmd, buffer, buffer_mem, 0);
                    puts("PASS minimize, restore and re-present");
                }
            }
        }
        if (first.width == next.width && first.height == next.height) {
            fprintf(stderr, "No change in drawable size after resize\n");
            status = EXIT_FAILURE;
        }
    }
#endif
    vkDestroyCommandPool(device, pool, NULL);
    vkDestroyBuffer(device, buffer, NULL);
    vkFreeMemory(device, buffer_mem, NULL);
    vkDestroyImage(device, image, NULL);
    vkFreeMemory(device, image_mem, NULL);
    vkDestroyDevice(device, NULL);
#ifdef TEST_WINDOW
    linux_window_close(&window);
#endif
    vkDestroyInstance(instance, NULL);
#ifdef TEST_WINDOW
    SDL_Quit();
#endif
    if (status == EXIT_SUCCESS)
        printf("PASS %s Vulkan clear and readback: %d exact RGBA pixels\n",
               !strcmp(argv[1], "software") ? "software diagnostic" : "hardware", WIDTH * HEIGHT * LAYERS);
    return status;
}
