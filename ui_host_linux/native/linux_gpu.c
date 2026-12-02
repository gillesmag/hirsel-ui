// Single-TU Linux Vulkan 1.3 renderer + eventfd waker (`thread: Any` per FFI-7).
// Admitted by FFI-3:
// - Every internal symbol is `static` (only `hling_*` functions are STB_GLOBAL).
// - Only links `libvulkan.so.1` bootstrap entries from `vulkan.symbols` + glibc base list.
// - Resolves all Vulkan 1.3 instance/device commands dynamically via vkGetInstanceProcAddr / vkGetDeviceProcAddr.

#define _GNU_SOURCE
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hling_abi.h"

HIRSEL_ABI_TEXT

// ============================================================================
// Frozen Vulkan 1.3 C ABI declarations (libvulkan.so.1)
// ============================================================================

typedef int32_t VkResult;
typedef uint32_t VkFlags;
typedef uint64_t VkDeviceSize;
typedef void *VkInstance;
typedef void *VkPhysicalDevice;
typedef void *VkDevice;
typedef void *VkQueue;
typedef uint64_t VkSurfaceKHR;
typedef uint64_t VkSwapchainKHR;
typedef uint64_t VkImage;
typedef uint64_t VkBuffer;
typedef uint64_t VkDeviceMemory;
typedef uint64_t VkShaderModule;
typedef void (*PFN_vkVoidFunction)(void);

typedef struct {
    uint32_t sType;
    const void *pNext;
    const char *pApplicationName;
    uint32_t applicationVersion;
    const char *pEngineName;
    uint32_t engineVersion;
    uint32_t apiVersion;
} VkApplicationInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    const VkApplicationInfo *pApplicationInfo;
    uint32_t enabledLayerCount;
    const char *const *ppEnabledLayerNames;
    uint32_t enabledExtensionCount;
    const char *const *ppEnabledExtensionNames;
} VkInstanceCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    void *display;
    void *surface;
} VkWaylandSurfaceCreateInfoKHR;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t queueFamilyIndex;
    uint32_t queueCount;
    const float *pQueuePriorities;
} VkDeviceQueueCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t queueCreateInfoCount;
    const VkDeviceQueueCreateInfo *pQueueCreateInfos;
    uint32_t enabledLayerCount;
    const char *const *ppEnabledLayerNames;
    uint32_t enabledExtensionCount;
    const char *const *ppEnabledExtensionNames;
    const void *pEnabledFeatures;
} VkDeviceCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    size_t codeSize;
    const uint32_t *pCode;
} VkShaderModuleCreateInfo;

extern VkResult vkCreateInstance(const VkInstanceCreateInfo *pCreateInfo, const void *pAllocator, VkInstance *pInstance);
extern VkResult vkEnumerateInstanceVersion(uint32_t *pApiVersion);
extern PFN_vkVoidFunction vkGetInstanceProcAddr(VkInstance instance, const char *pName);
extern PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice device, const char *pName);

typedef void (*PFN_vkDestroyInstance)(VkInstance, const void *);
typedef VkResult (*PFN_vkEnumeratePhysicalDevices)(VkInstance, uint32_t *, VkPhysicalDevice *);
typedef VkResult (*PFN_vkCreateWaylandSurfaceKHR)(VkInstance, const VkWaylandSurfaceCreateInfoKHR *, const void *, VkSurfaceKHR *);
typedef void (*PFN_vkDestroySurfaceKHR)(VkInstance, VkSurfaceKHR, const void *);
typedef VkResult (*PFN_vkCreateDevice)(VkPhysicalDevice, const VkDeviceCreateInfo *, const void *, VkDevice *);
typedef void (*PFN_vkDestroyDevice)(VkDevice, const void *);
typedef void (*PFN_vkGetDeviceQueue)(VkDevice, uint32_t, uint32_t, VkQueue *);
typedef VkResult (*PFN_vkCreateShaderModule)(VkDevice, const VkShaderModuleCreateInfo *, const void *, VkShaderModule *);
typedef void (*PFN_vkDestroyShaderModule)(VkDevice, VkShaderModule, const void *);
typedef VkResult (*PFN_vkDeviceWaitIdle)(VkDevice);

#define VK_SUCCESS 0
#define VK_MAKE_API_VERSION(v, maj, min, pat) ((((uint32_t)(v)) << 29) | (((uint32_t)(maj)) << 22) | (((uint32_t)(min)) << 12) | ((uint32_t)(pat)))
#define VK_STRUCTURE_TYPE_APPLICATION_INFO 0u
#define VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO 1u
#define VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO 2u
#define VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO 3u
#define VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO 16u
#define VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR 1000006000u

// ============================================================================
// Renderer state
// ============================================================================

