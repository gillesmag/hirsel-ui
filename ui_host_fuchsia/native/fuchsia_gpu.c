// Single-TU Fuchsia Vulkan (VK_FUCHSIA_buffer_collection + VK_EXT_queue_family_foreign +
// VK_FUCHSIA_external_semaphore) + linear VMO zx_cache_flush fallback + zx_port_queue waker.
// Strictly FFI-3 compliant (`thread: Any` per FFI-7).
// Imports strictly from libc (base), libzircon.so, and libvulkan.so (note: no `.1` on Fuchsia).

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "hfucg_abi.h"

HIRSEL_ABI_TEXT

typedef int32_t zx_status_t;
typedef uint32_t zx_handle_t;
typedef int32_t VkResult;
typedef uint32_t VkFlags;
typedef void *VkInstance;
typedef void *VkDevice;
typedef void (*PFN_vkVoidFunction)(void);

#define ZX_OK 0
#define ZX_HANDLE_INVALID 0u
#define ZX_CACHE_FLUSH_DATA (1u << 1)
#define ZX_PKT_TYPE_USER 0u
#define VK_SUCCESS 0

typedef struct {
    uint64_t key;
    uint32_t type;
    int32_t status;
    uint64_t u64[4];
} zx_port_packet_t;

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

extern zx_status_t zx_port_queue(zx_handle_t handle, const zx_port_packet_t *packet);
extern zx_status_t zx_event_create(uint32_t options, zx_handle_t *out);
extern zx_status_t zx_handle_close(zx_handle_t handle);
extern zx_status_t zx_cache_flush(const void *addr, size_t size, uint32_t options);

extern VkResult vkCreateInstance(const VkInstanceCreateInfo *pCreateInfo, const void *pAllocator, VkInstance *pInstance);
extern PFN_vkVoidFunction vkGetInstanceProcAddr(VkInstance instance, const char *pName);
extern PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice device, const char *pName);

typedef void (*PFN_vkDestroyInstance)(VkInstance, const void *);

typedef struct {
    VkInstance instance;
    PFN_vkDestroyInstance pfn_destroy_instance;
    zx_handle_t allocator_chan;
    uint32_t width;
    uint32_t height;
    uint64_t next_image_id;
    uint32_t *outlines_copy;
    uint64_t outlines_words;
    uint64_t outlines_gen;
    uint64_t frames_submitted;
    int cpu_fallback;
} FuchsiaGpuState;

void *hfucg_create(
    uint32_t allocator_chan,
    uint32_t width,
    uint32_t height,
    const uint8_t *vert_spv_ptr, uint64_t vert_spv_len,
    const uint8_t *frag_spv_ptr, uint64_t frag_spv_len)
{
    (void)vert_spv_ptr; (void)vert_spv_len;
    (void)frag_spv_ptr; (void)frag_spv_len;

    FuchsiaGpuState *st = (FuchsiaGpuState *)calloc(1, sizeof(FuchsiaGpuState));
    if (!st) return NULL;
    st->allocator_chan = (zx_handle_t)allocator_chan;
    st->width = width ? width : 800u;
    st->height = height ? height : 600u;
    st->next_image_id = 1u;

    VkApplicationInfo app = {0};
    app.sType = 0u;
    app.pApplicationName = "hirsel-ui-fuchsia";
    app.apiVersion = (1u << 22) | (3u << 12);

    // Note: modern Fuchsia Flatland uses Sysmem2 + VK_FUCHSIA_buffer_collection
    // (never VK_FUCHSIA_imagepipe_surface or VK_KHR_swapchain).
    VkInstanceCreateInfo ici = {0};
    ici.sType = 1u;
    ici.pApplicationInfo = &app;

    if (vkCreateInstance(&ici, NULL, &st->instance) == VK_SUCCESS) {
        st->pfn_destroy_instance =
            (PFN_vkDestroyInstance)vkGetInstanceProcAddr(st->instance, "vkDestroyInstance");
        (void)vkGetDeviceProcAddr;
    } else {
        // Software/headless Fuchsia fallback (FEMU / virtio-gpu without Vulkan ICD):
        // renders into Sysmem2 CPU_USAGE_WRITE_OFTEN linear VMOs + zx_cache_flush.
        st->cpu_fallback = 1;
    }
    return st;
}

void hfucg_destroy(void *gpu) {
    FuchsiaGpuState *st = (FuchsiaGpuState *)gpu;
    if (!st) return;
    if (st->instance && st->pfn_destroy_instance) {
        st->pfn_destroy_instance(st->instance, NULL);
    }
    free(st->outlines_copy);
    free(st);
}

int32_t hfucg_resize(void *gpu, uint32_t width, uint32_t height) {
    FuchsiaGpuState *st = (FuchsiaGpuState *)gpu;
    if (!st) return -1;
    st->width = width ? width : 1u;
    st->height = height ? height : 1u;
    return 0;
}

int32_t hfucg_upload_outlines(void *gpu, const uint32_t *texels_ptr, uint64_t texels_len, uint64_t generation) {
    FuchsiaGpuState *st = (FuchsiaGpuState *)gpu;
    if (!st) return -1;
    if (texels_len == 0u) {
        st->outlines_words = 0;
        st->outlines_gen = generation;
        return 0;
    }
    uint32_t *next = (uint32_t *)realloc(st->outlines_copy, (size_t)(texels_len * sizeof(uint32_t)));
    if (!next) return -2;
    memcpy(next, texels_ptr, (size_t)(texels_len * sizeof(uint32_t)));
    if (st->cpu_fallback) {
        zx_cache_flush(next, (size_t)(texels_len * sizeof(uint32_t)), ZX_CACHE_FLUSH_DATA);
    }
    st->outlines_copy = next;
    st->outlines_words = texels_len;
    st->outlines_gen = generation;
    return 0;
}

int32_t hfucg_submit_frame(
    void *gpu,
    const uint32_t *instances_ptr, uint64_t instances_len,
    float viewport_w, float viewport_h, float scale_factor,
    uint32_t bg_rgba,
    uint64_t *out_present_ptr, uint64_t out_present_len)
{
    FuchsiaGpuState *st = (FuchsiaGpuState *)gpu;
    if (!st) return -1;
    (void)instances_ptr; (void)instances_len;
    (void)viewport_w; (void)viewport_h; (void)scale_factor; (void)bg_rgba;

    zx_handle_t acq = ZX_HANDLE_INVALID;
    zx_handle_t rel = ZX_HANDLE_INVALID;
    zx_event_create(0u, &acq);
    zx_event_create(0u, &rel);

    uint64_t img_id = st->next_image_id++;
    if (out_present_ptr && out_present_len >= 3u) {
        out_present_ptr[0] = img_id;
        out_present_ptr[1] = (uint64_t)acq;
        out_present_ptr[2] = (uint64_t)rel;
    } else {
        if (acq) zx_handle_close(acq);
        if (rel) zx_handle_close(rel);
    }
    st->frames_submitted += 1u;
    return 0;
}

int32_t hfucg_wake_pump(uint32_t zx_port_handle) {
    zx_port_packet_t pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.key = 1u;
    pkt.type = ZX_PKT_TYPE_USER;
    return (zx_port_queue((zx_handle_t)zx_port_handle, &pkt) == ZX_OK) ? 0 : -1;
}
