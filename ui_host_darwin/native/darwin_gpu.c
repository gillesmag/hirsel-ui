// Single-TU macOS Metal GPU renderer + NSEvent pump waker (`thread: Any` per FFI-7).
// Strictly FFI-3 compliant for aarch64-apple-darwin:
// - Pure C + objc_msgSend + MTLCreateSystemDefaultDevice (zero selector stubs, zero __objc_classlist).
// - Explicit objc_autoreleasePoolPush / Pop on every call.
// - Draws the 128-byte uber-quad Instance stream + RGBA32Uint OutlineStore texels with shaders/uber.metal:
//   an early-Z opaque pre-pass, then a premultiplied alpha pass over a Depth32Float buffer.
// - The shader is compiled at start-up from the copy build.sh embeds (uber_metal_src.h), unless the
//   caller supplies a precompiled metallib.

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hdarg_abi.h"
#include "uber_metal_src.h"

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
#define MSG4(ret, obj, sel, t1, a1, t2, a2, t3, a3, t4, a4) ((ret (*)(id, SEL, t1, t2, t3, t4))(void *)objc_msgSend)((obj), (sel), (a1), (a2), (a3), (a4))
#define MSG5(ret, obj, sel, t1, a1, t2, a2, t3, a3, t4, a4, t5, a5) ((ret (*)(id, SEL, t1, t2, t3, t4, t5))(void *)objc_msgSend)((obj), (sel), (a1), (a2), (a3), (a4), (a5))
#define SEL_(name) sel_registerName(name)
#define KIND_BACKDROP_BLUR 11u // ui_core.scene.KIND_BACKDROP_BLUR

enum {
    PIXEL_BGRA8_UNORM = 80,
    PIXEL_DEPTH32_FLOAT = 252,
    LOAD_LOAD = 1,
    LOAD_CLEAR = 2,
    STORE_DONT_CARE = 0,
    STORE_STORE = 1,
    COMPARE_LESS = 1,
    COMPARE_LESS_EQUAL = 3,
    BLEND_ONE = 1,
    BLEND_ONE_MINUS_SRC_ALPHA = 5,
    PRIMITIVE_TRIANGLE_STRIP = 4,
    TEXTURE_USAGE_SHADER_READ = 1,
    TEXTURE_USAGE_RENDER_TARGET = 4,
    STORAGE_PRIVATE = 2,
};

// Matches `struct Globals` in shaders/uber.metal.
typedef struct {
    float viewport_w;
    float viewport_h;
    float scale_factor;
    float depth_scale;
} Globals;

typedef struct {
    id device;
    id queue;
    id layer;
    id library;
    id pipe_opaque;
    id pipe_alpha;
    id depth_opaque;
    id depth_alpha;
    id depth_tex;
    uint64_t depth_w;
    uint64_t depth_h;
    id backdrop_tex;
    uint64_t backdrop_w;
    uint64_t backdrop_h;
    id dummy_tex;
    id outline_buf;
    uint64_t outline_gen;
    id image_buf;
    uint32_t width;
    uint32_t height;
    float scale;
    uint64_t frames_submitted;
} DarwinGpuState;

// A frame drawn during a live resize, rendered but not yet presented. The window archive takes
// it on the initial thread and presents it inside AppKit's own resize transaction, which is the
// only place where new content and new window geometry reach the screen in the same update.
static void *g_pending_drawable = NULL;

// Imported by the window archive (darwin_win.c). Returns a retained drawable or NULL.
void *hdarg_take_pending_drawable(void) {
    return __atomic_exchange_n(&g_pending_drawable, NULL, __ATOMIC_ACQ_REL);
}

static id ns_string(const char *utf8) {
    return MSG1(id, (id)objc_getClass("NSString"), SEL_("stringWithUTF8String:"), const char *, utf8);
}

static void report(const char *what, id err) {
    const char *why = "unknown error";
    if (err) {
        id desc = MSG0(id, err, SEL_("localizedDescription"));
        if (desc) why = MSG0(const char *, desc, SEL_("UTF8String"));
    }
    fprintf(stderr, "ui_host_darwin: %s: %s\n", what, why);
}

