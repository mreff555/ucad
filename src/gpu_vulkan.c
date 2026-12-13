#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#include <dlfcn.h>
#include <X11/Xlib.h>
#else
#include <windows.h>
#endif

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include "ucad.h"
#include "native.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { UCAD_FRAMES = 3, UCAD_FRAME_BYTES = 4 * 1024 * 1024 };

#define UCAD_INSTANCE_FNS \
    X(vkDestroyInstance) \
    X(vkEnumeratePhysicalDevices) \
    X(vkGetPhysicalDeviceProperties) \
    X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkCreateDevice)

#ifdef _WIN32
#define UCAD_SURFACE_FN X(vkCreateWin32SurfaceKHR)
#else
#define UCAD_SURFACE_FN X(vkCreateXlibSurfaceKHR)
#endif

#define UCAD_SURFACE_INSTANCE_FNS \
    X(vkGetPhysicalDeviceSurfaceSupportKHR) \
    X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR) \
    X(vkGetPhysicalDeviceSurfacePresentModesKHR) \
    X(vkDestroySurfaceKHR) \
    UCAD_SURFACE_FN

#define UCAD_DEVICE_FNS \
    X(vkDestroyDevice) \
    X(vkGetDeviceQueue) \
    X(vkDeviceWaitIdle) \
    X(vkQueueSubmit) \
    X(vkQueueWaitIdle) \
    X(vkQueuePresentKHR) \
    X(vkCreateSwapchainKHR) \
    X(vkDestroySwapchainKHR) \
    X(vkGetSwapchainImagesKHR) \
    X(vkAcquireNextImageKHR) \
    X(vkCreateImageView) \
    X(vkDestroyImageView) \
    X(vkCreateShaderModule) \
    X(vkDestroyShaderModule) \
    X(vkCreatePipelineLayout) \
    X(vkDestroyPipelineLayout) \
    X(vkCreateGraphicsPipelines) \
    X(vkDestroyPipeline) \
    X(vkCreateRenderPass) \
    X(vkDestroyRenderPass) \
    X(vkCreateFramebuffer) \
    X(vkDestroyFramebuffer) \
    X(vkCreateCommandPool) \
    X(vkDestroyCommandPool) \
    X(vkAllocateCommandBuffers) \
    X(vkFreeCommandBuffers) \
    X(vkResetCommandBuffer) \
    X(vkBeginCommandBuffer) \
    X(vkEndCommandBuffer) \
    X(vkCmdBeginRenderPass) \
    X(vkCmdEndRenderPass) \
    X(vkCmdBindPipeline) \
    X(vkCmdBindDescriptorSets) \
    X(vkCmdPushConstants) \
    X(vkCmdSetViewport) \
    X(vkCmdSetScissor) \
    X(vkCmdDraw) \
    X(vkCmdPipelineBarrier) \
    X(vkCmdCopyBufferToImage) \
    X(vkCreateSemaphore) \
    X(vkDestroySemaphore) \
    X(vkCreateFence) \
    X(vkDestroyFence) \
    X(vkWaitForFences) \
    X(vkResetFences) \
    X(vkCreateBuffer) \
    X(vkDestroyBuffer) \
    X(vkGetBufferMemoryRequirements) \
    X(vkAllocateMemory) \
    X(vkFreeMemory) \
    X(vkBindBufferMemory) \
    X(vkMapMemory) \
    X(vkUnmapMemory) \
    X(vkCreateImage) \
    X(vkDestroyImage) \
    X(vkGetImageMemoryRequirements) \
    X(vkBindImageMemory) \
    X(vkCreateSampler) \
    X(vkDestroySampler) \
    X(vkCreateDescriptorSetLayout) \
    X(vkDestroyDescriptorSetLayout) \
    X(vkCreateDescriptorPool) \
    X(vkDestroyDescriptorPool) \
    X(vkAllocateDescriptorSets) \
    X(vkUpdateDescriptorSets)

static struct {
    void *lib;
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr GetDeviceProcAddr;
    PFN_vkCreateInstance CreateInstance;
    PFN_vkEnumerateInstanceVersion EnumerateInstanceVersion;
    PFN_vkEnumerateInstanceExtensionProperties EnumerateInstanceExtensionProperties;
    PFN_vkEnumerateInstanceLayerProperties EnumerateInstanceLayerProperties;
#define X(name) PFN_##name name;
    UCAD_INSTANCE_FNS
    UCAD_SURFACE_INSTANCE_FNS
    UCAD_DEVICE_FNS
#undef X
} v;

typedef struct GpuQuad {
    float box[4];
    float uv[4];
    float color[4];
    float edges[4];
} GpuQuad;

typedef struct GpuLineV {
    float xy[4];
    float color[4];
} GpuLineV;

typedef struct Pc {
    float fb[4];
} Pc;

typedef struct SwapImage {
    VkImage image;
    VkImageView view;
    VkFramebuffer framebuffer;
} SwapImage;

typedef struct GpuFrame {
    VkCommandBuffer cmd;
    VkSemaphore acquired;
    VkSemaphore rendered;
    VkFence fence;
} GpuFrame;

struct UcadGpu {
    VkInstance instance;
    VkPhysicalDevice physical;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    VkSurfaceKHR surface;
    VkSwapchainKHR swapchain;
    VkFormat format;
    VkRenderPass pass;
    VkPipelineLayout layout;
    VkPipeline solid;
    VkPipeline lines;
    VkPipeline tris;
    VkPipeline glyph;
    VkDescriptorSetLayout set_layout;
    VkDescriptorPool desc_pool;
    VkDescriptorSet set;
    VkSampler sampler;
    VkImage font_image;
    VkDeviceMemory font_memory;
    VkImageView font_view;
    VkBuffer buffer;
    VkDeviceMemory buffer_memory;
    void *mapped;
    VkCommandPool pool;
    GpuFrame frames[UCAD_FRAMES];
    SwapImage *images;
    uint32_t image_count;
    uint32_t image_index;
    VkPhysicalDeviceMemoryProperties mem;
    int frame;
    int reject;
    int dirty;
    int recording;
    size_t bump;
    size_t align;
    uint32_t width;
    uint32_t height;
    char device_name[128];
};

_Static_assert(sizeof(GpuQuad) == 64, "quad stride");
_Static_assert(sizeof(GpuLineV) == 32, "line vertex stride");
_Static_assert(sizeof(Pc) == 16, "push constant size");

static int load_fn(void *dst, size_t size, int kind, void *handle, const char *name, int required)
{
    PFN_vkVoidFunction fn = NULL;
    if (kind == 0) {
        fn = v.GetInstanceProcAddr(VK_NULL_HANDLE, name);
    } else if (kind == 1) {
        fn = v.GetInstanceProcAddr((VkInstance)handle, name);
    } else {
        fn = v.GetDeviceProcAddr((VkDevice)handle, name);
    }
    if (!fn) {
        if (required) {
            fprintf(stderr, "ucad vulkan: missing %s\n", name);
        }
        return 0;
    }
    if (size != sizeof fn) {
        fprintf(stderr, "ucad vulkan: pointer size mismatch for %s\n", name);
        return 0;
    }
    memcpy(dst, &fn, sizeof fn);
    return 1;
}

