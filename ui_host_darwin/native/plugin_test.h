// Included by desktop_test.m. Exercise a third-party descriptor rather
// than relying on any built-in plugin's implementation.
#import <CoreVideo/CoreVideo.h>
#import <AVFoundation/AVFoundation.h>

typedef struct {
    uint64_t ticket;
    uint32_t calls, cancelled, disposed;
} PluginProbe;

static void probeCall(void *user, uint64_t ticket, uint32_t method, const uint8_t *data, uint64_t len) {
    PluginProbe *probe = user;
    assert(NSThread.isMainThread && !probe->disposed);
    ++probe->calls;
    probe->ticket = ticket;
    if (method == 1) {
        hdarw_plugin_reply(ticket, 0, data, len);
        hdarw_plugin_reply(ticket, 7, NULL, 0); // duplicate
    } else if (method == 2) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_MSEC),
                       dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            @autoreleasepool {
                uint8_t bytes[] = {7, 0, 3};
                hdarw_plugin_reply(ticket, 42, bytes, sizeof(bytes));
                bytes[0] = 9;
            }
        });
    } else if (method == 3) {
        hdarw_plugin_reply(ticket, 0, NULL, HIRSEL_PLUGIN_MAX_BYTES + 1);
    }
}

static void probeCancel(void *user, uint64_t ticket) {
    PluginProbe *probe = user;
    assert(NSThread.isMainThread && !probe->disposed);
    ++probe->cancelled;
    hdarw_plugin_reply(ticket, 0, NULL, 0); // a cancellation race
}

static void probeDispose(void *user) {
    PluginProbe *probe = user;
    assert(NSThread.isMainThread && !probe->disposed);
    ++probe->disposed;
}

static uint32_t probeURL(void *user, void *url) {
    PluginProbe *probe = user;
    assert(!probe->disposed);
    ++probe->calls;
    return [((__bridge NSURL *)url).path isEqualToString:@"/return"];
}

static PluginProbe rollback;
static uint32_t failedInstall(uint32_t w, uint32_t channel, const uint8_t *opt, uint64_t len) {
    HirselPluginV1 plugin = {&rollback, NULL, probeCall, NULL, probeDispose};
    assert(hdarw_register_plugin_v1(w, channel, &plugin));
    return 0;
}

static CVPixelBufferRef makeFrame(OSType format) CF_RETURNS_RETAINED {
    CVPixelBufferRef frame = NULL;
    assert(CVPixelBufferCreate(NULL, 2, 2, format, NULL, &frame) == kCVReturnSuccess);
    assert(!CVPixelBufferLockBaseAddress(frame, 0));
    const uint8_t bytes[] = {2, 3, 4, 128, 5, 6, 7, 255, 8, 9, 10, 128, 11, 12, 13, 255};
    uint8_t *base = CVPixelBufferGetBaseAddress(frame);
    size_t stride = CVPixelBufferGetBytesPerRow(frame);
    memcpy(base, bytes, 8);
    memcpy(base + stride, bytes + 8, 8);
    CVPixelBufferUnlockBaseAddress(frame, 0);
    return frame;
}

#include "texture_test.h"

static void pluginFrames(Fixture *a, Fixture *b, uint64_t token) {
    CVPixelBufferRef bgra = makeFrame(kCVPixelFormatType_32BGRA);
    CVPixelBufferRef unsupported = makeFrame(kCVPixelFormatType_32ARGB);
    assert(!hdarw_plugin_frame(0, bgra) && !hdarw_plugin_frame(token, unsupported));
    CVPixelBufferRelease(unsupported);
    for (int i = 0; i < 250; ++i) assert(hdarw_plugin_frame(token, bgra));
    assert(hdarw_plugin_frame(token, bgra));
    CVPixelBufferRelease(bgra);
    drain(a); drain(b);
    uint32_t *r = record(a, PlatformFrame);
    assert(a->count == 1 && r && r[1] == 10 && r[2] == 2 && r[3] == 2 && !b->count);
    uint32_t pixels[6] = {77, 0, 0, 0, 0, 88};
    assert(!hdarw_take_frame(b->host, 10, 2, 2, 1, pixels, 6));
    assert(!hdarw_take_frame(a->host, 10, 3, 2, 0, pixels, 6));
    assert(!hdarw_take_frame(a->host, 10, 2, 2, 3, pixels, 6));
    assert(hdarw_take_frame(a->host, 10, 2, 2, 1, pixels, 6));
    assert(!hdarw_take_frame(a->host, 10, 2, 2, 1, pixels, 6));
    assert(pixels[0] == 77 && pixels[1] == 0x80020304 && pixels[2] == 0xff050607);
    assert(pixels[3] == 0x8008090a && pixels[4] == 0xff0b0c0d && pixels[5] == 88);
    for (int i = 0; i < 2; ++i) {
        CVPixelBufferRef yuv = NULL;
        OSType format = i ? kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
                          : kCVPixelFormatType_420YpCbCr8BiPlanarFullRange;
        assert(!CVPixelBufferCreate(NULL, 2, 2, format, NULL, &yuv));
        assert(!CVPixelBufferLockBaseAddress(yuv, 0));
        uint8_t *luma = CVPixelBufferGetBaseAddressOfPlane(yuv, 0);
        size_t stride = CVPixelBufferGetBytesPerRowOfPlane(yuv, 0);
        memset(luma, i ? 16 : 0, 2);
        memset(luma + stride, i ? 235 : 255, 2);
        memset(CVPixelBufferGetBaseAddressOfPlane(yuv, 1), 128, 2);
        CVPixelBufferUnlockBaseAddress(yuv, 0);
        assert(hdarw_plugin_frame(token, yuv));
        CVPixelBufferRelease(yuv);
        drain(a);
        assert(a->count == 1 && hdarw_take_frame(a->host, 10, 2, 2, 1, pixels, 6));
        assert((pixels[1] & 255) < 10 && (pixels[4] & 255) > 245);
        assert((pixels[1] >> 24) == 255 && pixels[0] == 77 && pixels[5] == 88);
    }
}