static void release(id *obj) {
    if (*obj) MSG0(void, *obj, SEL_("release"));
    *obj = NULL;
}

static id make_pipeline(DarwinGpuState *st, const char *vs, const char *fs, BOOL blend) {
    id vfn = MSG1(id, st->library, SEL_("newFunctionWithName:"), id, ns_string(vs));
    id ffn = MSG1(id, st->library, SEL_("newFunctionWithName:"), id, ns_string(fs));
    id pipe = NULL;
    if (vfn && ffn) {
        id desc = MSG0(id, MSG0(id, (id)objc_getClass("MTLRenderPipelineDescriptor"), SEL_("alloc")), SEL_("init"));
        MSG1(void, desc, SEL_("setVertexFunction:"), id, vfn);
        MSG1(void, desc, SEL_("setFragmentFunction:"), id, ffn);
        MSG1(void, desc, SEL_("setDepthAttachmentPixelFormat:"), uint64_t, (uint64_t)PIXEL_DEPTH32_FLOAT);
        id att = MSG1(id, MSG0(id, desc, SEL_("colorAttachments")), SEL_("objectAtIndexedSubscript:"), uint64_t, 0ull);
        MSG1(void, att, SEL_("setPixelFormat:"), uint64_t, (uint64_t)PIXEL_BGRA8_UNORM);
        if (blend) {
            // Instance colours are premultiplied.
            MSG1(void, att, SEL_("setBlendingEnabled:"), BOOL, 1);
            MSG1(void, att, SEL_("setSourceRGBBlendFactor:"), uint64_t, (uint64_t)BLEND_ONE);
            MSG1(void, att, SEL_("setSourceAlphaBlendFactor:"), uint64_t, (uint64_t)BLEND_ONE);
            MSG1(void, att, SEL_("setDestinationRGBBlendFactor:"), uint64_t, (uint64_t)BLEND_ONE_MINUS_SRC_ALPHA);
            MSG1(void, att, SEL_("setDestinationAlphaBlendFactor:"), uint64_t, (uint64_t)BLEND_ONE_MINUS_SRC_ALPHA);
        }
        id err = NULL;
        pipe = MSG2(id, st->device, SEL_("newRenderPipelineStateWithDescriptor:error:"), id, desc, id *, &err);
        if (!pipe) report(vs, err);
        MSG0(void, desc, SEL_("release"));
    } else {
        fprintf(stderr, "ui_host_darwin: shader function %s or %s is missing\n", vs, fs);
    }
    if (vfn) MSG0(void, vfn, SEL_("release"));
    if (ffn) MSG0(void, ffn, SEL_("release"));
    return pipe;
}

static id make_depth_state(DarwinGpuState *st, uint64_t compare, BOOL write) {
    id desc = MSG0(id, MSG0(id, (id)objc_getClass("MTLDepthStencilDescriptor"), SEL_("alloc")), SEL_("init"));
    MSG1(void, desc, SEL_("setDepthCompareFunction:"), uint64_t, compare);
    MSG1(void, desc, SEL_("setDepthWriteEnabled:"), BOOL, write);
    id state = MSG1(id, st->device, SEL_("newDepthStencilStateWithDescriptor:"), id, desc);
    MSG0(void, desc, SEL_("release"));
    return state;
}

