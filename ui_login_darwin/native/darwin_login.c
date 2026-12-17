// Browser-based authorization via ASWebAuthenticationSession. The OS
// selects the browser. No password, embedded web view or token exchange.
#include <stdlib.h>
#include <string.h>
#include "hdarl_abi.h"
#include "login_bridge.h"

HIRSEL_ABI_TEXT

typedef struct {
    uint64_t token, ticket;
    id session;
} Login;

static Login *active;

static id anchor(id self, SEL sel, id session) {
    (void)self; (void)sel;
    return active && active->session == session ? hdarw_plugin_window(active->token) : NULL;
}

static id presentation_provider(void) {
    static id provider;
    if (provider) return provider;
    Class cls = objc_allocateClassPair(objc_getClass("NSObject"), "hdarl_HirselLoginAnchor", 0);
    if (!cls) return NULL;
    void *protocol = objc_getProtocol("ASWebAuthenticationPresentationContextProviding");
    if (protocol) class_addProtocol(cls, protocol);
    class_addMethod(cls, sel_registerName("presentationAnchorForWebAuthenticationSession:"), (IMP)anchor, "@@:@");
    objc_registerClassPair(cls);
    provider = SEND0(id, cls, "new");
    return provider;
}

static void reset(Login *login, BOOL cancel) {
    if (active == login) active = NULL;
    id session = login->session;
    login->session = NULL;
    login->ticket = 0;
    if (cancel) SEND0(void, session, "cancel");
    SEND0(void, session, "release");
}

static void cancel_login(void *user, uint64_t ticket) {
    Login *login = user;
    if (active == login && login->ticket == ticket) reset(login, 1);
}

static void dispose_login(void *user) {
    reset(user, 1);
    free(user);
}

static id strict_url(id text) {
    return SEND2(id, objc_getClass("NSURL"), "URLWithString:encodingInvalidCharacters:", id, text, BOOL, 0);
}

static id redirect_callback(id url) {
    id scheme = SEND0(id, url, "scheme");
    id path = SEND0(id, url, "path");
    if (!scheme || !SEND0(uint64_t, path, "length") || SEND0(id, url, "query") || SEND0(id, url, "fragment") ||
        SEND0(id, url, "user") || SEND0(id, url, "password") || SEND0(id, url, "port")) return NULL;
    Class cls = objc_getClass("ASWebAuthenticationSessionCallback");
    if (web_url(url, 0))
        return SEND2(id, cls, "callbackWithHTTPSHost:path:", id, SEND0(id, url, "host"), id, path);
    if (!SEND1(BOOL, scheme, "containsString:", id, ns("."))) return NULL;
    return SEND1(id, cls, "callbackWithCustomScheme:", id, scheme);
}

static void login_bridge_on_authorize(void *user, uint64_t ticket, login_bridge_authorize_args input) {
    Login *login = user;
    if (active) { hdarw_plugin_reply(ticket, 2, NULL, 0); return; }
    id address = strict_url(input.address);
    id redirect = strict_url(input.redirect_uri);
    id callback = redirect_callback(redirect);
    if (!callback || !web_url(address, 0) ||
        SEND0(id, address, "fragment") || !SEND0(id, address, "query")) {
        hdarw_plugin_reply(ticket, 1, NULL, 0);
        return;
    }
    id provider = presentation_provider();
    if (!provider || !hdarw_plugin_window(login->token)) { hdarw_plugin_reply(ticket, 3, NULL, 0); return; }
    void (^done)(id, id) = ^(id url, id error) {
        void *pool = objc_autoreleasePoolPush();
        // Keep only an owned response and a ticket while crossing queues.
        id response = !error && url ? SEND0(id, url, "absoluteString") : NULL;
        uint64_t len = SEND1(uint64_t, response, "lengthOfBytesUsingEncoding:", uint64_t, 4);
        uint32_t code = error && SEND0(int64_t, error, "code") == 1 ? HIRSEL_PLUGIN_CANCELLED :
                        (len && len <= 16384) ? 0 : 3;
        id held = code ? NULL : SEND0(id, response, "retain");
        void (^publish)(void) = ^{
            if (active && active->ticket == ticket) {
                reset(active, 0);
                if (code) hdarw_plugin_reply(ticket, code, NULL, 0);
                else login_bridge_reply_authorize(ticket, (login_bridge_authorize_result){held});
            }
            SEND0(void, held, "release");
        };
        SEND1(void, SEND0(id, objc_getClass("NSOperationQueue"), "mainQueue"), "addOperationWithBlock:", id, (id)publish);
        objc_autoreleasePoolPop(pool);
    };
    id session = SEND3(id, SEND0(id, objc_getClass("ASWebAuthenticationSession"), "alloc"),
                       "initWithURL:callback:completionHandler:", id, address, id, callback, id, (id)done);
    active = login;
    login->ticket = ticket;
    login->session = session;
    SEND1(void, session, "setPresentationContextProvider:", id, provider);
    SEND1(void, session, "setPrefersEphemeralWebBrowserSession:", BOOL, input.ephemeral);
    if (!SEND0(BOOL, session, "start")) {
        reset(login, 0);
        hdarw_plugin_reply(ticket, 3, NULL, 0);
    }
}

static uint32_t install_login(uint32_t window_id, uint32_t channel, const uint8_t *options, uint64_t size) {
    (void)options;
    if (size || !objc_getClass("ASWebAuthenticationSessionCallback") || !objc_getClass("ASWebAuthenticationSession")) return 0;
    Login *login = calloc(1, sizeof(*login));
    if (!login) return 0;
    HirselPluginV1 plugin = {login, NULL, login_bridge_invoke, cancel_login, dispose_login};
    login->token = hdarw_register_plugin_v1(window_id, channel, &plugin);
    if (login->token) return 1;
    free(login);
    return 0;
}

uint32_t hdarl_register(void) {
    return hdarw_register_factory_v1(install_login);
}
