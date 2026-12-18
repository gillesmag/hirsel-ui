// Test the shipped archive. Use real AppKit objects but no shared pasteboard,
// system pointer, active screen or real user input.
#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>
#import <UserNotifications/UserNotifications.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <objc/runtime.h>
#import "hdarw_abi.h"
#undef HIRSEL_ABI_TEXT
#import "hdarg_abi.h"
#undef HIRSEL_ABI_TEXT
#import "hdard_abi.h"
#undef HIRSEL_ABI_TEXT
#import "hdarfo_abi.h"
#undef HIRSEL_ABI_TEXT
#import "hdarr_abi.h"
#undef HIRSEL_ABI_TEXT
#import "hdarp_abi.h"
extern void *hdarg_take_pending_drawable(void *layer);

// On a macOS VM without a Metal device retain the AppKit and service
// coverage. The CI probe explicitly opts out of only the GPU assertions.
static BOOL testMetal(void) {
    const char *skip = getenv("HIRSEL_TEST_NO_METAL");
    return !skip || strcmp(skip, "1") != 0;
}

enum { Words = 8, Capacity = 128, Key = 6, Resize = 8, Close = 11, Focus = 12, Preedit = 13, Commit = 14,
       Click = 16, Permission = 17, WindowChanged = 18, AppState = 19, Settings = 20, Menu = 21, Dialog = 22,
       Drop = 23, Open = 24, Drag = 25, ClipboardChanged = 26, DragFinished = 27 };
enum { Text = 1, Html = 2, Rtf = 4, Png = 8, Files = 16, Url = 32 };
typedef struct {
    void *host;
    uint64_t meta[4];
    uint32_t events[Capacity * Words];
    uint32_t count;
} Fixture;

static NSPasteboard *board;
static NSPasteboard *privateBoard(id self, SEL cmd) { return board; }

static NSWindow *create(Fixture *f, NSString *name, uint32_t flags) {
    f->host = hdarw_open_configured((const uint8_t *)name.UTF8String, strlen(name.UTF8String),
                                     360, 240, flags | 1, f->meta, 4);
    assert(f->host && f->meta[0] && f->meta[3]);
    hdarw_set_frame_ticks(f->host, 0);
    for (NSWindow *w in NSApp.windows) {
        if ([w.title isEqualToString:name]) {
            assert(!w.visible);
            return w;
        }
    }
    abort();
}

static void drain(Fixture *f) {
    f->count = hdarw_drain_events(f->host, f->events, Capacity * Words);
}

static void poll(Fixture *f) {
    f->count = hdarw_poll_events(f->host, 0, f->events, Capacity * Words);
}

static void configuredWindows(void) {
    Fixture a = {0}, b = {0};
    NSWindow *compact = create(&a, @"Utility", 2 | 4 | 16 | 64);
    NSWindow *integrated = create(&b, @"Integrated", 8);
    assert(!compact.visible && !integrated.visible);
    assert(compact.toolbar && compact.toolbarStyle == NSWindowToolbarStyleUnifiedCompact);
    assert(compact.level == NSFloatingWindowLevel && !(compact.styleMask & NSWindowStyleMaskResizable));
    assert(!integrated.toolbar && integrated.level == NSNormalWindowLevel);
    assert(integrated.styleMask & NSWindowStyleMaskResizable);
    for (NSWindow *w in @[compact, integrated]) {
        assert(w.styleMask & NSWindowStyleMaskFullSizeContentView);
        assert(w.titlebarAppearsTransparent && w.titleVisibility == NSWindowTitleHidden && !w.movable);
    }
    hdarw_close(a.host);
    hdarw_close(b.host);
}

// Exercise the actual Metal handoff used inside AppKit's resize transaction.
// Both submissions must be pending simultaneously. A single global drawable
// would give the second window the first one's frame, or lose one on teardown.
static void resizeTransactions(Fixture *a, Fixture *b) {
    CAMetalLayer *left = (__bridge CAMetalLayer *)(void *)(uintptr_t)a->meta[0];
    CAMetalLayer *right = (__bridge CAMetalLayer *)(void *)(uintptr_t)b->meta[0];
    assert(left && right && left != right);
    void *first = hdarg_create(a->meta[0], 360, 240, NULL, 0);
    void *second = hdarg_create(b->meta[0], 360, 240, NULL, 0);
    assert(first && second);
    left.presentsWithTransaction = right.presentsWithTransaction = YES;
    assert(!hdarg_submit_frame(first, NULL, 0, 360, 240, 1, 0xff0000ff));
    assert(!hdarg_submit_frame(second, NULL, 0, 360, 240, 1, 0x00ff00ff));
    id<CAMetalDrawable> r = (__bridge_transfer id)hdarg_take_pending_drawable((__bridge void *)right);
    assert(r.layer == right && !hdarg_take_pending_drawable((__bridge void *)right));
    hdarg_destroy(second);
    id<CAMetalDrawable> l = (__bridge_transfer id)hdarg_take_pending_drawable((__bridge void *)left);
    assert(l.layer == left && !hdarg_take_pending_drawable((__bridge void *)left));
    assert(!hdarg_submit_frame(first, NULL, 0, 360, 240, 1, 0xff0000ff));
    hdarg_destroy(first);
    assert(!hdarg_take_pending_drawable((__bridge void *)left));
    left.presentsWithTransaction = right.presentsWithTransaction = NO;
}

static uint32_t *record(Fixture *f, uint32_t kind) {
    for (uint32_t i = 0; i < f->count; ++i)
        if (f->events[i*Words] == kind) return f->events + i*Words;
    return NULL;
}

static NSData *payload(Fixture *f, uint32_t *ev) {
    assert(ev);
    uint32_t i = (uint32_t)(ev - f->events) / Words;
    uint32_t len = hdarw_event_payload(f->host, i, NULL, 0);
    NSMutableData *data = [NSMutableData dataWithLength:len];
    assert(hdarw_event_payload(f->host, i, data.mutableBytes, len) == len);
    return data;
}

static NSData *utf8(NSString *s) { return [s dataUsingEncoding:NSUTF8StringEncoding]; }

static void put32(NSMutableData *d, uint32_t n) { [d appendBytes:&n length:4]; }

static void putString(NSMutableData *d, NSString *s) {
    NSData *encoded = utf8(s);
    put32(d, (uint32_t)encoded.length);
    [d appendData:encoded];
}

static NSData *strings(NSArray<NSString *> *list) {
    NSMutableData *d = [NSMutableData data];
    put32(d, (uint32_t)list.count);
    for (NSString *s in list) putString(d, s);
    return d;
}

static NSData *readBoard(Fixture *f, uint32_t type) {
    uint32_t size = hdarw_clipboard_prepare(f->host, type);
    if (!size) return nil;
    NSMutableData *d = [NSMutableData dataWithLength:size - 1];
    assert(hdarw_clipboard_take(f->host, d.mutableBytes, d.length) == d.length);
    return d;
}

static bool writeBoard(Fixture *f, uint32_t type, NSData *bytes, NSString *fallback) {
    NSData *text = utf8(fallback);
    return hdarw_clipboard_write(f->host, type, bytes.bytes, bytes.length, text.bytes, text.length);
}

static void clipboard(Fixture *a, Fixture *b) {
    hdarw_clipboard_clear(a->host);
    assert(!hdarw_clipboard_formats(a->host) && !readBoard(a, Text));
    uint64_t before = hdarw_clipboard_change_count(a->host);
    assert(writeBoard(a, Text, utf8(@""), nil));
    assert([readBoard(b, Text) isEqualToData:utf8(@"")]);
    assert(hdarw_clipboard_change_count(b->host) != before);
    NSString *big = [@"" stringByPaddingToLength:65535 withString:@"x" startingAtIndex:0];
    NSData *unicode = utf8([big stringByAppendingString:@"🌲のé\nsecond line"]);
    assert(!hdarw_clipboard_set(a->host, unicode.bytes, unicode.length));
    assert(hdarw_clipboard_formats(b->host) & Text);
    assert(hdarw_clipboard_prepare(b->host, Text) == unicode.length + 1);
    // Change the pasteboard between size query and copy.
    assert(writeBoard(a, Html, utf8(@"<i>café</i>"), @"café"));
    NSMutableData *buf = [NSMutableData dataWithLength:unicode.length];
    assert(hdarw_clipboard_take(b->host, buf.mutableBytes, 65536) == unicode.length);
    assert(hdarw_clipboard_take(b->host, buf.mutableBytes, buf.length) == unicode.length);
    assert([buf isEqualToData:unicode]);
    assert([readBoard(a, Text) isEqualToData:utf8(@"café")]);
    assert([readBoard(b, Html) isEqualToData:utf8(@"<i>café</i>")]);
    NSData *rtf = utf8(@"{\\rtf1 Hello}");
    assert(writeBoard(a, Rtf, rtf, @"Hello") && [readBoard(b, Rtf) isEqual:rtf]);
    NSData *url = utf8(@"https://example.org/hirsel");
    assert(writeBoard(a, Url, url, @"Link") && [readBoard(b, Url) isEqual:url]);
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL
        pixelsWide:2 pixelsHigh:1 bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES
        isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
    memset(rep.bitmapData, 255, rep.bytesPerRow);
    NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    assert(writeBoard(a, Png, png, nil) && [readBoard(b, Png) isEqual:png]);
    [board clearContents];
    [board setData:rep.TIFFRepresentation forType:NSPasteboardTypeTIFF];
    assert(hdarw_clipboard_formats(a->host) & Png);
    assert([NSBitmapImageRep imageRepWithData:readBoard(a, Png)].pixelsWide == 2);
    NSData *files = strings(@[@"/tmp/a b.txt", @"/tmp/🌲\n%20.txt"]);
    assert(writeBoard(a, Files, files, nil));
    assert([readBoard(b, Files) isEqual:files]);
    assert(!writeBoard(a, Files, strings(@[@"relative"]), nil));
    assert(!writeBoard(a, Files, [files subdataWithRange:NSMakeRange(0, files.length-1)], nil));
    assert(!writeBoard(a, Png, utf8(@"not an image"), nil));
    assert(!writeBoard(a, Png, [png subdataWithRange:NSMakeRange(0, 8)], nil));
    assert(!writeBoard(a, Url, utf8(@"relative.txt"), @"relative.txt"));
    assert([readBoard(b, Files) isEqual:files]);
    hdarw_watch_clipboard(a->host, 1);
    poll(b); drain(a);
    assert(!record(a, ClipboardChanged));
    [board clearContents];
    [board setString:@"also from a different owner" forType:NSPasteboardTypeString];
    NSTimeInterval deadline = NSProcessInfo.processInfo.systemUptime + 1;
    do {
        b->count = hdarw_poll_events(b->host, 500, b->events, Capacity*Words);
        drain(a);
        assert(!record(b, ClipboardChanged));
    } while (!record(a, ClipboardChanged) && NSProcessInfo.processInfo.systemUptime < deadline);
    uint32_t *change = record(a, ClipboardChanged);
    assert(change && (change[1] | ((uint64_t)change[2] << 32)) == (uint64_t)board.changeCount);
    hdarw_watch_clipboard(a->host, 0);
    hdarw_clipboard_clear(b->host);
    poll(a);
    assert(!record(a, ClipboardChanged));
}

