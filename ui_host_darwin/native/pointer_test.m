// Feed AppKit events to this process only. The system pointer stays put.
#import <AppKit/AppKit.h>
#include "hdarw_abi.h"

enum { MouseMove = 1, MouseLeave = 5, EventWords = 8, IntegratedTitlebar = 7 };

// The window archive gets its drawing surface from the renderer in the app.
void *hdarg_take_pending_drawable(void) { return NULL; }

static bool move(void *host, NSInteger window, NSPoint location, bool expect_inside) {
    NSEvent *event = [NSEvent mouseEventWithType:NSEventTypeMouseMoved location:location
        modifierFlags:0 timestamp:0 windowNumber:window context:nil eventNumber:42
        clickCount:1 pressure:0];
    [NSApp postEvent:event atStart:YES];
    uint32_t events[256 * EventWords];
    uint32_t count = hdarw_poll_events(host, 0, events, 256 * EventWords);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t *record = events + i * EventWords;
        if (record[0] == MouseLeave) return !expect_inside;
        if (record[0] != MouseMove) continue;
        float xy[2];
        memcpy(xy, record + 1, sizeof(xy));
        // The window can still be in the last frame of its opening animation.
        return expect_inside && fabs(xy[0] - location.x) < 1 && fabs(xy[1] - (300 - location.y)) < 1;
    }
    return false;
}

int main(void) {
    @autoreleasepool {
        uint64_t meta[4];
        const uint8_t title[] = "Hirsel UI pointer test";
        void *host = hdarw_open(title, sizeof(title) - 1, 390, 300, meta, 4);
        if (!host) return 1;
        hdarw_set_frame_ticks(host, 0);
        hdarw_window_command(host, IntegratedTitlebar);
        uint32_t pending[256 * EventWords];
        for (int i = 0; i < 60; ++i) {
            hdarw_poll_events(host, 20, pending, 256 * EventWords);
            if (i >= 10 && NSApp.keyWindow && NSApp.keyWindow.visible) break;
        }
        // Both positions would be inside if interpreted as window coordinates.
        // An event without a window carries a screen point instead.
        NSWindow *window = NSApp.keyWindow;
        NSInteger number = window.windowNumber;
        NSPoint point = NSMakePoint(190.5, 160);
        bool inside = number > 0 && move(host, number, point, true);
        bool outside = move(host, 0, NSMakePoint(45.75, 91.25), false);

        // A floating panel can cover a point while the host stays key.
        NSRect rect = [window convertRectToScreen:NSMakeRect(150, 100, 100, 100)];
        NSPanel *panel = [[NSPanel alloc] initWithContentRect:rect styleMask:NSWindowStyleMaskBorderless
            backing:NSBackingStoreBuffered defer:NO];
        panel.animationBehavior = NSWindowAnimationBehaviorNone;
        panel.level = NSFloatingWindowLevel;
        [panel orderFront:nil];
        NSPoint screen = [window convertPointToScreen:point];
        for (int i = 0; i < 50; ++i) {
            hdarw_poll_events(host, 10, pending, 256 * EventWords);
            if ([NSWindow windowNumberAtPoint:screen belowWindowWithWindowNumber:0] == panel.windowNumber) break;
        }
        bool clear = move(host, number, NSMakePoint(60, 110), true);
        bool covered = move(host, number, point, false);
        bool other = move(host, number, NSMakePoint(60, 110), true)
            && move(host, panel.windowNumber, NSMakePoint(20, 40), false);
        [panel orderOut:nil];
        hdarw_close(host);
        if (!inside) fprintf(stderr, "Expected a move at the local content point\n");
        if (!outside) fprintf(stderr, "Windowless mouse movement must clear hover\n");
        if (!clear || !covered) fprintf(stderr, "Only the uncovered area of the key window should hover\n");
        if (!other) fprintf(stderr, "Panel coordinates must not be sent to the key window\n");
        return inside && outside && clear && covered && other ? 0 : 1;
    }
}
