// Bounded still images for ui_core's top-left, premultiplied RGBA atlas.
// Core Image applies orientation metadata before measuring or downsampling.
#include <stdatomic.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "hdari_abi.h"
#include "darwin_objc.h"

HIRSEL_ABI_TEXT

typedef struct { double a, b, c, d, tx, ty; } Affine;
#include "darwin_bitmap.h"
#include "darwin_pixels.h"

void *hdari_decode(const uint8_t *src, uint64_t len, uint32_t max_edge, uint32_t *dims, uint64_t words) {
    if (!src || !len || len > (64u << 20) || !max_edge || max_edge > 4096 || !dims || words < 2) return NULL;
    void *pool = objc_autoreleasePoolPush();
    void *result = NULL;
    Class cls = objc_getClass("CIImage");
    id yes = SEND1(id, objc_getClass("NSNumber"), "numberWithBool:", BOOL, 1);
    id opts = SEND2(id, objc_getClass("NSDictionary"), "dictionaryWithObject:forKey:",
                    id, yes, id, ns("kCIImageApplyOrientationProperty"));
    id image = SEND2(id, cls, "imageWithData:options:", id, data_of(src, len), id, opts);
    if (!image) goto done;
    CGRect extent = SEND0(CGRect, image, "extent");
    double width = extent.size.width, height = extent.size.height;
    if (!isfinite(extent.origin.x) || !isfinite(extent.origin.y) ||
        !(width >= 1 && height >= 1 && width <= 32768 && height <= 32768 && width * height <= 100000000))
        goto done;
    double longest = width > height ? width : height;
    double scale = longest > max_edge ? max_edge / longest : 1;
    uint32_t w = (uint32_t)(width * scale + 0.5), h = (uint32_t)(height * scale + 0.5);
    if (!w) w = 1;
    if (!h) h = 1;
    if (scale != 1 || extent.origin.x || extent.origin.y) {
        Affine transform = {w / width, 0, 0, h / height, -extent.origin.x * w / width, -extent.origin.y * h / height};
        image = SEND2(id, image, "imageByApplyingTransform:highQualityDownsample:", Affine, transform, BOOL, 1);
        if (!image) goto done;
    }
    CGRect bounds = {{0, 0}, {w, h}};
    result = SEND2(void *, shared_context(), "createCGImage:fromRect:", id, image, CGRect, bounds);
    if (result && (CGImageGetWidth(result) != w || CGImageGetHeight(result) != h)) {
        CGImageRelease(result);
        result = NULL;
    }
    if (result) { dims[0] = w; dims[1] = h; }
done:
    objc_autoreleasePoolPop(pool);
    return result;
}

uint32_t hdari_copy_pixels(void *image, uint32_t base, uint32_t *dst, uint64_t count) {
    return copy_cg_pixels(image, base, dst, count);
}

void hdari_release_pixels(void *image) {
    if (image) CGImageRelease(image);
}

void *hdari_encode(const uint32_t *pixels, uint64_t count, uint32_t base, uint32_t width,
                   uint32_t height, uint32_t *size, uint64_t words) {
    if (!pixels || !width || !height || width > 4096 || height > 4096 ||
        (uint64_t)base + width * height > count || !size || !words) return NULL;
    void *pool = objc_autoreleasePoolPush();
    id bitmap = new_bitmap(width, height);
    uint8_t *dst = SEND0(uint8_t *, bitmap, "bitmapData");
    id result = NULL;
    if (dst && SEND0(long, bitmap, "bytesPerRow") == width * 4) {
        memcpy(dst, pixels + base, width * height * 4);
        id opts = SEND0(id, objc_getClass("NSDictionary"), "dictionary");
        id data = SEND2(id, bitmap, "representationUsingType:properties:", uint64_t, 4 /* PNG */, id, opts);
        uint64_t n = SEND0(uint64_t, data, "length");
        if (n && n <= (68u << 20)) {
            result = SEND0(id, data, "retain");
            *size = (uint32_t)n;
        }
    }
    SEND0(void, bitmap, "release");
    objc_autoreleasePoolPop(pool);
    return result;
}

uint32_t hdari_copy_png(void *data, uint8_t *dst, uint64_t cap) {
    if (!data || !dst) return 0;
    void *pool = objc_autoreleasePoolPush();
    uint64_t len = SEND0(uint64_t, data, "length");
    if (len <= cap) memcpy(dst, SEND0(const void *, data, "bytes"), len);
    objc_autoreleasePoolPop(pool);
    return len <= cap;
}

void hdari_release_png(void *data) {
    void *pool = objc_autoreleasePoolPush();
    SEND0(void, data, "release");
    objc_autoreleasePoolPop(pool);
}