static void isolatedWindows(Fixture *a, NSWindow *wa, Fixture *b, NSWindow *wb) {
    assert(a->meta[3] != b->meta[3] && a->meta[0] != b->meta[0]);
    assert(a->meta[1] == b->meta[1]);
    poll(a);
    drain(b);
    assert(record(a, Focus) && !record(a, Focus)[1]);
    assert(record(b, Focus) && !record(b, Focus)[1]);
    [wa setContentSize:NSMakeSize(400, 270)];
    [wb setContentSize:NSMakeSize(510, 310)];
    id<NSTextInputClient> left = (id)wa.contentView, right = (id)wb.contentView;
    NSString *big = [@"" stringByPaddingToLength:75000 withString:@"語" startingAtIndex:0];
    NSRange nowhere = NSMakeRange(NSNotFound, 0);
    [left insertText:big replacementRange:nowhere];
    [right setMarkedText:@"😀ab" selectedRange:NSMakeRange(2, 1) replacementRange:nowhere];
    assert(!left.hasMarkedText && right.hasMarkedText);
    assert(right.markedRange.length == 4 && right.selectedRange.location == 2);
    poll(b);
    assert(record(b, Resize) && record(b, Resize)[1] == 510);
    drain(a);
    assert(record(a, Resize) && record(a, Resize)[1] == 400);
    assert(!record(a, Preedit) && !record(b, Commit));
    [right insertText:@"次" replacementRange:nowhere];
    assert([payload(a, record(a, Commit)) isEqual:utf8(big)]);
    uint32_t *marked = record(b, Preedit);
    assert(marked && marked[2] == 4 && marked[3] == 5);
    assert([payload(b, marked) isEqual:utf8(@"😀ab")]);
    drain(b);
    assert([payload(b, record(b, Commit)) isEqual:utf8(@"次")]);
    // Overflow before a poll and span two batches. A discarded record
    // must not shift a single subsequent payload.
    drain(a);
    for (int i = 0; i < 300; ++i)
        [left insertText:[NSString stringWithFormat:@"%d", i] replacementRange:nowhere];
    for (int start = 44; start < 300; start += Capacity) {
        drain(a);
        assert(a->count == Capacity);
        for (int i = 0; i < Capacity; ++i)
            assert([payload(a, a->events + i*Words) isEqual:utf8([NSString stringWithFormat:@"%d", start+i])]);
    }
    // Keep an idle window's final geometry ahead of two batches of text.
    [wa setContentSize:NSMakeSize(455, 315)];
    for (int i = 0; i < 300; ++i) [left insertText:@"é" replacementRange:nowhere];
    drain(a);
    assert(record(a, Resize) && record(a, Resize)[1] == 455);
    assert(record(a, WindowChanged));
    drain(a);
    [wa setContentSize:NSMakeSize(400, 270)];
    drain(a);
}

static float scalar(uint32_t bits) {
    float x;
    memcpy(&x, &bits, sizeof(x));
    return x;
}

static IMP originalSend;
static NSWindow *nestedTarget;
static BOOL enteredNested, resumedNested;
static NSUInteger syntheticReleases;
static void handleSynthetic(NSApplication *app, SEL cmd, NSEvent *event) {
    if (event.type == NSEventTypeLeftMouseDown || event.type == NSEventTypeLeftMouseUp ||
        event.type == NSEventTypeLeftMouseDragged ||
        event.type == NSEventTypeRightMouseDown || event.type == NSEventTypeRightMouseUp) {
        if (event.type == NSEventTypeLeftMouseUp && event.eventNumber == 123) ++syntheticReleases;
        if (nestedTarget && event.type == NSEventTypeRightMouseDown && event.window == nestedTarget) {
            enteredNested = YES;
            [nestedTarget setContentSize:NSMakeSize(429, 281)];
            resumedNested = YES;
        }
        return; // suppress default behavior so a hidden test window never comes forward
    }
    ((void(*)(id, SEL, id))originalSend)(app, cmd, event);
}

static void mouse(NSWindow *w, NSEventType type, NSEventModifierFlags flags) {
    NSPoint start = NSMakePoint(type == NSEventTypeLeftMouseDragged ? 93 : 63, 42);
    NSPoint location = [w.contentView convertPoint:start toView:nil];
    NSEvent *event = [NSEvent mouseEventWithType:type location:location modifierFlags:flags
        timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:w.windowNumber
        context:nil eventNumber:123 clickCount:1 pressure:0];
    [NSApp postEvent:event atStart:NO];
}

static void routingAndTeardown(Fixture *a, NSWindow *wa, Fixture *b, NSWindow *wb) {
    Method send = class_getInstanceMethod(NSApp.class, @selector(sendEvent:));
    originalSend = method_setImplementation(send, (IMP)handleSynthetic);
    mouse(wa, NSEventTypeLeftMouseDown, NSEventModifierFlagControl);
    mouse(wa, NSEventTypeLeftMouseUp, 0);
    mouse(wb, NSEventTypeLeftMouseDown, 0);
    mouse(wb, NSEventTypeLeftMouseUp, 0);
    poll(b); drain(a);
    uint32_t *down = record(a, 2), *up = record(a, 3);
    assert(down && up && down[3] == 1 && up[3] == 1 && (down[4] & 2));
    assert(scalar(down[1]) == 63 && scalar(down[2]) == 42);
    assert(record(b, 2) && !record(b, 2)[3] && record(b, 3) && !record(b, 3)[3]);
    // A nested AppKit resize hands control back to Hirsel. Close its owner
    // before the next poll resumes that same native stack in a sibling.
    Fixture nested = {0};
    nestedTarget = create(&nested, @"Suspended resize", 0);
    drain(&nested);
    mouse(nestedTarget, NSEventTypeRightMouseDown, 0);
    poll(a); drain(&nested);
    assert(enteredNested && !resumedNested && record(&nested, Resize));
    assert(!record(a, Resize) && !record(a, 2));
    hdarw_close(nested.host);
    poll(b);
    assert(resumedNested && !record(b, Resize));
    nestedTarget = nil;
    method_setImplementation(send, originalSend);
    // Delivery while nextEventMatchingMask is sleeping must beat the
    // application's long idle timeout, even with display ticks disabled.
    drain(a); drain(b);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        [NSNotificationCenter.defaultCenter postNotificationName:NSCurrentLocaleDidChangeNotification object:nil];
    });
    NSTimeInterval start = NSProcessInfo.processInfo.systemUptime;
    for (int i = 0; i < 32 && !record(a, Settings); ++i)
        a->count = hdarw_poll_events(a->host, 2000, a->events, Capacity*Words);
    drain(b);
    assert(record(a, Settings) && record(b, Settings));
    assert(NSProcessInfo.processInfo.systemUptime - start < 1.5);
}

static void surroundingText(Fixture *a, NSWindow *wa, NSWindow *wb) {
    id<NSTextInputClient> left = (id)wa.contentView, right = (id)wb.contentView;
    // UTF-16 indices 3..7 are UTF-8 bytes 5..10.
    NSData *value = utf8(@"a😀café!");
    hdarw_set_ime_context(a->host, value.bytes, value.length, 5, 10);
    assert(NSEqualRanges(left.selectedRange, NSMakeRange(3, 4)));
    assert(right.selectedRange.location == NSNotFound);
    // The macOS Services menu can send/replace the current selection. The
    // requestor must refuse data when inactive or in a marked composition.
    id<NSServicesMenuRequestor> service = (id)wa.contentView;
    assert(![wa.contentView validRequestorForSendType:NSPasteboardTypeString returnType:nil]);
    hdarw_set_ime_active(a->host, 1);
    assert(wa.firstResponder == wa.contentView);
    assert(hdarw_configure(a->host, 5, 0, 0) && wa.firstResponder == wa.contentView);
    assert(hdarw_configure(a->host, 5, 1, 0) && wa.firstResponder == wa.contentView);
    assert([wa.contentView validRequestorForSendType:NSPasteboardTypeString
                                        returnType:NSPasteboardTypeString] == wa.contentView);
    assert(![wa.contentView validRequestorForSendType:NSPasteboardTypePNG returnType:nil]);
    assert(![service writeSelectionToPasteboard:board types:@[NSPasteboardTypePNG]]);
    assert([service writeSelectionToPasteboard:board types:@[NSPasteboardTypeString]]);
    assert([[board stringForType:NSPasteboardTypeString] isEqual:@"café"]);
    [board clearContents];
    assert([board setString:@"TEA" forType:NSPasteboardTypeString]);
    assert([service readSelectionFromPasteboard:board]);
    assert(NSEqualRanges(left.selectedRange, NSMakeRange(6, 0)));
    assert(![wa.contentView validRequestorForSendType:NSPasteboardTypeString returnType:nil]);
    drain(a);
    uint32_t *replacement = record(a, Commit);
    assert(replacement && replacement[1] == 1 && replacement[4] == 5 && replacement[5] == 10);
    assert([payload(a, replacement) isEqual:utf8(@"TEA")]);
    hdarw_set_ime_context(a->host, value.bytes, value.length, 5, 10);
    NSRange actual;
    NSAttributedString *part = [left attributedSubstringForProposedRange:NSMakeRange(2, 1) actualRange:&actual];
    assert([part.string isEqualToString:@"😀"] && NSEqualRanges(actual, NSMakeRange(1, 2)));
    part = [left attributedSubstringForProposedRange:NSMakeRange(3, NSUIntegerMax) actualRange:&actual];
    assert([part.string isEqualToString:@"café!"] && NSEqualRanges(actual, NSMakeRange(3, 5)));
    [left setMarkedText:[[NSAttributedString alloc] initWithString:@"にほ"]
          selectedRange:NSMakeRange(1, 1) replacementRange:NSMakeRange(3, 4)];
    assert(NSEqualRanges(left.markedRange, NSMakeRange(3, 2)));
    assert(![service readSelectionFromPasteboard:board]);
    assert(NSEqualRanges(left.selectedRange, NSMakeRange(4, 1)));
    part = [left attributedSubstringForProposedRange:NSMakeRange(0, 100) actualRange:&actual];
    assert([part.string isEqualToString:@"a😀にほ!"]);
    [left insertText:@"日本" replacementRange:NSMakeRange(3, 2)];
    assert(!left.hasMarkedText && NSEqualRanges(left.selectedRange, NSMakeRange(5, 0)));
    part = [left attributedSubstringForProposedRange:NSMakeRange(0, 100) actualRange:&actual];
    assert([part.string isEqualToString:@"a😀日本!"]);
    drain(a);
    uint32_t *mark = record(a, Preedit), *commit = record(a, Commit);
    assert(mark && mark[1] == 1 && mark[2] == 3 && mark[3] == 6 && mark[4] == 5 && mark[5] == 10);
    assert(commit && commit[1] == 1 && commit[4] == 5 && commit[5] == 10);
    assert([payload(a, commit) isEqual:utf8(@"日本")]);
    hdarw_set_ime_context(a->host, value.bytes, value.length, 2, 10); // inside a scalar
    assert(left.selectedRange.location == NSNotFound);
    hdarw_set_ime_context(a->host, value.bytes, value.length, 5, 5);
    hdarw_set_ime_active(a->host, 0);
    assert(![wa.contentView validRequestorForSendType:nil returnType:NSPasteboardTypeString]);
    assert(left.selectedRange.location == NSNotFound);
    assert(![left attributedSubstringForProposedRange:NSMakeRange(0, 1) actualRange:&actual]);
    assert(actual.location == NSNotFound);
}

