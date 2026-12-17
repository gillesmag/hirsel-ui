// WebKit plugin. No browser process, URL navigation or script evaluation
// is started just by linking the archive.
#include <stdlib.h>
#include <string.h>
#include "hdarh_abi.h"
#include "darwin_objc.h"
#include "hirsel_plugin.h"
#define PAYLOAD_LIMIT HIRSEL_PLUGIN_MAX_BYTES
#include "darwin_wire.h"

HIRSEL_ABI_TEXT

typedef struct Browser {
    struct Browser *next;
    id view, delegate, controller, hostname;
    uint64_t token;
    BOOL scripts;
    unsigned messages;
} Browser;

static Browser *browsers;

static Browser *browser_for(id view) {
    for (Browser *b = browsers; b; b = b->next)
        if (b->view == view) return b;
    return NULL;
}

static void browser_dispose(void *user) {
    Browser *b = user;
    Browser **at = &browsers;
    while (*at && *at != b) at = &(*at)->next;
    if (*at) *at = b->next;
    SEND1(void, b->view, "setNavigationDelegate:", id, NULL);
    if (b->controller)
        SEND1(void, b->controller, "removeScriptMessageHandlerForName:", id, ns("hirsel"));
    SEND0(void, b->view, "stopLoading");
    SEND0(void, b->controller, "release");
    SEND0(void, b->hostname, "release");
    SEND0(void, b->delegate, "release");
    SEND0(void, b->view, "release");
    free(b);
}

static void page_info(Browser *b, uint32_t topic, uint64_t ticket) {
    if (!b) return;
    WireOut out = {.ok = 1};
    out_u32(&out, 5);
    out_nsstring(&out, SEND0(id, SEND0(id, b->view, "URL"), "absoluteString"));
    out_nsstring(&out, SEND0(id, b->view, "title"));
    out_cstr(&out, SEND0(BOOL, b->view, "isLoading") ? "1" : "0");
    out_cstr(&out, SEND0(BOOL, b->view, "canGoBack") ? "1" : "0");
    out_cstr(&out, SEND0(BOOL, b->view, "canGoForward") ? "1" : "0");
    if (ticket) {
        if (out.ok) hdarw_plugin_reply(ticket, 0, out.p, out.len);
        else hdarw_plugin_reply(ticket, HIRSEL_PLUGIN_OVERFLOW, NULL, 0);
    } else if (out.ok) hdarw_plugin_event(b->token, topic, out.p, out.len);
    free(out.p);
}

static void text_event(Browser *b, uint32_t topic, id text) {
    if (!b) return;
    id data = SEND1(id, text, "dataUsingEncoding:", uint64_t, 4);
    hdarw_plugin_event(b->token, topic, SEND0(const uint8_t *, data, "bytes"), SEND0(uint64_t, data, "length"));
}

static BOOL valid_hostname(const uint8_t *s, size_t n) {
    if (!n || n > 253) return 0;
    size_t label = 0;
    for (size_t i = 0; i < n; ++i) {
        uint8_t c = s[i];
        if (c == '.') {
            if (!label || s[i - 1] == '-') return 0;
            label = 0;
        } else {
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || (label && c == '-'))) return 0;
            if (++label > 63) return 0;
        }
    }
    return label && s[n - 1] != '-';
}

static BOOL allowed(Browser *b, id url) {
    if (!b || !url) return 0;
    BOOL blank = SEND1(BOOL, SEND0(id, url, "absoluteString"), "isEqualToString:", id, ns("about:blank"));
    if (!b->messages) return blank || web_url(url, 1);
    if (b->messages == 1) return blank;
    id host = SEND0(id, SEND0(id, url, "host"), "lowercaseString");
    id port = SEND0(id, url, "port");
    return web_url(url, 0) && (!port || SEND0(int64_t, port, "integerValue") == 443) &&
           SEND1(BOOL, b->hostname, "isEqualToString:", id, host);
}

