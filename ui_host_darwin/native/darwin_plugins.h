// Included from the initial-thread window archive. Native callbacks only
// enqueue data. Never retain a Hirsel pointer or call back into Hirsel.
#include "hirsel_plugin.h"
#include <stdatomic.h>

#define MAX_PLUGINS 32u
#define MAX_CALLS 32u
#define MAX_FACTORIES 64u

// Hirsel allows exactly one Initial module. Optional foreign archives
// register static code from Any, then delegate construction to this host.
static _Atomic(HirselPluginFactoryV1) factories[MAX_FACTORIES];

uint32_t hdarw_register_factory_v1(HirselPluginFactoryV1 factory) {
    if (!factory) return 0;
    for (uint32_t i = 0; i < MAX_FACTORIES; ++i) {
        HirselPluginFactoryV1 seen = NULL;
        if (atomic_compare_exchange_strong(&factories[i], &seen, factory) || seen == factory)
            return i + 1;
    }
    return 0;
}

typedef struct NativePlugin {
    struct NativePlugin *next;
    HirselPluginV1 api;
    uint64_t token;
    uint32_t channel;
    id container;
    void *frame;
    id scheme;
    HirselPluginURLV1 handle_url;
    uint32_t placement[9];
    uint64_t tab_key;
    BOOL visible;
} NativePlugin;

typedef struct PluginCall {
    struct PluginCall *next;
    NativePlugin *plugin;
    uint64_t ticket;
    uint32_t request;
} PluginCall;

static uint64_t plugin_serial;

static NativePlugin *find_plugin(DarwinWinState *st, uint32_t channel) {
    if (!st || st->closed) return NULL;
    for (NativePlugin *p = st->plugins; p; p = p->next)
        if (p->channel == channel) return p;
    return NULL;
}

static BOOL channel_record(const uint32_t *r, uint32_t channel) {
    return (r[0] == EV_PLATFORM_REPLY || r[0] == EV_PLATFORM_EVENT ||
            r[0] == EV_PLATFORM_FRAME || r[0] == EV_NATIVE_TAB) && r[1] == channel;
}

static BOOL channel_in_use(DarwinWinState *st, uint32_t channel) {
    if (find_plugin(st, channel)) return 1;
    for (uint32_t i = 0; i < st->ring_count; ++i)
        if (channel_record(st->ring + ring_slot(st, i) * EV_WORDS, channel)) return 1;
    return 0;
}

// Keep arbitrary application channels valid, including high numbered ones.
uint32_t hdarw_free_channel(void *win, uint32_t first) {
    DarwinWinState *st = win;
    if (!st || st->closed) return 0;
    uint32_t candidate = first ? first : UINT32_MAX;
    while (channel_in_use(st, candidate)) {
        candidate = candidate == 1 ? UINT32_MAX : candidate - 1;
    }
    return candidate;
}

static Class container_class(void) {
    static Class cls;
    if (cls) return cls;
    cls = objc_allocateClassPair(objc_getClass("NSView"), "hdarw_HirselNativeContainer", 0);
    if (cls) {
        class_addMethod(cls, sel_registerName("isFlipped"), (IMP)view_is_flipped, "B@:");
        objc_registerClassPair(cls);
    }
    return cls;
}

static BOOL on_main_thread(void) {
    return SEND0(BOOL, objc_getClass("NSThread"), "isMainThread");
}

static void remove_plugin(DarwinWinState *st, NativePlugin *p, BOOL deliver);

uint32_t hdarw_install_plugin(void *win, uint32_t handle, uint32_t channel,
                              const uint8_t *options, uint64_t size) {
    DarwinWinState *st = win;
    if (!st || !on_main_thread() || st->closed || !channel || find_plugin(st, channel) ||
        !handle || handle > MAX_FACTORIES || size > HIRSEL_PLUGIN_MAX_BYTES || (size && !options)) return 0;
    HirselPluginFactoryV1 factory = atomic_load(&factories[handle - 1]);
    if (!factory) return 0;
    void *pool = objc_autoreleasePoolPush();
    uint32_t ok = factory(st->window_id, channel, options, size);
    // A factory can fail after registration, e.g. if another live
    // window already owns the requested callback URL scheme.
    NativePlugin *added = find_plugin(st, channel);
    if (!ok && added) remove_plugin(st, added, 0);
    objc_autoreleasePoolPop(pool);
    return ok && added;
}