static void windowAndSettings(Fixture *a, NSWindow *wa, Fixture *b, NSWindow *wb) {
    uint32_t info[9], prefs[2];
    uint8_t locale[512];
    uint32_t count = hdarw_screens(a->host, NULL, 0);
    assert(count && count == NSScreen.screens.count);
    uint32_t screens[11 * count];
    assert(hdarw_screens(b->host, screens, 11 * count) == count);
    assert(!scalar(screens[1]) && !scalar(screens[2]));
    double top = NSMaxY(NSScreen.screens.firstObject.frame);
    for (unsigned i = 0; i < count; ++i) {
        NSScreen *screen = NSScreen.screens[i];
        uint32_t *d = screens + 11*i;
        assert(d[0] == [screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue]);
        assert(scalar(d[1]) == NSMinX(screen.frame) && scalar(d[2]) == top - NSMaxY(screen.frame));
        assert(scalar(d[3]) == NSWidth(screen.frame) && scalar(d[4]) == NSHeight(screen.frame));
        assert(scalar(d[5]) == NSMinX(screen.visibleFrame) && scalar(d[6]) == top - NSMaxY(screen.visibleFrame));
        assert(scalar(d[7]) == NSWidth(screen.visibleFrame) && scalar(d[8]) == NSHeight(screen.visibleFrame));
        assert(scalar(d[9]) == screen.backingScaleFactor && d[10] == screen.maximumFramesPerSecond);
    }
    hdarw_set_min_size(a->host, 220, 100);
    assert(!hdarw_configure(a->host, 3, 210, 220));
    assert(hdarw_configure(a->host, 3, 520, 380));
    hdarw_set_min_size(a->host, 590, 490);
    assert(wa.contentMinSize.width == 220 && wa.contentMinSize.height == 100);
    assert(!hdarw_configure(a->host, 1, 200, 200));
    assert(!hdarw_configure(a->host, 1, 600, 300));
    assert(hdarw_configure(a->host, 1, 425, 295));
    assert(hdarw_configure(a->host, 2, 200, 180));
    assert(!hdarw_configure(a->host, 2, NAN, 0));
    assert(hdarw_configure(a->host, 5, 0, 0));
    assert(hdarw_configure(a->host, 6, 1, 0));
    assert(hdarw_configure(a->host, 9, 1, 0));
    assert(hdarw_configure(a->host, 11, 0.75, 0) && wa.alphaValue == 0.75);
    assert(!hdarw_configure(a->host, 11, 2, 0));
    assert(hdarw_window_info(a->host, info, 9));
    assert(scalar(info[0]) == NSMinX(wa.frame) && scalar(info[1]) == top - NSMaxY(wa.frame));
    assert(scalar(info[0]) == 200 && scalar(info[1]) == 180);
    assert(scalar(info[4]) == 425 && scalar(info[5]) == 295);
    assert((info[8] & (16|32|64)) == (32|64));
    assert(wa.documentEdited && wa.level == NSFloatingWindowLevel && !wa.visible);
    assert(!wb.documentEdited && wb.level == NSNormalWindowLevel && !wb.visible);
    assert(hdarw_configure(a->host, 3, 0, 0));
    assert(!hdarw_configure(a->host, 1, 20000, 20000));
    assert(!hdarw_configure(a->host, 2, FLT_MAX, FLT_MAX));
    assert(hdarw_configure(a->host, 5, 1, 0));
    assert(hdarw_configure(a->host, 6, 0, 0));
    assert(hdarw_configure(a->host, 9, 0, 0));
    drain(a);
    assert(record(a, WindowChanged));
    assert(hdarw_configure(a->host, 5, 1, 0));
    assert(hdarw_configure(a->host, 6, 0, 0));
    assert(hdarw_configure(a->host, 9, 0, 0));
    drain(a);
    assert(!record(a, WindowChanged));
    for (int i = 0; i < 2; ++i) {
        wa.appearance = [NSAppearance appearanceNamed:i ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
        uint32_t n = hdarw_settings(a->host, prefs, 2, locale, sizeof locale);
        assert(n && n <= sizeof locale);
        assert([utf8(NSLocale.currentLocale.localeIdentifier) isEqual:[NSData dataWithBytes:locale length:n]]);
        assert((prefs[0] & 1) == i);
        uint32_t actualAccent = prefs[1];
        [wa.effectiveAppearance performAsCurrentDrawingAppearance:^{
            NSColor *color = [NSColor.controlAccentColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
            uint32_t rgb = ((uint32_t)lround(color.redComponent * 255) << 16)
                         | ((uint32_t)lround(color.greenComponent * 255) << 8)
                         | (uint32_t)lround(color.blueComponent * 255);
            assert(actualAccent == rgb);
        }];
        assert(!!(prefs[0] & 2) == NSWorkspace.sharedWorkspace.accessibilityDisplayShouldIncreaseContrast);
        assert(!!(prefs[0] & 4) == NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion);
        assert(!!(prefs[0] & 8) == NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceTransparency);
    }
    wa.appearance = nil;
    [NSNotificationCenter.defaultCenter postNotificationName:NSSystemColorsDidChangeNotification object:nil];
    drain(a); drain(b);
    assert(record(a, Settings) && record(b, Settings));
    [NSWorkspace.sharedWorkspace.notificationCenter
        postNotificationName:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification object:NSWorkspace.sharedWorkspace];
    drain(b);
    assert(record(b, Settings));
    [NSNotificationCenter.defaultCenter postNotificationName:NSCurrentLocaleDidChangeNotification object:nil];
    drain(b);
    assert(record(b, Settings));
    drain(a);
    dispatch_semaphore_t posted = dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
        [NSNotificationCenter.defaultCenter postNotificationName:NSCurrentLocaleDidChangeNotification object:nil];
        dispatch_semaphore_signal(posted);
    });
    assert(!dispatch_semaphore_wait(posted, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)));
    drain(a);
    assert(!record(a, Settings));
    for (int i = 0; i < 5 && !record(a, Settings); ++i)
        a->count = hdarw_poll_events(a->host, 50, a->events, Capacity*Words);
    drain(b);
    assert(record(a, Settings) && record(b, Settings));
}

// Exercise AppKit's panel construction and its completion block without
// showing an interactive sheet or picking a file on the user's behalf.
typedef void (^SheetDone)(NSModalResponse);
static SheetDone completion;
static id sheet;
static NSWindow *owner;
static void captureSheet(id self, SEL cmd, NSWindow *window, SheetDone done) {
    owner = window;
    sheet = self;
    completion = [done copy];
}
static NSArray<NSURL *> *testURLs(id self, SEL cmd) {
    return @[[NSURL fileURLWithPath:@"/tmp/one 🌳"], [NSURL fileURLWithPath:@"/tmp/another"]];
}
static NSURL *testURL(id self, SEL cmd) { return [NSURL fileURLWithPath:@"/tmp/save me.txt"]; }

static NSData *panelWire(unsigned kind, NSString *folder, NSString *name, NSArray *ext) {
    NSMutableData *data = [NSMutableData data];
    put32(data, kind);
    put32(data, kind == 1);
    put32(data, 1);
    putString(data, @"Select a document");
    putString(data, @"Choose");
    putString(data, folder);
    putString(data, name);
    [data appendData:strings(ext)];
    return data;
}

static NSData *alertWire(void) {
    NSMutableData *data = [NSMutableData data];
    put32(data, 4); put32(data, 0); put32(data, 1);
    putString(data, @"Close window?");
    putString(data, @"Changes will be lost.");
    [data appendData:strings(@[@"Close", @"Stay"])];
    return data;
}

static bool begin(Fixture *f, uint32_t req, NSData *wire) {
    return hdarw_begin_dialog(f->host, req, wire.bytes, wire.length);
}

static id<NSAccessibility> accessibleElement(Fixture *f, NSWindow *window, uint32_t role, uint32_t flags) {
    // Both windows intentionally use the same local node id.
    uint32_t nodes[40] = {[0] = 1, [11] = 1, [20] = 2, [21] = role, [22] = flags, [28] = 5};
    float frame[] = {7, 9, 40, 26};
    memcpy(nodes + 23, frame, sizeof frame);
    assert(hdarw_sync_a11y(f->host, 1, 0, 0x30000000aull, nodes, 40, (const uint8_t *)"Print", 5) == 1);
    return window.contentView.accessibilityChildren.firstObject;
}

static void cancelAlert(NSWindow *window, SEL cmd, NSWindow *panel, NSInteger response) {
    assert(window == owner && panel == [sheet window] && response == NSModalResponseCancel);
    completion(response);
}