// Messages have no dispatch authority. Deliver a bounded string only
// from this WebKit view's own top frame, never from a nested document.
static void script_message(id self, SEL cmd, id controller, id message) {
    (void)cmd;
    id view = SEND0(id, message, "webView");
    Browser *b = browser_for(view);
    id frame = SEND0(id, message, "frameInfo");
    if (!b || b->delegate != self || !b->messages || b->controller != controller ||
        !SEND0(BOOL, frame, "isMainFrame") ||
        !SEND1(BOOL, SEND0(id, message, "name"), "isEqualToString:", id, ns("hirsel")) ||
        !allowed(b, SEND0(id, view, "URL"))) return;
    if (b->messages == 2) {
        id origin = SEND0(id, frame, "securityOrigin");
        id host = SEND0(id, SEND0(id, origin, "host"), "lowercaseString");
        int64_t port = SEND0(int64_t, origin, "port");
        if (!SEND1(BOOL, SEND0(id, origin, "protocol"), "isEqualToString:", id, ns("https")) ||
            (port && port != 443) || !SEND1(BOOL, b->hostname, "isEqualToString:", id, host)) return;
    }
    id body = SEND0(id, message, "body");
    if (instance_of(body, "NSString") &&
        SEND1(uint64_t, body, "lengthOfBytesUsingEncoding:", uint64_t, 4) <= 65536)
        text_event(b, 6, body);
}

static void decide_navigation(id self, SEL cmd, id view, id action, void (^decide)(int64_t)) {
    (void)self; (void)cmd;
    Browser *b = browser_for(view);
    id url = SEND0(id, SEND0(id, action, "request"), "URL");
    id text = SEND0(id, url, "absoluteString");
    BOOL allow = allowed(b, url);
    if (!allow) text_event(b, 4, text);
    decide(allow ? 1 : 0);
}

// A server can redirect after the initial navigation decision. Recheck
// the response before the destination is committed to this frame.
static void decide_response(id self, SEL cmd, id view, id response, void (^decide)(int64_t)) {
    (void)self; (void)cmd;
    Browser *b = browser_for(view);
    id url = SEND0(id, SEND0(id, response, "response"), "URL");
    BOOL allow = allowed(b, url) && SEND0(BOOL, response, "canShowMIMEType");
    if (!allow) text_event(b, 4, SEND0(id, url, "absoluteString"));
    decide(allow ? 1 : 0);
}

static void started(id self, SEL cmd, id view, id navigation) {
    (void)self; (void)cmd; (void)navigation;
    page_info(browser_for(view), 1, 0);
}

static void finished(id self, SEL cmd, id view, id navigation) {
    (void)self; (void)cmd; (void)navigation;
    page_info(browser_for(view), 2, 0);
}

static void failed(id self, SEL cmd, id view, id navigation, id error) {
    (void)self; (void)cmd; (void)navigation;
    text_event(browser_for(view), 3, SEND0(id, error, "localizedDescription"));
}

static void terminated(id self, SEL cmd, id view) {
    (void)self; (void)cmd;
    Browser *b = browser_for(view);
    if (b) hdarw_plugin_event(b->token, 5, NULL, 0);
}

static Class delegate_class(void) {
    static Class cls;
    if (cls) return cls;
    cls = objc_allocateClassPair(objc_getClass("NSObject"), "hdarh_HirselWebNavigation", 0);
    if (!cls) return NULL;
    void *protocol = objc_getProtocol("WKNavigationDelegate");
    if (protocol) class_addProtocol(cls, protocol);
    protocol = objc_getProtocol("WKScriptMessageHandler");
    if (protocol) class_addProtocol(cls, protocol);
    class_addMethod(cls, sel_registerName("userContentController:didReceiveScriptMessage:"),
                    (IMP)script_message, "v@:@@");
    class_addMethod(cls, sel_registerName("webView:decidePolicyForNavigationAction:decisionHandler:"),
                    (IMP)decide_navigation, "v@:@@@?");
    class_addMethod(cls, sel_registerName("webView:decidePolicyForNavigationResponse:decisionHandler:"),
                    (IMP)decide_response, "v@:@@@?");
    class_addMethod(cls, sel_registerName("webView:didStartProvisionalNavigation:"), (IMP)started, "v@:@@");
    class_addMethod(cls, sel_registerName("webView:didFinishNavigation:"), (IMP)finished, "v@:@@");
    class_addMethod(cls, sel_registerName("webView:didFailProvisionalNavigation:withError:"), (IMP)failed, "v@:@@@");
    class_addMethod(cls, sel_registerName("webView:didFailNavigation:withError:"), (IMP)failed, "v@:@@@");
    class_addMethod(cls, sel_registerName("webViewWebContentProcessDidTerminate:"), (IMP)terminated, "v@:@");
    objc_registerClassPair(cls);
    return cls;
}