uint64_t hdarw_register_plugin_v1(uint32_t window_id, uint32_t channel, const HirselPluginV1 *api) {
    if (!on_main_thread() || !channel || !api || (!api->invoke && !api->view)) return 0;
    DarwinWinState *st = for_id(window_id);
    if (!st || channel_in_use(st, channel) || plugin_serial == UINT64_MAX) return 0;
    uint32_t count = 0;
    for (NativePlugin *p = st->plugins; p; p = p->next) ++count;
    if (count >= MAX_PLUGINS) return 0;
    if (api->view && (!instance_of(api->view, "NSView") || SEND0(id, api->view, "superview") ||
                      SEND0(id, api->view, "window"))) return 0;
    NativePlugin *p = calloc(1, sizeof(*p));
    if (!p) return 0;
    void *pool = objc_autoreleasePoolPush();
    if (api->view) {
        id box = SEND0(id, container_class(), "new");
        if (!box) {
            free(p);
            objc_autoreleasePoolPop(pool);
            return 0;
        }
        SEND1(void, box, "setWantsLayer:", BOOL, 1);
        SEND1(void, box, "setClipsToBounds:", BOOL, 1);
        SEND1(void, box, "setHidden:", BOOL, 1);
        SEND1(void, box, "addSubview:", id, api->view);
        SEND1(void, st->view, "addSubview:", id, box);
        p->container = box;
    }
    p->api = *api;
    p->token = ++plugin_serial;
    p->channel = channel;
    p->next = st->plugins;
    st->plugins = p;
    objc_autoreleasePoolPop(pool);
    return p->token;
}

#include "darwin_frames.h"

void *hdarw_plugin_window(uint64_t token) {
    if (!on_main_thread() || !token) return NULL;
    for (DarwinWinState *st = g_windows; st; st = st->next) {
        if (st->closed) continue;
        for (NativePlugin *p = st->plugins; p; p = p->next)
            if (p->token == token) return st->window;
    }
    return NULL;
}

// A single live plugin can claim a custom callback scheme. File and
// standard web URLs always follow the ordinary Launch Services path.
uint32_t hdarw_plugin_url_handler_v1(uint64_t token, const char *scheme, HirselPluginURLV1 handler) {
    if (!on_main_thread() || !token || !scheme || !handler) return 0;
    size_t n = strnlen(scheme, 256);
    if (!n || n >= 256 || !strchr(scheme, '.') || scheme[n - 1] == '.') return 0;
    for (size_t i = 0; i < n; ++i) {
        char c = scheme[i];
        if (c >= 'a' && c <= 'z') continue;
        if (!i || !((c >= '0' && c <= '9') || c == '-' || (c == '.' && scheme[i - 1] != '.'))) return 0;
    }
    NativePlugin *target = NULL;
    id text = ns(scheme);
    if (!text) return 0;
    for (DarwinWinState *st = g_windows; st; st = st->next) {
        if (st->closed) continue;
        for (NativePlugin *p = st->plugins; p; p = p->next) {
            if (SEND1(BOOL, p->scheme, "isEqualToString:", id, text)) return 0;
            if (p->token == token) target = p;
        }
    }
    if (!target || target->scheme) return 0;
    target->scheme = SEND0(id, text, "copy");
    target->handle_url = handler;
    return 1;
}

static BOOL plugin_open_url(id url) {
    id scheme = SEND0(id, SEND0(id, url, "scheme"), "lowercaseString");
    if (!scheme) return 0;
    for (DarwinWinState *st = g_windows; st; st = st->next) {
        if (st->closed) continue;
        for (NativePlugin *p = st->plugins; p; p = p->next) {
            if (p->handle_url && SEND1(BOOL, p->scheme, "isEqualToString:", id, scheme))
                return p->handle_url(p->api.user, url) != 0;
        }
    }
    return 0;
}

static void finish_call(DarwinWinState *st, PluginCall **link, uint32_t status,
                        const uint8_t *data, uint64_t len, BOOL deliver, BOOL cancel) {
    PluginCall *call = *link;
    *link = call->next;
    NativePlugin *p = call->plugin;
    if (deliver && !st->closed) {
        if (len > HIRSEL_PLUGIN_MAX_BYTES ||
            !push_bytes(st, EV_PLATFORM_REPLY, p->channel, call->request, status, data, len))
            push_event(st, EV_PLATFORM_REPLY, p->channel, call->request, HIRSEL_PLUGIN_OVERFLOW, 0);
        if (g_waiting) notify_wake();
    }
    if (cancel && p->api.cancel) p->api.cancel(p->api.user, call->ticket);
    free(call);
}