static void dialogs(Fixture *a, NSWindow *wa, Fixture *b, NSWindow *wb) {
    uint32_t clickable = 1u << 17;
    SEL press = @selector(accessibilityPerformPress);
    id<NSAccessibility> other = accessibleElement(b, wb, 2, clickable);
    id<NSAccessibility> label = accessibleElement(a, wa, 3, 0);
    assert([label.accessibilityRole isEqual:NSAccessibilityStaticTextRole]);
    assert(![label isAccessibilitySelectorAllowed:press] && ![label accessibilityPerformPress]);
    id<NSAccessibility> disabled = accessibleElement(a, wa, 2, clickable | 2);
    assert(![disabled isAccessibilitySelectorAllowed:press] && ![disabled accessibilityPerformPress]);
    id<NSAccessibility> button = accessibleElement(a, wa, 2, clickable);
    assert([button.accessibilityLabel isEqual:@"Print"] && [button.accessibilityRole isEqual:NSAccessibilityButtonRole]);
    assert([button isAccessibilitySelectorAllowed:@selector(accessibilityLabel)]);
    assert([button isAccessibilitySelectorAllowed:press]);
    assert(button == disabled && button != other && [button accessibilityPerformPress]);
    drain(a); drain(b);
    assert(record(a, 2) && record(a, 3) && !record(b, 2));
    assert(scalar(record(a, 2)[1]) == 27 && scalar(record(a, 2)[2]) == 22);
    SEL increment = @selector(accessibilityPerformIncrement);
    SEL decrement = @selector(accessibilityPerformDecrement);
    assert(![button isAccessibilitySelectorAllowed:increment] && ![button accessibilityPerformShowMenu]);
    id<NSAccessibility> popup = accessibleElement(a, wa, 15, clickable | (1u << 11));
    assert([popup accessibilityPerformShowMenu]);
    drain(a);
    assert(record(a, 2) && record(a, 3));
    uint32_t range = (1u << 15) | (1u << 18) | (1u << 19);
    id<NSAccessibility> slider = accessibleElement(a, wa, 12, range);
    assert([slider isAccessibilitySelectorAllowed:increment] && [slider isAccessibilitySelectorAllowed:decrement]);
    assert(![slider accessibilityPerformPress]);
    assert([slider accessibilityPerformIncrement] && [slider accessibilityPerformDecrement]);
    drain(a); drain(b);
    uint32_t *step = record(a, 34);
    assert(step && step[1] == 2 && step[2] == 1 && step[3] == 10 && step[4] == 3 && !record(b, 34));
    assert(step[Words] == 34 && step[Words + 2] == 2 && !record(a, 2));
    slider = accessibleElement(a, wa, 12, range | (1u << 13));
    assert(![slider isAccessibilitySelectorAllowed:decrement] && ![slider accessibilityPerformIncrement]);
    button = accessibleElement(a, wa, 2, clickable);
    assert(!begin(a, 0, panelWire(3, @"relative", @"", @[])));
    assert(!begin(a, 0, panelWire(3, @"", @"../bad", @[])));
    assert(!begin(a, 0, panelWire(1, @"", @"", @[@".png"])));
    assert(!begin(a, 0, utf8(@"bad")));
    assert(!hdarw_cancel_dialog(a->host));
    SEL sel = @selector(beginSheetModalForWindow:completionHandler:);
    Method alert = class_getInstanceMethod(NSAlert.class, sel);
    IMP oldAlert = method_setImplementation(alert, (IMP)captureSheet);
    assert(begin(a, 10, alertWire()));
    NSAlert *notice = sheet;
    assert(owner == wa && notice.alertStyle == NSAlertStyleWarning);
    assert([notice.buttons.firstObject.title isEqual:@"Close"]);
    assert([notice.buttons.lastObject.keyEquivalent isEqual:@"\033"]);
    assert(!begin(a, 11, alertWire()));
    assert(![button isAccessibilitySelectorAllowed:press] && ![button accessibilityPerformPress]);
    SheetDone stale = completion;
    completion(NSAlertSecondButtonReturn);
    assert(!begin(a, 10, alertWire()));
    drain(a); drain(b);
    uint32_t *r = record(a, Dialog);
    assert(r && r[1] == 10 && r[2] == 2 && r[3] == 1 && !record(b, Dialog));
    assert(begin(a, 10, alertWire()));
    stale(NSAlertFirstButtonReturn);
    drain(a);
    assert(!record(a, Dialog));
    Method cancel = class_getInstanceMethod(wa.class, @selector(endSheet:returnCode:));
    IMP previousCancel = method_setImplementation(cancel, (IMP)cancelAlert);
    assert(hdarw_cancel_dialog(a->host));
    method_setImplementation(cancel, previousCancel);
    drain(a);
    r = record(a, Dialog);
    assert(r && r[1] == 10 && !r[2] && !hdarw_cancel_dialog(a->host));
    method_setImplementation(alert, oldAlert);
    // Stand in for only the interactive operation. Check a real configured
    // NSOpenPanel/NSSavePanel and substitute the result URLs.
    for (unsigned kind = 1; kind <= 3; ++kind) {
        Class cls = kind == 3 ? [NSSavePanel savePanel].class : [NSOpenPanel openPanel].class;
        Method present = class_getInstanceMethod(cls, sel);
        IMP previous = method_setImplementation(present, (IMP)captureSheet);
        NSArray *ext = kind == 2 ? @[] : @[@"txt", @"md"];
        NSMutableData *data = [panelWire(kind, @"/tmp", kind == 3 ? @"save me.txt" : @"", ext) mutableCopy];
        if (kind == 1) {
            NSMutableData *invalid = [data mutableCopy];
            put32(invalid, 1); put32(invalid, 2); putString(invalid, @"image/*");
            assert(!begin(a, 0, invalid));
            put32(data, 2);
            put32(data, 1); putString(data, @"public.image");
            put32(data, 2); putString(data, @"video/mp4");
        }
        sheet = nil;
        assert(begin(a, 40 + kind, data));
        assert(sheet && owner == wa);
        NSSavePanel *panel = sheet;
        assert(panel.showsHiddenFiles && [panel.prompt isEqual:@"Choose"]);
        assert([panel.message isEqual:@"Select a document"] && [panel.title isEqual:panel.message]);
        if (kind == 3) assert([panel.nameFieldStringValue isEqual:@"save me.txt"]);
        else {
            NSOpenPanel *open = sheet;
            assert(open.canChooseDirectories == (kind == 2));
            assert(open.canChooseFiles == (kind == 1));
            assert(open.allowsMultipleSelection == (kind == 1));
        }
        if (kind == 1) {
            assert(panel.allowedContentTypes.count == 4);
            assert([panel.allowedContentTypes[2].identifier isEqual:@"public.image"]);
            assert([panel.allowedContentTypes[3].preferredMIMEType isEqual:@"video/mp4"]);
        }
        if (kind == 3) assert(panel.allowedContentTypes.count == 2);
        Method urls = class_getInstanceMethod(cls, kind == 3 ? @selector(URL) : @selector(URLs));
        IMP oldURLs = method_setImplementation(urls, kind == 3 ? (IMP)testURL : (IMP)testURLs);
        completion(kind == 2 ? NSModalResponseCancel : NSModalResponseOK);
        method_setImplementation(urls, oldURLs);
        method_setImplementation(present, previous);
        drain(a);
        r = record(a, Dialog);
        assert(r && r[1] == 40 + kind && r[2] == (kind == 2 ? 0 : 1));
        if (kind == 1) assert([payload(a, r) isEqual:strings((@[@"/tmp/one 🌳", @"/tmp/another"]))]);
        if (kind == 3) assert([payload(a, r) isEqual:strings(@[@"/tmp/save me.txt"])]);
    }
    // A held completion must not address an unrelated window after teardown.
    Fixture closed = {0};
    create(&closed, @"Closing", 0);
    oldAlert = method_setImplementation(alert, (IMP)captureSheet);
    assert(begin(&closed, 999, alertWire()));
    method_setImplementation(alert, oldAlert);
    hdarw_close(closed.host);
    completion(NSAlertFirstButtonReturn);
    drain(a); drain(b);
    assert(!record(a, Dialog) && !record(b, Dialog));
    completion = nil;
    sheet = nil;
    owner = nil;
}

static NSInteger childResult;
static void captureChild(NSWindow *parent, SEL cmd, NSWindow *child, SheetDone done) {
    owner = parent;
    sheet = child;
    completion = [done copy];
    childResult = -1;
}

static void endChild(NSWindow *parent, SEL cmd, NSWindow *child, NSInteger response) {
    assert(owner == parent && child == sheet && childResult == -1);
    childResult = response;
}

static void customSheets(Fixture *a, NSWindow *wa, Fixture *b, NSWindow *wb) {
    Method show = class_getInstanceMethod(wa.class, @selector(beginSheet:completionHandler:));
    Method end = class_getInstanceMethod(wa.class, @selector(endSheet:returnCode:));
    IMP oldShow = method_setImplementation(show, (IMP)captureChild);
    IMP oldEnd = method_setImplementation(end, (IMP)endChild);
    assert(!hdarw_begin_sheet(a->host, a->host, 80));
    assert(hdarw_begin_sheet(a->host, b->host, 80));
    assert(owner == wa && sheet == wb);
    assert(!begin(a, 81, alertWire()) && !begin(b, 81, alertWire()));
    assert(!hdarw_begin_sheet(b->host, a->host, 82));
    assert(!hdarw_end_sheet(b->host, a->host, 3));
    assert(hdarw_end_sheet(a->host, b->host, 3));
    assert(!hdarw_cancel_dialog(a->host) && !hdarw_end_sheet(a->host, b->host, 3));
    SheetDone stale = completion;
    completion(childResult);
    assert(!hdarw_begin_sheet(a->host, b->host, 80));
    drain(a); drain(b);
    uint32_t *r = record(a, Dialog);
    assert(r && r[1] == 80 && r[2] == 2 && r[3] == 3 && !record(b, Dialog));
    assert(hdarw_begin_sheet(a->host, b->host, 80));
    stale(1004);
    assert(hdarw_cancel_dialog(a->host) && childResult == 0);
    completion(childResult);
    drain(a);
    r = record(a, Dialog);
    assert(r && r[1] == 80 && !r[2]);
    Fixture other = {0};
    create(&other, @"Custom Sheet", 0);
    assert(hdarw_begin_sheet(a->host, other.host, 81));
    hdarw_close(other.host);
    assert(childResult == 0);
    completion(childResult);
    drain(a);
    r = record(a, Dialog);
    assert(r && r[1] == 81 && !r[2]);
    create(&other, @"Custom Parent", 0);
    assert(hdarw_begin_sheet(other.host, b->host, 82));
    hdarw_close(other.host);
    assert(childResult == 0);
    completion(childResult);
    assert(hdarw_begin_sheet(a->host, b->host, 83));
    completion(0);
    drain(a); drain(b);
    assert(!record(b, Dialog));
    method_setImplementation(show, oldShow);
    method_setImplementation(end, oldEnd);
    sheet = owner = nil;
    completion = nil;
}

static NSData *menuItems(uint32_t command) {
    NSMutableData *data = [NSMutableData data];
    put32(data, 3);
    put32(data, 1); put32(data, command); put32(data, 3); put32(data, 8);
    putString(data, @"Checked"); putString(data, @"k");
    put32(data, 0);
    put32(data, 2); putString(data, @"Tools");
    put32(data, 1);
    put32(data, 1); put32(data, 4); put32(data, 0); put32(data, 0);
    putString(data, @"Disabled"); putString(data, @"");
    return data;
}