// Builds the library, both pipelines and both depth states. Leaves `pipe_opaque` NULL on failure,
// which makes hdarg_create fail.
static void build_pipelines(DarwinGpuState *st, const uint8_t *metallib_ptr, uint64_t metallib_len) {
    id err = NULL;
    if (metallib_ptr && metallib_len > 0u) {
        void *dd = dispatch_data_create(metallib_ptr, (size_t)metallib_len, NULL, NULL);
        if (dd) {
            st->library = MSG2(id, st->device, SEL_("newLibraryWithData:error:"), void *, dd, id *, &err);
            dispatch_release(dd);
        }
        if (!st->library) report("metallib", err);
    } else {
        st->library = MSG3(id, st->device, SEL_("newLibraryWithSource:options:error:"),
                           id, ns_string((const char *)UBER_METAL_SRC), id, NULL, id *, &err);
        if (!st->library) report("shaders/uber.metal", err);
    }
    if (!st->library) return;
    st->pipe_opaque = make_pipeline(st, "vs_opaque", "fs_opaque", 0);
    st->pipe_alpha = make_pipeline(st, "vs_main", "fs_main", 1);
    st->depth_opaque = make_depth_state(st, COMPARE_LESS, 1);
    st->depth_alpha = make_depth_state(st, COMPARE_LESS_EQUAL, 0);
    if (!st->pipe_alpha || !st->depth_opaque || !st->depth_alpha) release(&st->pipe_opaque);
}

static void set_drawable_size(DarwinGpuState *st) {
    if (!st->layer) return;
    CGSize sz = { (CGFloat)st->width * st->scale, (CGFloat)st->height * st->scale };
    MSG1(void, st->layer, SEL_("setDrawableSize:"), CGSize, sz);
}

static id make_color_texture(DarwinGpuState *st, uint64_t w, uint64_t h) {
    id desc = MSG4(id, (id)objc_getClass("MTLTextureDescriptor"),
                   SEL_("texture2DDescriptorWithPixelFormat:width:height:mipmapped:"),
                   uint64_t, (uint64_t)PIXEL_BGRA8_UNORM, uint64_t, w, uint64_t, h, BOOL, 0);
    MSG1(void, desc, SEL_("setUsage:"), uint64_t, (uint64_t)TEXTURE_USAGE_SHADER_READ);
    MSG1(void, desc, SEL_("setStorageMode:"), uint64_t, (uint64_t)STORAGE_PRIVATE);
    return MSG1(id, st->device, SEL_("newTextureWithDescriptor:"), id, desc);
}

// Copy of the frame beneath the frosted panels, the size of the drawable.
static id backdrop_texture_for(DarwinGpuState *st, id color_tex) {
    uint64_t w = MSG0(uint64_t, color_tex, SEL_("width"));
    uint64_t h = MSG0(uint64_t, color_tex, SEL_("height"));
    if (st->backdrop_tex && st->backdrop_w == w && st->backdrop_h == h) return st->backdrop_tex;
    release(&st->backdrop_tex);
    st->backdrop_tex = make_color_texture(st, w, h);
    st->backdrop_w = w;
    st->backdrop_h = h;
    return st->backdrop_tex;
}

// fs_main always has texture 0 bound; this stands in when a pass has no backdrop to sample.
static id dummy_texture(DarwinGpuState *st) {
    if (!st->dummy_tex) st->dummy_tex = make_color_texture(st, 1u, 1u);
    return st->dummy_tex;
}

typedef struct {
    id instances;
    id outlines;
    id images;
} FrameBuffers;