static void pluginCalls(void) {
    Fixture a = {0}, b = {0};
    NSWindow *window = create(&a, @"Channel A", 0);
    create(&b, @"Channel B", 0);
    drain(&a); drain(&b);
    PluginProbe pa = {0}, pb = {0};
    HirselPluginV1 plugin = {&pa, NULL, probeCall, probeCancel, probeDispose};
    assert(!hdarw_register_plugin_v1(a.meta[3], 0, &plugin));
    uint64_t ta = hdarw_register_plugin_v1(a.meta[3], 10, &plugin);
    assert(ta && !hdarw_register_plugin_v1(a.meta[3], 10, &plugin));
    plugin.user = &pb;
    uint64_t tb = hdarw_register_plugin_v1(b.meta[3], 10, &plugin);
    assert(tb && tb != ta);
    // Managed views allocate around explicit plugin channels. Retiring a
    // surface drops its replies and events, keeping surrounding payloads.
    PluginProbe temp = {0};
    plugin.user = &temp;
    uint32_t high = hdarw_free_channel(a.host, 0);
    assert(high == UINT32_MAX && hdarw_free_channel(a.host, 10) == 9);
    uint64_t tt = hdarw_register_plugin_v1(a.meta[3], high, &plugin);
    assert(tt && hdarw_free_channel(a.host, 0) == UINT32_MAX - 1);
    const uint8_t sample[] = {7, 42};
    assert(hdarw_plugin_event(ta, 1, sample, 2));
    assert(hdarw_plugin_call(a.host, high, 1, 1, sample, 2));
    assert(hdarw_plugin_event(tt, 2, sample, 1));
    assert(hdarw_plugin_event(ta, 3, sample, 1));
    assert(hdarw_plugin_call(a.host, high, 2, 0, sample, 2));
    hdarw_surface_retire(a.host, high);
    assert(temp.disposed == 1 && temp.cancelled == 1 && hdarw_free_channel(a.host, 0) == high);
    hdarw_plugin_reply(temp.ticket, 0, sample, 2);
    drain(&a);
    assert(a.count == 2 && a.events[2] == 1 && a.events[Words + 2] == 3);
    assert(payload(&a, a.events).length == 2 && payload(&a, a.events + Words).length == 1);
    plugin.user = &pb;
    uint32_t handle = hdarw_register_factory_v1(failedInstall);
    assert(handle && !hdarw_install_plugin(a.host, handle, 9, NULL, 0) && rollback.disposed == 1);
    assert(!hdarw_plugin_remove(a.host, 9));
    assert(!hdarw_plugin_url_handler_v1(ta, "https", probeURL));
    assert(!hdarw_plugin_url_handler_v1(ta, "a..b", probeURL));
    assert(hdarw_plugin_url_handler_v1(ta, "org.hirsel.test", probeURL));
    assert(!hdarw_plugin_url_handler_v1(tb, "org.hirsel.test", probeURL));
    [NSApp.delegate application:NSApp openURLs:@[[NSURL URLWithString:@"ORG.HIRSEL.TEST:/return"]]];
    drain(&a); drain(&b);
    assert(pa.calls == 1 && !pb.calls && !record(&a, Open) && !record(&b, Open));
    [NSApp.delegate application:NSApp openURLs:@[[NSURL URLWithString:@"org.hirsel.test:/pass"]]];
    drain(&a); drain(&b);
    assert(pa.calls == 2 && !pb.calls && record(&b, Open));
    pluginFrames(&a, &b, ta);
    if (testMetal()) metalFrames(&a, &b, ta, tb);
    assert(!hdarw_plugin_view(a.host, 10, NULL, 0));
    uint8_t bytes[] = {0, 99, 255};
    assert(!hdarw_plugin_call(a.host, 11, 0, 0, NULL, 0));
    assert(!hdarw_plugin_call(a.host, 10, 0, 0, bytes, HIRSEL_PLUGIN_MAX_BYTES + 1));
    assert(hdarw_plugin_call(a.host, 10, 1, 1, bytes, 3));
    assert(!hdarw_plugin_call(a.host, 10, 1, 1, NULL, 0));
    assert(hdarw_plugin_call(b.host, 10, 1, 0, NULL, 0));
    assert(hdarw_plugin_event(tb, 4, bytes, 2));
    bytes[1] = 3;
    drain(&a); drain(&b);
    assert(a.count == 1 && b.count == 1);
    uint32_t *r = record(&a, Reply);
    assert(r && r[1] == 10 && r[2] == 1 && !r[3]);
    const uint8_t expected[] = {0, 99, 255};
    assert([payload(&a, r) isEqual:[NSData dataWithBytes:expected length:3]]);
    r = record(&b, PlatformEvent);
    assert(r && r[1] == 10 && r[2] == 4 && [payload(&b, r) isEqual:[NSData dataWithBytes:expected length:2]]);
    assert(!hdarw_plugin_cancel(a.host, 10, 1));
    assert(hdarw_plugin_cancel(b.host, 10, 1) && pb.cancelled == 1);
    uint64_t old = pb.ticket;
    drain(&b);
    assert(b.count == 1 && record(&b, Reply)[3] == HIRSEL_PLUGIN_CANCELLED);
    assert(hdarw_plugin_call(b.host, 10, 1, 0, NULL, 0));
    hdarw_plugin_reply(old, 0, NULL, 0);
    drain(&b);
    assert(!record(&b, Reply));
    assert(hdarw_plugin_call(a.host, 10, 1, 2, NULL, 0));
    NSTimeInterval start = NSProcessInfo.processInfo.systemUptime;
    drain(&a);
    for (int i = 0; i < 32 && !record(&a, Reply); ++i)
        a.count = hdarw_poll_events(a.host, 2000, a.events, Capacity * Words);
    r = record(&a, Reply);
    assert(r && r[2] == 1 && r[3] == 42 && NSProcessInfo.processInfo.systemUptime - start < 1.5);
    const uint8_t answer[] = {7, 0, 3};
    assert([payload(&a, r) isEqual:[NSData dataWithBytes:answer length:3]]);
    assert(hdarw_plugin_call(a.host, 10, 2, 3, NULL, 0));
    drain(&a);
    assert(record(&a, Reply)[3] == HIRSEL_PLUGIN_OVERFLOW);
    for (unsigned i = 0; i < 32; ++i) assert(hdarw_plugin_call(a.host, 10, i, 1, NULL, 0));
    assert(!hdarw_plugin_call(a.host, 10, 33, 1, NULL, 0));
    for (unsigned i = 0; i < 300; ++i) assert(hdarw_plugin_event(ta, i, NULL, 0));
    drain(&a);
    for (unsigned i = 0; i < 32; ++i) assert(a.events[i * Words] == Reply && a.events[i * Words + 2] == i);
    drain(&a);
    // A second window can be pumping during a long resize. The queue
    // can consist entirely of replies and alternating snapshot types.
    for (unsigned i = 0; i < 32; ++i) assert(hdarw_plugin_call(a.host, 10, i, 1, bytes, 3));
    for (unsigned i = 0; i < 150; ++i) [window setContentSize:NSMakeSize(400 + i, 300)];
    assert(hdarw_plugin_event(ta, 0, NULL, 0));
    unsigned replies = 0;
    uint32_t width = 0;
    do {
        drain(&a);
        for (unsigned i = 0; i < a.count; ++i) {
            uint32_t *row = a.events + i * Words;
            if (row[0] == Reply) {
                assert(row[2] == replies && [payload(&a, row) isEqual:[NSData dataWithBytes:bytes length:3]]);
                ++replies;
            }
            if (row[0] == Resize) width = row[1];
        }
    } while (a.count);
    assert(replies == 32 && width == 549);
    assert(hdarw_plugin_remove(b.host, 10));
    assert(pb.disposed == 1 && pb.cancelled == 2 && !hdarw_plugin_remove(b.host, 10));
    assert(!hdarw_plugin_event(tb, 1, NULL, 0));
    assert(!hdarw_register_plugin_v1(b.meta[3], 10, &plugin)); // still a reply in the ring
    drain(&b);
    assert(record(&b, Reply)[3] == HIRSEL_PLUGIN_CANCELLED);
    pb = (PluginProbe){0};
    assert(hdarw_register_plugin_v1(b.meta[3], 10, &plugin));
    assert(hdarw_plugin_call(b.host, 10, 3, 0, NULL, 0));
    hdarw_close(b.host);
    assert(pb.disposed == 1 && pb.cancelled == 1);
    hdarw_plugin_reply(pb.ticket, 0, NULL, 0);
    drain(&a);
    assert(!record(&a, Reply));
    hdarw_close(a.host);
    assert(pa.disposed == 1 && !pa.cancelled && !hdarw_plugin_event(ta, 0, NULL, 0));
}