static void reply_on_main(uint64_t ticket, uint32_t status, const uint8_t *data, uint64_t len) {
    for (DarwinWinState *st = g_windows; st; st = st->next) {
        if (st->closed) continue;
        for (PluginCall **link = &st->plugin_calls; *link; link = &(*link)->next) {
            if ((*link)->ticket != ticket) continue;
            finish_call(st, link, status, data, len, 1, 0);
            return;
        }
    }
}

void hdarw_plugin_reply(uint64_t ticket, uint32_t status, const uint8_t *data, uint64_t len) {
    if (!ticket) return;
    if (on_main_thread()) {
        reply_on_main(ticket, status, data, len);
        return;
    }
    // A worker can race cancellation, disposal or a closed window. The
    // main queue block carries only a ticket and an owned byte snapshot.
    void *pool = objc_autoreleasePoolPush();
    uint8_t *copy = len && data && len <= HIRSEL_PLUGIN_MAX_BYTES ? malloc((size_t)len) : NULL;
    if (len && !copy) { status = HIRSEL_PLUGIN_OVERFLOW; len = 0; }
    if (copy) memcpy(copy, data, (size_t)len);
    void (^done)(void) = ^{
        reply_on_main(ticket, status, copy, len);
        free(copy);
    };
    id queue = SEND0(id, objc_getClass("NSOperationQueue"), "mainQueue");
    SEND1(void, queue, "addOperationWithBlock:", id, (id)done);
    objc_autoreleasePoolPop(pool);
}

uint32_t hdarw_plugin_event(uint64_t token, uint32_t topic, const uint8_t *data, uint64_t len) {
    if (!on_main_thread() || !token || len > HIRSEL_PLUGIN_MAX_BYTES) return 0;
    for (DarwinWinState *st = g_windows; st; st = st->next) {
        for (NativePlugin *p = st->plugins; p; p = p->next) {
            if (p->token != token) continue;
            BOOL ok = push_bytes(st, EV_PLATFORM_EVENT, p->channel, topic, 0, data, len);
            if (ok && g_waiting) notify_wake();
            return ok;
        }
    }
    return 0;
}

uint32_t hdarw_plugin_call(void *win, uint32_t channel, uint32_t request, uint32_t method,
                           const uint8_t *data, uint64_t len) {
    DarwinWinState *st = win;
    NativePlugin *p = find_plugin(st, channel);
    if (!p || !p->api.invoke || len > HIRSEL_PLUGIN_MAX_BYTES || (len && !data) ||
        plugin_serial == UINT64_MAX) return 0;
    uint32_t count = 0;
    for (PluginCall *c = st->plugin_calls; c; c = c->next) {
        if (c->plugin == p && c->request == request) return 0;
        ++count;
    }
    for (uint32_t i = 0; i < st->ring_count; ++i) {
        uint32_t *r = st->ring + ring_slot(st, i) * EV_WORDS;
        if (r[0] != EV_PLATFORM_REPLY) continue;
        if (r[1] == channel && r[2] == request) return 0;
        ++count;
    }
    if (count >= MAX_CALLS) return 0;
    PluginCall *call = calloc(1, sizeof(*call));
    if (!call) return 0;
    call->plugin = p;
    call->request = request;
    call->ticket = ++plugin_serial;
    call->next = st->plugin_calls;
    st->plugin_calls = call;
    void *pool = objc_autoreleasePoolPush();
    p->api.invoke(p->api.user, call->ticket, method, data, len);
    // A synchronous reply may already have released the call.
    objc_autoreleasePoolPop(pool);
    return 1;
}

uint32_t hdarw_plugin_cancel(void *win, uint32_t channel, uint32_t request) {
    DarwinWinState *st = win;
    if (!st || st->closed) return 0;
    for (PluginCall **link = &st->plugin_calls; *link; link = &(*link)->next) {
        if ((*link)->plugin->channel != channel || (*link)->request != request) continue;
        void *pool = objc_autoreleasePoolPush();
        finish_call(st, link, HIRSEL_PLUGIN_CANCELLED, NULL, 0, 1, 1);
        objc_autoreleasePoolPop(pool);
        return 1;
    }
    return 0;
}

// Native children overlay the Metal surface. A flipped clipping container
// preserves the child's full layout size at scroll viewport boundaries.
static NativePlugin *focused_plugin(DarwinWinState *st) {
    if (!st || !st->plugins) return NULL;
    id first = SEND0(id, st->window, "firstResponder");
    if (first == st->view || !instance_of(first, "NSView")) return NULL;
    id field = NULL;
    if (instance_of(first, "NSTextView") && SEND0(BOOL, first, "isFieldEditor"))
        field = SEND0(id, first, "delegate");
    if (!instance_of(field, "NSView")) field = NULL;
    for (NativePlugin *p = st->plugins; p; p = p->next) {
        if (p->visible && (SEND1(BOOL, first, "isDescendantOf:", id, p->container) ||
                           SEND1(BOOL, field, "isDescendantOf:", id, p->container))) return p;
    }
    return NULL;
}

