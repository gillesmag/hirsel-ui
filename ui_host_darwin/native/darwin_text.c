// AppKit shapes the entire cluster, including presentation selectors, regional
// indicators, skin tones and joins. Like darwin_win.c, keep to the FFI-3 C ABI.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "hdart_abi.h"

HIRSEL_ABI_TEXT

typedef void *id;
typedef void *SEL;
typedef struct { double x, y; } Point;
typedef struct { double width, height; } Size;

extern id objc_getClass(const char *);
extern SEL sel_registerName(const char *);
extern void objc_msgSend(void);
extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *);
extern id const NSDeviceRGBColorSpace;
extern id const NSFontAttributeName;
extern void *CGFontCreateWithFontName(id name);
extern void CGFontRelease(void *font);
extern const void *CGFontCopyTableForTag(void *font, uint32_t tag);
extern long CFDataGetLength(const void *data);
extern const uint8_t *CFDataGetBytePtr(const void *data);
extern void CFRelease(const void *value);

#define SEND0(r, o, s) ((r (*)(id, SEL))(void *)objc_msgSend)(o, sel_registerName(s))
#define SEND1(r, o, s, t, a) ((r (*)(id, SEL, t))(void *)objc_msgSend)(o, sel_registerName(s), a)
#define SEND2(r, o, s, t, a, u, b) ((r (*)(id, SEL, t, u))(void *)objc_msgSend)(o, sel_registerName(s), a, b)

static id str(const char *s) {
    return SEND1(id, objc_getClass("NSString"), "stringWithUTF8String:", const char *, s);
}

static void put_be32(uint8_t *p, uint32_t n) {
    p[0] = (uint8_t)(n >> 24);
    p[1] = (uint8_t)(n >> 16);
    p[2] = (uint8_t)(n >> 8);
    p[3] = (uint8_t)n;
}

// Resolve an installed face through AppKit. A font collection can contain
// many faces. Ask Core Graphics for just the tables ui_text.ttf uses, so
// there is no directory grant, path lookup or collection index to manage.
// The in-memory directory is private input for ui_text, not a font file
// for installation or export. Checksums and unused font tables are omitted.
uint32_t hdart_font_tables(const uint8_t *name, uint64_t len, uint8_t *out, uint64_t cap) {
    if (!name || !len || len > 1024 || memchr(name, 0, len) || memchr(name, '/', len)) return 0;
    void *pool = objc_autoreleasePoolPush();
    id alloc = SEND0(id, objc_getClass("NSString"), "alloc");
    id text = ((id (*)(id, SEL, const uint8_t *, uint64_t, uint64_t))(void *)objc_msgSend)(
        alloc, sel_registerName("initWithBytes:length:encoding:"), name, len, 4);
    id face = text ? SEND2(id, objc_getClass("NSFont"), "fontWithName:size:", id, text, double, 13.0) : NULL;
    void *font = face ? CGFontCreateWithFontName(SEND0(id, face, "fontName")) : NULL;
    SEND0(void, text, "release");
    static const struct { uint32_t tag; int required; } tables[] = {
        {0x47504f53, 0}, {0x47535542, 0}, // GPOS, GSUB
        {0x636d6170, 1}, {0x676c7966, 1}, // cmap, glyf
        {0x68656164, 1}, {0x68686561, 1}, // head, hhea
        {0x686d7478, 1}, {0x6b65726e, 0}, // hmtx, kern
        {0x6c6f6361, 1}, {0x6d617870, 1}, // loca, maxp
    };
    enum { COUNT = sizeof(tables) / sizeof(*tables), LIMIT = 64 * 1024 * 1024 };
    const void *data[COUNT] = {0};
    uint32_t result = 0, count = 0, total = 12;
    if (!font) goto done;
    // The outline reader has no variation coordinates. Do not silently
    // substitute the default outlines for a named instance such as Bold.
    const void *gvar = CGFontCopyTableForTag(font, 0x67766172);
    if (gvar) { CFRelease(gvar); goto done; }
    for (unsigned i = 0; i < COUNT; ++i) {
        data[i] = CGFontCopyTableForTag(font, tables[i].tag);
        if (!data[i]) {
            if (tables[i].required) goto done;
            continue;
        }
        long n = CFDataGetLength(data[i]);
        if (n <= 0 || n > LIMIT) goto done;
        total += 16 + (((uint32_t)n + 3u) & ~3u);
        if (total > LIMIT) goto done;
        ++count;
    }
    result = total;
    if (!out || cap < total) goto done;
    memset(out, 0, total);
    put_be32(out, 0x00010000);
    out[5] = (uint8_t)count;
    uint32_t pos = 12, at = 12 + count * 16;
    for (unsigned i = 0; i < COUNT; ++i) {
        if (!data[i]) continue;
        uint32_t n = (uint32_t)CFDataGetLength(data[i]);
        put_be32(out + pos, tables[i].tag);
        put_be32(out + pos + 8, at);
        put_be32(out + pos + 12, n);
        memcpy(out + at, CFDataGetBytePtr(data[i]), n);
        at += (n + 3u) & ~3u;
        pos += 16;
    }
done:
    for (unsigned i = 0; i < COUNT; ++i) if (data[i]) CFRelease(data[i]);
    if (font) CGFontRelease(font);
    objc_autoreleasePoolPop(pool);
    return result;
}