static void checkChildClick(Fixture *f, NSWindow *window, NSPoint point, BOOL reachesHirsel) {
    // Target the hidden window directly. Each poll consumes one event, so
    // an unrelated AppKit wakeup cannot stand in for the expected click.
    InputFixture *event = [InputFixture new];
    event.window = window;
    event.locationInWindow = [window.contentView convertPoint:point toView:nil];
    event.clickCount = 1;
    event.type = NSEventTypeLeftMouseDown;
    feed(f, event);
    uint32_t *down = record(f, 2);
    assert(sends == 1 && (down != NULL) == reachesHirsel);
    if (down) assert(scalar(down[1]) == point.x && scalar(down[2]) == point.y);
    event.type = NSEventTypeLeftMouseUp;
    feed(f, event);
    uint32_t *up = record(f, 3);
    assert(sends == 1 && (up != NULL) == reachesHirsel);
    if (up) assert(scalar(up[1]) == point.x && scalar(up[2]) == point.y);
}

static void nativeViews(void) {
    Fixture f = {0};
    NSWindow *window = create(&f, @"Embedded search", 0);
    NSSearchField *search = [[NSSearchField alloc] initWithFrame:NSZeroRect];
    HirselPluginV1 api = {.view = (__bridge void *)search};
    assert(hdarw_register_plugin_v1(f.meta[3], 2, &api));
    assert(!hdarw_register_plugin_v1(f.meta[3], 3, &api));
    assert(search.window == window && search.superview.hidden);
    assert(!hdarw_plugin_focus(f.host, 2));
    assert(hdarw_plugin_view(f.host, 2, NULL, 0));
    float rect[] = {20, 10, 240, 40, 50, 20, 180, 30, 0.75};
    uint32_t words[9];
    memcpy(words, rect, sizeof(words));
    assert(!hdarw_plugin_view(f.host, 2, words, 8));
    assert(hdarw_plugin_view(f.host, 2, words, 9));
    NSView *box = search.superview;
    assert(!box.hidden && box.isFlipped && box.clipsToBounds && box.alphaValue == 0.75);
    assert(NSEqualRects(box.frame, NSMakeRect(50, 20, 180, 30)));
    assert(NSEqualRects(search.frame, NSMakeRect(-30, -10, 240, 40)));
    // AppKit may expose the field's cell rather than the view itself.
    id accessible = NSAccessibilityUnignoredChildrenForOnlyChild(search).firstObject;
    assert(accessible);
    assert(accessibleElement(&f, window, 2, 1u << 17));
    assert([window.contentView.accessibilityChildren containsObject:accessible]);
    assert(hdarw_plugin_focus(f.host, 2));
    assert(window.firstResponder == search || window.firstResponder == search.currentEditor);
    hdarw_set_ime_active(f.host, 1);
    assert(window.firstResponder != window.contentView);
    hdarw_set_ime_active(f.host, 0);
    assert(hdarw_plugin_focus(f.host, 0));
    assert(window.firstResponder == window.contentView);
    drain(&f);
    InputHooks hooks = interceptInput();
    NSPoint middle = NSMakePoint(NSMidX(box.frame), NSMidY(box.frame));
    checkChildClick(&f, window, middle, NO);
    checkChildClick(&f, window, NSMakePoint(30, middle.y), YES); // clipped part of the field
    uint32_t hidden = 0;
    assert(hdarw_plugin_view(f.host, 2, &hidden, 1) && box.hidden);
    assert(![window.contentView.accessibilityChildren containsObject:accessible]);
    checkChildClick(&f, window, middle, YES);
    restoreInput(hooks);
    words[0] = 0x7fc00000;
    assert(!hdarw_plugin_view(f.host, 2, words, 9) && box.hidden);
    assert(hdarw_plugin_remove(f.host, 2) && !box.superview && !search.window);
    hdarw_close(f.host);
}

