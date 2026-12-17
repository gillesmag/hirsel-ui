// SF Symbols are AppKit objects. Rasterize monochrome coverage on the
// initial thread into a regular, renderer-owned image at the requested size.
#include "darwin_bitmap.h"

uint32_t hdarw_symbol(const uint8_t *name, uint64_t len, uint32_t side,
                      const float *tint, uint64_t channels, uint32_t *pixels, uint64_t count) {
    if (!name || !len || len > 256 || memchr(name, 0, len) || side < 1 || side > 512 ||
        !tint || channels != 4 || !pixels || count != side * side) return 0;
    for (unsigned j = 0; j < 4; ++j)
        if (!(tint[j] >= 0 && tint[j] <= tint[3] && tint[j] <= 1)) return 0;
    void *pool = objc_autoreleasePoolPush();
    BOOL ok = 0;
    id image = SEND2(id, objc_getClass("NSImage"), "imageWithSystemSymbolName:accessibilityDescription:",
                     id, auto_nsstring(name, len), id, NULL);
    id bitmap = NULL;
    if (!image) goto done;
    id cfg = SEND2(id, objc_getClass("NSImageSymbolConfiguration"), "configurationWithPointSize:weight:",
                   double, side, double, 0);
    if (cfg) image = SEND1(id, image, "imageWithSymbolConfiguration:", id, cfg);
    CGSize natural = SEND0(CGSize, image, "size");
    if (!(natural.width > 0 && natural.height > 0)) goto done;
    double factor = side / (natural.width > natural.height ? natural.width : natural.height);
    double width = natural.width * factor, height = natural.height * factor;
    CGRect box = {{(side - width) / 2, (side - height) / 2}, {width, height}};
    CGRect full = {{0, 0}, {0, 0}};
    bitmap = new_bitmap(side, side);
    uint8_t *bytes = SEND0(uint8_t *, bitmap, "bitmapData");
    Class graphics = objc_getClass("NSGraphicsContext");
    id ctx = SEND1(id, graphics, "graphicsContextWithBitmapImageRep:", id, bitmap);
    if (!ctx || !bytes || SEND0(long, bitmap, "bytesPerRow") != side * 4) goto done;
    memset(bytes, 0, count * 4);
    SEND0(void, graphics, "saveGraphicsState");
    SEND1(void, graphics, "setCurrentContext:", id, ctx);
    MSG4(void, image, sel_registerName("drawInRect:fromRect:operation:fraction:"),
         CGRect, box, CGRect, full, uint64_t, 2, double, 1);
    SEND0(void, graphics, "restoreGraphicsState");
    for (uint64_t i = 0; i < count; ++i) {
        uint8_t alpha = bytes[i * 4 + 3];
        uint32_t pixel = 0;
        for (unsigned c = 0; c < 4; ++c) pixel |= (uint32_t)(alpha * tint[c] + 0.5f) << (c * 8);
        pixels[i] = pixel;
    }
    ok = 1;
done:
    SEND0(void, bitmap, "release");
    objc_autoreleasePoolPop(pool);
    return ok;
}
