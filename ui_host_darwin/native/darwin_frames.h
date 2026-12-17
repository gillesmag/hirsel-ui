// Core Video plugin frames can be sampled by Metal or copied into the
// image store. No CVPixelBuffer or backing pointer crosses the Hirsel ABI.
#pragma once
#include "darwin_pixels.h"
extern void *CVBufferRetain(void *);
extern void CVBufferRelease(void *);
extern uint32_t CVPixelBufferGetPixelFormatType(void *);
extern size_t CVPixelBufferGetWidth(void *);
extern size_t CVPixelBufferGetHeight(void *);
extern size_t CVPixelBufferGetBytesPerRow(void *);
extern int32_t CVPixelBufferLockBaseAddress(void *, uint64_t);
extern int32_t CVPixelBufferUnlockBaseAddress(void *, uint64_t);
extern void *CVPixelBufferGetBaseAddress(void *);
extern uint32_t hdarg_map_frame(id layer, uint32_t channel, uint32_t base, uint32_t dims,
                                void *pixels, uint32_t w, uint32_t h);
extern uint32_t hdarg_unmap_frame(id layer, uint32_t channel);

enum { FRAME_BGRA = 0x42475241, FRAME_420V = 0x34323076, FRAME_420F = 0x34323066, FRAME_READ_ONLY = 1 };

uint32_t hdarw_plugin_frame(uint64_t token, void *frame) {
    if (!on_main_thread() || !token) return 0;
    for (DarwinWinState *st = g_windows; st; st = st->next) {
        if (st->closed) continue;
        for (NativePlugin *p = st->plugins; p; p = p->next) {
            if (p->token != token) continue;
            if (!frame) {
                if (p->frame) CVBufferRelease(p->frame);
                p->frame = NULL;
                hdarg_unmap_frame(st->metal_layer, p->channel);
                return 1;
            }
            uint32_t format = CVPixelBufferGetPixelFormatType(frame);
            size_t w = CVPixelBufferGetWidth(frame), h = CVPixelBufferGetHeight(frame);
            if ((format != FRAME_BGRA && format != FRAME_420V && format != FRAME_420F) ||
                !w || !h || w > 4096 || h > 4096) return 0;
            void *old = p->frame;
            p->frame = CVBufferRetain(frame);
            if (old) CVBufferRelease(old);
            // Slow apps should see the latest frame without building a queue
            // of stale images or losing replies, key events or close requests.
            for (uint32_t i = 0; i < st->ring_count; ++i) {
                uint32_t *r = st->ring + ring_slot(st, i) * EV_WORDS;
                if (r[0] == EV_PLATFORM_FRAME && r[1] == p->channel) {
                    r[2] = (uint32_t)w;
                    r[3] = (uint32_t)h;
                    return 1;
                }
            }
            push_event(st, EV_PLATFORM_FRAME, p->channel, (uint32_t)w, (uint32_t)h, 0);
            if (g_waiting) notify_wake();
            return 1;
        }
    }
    return 0;
}

uint32_t hdarw_take_texture(void *win, uint32_t channel, uint32_t w, uint32_t h,
                           uint32_t base, uint32_t dims) {
    DarwinWinState *st = win;
    NativePlugin *p = find_plugin(st, channel);
    void *frame = p ? p->frame : NULL;
    if (!frame || !(dims >> 16) || !(dims & 65535) ||
        w != CVPixelBufferGetWidth(frame) || h != CVPixelBufferGetHeight(frame)) return 0;
    void *pool = objc_autoreleasePoolPush();
    BOOL ok = hdarg_map_frame(st->metal_layer, channel, base, dims, frame, w, h);
    if (ok) {
        p->frame = NULL;
        CVBufferRelease(frame);
    }
    objc_autoreleasePoolPop(pool);
    return ok;
}

uint32_t hdarw_release_texture(void *win, uint32_t channel) {
    DarwinWinState *st = win;
    if (!find_plugin(st, channel)) return 0;
    void *pool = objc_autoreleasePoolPush();
    BOOL ok = hdarg_unmap_frame(st->metal_layer, channel);
    objc_autoreleasePoolPop(pool);
    return ok;
}

static BOOL copy_bgra(void *frame, uint32_t w, uint32_t h, uint32_t *pixels) {
    if (CVPixelBufferLockBaseAddress(frame, FRAME_READ_ONLY)) return 0;
    size_t stride = CVPixelBufferGetBytesPerRow(frame);
    const uint8_t *src = CVPixelBufferGetBaseAddress(frame);
    BOOL ok = src && stride >= w * 4 && stride <= SIZE_MAX / h;
    if (ok) {
        for (uint32_t y = 0; y < h; ++y) {
            uint32_t *out = pixels + y * w;
            const uint8_t *row = src + y * stride;
            for (uint32_t x = 0; x < w; ++x) {
                const uint8_t *v = row + x * 4;
                out[x] = v[2] | ((uint32_t)v[1] << 8) | ((uint32_t)v[0] << 16) | ((uint32_t)v[3] << 24);
            }
        }
    }
    CVPixelBufferUnlockBaseAddress(frame, FRAME_READ_ONLY);
    return ok;
}

// Use the system color conversion for YUV including each buffer's range
// and color matrix. A single hand-coded conversion gives incorrect colors.
static BOOL copy_yuv(void *frame, uint32_t w, uint32_t h, uint32_t *pixels) {
    void *pool = objc_autoreleasePoolPush();
    id ci = SEND1(id, objc_getClass("CIImage"), "imageWithCVPixelBuffer:", void *, frame);
    CGRect bounds = {{0, 0}, {w, h}};
    void *image = ci ? SEND2(void *, shared_context(), "createCGImage:fromRect:", id, ci, CGRect, bounds) : NULL;
    BOOL ok = image && CGImageGetWidth(image) == w && CGImageGetHeight(image) == h &&
              copy_cg_pixels(image, 0, pixels, w * h);
    if (image) CGImageRelease(image);
    objc_autoreleasePoolPop(pool);
    return ok;
}

uint32_t hdarw_take_frame(void *win, uint32_t channel, uint32_t w, uint32_t h,
                         uint32_t base, uint32_t *pixels, uint64_t count) {
    NativePlugin *p = find_plugin(win, channel);
    void *frame = p ? p->frame : NULL;
    if (!frame || !pixels || w != CVPixelBufferGetWidth(frame) || h != CVPixelBufferGetHeight(frame) ||
        base > count || (uint64_t)w * h > count - base) return 0;
    BOOL ok = CVPixelBufferGetPixelFormatType(frame) == FRAME_BGRA
        ? copy_bgra(frame, w, h, pixels + base)
        : copy_yuv(frame, w, h, pixels + base);
    if (ok) {
        hdarg_unmap_frame(((DarwinWinState *)win)->metal_layer, channel);
        p->frame = NULL;
        CVBufferRelease(frame);
    }
    return ok;
}