// Intercept the only policy evaluation entry point, including preflight.
// Tests must never prompt for real biometrics, a watch or a password.
#import <LocalAuthentication/LocalAuthentication.h>
#undef HIRSEL_ABI_TEXT
#include "hdara_abi.h"

static void (^authReply)(BOOL, NSError *);
static LAPolicy askedPolicy;
static NSString *askedReason;
static int unavailable;
static BOOL authProbe(id self, SEL cmd, LAPolicy policy, NSError **err) {
    if (unavailable && err) *err = [NSError errorWithDomain:LAErrorDomain code:unavailable userInfo:nil];
    return !unavailable;
}

static void evaluate(id self, SEL cmd, LAPolicy policy, NSString *reason, void (^reply)(BOOL, NSError *)) {
    askedPolicy = policy;
    askedReason = reason;
    authReply = [reply copy];
}

static void authentication(void) {
    Fixture f = {0};
    create(&f, @"Authentication", 0);
    drain(&f);
    Method can = class_getInstanceMethod(LAContext.class, @selector(canEvaluatePolicy:error:));
    Method ask = class_getInstanceMethod(LAContext.class, @selector(evaluatePolicy:localizedReason:reply:));
    IMP oldAsk = method_setImplementation(ask, (IMP)evaluate);
    IMP oldCan = method_setImplementation(can, (IMP)authProbe);
    assert((hdara_capabilities() & 15) == 15);
    uint32_t handle = hdara_register();
    assert(handle && hdara_register() == handle && !hdarw_register_factory_v1(NULL));
    assert(!hdarw_install_plugin(f.host, 0, 8, NULL, 0));
    assert(!hdarw_install_plugin(f.host, UINT32_MAX, 8, NULL, 0));
    assert(!hdarw_install_plugin(f.host, handle, 8, (const uint8_t *)"?", 1));
    assert(hdarw_install_plugin(f.host, handle, 8, NULL, 0));
    assert(!hdarw_install_plugin(f.host, handle, 8, NULL, 0));
    assert(!authReply);
    assert(hdarw_plugin_call(f.host, 8, 1, 1, NULL, 0));
    drain(&f);
    assert(!authReply && record(&f, Reply)[3] == 2002);
    NSData *reason = utf8(@"Unlock local note");
    unavailable = LAErrorBiometryNotEnrolled;
    assert(hdarw_plugin_call(f.host, 8, 2, 1, reason.bytes, reason.length));
    drain(&f);
    assert(!authReply && record(&f, Reply)[3] == 7);
    unavailable = 0;
    assert(hdarw_plugin_call(f.host, 8, 3, 2, reason.bytes, reason.length));
    assert(askedPolicy == LAPolicyDeviceOwnerAuthentication && [askedReason isEqual:@"Unlock local note"]);
    assert(hdarw_plugin_call(f.host, 8, 4, 1, reason.bytes, reason.length));
    drain(&f);
    assert(record(&f, Reply)[2] == 4 && record(&f, Reply)[3] == 2001);
    void (^stale)(BOOL, NSError *) = authReply;
    assert(hdarw_plugin_cancel(f.host, 8, 3));
    drain(&f);
    assert(record(&f, Reply)[3] == HIRSEL_PLUGIN_CANCELLED);
    assert(hdarw_plugin_call(f.host, 8, 3, 1, reason.bytes, reason.length));
    assert(askedPolicy == LAPolicyDeviceOwnerAuthenticationWithBiometrics);
    stale(YES, nil);
    flushCallbacks();
    drain(&f);
    assert(!record(&f, Reply));
    authReply(NO, [NSError errorWithDomain:LAErrorDomain code:LAErrorUserCancel userInfo:nil]);
    flushCallbacks();
    drain(&f);
    assert(record(&f, Reply)[2] == 3 && record(&f, Reply)[3] == 2);
    assert(hdarw_plugin_call(f.host, 8, 6, 1, reason.bytes, reason.length));
    authReply(YES, nil);
    flushCallbacks();
    drain(&f);
    uint8_t flag = 1;
    uint32_t *r = record(&f, Reply);
    assert(r && r[2] == 6 && !r[3] && [payload(&f, r) isEqual:[NSData dataWithBytes:&flag length:1]]);
    assert(hdarw_plugin_call(f.host, 8, 7, 1, reason.bytes, reason.length));
    hdarw_close(f.host);
    authReply(YES, nil);
    flushCallbacks();
    authReply = nil;
    method_setImplementation(can, oldCan);
    method_setImplementation(ask, oldAsk);
}
#undef HIRSEL_ABI_TEXT
#include "hdarv_abi.h"

