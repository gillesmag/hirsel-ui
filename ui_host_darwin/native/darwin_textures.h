// Core Video → Metal. Included in darwin_gpu.c. All writes come from
// the AppKit lane. Submission can run concurrently on a renderer thread.
#pragma once

extern void CFRelease(const void *);
extern uint8_t CFEqual(const void *, const void *);
extern void *CVBufferRetain(void *);
extern void CVBufferRelease(void *);
extern void *CVBufferCopyAttachment(void *, id, uint32_t *);
extern id const kCVImageBufferYCbCrMatrixKey;
extern id const kCVImageBufferYCbCrMatrix_ITU_R_709_2;
extern id const kCVImageBufferYCbCrMatrix_ITU_R_601_4;
extern void *CVPixelBufferGetIOSurface(void *);
extern uint32_t CVPixelBufferGetPixelFormatType(void *);
extern size_t CVPixelBufferGetPlaneCount(void *);
extern size_t CVPixelBufferGetWidthOfPlane(void *, size_t);
extern size_t CVPixelBufferGetHeightOfPlane(void *, size_t);
extern int32_t CVMetalTextureCacheCreate(const void *, const void *, id, const void *, void **);
extern int32_t CVMetalTextureCacheCreateTextureFromImage(const void *, void *, void *, const void *,
                                                        uint64_t, size_t, size_t, size_t, void **);
extern id CVMetalTextureGetTexture(void *);

struct DirectFrame {
    atomic_uint refs;
    uint32_t channel, base, dims, range, bt709;
    void *pixels, *mapping[2];
    id texture[2]; // Borrowed from mappings until the command buffer finishes.
};

static void release_frame(DirectFrame *frame) {
    if (!frame || atomic_fetch_sub(&frame->refs, 1) != 1) return;
    for (int i = 0; i < 2; ++i) if (frame->mapping[i]) CFRelease(frame->mapping[i]);
    if (frame->pixels) CVBufferRelease(frame->pixels);
    free(frame);
}

static void destroy_state(DarwinGpuState *st);

// The registry owns one reference to a live window GPU. Take a short
// additional one while mapping a buffer. No layer lock spans a driver call.
static DarwinGpuState *acquire_layer_gpu(id layer) {
    DarwinGpuState *result = NULL;
    lock_layers();
    for (DarwinGpuState *st = layers; st; st = st->next) {
        if (st->layer == layer) {
            atomic_fetch_add(&st->refs, 1);
            result = st;
            break;
        }
    }
    unlock_layers();
    return result;
}

static void release_gpu(DarwinGpuState *st) {
    if (st && atomic_fetch_sub(&st->refs, 1) == 1) destroy_state(st);
}

static uint32_t frame_slot(DarwinGpuState *st, uint32_t channel, uint32_t base) {
    uint32_t slot = FRAME_SLOTS;
    for (uint32_t i = 0; i < FRAME_SLOTS; ++i) {
        DirectFrame *cur = st->frames[i];
        if (!cur) {
            if (slot == FRAME_SLOTS) slot = i;
        } else if (cur->channel == channel) slot = i;
        else if (cur->base == base) return FRAME_SLOTS; // Ambiguous poster.
    }
    return slot;
}

static BOOL map_plane(DirectFrame *f, void *cache, size_t index, uint64_t format, size_t w, size_t h) {
    if (!w || !h || CVMetalTextureCacheCreateTextureFromImage(NULL, cache, f->pixels, NULL,
            format, w, h, index, &f->mapping[index]) || !f->mapping[index]) return 0;
    f->texture[index] = CVMetalTextureGetTexture(f->mapping[index]);
    return f->texture[index] != NULL;
}

static BOOL map_planes(DirectFrame *f, void *cache, uint32_t w, uint32_t h) {
    enum { R8_UNORM = 10, RG8_UNORM = 30 };
    void *src = f->pixels;
    uint32_t format = CVPixelBufferGetPixelFormatType(src);
    if (format == 0x42475241) return map_plane(f, cache, 0, PIXEL_BGRA8_UNORM, w, h);
    if ((format != 0x34323066 && format != 0x34323076) || CVPixelBufferGetPlaneCount(src) != 2)
        return 0;
    f->range = format == 0x34323066 ? 1 : 2; // 420f full range or 420v video range
    // Unspecified NV12 uses BT.601, as in Flutter's macOS embedder.
    // For other matrices leave the frame for Core Image conversion.
    void *matrix = CVBufferCopyAttachment(src, kCVImageBufferYCbCrMatrixKey, NULL);
    if (matrix) {
        f->bt709 = CFEqual(matrix, kCVImageBufferYCbCrMatrix_ITU_R_709_2);
        BOOL supported = f->bt709 || CFEqual(matrix, kCVImageBufferYCbCrMatrix_ITU_R_601_4);
        CFRelease(matrix);
        if (!supported) return 0;
    }
    return map_plane(f, cache, 0, R8_UNORM, CVPixelBufferGetWidthOfPlane(src, 0), CVPixelBufferGetHeightOfPlane(src, 0)) &&
           map_plane(f, cache, 1, RG8_UNORM, CVPixelBufferGetWidthOfPlane(src, 1), CVPixelBufferGetHeightOfPlane(src, 1));
}

