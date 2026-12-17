// Feed AppKit events to this process only. The system pointer stays put.
#import <AppKit/AppKit.h>
#import <objc/runtime.h>
#include "hdarw_abi.h"

enum { MouseMove = 1, MouseDown = 2, MouseUp = 3, MouseLeave = 5, EventWords = 8, IntegratedTitlebar = 7 };
enum { WindowState = 15, BeginMove = 5, SystemTitlebar = 8, CompactTitlebar = 10 };

// The window archive gets its drawing surface from the renderer in the app.
void *hdarg_take_pending_drawable(void *layer) { return NULL; }

static NSInteger front(NSWindow *window, NSPoint location) {
    return [NSWindow windowNumberAtPoint:[window convertPointToScreen:location]
            belowWindowWithWindowNumber:0];
}

// An event pump iteration can return immediately. Counting iterations
// races the opening animation and the WindowServer's stacking update.
// Wait for the two actual hit points and their content coordinates to
// settle before sending any of the events under test.
static NSWindow *ready(void *host, NSWindow *panel, NSPoint point, NSPoint clear) {
    uint32_t events[256 * EventWords];
    NSTimeInterval deadline = NSProcessInfo.processInfo.systemUptime + 3;
    NSTimeInterval since = 0;
    NSWindow *last = nil;
    while (NSProcessInfo.processInfo.systemUptime < deadline) {
        hdarw_poll_events(host, 15, events, 256 * EventWords);
        NSWindow *window = NSApp.keyWindow;
        if (!window.visible || window.windowNumber <= 0) {
            last = nil;
            continue;
        }
        // Synthetic events pass through AppKit's presentation transform,
        // which may still be animating after the view's bounds have settled.
        NSEvent *probe = [NSEvent mouseEventWithType:NSEventTypeMouseMoved location:clear
            modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil
            eventNumber:41 clickCount:1 pressure:0];
        NSPoint local = [window.contentView convertPoint:probe.locationInWindow fromView:nil];
        NSInteger target = panel ? panel.windowNumber : window.windowNumber;
        if (target <= 0 || front(window, clear) != window.windowNumber || front(window, point) != target ||
            fabs(local.x - clear.x) >= 0.1 || fabs(local.y - (300 - clear.y)) >= 0.1) {
            last = nil;
            continue;
        }
        NSTimeInterval now = NSProcessInfo.processInfo.systemUptime;
        if (window != last) {
            since = now;
            last = window;
        } else if (now - since >= 0.1) {
            return window;
        }
    }
    return nil;
}

static void enqueue(NSEventType type, NSInteger window, NSPoint location) {
    NSEvent *event = [NSEvent mouseEventWithType:type location:location
        modifierFlags:0 timestamp:0 windowNumber:window context:nil eventNumber:42
        clickCount:1 pressure:0];
    [NSApp postEvent:event atStart:YES];
}

// Post each gesture as one sequence at the front of the process queue.
// Pumping between its two moves allowed a real tracking-area exit from
// opening the window or panel to clear hover before the second move.
static bool gesture(void *host, NSInteger window, NSPoint from, NSInteger destination,
                    NSPoint to, bool drag) {
    const uint32_t hover[] = { MouseMove, MouseLeave };
    const uint32_t capture[] = { MouseDown, MouseMove, MouseUp, MouseLeave };
    const uint32_t *expected = drag ? capture : hover;
    const unsigned length = drag ? 4 : 2;
    if (drag) {
        enqueue(NSEventTypeRightMouseUp, destination, to);
        enqueue(NSEventTypeRightMouseDragged, destination, to);
        enqueue(NSEventTypeRightMouseDown, window, from);
    } else {
        enqueue(NSEventTypeMouseMoved, destination, to);
        enqueue(NSEventTypeMouseMoved, window, from);
    }
    uint32_t events[256 * EventWords];
    uint32_t count = hdarw_poll_events(host, 0, events, 256 * EventWords);
    unsigned next = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t *record = events + i * EventWords;
        if (record[0] != MouseDown && record[0] != MouseMove &&
            record[0] != MouseUp && record[0] != MouseLeave) continue;
        if (next >= length || record[0] != expected[next]) return false;
        if (record[0] == MouseLeave) return next + 1 == length;
        NSPoint point = next == 0 ? from : to;
        float xy[2];
        memcpy(xy, record + 1, sizeof(xy));
        if (fabs(xy[0] - point.x) >= 0.5 || fabs(xy[1] - (300 - point.y)) >= 0.5) return false;
        ++next;
    }
    return false;
}