static void sync_native_focus(DarwinWinState *st) {
    BOOL native = focused_plugin(st) != NULL;
    if (native == st->native_focus) return;
    st->native_focus = native;
    if (native) memset(st->pressed_keys, 0, sizeof st->pressed_keys);
    if (SEND0(BOOL, st->window, "isKeyWindow"))
        push_event(st, EV_FOCUS, !native, 0, 0, 0);
}

// A focusable slot opts into the root's Tab loop. Plain slots (including
// WebKit and AVKit) keep their own traversal. Never intercept composition
// or forward a field editor's actual input through the keyboard watcher.
static BOOL plugin_tab(DarwinWinState *st, NativePlugin *p, id ev, uint32_t mods) {
    if (!p->tab_key || (mods & ~MOD_SHIFT) || SEND0(uint16_t, ev, "keyCode") != 48) return 0;
    id responder = SEND0(id, st->window, "firstResponder");
    if (SEND1(BOOL, responder, "respondsToSelector:", SEL, sel_registerName("hasMarkedText")) &&
        SEND0(BOOL, responder, "hasMarkedText")) return 0;
    uint32_t channel = p->channel;
    uint64_t key = p->tab_key;
    if (!SEND1(BOOL, st->window, "makeFirstResponder:", id, st->view)) return 0;
    sync_native_focus(st);
    push_event(st, EV_NATIVE_TAB, channel, (mods & MOD_SHIFT) != 0, (uint32_t)key, (uint32_t)(key >> 32));
    return 1;
}

static BOOL native_hit(DarwinWinState *st, CGPoint point) {
    for (NativePlugin *p = st->plugins; p; p = p->next) {
        if (!p->visible) continue;
        CGRect r = SEND0(CGRect, p->container, "frame");
        if (point.x >= r.origin.x && point.x < r.origin.x + r.size.width &&
            point.y >= r.origin.y && point.y < r.origin.y + r.size.height) return 1;
    }
    return 0;
}

static void native_cursor(DarwinWinState *st, BOOL active) {
    if (st->native_cursor == active) return;
    st->native_cursor = active;
    SEND0(void, st->window, active ? "enableCursorRects" : "disableCursorRects");
    if (active) SEND0(void, st->window, "resetCursorRects");
}

extern id NSAccessibilityUnignoredChildrenForOnlyChild(id child);

static void plugin_accessibility(DarwinWinState *st) {
    id children = NULL;
    for (NativePlugin *p = st->plugins; p; p = p->next) {
        if (!p->visible) continue;
        if (!children) {
            children = SEND0(id, objc_getClass("NSMutableArray"), "array");
            if (st->a11y_roots) SEND1(void, children, "addObjectsFromArray:", id, st->a11y_roots);
        }
        id native = NSAccessibilityUnignoredChildrenForOnlyChild(p->api.view);
        if (native) SEND1(void, children, "addObjectsFromArray:", id, native);
    }
    SEND1(void, st->view, "setAccessibilityChildren:", id, children ? children : st->a11y_roots);
}

static void remove_plugin(DarwinWinState *st, NativePlugin *p, BOOL deliver) {
    if (deliver && focused_plugin(st) == p)
        SEND1(BOOL, st->window, "makeFirstResponder:", id, st->view);
    NativePlugin **link = &st->plugins;
    while (*link && *link != p) link = &(*link)->next;
    if (!*link) return;
    *link = p->next;
    PluginCall **at = &st->plugin_calls;
    while (*at) {
        if ((*at)->plugin == p) finish_call(st, at, HIRSEL_PLUGIN_CANCELLED, NULL, 0, deliver, 1);
        else at = &(*at)->next;
    }
    if (p->container) {
        SEND0(void, p->container, "removeFromSuperview");
        if (deliver) {
            native_cursor(st, 0);
            sync_native_focus(st);
            plugin_accessibility(st);
        }
    }
    if (p->api.dispose) p->api.dispose(p->api.user);
    hdarg_unmap_frame(st->metal_layer, p->channel);
    SEND0(void, p->scheme, "release");
    if (p->frame) CVBufferRelease(p->frame);
    SEND0(void, p->container, "release");
    free(p);
}