static bool installMenu(Fixture *f, NSString *title, uint32_t command) {
    NSMutableData *data = [NSMutableData data];
    put32(data, 1);
    putString(data, title);
    [data appendData:menuItems(command)];
    return hdarw_set_menu(f->host, data.bytes, data.length);
}

static NSEvent *commandKey(NSWindow *w, NSString *key, unsigned short code) {
    return [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
        modifierFlags:NSEventModifierFlagCommand timestamp:NSProcessInfo.processInfo.systemUptime
        windowNumber:w.windowNumber context:nil characters:key charactersIgnoringModifiers:key
        isARepeat:NO keyCode:code];
}

static BOOL capturePopup(NSMenu *self, SEL cmd, NSMenuItem *item, NSPoint p, NSView *view) {
    assert(p.x == 26.5 && p.y == 42 && [view.window.title isEqual:@"Right"]);
    [self performActionForItemAtIndex:0];
    return YES;
}

// Exercise the status menu's lifecycle without changing the test user's
// system-wide menu bar. The menus, items and command routing are real.
@interface LocalStatusItem : NSObject
@property(strong) NSButton *button;
@property(strong) NSMenu *menu;
@end
@implementation LocalStatusItem
@end

@interface LocalBar : NSObject
@property(strong) LocalStatusItem *item;
@end
@implementation LocalBar
- (id)statusItemWithLength:(CGFloat)length {
    assert(!self.item && length == NSVariableStatusItemLength);
    self.item = [LocalStatusItem new];
    self.item.button = [NSButton new];
    return self.item;
}
- (void)removeStatusItem:(id)item {
    assert(item == self.item);
    self.item = nil;
}
@end

static LocalBar *testBar;
static id localBar(id self, SEL cmd) { return testBar; }

static void auxiliaryMenus(Fixture *a) {
    Fixture extra = {0};
    create(&extra, @"Hidden owner", 0);
    NSData *options = menuItems(917);
    uint32_t none = 0;
    assert(hdarw_auxiliary_menu(extra.host, 1, NULL, 0, options.bytes, options.length));
    NSMenu *dock = [NSApp.delegate applicationDockMenu:NSApp];
    assert(dock && dock.numberOfItems == 3);
    [dock performActionForItemAtIndex:0];
    drain(&extra);
    assert(record(&extra, Menu) && record(&extra, Menu)[1] == 917);
    assert(hdarw_auxiliary_menu(extra.host, 1, NULL, 0, (const uint8_t *)&none, 4));
    assert(![NSApp.delegate applicationDockMenu:NSApp]);
    NSMutableData *share = [NSMutableData data];
    put32(share, 1); put32(share, 3); putString(share, @"A note 🎵");
    // Validate the system menu item without invoking it or sharing anything.
    assert(hdarw_auxiliary_menu(extra.host, 1, NULL, 0, share.bytes, share.length));
    NSMenuItem *shareItem = [NSApp.delegate applicationDockMenu:NSApp].itemArray.firstObject;
    assert(shareItem && shareItem.action && shareItem.title.length);
    assert([shareItem.representedObject isKindOfClass:NSSharingServicePicker.class]);
    testBar = [LocalBar new];
    Method bar = class_getClassMethod(NSStatusBar.class, @selector(systemStatusBar));
    IMP old = method_setImplementation(bar, (IMP)localBar);
    assert(!hdarw_auxiliary_menu(extra.host, 2, NULL, 0, options.bytes, options.length));
    assert(hdarw_auxiliary_menu(extra.host, 2, (const uint8_t *)"H", 1, options.bytes, options.length));
    LocalStatusItem *item = testBar.item;
    assert([item.button.title isEqual:@"H"] && item.menu.numberOfItems == 3);
    assert(hdarw_auxiliary_menu(extra.host, 2, (const uint8_t *)"H2", 2, options.bytes, options.length));
    assert(item == testBar.item && [item.button.title isEqual:@"H2"]);
    [item.menu performActionForItemAtIndex:0];
    drain(&extra); drain(a);
    assert(record(&extra, Menu) && record(&extra, Menu)[1] == 917 && !record(a, Menu));
    assert(hdarw_auxiliary_menu(extra.host, 2, NULL, 0, (const uint8_t *)&none, 4));
    assert(!testBar.item);
    assert(hdarw_auxiliary_menu(extra.host, 2, (const uint8_t *)"H", 1, options.bytes, options.length));
    hdarw_close(extra.host);
    assert(!testBar.item);
    method_setImplementation(bar, old);
    testBar = nil;
    [item.menu update];
    assert(!item.menu.itemArray.firstObject.enabled);
}

static void shiftedCommands(Fixture *a, Fixture *b, NSWindow *wb) {
    [NSNotificationCenter.defaultCenter postNotificationName:NSWindowDidBecomeKeyNotification object:wb];
    for (int enabled = 1; enabled >= 0; --enabled) {
        NSMutableData *data = [NSMutableData data];
        put32(data, 2); putString(data, @"File"); put32(data, 2);
        put32(data, 1); put32(data, 110); put32(data, 1); put32(data, 8);
        putString(data, @"Save"); putString(data, @"s");
        put32(data, 1); put32(data, 111); put32(data, enabled); put32(data, 9);
        putString(data, @"Save a Copy…"); putString(data, @"s");
        putString(data, @"View"); put32(data, 1);
        put32(data, 1); put32(data, 112); put32(data, enabled); put32(data, 9);
        putString(data, @"Split Down"); putString(data, @"d");
        assert(hdarw_set_menu(b->host, data.bytes, data.length));
        // A shifted menu binding must leave the unmodified letter with
        // Command available to the focused editor (Select Next).
        [NSApp postEvent:commandKey(wb, @"d", 2) atStart:NO];
        poll(a); drain(b);
        assert(!record(b, Menu) && record(b, Key) && record(b, Key)[2] == 'D');
        [NSApp postEvent:commandKey(wb, @"s", 1) atStart:NO];
        poll(a); drain(b);
        assert(!record(a, Menu) && record(b, Menu) && record(b, Menu)[1] == 110);
        // Shift can be represented in the key text as well as the flags.
        // Never allow Save a Copy to fall through to Save.
        for (NSString *key in @[@"S", @"s"]) {
            [NSApp postEvent:[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
                modifierFlags:NSEventModifierFlagCommand | NSEventModifierFlagShift
                timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:wb.windowNumber
                context:nil characters:key charactersIgnoringModifiers:key isARepeat:NO keyCode:1] atStart:NO];
            poll(a); drain(b);
            assert(!record(a, Menu) && !record(b, Key));
            if (enabled) assert(record(b, Menu) && record(b, Menu)[1] == 111);
            else assert(!record(b, Menu));
        }
    }
}

static void closeShortcut(Fixture *a, Fixture *b, NSWindow *wb) {
    [NSNotificationCenter.defaultCenter postNotificationName:NSWindowDidBecomeKeyNotification object:wb];
    for (int enabled = 1; enabled >= 0; --enabled) {
        NSMutableData *data = [NSMutableData data];
        put32(data, 1); putString(data, @"File"); put32(data, 1);
        put32(data, 1); put32(data, 129); put32(data, enabled); put32(data, 8);
        putString(data, @"Close Tab"); putString(data, @"w");
        assert(hdarw_set_menu(b->host, data.bytes, data.length));
        NSMenu *bar = NSApp.mainMenu;
        // A rejected replacement must not leave the shortcut pointing at its discarded menu.
        put32(data, 0);
        assert(!hdarw_set_menu(b->host, data.bytes, data.length));
        assert(NSApp.mainMenu == bar);
        NSMenu *file = [bar itemWithTitle:@"File"].submenu;
        assert([file itemWithTitle:@"Close Tab"].keyEquivalentModifierMask == NSEventModifierFlagCommand);
        assert([file itemWithTitle:@"Close Window"].keyEquivalentModifierMask ==
               (NSEventModifierFlagCommand | NSEventModifierFlagShift));
        [NSApp postEvent:commandKey(wb, @"w", 13) atStart:NO];
        poll(a); drain(b);
        assert(!record(a, Menu) && !record(a, Close));
        assert(!record(b, Key) && !record(b, Close));
        if (enabled) assert(record(b, Menu) && record(b, Menu)[1] == 129);
        else assert(!record(b, Menu));
    }
    [NSApp postEvent:[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
        modifierFlags:NSEventModifierFlagCommand | NSEventModifierFlagShift
        timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:wb.windowNumber
        context:nil characters:@"W" charactersIgnoringModifiers:@"W" isARepeat:NO keyCode:13] atStart:NO];
    poll(b); drain(a);
    assert(record(b, Close) && !record(b, Close)[1] && record(b, Close)[2] && !record(b, Menu));
    assert(!record(a, Close));
    uint32_t none = 0;
    assert(hdarw_set_menu(b->host, (const uint8_t *)&none, 4));
    [NSApp postEvent:commandKey(wb, @"w", 13) atStart:NO];
    poll(b);
    assert(record(b, Close) && !record(b, Close)[1] && record(b, Close)[2] && !record(b, Menu));
}