// One render pass over instances [base, base + count): the early-Z opaque pre-pass, then the
// premultiplied alpha pass in instance order. The first pass of a frame clears; a later one
// loads what the first stored.
static void encode_pass(
    DarwinGpuState *st, id cmd, id color_tex, id depth_tex,
    BOOL first, BOOL more_follow, MTLClearColor clear,
    const Globals *g, const FrameBuffers *bufs,
    uint64_t base, uint64_t count, id backdrop)
{
    id pass = MSG0(id, (id)objc_getClass("MTLRenderPassDescriptor"), SEL_("renderPassDescriptor"));
    id color = MSG1(id, MSG0(id, pass, SEL_("colorAttachments")), SEL_("objectAtIndexedSubscript:"), uint64_t, 0ull);
    MSG1(void, color, SEL_("setTexture:"), id, color_tex);
    MSG1(void, color, SEL_("setLoadAction:"), uint64_t, (uint64_t)(first ? LOAD_CLEAR : LOAD_LOAD));
    MSG1(void, color, SEL_("setStoreAction:"), uint64_t, (uint64_t)STORE_STORE);
    MSG1(void, color, SEL_("setClearColor:"), MTLClearColor, clear);
    id depth = MSG0(id, pass, SEL_("depthAttachment"));
    MSG1(void, depth, SEL_("setTexture:"), id, depth_tex);
    MSG1(void, depth, SEL_("setLoadAction:"), uint64_t, (uint64_t)(first ? LOAD_CLEAR : LOAD_LOAD));
    MSG1(void, depth, SEL_("setStoreAction:"), uint64_t, (uint64_t)(more_follow ? STORE_STORE : STORE_DONT_CARE));
    MSG1(void, depth, SEL_("setClearDepth:"), double, 1.0);

    id enc = MSG1(id, cmd, SEL_("renderCommandEncoderWithDescriptor:"), id, pass);
    if (!enc) return;
    if (count > 0u && bufs->instances && bufs->outlines && bufs->images) {
        MSG3(void, enc, SEL_("setVertexBytes:length:atIndex:"), const void *, g, size_t, sizeof(*g), uint64_t, 0ull);
        MSG3(void, enc, SEL_("setFragmentBytes:length:atIndex:"), const void *, g, size_t, sizeof(*g), uint64_t, 0ull);
        MSG3(void, enc, SEL_("setVertexBuffer:offset:atIndex:"), id, bufs->instances, uint64_t, 0ull, uint64_t, 1ull);
        MSG3(void, enc, SEL_("setFragmentBuffer:offset:atIndex:"), id, bufs->instances, uint64_t, 0ull, uint64_t, 1ull);
        MSG3(void, enc, SEL_("setFragmentBuffer:offset:atIndex:"), id, bufs->outlines, uint64_t, 0ull, uint64_t, 2ull);
        MSG3(void, enc, SEL_("setFragmentBuffer:offset:atIndex:"), id, bufs->images, uint64_t, 0ull, uint64_t, 3ull);
        MSG2(void, enc, SEL_("setFragmentTexture:atIndex:"), id, backdrop, uint64_t, 0ull);

        MSG1(void, enc, SEL_("setRenderPipelineState:"), id, st->pipe_opaque);
        MSG1(void, enc, SEL_("setDepthStencilState:"), id, st->depth_opaque);
        MSG5(void, enc, SEL_("drawPrimitives:vertexStart:vertexCount:instanceCount:baseInstance:"),
             uint64_t, (uint64_t)PRIMITIVE_TRIANGLE_STRIP, uint64_t, 0ull, uint64_t, 4ull, uint64_t, count, uint64_t, base);

        MSG1(void, enc, SEL_("setRenderPipelineState:"), id, st->pipe_alpha);
        MSG1(void, enc, SEL_("setDepthStencilState:"), id, st->depth_alpha);
        MSG5(void, enc, SEL_("drawPrimitives:vertexStart:vertexCount:instanceCount:baseInstance:"),
             uint64_t, (uint64_t)PRIMITIVE_TRIANGLE_STRIP, uint64_t, 0ull, uint64_t, 4ull, uint64_t, count, uint64_t, base);
    }
    MSG0(void, enc, SEL_("endEncoding"));
}

// The depth buffer always matches the drawable it is paired with.
static id depth_texture_for(DarwinGpuState *st, id color_tex) {
    uint64_t w = MSG0(uint64_t, color_tex, SEL_("width"));
    uint64_t h = MSG0(uint64_t, color_tex, SEL_("height"));
    if (st->depth_tex && st->depth_w == w && st->depth_h == h) return st->depth_tex;
    release(&st->depth_tex);
    id desc = MSG4(id, (id)objc_getClass("MTLTextureDescriptor"),
                   SEL_("texture2DDescriptorWithPixelFormat:width:height:mipmapped:"),
                   uint64_t, (uint64_t)PIXEL_DEPTH32_FLOAT, uint64_t, w, uint64_t, h, BOOL, 0);
    MSG1(void, desc, SEL_("setUsage:"), uint64_t, (uint64_t)TEXTURE_USAGE_RENDER_TARGET);
    MSG1(void, desc, SEL_("setStorageMode:"), uint64_t, (uint64_t)STORAGE_PRIVATE);
    st->depth_tex = MSG1(id, st->device, SEL_("newTextureWithDescriptor:"), id, desc);
    st->depth_w = w;
    st->depth_h = h;
    return st->depth_tex;
}