uint32_t hdarw_plugin_remove(void *win, uint32_t channel) {
    NativePlugin *p = find_plugin(win, channel);
    if (!p) return 0;
    void *pool = objc_autoreleasePoolPush();
    remove_plugin(win, p, 1);
    objc_autoreleasePoolPop(pool);
    return 1;
}

// A declarative view has no reply recipient once it leaves the tree.
// Retire queued work without touching a panel grant or any other channel.
void hdarw_surface_retire(void *win, uint32_t channel) {
    DarwinWinState *st = win;
    if (!st || !channel || st->closed) return;
    hdarw_plugin_remove(win, channel);
    uint32_t keep = 0;
    for (uint32_t i = 0; i < st->ring_count; ++i) {
        uint32_t from = ring_slot(st, i);
        const uint32_t *record = st->ring + from * EV_WORDS;
        if (channel_record(record, channel)) {
            st->queued_bytes -= st->queued[from].len;
            free_payload(&st->queued[from]);
            continue;
        }
        uint32_t to = ring_slot(st, keep++);
        if (to == from) continue;
        memcpy(st->ring + to * EV_WORDS, record, EV_WORDS * sizeof(uint32_t));
        st->queued[to] = st->queued[from];
        st->queued[from] = (Payload){0};
    }
    st->ring_count = keep;
}
uint32_t hdarw_plugin_view(void *win, uint32_t channel, const uint32_t *words, uint64_t count) {
    DarwinWinState *st = win;
    NativePlugin *p = find_plugin(st, channel);
    if (!p || !p->container) return 0;
    if (!count) return 1; // probe for binding
    if (!words || (count != 9 && count != 11 && !(count == 1 && words[0] == 0))) return 0;
    BOOL show = count >= 9;
    p->tab_key = count == 11 ? ((uint64_t)words[10] << 32) | words[9] : 0;
    if (show == p->visible && (!show || !memcmp(words, p->placement, sizeof(p->placement)))) return 1;
    void *pool = objc_autoreleasePoolPush();
    BOOL valid = 1;
    if (show) {
        float v[9];
        memcpy(v, words, sizeof(v));
        for (int i = 0; i < 9; ++i)
            if (!__builtin_isfinite(v[i]) || v[i] < -1e7f || v[i] > 1e7f) valid = 0;
        if (v[2] <= 0 || v[3] <= 0 || v[2] > MAX_SURFACE || v[3] > MAX_SURFACE ||
            v[6] <= 0 || v[7] <= 0 || v[8] <= 0 || v[8] > 1) valid = 0;
        if (valid) {
            CGRect frame = {{v[0] - v[4], v[1] - v[5]}, {v[2], v[3]}};
            CGRect clip = {{v[4], v[5]}, {v[6], v[7]}};
            SEND1(void, p->container, "setFrame:", CGRect, clip);
            SEND1(void, p->api.view, "setFrame:", CGRect, frame);
            SEND1(void, p->container, "setAlphaValue:", CGFloat, v[8]);
            memcpy(p->placement, words, sizeof(p->placement));
        } else show = 0;
    }
    if (show != p->visible) {
        if (!show && focused_plugin(st) == p)
            SEND1(BOOL, st->window, "makeFirstResponder:", id, st->view);
        p->visible = show;
        SEND1(void, p->container, "setHidden:", BOOL, !show);
        if (!show) native_cursor(st, 0);
        sync_native_focus(st);
        plugin_accessibility(st);
    }
    objc_autoreleasePoolPop(pool);
    return valid;
}

uint32_t hdarw_plugin_focus(void *win, uint32_t channel) {
    DarwinWinState *st = win;
    if (!st || st->closed || st->sheet) return 0;
    NativePlugin *p = find_plugin(st, channel);
    if (channel && (!p || !p->visible)) return 0;
    void *pool = objc_autoreleasePoolPush();
    BOOL enabled = !p || !instance_of(p->api.view, "NSControl") || SEND0(BOOL, p->api.view, "isEnabled");
    BOOL ok = enabled && SEND1(BOOL, st->window, "makeFirstResponder:", id, p ? p->api.view : st->view);
    sync_native_focus(st);
    if (ok && p) ok = focused_plugin(st) == p;
    objc_autoreleasePoolPop(pool);
    return ok;
}

uint32_t hdarw_focused_plugin(void *win) {
    DarwinWinState *st = win;
    if (!st || st->closed || st->sheet) return 0;
    void *pool = objc_autoreleasePoolPush();
    NativePlugin *p = focused_plugin(st);
    uint32_t channel = p ? p->channel : 0;
    objc_autoreleasePoolPop(pool);
    return channel;
}