static NSData *playerCommand(Fixture *f, uint32_t method, const void *data, size_t size, uint32_t status) {
    assert(hdarw_plugin_call(f->host, 9, 10, method, data, size));
    drain(f);
    uint32_t *r = record(f, Reply);
    assert(r && r[1] == 9 && r[2] == 10 && r[3] == status);
    return payload(f, r);
}

static void writeMovie(NSURL *url) {
    NSError *error = nil;
    AVAssetWriter *writer = [AVAssetWriter assetWriterWithURL:url fileType:AVFileTypeQuickTimeMovie error:&error];
    assert(writer && !error);
    NSDictionary *settings = @{ AVVideoCodecKey: AVVideoCodecTypeJPEG, AVVideoWidthKey: @32, AVVideoHeightKey: @24 };
    AVAssetWriterInput *input = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:settings];
    AVAssetWriterInputPixelBufferAdaptor *output =
        [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput:input
                                                                          sourcePixelBufferAttributes:nil];
    assert([writer canAddInput:input]);
    [writer addInput:input];
    assert([writer startWriting]);
    [writer startSessionAtSourceTime:kCMTimeZero];
    for (int i = 0; i < 10; ++i) {
        CVPixelBufferRef frame = NULL;
        assert(!CVPixelBufferCreate(NULL, 32, 24, kCVPixelFormatType_32BGRA, NULL, &frame));
        assert(!CVPixelBufferLockBaseAddress(frame, 0));
        for (size_t y = 0; y < 24; ++y) {
            uint32_t *row = (uint32_t *)((uint8_t *)CVPixelBufferGetBaseAddress(frame) +
                                         y * CVPixelBufferGetBytesPerRow(frame));
            for (size_t x = 0; x < 32; ++x) row[x] = i < 5 ? 0xffff0000 : 0xff0000ff;
        }
        CVPixelBufferUnlockBaseAddress(frame, 0);
        for (int j = 0; j < 500 && !input.readyForMoreMediaData; ++j) [NSThread sleepForTimeInterval:0.005];
        assert([output appendPixelBuffer:frame withPresentationTime:CMTimeMake(i, 10)]);
        CVPixelBufferRelease(frame);
    }
    [input markAsFinished];
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    [writer finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(done); }];
    assert(!dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC)));
    assert(writer.status == AVAssetWriterStatusCompleted);
}