static void destroy_state(DarwinGpuState *st) {
    release(&st->image_buf);
    release(&st->outline_buf);
    release(&st->depth_tex);
    release(&st->backdrop_tex);
    release(&st->dummy_tex);
    release(&st->depth_alpha);
    release(&st->depth_opaque);
    release(&st->pipe_alpha);
    release(&st->pipe_opaque);
    release(&st->library);
    release(&st->queue);
    release(&st->device);
    free(st);
}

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
    st->queue = MSG0(id, st->device, SEL_("newCommandQueue"));
    st->layer = (id)(uintptr_t)metal_layer_ptr;
    st->width = width ? width : 800u;
    st->height = height ? height : 600u;
    st->scale = 2.0f;

    if (st->layer) {
        MSG1(void, st->layer, SEL_("setDevice:"), id, st->device);
        MSG1(void, st->layer, SEL_("setPixelFormat:"), uint64_t, (uint64_t)PIXEL_BGRA8_UNORM);
        // The frosted-glass pass copies the drawable into a sampled texture.
        MSG1(void, st->layer, SEL_("setFramebufferOnly:"), BOOL, 0);
        set_drawable_size(st);
    }
    build_pipelines(st, metallib_ptr, metallib_len);
    if (!st->queue || !st->pipe_opaque) {
        // The reason is already on stderr; the host reports GpuInitFailed.
        destroy_state(st);
        st = NULL;
    }

    objc_autoreleasePoolPop(pool);
    return st;
}

void hdarg_destroy(void *gpu) {
    void *pool = objc_autoreleasePoolPush();
    DarwinGpuState *st = (DarwinGpuState *)gpu;
    if (st) destroy_state(st);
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
    set_drawable_size(st);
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
    // A frame still in flight keeps its own reference to the previous buffer.
    release(&st->outline_buf);
    if (texels_len > 0u) {
        // MTLResourceStorageModeShared = 0
        st->outline_buf = MSG3(id, st->device, SEL_("newBufferWithBytes:length:options:"),
                               const void *, texels_ptr, size_t, (size_t)(texels_len * sizeof(uint32_t)), uint64_t, 0ull);
    }
    st->outline_gen = generation;
    objc_autoreleasePoolPop(pool);
    return 0;
}