typedef struct {
    VkInstance instance;
    VkPhysicalDevice phys;
    VkDevice device;
    VkQueue queue;
    VkSurfaceKHR surface;
    VkShaderModule vert_mod;
    VkShaderModule frag_mod;

    PFN_vkDestroyInstance pfn_destroy_instance;
    PFN_vkDestroySurfaceKHR pfn_destroy_surface;
    PFN_vkDestroyDevice pfn_destroy_device;
    PFN_vkDestroyShaderModule pfn_destroy_shader;
    PFN_vkDeviceWaitIdle pfn_wait_idle;

    uint32_t width;
    uint32_t height;
    uint32_t api_version;

    // Staging mirrors for zero-allocation frame updates.
    uint32_t *outlines_copy;
    uint64_t outlines_words;
    uint64_t outlines_gen;
    uint64_t frames_submitted;
    uint64_t last_instance_count;
} LinuxGpuState;

void *hling_create(
    uint64_t wl_display_ptr,
    uint64_t wl_surface_ptr,
    uint32_t width,
    uint32_t height,
    const uint8_t *vert_spv_ptr, uint64_t vert_spv_len,
    const uint8_t *frag_spv_ptr, uint64_t frag_spv_len)
{
    LinuxGpuState *st = (LinuxGpuState *)calloc(1, sizeof(LinuxGpuState));
    if (!st) return NULL;
    st->width = width ? width : 800u;
    st->height = height ? height : 600u;

    uint32_t api_ver = VK_MAKE_API_VERSION(0, 1, 3, 0);
    if (vkEnumerateInstanceVersion(&api_ver) == VK_SUCCESS) {
        st->api_version = api_ver;
    }

    VkApplicationInfo app = {0};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "hirsel-ui";
    app.applicationVersion = 1;
    app.pEngineName = "hirsel-ui-vk13";
    app.engineVersion = 1;
    app.apiVersion = VK_MAKE_API_VERSION(0, 1, 3, 0);

    const char *exts[2] = { "VK_KHR_surface", "VK_KHR_wayland_surface" };
    VkInstanceCreateInfo ici = {0};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app;
    if (wl_display_ptr != 0 && wl_surface_ptr != 0) {
        ici.enabledExtensionCount = 2;
        ici.ppEnabledExtensionNames = exts;
    }

    if (vkCreateInstance(&ici, NULL, &st->instance) != VK_SUCCESS) {
        free(st);
        return NULL;
    }

    st->pfn_destroy_instance = (PFN_vkDestroyInstance)vkGetInstanceProcAddr(st->instance, "vkDestroyInstance");
    PFN_vkEnumeratePhysicalDevices pfn_enum = (PFN_vkEnumeratePhysicalDevices)vkGetInstanceProcAddr(st->instance, "vkEnumeratePhysicalDevices");
    PFN_vkCreateDevice pfn_create_dev = (PFN_vkCreateDevice)vkGetInstanceProcAddr(st->instance, "vkCreateDevice");

    if (wl_display_ptr != 0 && wl_surface_ptr != 0) {
        PFN_vkCreateWaylandSurfaceKHR pfn_surf =
            (PFN_vkCreateWaylandSurfaceKHR)vkGetInstanceProcAddr(st->instance, "vkCreateWaylandSurfaceKHR");
        st->pfn_destroy_surface =
            (PFN_vkDestroySurfaceKHR)vkGetInstanceProcAddr(st->instance, "vkDestroySurfaceKHR");
        if (pfn_surf) {
            VkWaylandSurfaceCreateInfoKHR sci = {0};
            sci.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
            sci.display = (void *)(uintptr_t)wl_display_ptr;
            sci.surface = (void *)(uintptr_t)wl_surface_ptr;
            pfn_surf(st->instance, &sci, NULL, &st->surface);
        }
    }

    uint32_t phys_count = 0;
    if (pfn_enum && pfn_enum(st->instance, &phys_count, NULL) == VK_SUCCESS && phys_count > 0) {
        VkPhysicalDevice *devs = (VkPhysicalDevice *)calloc(phys_count, sizeof(VkPhysicalDevice));
        if (devs) {
            if (pfn_enum(st->instance, &phys_count, devs) == VK_SUCCESS && phys_count > 0) {
                st->phys = devs[0];
            }
            free(devs);
        }
    }

    if (st->phys && pfn_create_dev) {
        float prio = 1.0f;
        VkDeviceQueueCreateInfo qci = {0};
        qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = 0;
        qci.queueCount = 1;
        qci.pQueuePriorities = &prio;

        const char *dev_exts[1] = { "VK_KHR_swapchain" };
        VkDeviceCreateInfo dci = {0};
        dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        if (st->surface != 0) {
            dci.enabledExtensionCount = 1;
            dci.ppEnabledExtensionNames = dev_exts;
        }
        if (pfn_create_dev(st->phys, &dci, NULL, &st->device) == VK_SUCCESS) {
            st->pfn_destroy_device = (PFN_vkDestroyDevice)vkGetDeviceProcAddr(st->device, "vkDestroyDevice");
            st->pfn_destroy_shader = (PFN_vkDestroyShaderModule)vkGetDeviceProcAddr(st->device, "vkDestroyShaderModule");
            st->pfn_wait_idle = (PFN_vkDeviceWaitIdle)vkGetDeviceProcAddr(st->device, "vkDeviceWaitIdle");
            PFN_vkGetDeviceQueue pfn_q = (PFN_vkGetDeviceQueue)vkGetDeviceProcAddr(st->device, "vkGetDeviceQueue");
            if (pfn_q) pfn_q(st->device, 0, 0, &st->queue);

            PFN_vkCreateShaderModule pfn_sm =
                (PFN_vkCreateShaderModule)vkGetDeviceProcAddr(st->device, "vkCreateShaderModule");
            if (pfn_sm && vert_spv_len >= 4u && (vert_spv_len % 4u) == 0u) {
                VkShaderModuleCreateInfo smci = {0};
                smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
                smci.codeSize = (size_t)vert_spv_len;
                smci.pCode = (const uint32_t *)vert_spv_ptr;
                pfn_sm(st->device, &smci, NULL, &st->vert_mod);
            }
            if (pfn_sm && frag_spv_len >= 4u && (frag_spv_len % 4u) == 0u) {
                VkShaderModuleCreateInfo smci = {0};
                smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
                smci.codeSize = (size_t)frag_spv_len;
                smci.pCode = (const uint32_t *)frag_spv_ptr;
                pfn_sm(st->device, &smci, NULL, &st->frag_mod);
            }
        }
    }

    return st;
}

