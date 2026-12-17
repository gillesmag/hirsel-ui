// LAContext is never exposed to the Hirsel side. An outstanding dialog
// belongs to a single channel. Even a late system success after cancel
// must match its original ticket before it can enter the event pump.
#include <stdlib.h>
#include <string.h>
#include "hdara_abi.h"
#include "darwin_services.h"

HIRSEL_ABI_TEXT

typedef struct {
    id context;
    uint64_t ticket;
} Auth;

static Auth *active;

static Class auth_class(void) {
    return foundation_class("LAContext");
}

static uint32_t error_code(id error) {
    int64_t code = SEND0(int64_t, error, "code");
    id domain = SEND0(id, error, "domain");
    if (code >= 0 || code < -1004 || !SEND1(BOOL, domain, "isEqualToString:", id, ns("com.apple.LocalAuthentication")))
        return 1;
    return (uint32_t)(-code);
}

static void reset(Auth *auth) {
    active = NULL;
    auth->ticket = 0;
    SEND0(void, auth->context, "invalidate");
    SEND0(void, auth->context, "release");
    auth->context = NULL;
}

static void auth_cancel(void *user, uint64_t ticket) {
    Auth *auth = user;
    if (active == auth && auth->ticket == ticket) reset(auth);
}

static void auth_dispose(void *user) {
    if (active == user) reset(user);
    free(user);
}

static void authenticate(void *user, uint64_t ticket, uint32_t method, const uint8_t *data, uint64_t len) {
    const DarwinServicesV1 *host = window_services();
    if (method < 1 || method > 4) { host->reply(ticket, HIRSEL_PLUGIN_UNSUPPORTED, NULL, 0); return; }
    if (active) { host->reply(ticket, 2001, NULL, 0); return; }
    id reason = len && len <= 4096 && !memchr(data, 0, len) ? make_nsstring(data, len) : NULL;
    id spaces = SEND0(id, objc_getClass("NSCharacterSet"), "whitespaceAndNewlineCharacterSet");
    id clean = SEND1(id, reason, "stringByTrimmingCharactersInSet:", id, spaces);
    SEND0(void, reason, "autorelease");
    if (!SEND0(uint64_t, clean, "length")) { host->reply(ticket, 2002, NULL, 0); return; }

    id context = SEND0(id, auth_class(), "new");
    id error = NULL;
    if (!SEND2(BOOL, context, "canEvaluatePolicy:error:", int64_t, method, id *, &error)) {
        host->reply(ticket, context ? error_code(error) : 6, NULL, 0);
        SEND0(void, context, "release");
        return;
    }
    Auth *auth = user;
    active = auth;
    auth->context = context;
    auth->ticket = ticket;
    void (^reply)(BOOL, id) = ^(BOOL success, id failure) {
        void *pool = objc_autoreleasePoolPush();
        uint32_t status = success && !failure ? 0 : error_code(failure);
        // LAContext may reply on a private queue. Never capture Auth or
        // access the registry here. Revalidate on the initial thread.
        void (^done)(void) = ^{
            if (!active || active->ticket != ticket) return;
            reset(active);
            uint8_t ok = 1;
            host->reply(ticket, status, status ? NULL : &ok, status ? 0 : 1);
        };
        SEND1(void, SEND0(id, objc_getClass("NSOperationQueue"), "mainQueue"), "addOperationWithBlock:", id, (id)done);
        objc_autoreleasePoolPop(pool);
    };
    SEND3(void, context, "evaluatePolicy:localizedReason:reply:", int64_t, method, id, clean, id, (id)reply);
}

uint32_t hdara_capabilities(void) {
    void *pool = objc_autoreleasePoolPush();
    Class cls = auth_class();
    uint32_t bits = 0;
    for (int64_t policy = 1; cls && policy <= 4; ++policy) {
        id context = SEND0(id, cls, "new");
        if (SEND2(BOOL, context, "canEvaluatePolicy:error:", int64_t, policy, id *, NULL))
            bits |= 1u << (policy - 1);
        if (policy == 1) bits |= (uint32_t)SEND0(int64_t, context, "biometryType") << 8;
        SEND0(void, context, "release");
    }
    objc_autoreleasePoolPop(pool);
    return bits;
}

static uint32_t install_auth(uint32_t window_id, uint32_t channel, const uint8_t *options, uint64_t size) {
    (void)options;
    if (size) return 0;
    void *pool = objc_autoreleasePoolPush();
    Auth *auth = auth_class() ? calloc(1, sizeof(*auth)) : NULL;
    HirselPluginV1 plugin = {auth, NULL, authenticate, auth_cancel, auth_dispose};
    BOOL ok = auth && window_services()->register_plugin(window_id, channel, &plugin);
    if (!ok) free(auth);
    objc_autoreleasePoolPop(pool);
    return ok;
}

uint32_t hdara_register(void) {
    const DarwinServicesV1 *host = window_services();
    return host ? host->register_factory(install_auth) : 0;
}