// Keep the previous binding if a buffer cannot be mapped, the app supplied
// an older metallib, or the requested poster belongs to another producer.
static BOOL map_frame(DarwinGpuState *st, uint32_t channel, uint32_t base, uint32_t dims,
                      void *pixels, uint32_t w, uint32_t h) {
    if (!st || !pixels || !CVPixelBufferGetIOSurface(pixels)) return 0;
    uint32_t slot = frame_slot(st, channel, base);
    if (slot == FRAME_SLOTS) return 0;
    if (!st->pipe_frames) {
        st->pipe_frames = make_pipeline(st, "vs_main", "fs_frames", 1, 1);
        if (!st->pipe_frames) return 0;
    }
    if (!st->frame_cache && CVMetalTextureCacheCreate(NULL, NULL, st->device, NULL, &st->frame_cache))
        return 0;
    DirectFrame *fresh = calloc(1, sizeof(*fresh));
    if (!fresh) return 0;
    atomic_init(&fresh->refs, 1);
    fresh->channel = channel;
    fresh->base = base;
    fresh->dims = dims;
    fresh->pixels = CVBufferRetain(pixels);
    if (!map_planes(fresh, st->frame_cache, w, h)) {
        release_frame(fresh);
        return 0;
    }
    lock_layers();
    DirectFrame *old = st->frames[slot];
    st->frames[slot] = fresh;
    atomic_store(&st->uses_frames, 1);
    unlock_layers();
    release_frame(old);
    return 1;
}

// Only the initial thread in darwin_frames.h calls these two entry points.
// An app never receives a Core Video, IOSurface or Metal object.
uint32_t hdarg_map_frame(id layer, uint32_t channel, uint32_t base, uint32_t dims,
                         void *pixels, uint32_t w, uint32_t h) {
    DarwinGpuState *st = acquire_layer_gpu(layer);
    BOOL ok = map_frame(st, channel, base, dims, pixels, w, h);
    release_gpu(st);
    return ok;
}

uint32_t hdarg_unmap_frame(id layer, uint32_t channel) {
    DirectFrame *old = NULL;
    lock_layers();
    for (DarwinGpuState *st = layers; st; st = st->next) {
        if (st->layer != layer) continue;
        BOOL any = 0;
        for (uint32_t i = 0; i < FRAME_SLOTS; ++i) {
            if (!st->frames[i]) continue;
            if (st->frames[i]->channel == channel) {
                old = st->frames[i];
                st->frames[i] = NULL;
            } else any = 1;
        }
        atomic_store(&st->uses_frames, any);
        break;
    }
    unlock_layers();
    BOOL removed = old != NULL;
    release_frame(old);
    return removed;
}

typedef struct {
    uint32_t posters[FRAME_SLOTS][4];
    id textures[FRAME_SLOTS * 2];
} FrameBindings;

typedef struct {
    DirectFrame *frames[FRAME_SLOTS];
} RetainedFrames;

// Core Video requires the CVMetalTexture itself, in addition to its
// MTLTexture, to remain live through completion. A single immutable
// snapshot covers every batch, including layers and backdrop blurs.
static BOOL capture_frames(DarwinGpuState *st, id cmd, FrameBindings *out) {
    if (!atomic_load(&st->uses_frames)) return 0;
    RetainedFrames held = {0};
    uint32_t n = 0;
    lock_layers();
    for (uint32_t i = 0; i < FRAME_SLOTS; ++i) {
        DirectFrame *f = st->frames[i];
        if (!f) continue;
        atomic_fetch_add(&f->refs, 1);
        held.frames[n] = f;
        out->posters[n][0] = f->base;
        out->posters[n][1] = f->dims;
        out->posters[n][2] = f->range;
        out->posters[n][3] = f->bt709;
        out->textures[n] = f->texture[0];
        out->textures[FRAME_SLOTS + n] = f->range ? f->texture[1] : f->texture[0];
        ++n;
    }
    unlock_layers();
    if (!n) return 0;
    // Valid resources in all shader slots, zero dimensions in unused keys.
    for (uint32_t i = n; i < FRAME_SLOTS; ++i)
        out->textures[i] = out->textures[FRAME_SLOTS + i] = out->textures[0];
    void (^done)(id) = ^(id command) {
        (void)command;
        for (uint32_t i = 0; i < n; ++i) release_frame(held.frames[i]);
    };
    MSG1(void, cmd, SEL_("addCompletedHandler:"), id, (id)done);
    return 1;
}