static void evaluate_script(id view, id script, uint64_t ticket) {
    // The block may outlive the browser. The ticket is its only capture.
    void (^done)(id, id) = ^(id result, id error) {
        if (error) {
            id message = SEND0(id, error, "localizedDescription");
            id data = SEND1(id, message, "dataUsingEncoding:", uint64_t, 4);
            hdarw_plugin_reply(ticket, 4, SEND0(const uint8_t *, data, "bytes"), SEND0(uint64_t, data, "length"));
            return;
        }
        id json = objc_getClass("NSJSONSerialization");
        id value = result ? result : SEND0(id, objc_getClass("NSNull"), "null");
        // Validate wrapped fragments before requesting serialization. An
        // unsupported object (e.g. NSDate) can otherwise raise an exception.
        id data = NULL;
        if (SEND1(BOOL, json, "isValidJSONObject:", id, array_of(value)))
            data = SEND3(id, json, "dataWithJSONObject:options:error:", id, value, uint64_t, 4, id *, NULL);
        hdarw_plugin_reply(ticket, data ? 0 : 5, SEND0(const uint8_t *, data, "bytes"), SEND0(uint64_t, data, "length"));
    };
    SEND2(void, view, "evaluateJavaScript:completionHandler:", id, script, id, (id)done);
}

static id website_store(Browser *b) {
    return SEND0(id, SEND0(id, b->view, "configuration"), "websiteDataStore");
}

static void clear_website_data(Browser *b, uint64_t ticket, uint8_t kind) {
    id store = website_store(b);
    id types = SEND0(id, objc_getClass("NSMutableSet"), "set");
    id all = SEND0(id, objc_getClass("WKWebsiteDataStore"), "allWebsiteDataTypes");
    switch (kind) {
        case 1:
            SEND1(void, types, "addObject:", id, ns("WKWebsiteDataTypeDiskCache"));
            SEND1(void, types, "addObject:", id, ns("WKWebsiteDataTypeMemoryCache"));
            SEND1(void, types, "addObject:", id, ns("WKWebsiteDataTypeFetchCache"));
            break;
        case 2:
            SEND1(void, types, "addObject:", id, ns("WKWebsiteDataTypeCookies"));
            break;
        case 3:
            SEND1(void, types, "addObject:", id, ns("WKWebsiteDataTypeLocalStorage"));
            SEND1(void, types, "addObject:", id, ns("WKWebsiteDataTypeSessionStorage"));
            break;
        case 4: types = all; break;
        default: hdarw_plugin_reply(ticket, 1, NULL, 0); return;
    }
    if (!store || !SEND0(uint64_t, types, "count") || !SEND1(BOOL, types, "isSubsetOfSet:", id, all)) {
        hdarw_plugin_reply(ticket, HIRSEL_PLUGIN_UNSUPPORTED, NULL, 0);
        return;
    }
    id start = SEND0(id, objc_getClass("NSDate"), "distantPast");
    void (^done)(void) = ^{ hdarw_plugin_reply(ticket, 0, NULL, 0); };
    SEND3(void, store, "removeDataOfTypes:modifiedSince:completionHandler:",
          id, types, id, start, id, (id)done);
}

static BOOL cookie_text(id value, BOOL name) {
    const char *s = SEND0(const char *, value, "UTF8String");
    uint64_t n = SEND1(uint64_t, value, "lengthOfBytesUsingEncoding:", uint64_t, 4);
    if (!s || (name && (!n || n > 128))) return 0;
    for (uint64_t i = 0; i < n; ++i) {
        char c = s[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '_' || c == '-' || c == '.' || (!name && (c == '~' || c == '+' || c == '/' || c == '=')))
            continue;
        return 0;
    }
    return 1;
}

