// Single-TU macOS Metal GPU renderer + NSEvent pump waker (`thread: Any` per FFI-7).
// Strictly FFI-3 compliant for aarch64-apple-darwin:
// - Pure C + objc_msgSend + MTLCreateSystemDefaultDevice (zero selector stubs, zero __objc_classlist).
// - Explicit objc_autoreleasePoolPush / Pop on every call.
// - Draws the 128-byte uber-quad Instance stream + RGBA32Uint OutlineStore texels with shaders/uber.metal:
//   an early-Z opaque pre-pass, then a premultiplied alpha pass over a Depth32Float buffer.
// - KIND_BACKDROP_BLUR and KIND_LAYER / KIND_LAYER_END split the stream into batches, with the
//   post passes (vs_post / fs_post) between them, the way ui_host_linux does it in Vulkan.
// - The shader is compiled at start-up from the copy build.sh embeds (uber_metal_src.h), unless the
//   caller supplies a precompiled metallib.

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "frame_trace.h"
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
typedef struct { struct { uint64_t x, y, z; } origin; struct { uint64_t width, height, depth; } size; } MTLRegion;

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
// ui_core.scene kinds that are not drawn as uber quads.
#define KIND_LAYER 8u
#define KIND_LAYER_END 9u
#define KIND_BACKDROP_BLUR 11u
#define MAX_LAYER_DEPTH 4u

enum {
    PIXEL_BGRA8_UNORM = 80,
    PIXEL_DEPTH32_FLOAT = 252,
    LOAD_LOAD = 1,
    LOAD_CLEAR = 2,
    STORE_DONT_CARE = 0,
    STORE_STORE = 1,
    COMPARE_LESS_EQUAL = 3,
    BLEND_ONE = 1,
    BLEND_ONE_MINUS_SRC_ALPHA = 5,
    PRIMITIVE_TRIANGLE_STRIP = 4,
    TEXTURE_USAGE_SHADER_READ = 1,
    SAMPLER_FILTER_LINEAR = 1,
    TEXTURE_USAGE_RENDER_TARGET = 4,
    STORAGE_PRIVATE = 2,
};

// Matches `struct PostParams` in shaders/uber.metal.
typedef struct {
    float rect[4];
    float radii[4];
    float viewport_w;
    float viewport_h;
    float scale_factor;
    float sigma;
    uint32_t mode; // 0 horizontal blur, 1 vertical blur masked by the panel, 2 layer composite
    uint32_t pad[3];
} PostParams;

// Matches `struct Globals` in shaders/uber.metal.
typedef struct {
    float viewport_w;
    float viewport_h;
    float scale_factor;
    float depth_scale;
} Globals;

#define FRAME_SLOTS 8u // fs_frames in shaders/uber.metal
typedef struct DirectFrame DirectFrame;

typedef struct DarwinGpuState {
    struct DarwinGpuState *next;
    _Atomic(void *) pending;
    atomic_uint refs;
    atomic_uint uses_frames;
    DirectFrame *frames[FRAME_SLOTS];
    id pipe_frames;
    void *frame_cache;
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
    id pipe_post_copy;
    id pipe_post_blend;
    id post_sampler;
    // Offscreen colour targets the size of the drawable: two for the blur, one per layer depth.
    id blur_a;
    id blur_b;
    id layer_tex[MAX_LAYER_DEPTH];
    uint64_t post_w;
    uint64_t post_h;
    id outline_buf;
    uint64_t outline_gen;
    id image_buf;
    // Allocation in points. The view and hit tests keep their exact size.
    uint32_t width;
    uint32_t height;
    float scale;
    uint64_t frames_submitted;
    FrameTrace *trace;
} DarwinGpuState;

// Only transaction frames cross to the window pump. Keep the pending drawable
// with its GPU, keyed by layer, so a resize in one window cannot present another.
// The short registry lock protects lifetime, never a Metal or AppKit call.
static atomic_flag layers_lock = ATOMIC_FLAG_INIT;
static DarwinGpuState *layers;

static void lock_layers(void) {
    while (atomic_flag_test_and_set_explicit(&layers_lock, memory_order_acquire)) {}
}

static void unlock_layers(void) {
    atomic_flag_clear_explicit(&layers_lock, memory_order_release);
}