static void videoFrames(NSString *scratch) {
    temporaryURL = [NSURL fileURLWithPath:[scratch stringByAppendingPathComponent:@"colors.mov"]];
    writeMovie(temporaryURL);
    Fixture f = {0};
    NSWindow *window = create(&f, @"Texture video", 0);
    void *gpu = posterRenderer(&f);
    uint8_t style = 4;
    assert(hdarw_install_plugin(f.host, hdarv_register(), 9, &style, 1));
    assert(!hdarw_plugin_view(f.host, 9, NULL, 0));
    playerCommand(&f, 12, NULL, 0, 3);
    uint32_t selection[] = {41, 0};
    selectFile(&f, window, 41, 1);
    playerCommand(&f, 2, selection, 8, 0);
    playerCommand(&f, 3, NULL, 0, 0);
    BOOL red = NO, blue = NO;
    for (int i = 0; i < 200 && !blue; ++i) {
        f.count = hdarw_poll_events(f.host, 30, f.events, Capacity * Words);
        NSData *flag = playerCommand(&f, 12, NULL, 0, 0);
        assert(flag.length == 1);
        if (!*(const uint8_t *)flag.bytes) continue;
        uint32_t *r = record(&f, PlatformFrame);
        assert(r && r[1] == 9 && r[2] == 32 && r[3] == 24);
        assert(hdarw_take_texture(f.host, 9, 32, 24, 1, posterDims));
        uint32_t pixel = samplePosters(gpu, white);
        if ((pixel & 255) > 200 && ((pixel >> 16) & 255) < 40) red = YES;
        if ((pixel & 255) < 40 && ((pixel >> 16) & 255) > 200) blue = YES;
    }
    assert(red && blue);
    playerCommand(&f, 11, NULL, 0, 0);
    assert(samplePosters(gpu, white) == green);
    hdarg_destroy(gpu);
    assert(hdarw_plugin_remove(f.host, 9));
    hdarw_close(f.host);
    temporaryURL = nil;
}