// Only install host-only, HTTPS session cookies. Avoid building a header
// from unchecked text, reading arbitrary stored cookies or using a Domain
// attribute which would include other sites under the same parent.
static void session_cookie(Browser *b, uint64_t ticket, const uint8_t *data, uint64_t len) {
    WireIn input = {data, 0, len, 1};
    id host = SEND0(id, wire_text(&input), "lowercaseString");
    id name = wire_text(&input);
    id value = wire_text(&input);
    const uint8_t *dns = SEND0(const uint8_t *, host, "UTF8String");
    uint64_t n = SEND1(uint64_t, host, "lengthOfBytesUsingEncoding:", uint64_t, 4);
    if (!input.ok || input.at != len || !dns || !valid_hostname(dns, n) ||
        !cookie_text(name, 1) || !cookie_text(value, 0) || b->messages == 1 ||
        (b->messages == 2 && !SEND1(BOOL, b->hostname, "isEqualToString:", id, host))) {
        hdarw_plugin_reply(ticket, 1, NULL, 0);
        return;
    }
    id origin = SEND1(id, ns("https://"), "stringByAppendingString:", id, host);
    id url = SEND2(id, objc_getClass("NSURL"), "URLWithString:encodingInvalidCharacters:", id, origin, BOOL, 0);
    id content = SEND1(id, name, "stringByAppendingString:", id, ns("="));
    content = SEND1(id, content, "stringByAppendingString:", id, value);
    content = SEND1(id, content, "stringByAppendingString:", id, ns("; Path=/; Secure; HttpOnly; SameSite=Strict"));
    id fields = SEND2(id, objc_getClass("NSDictionary"), "dictionaryWithObject:forKey:", id, content, id, ns("Set-Cookie"));
    id cookies = url ? SEND2(id, objc_getClass("NSHTTPCookie"), "cookiesWithResponseHeaderFields:forURL:",
                             id, fields, id, url) : NULL;
    id cookie = SEND0(id, cookies, "firstObject");
    id store = SEND0(id, website_store(b), "httpCookieStore");
    if (!store || SEND0(uint64_t, cookies, "count") != 1 || !SEND0(BOOL, cookie, "isSecure") ||
        !SEND0(BOOL, cookie, "isHTTPOnly") || !SEND0(BOOL, cookie, "isSessionOnly") ||
        !SEND1(BOOL, SEND0(id, cookie, "domain"), "isEqualToString:", id, host) ||
        !SEND1(BOOL, SEND0(id, cookie, "name"), "isEqualToString:", id, name) ||
        !SEND1(BOOL, SEND0(id, cookie, "value"), "isEqualToString:", id, value)) {
        hdarw_plugin_reply(ticket, 1, NULL, 0);
        return;
    }
    void (^done)(void) = ^{ hdarw_plugin_reply(ticket, 0, NULL, 0); };
    SEND2(void, store, "setCookie:completionHandler:", id, cookie, id, (id)done);
}