static int open_loader(void)
{
    if (v.lib && v.GetInstanceProcAddr && v.CreateInstance) {
        return 1;
    }
#ifdef _WIN32
    if (!v.lib) {
        v.lib = (void *)LoadLibraryA("vulkan-1.dll");
    }
    if (!v.lib) {
        fprintf(stderr, "ucad vulkan: vulkan-1.dll not found\n");
        return 0;
    }
    FARPROC sym = GetProcAddress((HMODULE)v.lib, "vkGetInstanceProcAddr");
    if (!sym) {
        fprintf(stderr, "ucad vulkan: vkGetInstanceProcAddr not found\n");
        return 0;
    }
    memcpy(&v.GetInstanceProcAddr, &sym, sizeof v.GetInstanceProcAddr);
#else
    if (!v.lib) {
        v.lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    }
    if (!v.lib) {
        v.lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (!v.lib) {
        fprintf(stderr, "ucad vulkan: libvulkan.so.1 not found\n");
        return 0;
    }
    void *sym = dlsym(v.lib, "vkGetInstanceProcAddr");
    if (!sym) {
        fprintf(stderr, "ucad vulkan: vkGetInstanceProcAddr not found\n");
        return 0;
    }
    memcpy(&v.GetInstanceProcAddr, &sym, sizeof v.GetInstanceProcAddr);
#endif
    if (!load_fn(&v.CreateInstance, sizeof v.CreateInstance, 0, NULL, "vkCreateInstance", 1)) {
        return 0;
    }
    load_fn(&v.EnumerateInstanceVersion, sizeof v.EnumerateInstanceVersion, 0, NULL,
            "vkEnumerateInstanceVersion", 0);
    if (!load_fn(&v.EnumerateInstanceExtensionProperties, sizeof v.EnumerateInstanceExtensionProperties, 0,
                 NULL, "vkEnumerateInstanceExtensionProperties", 1) ||
        !load_fn(&v.EnumerateInstanceLayerProperties, sizeof v.EnumerateInstanceLayerProperties, 0, NULL,
                 "vkEnumerateInstanceLayerProperties", 1)) {
        return 0;
    }
    return 1;
}

static int vulkan_version_ok(void)
{
    uint32_t version = VK_API_VERSION_1_0;
    if (v.EnumerateInstanceVersion) {
        v.EnumerateInstanceVersion(&version);
    }
    if (VK_VERSION_MAJOR(version) == 1 && VK_VERSION_MINOR(version) >= 1) {
        return 1;
    }
    if (VK_VERSION_MAJOR(version) > 1) {
        return 1;
    }
    fprintf(stderr, "ucad vulkan: Vulkan 1.1 is required (loader reports %u.%u)\n",
            VK_VERSION_MAJOR(version), VK_VERSION_MINOR(version));
    return 0;
}

static int extension_present(const char *name)
{
    uint32_t count = 0;
    if (v.EnumerateInstanceExtensionProperties(NULL, &count, NULL) != VK_SUCCESS) {
        return 0;
    }
    VkExtensionProperties *props = calloc(count ? count : 1, sizeof(*props));
    if (!props) {
        return 0;
    }
    int found = 0;
    if (v.EnumerateInstanceExtensionProperties(NULL, &count, props) == VK_SUCCESS) {
        for (uint32_t i = 0; i < count; i++) {
            if (strcmp(props[i].extensionName, name) == 0) {
                found = 1;
            }
        }
    }
    free(props);
    return found;
}

static int layer_present(const char *name)
{
    uint32_t count = 0;
    if (v.EnumerateInstanceLayerProperties(&count, NULL) != VK_SUCCESS) {
        return 0;
    }
    VkLayerProperties *props = calloc(count ? count : 1, sizeof(*props));
    if (!props) {
        return 0;
    }
    int found = 0;
    if (v.EnumerateInstanceLayerProperties(&count, props) == VK_SUCCESS) {
        for (uint32_t i = 0; i < count; i++) {
            if (strcmp(props[i].layerName, name) == 0) {
                found = 1;
            }
        }
    }
    free(props);
    return found;
}

static int load_instance_fns(VkInstance instance, int surface)
{
#define X(name) \
    if (!load_fn(&v.name, sizeof v.name, 1, instance, #name, 1)) return 0;
    UCAD_INSTANCE_FNS
#undef X
    if (!load_fn(&v.GetDeviceProcAddr, sizeof v.GetDeviceProcAddr, 1, instance, "vkGetDeviceProcAddr", 1)) {
        return 0;
    }
    if (surface) {
#define X(name) \
    if (!load_fn(&v.name, sizeof v.name, 1, instance, #name, 1)) return 0;
        UCAD_SURFACE_INSTANCE_FNS
#undef X
    }
    return 1;
}

static int load_device_fns(VkDevice device)
{
#define X(name) \
    if (!load_fn(&v.name, sizeof v.name, 2, device, #name, 1)) return 0;
    UCAD_DEVICE_FNS
#undef X
    return 1;
}

static VkInstance create_instance(int surface)
{
    const char *ext[4];
    uint32_t next = 0;
    const char *layers[1];
    uint32_t nlayers = 0;
    if (surface) {
        const char *surface_ext = "VK_KHR_surface";
#ifdef _WIN32
        const char *platform_ext = "VK_KHR_win32_surface";
#else
        const char *platform_ext = "VK_KHR_xlib_surface";
#endif
        if (!extension_present(surface_ext) || !extension_present(platform_ext)) {
            fprintf(stderr, "ucad vulkan: %s is not available\n", platform_ext);
            return VK_NULL_HANDLE;
        }
        ext[next++] = surface_ext;
        ext[next++] = platform_ext;
    }
    const char *validation = getenv("UCAD_VK_VALIDATION");
    if (validation && strcmp(validation, "1") == 0) {
        if (layer_present("VK_LAYER_KHRONOS_validation")) {
            layers[nlayers++] = "VK_LAYER_KHRONOS_validation";
        } else {
            fprintf(stderr, "ucad vulkan: UCAD_VK_VALIDATION=1 but the validation layer is not installed\n");
        }
    }
    VkApplicationInfo app;
    memset(&app, 0, sizeof app);
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "ucad";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo info;
    memset(&info, 0, sizeof info);
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = next;
    info.ppEnabledExtensionNames = next ? ext : NULL;
    info.enabledLayerCount = nlayers;
    info.ppEnabledLayerNames = nlayers ? layers : NULL;
    VkInstance instance = VK_NULL_HANDLE;
    VkResult result = v.CreateInstance(&info, NULL, &instance);
    if (result != VK_SUCCESS) {
        fprintf(stderr, "ucad vulkan: vkCreateInstance failed (%d)\n", (int)result);
        return VK_NULL_HANDLE;
    }
    return instance;
}

static int find_memory(const VkPhysicalDeviceMemoryProperties *mem, uint32_t bits, VkMemoryPropertyFlags need)
{
    for (uint32_t i = 0; i < mem->memoryTypeCount; i++) {
        if ((bits & (1u << i)) && (mem->memoryTypes[i].propertyFlags & need) == need) {
            return (int)i;
        }
    }
    return -1;
}

static int make_buffer(UcadGpu *gpu, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags props,
                       VkBuffer *buffer, VkDeviceMemory *memory, void **mapped)
{
    VkBufferCreateInfo info;
    memset(&info, 0, sizeof info);
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (v.vkCreateBuffer(gpu->device, &info, NULL, buffer) != VK_SUCCESS) {
        fprintf(stderr, "ucad vulkan: buffer create failed\n");
        return 0;
    }
    VkMemoryRequirements req;
    v.vkGetBufferMemoryRequirements(gpu->device, *buffer, &req);
    int type = find_memory(&gpu->mem, req.memoryTypeBits, props);
    if (type < 0) {
        fprintf(stderr, "ucad vulkan: no memory type for a buffer\n");
        return 0;
    }
    VkMemoryAllocateInfo alloc;
    memset(&alloc, 0, sizeof alloc);
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = (uint32_t)type;
    if (v.vkAllocateMemory(gpu->device, &alloc, NULL, memory) != VK_SUCCESS) {
        fprintf(stderr, "ucad vulkan: buffer memory failed\n");
        return 0;
    }
    if (v.vkBindBufferMemory(gpu->device, *buffer, *memory, 0) != VK_SUCCESS) {
        return 0;
    }
    if (mapped && v.vkMapMemory(gpu->device, *memory, 0, size, 0, mapped) != VK_SUCCESS) {
        fprintf(stderr, "ucad vulkan: buffer map failed\n");
        return 0;
    }
    return 1;
}

static void destroy_swapchain(UcadGpu *gpu)
{
    if (!gpu->device || !v.vkDestroyFramebuffer) {
        return;
    }
    for (uint32_t i = 0; i < gpu->image_count; i++) {
        if (gpu->images[i].framebuffer) {
            v.vkDestroyFramebuffer(gpu->device, gpu->images[i].framebuffer, NULL);
        }
        if (gpu->images[i].view) {
            v.vkDestroyImageView(gpu->device, gpu->images[i].view, NULL);
        }
    }
    free(gpu->images);
    gpu->images = NULL;
    gpu->image_count = 0;
    if (gpu->swapchain && v.vkDestroySwapchainKHR) {
        v.vkDestroySwapchainKHR(gpu->device, gpu->swapchain, NULL);
        gpu->swapchain = VK_NULL_HANDLE;
    }
}

static int choose_format(VkPhysicalDevice physical, VkSurfaceKHR surface, VkSurfaceFormatKHR *out)
{
    uint32_t count = 0;
    v.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, NULL);
    if (!count) {
        return 0;
    }
    VkSurfaceFormatKHR *formats = calloc(count, sizeof(*formats));
    if (!formats) {
        return 0;
    }
    if (v.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats) != VK_SUCCESS) {
        free(formats);
        return 0;
    }
    if (formats[0].format == VK_FORMAT_UNDEFINED) {
        out->format = VK_FORMAT_B8G8R8A8_SRGB;
        out->colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        free(formats);
        return 1;
    }
    *out = formats[0];
    int rank = 2;
    for (uint32_t i = 0; i < count; i++) {
        int this = 2;
        if (formats[i].format == VK_FORMAT_B8G8R8A8_SRGB) {
            this = 0;
        } else if (formats[i].format == VK_FORMAT_R8G8B8A8_SRGB) {
            this = 1;
        }
        if (this < rank) {
            rank = this;
            *out = formats[i];
        }
    }
    free(formats);
    if (rank == 2) {
        fprintf(stderr, "ucad vulkan: no sRGB swapchain format, using %d\n", (int)out->format);
    }
    return 1;
}

static int ensure_swapchain(UcadGpu *gpu)
{
    if (gpu->swapchain && !gpu->dirty) {
        return 1;
    }
    if (gpu->width == 0 || gpu->height == 0) {
        return 0;
    }
    if (gpu->swapchain && v.vkDeviceWaitIdle) {
        v.vkDeviceWaitIdle(gpu->device);
    }
    VkSurfaceCapabilitiesKHR caps;
    memset(&caps, 0, sizeof caps);
    if (v.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu->physical, gpu->surface, &caps) != VK_SUCCESS) {
        fprintf(stderr, "ucad vulkan: surface caps failed\n");
        return 0;
    }
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == 0xffffffffu) {
        extent.width = gpu->width;
        extent.height = gpu->height;
        if (extent.width < caps.minImageExtent.width) {
            extent.width = caps.minImageExtent.width;
        }
        if (extent.height < caps.minImageExtent.height) {
            extent.height = caps.minImageExtent.height;
        }
        if (extent.width > caps.maxImageExtent.width) {
            extent.width = caps.maxImageExtent.width;
        }
        if (extent.height > caps.maxImageExtent.height) {
            extent.height = caps.maxImageExtent.height;
        }
    }
    if (extent.width == 0 || extent.height == 0) {
        return 0;
    }
    uint32_t modes_n = 0;
    v.vkGetPhysicalDeviceSurfacePresentModesKHR(gpu->physical, gpu->surface, &modes_n, NULL);
    VkPresentModeKHR *modes = calloc(modes_n ? modes_n : 1, sizeof(*modes));
    VkPresentModeKHR present = VK_PRESENT_MODE_FIFO_KHR;
    if (modes && modes_n &&
        v.vkGetPhysicalDeviceSurfacePresentModesKHR(gpu->physical, gpu->surface, &modes_n, modes) == VK_SUCCESS) {
        present = modes[0];
        for (uint32_t i = 0; i < modes_n; i++) {
            if (modes[i] == VK_PRESENT_MODE_FIFO_KHR) {
                present = VK_PRESENT_MODE_FIFO_KHR;
            }
        }
    }
    free(modes);
    VkSurfaceFormatKHR surface_format;
    memset(&surface_format, 0, sizeof surface_format);
    if (!choose_format(gpu->physical, gpu->surface, &surface_format) ||
        surface_format.format == VK_FORMAT_UNDEFINED) {
        fprintf(stderr, "ucad vulkan: no swapchain format\n");
        return 0;
    }
    VkFormat format = surface_format.format;
    if (gpu->pass && format != gpu->format) {
        fprintf(stderr, "ucad vulkan: swapchain format changed\n");
        return 0;
    }
    uint32_t images = caps.minImageCount + 1;
    if (images < 3) {
        images = 3;
    }
    if (caps.maxImageCount && images > caps.maxImageCount) {
        images = caps.maxImageCount;
    }
    VkSwapchainKHR old = gpu->swapchain;
    VkSwapchainCreateInfoKHR info;
    memset(&info, 0, sizeof info);
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = gpu->surface;
    info.minImageCount = images;
    info.imageFormat = format;
    info.imageColorSpace = surface_format.colorSpace;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = caps.currentTransform;
    if (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) {
        info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    } else if (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) {
        info.compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    } else if (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) {
        info.compositeAlpha = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    } else {
        info.compositeAlpha = VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
    }
    info.presentMode = present;
    info.clipped = VK_TRUE;
    info.oldSwapchain = old;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    if (v.vkCreateSwapchainKHR(gpu->device, &info, NULL, &swapchain) != VK_SUCCESS) {
        fprintf(stderr, "ucad vulkan: swapchain create failed\n");
        return 0;
    }
    if (old) {
        for (uint32_t i = 0; i < gpu->image_count; i++) {
            if (gpu->images[i].framebuffer) {
                v.vkDestroyFramebuffer(gpu->device, gpu->images[i].framebuffer, NULL);
            }
            if (gpu->images[i].view) {
                v.vkDestroyImageView(gpu->device, gpu->images[i].view, NULL);
            }
        }
        free(gpu->images);
        gpu->images = NULL;
        gpu->image_count = 0;
        v.vkDestroySwapchainKHR(gpu->device, old, NULL);
    }
    gpu->swapchain = swapchain;
    gpu->format = format;
    uint32_t count = 0;
    v.vkGetSwapchainImagesKHR(gpu->device, swapchain, &count, NULL);
    VkImage *raw = calloc(count ? count : 1, sizeof(*raw));
    SwapImage *views = calloc(count ? count : 1, sizeof(*views));
    if (!raw || !views || v.vkGetSwapchainImagesKHR(gpu->device, swapchain, &count, raw) != VK_SUCCESS) {
        free(raw);
        free(views);
        fprintf(stderr, "ucad vulkan: swapchain images failed\n");
        return 0;
    }
    for (uint32_t i = 0; i < count; i++) {
        views[i].image = raw[i];
        VkImageViewCreateInfo view;
        memset(&view, 0, sizeof view);
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = raw[i];
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        view.subresourceRange.levelCount = 1;
        view.subresourceRange.layerCount = 1;
        if (v.vkCreateImageView(gpu->device, &view, NULL, &views[i].view) != VK_SUCCESS) {
            free(raw);
            gpu->images = views;
            gpu->image_count = i;
            fprintf(stderr, "ucad vulkan: image view failed\n");
            return 0;
        }
    }
    free(raw);
    gpu->images = views;
    gpu->image_count = count;
    if (!gpu->pass) {
        VkAttachmentDescription attachment;
        memset(&attachment, 0, sizeof attachment);
        attachment.format = format;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        VkAttachmentReference ref;
        ref.attachment = 0;
        ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkSubpassDescription subpass;
        memset(&subpass, 0, sizeof subpass);
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &ref;
        VkSubpassDependency dep;
        memset(&dep, 0, sizeof dep);
        dep.srcSubpass = VK_SUBPASS_EXTERNAL;
        dep.dstSubpass = 0;
        dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo pass;
        memset(&pass, 0, sizeof pass);
        pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        pass.attachmentCount = 1;
        pass.pAttachments = &attachment;
        pass.subpassCount = 1;
        pass.pSubpasses = &subpass;
        pass.dependencyCount = 1;
        pass.pDependencies = &dep;
        if (v.vkCreateRenderPass(gpu->device, &pass, NULL, &gpu->pass) != VK_SUCCESS) {
            fprintf(stderr, "ucad vulkan: render pass failed\n");
            return 0;
        }
    }
    for (uint32_t i = 0; i < count; i++) {
        VkImageView attachment = views[i].view;
        VkFramebufferCreateInfo fb;
        memset(&fb, 0, sizeof fb);
        fb.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fb.renderPass = gpu->pass;
        fb.attachmentCount = 1;
        fb.pAttachments = &attachment;
        fb.width = extent.width;
        fb.height = extent.height;
        fb.layers = 1;
        if (v.vkCreateFramebuffer(gpu->device, &fb, NULL, &views[i].framebuffer) != VK_SUCCESS) {
            fprintf(stderr, "ucad vulkan: framebuffer failed\n");
            return 0;
        }
    }
    gpu->width = extent.width;
    gpu->height = extent.height;
    gpu->dirty = 0;
    return 1;
}

static VkShaderModule make_shader(VkDevice device, int (*build)(UcadSpirv *))
{
    UcadSpirv module;
    memset(&module, 0, sizeof module);
    if (!build(&module) || !ucad_spirv_valid(&module)) {
        ucad_spirv_free(&module);
        fprintf(stderr, "ucad vulkan: spir-v build failed\n");
        return VK_NULL_HANDLE;
    }
    VkShaderModuleCreateInfo info;
    memset(&info, 0, sizeof info);
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = (size_t)module.count * sizeof(uint32_t);
    info.pCode = module.words;
    VkShaderModule shader = VK_NULL_HANDLE;
    VkResult result = v.vkCreateShaderModule(device, &info, NULL, &shader);
    ucad_spirv_free(&module);
    if (result != VK_SUCCESS) {
        fprintf(stderr, "ucad vulkan: shader module failed (%d)\n", (int)result);
        return VK_NULL_HANDLE;
    }
    return shader;
}

static VkPipeline make_pipeline(UcadGpu *gpu, VkShaderModule vertex, VkShaderModule fragment,
                                VkPrimitiveTopology topology)
{
    VkPipelineShaderStageCreateInfo stages[2];
    memset(stages, 0, sizeof stages);
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment;
    stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vertex_input;
    memset(&vertex_input, 0, sizeof vertex_input);
    vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo assembly;
    memset(&assembly, 0, sizeof assembly);
    assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    assembly.topology = topology;
    VkPipelineViewportStateCreateInfo viewport;
    memset(&viewport, 0, sizeof viewport);
    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster;
    memset(&raster, 0, sizeof raster);
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo samples;
    memset(&samples, 0, sizeof samples);
    samples.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend;
    memset(&blend, 0, sizeof blend);
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                           VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blending;
    memset(&blending, 0, sizeof blending);
    blending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blending.attachmentCount = 1;
    blending.pAttachments = &blend;
    VkDynamicState dynamic_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic;
    memset(&dynamic, 0, sizeof dynamic);
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;
    VkGraphicsPipelineCreateInfo info;
    memset(&info, 0, sizeof info);
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertex_input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &samples;
    info.pColorBlendState = &blending;
    info.pDynamicState = &dynamic;
    info.layout = gpu->layout;
    info.renderPass = gpu->pass;
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (v.vkCreateGraphicsPipelines(gpu->device, VK_NULL_HANDLE, 1, &info, NULL, &pipeline) != VK_SUCCESS) {
        fprintf(stderr, "ucad vulkan: pipeline failed\n");
        return VK_NULL_HANDLE;
    }
    return pipeline;
}

static int build_pipelines(UcadGpu *gpu)
{
    VkShaderModule quad = make_shader(gpu->device, ucad_spirv_quad_vs);
    VkShaderModule line = make_shader(gpu->device, ucad_spirv_line_vs);
    VkShaderModule solid = make_shader(gpu->device, ucad_spirv_solid_fs);
    VkShaderModule glyph = make_shader(gpu->device, ucad_spirv_glyph_fs);
    if (!quad || !line || !solid || !glyph) {
        if (quad) {
            v.vkDestroyShaderModule(gpu->device, quad, NULL);
        }
        if (line) {
            v.vkDestroyShaderModule(gpu->device, line, NULL);
        }
        if (solid) {
            v.vkDestroyShaderModule(gpu->device, solid, NULL);
        }
        if (glyph) {
            v.vkDestroyShaderModule(gpu->device, glyph, NULL);
        }
        return 0;
    }
    gpu->solid = make_pipeline(gpu, quad, solid, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    gpu->lines = make_pipeline(gpu, line, solid, VK_PRIMITIVE_TOPOLOGY_LINE_LIST);
    gpu->tris = make_pipeline(gpu, line, solid, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    gpu->glyph = make_pipeline(gpu, quad, glyph, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    v.vkDestroyShaderModule(gpu->device, quad, NULL);
    v.vkDestroyShaderModule(gpu->device, line, NULL);
    v.vkDestroyShaderModule(gpu->device, solid, NULL);
    v.vkDestroyShaderModule(gpu->device, glyph, NULL);
    return gpu->solid && gpu->lines && gpu->tris && gpu->glyph;
}

static int upload_font(UcadGpu *gpu)
{
    uint8_t *pixels = NULL;
    int width = 0;
    int height = 0;
    if (!ucad_font_atlas(&pixels, &width, &height) || width <= 0 || height <= 0) {
        ucad_font_atlas_free(pixels);
        return 0;
    }
    VkDeviceSize bytes = (VkDeviceSize)width * (VkDeviceSize)height;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_memory = VK_NULL_HANDLE;
    void *mapped = NULL;
    int ok = make_buffer(gpu, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &staging,
                         &staging_memory, &mapped);
    if (ok) {
        memcpy(mapped, pixels, (size_t)bytes);
    }
    ucad_font_atlas_free(pixels);
    if (!ok) {
        return 0;
    }
    VkImageCreateInfo image;
    memset(&image, 0, sizeof image);
    image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = VK_FORMAT_R8_UNORM;
    image.extent.width = (uint32_t)width;
    image.extent.height = (uint32_t)height;
    image.extent.depth = 1;
    image.mipLevels = 1;
    image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    image.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (v.vkCreateImage(gpu->device, &image, NULL, &gpu->font_image) != VK_SUCCESS) {
        fprintf(stderr, "ucad vulkan: font image failed\n");
        v.vkDestroyBuffer(gpu->device, staging, NULL);
        v.vkFreeMemory(gpu->device, staging_memory, NULL);
        return 0;
    }
    VkMemoryRequirements req;
    v.vkGetImageMemoryRequirements(gpu->device, gpu->font_image, &req);
    int type = find_memory(&gpu->mem, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type < 0) {
        type = find_memory(&gpu->mem, req.memoryTypeBits, 0);
    }
    if (type < 0) {
        v.vkDestroyBuffer(gpu->device, staging, NULL);
        v.vkFreeMemory(gpu->device, staging_memory, NULL);
        return 0;
    }
    VkMemoryAllocateInfo alloc;
    memset(&alloc, 0, sizeof alloc);
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = (uint32_t)type;
    if (v.vkAllocateMemory(gpu->device, &alloc, NULL, &gpu->font_memory) != VK_SUCCESS ||
        v.vkBindImageMemory(gpu->device, gpu->font_image, gpu->font_memory, 0) != VK_SUCCESS) {
        v.vkDestroyBuffer(gpu->device, staging, NULL);
        v.vkFreeMemory(gpu->device, staging_memory, NULL);
        return 0;
    }
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo buffers;
    memset(&buffers, 0, sizeof buffers);
    buffers.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    buffers.commandPool = gpu->pool;
    buffers.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    buffers.commandBufferCount = 1;
    if (v.vkAllocateCommandBuffers(gpu->device, &buffers, &cmd) != VK_SUCCESS) {
        v.vkDestroyBuffer(gpu->device, staging, NULL);
        v.vkFreeMemory(gpu->device, staging_memory, NULL);
        return 0;
    }
    VkCommandBufferBeginInfo begin;
    memset(&begin, 0, sizeof begin);
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    v.vkBeginCommandBuffer(cmd, &begin);
    VkImageMemoryBarrier barrier;
    memset(&barrier, 0, sizeof barrier);
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = gpu->font_image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    v.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0,
                           NULL, 1, &barrier);
    VkBufferImageCopy copy;
    memset(&copy, 0, sizeof copy);
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent.width = (uint32_t)width;
    copy.imageExtent.height = (uint32_t)height;
    copy.imageExtent.depth = 1;
    v.vkCmdCopyBufferToImage(cmd, staging, gpu->font_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    v.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL,
                           0, NULL, 1, &barrier);
    v.vkEndCommandBuffer(cmd);
    VkSubmitInfo submit;
    memset(&submit, 0, sizeof submit);
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    v.vkQueueSubmit(gpu->queue, 1, &submit, VK_NULL_HANDLE);
    v.vkQueueWaitIdle(gpu->queue);
    v.vkFreeCommandBuffers(gpu->device, gpu->pool, 1, &cmd);
    v.vkUnmapMemory(gpu->device, staging_memory);
    v.vkDestroyBuffer(gpu->device, staging, NULL);
    v.vkFreeMemory(gpu->device, staging_memory, NULL);

    VkImageViewCreateInfo view;
    memset(&view, 0, sizeof view);
    view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view.image = gpu->font_image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = VK_FORMAT_R8_UNORM;
    view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view.subresourceRange.levelCount = 1;
    view.subresourceRange.layerCount = 1;
    if (v.vkCreateImageView(gpu->device, &view, NULL, &gpu->font_view) != VK_SUCCESS) {
        return 0;
    }
    VkSamplerCreateInfo sampler;
    memset(&sampler, 0, sizeof sampler);
    sampler.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler.magFilter = VK_FILTER_LINEAR;
    sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    return v.vkCreateSampler(gpu->device, &sampler, NULL, &gpu->sampler) == VK_SUCCESS;
}

static int build_descriptors(UcadGpu *gpu)
{
    VkDescriptorSetLayoutBinding bindings[2];
    memset(bindings, 0, sizeof bindings);
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo layout;
    memset(&layout, 0, sizeof layout);
    layout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layout.bindingCount = 2;
    layout.pBindings = bindings;
    if (v.vkCreateDescriptorSetLayout(gpu->device, &layout, NULL, &gpu->set_layout) != VK_SUCCESS) {
        return 0;
    }
    VkPushConstantRange push;
    push.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    push.offset = 0;
    push.size = sizeof(Pc);
    VkPipelineLayoutCreateInfo pipeline;
    memset(&pipeline, 0, sizeof pipeline);
    pipeline.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipeline.setLayoutCount = 1;
    pipeline.pSetLayouts = &gpu->set_layout;
    pipeline.pushConstantRangeCount = 1;
    pipeline.pPushConstantRanges = &push;
    if (v.vkCreatePipelineLayout(gpu->device, &pipeline, NULL, &gpu->layout) != VK_SUCCESS) {
        return 0;
    }
    VkDescriptorPoolSize sizes[2];
    sizes[0].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
    sizes[0].descriptorCount = 1;
    sizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    sizes[1].descriptorCount = 1;
    VkDescriptorPoolCreateInfo pool;
    memset(&pool, 0, sizeof pool);
    pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool.maxSets = 1;
    pool.poolSizeCount = 2;
    pool.pPoolSizes = sizes;
    if (v.vkCreateDescriptorPool(gpu->device, &pool, NULL, &gpu->desc_pool) != VK_SUCCESS) {
        return 0;
    }
    VkDescriptorSetAllocateInfo sets;
    memset(&sets, 0, sizeof sets);
    sets.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    sets.descriptorPool = gpu->desc_pool;
    sets.descriptorSetCount = 1;
    sets.pSetLayouts = &gpu->set_layout;
    if (v.vkAllocateDescriptorSets(gpu->device, &sets, &gpu->set) != VK_SUCCESS) {
        return 0;
    }
    VkDescriptorBufferInfo buffer;
    buffer.buffer = gpu->buffer;
    buffer.offset = 0;
    /* WHOLE_SIZE plus the dynamic offset selects each draw inside the ring. */
    buffer.range = VK_WHOLE_SIZE;
    VkDescriptorImageInfo image;
    image.sampler = gpu->sampler;
    image.imageView = gpu->font_view;
    image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet writes[2];
    memset(writes, 0, sizeof writes);
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = gpu->set;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
    writes[0].pBufferInfo = &buffer;
    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = gpu->set;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[1].pImageInfo = &image;
    v.vkUpdateDescriptorSets(gpu->device, 2, writes, 0, NULL);
    return 1;
}

static int create_sync(UcadGpu *gpu)
{
    VkCommandPoolCreateInfo pool;
    memset(&pool, 0, sizeof pool);
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = gpu->family;
    if (v.vkCreateCommandPool(gpu->device, &pool, NULL, &gpu->pool) != VK_SUCCESS) {
        fprintf(stderr, "ucad vulkan: command pool failed\n");
        return 0;
    }
    VkCommandBuffer buffers[UCAD_FRAMES];
    VkCommandBufferAllocateInfo alloc;
    memset(&alloc, 0, sizeof alloc);
    alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    alloc.commandPool = gpu->pool;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = UCAD_FRAMES;
    if (v.vkAllocateCommandBuffers(gpu->device, &alloc, buffers) != VK_SUCCESS) {
        return 0;
    }
    for (int i = 0; i < UCAD_FRAMES; i++) {
        gpu->frames[i].cmd = buffers[i];
        VkSemaphoreCreateInfo sem;
        memset(&sem, 0, sizeof sem);
        sem.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        VkFenceCreateInfo fence;
        memset(&fence, 0, sizeof fence);
        fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (v.vkCreateSemaphore(gpu->device, &sem, NULL, &gpu->frames[i].acquired) != VK_SUCCESS ||
            v.vkCreateSemaphore(gpu->device, &sem, NULL, &gpu->frames[i].rendered) != VK_SUCCESS ||
            v.vkCreateFence(gpu->device, &fence, NULL, &gpu->frames[i].fence) != VK_SUCCESS) {
            return 0;
        }
    }
    return 1;
}

static int pick_device(UcadGpu *gpu)
{
    uint32_t count = 0;
    if (v.vkEnumeratePhysicalDevices(gpu->instance, &count, NULL) != VK_SUCCESS || count == 0) {
        fprintf(stderr, "ucad vulkan: no physical device\n");
        return 0;
    }
    VkPhysicalDevice *devices = calloc(count, sizeof(*devices));
    if (!devices || v.vkEnumeratePhysicalDevices(gpu->instance, &count, devices) != VK_SUCCESS) {
        free(devices);
        return 0;
    }
    int found = 0;
    for (uint32_t i = 0; i < count && !found; i++) {
        uint32_t families = 0;
        v.vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &families, NULL);
        VkQueueFamilyProperties *props = calloc(families ? families : 1, sizeof(*props));
        if (!props) {
            continue;
        }
        v.vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &families, props);
        for (uint32_t q = 0; q < families; q++) {
            if (!(props[q].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
                continue;
            }
            VkBool32 present = VK_FALSE;
            v.vkGetPhysicalDeviceSurfaceSupportKHR(devices[i], q, gpu->surface, &present);
            if (!present) {
                continue;
            }
            gpu->physical = devices[i];
            gpu->family = q;
            VkPhysicalDeviceProperties info;
            v.vkGetPhysicalDeviceProperties(devices[i], &info);
            snprintf(gpu->device_name, sizeof gpu->device_name, "%s", info.deviceName);
            VkDeviceSize align = info.limits.minStorageBufferOffsetAlignment;
            gpu->align = align > 256 ? (size_t)align : 256;
            found = 1;
            break;
        }
        free(props);
    }
    free(devices);
    if (!found) {
        fprintf(stderr, "ucad vulkan: no queue supports both graphics and present\n");
    }
    return found;
}

void ucad_gpu_destroy(UcadGpu *gpu)
{
    if (!gpu) {
        return;
    }
    if (gpu->device && v.vkDeviceWaitIdle) {
        v.vkDeviceWaitIdle(gpu->device);
    }
    destroy_swapchain(gpu);
    if (gpu->device && v.vkDestroyPipeline) {
        if (gpu->solid) {
            v.vkDestroyPipeline(gpu->device, gpu->solid, NULL);
        }
        if (gpu->lines) {
            v.vkDestroyPipeline(gpu->device, gpu->lines, NULL);
        }
        if (gpu->tris) {
            v.vkDestroyPipeline(gpu->device, gpu->tris, NULL);
        }
        if (gpu->glyph) {
            v.vkDestroyPipeline(gpu->device, gpu->glyph, NULL);
        }
        if (gpu->layout) {
            v.vkDestroyPipelineLayout(gpu->device, gpu->layout, NULL);
        }
        if (gpu->pass) {
            v.vkDestroyRenderPass(gpu->device, gpu->pass, NULL);
        }
        if (gpu->desc_pool) {
            v.vkDestroyDescriptorPool(gpu->device, gpu->desc_pool, NULL);
        }
        if (gpu->set_layout) {
            v.vkDestroyDescriptorSetLayout(gpu->device, gpu->set_layout, NULL);
        }
        if (gpu->sampler) {
            v.vkDestroySampler(gpu->device, gpu->sampler, NULL);
        }
        if (gpu->font_view) {
            v.vkDestroyImageView(gpu->device, gpu->font_view, NULL);
        }
        if (gpu->font_image) {
            v.vkDestroyImage(gpu->device, gpu->font_image, NULL);
        }
        if (gpu->font_memory) {
            v.vkFreeMemory(gpu->device, gpu->font_memory, NULL);
        }
        if (gpu->mapped && gpu->buffer_memory && v.vkUnmapMemory) {
            v.vkUnmapMemory(gpu->device, gpu->buffer_memory);
            gpu->mapped = NULL;
        }
        if (gpu->buffer) {
            v.vkDestroyBuffer(gpu->device, gpu->buffer, NULL);
        }
        if (gpu->buffer_memory) {
            v.vkFreeMemory(gpu->device, gpu->buffer_memory, NULL);
        }
        for (int i = 0; i < UCAD_FRAMES; i++) {
            if (gpu->frames[i].acquired) {
                v.vkDestroySemaphore(gpu->device, gpu->frames[i].acquired, NULL);
            }
            if (gpu->frames[i].rendered) {
                v.vkDestroySemaphore(gpu->device, gpu->frames[i].rendered, NULL);
            }
            if (gpu->frames[i].fence) {
                v.vkDestroyFence(gpu->device, gpu->frames[i].fence, NULL);
            }
        }
        if (gpu->pool) {
            v.vkDestroyCommandPool(gpu->device, gpu->pool, NULL);
        }
    }
    if (gpu->device && v.vkDestroyDevice) {
        v.vkDestroyDevice(gpu->device, NULL);
    }
    if (gpu->surface && v.vkDestroySurfaceKHR) {
        v.vkDestroySurfaceKHR(gpu->instance, gpu->surface, NULL);
    }
    if (gpu->instance && v.vkDestroyInstance) {
        v.vkDestroyInstance(gpu->instance, NULL);
    }
    free(gpu);
}

int ucad_gpu_create(UcadNative *native, UcadGpu **out)
{
    if (!native || !native->display || !native->window || !out) {
        return 0;
    }
    if (!open_loader() || !vulkan_version_ok()) {
        return 0;
    }
    UcadGpu *gpu = calloc(1, sizeof(*gpu));
    if (!gpu) {
        return 0;
    }
    gpu->instance = create_instance(1);
    if (!gpu->instance || !load_instance_fns(gpu->instance, 1)) {
        ucad_gpu_destroy(gpu);
        return 0;
    }
#ifdef _WIN32
    VkWin32SurfaceCreateInfoKHR surface;
    memset(&surface, 0, sizeof surface);
    surface.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
    surface.hinstance = (HINSTANCE)native->display;
    surface.hwnd = (HWND)(uintptr_t)native->window;
    if (v.vkCreateWin32SurfaceKHR(gpu->instance, &surface, NULL, &gpu->surface) != VK_SUCCESS) {
        fprintf(stderr, "ucad vulkan: win32 surface failed\n");
        ucad_gpu_destroy(gpu);
        return 0;
    }
#else
    VkXlibSurfaceCreateInfoKHR surface;
    memset(&surface, 0, sizeof surface);
    surface.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
    surface.dpy = native->display;
    surface.window = (Window)native->window;
    if (v.vkCreateXlibSurfaceKHR(gpu->instance, &surface, NULL, &gpu->surface) != VK_SUCCESS) {
        fprintf(stderr, "ucad vulkan: xlib surface failed\n");
        ucad_gpu_destroy(gpu);
        return 0;
    }
#endif
    if (!pick_device(gpu)) {
        ucad_gpu_destroy(gpu);
        return 0;
    }
    v.vkGetPhysicalDeviceMemoryProperties(gpu->physical, &gpu->mem);
    float priority = 1.0f;
    VkDeviceQueueCreateInfo queue;
    memset(&queue, 0, sizeof queue);
    queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue.queueFamilyIndex = gpu->family;
    queue.queueCount = 1;
    queue.pQueuePriorities = &priority;
    const char *swap = "VK_KHR_swapchain";
    VkDeviceCreateInfo device;
    memset(&device, 0, sizeof device);
    device.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    device.queueCreateInfoCount = 1;
    device.pQueueCreateInfos = &queue;
    device.enabledExtensionCount = 1;
    device.ppEnabledExtensionNames = &swap;
    if (v.vkCreateDevice(gpu->physical, &device, NULL, &gpu->device) != VK_SUCCESS ||
        !load_device_fns(gpu->device)) {
        fprintf(stderr, "ucad vulkan: device create failed\n");
        ucad_gpu_destroy(gpu);
        return 0;
    }
    v.vkGetDeviceQueue(gpu->device, gpu->family, 0, &gpu->queue);
    gpu->width = native->width_px;
    gpu->height = native->height_px;
    gpu->dirty = 1;
    if (!create_sync(gpu) || !ensure_swapchain(gpu)) {
        ucad_gpu_destroy(gpu);
        return 0;
    }
    VkDeviceSize ring = (VkDeviceSize)UCAD_FRAMES * (VkDeviceSize)UCAD_FRAME_BYTES;
    if (!make_buffer(gpu, ring, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &gpu->buffer,
                     &gpu->buffer_memory, &gpu->mapped) ||
        !upload_font(gpu) || !build_descriptors(gpu) || !build_pipelines(gpu)) {
        fprintf(stderr, "ucad vulkan: draw state failed\n");
        ucad_gpu_destroy(gpu);
        return 0;
    }
    *out = gpu;
    return 1;
}

void ucad_gpu_resize(UcadGpu *gpu, uint32_t width_px, uint32_t height_px, float scale)
{
    (void)scale;
    if (!gpu) {
        return;
    }
    if (width_px == gpu->width && height_px == gpu->height && gpu->swapchain) {
        return;
    }
    gpu->width = width_px;
    gpu->height = height_px;
    gpu->dirty = 1;
}

static size_t align_up(size_t value, size_t alignment)
{
    if (alignment == 0) {
        return value;
    }
    return (value + alignment - 1) & ~(alignment - 1);
}

static void *bump(UcadGpu *gpu, size_t bytes, size_t *offset)
{
    size_t region = (size_t)gpu->frame * UCAD_FRAME_BYTES;
    size_t at = align_up(gpu->bump, gpu->align);
    if (at + bytes > region + UCAD_FRAME_BYTES) {
        return NULL;
    }
    gpu->bump = at + bytes;
    *offset = at;
    return (uint8_t *)gpu->mapped + at;
}

static void bind_draw(UcadGpu *gpu, VkPipeline pipeline, size_t offset)
{
    uint32_t dynamic = (uint32_t)offset;
    v.vkCmdBindPipeline(gpu->frames[gpu->frame].cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    v.vkCmdBindDescriptorSets(gpu->frames[gpu->frame].cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gpu->layout, 0, 1,
                              &gpu->set, 1, &dynamic);
    Pc pc;
    pc.fb[0] = (float)gpu->width;
    pc.fb[1] = (float)gpu->height;
    pc.fb[2] = -1.0f;
    pc.fb[3] = 0.0f;
    v.vkCmdPushConstants(gpu->frames[gpu->frame].cmd, gpu->layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof pc, &pc);
}

int ucad_gpu_begin(UcadGpu *gpu, UcadColor clear)
{
    if (!gpu || gpu->width == 0 || gpu->height == 0) {
        return 0;
    }
    for (int attempt = 0; attempt < 2; attempt++) {
        if (gpu->dirty || !gpu->swapchain) {
            if (!ensure_swapchain(gpu)) {
                return 0;
            }
        }
        GpuFrame *frame = &gpu->frames[gpu->frame];
        v.vkWaitForFences(gpu->device, 1, &frame->fence, VK_TRUE, UINT64_MAX);
        uint32_t image = 0;
        VkResult acquired = v.vkAcquireNextImageKHR(gpu->device, gpu->swapchain, UINT64_MAX, frame->acquired,
                                                    VK_NULL_HANDLE, &image);
        if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
            gpu->dirty = 1;
            continue;
        }
        if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR) {
            fprintf(stderr, "ucad vulkan: acquire failed (%d)\n", (int)acquired);
            return 0;
        }
        if (acquired == VK_SUBOPTIMAL_KHR) {
            gpu->dirty = 1;
        }
        v.vkResetFences(gpu->device, 1, &frame->fence);
        v.vkResetCommandBuffer(frame->cmd, 0);
        VkCommandBufferBeginInfo begin;
        memset(&begin, 0, sizeof begin);
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (v.vkBeginCommandBuffer(frame->cmd, &begin) != VK_SUCCESS) {
            v.vkDestroyFence(gpu->device, frame->fence, NULL);
            VkFenceCreateInfo fence;
            memset(&fence, 0, sizeof fence);
            fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
            frame->fence = VK_NULL_HANDLE;
            v.vkCreateFence(gpu->device, &fence, NULL, &frame->fence);
            return 0;
        }
        VkClearValue clear_value;
        memset(&clear_value, 0, sizeof clear_value);
        clear_value.color.float32[0] = clear.r;
        clear_value.color.float32[1] = clear.g;
        clear_value.color.float32[2] = clear.b;
        clear_value.color.float32[3] = clear.a;
        VkRenderPassBeginInfo pass;
        memset(&pass, 0, sizeof pass);
        pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        pass.renderPass = gpu->pass;
        pass.framebuffer = gpu->images[image].framebuffer;
        pass.renderArea.extent.width = gpu->width;
        pass.renderArea.extent.height = gpu->height;
        pass.clearValueCount = 1;
        pass.pClearValues = &clear_value;
        v.vkCmdBeginRenderPass(frame->cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);
        VkViewport viewport;
        viewport.x = 0.0f;
        viewport.y = 0.0f;
        viewport.width = (float)gpu->width;
        viewport.height = (float)gpu->height;
        viewport.minDepth = 0.0f;
        viewport.maxDepth = 1.0f;
        v.vkCmdSetViewport(frame->cmd, 0, 1, &viewport);
        VkRect2D scissor;
        scissor.offset.x = 0;
        scissor.offset.y = 0;
        scissor.extent.width = gpu->width;
        scissor.extent.height = gpu->height;
        v.vkCmdSetScissor(frame->cmd, 0, 1, &scissor);
        gpu->image_index = image;
        gpu->bump = (size_t)gpu->frame * UCAD_FRAME_BYTES;
        gpu->reject = 0;
        gpu->recording = 1;
        return 1;
    }
    return 0;
}

void ucad_gpu_scissor(UcadGpu *gpu, int x, int y, int w, int h)
{
    if (!gpu || !gpu->recording) {
        return;
    }
    if (w < 0 || h < 0) {
        gpu->reject = 0;
        x = 0;
        y = 0;
        w = (int)gpu->width;
        h = (int)gpu->height;
    } else {
        if (x < 0) {
            w += x;
            x = 0;
        }
        if (y < 0) {
            h += y;
            y = 0;
        }
        if (x + w > (int)gpu->width) {
            w = (int)gpu->width - x;
        }
        if (y + h > (int)gpu->height) {
            h = (int)gpu->height - y;
        }
        if (w <= 0 || h <= 0) {
            gpu->reject = 1;
            return;
        }
        gpu->reject = 0;
    }
    VkRect2D rect;
    rect.offset.x = x;
    rect.offset.y = y;
    rect.extent.width = (uint32_t)w;
    rect.extent.height = (uint32_t)h;
    v.vkCmdSetScissor(gpu->frames[gpu->frame].cmd, 0, 1, &rect);
}

void ucad_gpu_rects(UcadGpu *gpu, const UcadRect *rects, int count)
{
    if (!gpu || !gpu->recording || gpu->reject || count <= 0) {
        return;
    }
    size_t bytes = (size_t)count * sizeof(GpuQuad);
    size_t offset = 0;
    GpuQuad *dst = bump(gpu, bytes, &offset);
    if (!dst) {
        fprintf(stderr, "ucad vulkan: rect upload exceeds the frame buffer\n");
        return;
    }
    for (int i = 0; i < count; i++) {
        dst[i].box[0] = rects[i].x;
        dst[i].box[1] = rects[i].y;
        dst[i].box[2] = rects[i].w;
        dst[i].box[3] = rects[i].h;
        dst[i].uv[0] = 0.0f;
        dst[i].uv[1] = 0.0f;
        dst[i].uv[2] = 1.0f;
        dst[i].uv[3] = 1.0f;
        dst[i].color[0] = rects[i].color.r;
        dst[i].color[1] = rects[i].color.g;
        dst[i].color[2] = rects[i].color.b;
        dst[i].color[3] = rects[i].color.a;
        dst[i].edges[0] = rects[i].w;
        dst[i].edges[1] = 0.0f;
        dst[i].edges[2] = 0.0f;
        dst[i].edges[3] = rects[i].h;
    }
    bind_draw(gpu, gpu->solid, offset);
    v.vkCmdDraw(gpu->frames[gpu->frame].cmd, 6, (uint32_t)count, 0, 0);
}

void ucad_gpu_lines(UcadGpu *gpu, const UcadLine *lines, int count)
{
    if (!gpu || !gpu->recording || gpu->reject || count <= 0) {
        return;
    }
    size_t bytes = (size_t)count * 2 * sizeof(GpuLineV);
    size_t offset = 0;
    GpuLineV *dst = bump(gpu, bytes, &offset);
    if (!dst) {
        fprintf(stderr, "ucad vulkan: line upload exceeds the frame buffer\n");
        return;
    }
    for (int i = 0; i < count; i++) {
        dst[i * 2].xy[0] = lines[i].x0;
        dst[i * 2].xy[1] = lines[i].y0;
        dst[i * 2 + 1].xy[0] = lines[i].x1;
        dst[i * 2 + 1].xy[1] = lines[i].y1;
        for (int vert = 0; vert < 2; vert++) {
            dst[i * 2 + vert].color[0] = lines[i].color.r;
            dst[i * 2 + vert].color[1] = lines[i].color.g;
            dst[i * 2 + vert].color[2] = lines[i].color.b;
            dst[i * 2 + vert].color[3] = lines[i].color.a;
        }
    }
    bind_draw(gpu, gpu->lines, offset);
    v.vkCmdDraw(gpu->frames[gpu->frame].cmd, (uint32_t)count * 2, 1, 0, 0);
}

void ucad_gpu_tris(UcadGpu *gpu, const UcadTri *tris, int count)
{
    if (!gpu || !gpu->recording || gpu->reject || count <= 0) {
        return;
    }
    size_t bytes = (size_t)count * 3 * sizeof(GpuLineV);
    size_t offset = 0;
    GpuLineV *dst = bump(gpu, bytes, &offset);
    if (!dst) {
        fprintf(stderr, "ucad vulkan: triangle upload exceeds the frame buffer\n");
        return;
    }
    for (int i = 0; i < count; i++) {
        dst[i * 3].xy[0] = tris[i].x0;
        dst[i * 3].xy[1] = tris[i].y0;
        dst[i * 3 + 1].xy[0] = tris[i].x1;
        dst[i * 3 + 1].xy[1] = tris[i].y1;
        dst[i * 3 + 2].xy[0] = tris[i].x2;
        dst[i * 3 + 2].xy[1] = tris[i].y2;
        for (int vert = 0; vert < 3; vert++) {
            dst[i * 3 + vert].color[0] = tris[i].color.r;
            dst[i * 3 + vert].color[1] = tris[i].color.g;
            dst[i * 3 + vert].color[2] = tris[i].color.b;
            dst[i * 3 + vert].color[3] = tris[i].color.a;
        }
    }
    bind_draw(gpu, gpu->tris, offset);
    v.vkCmdDraw(gpu->frames[gpu->frame].cmd, (uint32_t)count * 3, 1, 0, 0);
}

void ucad_gpu_glyphs(UcadGpu *gpu, const UcadGlyph *glyphs, int count)
{
    if (!gpu || !gpu->recording || gpu->reject || count <= 0) {
        return;
    }
    size_t bytes = (size_t)count * sizeof(GpuQuad);
    size_t offset = 0;
    GpuQuad *dst = bump(gpu, bytes, &offset);
    if (!dst) {
        fprintf(stderr, "ucad vulkan: glyph upload exceeds the frame buffer\n");
        return;
    }
    for (int i = 0; i < count; i++) {
        dst[i].box[0] = glyphs[i].x;
        dst[i].box[1] = glyphs[i].y;
        dst[i].box[2] = glyphs[i].w;
        dst[i].box[3] = glyphs[i].h;
        dst[i].uv[0] = glyphs[i].u0;
        dst[i].uv[1] = glyphs[i].v0;
        dst[i].uv[2] = glyphs[i].u1;
        dst[i].uv[3] = glyphs[i].v1;
        dst[i].color[0] = glyphs[i].color.r;
        dst[i].color[1] = glyphs[i].color.g;
        dst[i].color[2] = glyphs[i].color.b;
        dst[i].color[3] = glyphs[i].color.a;
        float c = cosf(glyphs[i].angle);
        float s = sinf(glyphs[i].angle);
        float shear = glyphs[i].shear;
        dst[i].edges[0] = c * glyphs[i].w;
        dst[i].edges[1] = -s * glyphs[i].w;
        dst[i].edges[2] = (s - shear * c) * glyphs[i].h;
        dst[i].edges[3] = (c + shear * s) * glyphs[i].h;
    }
    bind_draw(gpu, gpu->glyph, offset);
    v.vkCmdDraw(gpu->frames[gpu->frame].cmd, 6, (uint32_t)count, 0, 0);
}

void ucad_gpu_end(UcadGpu *gpu)
{
    if (!gpu || !gpu->recording) {
        return;
    }
    GpuFrame *frame = &gpu->frames[gpu->frame];
    v.vkCmdEndRenderPass(frame->cmd);
    v.vkEndCommandBuffer(frame->cmd);
    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit;
    memset(&submit, 0, sizeof submit);
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &frame->acquired;
    submit.pWaitDstStageMask = &wait_stage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &frame->cmd;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &frame->rendered;
    if (v.vkQueueSubmit(gpu->queue, 1, &submit, frame->fence) != VK_SUCCESS) {
        fprintf(stderr, "ucad vulkan: submit failed\n");
        v.vkDestroyFence(gpu->device, frame->fence, NULL);
        VkFenceCreateInfo fence;
        memset(&fence, 0, sizeof fence);
        fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        frame->fence = VK_NULL_HANDLE;
        v.vkCreateFence(gpu->device, &fence, NULL, &frame->fence);
        gpu->recording = 0;
        return;
    }
    VkPresentInfoKHR present;
    memset(&present, 0, sizeof present);
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &frame->rendered;
    present.swapchainCount = 1;
    present.pSwapchains = &gpu->swapchain;
    present.pImageIndices = &gpu->image_index;
    VkResult result = v.vkQueuePresentKHR(gpu->queue, &present);
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
        gpu->dirty = 1;
    } else if (result != VK_SUCCESS) {
        fprintf(stderr, "ucad vulkan: present failed (%d)\n", (int)result);
    }
    gpu->recording = 0;
    gpu->frame = (gpu->frame + 1) % UCAD_FRAMES;
}

void ucad_gpu_info(const UcadGpu *gpu, UcadGpuInfo *info)
{
    snprintf(info->backend, sizeof info->backend, "Vulkan");
    snprintf(info->device, sizeof info->device, "%s", gpu && gpu->device_name[0] ? gpu->device_name : "Vulkan");
}

int ucad_gpu_self_test(void)
{
    if (!open_loader() || !vulkan_version_ok()) {
        return 0;
    }
    VkInstance instance = create_instance(0);
    if (!instance || !load_instance_fns(instance, 0)) {
        if (instance && v.vkDestroyInstance) {
            v.vkDestroyInstance(instance, NULL);
        }
        return 0;
    }
    uint32_t count = 0;
    VkResult result = v.vkEnumeratePhysicalDevices(instance, &count, NULL);
    v.vkDestroyInstance(instance, NULL);
    if (result != VK_SUCCESS || count == 0) {
        fprintf(stderr, "ucad vulkan: no device for self-test\n");
        return 0;
    }
    return 1;
}
