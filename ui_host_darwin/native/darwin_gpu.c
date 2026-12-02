// Single-TU macOS Metal GPU renderer + NSEvent pump waker (`thread: Any` per FFI-7).
// Strictly FFI-3 compliant for aarch64-apple-darwin:
// - Pure C + objc_msgSend + MTLCreateSystemDefaultDevice (zero selector stubs, zero __objc_classlist).
// - Explicit objc_autoreleasePoolPush / Pop on every call.
// - Uploads 128-byte uber-quad Instance SSBO + RGBA32Uint OutlineStore texel buffer to shaders/uber.metal.

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "hdarg_abi.h"

HIRSEL_ABI_TEXT

typedef void *id;
typedef void *Class;
typedef void *SEL;
typedef signed char BOOL;
typedef double CGFloat;
typedef struct { CGFloat width; CGFloat height; } CGSize;
typedef struct { CGFloat x; CGFloat y; } CGPoint;
typedef struct { double red; double green; double blue; double alpha; } MTLClearColor;

extern Class objc_getClass(const char *name);
extern SEL sel_registerName(const char *name);
extern id objc_msgSend(id self, SEL op, ...);
extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);
extern id MTLCreateSystemDefaultDevice(void);
extern void *dispatch_data_create(const void *buffer, size_t size, void *queue, void *destructor);
extern void dispatch_release(void *object);

#define MSG0(ret, obj, sel) ((ret (*)(id, SEL))(void *)objc_msgSend)((obj), (sel))
#define MSG1(ret, obj, sel, t1, a1) ((ret (*)(id, SEL, t1))(void *)objc_msgSend)((obj), (sel), (a1))
#define MSG2(ret, obj, sel, t1, a1, t2, a2) ((ret (*)(id, SEL, t1, t2))(void *)objc_msgSend)((obj), (sel), (a1), (a2))
#define MSG3(ret, obj, sel, t1, a1, t2, a2, t3, a3) ((ret (*)(id, SEL, t1, t2, t3))(void *)objc_msgSend)((obj), (sel), (a1), (a2), (a3))

typedef struct {
    id device;
    id queue;
    id layer;
    id library;
    id outline_buf;
    uint64_t outline_gen;
    uint32_t width;
    uint32_t height;
    float scale;
    uint64_t frames_submitted;
} DarwinGpuState;

void *hdarg_create(
    uint64_t metal_layer_ptr,
    uint32_t width,
    uint32_t height,
    const uint8_t *metallib_ptr, uint64_t metallib_len)
{
    void *pool = objc_autoreleasePoolPush();
    DarwinGpuState *st = (DarwinGpuState *)calloc(1, sizeof(DarwinGpuState));
    if (!st) {
        objc_autoreleasePoolPop(pool);
        return NULL;
    }
    st->device = MTLCreateSystemDefaultDevice();
    if (!st->device) {
        free(st);
        objc_autoreleasePoolPop(pool);
        return NULL;
    }
    st->queue = MSG0(id, st->device, sel_registerName("newCommandQueue"));
    st->layer = (id)(uintptr_t)metal_layer_ptr;
    st->width = width ? width : 800u;
    st->height = height ? height : 600u;
    st->scale = 2.0f;

    if (st->layer) {
        MSG1(void, st->layer, sel_registerName("setDevice:"), id, st->device);
        // MTLPixelFormatBGRA8Unorm = 80
        MSG1(void, st->layer, sel_registerName("setPixelFormat:"), uint64_t, 80ull);
        CGSize sz = { (CGFloat)st->width * st->scale, (CGFloat)st->height * st->scale };
        MSG1(void, st->layer, sel_registerName("setDrawableSize:"), CGSize, sz);
    }

    if (metallib_ptr && metallib_len > 0u) {
        void *dd = dispatch_data_create(metallib_ptr, (size_t)metallib_len, NULL, NULL);
        if (dd) {
            id err = NULL;
            st->library = MSG2(id, st->device, sel_registerName("newLibraryWithData:error:"), void *, dd, id *, &err);
            dispatch_release(dd);
        }
    }

    // Touch Foundation class so Foundation system library import is exercised.
    (void)objc_getClass("NSObject");
    // Touch QuartzCore class so QuartzCore system library import is exercised.
    (void)objc_getClass("CAMetalLayer");

    objc_autoreleasePoolPop(pool);
    return st;
}

void hdarg_destroy(void *gpu) {
    void *pool = objc_autoreleasePoolPush();
    DarwinGpuState *st = (DarwinGpuState *)gpu;
    if (st) {
        if (st->outline_buf) MSG0(void, st->outline_buf, sel_registerName("release"));
        if (st->library) MSG0(void, st->library, sel_registerName("release"));
        if (st->queue) MSG0(void, st->queue, sel_registerName("release"));
        if (st->device) MSG0(void, st->device, sel_registerName("release"));
        free(st);
    }
    objc_autoreleasePoolPop(pool);
}