static void playback(NSString *scratch) {
    // Half a second of silent mono PCM at 8 kHz, no codec or network dependency.
    const uint8_t header[] = {
        'R','I','F','F', 0x64,31,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0,
        1,0,1,0, 0x40,31,0,0, 0x80,62,0,0, 2,0,16,0, 'd','a','t','a', 0x40,31,0,0,
    };
    NSMutableData *audio = [NSMutableData dataWithBytes:header length:sizeof(header)];
    [audio increaseLengthBy:8000];
    temporaryURL = [NSURL fileURLWithPath:[scratch stringByAppendingPathComponent:@"silent.wav"]];
    assert([audio writeToURL:temporaryURL atomically:YES]);
    Fixture f = {0};
    NSWindow *window = create(&f, @"Media", 0);
    uint32_t factory = hdarv_register();
    uint8_t style = 1, enabled = 1;
    assert(factory && hdarw_install_plugin(f.host, factory, 9, &style, 1));
    float volume = 0.125f, rate = 1.25f, invalid = NAN;
    playerCommand(&f, 3, NULL, 0, 3);
    playerCommand(&f, 6, &invalid, 4, 1);
    playerCommand(&f, 6, &volume, 4, 0);
    playerCommand(&f, 7, &rate, 4, 0);
    playerCommand(&f, 8, &enabled, 1, 0);
    for (NSString *s in @[@"file:///etc/hosts", @"http://localhost", @"https://u:p@localhost",
                           @"https://example.test/invalid character"]) {
        NSData *bytes = utf8(s);
        playerCommand(&f, 1, bytes.bytes, bytes.length, 1);
    }
    for (NSString *s in @[@"/etc/hosts", @"../Info.plist", @"clips/symlink.wav", @"other/silent.wav", @"clips"]) {
        NSData *bytes = utf8(s);
        playerCommand(&f, 13, bytes.bytes, bytes.length, 2);
    }
    NSData *clip = utf8(@"clips/silent.wav");
    BOOL bundled = [NSBundle.mainBundle.bundlePath.pathExtension isEqualToString:@"app"];
    playerCommand(&f, 13, clip.bytes, clip.length, bundled ? 0 : 2);
    if (bundled) {
        uint32_t asset[7] = {0};
        for (int i = 0; i < 160 && asset[0] != 2; ++i) {
            f.count = hdarw_poll_events(f.host, 50, f.events, Capacity * Words);
            NSData *state = playerCommand(&f, 10, NULL, 0, 0);
            assert(state.length == sizeof asset);
            memcpy(asset, state.bytes, sizeof asset);
            assert(asset[0] != 3);
        }
        assert(asset[0] == 2 && asset[3] == 500);
        playerCommand(&f, 11, NULL, 0, 0);
    }
    uint32_t selection[] = {42, 0};
    playerCommand(&f, 2, selection, 8, 2);
    selectFile(&f, window, 42, 3);
    playerCommand(&f, 2, selection, 8, 2);
    selectFile(&f, window, 42, 1);
    playerCommand(&f, 2, selection, 8, 0);
    // Taking another batch expires access for a new load. The player
    // must keep its own item and continue preparing the original one.
    playerCommand(&f, 2, selection, 8, 2);
    uint32_t words[7] = {0};
    for (int i = 0; i < 160 && words[0] != 2; ++i) {
        f.count = hdarw_poll_events(f.host, 50, f.events, Capacity * Words);
        NSData *state = playerCommand(&f, 10, NULL, 0, 0);
        assert(state.length == sizeof words);
        memcpy(words, state.bytes, sizeof words);
        assert(words[0] != 3);
    }
    assert(words[0] == 2 && words[1] == 0 && words[3] == 500 && words[6] == 1);
    assert(!memcmp(&volume, &words[4], 4));
    uint32_t start = 100;
    playerCommand(&f, 5, &start, 4, 0);
    playerCommand(&f, 3, NULL, 0, 0);
    BOOL ended = NO;
    for (int i = 0; i < 160 && !ended; ++i) {
        f.count = hdarw_poll_events(f.host, 50, f.events, Capacity * Words);
        for (unsigned j = 0; j < f.count; ++j) {
            uint32_t *r = f.events + j * Words;
            if (r[0] == PlatformEvent && r[1] == 9 && r[2] == 2) ended = YES;
        }
    }
    assert(ended);
    playerCommand(&f, 4, NULL, 0, 0);
    playerCommand(&f, 11, NULL, 0, 0);
    playerCommand(&f, 3, NULL, 0, 3);
    selectFile(&f, window, 42, 1);
    playerCommand(&f, 2, selection, 8, 0);
    assert(hdarw_plugin_remove(f.host, 9));
    poll(&f);
    assert(!record(&f, PlatformEvent));
    hdarw_close(f.host);
    temporaryURL = nil;
}
#undef HIRSEL_ABI_TEXT
#include "hdarc_abi.h"