uint32_t hdart_rasterize_emoji(const uint8_t *cluster, uint64_t len, uint32_t side,
                               uint32_t base, uint32_t *pixels, uint64_t count) {
    if (!cluster || !len || len > 64 || !side || side > 256 || !pixels ||
        (uint64_t)base + side * side > count) return 1;

    void *pool = objc_autoreleasePoolPush();
    id alloc = SEND0(id, objc_getClass("NSString"), "alloc");
    id text = ((id (*)(id, SEL, const uint8_t *, uint64_t, uint64_t))(void *)objc_msgSend)(
        alloc, sel_registerName("initWithBytes:length:encoding:"), cluster, len, 4u /* UTF-8 */);
    id font = SEND2(id, objc_getClass("NSFont"), "fontWithName:size:",
                    id, str("AppleColorEmoji"), double, side * 0.90);
    if (!font) font = SEND1(id, objc_getClass("NSFont"), "systemFontOfSize:", double, side * 0.90);
    id bitmap = NULL;
    uint32_t result = 2;
    if (!text || !font) goto done;

    // Let AppKit own its backing store so it never retains a borrowed pointer.
    alloc = SEND0(id, objc_getClass("NSBitmapImageRep"), "alloc");
    bitmap = ((id (*)(id, SEL, uint8_t **, long, long, long, long, _Bool, _Bool,
                       id, long, long))(void *)objc_msgSend)(
        alloc, sel_registerName("initWithBitmapDataPlanes:pixelsWide:pixelsHigh:bitsPerSample:"
                                "samplesPerPixel:hasAlpha:isPlanar:colorSpaceName:bytesPerRow:bitsPerPixel:"),
        NULL, side, side, 8, 4, 1, 0, NSDeviceRGBColorSpace, side * 4, 32);
    if (!bitmap) goto done;
    id graphics = objc_getClass("NSGraphicsContext");
    id ctx = SEND1(id, graphics, "graphicsContextWithBitmapImageRep:", id, bitmap);
    uint8_t *data = SEND0(uint8_t *, bitmap, "bitmapData");
    if (!ctx || !data || SEND0(long, bitmap, "bytesPerRow") != side * 4) goto done;

    id attrs = SEND2(id, objc_getClass("NSDictionary"), "dictionaryWithObject:forKey:",
                     id, font, id, NSFontAttributeName);
    id glyph = text;
    Size size = SEND1(Size, glyph, "sizeWithAttributes:", id, attrs);
    if (size.width > side) {
        // An older system may draw separate symbols for a newer sequence.
        // Show its base instead of cropping through two adjacent glyphs.
        unsigned long units = cluster[0] >= 0xF0 ? 2 : 1;
        glyph = SEND1(id, text, "substringToIndex:", unsigned long, units);
        size = SEND1(Size, glyph, "sizeWithAttributes:", id, attrs);
    }
    // Leave a transparent border around the ink for bilinear sampling.
    Point pos = {(side - size.width) / 2.0, (side - size.height) / 2.0 - 1.0};
    memset(data, 0, side * side * 4);
    SEND0(void, graphics, "saveGraphicsState");
    SEND1(void, graphics, "setCurrentContext:", id, ctx);
    SEND2(void, glyph, "drawAtPoint:withAttributes:", Point, pos, id, attrs);
    SEND0(void, graphics, "restoreGraphicsState");
    memcpy(pixels + base, data, side * side * 4);
    result = 0;
done:
    SEND0(void, bitmap, "release");
    SEND0(void, text, "release");
    objc_autoreleasePoolPop(pool);
    return result;
}
