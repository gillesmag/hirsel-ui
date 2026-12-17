// WebKit's own nonpersistent stores. No user cookies or network requests.
#import <WebKit/WebKit.h>
#undef HIRSEL_ABI_TEXT
#include "hdarh_abi.h"

static void webCommand(Fixture *f, uint32_t method, NSData *bytes, uint32_t expected) {
    assert(hdarw_plugin_call(f->host, 9, 1, method, bytes.bytes, bytes.length));
    for (int i = 0; i < 180; ++i) {
        f->count = hdarw_poll_events(f->host, 50, f->events, Capacity * Words);
        uint32_t *r = record(f, Reply);
        if (!r) continue;
        assert(r[1] == 9 && r[2] == 1 && r[3] == expected);
        return;
    }
    abort();
}

static NSArray<NSHTTPCookie *> *readCookies(Fixture *f, WKWebView *view) {
    WKWebsiteDataStore *store = view.configuration.websiteDataStore;
    assert(!store.isPersistent);
    __block NSArray<NSHTTPCookie *> *result = nil;
    [store.httpCookieStore getAllCookies:^(NSArray<NSHTTPCookie *> *all) { result = all; }];
    for (int i = 0; !result && i < 180; ++i) hdarw_poll_events(f->host, 50, f->events, Capacity * Words);
    assert(result);
    return result;
}

static NSData *cookieArgs(NSString *host, NSString *name, NSString *value) {
    NSMutableData *args = [NSMutableData data];
    putString(args, host);
    putString(args, name);
    putString(args, value);
    return args;
}

static void websiteDataTests(void) {
    Fixture f = {0};
    NSWindow *window = create(&f, @"Website data", 0);
    uint32_t factory = hdarh_register();
    const uint8_t locked[] = "\x01\x00\x02" "app.example.test";
    assert(factory && hdarw_install_plugin(f.host, factory, 9, locked, sizeof locked - 1));
    WKWebView *web = (WKWebView *)window.contentView.subviews.lastObject.subviews.firstObject;
    assert([web isKindOfClass:WKWebView.class] && !readCookies(&f, web).count);
    const uint8_t plain[] = {0, 0, 0};
    assert(hdarw_install_plugin(f.host, factory, 10, plain, sizeof plain));
    WKWebView *independent = (WKWebView *)window.contentView.subviews.lastObject.subviews.firstObject;
    assert(web != independent && [independent isKindOfClass:WKWebView.class]);

    NSString *host = @"app.example.test";
    webCommand(&f, 10, cookieArgs(@"other.test", @"session", @"test"), 1);
    webCommand(&f, 10, cookieArgs(host, @"bad\r\nCookie", @"x"), 1);
    webCommand(&f, 10, cookieArgs(host, @"session", @"x; Domain=example.test"), 1);
    webCommand(&f, 10, cookieArgs(@"app.example.test:443", @"session", @"bad"), 1);
    webCommand(&f, 10, [NSData data], 1);
    assert(!readCookies(&f, web).count);
    webCommand(&f, 10, cookieArgs(host, @"session", @"offline_Fixture.42"), 0);
    NSArray<NSHTTPCookie *> *cookies = readCookies(&f, web);
    assert(cookies.count == 1 && !readCookies(&f, independent).count);
    NSHTTPCookie *cookie = cookies.firstObject;
    assert(cookie.secure && cookie.HTTPOnly && cookie.sessionOnly);
    assert([cookie.domain isEqual:host] && [cookie.path isEqual:@"/"]);
    assert([cookie.name isEqual:@"session"] && [cookie.value isEqual:@"offline_Fixture.42"]);
    assert([cookie.sameSitePolicy isEqual:NSHTTPCookieSameSiteStrict]);
    uint8_t cache = 1, storage = 3, erase = 2, all = 4;
    webCommand(&f, 9, [NSData dataWithBytes:&cache length:1], 0);
    webCommand(&f, 9, [NSData dataWithBytes:&storage length:1], 0);
    assert(readCookies(&f, web).count == 1);
    webCommand(&f, 9, [NSData dataWithBytes:&erase length:1], 0);
    assert(readCookies(&f, web).count == 0);
    webCommand(&f, 10, cookieArgs(host, @"another", @"value"), 0);
    webCommand(&f, 9, [NSData dataWithBytes:&all length:1], 0);
    assert(!readCookies(&f, web).count);
    assert(hdarw_plugin_remove(f.host, 9));
    hdarw_close(f.host);
}
