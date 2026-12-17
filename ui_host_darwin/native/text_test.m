// Check the compiled archive without starting an application or opening a window.
#import <AppKit/AppKit.h>
#include "hdart_abi.h"

enum { Side = 40, Count = Side * Side };
static const uint32_t guard = 0xDEADBEEF;

static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void check_face(NSString *name) {
    const uint8_t *s = (const uint8_t *)name.UTF8String;
    uint32_t size = hdart_font_tables(s, strlen((const char *)s), NULL, 0);
    assert(size > 12 && size <= 64 * 1024 * 1024);
    uint8_t *buf = calloc(1, size + 2);
    buf[0] = 123;
    buf[size + 1] = 45;
    uint8_t *bytes = buf + 1;
    assert(hdart_font_tables(s, strlen((const char *)s), bytes, size - 1) == size);
    for (uint32_t j = 0; j < size; ++j) assert(!bytes[j]);
    assert(hdart_font_tables(s, strlen((const char *)s), bytes, size) == size);
    assert(buf[0] == 123 && buf[size + 1] == 45);
    assert(be32(bytes) == 0x10000 && bytes[4] == 0);
    uint32_t count = bytes[5];
    assert(count >= 7 && count <= 10);
    NSFont *face = [NSFont fontWithName:name size:13];
    CGFontRef font = CGFontCreateWithFontName((__bridge CFStringRef)face.fontName);
    assert(font);
    uint32_t at = 12 + count * 16;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *entry = bytes + 12 + i * 16;
        uint32_t tag = be32(entry), off = be32(entry + 8), n = be32(entry + 12);
        assert(off == at && off < size && n <= size - off);
        CFDataRef table = CGFontCopyTableForTag(font, tag);
        assert(table && CFDataGetLength(table) == n);
        assert(!memcmp(CFDataGetBytePtr(table), bytes + off, n));
        CFRelease(table);
        at += (n + 3u) & ~3u;
    }
    assert(at == size);
    CGFontRelease(font);
    free(buf);
}

static void check_cluster(const char *text, BOOL expect_colour) {
    uint32_t tile[Count + 2] = {0};
    tile[0] = tile[Count + 1] = guard;
    NSGraphicsContext *previous = NSGraphicsContext.currentContext;
    assert(hdart_rasterize_emoji((const uint8_t *)text, strlen(text), Side, 1, tile, Count + 2) == 0);
    assert(NSGraphicsContext.currentContext == previous);
    assert(tile[0] == guard && tile[Count + 1] == guard);
    int opaque = 0, clear = 0, colour = 0;
    for (int i = 1; i <= Count; ++i) {
        uint32_t p = tile[i];
        int r = p & 255, g = (p >> 8) & 255, b = (p >> 16) & 255, a = p >> 24;
        assert(r <= a && g <= a && b <= a);
        opaque += a > 180;
        clear += a == 0;
        colour += abs(r - g) + abs(g - b) > 40;
    }
    assert(opaque > 40 && clear > 40);
    if (expect_colour) assert(colour > 40);
}

int main(void) {
    @autoreleasepool {
        check_face(@"Menlo-Regular"); // a specific face in a collection
        if ([NSFont fontWithName:@"Arial" size:13]) check_face(@"Arial");
        assert(!hdart_font_tables(NULL, 0, NULL, 0));
        assert(!hdart_font_tables((const uint8_t *)"not-a-hirsel-font", 17, NULL, 0));
        assert(!hdart_font_tables((const uint8_t *)"Arial\0MT", 8, NULL, 0));
        assert(!hdart_font_tables((const uint8_t *)"/tmp/Arial.ttf", 14, NULL, 0));
        assert(!hdart_font_tables((const uint8_t *)"\xff", 1, NULL, 0));
        puts("Named TrueType font tables passed");
        check_cluster("🗝️", NO);
        check_cluster("🇳🇱", YES);
        check_cluster("👩🏽‍💻", YES);
        check_cluster("1️⃣", YES);

        uint32_t tile[Count] = {0};
        const uint8_t key[] = "🗝️";
        assert(hdart_rasterize_emoji(key, sizeof(key) - 1, Side, 1, tile, Count) != 0);
        assert(hdart_rasterize_emoji(key, sizeof(key) - 1, Side, UINT32_MAX, tile, Count) != 0);
        assert(hdart_rasterize_emoji(key, sizeof(key) - 1, UINT32_MAX, 0, tile, Count) != 0);
        for (int i = 0; i < Count; ++i) assert(!tile[i]);
        puts("AppKit emoji rasterization passed");
    }
}