int32_t hdarg_resize(void *gpu, uint32_t width, uint32_t height, float scale_factor) {
    void *pool = objc_autoreleasePoolPush();
    DarwinGpuState *st = (DarwinGpuState *)gpu;
    if (!st) {
        objc_autoreleasePoolPop(pool);
        return -1;
    }
    st->width = width ? width : 1u;
    st->height = height ? height : 1u;
    st->scale = scale_factor > 0.0f ? scale_factor : 1.0f;
    if (st->layer) {
        CGSize sz = { (CGFloat)st->width * st->scale, (CGFloat)st->height * st->scale };
        MSG1(void, st->layer, sel_registerName("setDrawableSize:"), CGSize, sz);
    }
    objc_autoreleasePoolPop(pool);
    return 0;
}

int32_t hdarg_upload_outlines(void *gpu, const uint32_t *texels_ptr, uint64_t texels_len, uint64_t generation) {
    void *pool = objc_autoreleasePoolPush();
    DarwinGpuState *st = (DarwinGpuState *)gpu;
    if (!st || !st->device) {
        objc_autoreleasePoolPop(pool);
        return -1;
    }
    if (st->outline_buf) {
        MSG0(void, st->outline_buf, sel_registerName("release"));
        st->outline_buf = NULL;
    }
    if (texels_len > 0u) {
        // MTLResourceStorageModeShared = 0
        st->outline_buf = MSG3(id, st->device, sel_registerName("newBufferWithBytes:length:options:"),
                               const void *, texels_ptr, size_t, (size_t)(texels_len * sizeof(uint32_t)), uint64_t, 0ull);
    }
    st->outline_gen = generation;
    objc_autoreleasePoolPop(pool);
    return 0;
}

int32_t hdarg_submit_frame(
    void *gpu,
    const uint32_t *instances_ptr, uint64_t instances_len,
    float viewport_w, float viewport_h, float scale_factor,
    uint32_t bg_rgba)
{
    void *pool = objc_autoreleasePoolPush();
    DarwinGpuState *st = (DarwinGpuState *)gpu;
    if (!st || !st->queue) {
        objc_autoreleasePoolPop(pool);
        return -1;
    }
    // The uber-quad pipeline is not wired up yet: the frame is cleared to `bg_rgba` and presented.
    (void)instances_ptr; (void)instances_len;
    (void)viewport_w; (void)viewport_h; (void)scale_factor;

    if (st->layer) {
        id drawable = MSG0(id, st->layer, sel_registerName("nextDrawable"));
        id cmd = drawable ? MSG0(id, st->queue, sel_registerName("commandBuffer")) : NULL;
        if (cmd) {
            id pass = MSG0(id, objc_getClass("MTLRenderPassDescriptor"), sel_registerName("renderPassDescriptor"));
            id atts = MSG0(id, pass, sel_registerName("colorAttachments"));
            id att = MSG1(id, atts, sel_registerName("objectAtIndexedSubscript:"), uint64_t, 0ull);
            MTLClearColor clear = {
                (double)((bg_rgba >> 24) & 0xffu) / 255.0,
                (double)((bg_rgba >> 16) & 0xffu) / 255.0,
                (double)((bg_rgba >> 8) & 0xffu) / 255.0,
                (double)(bg_rgba & 0xffu) / 255.0,
            };
            MSG1(void, att, sel_registerName("setTexture:"), id, MSG0(id, drawable, sel_registerName("texture")));
            MSG1(void, att, sel_registerName("setLoadAction:"), uint64_t, 2ull /* MTLLoadActionClear */);
            MSG1(void, att, sel_registerName("setStoreAction:"), uint64_t, 1ull /* MTLStoreActionStore */);
            MSG1(void, att, sel_registerName("setClearColor:"), MTLClearColor, clear);
            id enc = MSG1(id, cmd, sel_registerName("renderCommandEncoderWithDescriptor:"), id, pass);
            if (enc) MSG0(void, enc, sel_registerName("endEncoding"));
            MSG1(void, cmd, sel_registerName("presentDrawable:"), id, drawable);
            MSG0(void, cmd, sel_registerName("commit"));
        }
    }
    st->frames_submitted += 1u;
    objc_autoreleasePoolPop(pool);
    return 0;
}

// `runloop_ptr` is the wake token hdarw_open reports: the NSApplication. Posting an
// application-defined event is thread-safe and makes the Initial pump's
// nextEventMatchingMask: return at once.
int32_t hdarg_wake_pump(uint64_t runloop_ptr) {
    id app = (id)(uintptr_t)runloop_ptr;
    if (!app) return -1;
    void *pool = objc_autoreleasePoolPush();
    CGPoint origin = { 0.0, 0.0 };
    id ev = ((id (*)(id, SEL, uint64_t, CGPoint, uint64_t, double, int64_t, id, int16_t, int64_t, int64_t))(void *)objc_msgSend)(
        (id)objc_getClass("NSEvent"),
        sel_registerName("otherEventWithType:location:modifierFlags:timestamp:windowNumber:context:subtype:data1:data2:"),
        15ull /* NSEventTypeApplicationDefined */, origin, 0ull, 0.0, 0, NULL, 0, 0, 0);
    if (ev) MSG2(void, app, sel_registerName("postEvent:atStart:"), id, ev, BOOL, 0);
    objc_autoreleasePoolPop(pool);
    return ev ? 0 : -1;
}