static void menus(Fixture *a, NSWindow *wa, Fixture *b, NSWindow *wb) {
    assert(installMenu(a, @"Project", 321));
    assert(installMenu(b, @"File", 456));
    [NSNotificationCenter.defaultCenter postNotificationName:NSWindowDidBecomeKeyNotification object:wa];
    NSMenu *bar = NSApp.mainMenu;
    NSMenu *menu = [bar itemWithTitle:@"Project"].submenu;
    [menu update];
    assert(menu && menu.numberOfItems == 3 && menu.itemArray[1].separatorItem);
    NSMenuItem *checked = menu.itemArray.firstObject;
    NSMenu *sub = menu.itemArray.lastObject.submenu;
    [sub update];
    assert(!sub.itemArray.firstObject.enabled);
    assert(checked.state == NSControlStateValueOn && checked.enabled);
    assert([checked.keyEquivalent isEqual:@"k"]);
    assert(checked.keyEquivalentModifierMask == NSEventModifierFlagCommand);
    assert([bar itemWithTitle:@"Window"].submenu == NSApp.windowsMenu);
    assert([bar.itemArray.firstObject.submenu itemWithTitle:@"Services"].submenu == NSApp.servicesMenu);
    assert([bar.itemArray.firstObject.submenu.itemArray.firstObject.title hasPrefix:@"About "]);
    assert([[bar itemWithTitle:@"Edit"].submenu itemWithTitle:@"Paste"]);
    assert([[bar itemWithTitle:@"Edit"].submenu itemWithTitle:@"Emoji & Symbols"]);
    assert([[bar itemWithTitle:@"File"].submenu itemWithTitle:@"Close Window"]);
    assert(!hdarw_set_menu(a->host, (const uint8_t *)"bad", 3));
    assert(NSApp.mainMenu == bar);
    [menu performActionForItemAtIndex:0];
    drain(a); drain(b);
    assert(!record(b, Menu) && record(a, Menu) && record(a, Menu)[1] == 321);
    assert([bar performKeyEquivalent:commandKey(wa, @"k", 40)]);
    drain(a);
    assert(record(a, Menu) && record(a, Menu)[1] == 321);
    [NSNotificationCenter.defaultCenter postNotificationName:NSWindowDidBecomeKeyNotification object:wb];
    assert(NSApp.mainMenu != bar && ![NSApp.mainMenu itemWithTitle:@"Project"]);
    NSMenu *file = [NSApp.mainMenu itemWithTitle:@"File"].submenu;
    assert([file itemWithTitle:@"Close Window"]);
    [file performActionForItemAtIndex:[file indexOfItemWithTitle:@"Checked"]];
    drain(a); drain(b);
    assert(!record(a, Menu) && record(b, Menu) && record(b, Menu)[1] == 456);
    NSData *items = menuItems(654);
    assert(hdarw_popup_menu(b->host, items.bytes, items.length, 26.5, 42));
    assert(!hdarw_popup_menu(b->host, items.bytes, items.length, 26.5, 42));
    Method popup = class_getInstanceMethod(NSMenu.class, @selector(popUpMenuPositioningItem:atLocation:inView:));
    IMP old = method_setImplementation(popup, (IMP)capturePopup);
    poll(a); drain(b);
    method_setImplementation(popup, old);
    assert(!record(a, Menu) && record(b, Menu) && record(b, Menu)[1] == 654);
    uint32_t empty = 0;
    assert(hdarw_set_menu(b->host, (const uint8_t *)&empty, 4));
    assert(![[NSApp.mainMenu itemWithTitle:@"File"].submenu itemWithTitle:@"Checked"]);
    // Keys for both windows in a single pass, even with no key window.
    [NSApp postEvent:commandKey(wa, @"k", 40) atStart:NO];
    [NSApp postEvent:commandKey(wb, @"c", 8) atStart:NO];
    poll(b); drain(a);
    assert(record(a, Menu) && record(a, Menu)[1] == 321 && !record(a, Key));
    assert(record(b, Key) && record(b, Key)[2] == 'C' && !record(b, Menu));
}

@interface LocalDrag : NSObject
@property NSPoint draggingLocation;
@property NSDragOperation draggingSourceOperationMask;
@end
@implementation LocalDrag
- (NSPasteboard *)draggingPasteboard { return board; }
@end

static void drops(Fixture *a, NSWindow *wa, Fixture *b) {
    LocalDrag *d = [LocalDrag new];
    d.draggingLocation = [wa.contentView convertPoint:NSMakePoint(14, 33) toView:nil];
    d.draggingSourceOperationMask = NSDragOperationCopy;
    id<NSDraggingDestination> view = (id)wa.contentView;
    assert(writeBoard(b, Text, utf8(@"drop me"), nil));
    assert([view draggingEntered:(id)d] == NSDragOperationNone);
    hdarw_set_drop_types(a->host, Files | Text);
    assert([view draggingEntered:(id)d] == NSDragOperationCopy);
    assert([view performDragOperation:(id)d]);
    drain(a); drain(b);
    assert(record(a, Drag) && !record(b, Drop));
    uint32_t *r = record(a, Drop);
    assert(r && r[3] == Text && scalar(r[1]) == 14 && scalar(r[2]) == 33);
    assert([payload(a, r) isEqual:utf8(@"drop me")]);
    NSData *paths = strings(@[@"/tmp/a b", @"/tmp/∂"]);
    assert(writeBoard(b, Files, paths, nil));
    assert([view performDragOperation:(id)d]);
    drain(a);
    r = record(a, Drop);
    assert(r && r[3] == Files && [payload(a, r) isEqual:paths]);
    d.draggingSourceOperationMask = NSDragOperationMove;
    assert(![view performDragOperation:(id)d]);
    [view draggingExited:(id)d];
    drain(a);
    assert(record(a, Drag) && !record(a, Drag)[3] && !record(a, Drop));
    hdarw_set_drop_types(a->host, 0);
}

static NSUInteger heldButtons;
static NSUInteger mouseButtons(id self, SEL cmd) { return heldButtons; }
static NSArray<NSDraggingItem *> *exported;
static NSDraggingSession *session;
static id captureDrag(NSView *view, SEL cmd, NSArray *items, NSEvent *event, id<NSDraggingSource> source) {
    assert(event.type == NSEventTypeLeftMouseDragged && event.window.contentView == view && (id)source == view);
    exported = items;
    session = (id)[NSObject new];
    assert([source draggingSession:session sourceOperationMaskForDraggingContext:NSDraggingContextOutsideApplication]
           == NSDragOperationCopy);
    assert([source draggingSession:session sourceOperationMaskForDraggingContext:NSDraggingContextWithinApplication]
           == NSDragOperationCopy);
    return session;
}

static void outgoing(Fixture *a, NSWindow *wa, Fixture *b) {
    Method send = class_getInstanceMethod(NSApp.class, @selector(sendEvent:));
    originalSend = method_setImplementation(send, (IMP)handleSynthetic);
    Method start = class_getInstanceMethod(wa.contentView.class, @selector(beginDraggingSessionWithItems:event:source:));
    IMP oldStart = method_setImplementation(start, (IMP)captureDrag);
    Method pressed = class_getClassMethod(NSEvent.class, @selector(pressedMouseButtons));
    IMP oldPressed = method_setImplementation(pressed, (IMP)mouseButtons);
    id<NSDraggingSource> source = (id)wa.contentView;
    NSInteger before = board.changeCount;
    for (NSNumber *n in @[@(Text), @(Url), @(Files)]) {
        unsigned kind = n.unsignedIntValue;
        NSString *text = kind == Url ? @"https://example.org" : @"text 🍏";
        NSData *bytes = kind == Files ? strings(@[@"/tmp/a b", @"/tmp/🎵"]) : utf8(text);
        heldButtons = 1;
        assert(!hdarw_begin_drag(a->host, kind, bytes.bytes, bytes.length));
        mouse(wa, NSEventTypeLeftMouseDown, 0);
        poll(a);
        assert(!hdarw_begin_drag(a->host, kind, bytes.bytes, bytes.length)); // press alone
        mouse(wa, NSEventTypeLeftMouseDragged, 0);
        poll(a);
        assert(!hdarw_begin_drag(b->host, kind, bytes.bytes, bytes.length));
        heldButtons = 0;
        assert(!hdarw_begin_drag(a->host, kind, bytes.bytes, bytes.length)); // stale
        heldButtons = 1;
        assert(!hdarw_begin_drag(a->host, Files, (const uint8_t *)"bad", 3));
        assert(hdarw_begin_drag(a->host, kind, bytes.bytes, bytes.length));
        assert(!hdarw_begin_drag(a->host, kind, bytes.bytes, bytes.length));
        assert(exported.count == (kind == Files ? 2 : 1));
        NSDraggingItem *item = exported.firstObject;
        assert(NSMidX(item.draggingFrame) == 93 && NSMidY(item.draggingFrame) == 42);
        assert(item.imageComponents.count == 1 && item.imageComponents.firstObject.contents);
        if (kind == Files) {
            assert([[(NSURL *)item.item path] isEqual:@"/tmp/a b"]);
            assert([[(NSURL *)exported.lastObject.item path] isEqual:@"/tmp/🎵"]);
        } else {
            NSPasteboardItem *writer = item.item;
            assert([[writer stringForType:NSPasteboardTypeString] isEqual:text]);
            if (kind == Url) assert([[writer stringForType:NSPasteboardTypeURL] isEqual:text]);
        }
        drain(a);
        assert(record(a, 5) && !record(a, 3));
        [source draggingSession:session endedAtPoint:NSZeroPoint operation:kind == Url ? 0 : NSDragOperationCopy];
        drain(a); drain(b);
        assert(!record(b, DragFinished) && record(a, DragFinished) && record(a, DragFinished)[1] == (kind != Url));
        [source draggingSession:session endedAtPoint:NSZeroPoint operation:NSDragOperationCopy];
        heldButtons = 0;
        mouse(wa, NSEventTypeLeftMouseUp, 0);
        poll(a);
        assert(!record(a, 3) && !record(a, DragFinished) && board.changeCount == before);
    }
    session = nil;
    exported = nil;
    method_setImplementation(pressed, oldPressed);
    method_setImplementation(start, oldStart);
    method_setImplementation(send, originalSend);
}

static NSURL *opened;
static BOOL interceptURL(NSWorkspace *self, SEL cmd, NSURL *url) {
    opened = url;
    return YES;
}
static NSURL *interceptURLCheck(NSWorkspace *self, SEL cmd, NSURL *url) {
    return [url.scheme isEqual:@"tel"] ? [NSURL fileURLWithPath:@"/unused"] : nil;
}
static void interceptFinder(NSWorkspace *self, SEL cmd, NSArray<NSURL *> *urls) {
    opened = urls.firstObject;
}

static BOOL performAction(Fixture *f, uint32_t action, NSString *value) {
    NSData *data = utf8(value);
    return hdarw_workspace_action(f->host, action, data.bytes, data.length);
}