// Packed premultiplied RGBA8 words of ui_core.image.ImageStore, sampled by KIND_IMAGE instances.
int32_t hdarg_upload_images(void *gpu, const uint32_t *pixels_ptr, uint64_t pixels_len) {
    void *pool = objc_autoreleasePoolPush();
    DarwinGpuState *st = (DarwinGpuState *)gpu;
    if (!st || !st->device) {
        objc_autoreleasePoolPop(pool);
        return -1;
    }
    release(&st->image_buf);
    if (pixels_len > 0u) {
        st->image_buf = MSG3(id, st->device, SEL_("newBufferWithBytes:length:options:"),
                             const void *, pixels_ptr, size_t, (size_t)(pixels_len * sizeof(uint32_t)), uint64_t, 0ull);
    }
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
    if (!st || !st->queue || !st->layer || !st->pipe_opaque) {
        objc_autoreleasePoolPop(pool);
        return -1;
    }

    // The window opens before its backing scale is known here, so follow what the frame says.
    uint32_t vw = viewport_w >= 1.0f ? (uint32_t)viewport_w : 1u;
    uint32_t vh = viewport_h >= 1.0f ? (uint32_t)viewport_h : 1u;
    if (scale_factor > 0.0f && (scale_factor != st->scale || vw != st->width || vh != st->height)) {
        st->scale = scale_factor;
        st->width = vw;
        st->height = vh;
        set_drawable_size(st);
    }

    id drawable = MSG0(id, st->layer, SEL_("nextDrawable"));
    id cmd = drawable ? MSG0(id, st->queue, SEL_("commandBuffer")) : NULL;
    if (!cmd) {
        // No drawable (window occluded or closing): skip the frame.
        objc_autoreleasePoolPop(pool);
        return 0;
    }
    id color_tex = MSG0(id, drawable, SEL_("texture"));
    id depth_tex = depth_texture_for(st, color_tex);

    MTLClearColor clear = {
        (double)((bg_rgba >> 24) & 0xffu) / 255.0,
        (double)((bg_rgba >> 16) & 0xffu) / 255.0,
        (double)((bg_rgba >> 8) & 0xffu) / 255.0,
        (double)(bg_rgba & 0xffu) / 255.0,
    };
    uint64_t inst_count = instances_len / 32u;

    // A KIND_BACKDROP_BLUR instance samples what was drawn beneath it. Everything before the
    // first one is drawn, copied to `backdrop_tex`, and the rest is drawn on top with that copy
    // bound. A later frosted panel does not see an earlier one's own content.
    uint64_t split = inst_count;
    for (uint64_t i = 0; i < inst_count; i++) {
        if (instances_ptr[i * 32u + 17u] == KIND_BACKDROP_BLUR) {
            split = i;
            break;
        }
    }
    BOOL frosted = split < inst_count;
    id backdrop = frosted ? backdrop_texture_for(st, color_tex) : NULL;
    if (!backdrop) {
        frosted = 0;
        split = inst_count;
    }

    FrameBuffers bufs = { NULL, st->outline_buf, st->image_buf };
    id placeholder = NULL;
    if (inst_count > 0u) {
        // MTLResourceStorageModeShared = 0. The command buffer retains the buffers until it completes.
        bufs.instances = MSG3(id, st->device, SEL_("newBufferWithBytes:length:options:"),
                              const void *, instances_ptr, size_t, (size_t)(inst_count * 128u), uint64_t, 0ull);
        if (!bufs.outlines || !bufs.images) {
            // fs_main always binds buffers 2 and 3, even for a scene without glyphs or images.
            static const uint32_t zero[4] = { 0u, 0u, 0u, 0u };
            placeholder = MSG3(id, st->device, SEL_("newBufferWithBytes:length:options:"),
                               const void *, zero, size_t, sizeof(zero), uint64_t, 0ull);
            if (!bufs.outlines) bufs.outlines = placeholder;
            if (!bufs.images) bufs.images = placeholder;
        }
    }
    Globals g = { viewport_w, viewport_h, scale_factor, 1.0f / 65536.0f };

    encode_pass(st, cmd, color_tex, depth_tex, 1, frosted, clear, &g, &bufs, 0u, split, dummy_texture(st));
    if (frosted) {
        id blit = MSG0(id, cmd, SEL_("blitCommandEncoder"));
        MSG2(void, blit, SEL_("copyFromTexture:toTexture:"), id, color_tex, id, backdrop);
        MSG0(void, blit, SEL_("endEncoding"));
        encode_pass(st, cmd, color_tex, depth_tex, 0, 0, clear, &g, &bufs, split, inst_count - split, backdrop);
    }
    if (bufs.instances) MSG0(void, bufs.instances, SEL_("release"));
    if (placeholder) MSG0(void, placeholder, SEL_("release"));

    if (MSG0(BOOL, st->layer, SEL_("presentsWithTransaction"))) {
        // Live resize: the window pump is suspended inside AppKit's resize step, waiting for this
        // frame. Render it now and leave the present to the pump (see g_pending_drawable).
        MSG0(void, cmd, SEL_("commit"));
        MSG0(void, cmd, SEL_("waitUntilScheduled"));
        MSG0(id, drawable, SEL_("retain"));
        void *stale = __atomic_exchange_n(&g_pending_drawable, (void *)drawable, __ATOMIC_ACQ_REL);
        if (stale) MSG0(void, (id)stale, SEL_("release"));
    } else {
        MSG1(void, cmd, SEL_("presentDrawable:"), id, drawable);
        MSG0(void, cmd, SEL_("commit"));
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