static void browser_call(void *user, uint64_t ticket, uint32_t method, const uint8_t *data, uint64_t len) {
    Browser *b = user;
    id view = b->view;
    id nav = NULL;
    if (method == 9 || method == 10) {
        if (method == 9 && len == 1) clear_website_data(b, ticket, *data);
        else if (method == 10 && len <= 4000) session_cookie(b, ticket, data, len);
        else hdarw_plugin_reply(ticket, 1, NULL, 0);
        return;
    }
    if (method == 1 || method == 2 || method == 8) {
        id text = SEND0(id, make_nsstring(data, len), "autorelease");
        if (!text || (method != 1 && (!len || memchr(data, 0, len)))) {
            hdarw_plugin_reply(ticket, 1, NULL, 0);
            return;
        }
        if (method == 8) {
            if (b->scripts) evaluate_script(view, text, ticket);
            else hdarw_plugin_reply(ticket, 3, NULL, 0);
            return;
        }
        if (method == 1) {
            if (b->messages == 2) { hdarw_plugin_reply(ticket, 1, NULL, 0); return; }
            nav = SEND2(id, view, "loadHTMLString:baseURL:", id, text, id, NULL);
        }
        else {
            id url = SEND2(id, objc_getClass("NSURL"), "URLWithString:encodingInvalidCharacters:", id, text, BOOL, 0);
            if (!web_url(url, 1) || !allowed(b, url)) { hdarw_plugin_reply(ticket, 1, NULL, 0); return; }
            id request = SEND1(id, objc_getClass("NSURLRequest"), "requestWithURL:", id, url);
            nav = SEND1(id, view, "loadRequest:", id, request);
        }
    } else if (len) {
        hdarw_plugin_reply(ticket, 1, NULL, 0);
        return;
    } else {
        switch (method) {
            case 3: nav = SEND0(id, view, "goBack"); break;
            case 4: nav = SEND0(id, view, "goForward"); break;
            case 5: nav = SEND0(id, view, "reload"); break;
            case 6: SEND0(void, view, "stopLoading"); hdarw_plugin_reply(ticket, 0, NULL, 0); return;
            case 7: page_info(b, 0, ticket); return;
            default: hdarw_plugin_reply(ticket, HIRSEL_PLUGIN_UNSUPPORTED, NULL, 0); return;
        }
    }
    hdarw_plugin_reply(ticket, nav ? 0 : 2, NULL, 0);
}

static uint32_t install_html(uint32_t window_id, uint32_t channel, const uint8_t *options, uint64_t size) {
    if (!options || size < 3 || options[0] > 1 || options[1] > 1 || options[2] > 2 ||
        (options[2] && !options[0]) || (options[1] && !app_bundle())) return 0;
    if (options[2] == 2 ? !valid_hostname(options + 3, size - 3) : size != 3) return 0;
    BOOL scripts = options[0];
    void *pool = objc_autoreleasePoolPush();
    Class cls = objc_getClass("WKWebView");
    Browser *b = cls ? calloc(1, sizeof(*b)) : NULL;
    BOOL ok = 0;
    if (b) {
        id config = SEND0(id, objc_getClass("WKWebViewConfiguration"), "new");
        id store = SEND0(id, objc_getClass("WKWebsiteDataStore"),
                         options[1] ? "defaultDataStore" : "nonPersistentDataStore");
        id prefs = SEND0(id, config, "defaultWebpagePreferences");
        if (store && prefs) {
            SEND1(void, config, "setWebsiteDataStore:", id, store);
            SEND1(void, prefs, "setAllowsContentJavaScript:", BOOL, scripts);
            SEND1(void, SEND0(id, config, "preferences"), "setJavaScriptCanOpenWindowsAutomatically:", BOOL, 0);
            CGRect rect = {{0, 0}, {1, 1}};
            b->view = SEND2(id, SEND0(id, cls, "alloc"), "initWithFrame:configuration:", CGRect, rect, id, config);
        }
        SEND0(void, config, "release");
        b->delegate = SEND0(id, delegate_class(), "new");
        b->scripts = scripts;
        b->messages = options[2];
        if (b->messages == 2)
            b->hostname = SEND0(id, SEND0(id, auto_nsstring(options + 3, size - 3), "lowercaseString"), "copy");
        if (b->view && b->delegate) {
            if (b->messages) {
                id config = SEND0(id, b->view, "configuration");
                b->controller = SEND0(id, SEND0(id, config, "userContentController"), "retain");
                SEND2(void, b->controller, "addScriptMessageHandler:name:", id, b->delegate, id, ns("hirsel"));
            }
            SEND1(void, b->view, "setNavigationDelegate:", id, b->delegate);
            SEND1(void, b->view, "setAllowsBackForwardNavigationGestures:", BOOL, 1);
            HirselPluginV1 plugin = {b, b->view, browser_call, NULL, browser_dispose};
            b->token = hdarw_register_plugin_v1(window_id, channel, &plugin);
        }
        if (b->token) {
            b->next = browsers;
            browsers = b;
            ok = 1;
        } else browser_dispose(b);
    }
    objc_autoreleasePoolPop(pool);
    return ok;
}

uint32_t hdarh_register(void) {
    return hdarw_register_factory_v1(install_html);
}