// Read the metrics the application gets, then check them against the real AppKit
// controls. Testing only the window's layout rect would miss a stale WindowState.
static bool alignedButtons(NSWindow *window, float height, float leading) {
    NSView *frame = window.contentView.superview;
    [frame layoutSubtreeIfNeeded];
    if (fabs(NSHeight(window.frame) - NSHeight(window.contentLayoutRect) - height) > 0.5) return false;
    // The titlebar beside the buttons belongs to the app's tabs and sidebar toggle.
    NSPoint toggle = NSMakePoint(leading + 20, NSHeight(window.frame) - height / 2);
    if ([frame hitTest:toggle] != window.contentView) return false;
    for (NSWindowButton i = NSWindowCloseButton; i <= NSWindowZoomButton; ++i) {
        NSButton *button = [window standardWindowButton:i];
        if (!button || button.hidden) return false;
        NSRect rect = [button convertRect:button.bounds toView:nil];
        NSPoint center = NSMakePoint(NSMidX(rect), NSMidY(rect));
        if (NSMaxX(rect) > leading ||
            fabs(NSHeight(window.frame) - center.y - height / 2) > 0.5 ||
            [frame hitTest:center] != button) return false;
    }
    return true;
}

// A queued event doesn't hold the physical mouse button or start a WindowServer
// drag. Observe the actual handoff and simulate the held button in this test
// process only. Neither the system pointer nor the window should move.
static NSUInteger held(id self, SEL cmd) { return 1; }
static unsigned moves;
static void recordMove(NSWindow *window, SEL cmd, NSEvent *event) {
    if (window.movable && event.window == window && event.type == NSEventTypeLeftMouseDown) ++moves;
}

static bool titlebarDrag(void *host, NSWindow *window, float height, float leading) {
    if (window.movable || window.contentView.mouseDownCanMoveWindow) return false;
    NSPoint tab = NSMakePoint(leading + 80, NSHeight(window.frame) - height / 2);
    NSPoint body = NSMakePoint(tab.x + 70, tab.y - 90);
    if ([window.contentView.superview hitTest:tab] != window.contentView) return false;
    Method buttons = class_getClassMethod(NSEvent.class, @selector(pressedMouseButtons));
    Method start = class_getInstanceMethod(window.class, @selector(performWindowDragWithEvent:));
    IMP previousButtons = method_setImplementation(buttons, (IMP)held);
    IMP previousStart = method_setImplementation(start, (IMP)recordMove);
    uint32_t events[256 * EventWords];
    enqueue(NSEventTypeLeftMouseUp, window.windowNumber, body);
    enqueue(NSEventTypeLeftMouseDragged, window.windowNumber, body);
    enqueue(NSEventTypeLeftMouseDown, window.windowNumber, tab);
    uint32_t count = hdarw_poll_events(host, 0, events, 256 * EventWords);
    const uint32_t expected[] = { MouseDown, MouseMove, MouseUp };
    unsigned next = 0;
    for (uint32_t i = 0; i < count && next < 3; ++i) {
        if (events[i * EventWords] == expected[next]) ++next;
    }
    bool captured = next == 3 && moves == 0;
    // Click the background, then grab a tab before the next poll. The host
    // must not hand the second press to a move requested for the first.
    NSPoint blank = NSMakePoint(tab.x + 120, tab.y);
    enqueue(NSEventTypeLeftMouseDown, window.windowNumber, tab);
    enqueue(NSEventTypeLeftMouseUp, window.windowNumber, blank);
    enqueue(NSEventTypeLeftMouseDown, window.windowNumber, blank);
    hdarw_poll_events(host, 0, events, 256 * EventWords);
    hdarw_window_command(host, BeginMove);
    hdarw_poll_events(host, 0, events, 256 * EventWords);
    captured = captured && moves == 0;
    enqueue(NSEventTypeLeftMouseUp, window.windowNumber, tab);
    hdarw_poll_events(host, 0, events, 256 * EventWords);
    // Same physical strip, this time over a blank WindowDrag region.
    enqueue(NSEventTypeLeftMouseDown, window.windowNumber, blank);
    hdarw_poll_events(host, 0, events, 256 * EventWords);
    hdarw_window_command(host, BeginMove);
    hdarw_poll_events(host, 0, events, 256 * EventWords);
    method_setImplementation(start, previousStart);
    method_setImplementation(buttons, previousButtons);
    return captured && moves == 1 && !window.movable;
}

