// Check the compiled archive without starting an application or opening a window.
#import <AppKit/AppKit.h>
#include "hdart_abi.h"

enum { Side = 40, Count = Side * Side };
static const uint32_t guard = 0xDEADBEEF;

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
