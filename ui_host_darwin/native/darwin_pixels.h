// Core Image and Core Graphics bridge for still images and YUV video frames.
#pragma once
#include <stdatomic.h>
#include "darwin_objc.h"
extern const void *kCGColorSpaceSRGB;
extern void *CGColorSpaceCreateWithName(const void *);
extern void CGColorSpaceRelease(void *);
extern void *CGBitmapContextCreate(void *, size_t, size_t, size_t, size_t, void *, uint32_t);
extern void CGContextDrawImage(void *, CGRect, void *);
extern void CGContextRelease(void *);
extern size_t CGImageGetWidth(void *);
extern size_t CGImageGetHeight(void *);
extern void CGImageRelease(void *);

// CIContext is thread-safe. Reuse its compiled kernels across decodes.
static id shared_context(void) {
    static _Atomic(id) context;
    id current = atomic_load(&context);
    if (current) return current;
    id fresh = SEND1(id, objc_getClass("CIContext"), "contextWithOptions:", id, NULL);
    if (!fresh) return NULL;
    SEND0(void, fresh, "retain");
    if (atomic_compare_exchange_strong(&context, &current, fresh)) return fresh;
    SEND0(void, fresh, "release");
    return current;
}

static uint32_t copy_cg_pixels(void *image, uint32_t base, uint32_t *dst, uint64_t count) {
    if (!image || !dst) return 0;
    size_t width = CGImageGetWidth(image), height = CGImageGetHeight(image);
    if (!width || !height || width > 4096 || height > 4096 || base + width * height > count) return 0;
    void *space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (!space) return 0;
    // 32Big | premultipliedLast gives RGBA byte order on arm64.
    void *ctx = CGBitmapContextCreate(dst + base, width, height, 8, width * 4, space, 0x4001);
    CGColorSpaceRelease(space);
    if (!ctx) return 0;
    memset(dst + base, 0, width * height * 4);
    CGContextDrawImage(ctx, (CGRect){{0, 0}, {width, height}}, image);
    CGContextRelease(ctx);
    return 1;
}