static NSControl *mount(Fixture *f, NSWindow *window, uint32_t channel, NSData *options) {
    uint32_t factory = hdarc_register();
    assert(!hdarw_install_plugin(f->host, factory, channel, options.bytes, options.length - 1));
    assert(hdarw_install_plugin(f->host, factory, channel, options.bytes, options.length));
    float rect[] = {10, 10, 170, 24, 10, 10, 170, 24, 1};
    uint32_t words[9];
    memcpy(words, rect, sizeof words);
    assert(hdarw_plugin_view(f->host, channel, words, 9));
    NSControl *control = (NSControl *)window.contentView.subviews.lastObject.subviews.firstObject;
    assert([control isKindOfClass:NSControl.class] && control.enabled);
    return control;
}

static void nativeControls(void) {
    Fixture a = {0}, b = {0};
    NSWindow *wa = create(&a, @"Check", 0);
    NSWindow *wb = create(&b, @"Search", 0);
    NSMutableData *options = [NSMutableData data];
    put32(options, 2);
    putString(options, @"Show previews");
    put32(options, 0);
    NSButton *button = (NSButton *)mount(&a, wa, 5, options);
    assert([button isKindOfClass:NSButton.class] && button.state == NSControlStateValueOff);
    options.length = 0;
    put32(options, 4);
    putString(options, @"Filter");
    putString(options, @"");
    NSSearchField *search = (NSSearchField *)mount(&b, wb, 5, options);
    assert([search isKindOfClass:NSSearchField.class] && [search.placeholderString isEqual:@"Filter"]);
    [button performClick:nil];
    drain(&b);
    assert(!record(&b, PlatformEvent));
    drain(&a);
    uint32_t checked[] = {2, 1};
    uint32_t *r = record(&a, PlatformEvent);
    assert(r && r[1] == 5 && r[2] == 1 && button.state == NSControlStateValueOn);
    assert([payload(&a, r) isEqual:[NSData dataWithBytes:checked length:sizeof checked]]);
    search.stringValue = @"café";
    [NSNotificationCenter.defaultCenter postNotificationName:NSControlTextDidChangeNotification object:search];
    drain(&b);
    r = record(&b, PlatformEvent);
    assert(r && r[1] == 5 && r[2] == 2);
    NSMutableData *text = [NSMutableData data];
    put32(text, 3);
    putString(text, @"café");
    assert([payload(&b, r) isEqual:text]);
    assert([search sendAction:search.action to:search.target]);
    drain(&b);
    r = record(&b, PlatformEvent);
    assert(r && r[1] == 5 && r[2] == 1 && [payload(&b, r) isEqual:text]);
    // Wrong value type is rejected with a reply and no mutation.
    assert(hdarw_plugin_call(b.host, 5, 1, 3, (const uint8_t *)checked, sizeof checked));
    drain(&b);
    assert(record(&b, Reply)[3] == 1 && [search.stringValue isEqual:@"café"]);
    uint32_t disabled = 0;
    assert(hdarw_plugin_call(b.host, 5, 2, 1, (const uint8_t *)&disabled, sizeof disabled));
    drain(&b);
    assert(!search.enabled && record(&b, Reply)[3] == 0);
    assert(hdarw_plugin_remove(b.host, 5));
    assert(!search.delegate && !search.target && !search.action && !search.window);
    [NSNotificationCenter.defaultCenter postNotificationName:NSControlTextDidChangeNotification object:search];
    drain(&b);
    assert(!record(&b, PlatformEvent));
    NSMutableData *form = [NSMutableData data];
    put32(form, 10);
    put32(form, 2);
    putString(form, @"Password");
    NSTextField *field = (NSTextField *)mount(&b, wb, 6, form);
    assert([field isKindOfClass:NSSecureTextField.class] && [field.contentType isEqual:NSTextContentTypePassword]);
    field.stringValue = @"fixture";
    [NSNotificationCenter.defaultCenter postNotificationName:NSControlTextDidChangeNotification object:field];
    drain(&b);
    assert(!record(&b, PlatformEvent));
    assert([field sendAction:field.action to:field.target]);
    drain(&b);
    r = record(&b, PlatformEvent);
    assert(r && r[2] == 3 && !hdarw_event_payload(b.host, (uint32_t)(r - b.events) / Words, NULL, 0));
    assert(hdarw_plugin_call(b.host, 6, 1, 4, NULL, 0));
    drain(&b);
    NSMutableData *answer = [NSMutableData data];
    put32(answer, 3);
    putString(answer, @"fixture");
    assert([payload(&b, record(&b, Reply)) isEqual:answer]);
    assert(hdarw_plugin_remove(b.host, 6) && field.stringValue.length == 0);
    hdarw_close(a.host);
    hdarw_close(b.host);
    assert(!button.target && !button.action);
}
