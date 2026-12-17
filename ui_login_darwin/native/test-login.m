// Construct genuine AuthenticationServices objects, but intercept start
// and cancel so no browser opens and no account or credential is touched.
#import <AppKit/AppKit.h>
#import <AuthenticationServices/AuthenticationServices.h>
#import <objc/runtime.h>
#import "hdarw_abi.h"
#undef HIRSEL_ABI_TEXT
#import "hdarl_abi.h"

static IMP originalInit;
static ASWebAuthenticationSessionCompletionHandler callback;
static NSWindow *owner;
static int starts, cancels;
static BOOL allowStart = YES;

static id captureInit(id self, SEL sel, NSURL *url, ASWebAuthenticationSessionCallback *cb,
                      ASWebAuthenticationSessionCompletionHandler done) {
    assert([url.host isEqual:@"provider.test"]);
    assert([cb matchesURL:[NSURL URLWithString:@"org.example.demo:/oauth?state=test"]]);
    [callback release];
    callback = [done copy];
    return ((id (*)(id, SEL, id, id, id))originalInit)(self, sel, url, cb, done);
}

static BOOL fakeStart(ASWebAuthenticationSession *session, SEL cmd) {
    assert(session.prefersEphemeralWebBrowserSession);
    assert([session.presentationContextProvider presentationAnchorForWebAuthenticationSession:session] == owner);
    ++starts;
    return allowStart;
}

static void fakeCancel(id self, SEL cmd) { ++cancels; }

static NSData *options(NSString *address, NSString *redirect) {
    NSMutableData *data = [NSMutableData data];
    uint32_t mode = 1;
    [data appendBytes:&mode length:4];
    for (NSString *s in @[address, redirect]) {
        NSData *bytes = [s dataUsingEncoding:NSUTF8StringEncoding];
        uint32_t n = (uint32_t)bytes.length;
        [data appendBytes:&n length:4];
        [data appendData:bytes];
    }
    return data;
}

static void invoke(void *win, uint32_t request, NSData *data) {
    assert(hdarw_plugin_call(win, 7, request, 1, data.bytes, data.length));
}

static NSString *reply(void *win, uint32_t request, uint32_t status) {
    uint32_t words[128 * 8];
    for (int attempt = 0; attempt < 60; ++attempt) {
        uint32_t n = hdarw_poll_events(win, 10, words, 128 * 8);
        for (int i = 0; i < n; ++i) {
            uint32_t *r = words + i * 8;
            if (r[0] != 31) continue;
            assert(r[1] == 7 && r[2] == request && r[3] == status);
            uint8_t bytes[1024];
            uint32_t len = hdarw_event_payload(win, i, bytes, sizeof bytes);
            assert(len <= sizeof bytes);
            if (status) { assert(len == 0); return nil; }
            assert(len >= 4);
            uint32_t payload;
            memcpy(&payload, bytes, 4);
            assert(payload == len - 4);
            return [[[NSString alloc] initWithBytes:bytes + 4 length:payload encoding:NSUTF8StringEncoding] autorelease];
        }
    }
    abort();
}

int main(void) {
    @autoreleasepool {
        Class cls = ASWebAuthenticationSession.class;
        Method init = class_getInstanceMethod(cls, @selector(initWithURL:callback:completionHandler:));
        Method start = class_getInstanceMethod(cls, @selector(start));
        Method cancel = class_getInstanceMethod(cls, @selector(cancel));
        IMP oldStart = method_setImplementation(start, (IMP)fakeStart);
        IMP oldCancel = method_setImplementation(cancel, (IMP)fakeCancel);
        originalInit = method_setImplementation(init, (IMP)captureInit);
        uint64_t meta[4] = {0};
        void *win = hdarw_open_configured((const uint8_t *)"Login", 5, 400, 200, 1, meta, 4);
        assert(win && (hdarw_native_services() & 256));
        hdarw_set_frame_ticks(win, 0);
        for (NSWindow *w in NSApp.windows) if ([w.title isEqual:@"Login"]) owner = w;
        assert(owner && !owner.visible);
        uint32_t factory = hdarl_register();
        assert(factory && hdarw_install_plugin(win, factory, 7, NULL, 0));
        NSString *endpoint = @"https://provider.test/authorize?state=test";
        NSString *redirect = @"org.example.demo:/oauth";
        NSData *data = options(endpoint, redirect);
        for (NSString *bad in @[@"http://provider.test/?x", @"https://user:pass@provider.test/?x",
                                @"file:///etc/hosts", @"https://provider.test/"]) {
            invoke(win, 1, options(bad, redirect));
            reply(win, 1, 1);
        }
        invoke(win, 1, options(endpoint, @"file:/bad"));
        reply(win, 1, 1);
        assert(!starts);
        invoke(win, 2, data);
        assert(starts == 1 && callback);
        invoke(win, 3, data);
        reply(win, 3, 2);
        ASWebAuthenticationSessionCompletionHandler stale = [callback copy];
        assert(hdarw_plugin_cancel(win, 7, 2) && cancels == 1);
        reply(win, 2, UINT32_MAX - 1);
        invoke(win, 2, data);
        stale([NSURL URLWithString:@"org.example.demo:/oauth?code=stale"], nil);
        NSString *url = @"org.example.demo:/oauth?state=test&code=ok";
        callback([NSURL URLWithString:url], nil);
        assert([reply(win, 2, 0) isEqual:url]);
        [stale release];
        invoke(win, 4, data);
        callback(nil, [NSError errorWithDomain:ASWebAuthenticationSessionErrorDomain code:1 userInfo:nil]);
        reply(win, 4, UINT32_MAX - 1);
        allowStart = NO;
        invoke(win, 5, data);
        reply(win, 5, 3);
        allowStart = YES;
        invoke(win, 6, data);
        hdarw_close(win);
        assert(cancels == 2);
        callback([NSURL URLWithString:url], nil);
        [callback release];
        callback = nil;
        [[NSRunLoop mainRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
        method_setImplementation(init, originalInit);
        method_setImplementation(start, oldStart);
        method_setImplementation(cancel, oldCancel);
        puts("System browser authentication tests passed");
    }
}