static void services(Fixture *a, NSWindow *wa, Fixture *b) {
    // Exercise parsing and handoff, never open an external app.
    Class cls = NSWorkspace.sharedWorkspace.class;
    Method openURL = class_getInstanceMethod(cls, @selector(openURL:));
    Method queryURL = class_getInstanceMethod(cls, @selector(URLForApplicationToOpenURL:));
    Method finder = class_getInstanceMethod(cls, @selector(activateFileViewerSelectingURLs:));
    IMP oldURL = method_setImplementation(openURL, (IMP)interceptURL);
    IMP oldQuery = method_setImplementation(queryURL, (IMP)interceptURLCheck);
    IMP oldFinder = method_setImplementation(finder, (IMP)interceptFinder);
    for (NSString *s in @[@"", @"not a URL", @"file:///tmp/test", @"myapp:command",
                         @"https:///missing-host", @"https://user:pw@example.org/", @"https://example.org/a b"])
        assert(!performAction(a, 2, s));
    assert(!performAction(b, 3, @"a relative path"));
    assert(!performAction(a, 2, @"tel:123"));
    for (NSString *s in @[@"not-approved:here", @"file:///tmp/test", @"javascript:alert(0)", @"data:,x",
                         @"hirsel-demo://user:pass@other", @"tel:123%0Aabc", @"https://example.test"])
        assert(!performAction(a, 7, s));
    BOOL bundled = [NSBundle.mainBundle.bundlePath.pathExtension isEqualToString:@"app"];
    assert(performAction(a, 6, @"tel:123") == bundled);
    assert(!performAction(a, 6, @"hirsel-demo:open"));
    assert(!opened);
    assert(performAction(a, 7, @"hirsel-demo:open/abc") == bundled);
    if (bundled) assert([opened.absoluteString isEqual:@"hirsel-demo:open/abc"]);
    for (NSString *s in @[@"https://example.org/a%20b", @"http://example.org", @"mailto:test@example.org"]) {
        assert(performAction(a, 2, s));
        assert([opened.absoluteString isEqual:s]);
    }
    assert(performAction(b, 3, @"/tmp/one 🌳"));
    assert([opened.path isEqual:@"/tmp/one 🌳"]);
    method_setImplementation(openURL, oldURL);
    method_setImplementation(queryURL, oldQuery);
    method_setImplementation(finder, oldFinder);
    assert(!performAction(a, 4, @"relative"));
    assert(performAction(a, 4, @"/tmp/one 🌳"));
    assert([wa.representedURL.path isEqual:@"/tmp/one 🌳"]);
    assert(performAction(a, 4, @"") && !wa.representedURL);
    // AppKit selects the last opened live window if none is key.
    [NSApp.delegate application:NSApp openURLs:testURLs(nil, NULL)];
    drain(a); drain(b);
    uint32_t *r = record(b, Open);
    assert(!record(a, Open) && r && r[1] == Files);
    assert([payload(b, r) isEqual:strings((@[@"/tmp/one 🌳", @"/tmp/another"]))]);
    NSString *link = @"hirsel-demo://open/chapter%203";
    [NSApp.delegate application:NSApp openURLs:@[[NSURL URLWithString:link]]];
    drain(b);
    r = record(b, Open);
    assert(r && r[1] == Url && [payload(b, r) isEqual:utf8(link)]);
    NSUserActivity *activity = [[NSUserActivity alloc] initWithActivityType:@"com.apple.corespotlightitem"];
    void (^restore)(NSArray *) = ^(NSArray *objects) { assert(0); };
    activity.userInfo = @{@"kCSSearchableItemActivityIdentifier": @"other-service"};
    assert(![NSApp.delegate application:NSApp continueUserActivity:activity restorationHandler:restore]);
    activity.userInfo = @{@"kCSSearchableItemActivityIdentifier": @"hirsel.ui.v1.café"};
    assert([NSApp.delegate application:NSApp continueUserActivity:activity restorationHandler:restore]);
    drain(a); drain(b);
    r = record(b, Open);
    assert(!record(a, Open) && r && r[1] == 64 && [payload(b, r) isEqual:utf8(@"café")]);
    [NSNotificationCenter.defaultCenter postNotificationName:NSApplicationDidHideNotification object:NSApp];
    drain(a); drain(b);
    assert(record(a, AppState) && record(b, AppState));
    assert([NSApp.delegate applicationShouldTerminate:NSApp] == NSTerminateCancel);
    drain(a); drain(b);
    assert(record(a, Close) && record(a, Close)[1] && !record(a, Close)[2]);
    assert(record(b, Close) && record(b, Close)[1] && record(b, Close)[2]);
}

static void pendingLaunch(void) {
    NSString *link = @"hirsel-demo://new";
    [NSApp.delegate application:NSApp openURLs:@[[NSURL URLWithString:link]]];
    Fixture first = {0}, second = {0};
    create(&first, @"First", 0);
    create(&second, @"Second", 0);
    drain(&second); drain(&first);
    assert(!record(&second, Open));
    assert([payload(&first, record(&first, Open)) isEqual:utf8(link)]);
    hdarw_close(first.host);
    hdarw_close(second.host);
}

static NSURL *temporaryURL;
static NSArray<NSURL *> *openSelection(id self, SEL cmd) { return @[temporaryURL]; }
static NSURL *saveSelection(id self, SEL cmd) { return temporaryURL; }

static void selectFile(Fixture *f, NSWindow *window, uint32_t req, unsigned kind) {
    Class cls = kind == 3 ? [NSSavePanel savePanel].class : [NSOpenPanel openPanel].class;
    Method present = class_getInstanceMethod(cls, @selector(beginSheetModalForWindow:completionHandler:));
    Method urls = class_getInstanceMethod(cls, kind == 3 ? @selector(URL) : @selector(URLs));
    IMP oldPresent = method_setImplementation(present, (IMP)captureSheet);
    IMP oldURLs = method_setImplementation(urls, kind == 3 ? (IMP)saveSelection : (IMP)openSelection);
    assert(begin(f, req, panelWire(kind, @"", @"", @[])) && owner == window);
    completion(NSModalResponseOK);
    method_setImplementation(urls, oldURLs);
    method_setImplementation(present, oldPresent);
    completion = nil;
    sheet = nil;
    owner = nil;
    assert(!hdard_selected((uint32_t)f->meta[3], req, 0));
    assert(!hdarfo_selected((uint32_t)f->meta[3], req, 0));
    drain(f);
    uint32_t *r = record(f, Dialog);
    assert(r && r[1] == req && r[2] == 1);
    assert([payload(f, r) isEqual:strings(@[temporaryURL.path])]);
}

static const uint8_t recent[] = "recent";

static void checkRestored(BOOL forget) {
    assert([NSBundle.mainBundle.bundleIdentifier hasPrefix:@"local.hirsel.desktop-fixture-"]);
    uint8_t data[8192];
    int64_t n = hdarr_fetch(NULL, 0, data, sizeof data);
    NSData *keys = strings(@[@"recent"]);
    assert(n == keys.length && !memcmp(data, keys.bytes, n));
    n = hdarr_fetch(recent, 6, data, sizeof data);
    assert(n > 0 && n <= sizeof data);
    uint32_t stale = 0;
    void *restored = hdard_reopen(data, n, &stale, 1);
    assert(restored && !hdard_writable(restored));
    assert(!hdard_write(restored, recent, 6));
    assert(hdard_read(restored, data, sizeof data) == 6 && !memcmp(data, recent, 6));
    if (forget) {
        assert(hdarr_save(recent, 6, NULL, 0, NULL, 0));
        assert(!hdarr_fetch(recent, 6, data, sizeof data));
        // A late stale refresh should never bring a forgotten entry back.
        n = hdard_bookmark(restored, data, sizeof data);
        assert(n > 0 && n <= sizeof data);
        assert(!hdarr_save(recent, 6, data, n, data, n));
        assert(!hdarr_fetch(recent, 6, data, sizeof data));
    }
    hdard_release(restored);
}

#include "folder_test.h"

static void documents(NSString *scratch) {
    Fixture c = {0};
    NSWindow *wc = create(&c, @"Documents", 0);
    uint32_t window = (uint32_t)c.meta[3];
    assert(!hdard_selected(window, 101, 0));
    NSString *name = [scratch stringByAppendingPathComponent:@"test 🌿.txt"];
    temporaryURL = [NSURL fileURLWithPath:name];
    NSData *initial = utf8(@"hello 💚");
    assert([initial writeToURL:temporaryURL atomically:YES]);
    selectFile(&c, wc, 101, 1);
    assert(!hdard_selected(window, 100, 0));
    assert(!hdard_selected(window - 1, 101, 0));
    assert(!hdard_selected(window, 101, 1));
    void *reader = hdard_selected(window, 101, 0);
    assert(reader && !hdard_writable(reader));
    assert(hdard_bookmark(reader, NULL, 0));
    assert(hdard_size(reader) == initial.length);
    assert(!hdard_write(reader, (const uint8_t *)"bad", 3));
    uint8_t data[32];
    assert(hdard_read(reader, data, 2) == -2);
    assert(hdard_read(reader, data, sizeof data) == initial.length);
    assert(!memcmp(data, initial.bytes, initial.length));
    drain(&c);
    assert(!hdard_selected(window, 101, 0));
    selectFile(&c, wc, 102, 2);
    assert(!hdard_selected(window, 102, 0));
    selectFile(&c, wc, 103, 3);
    void *writer = hdard_selected(window, 103, 0);
    assert(writer && hdard_writable(writer));
    assert(!hdard_bookmark(writer, NULL, 0));
    assert(hdard_size(writer) < 0 && hdard_read(writer, data, sizeof data) < 0);
    hdarw_close(c.host);
    assert(!hdard_selected(window, 103, 0));
    NSData *replacement = utf8(@"written after the window closed");
    assert(hdard_write(writer, replacement.bytes, replacement.length));
    assert([[NSData dataWithContentsOfURL:temporaryURL] isEqual:replacement]);
    // The Open resource still refers to the original file after replacement.
    assert(hdard_read(reader, data, sizeof data) == initial.length);
    assert(!memcmp(data, initial.bytes, initial.length));
    assert(!hdard_bookmark(reader, NULL, 0));
    hdard_release(writer);
    hdard_release(reader);
    NSURL *original = temporaryURL;
    temporaryURL = [NSURL fileURLWithPath:[scratch stringByAppendingPathComponent:@"link"]];
    assert([NSFileManager.defaultManager createSymbolicLinkAtURL:temporaryURL withDestinationURL:original error:nil]);
    Fixture d = {0};
    NSWindow *wd = create(&d, @"More documents", 0);
    window = (uint32_t)d.meta[3];
    selectFile(&d, wd, 104, 1);
    assert(!hdard_selected(window, 104, 0));
    temporaryURL = [NSURL fileURLWithPath:scratch isDirectory:YES];
    selectFile(&d, wd, 105, 1);
    assert(!hdard_selected(window, 105, 0));
    temporaryURL = [NSURL fileURLWithPath:[scratch stringByAppendingPathComponent:@"empty"]];
    selectFile(&d, wd, 106, 3);
    writer = hdard_selected(window, 106, 0);
    assert(writer && hdard_write(writer, NULL, 0));
    hdard_release(writer);
    selectFile(&d, wd, 107, 1);
    reader = hdard_selected(window, 107, 0);
    assert(reader && !hdard_size(reader) && !hdard_read(reader, NULL, 0));
    hdard_release(reader);
    if (NSBundle.mainBundle.bundleIdentifier) {
        assert([NSBundle.mainBundle.bundleIdentifier hasPrefix:@"local.hirsel.desktop-fixture-"]);
        assert([utf8(@"recent") writeToURL:temporaryURL atomically:YES]);
        selectFile(&d, wd, 108, 1);
        reader = hdard_selected(window, 108, 0);
        uint8_t blob[8192];
        uint32_t n = hdard_bookmark(reader, blob, sizeof blob);
        assert(n && n <= sizeof blob);
        assert(hdarr_save(recent, 6, blob, n, NULL, 0));
        assert(!hdarr_save(recent, 6, NULL, 0, recent, 6));
        hdard_release(reader);
        assert(hdarp_set_preference(recent, 6, 1, 1, NULL, 0) == 1);
        assert(hdarp_clear_preferences());
        checkRestored(NO);
    } else assert(hdarr_fetch(NULL, 0, data, sizeof data) < 0);
    hdarw_close(d.host);
    temporaryURL = nil;
}