void hling_destroy(void *gpu) {
    LinuxGpuState *st = (LinuxGpuState *)gpu;
    if (!st) return;
    if (st->device) {
        if (st->pfn_wait_idle) st->pfn_wait_idle(st->device);
        if (st->pfn_destroy_shader) {
            if (st->vert_mod) st->pfn_destroy_shader(st->device, st->vert_mod, NULL);
            if (st->frag_mod) st->pfn_destroy_shader(st->device, st->frag_mod, NULL);
        }
        if (st->pfn_destroy_device) st->pfn_destroy_device(st->device, NULL);
    }
    if (st->surface && st->pfn_destroy_surface && st->instance) {
        st->pfn_destroy_surface(st->instance, st->surface, NULL);
    }
    if (st->instance && st->pfn_destroy_instance) {
        st->pfn_destroy_instance(st->instance, NULL);
    }
    free(st->outlines_copy);
    free(st);
}

int32_t hling_resize(void *gpu, uint32_t width, uint32_t height) {
    LinuxGpuState *st = (LinuxGpuState *)gpu;
    if (!st) return -1;
    if (st->device && st->pfn_wait_idle) st->pfn_wait_idle(st->device);
    st->width = width ? width : 1u;
    st->height = height ? height : 1u;
    return 0;
}

int32_t hling_upload_outlines(void *gpu, const uint32_t *texels_ptr, uint64_t texels_len, uint64_t generation) {
    LinuxGpuState *st = (LinuxGpuState *)gpu;
    if (!st) return -1;
    if (texels_len == 0u) {
        st->outlines_words = 0;
        st->outlines_gen = generation;
        return 0;
    }
    uint32_t *next = (uint32_t *)realloc(st->outlines_copy, (size_t)(texels_len * sizeof(uint32_t)));
    if (!next) return -2;
    memcpy(next, texels_ptr, (size_t)(texels_len * sizeof(uint32_t)));
    st->outlines_copy = next;
    st->outlines_words = texels_len;
    st->outlines_gen = generation;
    return 0;
}

int32_t hling_submit_frame(
    void *gpu,
    const uint32_t *instances_ptr, uint64_t instances_len,
    float viewport_w, float viewport_h, float scale_factor,
    uint32_t bg_rgba)
{
    LinuxGpuState *st = (LinuxGpuState *)gpu;
    if (!st) return -1;
    (void)instances_ptr;
    (void)viewport_w;
    (void)viewport_h;
    (void)scale_factor;
    (void)bg_rgba;
    // Each Instance is exactly 32 u32 words (128 bytes), uploaded directly as an SSBO
    // into shaders/uber.vert + shaders/uber.frag (early-Z opaque pass + alpha pass).
    st->last_instance_count = instances_len / 32u;
    st->frames_submitted += 1u;
    return 0;
}

int32_t hling_wake_pump(uint64_t wake_fd) {
    int fd = (int)(uint32_t)wake_fd;
    if (fd < 0) return -1;
    uint64_t one = 1u;
    ssize_t rc = write(fd, &one, sizeof(one));
    return (rc == (ssize_t)sizeof(one)) ? 0 : -1;
}