void *hdarg_take_pending_drawable(void *layer) {
    void *drawable = NULL;
    lock_layers();
    for (DarwinGpuState *st = layers; st; st = st->next) {
        if (st->layer == layer) {
            drawable = atomic_exchange(&st->pending, NULL);
            break;
        }
    }
    unlock_layers();
    return drawable;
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

static id make_pipeline(DarwinGpuState *st, const char *vs, const char *fs, BOOL blend, BOOL depth) {
    id vfn = MSG1(id, st->library, SEL_("newFunctionWithName:"), id, ns_string(vs));
    id ffn = MSG1(id, st->library, SEL_("newFunctionWithName:"), id, ns_string(fs));
    id pipe = NULL;
    if (vfn && ffn) {
        id desc = MSG0(id, MSG0(id, (id)objc_getClass("MTLRenderPipelineDescriptor"), SEL_("alloc")), SEL_("init"));
        MSG1(void, desc, SEL_("setVertexFunction:"), id, vfn);
        MSG1(void, desc, SEL_("setFragmentFunction:"), id, ffn);
        if (depth) {
            MSG1(void, desc, SEL_("setDepthAttachmentPixelFormat:"), uint64_t, (uint64_t)PIXEL_DEPTH32_FLOAT);
        }
        id att = MSG1(id, MSG0(id, desc, SEL_("colorAttachments")), SEL_("objectAtIndexedSubscript:"), uint64_t, 0ull);
        MSG1(void, att, SEL_("setPixelFormat:"), uint64_t, (uint64_t)PIXEL_BGRA8_UNORM);
        if (blend) {
            // Instance colours and layer contents are premultiplied.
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
    st->pipe_opaque = make_pipeline(st, "vs_opaque", "fs_opaque", 0, 1);
    st->pipe_alpha = make_pipeline(st, "vs_main", "fs_main", 1, 1);
    // The post passes are optional: without them blur and layer markers are skipped.
    st->pipe_post_copy = make_pipeline(st, "vs_post", "fs_post", 0, 0);
    st->pipe_post_blend = make_pipeline(st, "vs_post", "fs_post", 1, 0);
    id samp = MSG0(id, MSG0(id, (id)objc_getClass("MTLSamplerDescriptor"), SEL_("alloc")), SEL_("init"));
    MSG1(void, samp, SEL_("setMinFilter:"), uint64_t, (uint64_t)SAMPLER_FILTER_LINEAR);
    MSG1(void, samp, SEL_("setMagFilter:"), uint64_t, (uint64_t)SAMPLER_FILTER_LINEAR);
    st->post_sampler = MSG1(id, st->device, SEL_("newSamplerStateWithDescriptor:"), id, samp);
    MSG0(void, samp, SEL_("release"));
    // Depth comes from the instance index, so LessEqual lets a later opaque rect win a tie.
    st->depth_opaque = make_depth_state(st, COMPARE_LESS_EQUAL, 1);
    st->depth_alpha = make_depth_state(st, COMPARE_LESS_EQUAL, 0);
    if (!st->pipe_alpha || !st->depth_opaque || !st->depth_alpha) release(&st->pipe_opaque);
}

static void set_drawable_size(DarwinGpuState *st) {
    if (!st->layer) return;
    CGSize sz = { (CGFloat)st->width * st->scale, (CGFloat)st->height * st->scale };
    MSG1(void, st->layer, SEL_("setDrawableSize:"), CGSize, sz);
}

// Changing drawableSize on every AppKit notification retires the previous
// drawable before Metal can show it. Keep a top-left anchored surface during
// tracking. Grow in modest increments and release slack on large shrinks.
static uint32_t tracking_extent(uint32_t current, uint32_t needed, float scale) {
    uint32_t slack = needed / 4u;
    if (slack > 256u) slack = 256u;
    if (current >= needed && current - needed <= slack) return current;
    uint32_t extra = slack / 2u;
    if (needed > UINT32_MAX - extra || (needed + extra) * scale > 16384.0f) return needed;
    return needed + extra;
}

static void fit_drawable(DarwinGpuState *st, uint32_t w, uint32_t h, float scale, BOOL tracking) {
    if (tracking && scale == st->scale) {
        w = tracking_extent(st->width, w, scale);
        h = tracking_extent(st->height, h, scale);
    }
    if (st->width == w && st->height == h && st->scale == scale) return;
    st->width = w;
    st->height = h;
    st->scale = scale;
    set_drawable_size(st);
}

static id make_color_texture(DarwinGpuState *st, uint64_t w, uint64_t h) {
    id desc = MSG4(id, (id)objc_getClass("MTLTextureDescriptor"),
                   SEL_("texture2DDescriptorWithPixelFormat:width:height:mipmapped:"),
                   uint64_t, (uint64_t)PIXEL_BGRA8_UNORM, uint64_t, w, uint64_t, h, BOOL, 0);
    MSG1(void, desc, SEL_("setUsage:"), uint64_t, (uint64_t)(TEXTURE_USAGE_SHADER_READ | TEXTURE_USAGE_RENDER_TARGET));
    MSG1(void, desc, SEL_("setStorageMode:"), uint64_t, (uint64_t)STORAGE_PRIVATE);
    return MSG1(id, st->device, SEL_("newTextureWithDescriptor:"), id, desc);
}

static void release_post_targets(DarwinGpuState *st) {
    release(&st->blur_a);
    release(&st->blur_b);
    for (uint32_t i = 0; i < MAX_LAYER_DEPTH; i++) release(&st->layer_tex[i]);
    st->post_w = 0u;
    st->post_h = 0u;
}

// Makes the blur and layer targets match the drawable. Returns 0 when any is missing.
static BOOL ensure_post_targets(DarwinGpuState *st, id color_tex) {
    uint64_t w = MSG0(uint64_t, color_tex, SEL_("width"));
    uint64_t h = MSG0(uint64_t, color_tex, SEL_("height"));
    if (st->post_w != w || st->post_h != h) {
        release_post_targets(st);
        st->blur_a = make_color_texture(st, w, h);
        st->blur_b = make_color_texture(st, w, h);
        for (uint32_t i = 0; i < MAX_LAYER_DEPTH; i++) st->layer_tex[i] = make_color_texture(st, w, h);
        st->post_w = w;
        st->post_h = h;
    }
    if (!st->blur_a || !st->blur_b) return 0;
    for (uint32_t i = 0; i < MAX_LAYER_DEPTH; i++) {
        if (!st->layer_tex[i]) return 0;
    }
    return 1;
}

#include "darwin_textures.h"

typedef struct {
    id instances;
    id outlines;
    id images;
    BOOL has_frames;
    FrameBindings frames;
} FrameBuffers;

// One render pass over instances [base, base + count) into `target`: the early-Z opaque
// pre-pass, then the premultiplied alpha pass in instance order. Depth starts fresh in every
// pass; the passes themselves run in stream order.
static void encode_batch(
    DarwinGpuState *st, id cmd, id target, id depth_tex,
    BOOL clear_first, MTLClearColor clear,
    const Globals *g, const FrameBuffers *bufs,
    uint64_t base, uint64_t count)
{
    id pass = MSG0(id, (id)objc_getClass("MTLRenderPassDescriptor"), SEL_("renderPassDescriptor"));
    id color = MSG1(id, MSG0(id, pass, SEL_("colorAttachments")), SEL_("objectAtIndexedSubscript:"), uint64_t, 0ull);
    MSG1(void, color, SEL_("setTexture:"), id, target);
    MSG1(void, color, SEL_("setLoadAction:"), uint64_t, (uint64_t)(clear_first ? LOAD_CLEAR : LOAD_LOAD));
    MSG1(void, color, SEL_("setStoreAction:"), uint64_t, (uint64_t)STORE_STORE);
    MSG1(void, color, SEL_("setClearColor:"), MTLClearColor, clear);
    id depth = MSG0(id, pass, SEL_("depthAttachment"));
    MSG1(void, depth, SEL_("setTexture:"), id, depth_tex);
    MSG1(void, depth, SEL_("setLoadAction:"), uint64_t, (uint64_t)LOAD_CLEAR);
    MSG1(void, depth, SEL_("setStoreAction:"), uint64_t, (uint64_t)STORE_DONT_CARE);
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

        MSG1(void, enc, SEL_("setRenderPipelineState:"), id, st->pipe_opaque);
        MSG1(void, enc, SEL_("setDepthStencilState:"), id, st->depth_opaque);
        MSG5(void, enc, SEL_("drawPrimitives:vertexStart:vertexCount:instanceCount:baseInstance:"),
             uint64_t, (uint64_t)PRIMITIVE_TRIANGLE_STRIP, uint64_t, 0ull, uint64_t, 4ull, uint64_t, count, uint64_t, base);

        if (bufs->has_frames) {
            MSG3(void, enc, SEL_("setFragmentBytes:length:atIndex:"), const void *, bufs->frames.posters,
                 size_t, sizeof(bufs->frames.posters), uint64_t, 4ull);
            for (uint32_t i = 0; i < FRAME_SLOTS * 2; ++i)
                MSG2(void, enc, SEL_("setFragmentTexture:atIndex:"), id, bufs->frames.textures[i], uint64_t, i);
        }
        MSG1(void, enc, SEL_("setRenderPipelineState:"), id, bufs->has_frames ? st->pipe_frames : st->pipe_alpha);
        MSG1(void, enc, SEL_("setDepthStencilState:"), id, st->depth_alpha);
        MSG5(void, enc, SEL_("drawPrimitives:vertexStart:vertexCount:instanceCount:baseInstance:"),
             uint64_t, (uint64_t)PRIMITIVE_TRIANGLE_STRIP, uint64_t, 0ull, uint64_t, 4ull, uint64_t, count, uint64_t, base);
    }
    MSG0(void, enc, SEL_("endEncoding"));
}

// A full-screen post pass (vs_post / fs_post) sampling `src` into `target`. `blend` composites
// over what `target` holds; otherwise the pass overwrites it.
static void encode_post(DarwinGpuState *st, id cmd, id target, id src, BOOL blend, const PostParams *pp) {
    id pass = MSG0(id, (id)objc_getClass("MTLRenderPassDescriptor"), SEL_("renderPassDescriptor"));
    id color = MSG1(id, MSG0(id, pass, SEL_("colorAttachments")), SEL_("objectAtIndexedSubscript:"), uint64_t, 0ull);
    MTLClearColor none = { 0.0, 0.0, 0.0, 0.0 };
    MSG1(void, color, SEL_("setTexture:"), id, target);
    MSG1(void, color, SEL_("setLoadAction:"), uint64_t, (uint64_t)(blend ? LOAD_LOAD : LOAD_CLEAR));
    MSG1(void, color, SEL_("setStoreAction:"), uint64_t, (uint64_t)STORE_STORE);
    MSG1(void, color, SEL_("setClearColor:"), MTLClearColor, none);
    id enc = MSG1(id, cmd, SEL_("renderCommandEncoderWithDescriptor:"), id, pass);
    if (!enc) return;
    MSG1(void, enc, SEL_("setRenderPipelineState:"), id, blend ? st->pipe_post_blend : st->pipe_post_copy);
    MSG3(void, enc, SEL_("setFragmentBytes:length:atIndex:"), const void *, pp, size_t, sizeof(*pp), uint64_t, 0ull);
    MSG2(void, enc, SEL_("setFragmentTexture:atIndex:"), id, src, uint64_t, 0ull);
    MSG2(void, enc, SEL_("setFragmentSamplerState:atIndex:"), id, st->post_sampler, uint64_t, 0ull);
    MSG3(void, enc, SEL_("drawPrimitives:vertexStart:vertexCount:"),
         uint64_t, 3ull /* MTLPrimitiveTypeTriangle */, uint64_t, 0ull, uint64_t, 3ull);
    MSG0(void, enc, SEL_("endEncoding"));
}

static float word_f32(uint32_t bits) {
    float f;
    memcpy(&f, &bits, sizeof(f));
    return f;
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
    trace_release(st->trace);
    for (uint32_t i = 0; i < FRAME_SLOTS; ++i) release_frame(st->frames[i]);
    if (st->frame_cache) CFRelease(st->frame_cache);
    release(&st->pipe_frames);
    release(&st->image_buf);
    release(&st->outline_buf);
    release(&st->depth_tex);
    release_post_targets(st);
    release(&st->post_sampler);
    release(&st->pipe_post_blend);
    release(&st->pipe_post_copy);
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
    atomic_init(&st->refs, 1);
    atomic_init(&st->uses_frames, 0);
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
        // The blur pass copies the drawable into a sampled texture.
        MSG1(void, st->layer, SEL_("setFramebufferOnly:"), BOOL, 0);
        set_drawable_size(st);
    }
    build_pipelines(st, metallib_ptr, metallib_len);
    if (!st->queue || !st->pipe_opaque) {
        // The reason is already on stderr; the host reports GpuInitFailed.
        destroy_state(st);
        st = NULL;
    }

    if (st && st->layer) {
        lock_layers();
        st->next = layers;
        layers = st;
        unlock_layers();
    }
    objc_autoreleasePoolPop(pool);
    return st;
}

// Only the traced pump enables this. A draw without a preceding poll can
// occur on startup, and polls with no draw consume no history slots.
void hdarg_trace_begin(void *gpu, const uint32_t *events, uint64_t words, uint64_t count, uint64_t refresh) {
    DarwinGpuState *st = gpu;
    if (!st || count > words / 8) return;
    if (!st->trace) {
        st->trace = calloc(1, sizeof(FrameTrace));
        if (!st->trace) return;
        atomic_init(&st->trace->refs, 1);
    }
    trace_freeze(st->trace);
    st->trace->detail_kind = st->trace->capturing = 0;
    uint64_t *row = st->trace->pending;
    memset(row, 0, TRACE_FIELDS * sizeof(uint64_t));
    row[POLL_US] = trace_us();
    row[REFRESH_US] = (uint32_t)refresh;
    row[NOMINAL_US] = refresh >> 32;
    for (uint64_t i = 0; i < count; ++i) {
        const uint32_t *ev = events + 8 * i;
        // Include timed resize notifications. Ignore startup geometry,
        // key releases and display-link ticks.
        uint64_t when = ((uint64_t)ev[7] << 32) | ev[6];
        if (!((ev[0] >= 1 && ev[0] <= 6) || (ev[0] == 8 && when) ||
              ev[0] == 13 || ev[0] == 14)) continue;
        if (when && when <= row[POLL_US] && (!row[INPUT_US] || when < row[INPUT_US]))
            row[INPUT_US] = when;
        row[INPUT_MASK] |= 1ull << ev[0];
        row[INPUT_COUNT]++;
    }
}

void hdarg_trace_mark(void *gpu, uint32_t phase, uint64_t layout, uint64_t paint, uint64_t reuse) {
    DarwinGpuState *st = gpu;
    if (!st || !st->trace || phase < DISPATCH_US || phase > PAINT_US) return;
    uint64_t *row = st->trace->pending;
    row[phase] = trace_us();
    if (phase == DISPATCH_US) trace_detail(st->trace, 0, row[phase]);
    if (phase == PAINT_US) {
        row[LAYOUT_NODES] = layout;
        row[PAINT_NODES] = paint;
        row[REUSED_NODES] = reuse;
    }
}

uint32_t hdarg_input_pending(void *gpu, uint32_t limit_us) {
    DarwinGpuState *st = gpu;
    return st && trace_input_pending(st->trace, trace_us(), limit_us);
}

void hdarg_trace_detail(void *gpu, uint32_t kind) {
    DarwinGpuState *st = gpu;
    if (st && st->trace) trace_detail(st->trace, kind, trace_us());
}

uint32_t hdarg_trace_read(void *gpu, uint8_t *out, uint64_t cap, uint32_t frozen) {
    DarwinGpuState *st = gpu;
    return trace_dump(st ? st->trace : NULL, out, cap, frozen);
}

void hdarg_destroy(void *gpu) {
    void *pool = objc_autoreleasePoolPush();
    DarwinGpuState *st = (DarwinGpuState *)gpu;
    if (st && st->layer) {
        lock_layers();
        DarwinGpuState **link = &layers;
        while (*link && *link != st) link = &(*link)->next;
        if (*link) *link = st->next;
        unlock_layers();
        id pending = atomic_exchange(&st->pending, NULL);
        release(&pending);
    }
    release_gpu(st);
    objc_autoreleasePoolPop(pool);
}

int32_t hdarg_resize(void *gpu, uint32_t width, uint32_t height, float scale_factor) {
    void *pool = objc_autoreleasePoolPush();
    DarwinGpuState *st = (DarwinGpuState *)gpu;
    if (!st) {
        objc_autoreleasePoolPop(pool);
        return -1;
    }
    BOOL tracking = st->layer && MSG0(BOOL, st->layer, SEL_("presentsWithTransaction"));
    fit_drawable(st, width ? width : 1u, height ? height : 1u,
                 scale_factor > 0.0f ? scale_factor : 1.0f, tracking);
    objc_autoreleasePoolPop(pool);
    return 0;
}

// A frame still in flight keeps its own reference to the previous buffer.
// Only commit the replacement after a successful allocation. In particular,
// an atlas update must never silently replace a real image with a placeholder.
static int32_t replace_words(id device, id *slot, const uint32_t *words, uint64_t count) {
    if (!device || !slot || (count && !words)) return -1;
    id replacement = NULL;
    if (count) {
        uint64_t limit = MSG0(uint64_t, device, SEL_("maxBufferLength"));
        if (count > limit / sizeof(uint32_t)) return -2;
        // MTLResourceStorageModeShared = 0
        replacement = MSG3(id, device, SEL_("newBufferWithBytes:length:options:"),
                           const void *, words, size_t, (size_t)(count * sizeof(uint32_t)), uint64_t, 0ull);
        if (!replacement) return -2;
    }
    release(slot);
    *slot = replacement;
    return 0;
}

int32_t hdarg_upload_outlines(void *gpu, const uint32_t *texels_ptr, uint64_t texels_len, uint64_t generation) {
    void *pool = objc_autoreleasePoolPush();
    DarwinGpuState *st = (DarwinGpuState *)gpu;
    int32_t rc = st ? replace_words(st->device, &st->outline_buf, texels_ptr, texels_len) : -1;
    if (!rc) st->outline_gen = generation;
    objc_autoreleasePoolPop(pool);
    return rc;
}

// Packed premultiplied RGBA8 words of ui_core.image.ImageStore, sampled by KIND_IMAGE instances.
int32_t hdarg_upload_images(void *gpu, const uint32_t *pixels_ptr, uint64_t pixels_len) {
    void *pool = objc_autoreleasePoolPush();
    DarwinGpuState *st = (DarwinGpuState *)gpu;
    int32_t rc = st ? replace_words(st->device, &st->image_buf, pixels_ptr, pixels_len) : -1;
    objc_autoreleasePoolPop(pool);
    return rc;
}

// Encodes one whole frame of the instance stream into `color_tex`.
static void encode_frame(
    DarwinGpuState *st, id cmd, id color_tex, id depth_tex,
    const uint32_t *instances_ptr, uint64_t instances_len,
    float viewport_w, float viewport_h, float scale_factor,
    uint32_t bg_rgba)
{
    MTLClearColor clear = {
        (double)((bg_rgba >> 24) & 0xffu) / 255.0,
        (double)((bg_rgba >> 16) & 0xffu) / 255.0,
        (double)((bg_rgba >> 8) & 0xffu) / 255.0,
        (double)(bg_rgba & 0xffu) / 255.0,
    };
    uint64_t inst_count = instances_len / 32u;

    FrameBuffers bufs = {.outlines = st->outline_buf, .images = st->image_buf};
    id placeholder = NULL;
    if (inst_count > 0u) {
        bufs.has_frames = capture_frames(st, cmd, &bufs.frames);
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
    Globals g = { viewport_w, viewport_h, scale_factor, 1.0f / 262144.0f };

    // Blur and layer markers cut the stream into batches. Without the post pipelines or their
    // targets the markers are skipped and everything draws straight into the drawable.
    BOOL post_ok = st->pipe_post_copy && st->pipe_post_blend && st->post_sampler;
    BOOL has_marker = 0;
    for (uint64_t i = 0; i < inst_count && !has_marker; i++) {
        uint32_t kind = instances_ptr[i * 32u + 17u];
        has_marker = kind == KIND_BACKDROP_BLUR || kind == KIND_LAYER || kind == KIND_LAYER_END;
    }
    if (has_marker && post_ok) post_ok = ensure_post_targets(st, color_tex);

    // The render-target stack: the drawable, then one offscreen target per open layer.
    id stack_tex[MAX_LAYER_DEPTH + 1u];
    float stack_opacity[MAX_LAYER_DEPTH + 1u];
    BOOL stack_fresh[MAX_LAYER_DEPTH + 1u]; // not drawn into yet: its first pass clears it
    uint32_t top = 0u;
    stack_tex[0] = color_tex;
    stack_opacity[0] = 1.0f;
    stack_fresh[0] = 1;
    MTLClearColor transparent = { 0.0, 0.0, 0.0, 0.0 };

    uint64_t batch_start = 0u;
    for (uint64_t i = 0; i <= inst_count; i++) {
        uint32_t kind = 0u;
        const uint32_t *w = NULL;
        if (i < inst_count) {
            w = instances_ptr + i * 32u;
            kind = w[17];
            BOOL marker = has_marker && post_ok
                && (kind == KIND_BACKDROP_BLUR || kind == KIND_LAYER || kind == KIND_LAYER_END);
            if (!marker) continue;
        }
        // Flush what came before this marker (or the tail of the stream). A target that has not
        // been drawn into yet gets its clear even when the batch is empty.
        if (i > batch_start || stack_fresh[top]) {
            encode_batch(st, cmd, stack_tex[top], depth_tex, stack_fresh[top],
                         top == 0u ? clear : transparent, &g, &bufs, batch_start, i - batch_start);
            stack_fresh[top] = 0;
        }
        batch_start = i + 1u;
        if (i == inst_count) break;

        if (kind == KIND_BACKDROP_BLUR) {
            // Copy the target, blur the copy horizontally, then blur that vertically back onto
            // the target inside the panel's rounded rectangle.
            id blit = MSG0(id, cmd, SEL_("blitCommandEncoder"));
            MSG2(void, blit, SEL_("copyFromTexture:toTexture:"), id, stack_tex[top], id, st->blur_a);
            MSG0(void, blit, SEL_("endEncoding"));
            PostParams pp;
            memset(&pp, 0, sizeof(pp));
            for (int k = 0; k < 4; k++) {
                pp.rect[k] = word_f32(w[k]);
                pp.radii[k] = word_f32(w[4 + k]);
            }
            pp.viewport_w = viewport_w;
            pp.viewport_h = viewport_h;
            pp.scale_factor = scale_factor;
            pp.sigma = word_f32(w[18]);
            pp.mode = 0u;
            encode_post(st, cmd, st->blur_b, st->blur_a, 0, &pp);
            pp.mode = 1u;
            encode_post(st, cmd, stack_tex[top], st->blur_b, 1, &pp);
        } else if (kind == KIND_LAYER) {
            if (top < MAX_LAYER_DEPTH) {
                stack_tex[top + 1u] = st->layer_tex[top];
                stack_opacity[top + 1u] = word_f32(w[18]);
                stack_fresh[top + 1u] = 1;
                top += 1u;
            }
        } else if (top > 0u) { // KIND_LAYER_END
            if (stack_fresh[top]) {
                // An empty layer still has to be cleared before it is composited.
                encode_batch(st, cmd, stack_tex[top], depth_tex, 1, transparent, &g, &bufs, 0u, 0u);
            }
            PostParams pp;
            memset(&pp, 0, sizeof(pp));
            pp.viewport_w = viewport_w;
            pp.viewport_h = viewport_h;
            pp.scale_factor = scale_factor;
            pp.sigma = stack_opacity[top];
            pp.mode = 2u;
            id layer = stack_tex[top];
            top -= 1u;
            encode_post(st, cmd, stack_tex[top], layer, 1, &pp);
        }
    }
    // Layers the stream left open are composited at full strength, so nothing is lost.
    while (top > 0u) {
        PostParams pp;
        memset(&pp, 0, sizeof(pp));
        pp.sigma = stack_opacity[top];
        pp.mode = 2u;
        id layer = stack_tex[top];
        top -= 1u;
        if (!stack_fresh[top + 1u]) encode_post(st, cmd, stack_tex[top], layer, 1, &pp);
    }
    if (bufs.instances) MSG0(void, bufs.instances, SEL_("release"));
    if (placeholder) MSG0(void, placeholder, SEL_("release"));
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
    BOOL transaction = MSG0(BOOL, st->layer, SEL_("presentsWithTransaction"));
    if (scale_factor > 0.0f) fit_drawable(st, vw, vh, scale_factor, transaction);

    FrameTrace *history = st->trace;
    TimingSlot *slot = trace_frame(history);
    uint64_t start = slot && !history->capturing ? trace_start(slot->row) : 0;
    if (slot) slot->row[ACQUIRE_START_US] = trace_us();
    id drawable = MSG0(id, st->layer, SEL_("nextDrawable"));
    // A timeout still has a measured acquisition duration. COMMIT_US remains
    // zero unless a command buffer is actually submitted.
    if (slot) slot->row[DRAWABLE_US] = trace_us();
    id cmd = drawable ? MSG0(id, st->queue, SEL_("commandBuffer")) : NULL;
    if (!cmd) {
        // Preserve a slow acquisition, without manufacturing a submit.
        if (slot) trace_detect(history, slot->row[SEQ], start, trace_us());
        objc_autoreleasePoolPop(pool);
        return 0;
    }
    if (slot) {
        // A callback can outlive the window. It holds the trace, never the
        // DarwinGpuState or drawable. No waiting on the UI or GPU queue.
        uint64_t seq = slot->row[SEQ];
        atomic_fetch_add_explicit(&history->refs, 3, memory_order_relaxed);
        void (^scheduled)(id) = ^(id buffer) {
            (void)buffer;
            // Callback arrival can lag the actual start of GPU work.
            trace_publish(&slot->command[0], seq, trace_us());
            trace_release(history);
        };
        void (^completed)(id) = ^(id buffer) {
            atomic_fetch_sub(&history->in_flight, 1);
            double times[] = {
                MSG0(double, buffer, SEL_("GPUStartTime")),
                MSG0(double, buffer, SEL_("GPUEndTime")),
                MSG0(double, buffer, SEL_("kernelStartTime")),
                MSG0(double, buffer, SEL_("kernelEndTime"))
            };
            for (unsigned i = 0; i < 4; ++i)
                trace_publish(&slot->command[i+1], seq, times[i] > 0 ? (uint64_t)(times[i]*1e6) : 0);
            trace_release(history);
        };
        void (^presented)(id) = ^(id shown) {
            double seconds = MSG0(double, shown, SEL_("presentedTime"));
            uint64_t display = seconds > 0 ? (uint64_t)(seconds * 1e6) : 0;
            // Publish the callback time before the display result. The
            // sequence guard rejects both writes if the slot has wrapped.
            trace_publish(&slot->callback, seq, trace_us());
            if (trace_publish(&slot->display, seq, display))
                trace_detect(history, seq, start, display);
            trace_release(history);
        };
        MSG1(void, cmd, SEL_("addScheduledHandler:"), id, (id)scheduled);
        MSG1(void, cmd, SEL_("addCompletedHandler:"), id, (id)completed);
        MSG1(void, drawable, SEL_("addPresentedHandler:"), id, (id)presented);
    }
    id color_tex = MSG0(id, drawable, SEL_("texture"));
    id depth_tex = depth_texture_for(st, color_tex);

    // The full drawable is the Metal viewport, including for layer and blur
    // passes. Mapping using the smaller window size would stretch the UI.
    if (transaction) {
        viewport_w = (float)st->width;
        viewport_h = (float)st->height;
    }
    encode_frame(st, cmd, color_tex, depth_tex, instances_ptr, instances_len, viewport_w, viewport_h, scale_factor, bg_rgba);

    if (slot) {
        BOOL sync = MSG0(BOOL, st->layer, SEL_("displaySyncEnabled"));
        slot->row[PRESENTATION_MODE] = !sync ? 2 : transaction ? 3 : 1;
    }
    if (transaction) {
        // Live resize: the window pump is suspended inside AppKit's resize step, waiting for this
        // frame. Render it now and leave the present to the pump (see hdarg_take_pending_drawable).
        trace_commit(history, slot, start);
        MSG0(void, cmd, SEL_("commit"));
        MSG0(void, cmd, SEL_("waitUntilScheduled"));
        if (slot) slot->row[TRANSACTION_READY_US] = trace_us();
        MSG0(id, drawable, SEL_("retain"));
        void *stale = atomic_exchange(&st->pending, (void *)drawable);
        if (stale) MSG0(void, (id)stale, SEL_("release"));
    } else {
        MSG1(void, cmd, SEL_("presentDrawable:"), id, drawable);
        trace_commit(history, slot, start);
        MSG0(void, cmd, SEL_("commit"));
    }

    st->frames_submitted += 1u;
    objc_autoreleasePoolPop(pool);
    return 0;
}

// Renders the stream into an offscreen texture of `width` x `height` pixels and reads it back
// as RGBA8 (the drawable's BGRA order is swapped), for GPU-vs-CPU comparison. Needs no layer.
int32_t hdarg_render_offscreen(
    void *gpu,
    const uint32_t *instances_ptr, uint64_t instances_len,
    uint32_t width, uint32_t height, float scale_factor, uint32_t bg_rgba,
    uint8_t *out_rgba_ptr, uint64_t out_rgba_len)
{
    void *pool = objc_autoreleasePoolPush();
    DarwinGpuState *st = (DarwinGpuState *)gpu;
    uint64_t need = (uint64_t)width * (uint64_t)height * 4u;
    if (!st || !st->queue || !st->pipe_opaque || !width || !height || width > 16384 || height > 16384 ||
        !out_rgba_ptr || out_rgba_len < need) {
        objc_autoreleasePoolPop(pool);
        return -1;
    }
    int32_t rc = -2;
    // Shared storage (0) so the CPU can read the pixels back.
    id desc = MSG4(id, (id)objc_getClass("MTLTextureDescriptor"),
                   SEL_("texture2DDescriptorWithPixelFormat:width:height:mipmapped:"),
                   uint64_t, (uint64_t)PIXEL_BGRA8_UNORM, uint64_t, (uint64_t)width, uint64_t, (uint64_t)height, BOOL, 0);
    MSG1(void, desc, SEL_("setUsage:"), uint64_t, (uint64_t)(TEXTURE_USAGE_SHADER_READ | TEXTURE_USAGE_RENDER_TARGET));
    MSG1(void, desc, SEL_("setStorageMode:"), uint64_t, 0ull);
    id color_tex = MSG1(id, st->device, SEL_("newTextureWithDescriptor:"), id, desc);
    id cmd = color_tex ? MSG0(id, st->queue, SEL_("commandBuffer")) : NULL;
    if (cmd) {
        id depth_tex = depth_texture_for(st, color_tex);
        float scale = scale_factor > 0.0f ? scale_factor : 1.0f;
        encode_frame(st, cmd, color_tex, depth_tex, instances_ptr, instances_len,
                     (float)width / scale, (float)height / scale, scale, bg_rgba);
        MSG0(void, cmd, SEL_("commit"));
        MSG0(void, cmd, SEL_("waitUntilCompleted"));
        MTLRegion region = { { 0u, 0u, 0u }, { (uint64_t)width, (uint64_t)height, 1u } };
        ((void (*)(id, SEL, void *, uint64_t, MTLRegion, uint64_t))(void *)objc_msgSend)(
            color_tex, SEL_("getBytes:bytesPerRow:fromRegion:mipmapLevel:"),
            out_rgba_ptr, (uint64_t)width * 4u, region, 0ull);
        for (uint64_t i = 0; i < need; i += 4u) {
            uint8_t b = out_rgba_ptr[i];
            out_rgba_ptr[i] = out_rgba_ptr[i + 2u];
            out_rgba_ptr[i + 2u] = b;
        }
        rc = 0;
    }
    if (color_tex) MSG0(void, color_tex, SEL_("release"));
    objc_autoreleasePoolPop(pool);
    return rc;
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