static bool compactTitlebar(void *host, NSWindow *window) {
    NSRect original = window.frame;
    hdarw_window_command(host, CompactTitlebar);
    uint32_t events[256 * EventWords];
    uint32_t count = hdarw_poll_events(host, 0, events, 256 * EventWords);
    float leading = 0, height = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t *record = events + i * EventWords;
        if (record[0] == WindowState) {
            memcpy(&leading, record + 2, sizeof(leading));
            memcpy(&height, record + 4, sizeof(height));
        }
    }
    NSToolbar *toolbar = window.toolbar;
    if (!toolbar || window.toolbarStyle != NSWindowToolbarStyleUnifiedCompact ||
        !window.titlebarAppearsTransparent || !alignedButtons(window, height, leading)) return false;
    if (!titlebarDrag(host, window, height, leading)) {
        fprintf(stderr, "Only an explicit window move may drag the integrated titlebar\n");
        return false;
    }
    hdarw_window_command(host, CompactTitlebar);
    [window setFrame:NSInsetRect(original, -45, -12) display:YES];
    if (window.toolbar != toolbar || !alignedButtons(window, height, leading)) return false;
    [window setFrame:original display:YES];
    hdarw_window_command(host, IntegratedTitlebar);
    if (window.toolbar || !window.titlebarAppearsTransparent || window.movable) return false;
    hdarw_window_command(host, CompactTitlebar);
    hdarw_window_command(host, SystemTitlebar);
    return !window.toolbar && !window.titlebarAppearsTransparent && window.movable &&
           window.toolbarStyle == NSWindowToolbarStyleAutomatic &&
           window.titlebarSeparatorStyle == NSTitlebarSeparatorStyleAutomatic;
}

int main(void) {
    @autoreleasepool {
        uint64_t meta[4];
        const uint8_t title[] = "Hirsel UI pointer test";
        void *host = hdarw_open(title, sizeof(title) - 1, 390, 300, meta, 4);
        if (!host) return 1;
        NSMenu *menu = NSApp.mainMenu.itemArray.firstObject.submenu;
        if (![menu itemWithTitle:@"Hide Pointer Test"] || ![menu itemWithTitle:@"Quit Pointer Test"]) {
            fprintf(stderr, "App menu should use the bundle name even when the executable has a different name\n");
            hdarw_close(host);
            return 1;
        }
        hdarw_set_frame_ticks(host, 0);
        hdarw_window_command(host, IntegratedTitlebar);
        NSPoint point = NSMakePoint(190.5, 160);
        NSPoint edge = NSMakePoint(60, 110);
        NSWindow *window = ready(host, nil, point, edge);
        if (!window) {
            fprintf(stderr, "Pointer test needs an unobscured key window with settled content coordinates\n");
            hdarw_close(host);
            return 1;
        }
        // Both positions would be inside if interpreted as window coordinates.
        // An event without a window carries a screen point instead.
        NSInteger number = window.windowNumber;
        bool outside = gesture(host, number, point, 0, NSMakePoint(45.75, 91.25), false);

        // A floating panel can cover a point while the host stays key.
        NSRect rect = [window convertRectToScreen:NSMakeRect(150, 100, 100, 100)];
        NSPanel *panel = [[NSPanel alloc] initWithContentRect:rect styleMask:NSWindowStyleMaskBorderless
            backing:NSBackingStoreBuffered defer:NO];
        panel.animationBehavior = NSWindowAnimationBehaviorNone;
        panel.level = NSFloatingWindowLevel;
        [panel orderFront:nil];
        if (ready(host, panel, point, edge) != window) {
            fprintf(stderr, "Pointer test panel did not cover just the expected point\n");
            [panel orderOut:nil];
            hdarw_close(host);
            return 1;
        }
        bool covered = gesture(host, number, edge, number, point, false);
        bool other = gesture(host, number, edge, panel.windowNumber, NSMakePoint(20, 40), false);
        bool drag = gesture(host, number, edge, number, NSMakePoint(-35, 122), true);
        [panel orderOut:nil];
        bool aligned = compactTitlebar(host, window);
        hdarw_close(host);
        if (!outside) fprintf(stderr, "Windowless mouse movement must clear hover\n");
        if (!covered) fprintf(stderr, "Only the uncovered area of the key window should hover\n");
        if (!other) fprintf(stderr, "Panel coordinates must not be sent to the key window\n");
        if (!drag) fprintf(stderr, "A captured drag must finish and clear hover outside the content\n");
        if (!aligned) fprintf(stderr, "Compact titlebar must align native buttons with the reported strip and restore the ordinary titlebar\n");
        return outside && covered && other && drag && aligned ? 0 : 1;
    }
}