// A stand-in for the notification centre in this process only. Do not call
// the system's permission, delivery, or removal APIs during a test. Keep
// Apple's real notification content/request objects and our real delegate.
typedef void (^Authorization)(BOOL, NSError *);
@interface LocalCenter : NSObject
@property(weak) id<UNUserNotificationCenterDelegate> delegate;
@property(strong) NSMutableArray<Authorization> *authorizations;
@property(copy) void (^settings)(UNNotificationSettings *);
@property(strong) NSMutableArray<UNNotificationRequest *> *requests;
@property(strong) NSArray *removed;
@property(strong) NSArray *cancelled;
@end
@implementation LocalCenter
- (void)requestAuthorizationWithOptions:(UNAuthorizationOptions)options completionHandler:(Authorization)reply {
    assert(options & UNAuthorizationOptionAlert);
    [self.authorizations addObject:[reply copy]];
}
- (void)getNotificationSettingsWithCompletionHandler:(void (^)(UNNotificationSettings *))reply {
    self.settings = reply;
}
- (void)addNotificationRequest:(UNNotificationRequest *)request withCompletionHandler:(void (^)(NSError *))reply {
    [self.requests addObject:request];
    if (reply) reply(nil);
}
- (void)removeDeliveredNotificationsWithIdentifiers:(NSArray *)ids { self.removed = ids; }
- (void)removePendingNotificationRequestsWithIdentifiers:(NSArray *)ids { self.cancelled = ids; }
@end
static LocalCenter *localCenter;
static id notificationCenter(id self, SEL cmd) { return localCenter; }

// Only the getters the delegate uses are needed for simulation.
@interface LocalResponse : NSObject
@property(strong) UNNotificationRequest *request;
@property(copy) NSString *actionIdentifier;
@property UNAuthorizationStatus authorizationStatus;
@end
@implementation LocalResponse
- (id)notification { return self; }
@end

static void simulateClick(UNNotificationRequest *request) {
    LocalResponse *response = [LocalResponse new];
    response.request = request;
    response.actionIdentifier = UNNotificationDefaultActionIdentifier;
    __block BOOL completed = NO;
    id<UNUserNotificationCenterDelegate> delegate = localCenter.delegate;
    [delegate userNotificationCenter:(id)localCenter didReceiveNotificationResponse:(id)response
                  withCompletionHandler:^{ completed = YES; }];
    assert(completed);
}

static NSData *notificationWire(NSString *ident, BOOL click) {
    NSMutableData *data = [NSMutableData data];
    if (!click) put32(data, 0);
    putString(data, ident);
    putString(data, click ? @"" : @"Test");
    putString(data, click ? @"" : @"Example message");
    if (click) putString(data, @"");
    put32(data, 1); putString(data, @"context"); putString(data, @"☃");
    if (!click) put32(data, 0);
    return data;
}

static void postNote(Fixture *f, NSString *ident) {
    NSData *note = notificationWire(ident, NO);
    assert(hdarw_notify_post(f->host, note.bytes, note.length));
}

static void flushCallbacks(void) {
    // Notification replies use main-thread selectors. Authentication replies
    // use the main operation queue. Wait for both, even on a busy ASan build.
    assert(NSThread.isMainThread);
    NSMutableArray *marker = [NSMutableArray array];
    [marker performSelectorOnMainThread:@selector(addObject:) withObject:@YES waitUntilDone:NO];
    __block BOOL operationsDone = NO;
    [NSOperationQueue.mainQueue addBarrierBlock:^{ operationsDone = YES; }];
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:3];
    while ((!marker.count || !operationsDone) && deadline.timeIntervalSinceNow > 0) {
        [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    }
    assert(marker.count && operationsDone);
}

static void notifications(Fixture *a, Fixture *b) {
    if (!NSBundle.mainBundle.bundleIdentifier) {
        assert(!hdarw_notify_available(a->host));
        hdarw_notify_permission(a->host, 0);
        drain(a);
        assert(record(a, Permission) && record(a, Permission)[1] == 4);
        return;
    }
    assert(NSApp.activationPolicy == NSApplicationActivationPolicyAccessory);
    assert(localCenter.delegate && hdarw_notify_available(a->host));
    hdarw_notify_permission(a->host, 0);
    hdarw_notify_permission(b->host, 1);
    assert(localCenter.authorizations.count == 1 && localCenter.settings);
    LocalResponse *settings = [LocalResponse new];
    settings.authorizationStatus = UNAuthorizationStatusProvisional;
    localCenter.authorizations[0](NO, nil);
    dispatch_semaphore_t posted = dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
        localCenter.settings((id)settings);
        dispatch_semaphore_signal(posted);
    });
    assert(!dispatch_semaphore_wait(posted, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)));
    flushCallbacks();
    drain(a); drain(b);
    assert(record(a, Permission) && record(a, Permission)[1] == 1);
    assert(record(b, Permission) && record(b, Permission)[1] == 3);
    [localCenter.authorizations removeAllObjects];

    postNote(a, @"left");
    postNote(b, @"right");
    postNote(b, @"cancelled");
    assert(localCenter.authorizations.count == 3 && !localCenter.requests.count);
    NSData *ids = strings(@[@"cancelled"]);
    hdarw_notify_remove(b->host, ids.bytes, ids.length);
    assert([localCenter.removed isEqual:@[@"cancelled"]] && [localCenter.cancelled isEqual:localCenter.removed]);
    localCenter.authorizations[2](YES, nil);
    localCenter.authorizations[1](NO, nil);
    localCenter.authorizations[0](YES, nil);
    flushCallbacks();
    assert(localCenter.requests.count == 1);
    UNNotificationRequest *left = localCenter.requests.firstObject;
    assert([left.identifier isEqual:@"left"]);
    assert([left.content.userInfo[@"context"] isEqual:@"☃"]);
    // Window b is frontmost. Window a owns this notification.
    simulateClick(left);
    flushCallbacks();
    drain(a); drain(b);
    assert(!record(b, Click) && [payload(a, record(a, Click)) isEqual:notificationWire(@"left", YES)]);

    Fixture stale = {0};
    create(&stale, @"Former owner", 0);
    postNote(&stale, @"closed");
    hdarw_notify_permission(stale.host, 0);
    hdarw_close(stale.host);
    localCenter.authorizations.lastObject(YES, nil);
    localCenter.settings((id)settings);
    flushCallbacks();
    assert(localCenter.requests.count == 2);
    simulateClick(localCenter.requests.lastObject);
    flushCallbacks();
    drain(a); drain(b);
    assert(!record(a, Permission) && !record(b, Permission));
    assert(!record(a, Click) && [payload(b, record(b, Click)) isEqual:notificationWire(@"closed", YES)]);
    [localCenter.authorizations removeAllObjects];
    localCenter.settings = nil;
}

#include "plugin_test.h"
#include "input_test.h"
#include "print_test.h"
#include "image_test.h"
#include "web_test.h"
#include "surface_test.h"

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc == 2 && !strcmp(argv[1], "--reopen")) {
            checkRestored(YES);
            puts("Restored a read-only bookmark across launches");
            return 0;
        }
        localCenter = [LocalCenter new];
        localCenter.authorizations = [NSMutableArray array];
        localCenter.requests = [NSMutableArray array];
        Method center = class_getClassMethod(UNUserNotificationCenter.class, @selector(currentNotificationCenter));
        IMP oldCenter = method_setImplementation(center, (IMP)notificationCenter);
        assert((id)UNUserNotificationCenter.currentNotificationCenter == localCenter);
        board = [NSPasteboard pasteboardWithUniqueName];
        Method general = class_getClassMethod(NSPasteboard.class, @selector(generalPasteboard));
        IMP old = method_setImplementation(general, (IMP)privateBoard);
        assert(NSPasteboard.generalPasteboard == board);
        assert(!hdarw_open_configured(NULL, 0, UINT32_MAX, UINT32_MAX, 1, NULL, 0));
        Fixture a = {0}, b = {0};
        NSWindow *wa = create(&a, @"Left", 0);
        NSWindow *wb = create(&b, @"Right", 32);
        isolatedWindows(&a, wa, &b, wb);
        routingAndTeardown(&a, wa, &b, wb);
        surroundingText(&a, wa, wb);
        if (testMetal()) resizeTransactions(&a, &b);
        clipboard(&a, &b);
        windowAndSettings(&a, wa, &b, wb);
        dialogs(&a, wa, &b, wb);
        customSheets(&a, wa, &b, wb);
        menus(&a, wa, &b, wb);
        shiftedCommands(&a, &b, wb);
        closeShortcut(&a, &b, wb);
        auxiliaryMenus(&a);
        drops(&a, wa, &b);
        outgoing(&a, wa, &b);
        services(&a, wa, &b);
        notifications(&a, &b);
        [wb performClose:nil];
        drain(&b);
        assert(record(&b, Close) && record(&b, Close)[2] == 1);
        drain(&a);
        assert(!record(&a, Close));
        hdarw_close(b.host);
        [wa setContentSize:NSMakeSize(480, 300)];
        poll(&a);
        assert(record(&a, Resize) && record(&a, Resize)[1] == 480);
        [wa performClose:nil];
        drain(&a);
        assert(record(&a, Close) && !record(&a, Close)[2]);
        hdarw_close(a.host);
        pendingLaunch();
        configuredWindows();
        pluginCalls();
        nativeViews();
        nativeControls();
        gesturesAndKeys();
        accessibleEditing();
        authentication();
        printingTests();
        imageTests();
        websiteDataTests();
        assert(argc == 2);
        viewerTests([NSString stringWithUTF8String:argv[1]]);
        mapTests();
        documents([NSString stringWithUTF8String:argv[1]]);
        folderTests([NSString stringWithUTF8String:argv[1]]);
        playback([NSString stringWithUTF8String:argv[1]]);
        if (testMetal()) videoFrames([NSString stringWithUTF8String:argv[1]]);
        method_setImplementation(general, old);
        method_setImplementation(center, oldCenter);
        [board releaseGlobally];
        puts("AppKit desktop tests passed");
    }
}
