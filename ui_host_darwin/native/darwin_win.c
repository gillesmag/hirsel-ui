// Single-TU macOS AppKit + CADisplayLink + CALayer sublayers window pump (`thread: Initial`).
// Strictly FFI-3 compliant for aarch64-apple-darwin:
// - Pure C + objc_msgSend + objc_allocateClassPair under `hdarw_` prefix (zero __objc_classlist!).
// - Compiled with `-fno-objc-msgsend-selector-stubs -fno-autolink` (no selector stubs, no LC_LINKER_OPTION).
// - Explicit objc_autoreleasePoolPush / objc_autoreleasePoolPop on every entry.
// - Uses [NSView displayLinkWithTarget:selector:] (macOS 14+ CADisplayLink) instead of CVDisplayLink.
// - Imports FFI-3 listed symbols of AppKit, CoreFoundation, CoreGraphics, CoreVideo and objc. Every
//   other class is looked up at run time with objc_getClass.

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

#include "hdarw_abi.h"

HIRSEL_ABI_TEXT

// ============================================================================
// Frozen Apple Objective-C / CoreFoundation / CoreGraphics C ABI declarations
// ============================================================================

#include "darwin_objc.h"
#include "darwin_symbols.h"

// AppKit / CoreFoundation / CoreGraphics direct symbol refs. Every one is on the toolchain's
// FFI-3 system library list for aarch64-apple-darwin; anything else is refused at admission.
extern id NSApp;
extern void NSAccessibilityPostNotification(id element, id notification);
extern const void *NSDefaultRunLoopMode;
extern const void *NSRunLoopCommonModes;
extern const void *NSWindowWillCloseNotification;
extern const void *NSWindowDidResizeNotification;
extern const void *NSWindowDidEnterFullScreenNotification;
extern const void *NSWindowDidExitFullScreenNotification;
extern const void *kCGColorSpaceSRGB;
extern void *CGColorSpaceCreateWithName(const void *name);
extern void CGColorSpaceRelease(void *cs);

enum {
    EV_POINTER_MOVE  = 1,
    EV_POINTER_DOWN  = 2,
    EV_POINTER_UP    = 3,
    EV_POINTER_WHEEL = 4,
    EV_POINTER_LEAVE = 5,
    EV_KEY_DOWN      = 6,
    EV_KEY_UP        = 7,
    EV_RESIZE        = 8,
    EV_SCALE         = 9,
    EV_FRAME_TICK    = 10,
    EV_CLOSE_REQ     = 11,
    EV_FOCUS         = 12,
    EV_IME_PREEDIT   = 13,
    EV_IME_COMMIT    = 14,
    EV_WINDOW_STATE  = 15,
    EV_NOTIFY_CLICK  = 16,
    EV_NOTIFY_PERMISSION = 17, // a0: ui_core.notify permission code
    EV_WINDOW_CHANGED = 18, // position, display, occlusion, visibility or miniaturization
    EV_APP_STATE     = 19, // active, hidden, reopened
    EV_SETTINGS      = 20, // appearance, accessibility, locale or displays
    EV_MENU          = 21, // application-defined action
    EV_DIALOG        = 22, // request, outcome, button index; file paths in payload
    EV_DROP          = 23, // x, y, kind; file paths or text in payload
    EV_OPEN          = 24, // files, deep links or a Spotlight result
    EV_DRAG          = 25, // position and pasteboard types, or drag exit
    EV_CLIPBOARD_CHANGED = 26, // low and high halves of changeCount
    EV_DRAG_FINISHED = 27, // whether the outgoing drag was copied
    EV_GESTURE = 28, // x, y, delta x, delta y, flags
    EV_PHYSICAL_KEY = 29, // phase, scan code, modifiers
    EV_MODIFIERS = 30, // modifiers when not observing physical keys
    EV_PLATFORM_REPLY = 31, // channel, request, status, binary payload
    EV_PLATFORM_EVENT = 32, // channel, topic, binary payload
    EV_PLATFORM_FRAME = 33, // channel, pixel width and height
    EV_ACCESSIBILITY_STEP = 34, // node, increment/decrement, tree version low/high
    EV_ACCESSIBILITY_EDIT = 35, // node, text action, tree version low/high
    EV_NATIVE_TAB = 36, // channel, reverse, layout key low/high
};

// EV_WINDOW_STATE a0 bits (ui_core.window).
#define WIN_MAXIMIZED       1u
#define WIN_FULLSCREEN      2u
#define WIN_SYSTEM_TITLEBAR 4u

// hdarw_window_command commands (ui_core.window).
enum {
    CMD_MINIMIZE = 1,
    CMD_TOGGLE_MAXIMIZE = 2,
    CMD_ENTER_FULLSCREEN = 3,
    CMD_EXIT_FULLSCREEN = 4,
    CMD_BEGIN_MOVE = 5,
    CMD_WINDOW_MENU = 6,
    CMD_INTEGRATED_TITLEBAR_ON = 7,
    CMD_INTEGRATED_TITLEBAR_OFF = 8,
    CMD_TITLEBAR_DOUBLE_CLICK = 9,
    CMD_COMPACT_TITLEBAR = 10,
};

// ui_core.root modifier bits.
#define MOD_SHIFT 1u
#define MOD_CTRL  2u
#define MOD_ALT   4u
#define MOD_META  8u

// NSEventModifierFlags.
#define NS_SHIFT   (1ull << 17)
#define NS_CONTROL (1ull << 18)
#define NS_OPTION  (1ull << 19)
#define NS_COMMAND (1ull << 20)

// NSWindowStyleMask.
#define NS_STYLE_FULLSCREEN        (1ull << 14)
#define NS_STYLE_FULL_SIZE_CONTENT (1ull << 15)

typedef struct { uint64_t location; uint64_t length; } NSRange;

// ui_core.a11y.pack_wire: A11Y_NODE_WORDS words per node.
#define A11Y_WORDS 20u
#define A11Y_MAX 1024u
#define A11Y_NONE 0xffffffffu
#define A11Y_TOP 0xfffffffeu // stack marker: children attach directly to the view
#define NS_NOT_FOUND 0x7fffffffffffffffull

#define RING_CAP 256u
#define EV_WORDS 8u
#define MAX_SUBLAYERS 32u
#define MAX_SURFACE 16384u // maximum Metal 2D texture dimension, in pixels

// A payload belongs to its record, including on overflow. A poll moves ownership
// to the delivered batch so that processing another window cannot disturb it.
#include "darwin_selection.h"
typedef struct { uint8_t *bytes; uint32_t len; uint32_t kind; Selection *selection; } Payload;
#define PAYLOAD_LIMIT (64u * 1024u * 1024u)

// AppKit can match a shifted Command key to the unshifted item when
// the event contains a lowercase letter, or miss the shifted item when
// it contains an uppercase one. Keep the explicit modifiers from the wire.
// Items are borrowed from the window's current menu bar.
typedef struct {
    id close;
    id command[2][26]; // [requires Shift][lowercase letter - 'a']
} MenuKeys;

typedef struct DarwinWinState {
    struct DarwinWinState *next;
    uint32_t window_id;
    id window;
    id view;
    id metal_layer;
    id display_link;
    id sublayers[MAX_SUBLAYERS];
    uint32_t sublayer_count;
    uint64_t event_us;

    uint32_t width;
    uint32_t height;
    float scale;
    BOOL closed;
    BOOL prevent_close;
    BOOL trackpad_gestures;
    uint8_t gesture_owner[3]; // scroll, pinch, rotation
    BOOL watch_keyboard;
    uint32_t pressed_keys[128]; // scan code to logical key for held keys
    struct NativePlugin *plugins;
    struct PluginCall *plugin_calls;
    BOOL native_focus;
    BOOL native_cursor;
    uint32_t drop_types;
    id clipboard_data;
    BOOL watch_clipboard;
    uint64_t clipboard_count;
    id custom_menu;
    MenuKeys menu_keys;
    id dock_menu;
    id status_item;
    id popup;
    CGPoint popup_at;
    id sheet;
    uint32_t sheet_id;
    uint64_t sheet_generation;
    uint32_t sheet_child;
    uint32_t sheet_parent;
    BOOL ending_sheet;
    BOOL sync_present; // the Metal layer presents with the Core Animation transaction (live resize)
    BOOL low_latency;  // requested for this window outside live resize
    BOOL resized_since_tick;
    BOOL ticks_paused;
    uint32_t nominal_us, interval_us;
    uint64_t sampled_us;
    BOOL sample_pending;

    // Pointer: whether it is over the view, which buttons the app saw go down (bit per
    // ui_core button), and the press a window drag starts from.
    BOOL pointer_inside;
    BOOL control_click;
    uint32_t cursor_kind;
    uint32_t buttons_down;
    id last_down_event;
    BOOL pending_drag;
    id drag_event;     // primary mouseDragged: following this window's press
    id drag_session;   // an outgoing AppKit drag, independent of window moves

    // Title bar drawn by the app in a full-size content view, and the window state last sent
    // as EV_WINDOW_STATE.
    BOOL integrated_titlebar;
    BOOL compact_titlebar;
    // AppKit's own title bar already zoomed or miniaturized the window on the last press.
    BOOL titlebar_acted;
    BOOL state_sent;
    uint32_t sent_state;
    float sent_leading;
    float sent_height;

    // Text input (NSTextInputClient): active while a text field has focus.
    BOOL ime_active;
    BOOL ime_marked;   // a composition (preedit) is in progress
    BOOL ime_consumed; // the key event being handled produced text or changed the composition
    id ime_text;
    NSRange ime_selection;
    id marked_text;
    NSRange marked_selection;

    // Accessibility (hdarw_sync_a11y): one NSAccessibilityElement per ui_core.a11y node, kept
    // across syncs by node id so assistive clients see stable elements.
    id a11y_elems[A11Y_MAX];
    uint32_t a11y_ids[A11Y_MAX];
    uint32_t a11y_actions[A11Y_MAX];
    uint64_t a11y_version;
    CGRect a11y_rects[A11Y_MAX]; // node bounds in view points, for frames and for presses
    uint32_t a11y_count;
    id a11y_focused;
    id a11y_roots;
    uint32_t a11y_focused_id;
    CGRect ime_rect;

    uint32_t ring[RING_CAP * EV_WORDS];
    Payload queued[RING_CAP];
    Payload delivered[RING_CAP];
    uint32_t delivered_count;
    uint32_t ring_head;
    uint32_t ring_count;
    uint32_t queued_bytes;
} DarwinWinState;

// AppKit has a single event queue but every native view, event ring, sheet
// and drawing surface belongs to exactly one window. Initial thread only.
static DarwinWinState *g_windows;
static DarwinWinState *g_retired;
static uint32_t g_next_id;
static Class g_view_cls = NULL;

static DarwinWinState *for_view(id view) {
    for (DarwinWinState *st = g_windows; st; st = st->next)
        if (st->view == view && !st->closed) return st;
    return NULL;
}

static DarwinWinState *for_window(id window) {
    for (DarwinWinState *st = g_windows; st; st = st->next)
        if (st->window == window && !st->closed) return st;
    return NULL;
}

static DarwinWinState *for_id(uint32_t window_id) {
    for (DarwinWinState *st = g_windows; st; st = st->next)
        if (st->window_id == window_id && !st->closed) return st;
    return NULL;
}

static DarwinWinState *front_window(void) {
    DarwinWinState *st = for_window(MSG0(id, NSApp, sel_registerName("keyWindow")));
    if (!st) st = for_window(MSG0(id, NSApp, sel_registerName("mainWindow")));
    if (st) return st;
    for (st = g_windows; st && st->closed; st = st->next) {}
    return st;
}

// ============================================================================
// Event fiber
// ============================================================================
// AppKit handles a live resize, a window drag and menu tracking inside -[NSApp sendEvent:],
// in a nested run loop that returns only when the mouse is released. No callback may enter
// Hirsel (FFI-1), so a pump that called sendEvent on its own stack could not hand control
// back to the app until then, and nothing would repaint during the resize.
//
// The pump therefore runs AppKit on a second stack of the same (initial) thread. While
// sendEvent is inside such a nested loop, every display-link tick switches back to
// hdarw_poll_events, which returns the pending events to Hirsel; the next poll switches
// into the nested loop again where it left off.

#define FIBER_STACK_BYTES (4u << 20)
#define FIBER_FRAME_WORDS 22u // x19..x30, d8..d15, padded to 176 bytes

static void notify_wake(void);

// Defined by the GPU archive (darwin_gpu.c): the frame it rendered while the layer presents
// with the transaction, retained, or NULL.
extern void *hdarg_take_pending_drawable(void *layer);

// Presents that frame on this (the initial) thread, inside the transaction AppKit is building.
static void present_pending(DarwinWinState *st) {
    if (st->closed) return;
    id drawable = (id)hdarg_take_pending_drawable(st->metal_layer);
    if (!drawable) return;
    MSG0(void, drawable, sel_registerName("present"));
    MSG0(void, drawable, sel_registerName("release"));
}

static void *g_fiber_stack = NULL;
static void *g_fiber_sp = NULL;
static void *g_main_sp = NULL;
static int g_on_fiber = 0;       // the fiber's stack is the running one
static int g_dispatching = 0;    // depth of sendEvent calls in progress on the fiber
static int g_waiting = 0;        // the fiber is inside nextEventMatchingMask:, waiting for an event
static uint32_t g_poll_timeout_ms = 0;

// Saves the callee-saved registers on the current stack, stores its sp in *save_sp, then
// loads the registers saved at load_sp and returns on that stack.
__attribute__((naked, noinline)) static void ctx_switch(void **save_sp, void *load_sp) {
    __asm__(
        "sub sp, sp, #176\n"
        "stp x19, x20, [sp, #0]\n"
        "stp x21, x22, [sp, #16]\n"
        "stp x23, x24, [sp, #32]\n"
        "stp x25, x26, [sp, #48]\n"
        "stp x27, x28, [sp, #64]\n"
        "stp x29, x30, [sp, #80]\n"
        "stp d8, d9, [sp, #96]\n"
        "stp d10, d11, [sp, #112]\n"
        "stp d12, d13, [sp, #128]\n"
        "stp d14, d15, [sp, #144]\n"
        "mov x9, sp\n"
        "str x9, [x0]\n"
        "mov sp, x1\n"
        "ldp x19, x20, [sp, #0]\n"
        "ldp x21, x22, [sp, #16]\n"
        "ldp x23, x24, [sp, #32]\n"
        "ldp x25, x26, [sp, #48]\n"
        "ldp x27, x28, [sp, #64]\n"
        "ldp x29, x30, [sp, #80]\n"
        "ldp d8, d9, [sp, #96]\n"
        "ldp d10, d11, [sp, #112]\n"
        "ldp d12, d13, [sp, #128]\n"
        "ldp d14, d15, [sp, #144]\n"
        "add sp, sp, #176\n"
        "ret\n");
}

static void pump_once(void);

// Fiber side: hand control back to hdarw_poll_events until the next poll.
static void fiber_yield(void) {
    g_on_fiber = 0;
    ctx_switch(&g_fiber_sp, g_main_sp);
}

static void fiber_main(void) {
    for (;;) {
        pump_once();
        // A window can be dropped while AppKit's stack is suspended. Once
        // the pass returns there are no frames referring to its C state.
        while (g_retired) {
            DarwinWinState *st = g_retired;
            g_retired = st->next;
            free(st);
        }
        fiber_yield();
    }
}

// Main side: run the fiber until it yields. Returns 0 if there is no fiber to run.
static int fiber_resume(void) {
    if (!g_fiber_stack) {
        void *stack = mmap(NULL, FIBER_STACK_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (stack == MAP_FAILED) return 0;
        uint64_t *sp = (uint64_t *)((uintptr_t)stack + FIBER_STACK_BYTES) - FIBER_FRAME_WORDS;
        memset(sp, 0, FIBER_FRAME_WORDS * sizeof(uint64_t));
        sp[11] = (uint64_t)(uintptr_t)fiber_main; // the x30 slot: the first switch returns into it
        g_fiber_stack = stack;
        g_fiber_sp = sp;
    }
    g_on_fiber = 1;
    ctx_switch(&g_main_sp, g_fiber_sp);
    return 1;
}

static inline uint32_t f32_bits(float v) {
    uint32_t b = 0;
    memcpy(&b, &v, sizeof(b));
    return b;
}

static void free_payload(Payload *p) {
    free_selection(p->selection);
    free(p->bytes);
    *p = (Payload){0};
}

static uint32_t ring_slot(DarwinWinState *st, uint32_t i) {
    return (st->ring_head + i) % RING_CAP;
}

static BOOL motion(uint32_t kind) {
    return kind == EV_FRAME_TICK || kind == EV_POINTER_MOVE || kind == EV_DRAG;
}

// Each of these carries a complete snapshot or asks the app to query one.
// The final resize/scale must survive even if this window was slow to drain.
static BOOL snapshot(uint32_t kind) {
    return kind == EV_WINDOW_CHANGED || kind == EV_SETTINGS || kind == EV_RESIZE ||
           kind == EV_SCALE || kind == EV_WINDOW_STATE || kind == EV_CLIPBOARD_CHANGED;
}

static BOOL push_record(DarwinWinState *st, uint32_t kind, uint32_t a0, uint32_t a1,
                        uint32_t a2, uint32_t a3, Payload payload) {
    if (!st || st->closed) { free_payload(&payload); return 0; }
    if (st->ring_count && (snapshot(kind) || kind == EV_FRAME_TICK || kind == EV_DRAG)) {
        uint32_t tail = ring_slot(st, st->ring_count - 1);
        if (st->ring[tail * EV_WORDS] == kind) --st->ring_count;
    }
    if (st->ring_count >= RING_CAP) {
        // A window can be idle while another one pumps. Walk backwards
        // so the last snapshot of each type survives. Even a ring full of
        // alternating resize and window changes must keep every reply.
        // Calls and sheets each reserve at most 32 outstanding replies.
        uint32_t i = RING_CAP, oldest = RING_CAP;
        uint64_t seen = 0;
        if (snapshot(kind) || kind == EV_CLOSE_REQ) seen |= UINT64_C(1) << kind;
        for (uint32_t j = RING_CAP; j-- > 0;) {
            uint32_t old = st->ring[ring_slot(st, j) * EV_WORDS];
            if (snapshot(old) || old == EV_CLOSE_REQ) {
                uint64_t bit = UINT64_C(1) << old;
                if (seen & bit) i = j;
                seen |= bit;
            } else if (motion(old)) i = j;
            else if (old != EV_DIALOG && old != EV_PLATFORM_REPLY) oldest = j;
        }
        if (i == RING_CAP && !motion(kind)) i = oldest;
        if (i == RING_CAP) { free_payload(&payload); return 0; }
        st->queued_bytes -= st->queued[ring_slot(st, i)].len;
        free_payload(&st->queued[ring_slot(st, i)]);
        for (; i > 0; --i) {
            uint32_t to = ring_slot(st, i), from = ring_slot(st, i - 1);
            memcpy(st->ring + to * EV_WORDS, st->ring + from * EV_WORDS, EV_WORDS * sizeof(uint32_t));
            st->queued[to] = st->queued[from];
        }
        st->queued[st->ring_head] = (Payload){0};
        st->ring_head = ring_slot(st, 1);
        --st->ring_count;
    }
    uint32_t slot = ring_slot(st, st->ring_count++);
    st->queued[slot] = payload;
    st->queued_bytes += payload.len;
    uint32_t *dst = &st->ring[slot * EV_WORDS];
    dst[0] = kind;
    dst[1] = a0;
    dst[2] = a1;
    dst[3] = a2;
    dst[4] = a3;
    dst[5] = 0;
    dst[6] = (uint32_t)st->event_us;
    dst[7] = (uint32_t)(st->event_us >> 32);
    return 1;
}

static BOOL push_event(DarwinWinState *st, uint32_t kind, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    return push_record(st, kind, a0, a1, a2, a3, (Payload){0});
}

static BOOL push_bytes(DarwinWinState *st, uint32_t kind, uint32_t a0, uint32_t a1,
                       uint32_t a2, const void *bytes, uint64_t len) {
    if (!st || st->closed || len > PAYLOAD_LIMIT - st->queued_bytes || (len && !bytes)) return 0;
    uint8_t *copy = len ? malloc((size_t)len) : NULL;
    if (len && !copy) return 0;
    if (len) memcpy(copy, bytes, (size_t)len);
    return push_record(st, kind, a0, a1, a2, 0, (Payload){copy, (uint32_t)len, kind, NULL});
}

// A short buffer is a size query. Never return a damaged string or a
// half-decoded list. The payload lives through the current batch only.
uint32_t hdarw_event_payload(void *win, uint32_t index, uint8_t *out, uint64_t cap) {
    DarwinWinState *st = win;
    if (!st || index >= st->delivered_count) return 0;
    Payload *p = &st->delivered[index];
    if (p->len && p->len <= cap && out) memcpy(out, p->bytes, p->len);
    return p->len;
}

// Compatibility for the original sequential IME and notification interfaces.
static uint32_t take_payload(DarwinWinState *st, uint32_t kind, uint8_t *out, uint64_t cap) {
    if (!st) return 0;
    for (uint32_t i = 0; i < st->delivered_count; ++i) {
        Payload *p = &st->delivered[i];
        if (p->kind != kind && !(kind == EV_IME_COMMIT && p->kind == EV_IME_PREEDIT)) continue;
        uint32_t n = hdarw_event_payload(st, i, out, cap);
        if (n <= cap) free_payload(p);
        return n;
    }
    return 0;
}

static BOOL view_accepts_first_responder(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return 1;
}

static BOOL view_is_flipped(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return 1;
}

#include "darwin_plugins.h"
#include "darwin_services.h"

extern Class object_getClass(id object);

static const DarwinServicesV1 *host_services(id self, SEL cmd) {
    (void)self; (void)cmd;
    static const DarwinServicesV1 table = {
        hdarw_copy_selected_url, hdarw_register_factory_v1, hdarw_register_plugin_v1, hdarw_plugin_reply,
        copy_folder_url,
    };
    return &table;
}

// One non-opaque Metal view contains both controls and blank drag regions.
// Only the app's hit test can tell them apart.
static BOOL view_mouse_down_can_move_window(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return 0;
}

typedef struct { float minimum; float maximum; float preferred; } CAFrameRateRange;

// Asks the display link for the screen's full refresh rate. Without a range, a ProMotion
// display serves it at 60 Hz.
static void request_full_frame_rate(DarwinWinState *st) {
    if (!st->display_link || !st->window) return;
    id screen = MSG0(id, st->window, sel_registerName("screen"));
    int64_t max_fps = screen ? MSG0(int64_t, screen, sel_registerName("maximumFramesPerSecond")) : 0;
    st->nominal_us = max_fps > 0 ? (uint32_t)(1000000.0 / max_fps + 0.5) : 0;
    st->sampled_us = 0;
    if (max_fps < 60) max_fps = 60;
    CAFrameRateRange range = { (float)max_fps * 0.5f, (float)max_fps, (float)max_fps };
    MSG1(void, st->display_link, sel_registerName("setPreferredFrameRateRange:"), CAFrameRateRange, range);
}

static void emit_window_state(DarwinWinState *st);

// Reports live resizes and display changes so layout, hit-testing and the drawable follow.
static void note_geometry(DarwinWinState *st) {
    if (!st->view || st->closed) return;
    CGRect b = MSG0(CGRect, st->view, sel_registerName("bounds"));
    uint32_t bw = b.size.width >= 1.0 ? (uint32_t)b.size.width : 1u;
    uint32_t bh = b.size.height >= 1.0 ? (uint32_t)b.size.height : 1u;
    CGFloat backing = MSG0(CGFloat, st->window, sel_registerName("backingScaleFactor"));
    BOOL scale_changed = backing > 0.0 && (float)backing != st->scale;
    if (scale_changed) {
        st->scale = (float)backing;
        MSG1(void, st->metal_layer, sel_registerName("setContentsScale:"), CGFloat, backing);
        push_event(st, EV_SCALE, (uint32_t)(st->scale * 120.0f), 0, 0, 0);
        // A new backing scale usually means a new screen, which may refresh at another rate.
        request_full_frame_rate(st);
    }
    BOOL resized = bw != st->width || bh != st->height;
    if (resized) {
        st->width = bw;
        st->height = bh;
        push_event(st, EV_RESIZE, bw, bh, 0, 0);
        // Zooming and unzooming show up as a size change.
        emit_window_state(st);
    }
    if (scale_changed || resized) push_event(st, EV_WINDOW_CHANGED, 0, 0, 0, 0);
}

static void view_on_display_link(id self, SEL _cmd, id link) {
    (void)self; (void)_cmd;
    DarwinWinState *st = for_view(self);
    if (!st || st->display_link != link) return;
    double interval = MSG0(double, link, sel_registerName("targetTimestamp"))
                    - MSG0(double, link, sel_registerName("timestamp"));
    st->interval_us = interval > 0 && interval < 1 ? (uint32_t)(interval * 1e6 + 0.5) : 0;
    st->sampled_us = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000;
    if (st->ticks_paused) {
        st->sample_pending = 0;
        MSG1(void, link, sel_registerName("setPaused:"), BOOL, 1);
        return;
    }
    push_event(st, EV_FRAME_TICK, 0, 0, 0, 0);
    // A tick inside sendEvent means AppKit is in a nested tracking loop (live resize, drag,
    // menu): let the app lay out and draw this frame, then come back here.
    if (g_on_fiber && g_dispatching == 0 && g_waiting) {
        // The pump is idle in its event wait, which only an NSEvent or its timeout would end:
        // hand the tick to the app now, so frames follow the display and not that timeout.
        notify_wake();
        return;
    }
    if (g_on_fiber && g_dispatching > 0) {
        // A resize step already drew a frame for this display interval.
        BOOL drawn = st->sync_present && st->resized_since_tick;
        st->resized_since_tick = 0;
        if (drawn) return;
        note_geometry(st);
        fiber_yield();
        present_pending(st);
    }
}

// A frame whose size differs from the layer's (the last one, or one drawn for a size AppKit has
// not committed yet) stays at its own size with its top-left corner on the window's, instead of
// being stretched or sliding. Gravity names are in the layer's own coordinates ("bottom" is
// minimum y), and AppKit flips a flipped view's layer only once it is in a window, so this is
// decided again whenever a live resize starts.
static void pin_contents_top_left(DarwinWinState *st) {
    BOOL flipped = MSG0(BOOL, st->metal_layer, sel_registerName("contentsAreFlipped"));
    id gravity = flipped ? make_nsstring((const uint8_t *)"bottomLeft", 10u) : make_nsstring((const uint8_t *)"topLeft", 7u);
    MSG1(void, st->metal_layer, sel_registerName("setContentsGravity:"), id, gravity);
    MSG0(void, gravity, sel_registerName("release"));
}

// Only change the window's own layer. During live resize AppKit must commit
// the size and drawable in one synchronized transaction. Defer mode changes
// until it has presented the final drawable.
static BOOL apply_low_latency(DarwinWinState *st, BOOL enabled) {
    BOOL sync = enabled ? 0 : 1;
    MSG1(void, st->metal_layer, sel_registerName("setDisplaySyncEnabled:"), BOOL, sync);
    return MSG0(BOOL, st->metal_layer, sel_registerName("displaySyncEnabled")) == sync;
}

uint32_t hdarw_set_low_latency(void *win, uint32_t enabled) {
    DarwinWinState *st = win;
    if (!st || !st->metal_layer || st->closed) return 0;
    BOOL requested = enabled != 0;
    if (!st->sync_present && !apply_low_latency(st, requested)) return 0;
    st->low_latency = requested;
    return 1;
}

static void begin_live_resize(DarwinWinState *st) {
    if (st->sync_present) return;
    if (st->low_latency) apply_low_latency(st, 0);
    st->sync_present = 1;
    MSG1(void, st->metal_layer, sel_registerName("setPresentsWithTransaction:"), BOOL, 1);
    pin_contents_top_left(st);
}

// Sent synchronously for every size step of a live resize, before AppKit commits the new
// window geometry. Yielding here lets the app lay out and draw at exactly this size first;
// the frame is then presented in AppKit's transaction, so content and window edge move together.
static void view_on_window_resize(id self, SEL _cmd, id note) {
    (void)self; (void)_cmd; (void)note;
    DarwinWinState *st = for_view(self);
    if (!st || st->closed) return;
    if (!st->sync_present && MSG0(BOOL, st->view, sel_registerName("inLiveResize"))) {
        begin_live_resize(st);
    }
    // A nested tracking loop can keep the mouse-down timestamp for seconds.
    // Time each resize from the delivery of its own geometry change.
    uint64_t previous = st->event_us;
    if (st->sync_present) st->event_us = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000;
    note_geometry(st);
    st->event_us = previous;
    if (g_on_fiber && g_dispatching > 0) {
        st->resized_since_tick = 1;
        fiber_yield();
        // The app has laid out and rendered at the new size: put that frame in this transaction.
        present_pending(st);
    }
}

static void a11y_update_frames(DarwinWinState *st);

// The window moved: accessibility frames are in screen coordinates.
static void view_on_window_move(id self, SEL _cmd, id note) {
    (void)self; (void)_cmd; (void)note;
    DarwinWinState *st = for_view(self);
    if (st) {
        a11y_update_frames(st);
        push_event(st, EV_WINDOW_CHANGED, 0, 0, 0, 0);
    }
}

static void view_on_window_close(id self, SEL _cmd, id note) {
    (void)self; (void)_cmd; (void)note;
    DarwinWinState *st = for_view(self);
    if (st) {
        push_event(st, EV_CLOSE_REQ, 0, 0, 0, 0);
        st->closed = 1;
    }
}

// Reports who draws the title bar, the zoom and full-screen state, and the room the traffic
// lights take inside an app-drawn title bar.
static void emit_window_state(DarwinWinState *st) {
    if (!st->window || st->closed) return;
    uint64_t style = MSG0(uint64_t, st->window, sel_registerName("styleMask"));
    BOOL fullscreen = (style & NS_STYLE_FULLSCREEN) != 0u;
    uint32_t bits = 0u;
    if (!fullscreen && MSG0(BOOL, st->window, sel_registerName("isZoomed"))) bits |= WIN_MAXIMIZED;
    if (fullscreen) bits |= WIN_FULLSCREEN;
    if (!st->integrated_titlebar) bits |= WIN_SYSTEM_TITLEBAR;
    float leading = 0.0f, height = 0.0f;
    if (st->integrated_titlebar && !fullscreen) {
        // The title bar is the part of the content view outside the content layout rectangle.
        CGRect layout = MSG0(CGRect, st->window, sel_registerName("contentLayoutRect"));
        CGRect bounds = MSG0(CGRect, st->view, sel_registerName("bounds"));
        if (bounds.size.height > layout.size.height) height = (float)(bounds.size.height - layout.size.height);
        // Buttons run close, miniaturize, zoom from the leading edge; leave the gap before
        // the first one after the last one too.
        id close_btn = MSG1(id, st->window, sel_registerName("standardWindowButton:"), uint64_t, 0ull);
        id zoom_btn = MSG1(id, st->window, sel_registerName("standardWindowButton:"), uint64_t, 2ull);
        if (close_btn && zoom_btn) {
            CGRect cf = MSG0(CGRect, close_btn, sel_registerName("frame"));
            CGRect zf = MSG0(CGRect, zoom_btn, sel_registerName("frame"));
            leading = (float)(zf.origin.x + zf.size.width + cf.origin.x);
        }
    }
    if (st->state_sent && bits == st->sent_state && leading == st->sent_leading && height == st->sent_height) return;
    st->state_sent = 1;
    st->sent_state = bits;
    st->sent_leading = leading;
    st->sent_height = height;
    push_event(st, EV_WINDOW_STATE, bits, f32_bits(leading), f32_bits(0.0f), f32_bits(height));
}

static void view_on_fullscreen_change(id self, SEL _cmd, id note) {
    (void)self; (void)_cmd; (void)note;
    DarwinWinState *st = for_view(self);
    if (st) {
        emit_window_state(st);
        push_event(st, EV_WINDOW_CHANGED, 0, 0, 0, 0);
    }
}

static void select_menu(DarwinWinState *st);

static void view_on_become_key(id self, SEL _cmd, id note) {
    (void)self; (void)_cmd; (void)note;
    DarwinWinState *st = for_view(self);
    select_menu(st);
    if (st) st->native_focus = focused_plugin(st) != NULL;
    push_event(st, EV_FOCUS, st && !st->native_focus, 0, 0, 0);
    push_event(st, EV_WINDOW_CHANGED, 0, 0, 0, 0);
}

static void clear_drag_event(DarwinWinState *st) {
    MSG0(void, st->drag_event, sel_registerName("release"));
    st->drag_event = NULL;
}

static void view_on_resign_key(id self, SEL _cmd, id note) {
    (void)self; (void)_cmd; (void)note;
    DarwinWinState *st = for_view(self);
    if (!st) return;
    st->buttons_down = 0;
    memset(st->gesture_owner, 0, sizeof st->gesture_owner);
    memset(st->pressed_keys, 0, sizeof st->pressed_keys);
    clear_drag_event(st);
    st->control_click = 0;
    st->pointer_inside = 0;
    push_event(st, EV_FOCUS, 0, 0, 0, 0);
    push_event(st, EV_WINDOW_CHANGED, 0, 0, 0, 0);
}

static void apply_cursor(uint32_t cursor_kind) {
    static const char *const names[] = {
        "arrowCursor", "pointingHandCursor", "IBeamCursor",
        "resizeLeftRightCursor", "resizeUpDownCursor", "openHandCursor",
        "closedHandCursor", "crosshairCursor", "operationNotAllowedCursor",
        "dragCopyCursor", "dragLinkCursor", "contextualMenuCursor",
        "disappearingItemCursor", "IBeamCursorForVerticalLayout",
        "resizeLeftCursor", "resizeRightCursor", "resizeUpCursor", "resizeDownCursor",
        "zoomInCursor", "zoomOutCursor",
    };
    // A clear cursor works like any other shape, without unbalancing
    // NSCursor's process-wide hide/unhide count on focus or capture loss.
    static id clear;
    if (cursor_kind == 20 && !clear) {
        CGSize size = {1, 1};
        CGPoint origin = {0, 0};
        id image = SEND1(id, SEND0(id, objc_getClass("NSImage"), "alloc"), "initWithSize:", CGSize, size);
        clear = SEND2(id, SEND0(id, objc_getClass("NSCursor"), "alloc"), "initWithImage:hotSpot:",
                      id, image, CGPoint, origin);
        SEND0(void, image, "release");
    }
    const char *name = names[cursor_kind < sizeof(names) / sizeof(*names) ? cursor_kind : 0];
    id cursor = cursor_kind == 20 && clear ? clear : SEND0(id, objc_getClass("NSCursor"), name);
    if (cursor) MSG0(void, cursor, sel_registerName("set"));
}

static void pointer_left(DarwinWinState *st) {
    if (!st->pointer_inside) return;
    st->pointer_inside = 0;
    if (st->cursor_kind && MSG0(BOOL, st->window, sel_registerName("isKeyWindow"))) apply_cursor(0);
    push_event(st, EV_POINTER_LEAVE, 0, 0, 0, 0);
}

// From the view's tracking area: the pointer left the view. Not sent while a button is held,
// so a drag keeps its pointer capture.
static void view_mouse_exited(id self, SEL _cmd, id event) {
    (void)self; (void)_cmd; (void)event;
    DarwinWinState *st = for_view(self);
    if (st && !st->buttons_down) pointer_left(st);
}

static void view_mouse_entered(id self, SEL _cmd, id event) {
    (void)self; (void)_cmd; (void)event;
}

// Quit from the app menu: a close request, so the app shuts down through its own loop.
static void view_on_quit(id self, SEL _cmd, id sender) {
    (void)self; (void)_cmd; (void)sender;
    for (DarwinWinState *st = g_windows; st; st = st->next)
        push_event(st, EV_CLOSE_REQ, 1, st->prevent_close, 0, 0);
}

void hdarw_request_quit(void *win) {
    DarwinWinState *st = win;
    if (st && !st->closed) view_on_quit(NULL, NULL, NULL);
}

// A protected window stays alive until the app explicitly closes its
// DarwinWindow. This covers the traffic light and performClose: (Command-W).
static BOOL view_should_close(id self, SEL _cmd, id window) {
    (void)_cmd; (void)window;
    DarwinWinState *st = for_view(self);
    if (!st || !st->prevent_close) return 1;
    push_event(st, EV_CLOSE_REQ, 0, 1, 0, 0);
    return 0;
}

static uint64_t app_should_terminate(id self, SEL _cmd, id app) {
    // Let Hirsel drop resources in order, just as on Command-Q.
    if (!g_windows) return 1; // NSTerminateNow
    view_on_quit(self, _cmd, app);
    notify_wake();
    return 0; // NSTerminateCancel
}

// An Edit menu item: its tag holds the ui_core key code in the low 16 bits and MOD_SHIFT
// above them. The app gets the same key press its shortcut would have produced.
static void view_on_edit(id self, SEL _cmd, id sender) {
    (void)self; (void)_cmd;
    DarwinWinState *st = front_window();
    if (!st || !sender) return;
    int64_t tag = MSG0(int64_t, sender, sel_registerName("tag"));
    uint32_t key = (uint32_t)tag & 0xffffu;
    uint32_t mods = MOD_META | (((uint32_t)tag >> 16) & MOD_SHIFT);
    if (st->sheet || focused_plugin(st) || !for_window(MSG0(id, NSApp, sel_registerName("keyWindow")))) {
        const char *op = key == 'A' ? "selectAll:" : key == 'C' ? "copy:" : key == 'X' ? "cut:" :
                         key == 'V' ? "paste:" : (mods & MOD_SHIFT) ? "redo:" : "undo:";
        MSG3(BOOL, NSApp, sel_registerName("sendAction:to:from:"), SEL, sel_registerName(op), id, NULL, id, sender);
        return;
    }
    push_event(st, EV_KEY_DOWN, 0u, key, mods, 0);
    push_event(st, EV_KEY_UP, 0u, key, mods, 0);
}

// ============================================================================
// NSTextInputClient: composition (preedit) and committed text from the input method
// ============================================================================

#include "darwin_ime.h"

static id view_valid_attributes(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return MSG0(id, (id)objc_getClass("NSArray"), sel_registerName("array"));
}

// Where the candidate window goes: the caret rectangle the app reported, in screen coordinates.
static CGRect view_first_rect(id self, SEL _cmd, NSRange range, NSRange *actual) {
    (void)range;
    if (actual) *actual = view_selected_range(self, _cmd);
    DarwinWinState *st = for_view(self);
    CGRect r = { { 0.0, 0.0 }, { 0.0, 0.0 } };
    if (!st || !st->window) return r;
    r = MSG2(CGRect, self, sel_registerName("convertRect:toView:"), CGRect, st->ime_rect, id, NULL);
    return MSG1(CGRect, st->window, sel_registerName("convertRectToScreen:"), CGRect, r);
}

static uint64_t view_character_index(id self, SEL _cmd, CGPoint point) {
    (void)self; (void)_cmd; (void)point;
    return NS_NOT_FOUND;
}

// Editing commands (moveLeft:, deleteBackward:, ...) are not interpreted here: the key event
// that produced one goes to the app as an ordinary key.
static void view_do_command(id self, SEL _cmd, SEL command) {
    (void)self; (void)_cmd; (void)command;
}

// The element VoiceOver should treat as focused inside the view.
static id view_a11y_focused(id self, SEL _cmd) {
    (void)_cmd;
    DarwinWinState *st = for_view(self);
    if (st && focused_plugin(st)) return SEND0(id, st->window, "firstResponder");
    return (st && st->a11y_focused) ? st->a11y_focused : self;
}

#include "darwin_wire.h"

static void add_transfer_methods(Class cls);
static uint32_t sample_clipboard(uint32_t timeout_ms);
static void app_open_urls(id self, SEL cmd, id app, id urls);
static BOOL app_continue_activity(id self, SEL cmd, id app, id activity, id restore);
static void app_payload(uint32_t kind, uint32_t arg, const void *bytes, uint64_t len);
static id file_url(id path);
#include "darwin_desktop.h"

static void ensure_view_class(void) {
    if (g_view_cls) return;
    Class ns_view = objc_getClass("NSView");
    // Prefix matches module symbol prefix `hdarw_` (FFI-3 Objective-C naming rule).
    Class cls = objc_allocateClassPair(ns_view, "hdarw_HirselView", 0);
    if (!cls) return;
    class_addMethod(object_getClass(cls), sel_registerName("hdarwServicesV1"), (IMP)host_services, "^v@:");
    class_addMethod(cls, sel_registerName("acceptsFirstResponder"), (IMP)view_accepts_first_responder, "B@:");
    class_addMethod(cls, sel_registerName("isFlipped"), (IMP)view_is_flipped, "B@:");
    class_addMethod(cls, sel_registerName("mouseDownCanMoveWindow"), (IMP)view_mouse_down_can_move_window, "B@:");
    class_addMethod(cls, sel_registerName("windowShouldClose:"), (IMP)view_should_close, "B@:@");
    class_addMethod(cls, sel_registerName("hdarwOnTick:"), (IMP)view_on_display_link, "v@:@");
    class_addMethod(cls, sel_registerName("hdarwOnClose:"), (IMP)view_on_window_close, "v@:@");
    class_addMethod(cls, sel_registerName("hdarwOnResize:"), (IMP)view_on_window_resize, "v@:@");
    class_addMethod(cls, sel_registerName("hdarwOnMove:"), (IMP)view_on_window_move, "v@:@");
    class_addMethod(cls, sel_registerName("hdarwOnFullScreen:"), (IMP)view_on_fullscreen_change, "v@:@");
    class_addMethod(cls, sel_registerName("hdarwOnBecomeKey:"), (IMP)view_on_become_key, "v@:@");
    class_addMethod(cls, sel_registerName("hdarwOnResignKey:"), (IMP)view_on_resign_key, "v@:@");
    class_addMethod(cls, sel_registerName("mouseExited:"), (IMP)view_mouse_exited, "v@:@");
    class_addMethod(cls, sel_registerName("mouseEntered:"), (IMP)view_mouse_entered, "v@:@");
    class_addMethod(cls, sel_registerName("insertText:replacementRange:"), (IMP)view_insert_text, "v@:@{_NSRange=QQ}");
    class_addMethod(cls, sel_registerName("setMarkedText:selectedRange:replacementRange:"), (IMP)view_set_marked_text, "v@:@{_NSRange=QQ}{_NSRange=QQ}");
    class_addMethod(cls, sel_registerName("unmarkText"), (IMP)view_unmark_text, "v@:");
    class_addMethod(cls, sel_registerName("selectedRange"), (IMP)view_selected_range, "{_NSRange=QQ}@:");
    class_addMethod(cls, sel_registerName("markedRange"), (IMP)view_marked_range, "{_NSRange=QQ}@:");
    class_addMethod(cls, sel_registerName("hasMarkedText"), (IMP)view_has_marked_text, "B@:");
    class_addMethod(cls, sel_registerName("attributedSubstringForProposedRange:actualRange:"), (IMP)view_attributed_substring, "@@:{_NSRange=QQ}^{_NSRange=QQ}");
    class_addMethod(cls, sel_registerName("validAttributesForMarkedText"), (IMP)view_valid_attributes, "@@:");
    class_addMethod(cls, sel_registerName("firstRectForCharacterRange:actualRange:"), (IMP)view_first_rect, "{CGRect={CGPoint=dd}{CGSize=dd}}@:{_NSRange=QQ}^{_NSRange=QQ}");
    class_addMethod(cls, sel_registerName("characterIndexForPoint:"), (IMP)view_character_index, "Q@:{CGPoint=dd}");
    class_addMethod(cls, sel_registerName("doCommandBySelector:"), (IMP)view_do_command, "v@::");
    class_addMethod(cls, sel_registerName("accessibilityFocusedUIElement"), (IMP)view_a11y_focused, "@@:");
    void *text_input = objc_getProtocol("NSTextInputClient");
    if (text_input) class_addProtocol(cls, text_input);
    class_addMethod(cls, sel_registerName("hdarwOnWindowChange:"), (IMP)window_changed, "v@:@");
    add_transfer_methods(cls);
    objc_registerClassPair(cls);
    g_view_cls = cls;
}

// First Unicode scalar of an NSString, or 0.
static uint32_t first_scalar(id str) {
    if (!str) return 0u;
    uint64_t len = MSG0(uint64_t, str, sel_registerName("length"));
    if (len == 0u) return 0u;
    uint32_t hi = MSG1(uint16_t, str, sel_registerName("characterAtIndex:"), uint64_t, 0ull);
    if (hi >= 0xd800u && hi <= 0xdbffu && len > 1u) {
        uint32_t lo = MSG1(uint16_t, str, sel_registerName("characterAtIndex:"), uint64_t, 1ull);
        if (lo >= 0xdc00u && lo <= 0xdfffu) return 0x10000u + ((hi - 0xd800u) << 10) + (lo - 0xdc00u);
    }
    return hi;
}

// ui_core.root key codes (KEY_TAB = 9, KEY_LEFT = 0x125, KEY_A = 65, ...) from a macOS virtual
// key code and the key's unmodified character. Keys with no name there are 0x1000 plus the
// virtual key code.
static uint32_t virtual_key(uint16_t kc, uint32_t base) {
    switch (kc) {
        case 51: return 8u;   // Delete (backspace)
        case 48: return 9u;   // Tab
        case 36: case 76: return 13u; // Return, keypad Enter
        case 53: return 27u;  // Escape
        case 116: return 0x121u; // Page Up
        case 121: return 0x122u; // Page Down
        case 119: return 0x123u; // End
        case 115: return 0x124u; // Home
        case 123: return 0x125u; // Left
        case 126: return 0x126u; // Up
        case 124: return 0x127u; // Right
        case 125: return 0x128u; // Down
        case 117: return 127u; // Forward delete (ui_core.root.KEY_DELETE)
        default: break;
    }
    if (base >= 'a' && base <= 'z') return base - 'a' + 'A';
    if (base >= 1u && base <= 26u) return base - 1u + 'A'; // a letter reported as its control code
    if (base >= 0x20u && base < 0x7fu) return base;
    return 0x1000u + (uint32_t)kc;
}

#include "darwin_keyboard.h"

static uint32_t event_mods(id ev) {
    uint64_t flags = MSG0(uint64_t, ev, sel_registerName("modifierFlags"));
    uint32_t mods = 0u;
    if (flags & NS_SHIFT) mods |= MOD_SHIFT;
    if (flags & NS_CONTROL) mods |= MOD_CTRL;
    if (flags & NS_OPTION) mods |= MOD_ALT;
    if (flags & NS_COMMAND) mods |= MOD_META;
    return mods;
}

// Writes prefix followed by name (which may be NULL) into out, truncated to fit.
static void join_title(char *out, size_t cap, const char *prefix, const char *name) {
    size_t n = strlen(prefix);
    if (n > cap - 1u) n = cap - 1u;
    memcpy(out, prefix, n);
    size_t m = name ? strlen(name) : 0u;
    if (m > cap - 1u - n) m = cap - 1u - n;
    if (m > 0u) memcpy(out + n, name, m);
    out[n + m] = 0;
}

static id add_menu_item(id menu, const char *title, const char *action, const char *key, uint64_t key_mods, id target, int64_t tag) {
    id title_str = make_nsstring((const uint8_t *)title, strlen(title));
    id key_str = make_nsstring((const uint8_t *)key, strlen(key));
    id item = MSG3(id, MSG0(id, (id)objc_getClass("NSMenuItem"), sel_registerName("alloc")),
                   sel_registerName("initWithTitle:action:keyEquivalent:"),
                   id, title_str, SEL, action ? sel_registerName(action) : NULL, id, key_str);
    MSG1(void, item, sel_registerName("setKeyEquivalentModifierMask:"), uint64_t, key_mods);
    if (target) MSG1(void, item, sel_registerName("setTarget:"), id, target);
    MSG1(void, item, sel_registerName("setTag:"), int64_t, tag);
    MSG1(void, menu, sel_registerName("addItem:"), id, item);
    MSG0(void, item, sel_registerName("release"));
    MSG0(void, key_str, sel_registerName("release"));
    MSG0(void, title_str, sel_registerName("release"));
    return item;
}

static void add_menu_separator(id menu) {
    id sep = MSG0(id, (id)objc_getClass("NSMenuItem"), sel_registerName("separatorItem"));
    MSG1(void, menu, sel_registerName("addItem:"), id, sep);
}

// Adds a titled submenu to the menu bar and returns it (owned by the bar).
static id add_submenu(id bar, const char *title) {
    id title_str = make_nsstring((const uint8_t *)title, strlen(title));
    id menu = MSG1(id, MSG0(id, (id)objc_getClass("NSMenu"), sel_registerName("alloc")),
                   sel_registerName("initWithTitle:"), id, title_str);
    id item = MSG0(id, MSG0(id, (id)objc_getClass("NSMenuItem"), sel_registerName("alloc")), sel_registerName("init"));
    MSG1(void, item, sel_registerName("setTitle:"), id, title_str);
    MSG1(void, item, sel_registerName("setSubmenu:"), id, menu);
    MSG1(void, bar, sel_registerName("addItem:"), id, item);
    MSG0(void, item, sel_registerName("release"));
    MSG0(void, menu, sel_registerName("release"));
    MSG0(void, title_str, sel_registerName("release"));
    return menu;
}

#include "darwin_menus.h"

// The menu bar every Mac app is expected to have: the app menu (Hide, Quit), Edit and Window.
// Edit items and Quit go to a target object of their own, which turns them into events for
// the active window's app; the rest are AppKit's own actions. The key equivalents are shown
// in the menu, and the event pump acts on them (menu_shortcut).
static void install_main_menu(id app) {
    Class target_cls = objc_allocateClassPair(objc_getClass("NSObject"), "hdarw_MenuTarget", 0);
    if (!target_cls) return;
    class_addMethod(target_cls, sel_registerName("hdarwOnQuit:"), (IMP)view_on_quit, "v@:@");
    class_addMethod(target_cls, sel_registerName("hdarwOnEdit:"), (IMP)view_on_edit, "v@:@");
    class_addMethod(target_cls, sel_registerName("applicationShouldTerminate:"), (IMP)app_should_terminate, "Q@:@");
    class_addMethod(target_cls, sel_registerName("applicationShouldHandleReopen:hasVisibleWindows:"), (IMP)app_reopen, "B@:@B");
    class_addMethod(target_cls, sel_registerName("hdarwOnSettings:"), (IMP)settings_changed, "v@:@");
    class_addMethod(target_cls, sel_registerName("hdarwOnAppState:"), (IMP)app_changed, "v@:@");
    class_addMethod(target_cls, sel_registerName("observeValueForKeyPath:ofObject:change:context:"), (IMP)appearance_changed, "v@:@@@^v");
    class_addMethod(target_cls, sel_registerName("hdarwAction:"), (IMP)menu_action, "v@:@");
    class_addMethod(target_cls, sel_registerName("validateMenuItem:"), (IMP)menu_validate, "B@:@");
    class_addMethod(target_cls, sel_registerName("application:openURLs:"), (IMP)app_open_urls, "v@:@@");
    class_addMethod(target_cls, sel_registerName("application:continueUserActivity:restorationHandler:"),
                    (IMP)app_continue_activity, "B@:@@@?");
    class_addMethod(target_cls, sel_registerName("applicationDockMenu:"), (IMP)app_dock_menu, "@@:@");
    objc_registerClassPair(target_cls);
    // Lives as long as the process, like the menu that points at it.
    id target = MSG0(id, MSG0(id, (id)target_cls, sel_registerName("alloc")), sel_registerName("init"));

    MSG1(void, app, sel_registerName("setDelegate:"), id, target);
    observe_desktop(app, target);
    menu_target = target;
    services_menu = MSG1(id, MSG0(id, (id)objc_getClass("NSMenu"), sel_registerName("alloc")),
                         sel_registerName("initWithTitle:"), id, ns("Services"));
    default_bar = new_standard_bar(app, target);
    select_menu(NULL);
    MSG1(void, app, sel_registerName("setServicesMenu:"), id, services_menu);
    id types = array_of(ns("public.utf8-plain-text"));
    MSG2(void, app, sel_registerName("registerServicesMenuSendTypes:returnTypes:"), id, types, id, types);
}

static id new_standard_bar(id app, id target) {
    id bar = MSG0(id, MSG0(id, (id)objc_getClass("NSMenu"), sel_registerName("alloc")), sel_registerName("init"));

    // The executable can be a helper. Use the same localized app name as the Dock.
    id running = MSG0(id, (id)objc_getClass("NSRunningApplication"), sel_registerName("currentApplication"));
    id name = MSG0(id, running, sel_registerName("localizedName"));
    if (!name || !MSG0(uint64_t, name, sel_registerName("length"))) {
        id info = MSG0(id, (id)objc_getClass("NSProcessInfo"), sel_registerName("processInfo"));
        name = MSG0(id, info, sel_registerName("processName"));
    }
    const char *name_utf8 = name ? MSG0(const char *, name, sel_registerName("UTF8String")) : NULL;
    char about_title[160], hide_title[160], quit_title[160];
    join_title(about_title, sizeof(about_title), "About ", name_utf8);
    join_title(hide_title, sizeof(hide_title), "Hide ", name_utf8);
    join_title(quit_title, sizeof(quit_title), "Quit ", name_utf8);

    // AppKit sets the title of the first submenu in the menu bar.
    id app_menu = add_submenu(bar, "");
    add_menu_item(app_menu, about_title, "orderFrontStandardAboutPanel:", "", 0u, app, 0);
    add_menu_separator(app_menu);
    add_menu_item(app_menu, "Services", NULL, "", 0, NULL, 0);
    add_menu_separator(app_menu);
    add_menu_item(app_menu, hide_title, "hide:", "h", NS_COMMAND, app, 0);
    add_menu_item(app_menu, "Hide Others", "hideOtherApplications:", "h", NS_COMMAND | NS_OPTION, app, 0);
    add_menu_item(app_menu, "Show All", "unhideAllApplications:", "", 0u, app, 0);
    add_menu_separator(app_menu);
    add_menu_item(app_menu, quit_title, "hdarwOnQuit:", "q", NS_COMMAND, target, 0);

    id file_menu = add_submenu(bar, "File");
    add_menu_item(file_menu, "Close Window", "performClose:", "w", NS_COMMAND, NULL, 0);

    id edit_menu = add_submenu(bar, "Edit");
    add_menu_item(edit_menu, "Undo", "hdarwOnEdit:", "z", NS_COMMAND, target, 'Z');
    add_menu_item(edit_menu, "Redo", "hdarwOnEdit:", "z", NS_COMMAND | NS_SHIFT, target, 'Z' | ((int64_t)MOD_SHIFT << 16));
    add_menu_separator(edit_menu);
    add_menu_item(edit_menu, "Cut", "hdarwOnEdit:", "x", NS_COMMAND, target, 'X');
    add_menu_item(edit_menu, "Copy", "hdarwOnEdit:", "c", NS_COMMAND, target, 'C');
    add_menu_item(edit_menu, "Paste", "hdarwOnEdit:", "v", NS_COMMAND, target, 'V');
    add_menu_item(edit_menu, "Select All", "hdarwOnEdit:", "a", NS_COMMAND, target, 'A');
    add_menu_separator(edit_menu);
    add_menu_item(edit_menu, "Emoji & Symbols", "orderFrontCharacterPalette:", "", 0u, app, 0);

    // A nil target sends these up the responder chain, where the key window answers them.
    id window_menu = add_submenu(bar, "Window");
    add_menu_item(window_menu, "Minimize", "performMiniaturize:", "m", NS_COMMAND, NULL, 0);
    add_menu_item(window_menu, "Zoom", "performZoom:", "", 0u, NULL, 0);
    add_menu_separator(window_menu);
    add_menu_item(window_menu, "Enter Full Screen", "toggleFullScreen:", "f", NS_COMMAND | NS_CONTROL, NULL, 0);

    add_menu_separator(window_menu);
    add_menu_item(window_menu, "Bring All to Front", "arrangeInFront:", "", 0u, app, 0);
    return bar;
}

// System notifications (defined below).
static void deliver_launch_events(DarwinWinState *st);
static void notify_install_delegate(void);

void *hdarw_open_configured(
    const uint8_t *title_ptr, uint64_t title_len,
    uint32_t width, uint32_t height, uint32_t flags,
    uint64_t *out_meta_ptr, uint64_t out_meta_len)
{
    if (width > MAX_SURFACE || height > MAX_SURFACE) return NULL;
    void *pool = objc_autoreleasePoolPush();
    DarwinWinState *st = (DarwinWinState *)calloc(1, sizeof(DarwinWinState));
    if (!st) {
        objc_autoreleasePoolPop(pool);
        return NULL;
    }
    st->width = width ? width : 800u;
    st->height = height ? height : 600u;
    st->scale = 2.0f;
    st->a11y_focused_id = A11Y_NONE;

    Class ns_app_cls = objc_getClass("NSApplication");
    id app = MSG0(id, ns_app_cls, sel_registerName("sharedApplication"));
    if (!app) app = NSApp;
    static BOOL launched;
    if (!launched) {
        launched = 1;
#ifdef HIRSEL_REPLAY_WINDOW
        MSG1(BOOL, app, sel_registerName("setActivationPolicy:"), int64_t, 1);
#else
        // A bundled menu-bar utility can opt out of a Dock icon with the
        // standard [macos.info] LSUIElement flag. Raw executables stay regular.
        id bundle = MSG0(id, (id)objc_getClass("NSBundle"), sel_registerName("mainBundle"));
        id agent = MSG1(id, bundle, sel_registerName("objectForInfoDictionaryKey:"), id, ns("LSUIElement"));
        BOOL accessory = MSG0(BOOL, agent, sel_registerName("boolValue"));
        MSG1(BOOL, app, sel_registerName("setActivationPolicy:"), int64_t, accessory ? 1 : 0);
#endif
        // Install the app delegate before finishLaunching delivers open URLs.
        install_main_menu(app);
        notify_install_delegate();
        MSG0(void, app, sel_registerName("finishLaunching"));
    }

    ensure_view_class();
    CGRect frame = { { 120.0, 120.0 }, { (CGFloat)st->width, (CGFloat)st->height } };
    uint64_t style_mask = 1u | 2u | 4u | 8u; // titled | closable | miniaturizable | resizable

    if (flags & 2u) style_mask &= ~8ull;
    st->prevent_close = (flags & 32u) != 0;
    Class ns_win_cls = objc_getClass("NSWindow");
    id win_alloc = MSG0(id, ns_win_cls, sel_registerName("alloc"));
    st->window = MSG4(id, win_alloc, sel_registerName("initWithContentRect:styleMask:backing:defer:"),
                      CGRect, frame, uint64_t, style_mask, uint64_t, 2ull /* NSBackingStoreBuffered */, BOOL, 0);
    // hdarw_close owns the window's lifetime; a user close must not free it underneath us.
    MSG1(void, st->window, sel_registerName("setReleasedWhenClosed:"), BOOL, 0);
    CGFloat initial_scale = MSG0(CGFloat, st->window, sel_registerName("backingScaleFactor"));
    if (initial_scale > 0) st->scale = (float)initial_scale;
    if (st->width * st->scale > MAX_SURFACE || st->height * st->scale > MAX_SURFACE) {
        MSG0(void, st->window, sel_registerName("release"));
        free(st);
        objc_autoreleasePoolPop(pool);
        return NULL;
    }

    CGRect bounds = { { 0.0, 0.0 }, { (CGFloat)st->width, (CGFloat)st->height } };
    id view_alloc = MSG0(id, g_view_cls ? g_view_cls : objc_getClass("NSView"), sel_registerName("alloc"));
    st->view = MSG1(id, view_alloc, sel_registerName("initWithFrame:"), CGRect, bounds);
    MSG1(void, st->view, sel_registerName("setWantsLayer:"), BOOL, 1);

    Class metal_layer_cls = objc_getClass("CAMetalLayer");
    st->metal_layer = MSG0(id, metal_layer_cls, sel_registerName("layer"));
    if (!st->window || !st->view || !st->metal_layer) {
        MSG0(void, st->window, sel_registerName("release"));
        MSG0(void, st->view, sel_registerName("release"));
        free(st);
        objc_autoreleasePoolPop(pool);
        return NULL;
    }
    do { st->window_id = ++g_next_id; } while (!st->window_id || for_id(st->window_id));
    st->next = g_windows;
    g_windows = st;
    MSG1(void, st->window, sel_registerName("setDelegate:"), id, st->view);
    MSG1(void, st->window, sel_registerName("setTabbingMode:"), int64_t, 2); // disallowed
    if (flags & 4u) MSG1(void, st->window, sel_registerName("setLevel:"), int64_t, 3);
    void *cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (cs) {
        MSG1(void, st->metal_layer, sel_registerName("setColorspace:"), void *, cs);
        CGColorSpaceRelease(cs);
    }
    MSG1(void, st->view, sel_registerName("setLayer:"), id, st->metal_layer);
    MSG1(void, st->window, sel_registerName("setContentView:"), id, st->view);
    MSG1(void, st->window, sel_registerName("setAcceptsMouseMovedEvents:"), BOOL, 1);
    // NSWindowCollectionBehaviorFullScreenPrimary: the window can take a full-screen space.
    MSG1(void, st->window, sel_registerName("setCollectionBehavior:"), uint64_t, 1ull << 7);
    // Reports the pointer leaving the view: mouse-moved events simply stop there.
    // Options: MouseEnteredAndExited | ActiveAlways | InVisibleRect (the area follows the view's size).
    CGRect no_rect = { { 0.0, 0.0 }, { 0.0, 0.0 } };
    id tracking = MSG4(id, MSG0(id, (id)objc_getClass("NSTrackingArea"), sel_registerName("alloc")),
                       sel_registerName("initWithRect:options:owner:userInfo:"),
                       CGRect, no_rect, uint64_t, 0x01ull | 0x80ull | 0x200ull, id, st->view, id, NULL);
    if (tracking) {
        MSG1(void, st->view, sel_registerName("addTrackingArea:"), id, tracking);
        MSG0(void, tracking, sel_registerName("release"));
    }
    // The app sets the cursor itself (hdarw_set_cursor); AppKit's cursor rects would reset it
    // to the arrow on every mouse move.
    MSG0(void, st->window, sel_registerName("disableCursorRects"));

    // Subscribe to window close notification.
    Class nc_cls = objc_getClass("NSNotificationCenter");
    id nc = MSG0(id, nc_cls, sel_registerName("defaultCenter"));
    MSG4(void, nc, sel_registerName("addObserver:selector:name:object:"),
         id, st->view, SEL, sel_registerName("hdarwOnClose:"), id, (id)NSWindowWillCloseNotification, id, st->window);
    MSG4(void, nc, sel_registerName("addObserver:selector:name:object:"),
         id, st->view, SEL, sel_registerName("hdarwOnResize:"), id, (id)NSWindowDidResizeNotification, id, st->window);
    id move_note = make_nsstring((const uint8_t *)"NSWindowDidMoveNotification", 27u);
    MSG4(void, nc, sel_registerName("addObserver:selector:name:object:"),
         id, st->view, SEL, sel_registerName("hdarwOnMove:"), id, move_note, id, st->window);
    MSG0(void, move_note, sel_registerName("release"));
    MSG4(void, nc, sel_registerName("addObserver:selector:name:object:"),
         id, st->view, SEL, sel_registerName("hdarwOnFullScreen:"), id, (id)NSWindowDidEnterFullScreenNotification, id, st->window);
    MSG4(void, nc, sel_registerName("addObserver:selector:name:object:"),
         id, st->view, SEL, sel_registerName("hdarwOnFullScreen:"), id, (id)NSWindowDidExitFullScreenNotification, id, st->window);
    id key_note = make_nsstring((const uint8_t *)"NSWindowDidBecomeKeyNotification", 32u);
    MSG4(void, nc, sel_registerName("addObserver:selector:name:object:"),
         id, st->view, SEL, sel_registerName("hdarwOnBecomeKey:"), id, key_note, id, st->window);
    MSG0(void, key_note, sel_registerName("release"));
    id resign_note = make_nsstring((const uint8_t *)"NSWindowDidResignKeyNotification", 32u);
    MSG4(void, nc, sel_registerName("addObserver:selector:name:object:"),
         id, st->view, SEL, sel_registerName("hdarwOnResignKey:"), id, resign_note, id, st->window);
    MSG0(void, resign_note, sel_registerName("release"));
    observe(nc, st->view, "hdarwOnWindowChange:", "NSWindowDidChangeScreenNotification", st->window);
    observe(nc, st->view, "hdarwOnWindowChange:", "NSWindowDidChangeBackingPropertiesNotification", st->window);
    observe(nc, st->view, "hdarwOnWindowChange:", "NSWindowDidMiniaturizeNotification", st->window);
    observe(nc, st->view, "hdarwOnWindowChange:", "NSWindowDidDeminiaturizeNotification", st->window);
    observe(nc, st->view, "hdarwOnWindowChange:", "NSWindowDidChangeOcclusionStateNotification", st->window);

    pin_contents_top_left(st);

    // Attach macOS 14+ CADisplayLink directly to NSView (avoids CVDisplayLink teardown races).
    st->display_link = MSG2(id, st->view, sel_registerName("displayLinkWithTarget:selector:"),
                            id, st->view, SEL, sel_registerName("hdarwOnTick:"));
    if (st->display_link) {
        Class rl_cls = objc_getClass("NSRunLoop");
        id main_rl = MSG0(id, rl_cls, sel_registerName("mainRunLoop"));
        // Common modes include the event-tracking mode, so ticks keep coming during a live resize.
        MSG2(void, st->display_link, sel_registerName("addToRunLoop:forMode:"),
             id, main_rl, id, (id)NSRunLoopCommonModes);
    }
    request_full_frame_rate(st);

    hdarw_set_title(st, title_ptr, title_len);
    if (flags & 16u) hdarw_window_command(st, CMD_COMPACT_TITLEBAR);
    else if (flags & 8u) hdarw_window_command(st, CMD_INTEGRATED_TITLEBAR_ON);
    if (flags & 64u) MSG0(void, st->window, sel_registerName("center"));
    else if (!(flags & 1u)) {
        // Keep the new window's title bar distinct from its visible sibling.
        DarwinWinState *previous = for_window(MSG0(id, app, sel_registerName("keyWindow")));
        if (previous && previous != st) {
            CGRect other = MSG0(CGRect, previous->window, sel_registerName("frame"));
            CGPoint next = { other.origin.x + 22, other.origin.y + other.size.height - 22 };
            MSG1(CGPoint, st->window, sel_registerName("cascadeTopLeftFromPoint:"), CGPoint, next);
        }
    }
#ifdef HIRSEL_REPLAY_WINDOW
    // A native replay needs a drawable without taking keyboard or pointer input.
    MSG1(void, st->window, sel_registerName("setIgnoresMouseEvents:"), BOOL, 1);
    MSG0(void, st->window, sel_registerName("orderFrontRegardless"));
#else
    if (!(flags & 1u)) {
        MSG1(void, st->window, sel_registerName("makeKeyAndOrderFront:"), id, NULL);
        MSG1(void, app, sel_registerName("activateIgnoringOtherApps:"), BOOL, 1);
    }
#endif
    CGFloat backing = MSG0(CGFloat, st->window, sel_registerName("backingScaleFactor"));
    if (backing > 0.0) st->scale = (float)backing;
    MSG1(void, st->metal_layer, sel_registerName("setContentsScale:"), CGFloat, (CGFloat)st->scale);

    // A render root starts focused. An initially hidden window (or one
    // still waiting for activation) has never received a resign-key note.
    if (!MSG0(BOOL, st->window, sel_registerName("isKeyWindow")))
        push_event(st, EV_FOCUS, 0, 0, 0, 0);
    emit_window_state(st);
    deliver_launch_events(st);
    if (out_meta_ptr && out_meta_len >= 4u) {
        out_meta_ptr[0] = (uint64_t)(uintptr_t)st->metal_layer;
        // Wake token for hdarg_wake_pump: the NSApplication that receives its wake event.
        out_meta_ptr[1] = (uint64_t)(uintptr_t)app;
        out_meta_ptr[2] = (uint64_t)(uint32_t)(st->scale * 120.0f);
        out_meta_ptr[3] = st->window_id;
    }

    objc_autoreleasePoolPop(pool);
    return st;
}

void *hdarw_open(
    const uint8_t *title_ptr, uint64_t title_len,
    uint32_t width, uint32_t height,
    uint64_t *out_meta_ptr, uint64_t out_meta_len)
{
    return hdarw_open_configured(title_ptr, title_len, width, height, 0, out_meta_ptr, out_meta_len);
}

void hdarw_close(void *win) {
    void *pool = objc_autoreleasePoolPush();
    DarwinWinState *st = (DarwinWinState *)win;
    if (st) {
        // A custom sheet has its own Hirsel window lifetime. Cancel from
        // either end and let a late completion find its owner by id.
        if (st->sheet_parent) {
            DarwinWinState *owner = for_id(st->sheet_parent);
            if (owner && owner->sheet_child == st->window_id) hdarw_cancel_dialog(owner);
        }
        if (st->sheet_child) {
            DarwinWinState *child = for_id(st->sheet_child);
            if (child) child->sheet_parent = 0;
        }
        DarwinWinState **link = &g_windows;
        while (*link && *link != st) link = &(*link)->next;
        if (*link) *link = st->next;
        while (st->plugins) remove_plugin(st, st->plugins, 0);
        SEND0(void, st->a11y_roots, "release");
        if (st->custom_menu && MSG0(id, NSApp, sel_registerName("mainMenu")) == st->custom_menu)
            select_menu(front_window());
        MSG0(void, st->custom_menu, sel_registerName("release"));
        MSG0(void, st->dock_menu, sel_registerName("release"));
        remove_status_item(st);
        MSG0(void, st->popup, sel_registerName("release"));
        if (st->sheet) {
            hdarw_cancel_dialog(st);
            MSG0(void, st->sheet, sel_registerName("release"));
            st->sheet = NULL;
        }
        MSG1(void, st->window, sel_registerName("setDelegate:"), id, NULL);
        if (st->display_link) {
            MSG0(void, st->display_link, sel_registerName("invalidate"));
        }
        if (st->view) {
            Class nc_cls = objc_getClass("NSNotificationCenter");
            id nc = MSG0(id, nc_cls, sel_registerName("defaultCenter"));
            MSG1(void, nc, sel_registerName("removeObserver:"), id, st->view);
        }
        clear_mark(st);
        clear_ime_context(st);
        MSG0(void, st->clipboard_data, sel_registerName("release"));
        clear_drag_event(st);
        MSG0(void, st->drag_session, sel_registerName("release"));
        if (st->last_down_event) {
            MSG0(void, st->last_down_event, sel_registerName("release"));
            st->last_down_event = NULL;
        }
        if (st->window) {
            if (!st->closed) MSG0(void, st->window, sel_registerName("close"));
            MSG0(void, st->window, sel_registerName("release"));
        }
        if (st->view) {
            MSG1(void, st->view, sel_registerName("setAccessibilityChildren:"), id, NULL);
            MSG0(void, st->view, sel_registerName("release"));
        }
        for (uint32_t k = 0; k < st->a11y_count; k++) {
            if (st->a11y_elems[k]) MSG0(void, st->a11y_elems[k], sel_registerName("release"));
        }
        st->a11y_count = 0u;
        st->a11y_focused = NULL;
        st->closed = 1;
        for (uint32_t i = 0; i < RING_CAP; ++i) {
            free_payload(&st->queued[i]);
            free_payload(&st->delivered[i]);
        }
        if (g_dispatching || g_waiting) {
            st->next = g_retired;
            g_retired = st;
        } else free(st);
    }
    objc_autoreleasePoolPop(pool);
}

// The nested tracking loop is over. Restore the window’s selected presentation mode.
static void end_tracking(DarwinWinState *st) {
    if (st && !st->closed && g_dispatching == 0 && st->sync_present) {
        st->sync_present = 0;
        present_pending(st);
        MSG1(void, st->metal_layer, sel_registerName("setPresentsWithTransaction:"), BOOL, 0);
        if (st->low_latency) apply_low_latency(st, 1);
        st->resized_since_tick = 0;
        // Reclaim any unused backing area on the first normal redraw. This
        // is housekeeping, not a second timed geometry notification.
        CGSize backing = MSG0(CGSize, st->metal_layer, sel_registerName("drawableSize"));
        if (!st->closed && (backing.width != st->width * st->scale ||
                            backing.height != st->height * st->scale)) {
            uint64_t previous = st->event_us;
            st->event_us = 0;
            push_event(st, EV_RESIZE, st->width, st->height, 0, 0);
            st->event_us = previous;
        }
    }
}

static BOOL window_zoomed_or_miniaturized(DarwinWinState *st) {
    return MSG0(BOOL, st->window, sel_registerName("isZoomed")) || MSG0(BOOL, st->window, sel_registerName("isMiniaturized"));
}

static CGPoint content_point(DarwinWinState *st, CGPoint loc) {
    return MSG2(CGPoint, st->view, sel_registerName("convertPoint:fromView:"), CGPoint, loc, id, NULL);
}

// Hand only a press approved by the app's WindowDrag hit test to the window
// server. It can consume the release, so finish the app's capture here.
static void run_window_drag(DarwinWinState *st) {
    st->pending_drag = 0;
    id ev = st->last_down_event;
    uint64_t pressed = MSG0(uint64_t, (id)objc_getClass("NSEvent"), sel_registerName("pressedMouseButtons"));
    if (!ev || !(st->buttons_down & 1u) || !(pressed & 1ull)) return;
    g_dispatching += 1;
    if (st->integrated_titlebar) MSG1(void, st->window, sel_registerName("setMovable:"), BOOL, 1);
    MSG1(void, st->window, sel_registerName("performWindowDragWithEvent:"), id, ev);
    g_dispatching -= 1;
    end_tracking(st);
    if (st->closed) return;
    if (st->integrated_titlebar) MSG1(void, st->window, sel_registerName("setMovable:"), BOOL, 0);
    if (st->buttons_down & 1u) {
        st->buttons_down &= ~1u;
        CGPoint loc = MSG0(CGPoint, st->window, sel_registerName("mouseLocationOutsideOfEventStream"));
        CGPoint p = content_point(st, loc);
        push_event(st, EV_POINTER_UP, f32_bits((float)p.x), f32_bits((float)p.y), 0u, 0u);
    }
}

// The shortcuts of the app and Window menus (install_main_menu). The Edit menu's shortcuts
// are not here: they reach the app as the key presses they are.
static BOOL menu_shortcut(DarwinWinState *st, id app, id ev, uint32_t mods) {
    uint32_t ch = first_scalar(MSG0(id, ev, sel_registerName("charactersIgnoringModifiers")));
    if (ch >= 'A' && ch <= 'Z') ch += 32u;
    if (ch == 'q' && mods == MOD_META) {
        view_on_quit(NULL, NULL, NULL);
        return 1;
    }
    const char *action = NULL;
    id receiver = st->window;
    if (ch == 'h' && mods == MOD_META) {
        action = "hide:";
        receiver = app;
    } else if (ch == 'h' && mods == (MOD_META | MOD_ALT)) {
        action = "hideOtherApplications:";
        receiver = app;
    } else if (ch == 'w' && mods == MOD_META && st->menu_keys.close) {
        // A disabled Close Tab must never fall through to Close Window.
        menu_action(NULL, NULL, st->menu_keys.close);
        return 1;
    } else if (ch == 'w' && (mods == MOD_META ||
               (st->menu_keys.close && mods == (MOD_META | MOD_SHIFT)))) {
        action = "performClose:";
    } else if (ch == 'm' && mods == MOD_META) {
        action = "performMiniaturize:";
    } else if (ch == 'f' && mods == (MOD_META | MOD_CTRL)) {
        action = "toggleFullScreen:";
    }
    if (!action) {
        // Preserve the text editor's physical down/up and repeat semantics.
        if (mods == MOD_META && (ch == 'x' || ch == 'c' || ch == 'v' || ch == 'z' || ch == 'a')) return 0;
        if (mods == (MOD_META | MOD_SHIFT) && ch == 'z') return 0;
        if (!st->custom_menu) return 0;
        if ((mods == MOD_META || mods == (MOD_META | MOD_SHIFT)) && ch >= 'a' && ch <= 'z') {
            uint32_t index = ch - 'a';
            unsigned shift = (mods & MOD_SHIFT) != 0;
            id item = st->menu_keys.command[shift][index];
            if (item) {
                menu_action(NULL, NULL, item);
                return 1; // Also consume a disabled command, e.g. Save a Copy.
            }
            // If only the other variant is registered, the app owns this
            // key. AppKit can otherwise turn Command-D into Shift-Command-D.
            if (st->menu_keys.command[!shift][index]) return 0;
        }
        return MSG1(BOOL, st->custom_menu, sel_registerName("performKeyEquivalent:"), id, ev);
    }
    g_dispatching += 1;
    MSG1(void, receiver, sel_registerName(action), id, NULL);
    g_dispatching -= 1;
    end_tracking(st);
    return 1;
}

// Mouse moves can be sent to the key window even when a different window
// covers the point. Check the event's position, not a later global sample.
static BOOL pointer_over_window(DarwinWinState *st, CGPoint loc) {
    if (!MSG0(BOOL, st->window, sel_registerName("isKeyWindow"))) return 0;
    CGPoint p = MSG1(CGPoint, st->window, sel_registerName("convertPointToScreen:"), CGPoint, loc);
    int64_t top = MSG2(int64_t, (id)objc_getClass("NSWindow"),
        sel_registerName("windowNumberAtPoint:belowWindowWithWindowNumber:"), CGPoint, p, int64_t, 0);
    return top == MSG0(int64_t, st->window, sel_registerName("windowNumber"));
}

static void hover_at(DarwinWinState *st, CGPoint loc, CGPoint p) {
    if (p.x < 0 || p.y < 0 || p.x >= st->width || p.y >= st->height || !pointer_over_window(st, loc)) {
        pointer_left(st);
        return;
    }
    if (!st->pointer_inside) apply_cursor(st->cursor_kind);
    st->pointer_inside = 1;
    push_event(st, EV_POINTER_MOVE, f32_bits((float)p.x), f32_bits((float)p.y), 0, 0);
}

static BOOL is_gesture(uint64_t type) {
    return type == 18 || type == 22 || type == 30 || type == 31 || type == 32;
}

// A gesture stays on the surface where it began. The cursor may cross
// a view boundary and a pan can continue through inertial scrolling.
static BOOL native_gesture(DarwinWinState *st, id ev, uint64_t type, BOOL hit) {
    if (type != 22 && type != 30 && type != 18) return hit;
    uint64_t phase = SEND0(uint64_t, ev, "phase");
    uint64_t momentum = type == 22 ? SEND0(uint64_t, ev, "momentumPhase") : 0;
    if (!phase && !momentum) return hit;
    uint8_t *owner = &st->gesture_owner[type == 22 ? 0 : type == 30 ? 1 : 2];
    if (!*owner || (phase & (1 | 32))) *owner = hit ? 2 : 1;
    BOOL native = *owner == 2;
    if ((phase & 16) || (momentum & (8 | 16)) || (type != 22 && (phase & 8))) *owner = 0;
    return native;
}

// Use the original event's coordinates and deltas. Apps can consume raw
// gesture phases without also zooming twice via the legacy Ctrl+wheel.
static void gesture_event(DarwinWinState *st, id ev, uint64_t type) {
    CGPoint loc = SEND0(CGPoint, ev, "locationInWindow");
    CGPoint p = content_point(st, loc);
    uint32_t mods = event_mods(ev);
    uint32_t phase = 0, momentum = 0, kind = 0;
    float dx = 0, dy = 0;
    if (type == 22) {
        phase = (uint32_t)SEND0(uint64_t, ev, "phase");
        momentum = (uint32_t)SEND0(uint64_t, ev, "momentumPhase");
        if (!st->buttons_down && (phase == 0 || phase == 1) && !momentum)
            hover_at(st, loc, p);
        dx = SEND0(CGFloat, ev, "scrollingDeltaX");
        dy = SEND0(CGFloat, ev, "scrollingDeltaY");
        if (!SEND0(BOOL, ev, "hasPreciseScrollingDeltas")) {
            dx *= 10;
            dy *= 10;
        } else if (st->trackpad_gestures && (phase || momentum)) kind = 1;
    } else if (type == 30) {
        float delta = SEND0(CGFloat, ev, "magnification");
        if (st->trackpad_gestures) {
            kind = 2;
            phase = (uint32_t)SEND0(uint64_t, ev, "phase");
            dx = delta;
        } else {
            mods = MOD_CTRL;
            dy = delta * 100;
        }
    } else if (!st->trackpad_gestures) return;
    else if (type == 18) {
        kind = 3;
        phase = (uint32_t)SEND0(uint64_t, ev, "phase");
        dx = -SEND0(float, ev, "rotation") * (3.14159265358979323846 / 180.0);
    } else if (type == 32) kind = 4;
    else {
        kind = 5;
        dx = SEND0(CGFloat, ev, "deltaX");
        dy = SEND0(CGFloat, ev, "deltaY");
    }
    if (!push_event(st, kind ? EV_GESTURE : EV_POINTER_WHEEL,
                    f32_bits(p.x), f32_bits(p.y), f32_bits(dx), f32_bits(dy))) return;
    st->ring[ring_slot(st, st->ring_count - 1) * EV_WORDS + 5] =
        mods | (kind << 16) | (kind ? (momentum ? (momentum << 8) | 16 : phase << 8) : 0);
}

// A single pass serves every window. Do not retain the polling window as
// the input target: a key, pointer event or callback may belong to a sibling.
static void pump_once(void) {
    uint32_t timeout_ms = g_poll_timeout_ms;
    void *pool = objc_autoreleasePoolPush();

    for (DarwinWinState *w = g_windows; w; w = w->next) {
        if (w->popup && !w->closed) {
            run_popup(w);
            break;
        }
        if (w->pending_drag && !w->closed) {
            run_window_drag(w);
            break; // a nested loop may have changed the list
        }
    }
    timeout_ms = sample_clipboard(timeout_ms);
    for (DarwinWinState *w = g_windows; w; w = w->next)
        if (w->ring_count) timeout_ms = 0;

    Class ns_date = objc_getClass("NSDate");
    double secs = (double)timeout_ms / 1000.0;
    id until = timeout_ms == 0u
        ? MSG0(id, ns_date, sel_registerName("distantPast"))
        : MSG1(id, ns_date, sel_registerName("dateWithTimeIntervalSinceNow:"), double, secs);

    Class ns_app_cls = objc_getClass("NSApplication");
    id app = MSG0(id, ns_app_cls, sel_registerName("sharedApplication"));
    for (int i = 0; i < 64; i++) {
        g_waiting = 1;
        id ev = MSG4(id, app, sel_registerName("nextEventMatchingMask:untilDate:inMode:dequeue:"),
                     uint64_t, ~0ull, id, until, id, (id)NSDefaultRunLoopMode, BOOL, 1);
        g_waiting = 0;
        if (!ev) break;
        until = MSG0(id, ns_date, sel_registerName("distantPast"));

        double ts = MSG0(double, ev, sel_registerName("timestamp"));
        uint64_t etype = MSG0(uint64_t, ev, sel_registerName("type"));
        id target = MSG0(id, ev, sel_registerName("window"));
        if (!target && (etype == 10u || etype == 11u || etype == 12u))
            target = MSG0(id, app, sel_registerName("keyWindow"));
        DarwinWinState *st = for_window(target);
        if (st) st->event_us = ts > 0 ? (uint64_t)(ts * 1e6) : 0;
        BOOL is_down = etype == 1u || etype == 3u || etype == 25u;  // Left / Right / Other MouseDown
        BOOL is_up = etype == 2u || etype == 4u || etype == 26u;    // Left / Right / Other MouseUp
        BOOL is_drag = etype == 6u || etype == 7u || etype == 27u;  // Left / Right / Other MouseDragged
        BOOL watch_titlebar = 0;
        BOOL titlebar_state = 0;
        BOOL pointer = etype == 5u || is_down || is_up || is_drag;
        // A windowless event has screen coordinates. Never interpret those,
        // or coordinates in a panel, as positions in our content view.
        if (pointer || is_gesture(etype)) {
            for (DarwinWinState *other = g_windows; other; other = other->next)
                if (other != st && !other->buttons_down) pointer_left(other);
        }
        BOOL native = 0, suppress_child = 0;
        if (st && st->plugins && !st->sheet) {
            if (pointer || is_gesture(etype)) {
                CGPoint loc = SEND0(CGPoint, ev, "locationInWindow");
                BOOL hit = !st->buttons_down && native_hit(st, content_point(st, loc));
                native = pointer ? hit : native_gesture(st, ev, etype, hit);
                suppress_child = !pointer && hit && !native;
                if (native) pointer_left(st);
                native_cursor(st, hit);
                if (!native && is_down && focused_plugin(st))
                    SEND1(BOOL, st->window, "makeFirstResponder:", id, st->view);
            } else if (etype == 10 || etype == 11 || etype == 12) {
                NativePlugin *first = focused_plugin(st);
                native = first != NULL;
                if (first && etype == 10 && plugin_tab(st, first, ev, event_mods(ev))) {
                    // Finish the handoff before routing any following keys.
                    st->event_us = 0;
                    break;
                }
            }
            sync_native_focus(st);
        }
        if (!st || st->sheet || native) {
            // Let AppKit own its panels, embedded children and field editors.
            g_dispatching += 1;
            MSG1(void, app, sel_registerName("sendEvent:"), id, ev);
            g_dispatching -= 1;
            end_tracking(st);
            if (st && st->closed) break;
            if (native) sync_native_focus(st);
            if (st) st->event_us = 0;
            continue;
        }
        uint32_t logical_key = 0;
        if (etype == 10 || etype == 11 || etype == 12) {
            uint16_t scan = SEND0(uint16_t, ev, "keyCode");
            if (etype != 12) logical_key = event_key_code(st, ev, scan, etype == 11);
            if (st->watch_keyboard) {
                uint64_t flags = SEND0(uint64_t, ev, "modifierFlags");
                uint32_t mods = event_mods(ev) | ((flags & (1ull << 16)) ? 16 : 0)
                    | ((flags & (1ull << 23)) ? 32 : 0);
                uint32_t phase = etype == 12 ? 4 : etype == 11 ? 3 : SEND0(BOOL, ev, "isARepeat") ? 2 : 1;
                push_event(st, EV_PHYSICAL_KEY, phase, scan, mods, logical_key);
            } else if (etype == 12) push_event(st, EV_MODIFIERS, event_mods(ev), 0, 0, 0);
        }
        if (pointer) {
            CGPoint loc = MSG0(CGPoint, ev, sel_registerName("locationInWindow"));
            CGPoint p = content_point(st, loc);
            float fx = (float)p.x;
            float fy = (float)p.y;
            // The system title bar and the screen around the window are not the app's.
            BOOL inside = fx >= 0.0f && fy >= 0.0f && fx < (float)st->width && fy < (float)st->height;
            // ui_core buttons: 0 primary, 1 secondary, 2 middle. Further buttons are not reported.
            uint32_t button = 0u;
            BOOL known = 1;
            if (etype == 3u || etype == 4u) button = 1u;
            // A Control-click is a secondary click on macOS. Match the
            // release to the press even if Control was released first.
            if (etype == 1u) st->control_click = inside && (event_mods(ev) & MOD_CTRL);
            if ((etype == 1u || etype == 2u) && st->control_click) button = 1u;
            if (etype == 2u) st->control_click = 0;
            if (etype == 25u || etype == 26u) {
                button = 2u;
                known = MSG0(int64_t, ev, sel_registerName("buttonNumber")) == 2;
            }
            if (etype == 5u) {
                hover_at(st, loc, p);
            } else if (is_drag) {
                // A drag keeps reporting past the window's edge: the app holds the capture.
                if (etype == 6u && (st->buttons_down & 1u)) {
                    clear_drag_event(st);
                    st->drag_event = MSG0(id, ev, sel_registerName("retain"));
                }
                if (st->buttons_down) push_event(st, EV_POINTER_MOVE, f32_bits(fx), f32_bits(fy), 0, 0);
            } else if (is_down) {
                if (inside && known) {
                    uint32_t clicks = (uint32_t)MSG0(int64_t, ev, sel_registerName("clickCount"));
                    if (clicks < 1u) clicks = 1u;
                    if (clicks > 0xffffu) clicks = 0xffffu;
                    st->pointer_inside = 1;
                    st->buttons_down |= 1u << button;
                    if (button == 0u) {
                        clear_drag_event(st);
                        if (st->last_down_event) MSG0(void, st->last_down_event, sel_registerName("release"));
                        st->last_down_event = MSG0(id, ev, sel_registerName("retain"));
                        st->titlebar_acted = 0;
                        watch_titlebar = st->integrated_titlebar;
                        if (watch_titlebar) titlebar_state = window_zoomed_or_miniaturized(st);
                    }
                    push_event(st, EV_POINTER_DOWN, f32_bits(fx), f32_bits(fy), button, event_mods(ev) | (clicks << 8));
                }
            } else if (known && (st->buttons_down & (1u << button))) {
                st->buttons_down &= ~(1u << button);
                if (button == 0u) clear_drag_event(st);
                push_event(st, EV_POINTER_UP, f32_bits(fx), f32_bits(fy), button, event_mods(ev));
                if (!st->buttons_down && (!inside || !pointer_over_window(st, loc))) pointer_left(st);
            }
        } else if (is_gesture(etype)) {
            gesture_event(st, ev, etype);
        } else if (etype == 10u || etype == 11u) { // KeyDown / KeyUp
            uint32_t mods = event_mods(ev);
            if (etype == 10u && (mods & (MOD_META | MOD_CTRL | MOD_ALT))) {
                // Keys never reach sendEvent, so the menu bar's shortcuts are acted on here.
                BOOL taken = menu_shortcut(st, app, ev, mods);
                if (st->closed) break;
                if (taken) { st->event_us = 0; continue; }
            }
            if (etype == 10u && st->ime_active) {
                // Let the input method see the key first. Text it commits and compositions it
                // changes arrive through the NSTextInputClient methods; then the key is done.
                BOOL was_marked = st->ime_marked;
                st->ime_consumed = 0;
                id ctx = MSG0(id, st->view, sel_registerName("inputContext"));
                BOOL handled = ctx ? MSG1(BOOL, ctx, sel_registerName("handleEvent:"), id, ev) : 0;
                if (st->closed) break;
                if (st->ime_consumed || (handled && was_marked)) { st->event_us = 0; continue; }
            }
            uint32_t cp = first_scalar(MSG0(id, ev, sel_registerName("characters")));
            // Text comes from printable characters typed without Control or Command.
            if (cp < 0x20u || cp == 0x7fu || (cp >= 0xf700u && cp <= 0xf8ffu) || (mods & (MOD_CTRL | MOD_META))) cp = 0u;
            uint32_t repeat = etype == 10u && MSG0(BOOL, ev, sel_registerName("isARepeat"));
            push_event(st, (etype == 10u) ? EV_KEY_DOWN : EV_KEY_UP, cp, logical_key, mods, repeat);
            if (etype == 10 && logical_key == 9 && st->plugins) {
                st->event_us = 0;
                break;
            }
        }
        // Key events stay out of the responder chain: the view implements no keyDown:, so
        // AppKit would beep on every key.
        if (etype != 10u && etype != 11u && !suppress_child) {
            g_dispatching += 1;
            MSG1(void, app, sel_registerName("sendEvent:"), id, ev);
            g_dispatching -= 1;
            end_tracking(st);
            // The window may have been closed and its state freed while this was suspended.
            if (st->closed) break;
            if (watch_titlebar && window_zoomed_or_miniaturized(st) != titlebar_state) st->titlebar_acted = 1;
            // The app decides whether a press starts a window move after this
            // batch. A second press must not replace last_down_event while a
            // decision for the released press is still outstanding.
            if (etype == 2u && st->integrated_titlebar) break;
        }
        st->event_us = 0;
    }

    sample_clipboard(0);
    for (DarwinWinState *w = g_windows; w; w = w->next) {
        w->event_us = 0;
        note_geometry(w);
    }
    objc_autoreleasePoolPop(pool);
}

uint32_t hdarw_poll_events(void *win, uint32_t timeout_ms, uint32_t *ring_out_ptr, uint64_t ring_out_len) {
    DarwinWinState *st = (DarwinWinState *)win;
    if (!st) return 0u;
    g_poll_timeout_ms = timeout_ms;
    // No pool is held on this stack across the switch: the fiber's pools must nest on their own.
    if (!fiber_resume()) pump_once();
    return hdarw_drain_events(win, ring_out_ptr, ring_out_len);
}

// Drain the other windows without advancing the shared event fiber. In
// particular, live resize must wait for the owner of the resize to render.
uint32_t hdarw_drain_events(void *win, uint32_t *ring_out_ptr, uint64_t ring_out_len) {
    DarwinWinState *st = win;
    if (!st) return 0;
    void *pool = objc_autoreleasePoolPush();
    for (uint32_t i = 0; i < st->delivered_count; ++i) free_payload(&st->delivered[i]);
    uint64_t max_ev = ring_out_len / EV_WORDS;
    uint32_t emitted = 0u;
    while (st->ring_count > 0u && (uint64_t)emitted < max_ev) {
        uint32_t slot = st->ring_head;
        st->delivered[emitted] = st->queued[slot];
        st->queued_bytes -= st->queued[slot].len;
        publish_selection(st->delivered[emitted].selection);
        st->queued[slot] = (Payload){0};
        memcpy(&ring_out_ptr[(uint64_t)emitted * EV_WORDS], &st->ring[slot * EV_WORDS], EV_WORDS * sizeof(uint32_t));
        st->ring_head = (st->ring_head + 1u) % RING_CAP;
        st->ring_count -= 1u;
        emitted += 1u;
    }

    st->delivered_count = emitted;
    objc_autoreleasePoolPop(pool);
    return emitted;
}

// Pauses or resumes the display link. A live resize draws from its own notifications, so it
// does not depend on ticks.
void hdarw_set_frame_ticks(void *win, uint32_t on) {
    DarwinWinState *st = (DarwinWinState *)win;
    if (!st || !st->display_link) return;
    BOOL paused = on ? 0 : 1;
    if (paused != st->ticks_paused) {
        st->sample_pending = 0;
        st->ticks_paused = paused;
        MSG1(void, st->display_link, sel_registerName("setPaused:"), BOOL, paused);
    }
}

// Pack the most recent display-link interval and the nominal minimum period.
// A paused link samples at most one tick per 250 ms of activity. That tick
// never schedules an app frame, and no timer runs while the window is idle.
uint64_t hdarw_trace_refresh(void *win, uint64_t events) {
    DarwinWinState *st = win;
    if (!st || !st->display_link) return 0;
    uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000;
    int fresh = st->sampled_us && now - st->sampled_us <= 250000;
    if (events && !fresh && st->ticks_paused && !st->sample_pending) {
        st->sample_pending = 1;
        MSG1(void, st->display_link, sel_registerName("setPaused:"), BOOL, 0);
    }
    return ((uint64_t)st->nominal_us << 32) | (fresh ? st->interval_us : 0);
}

// Reserve the compact toolbar's height but leave it empty and transparent. AppKit
// owns the buttons' frames and hit targets, including through live resize and zoom.
static void set_compact_toolbar(id window, BOOL compact) {
    id toolbar = NULL;
    if (compact) {
        static const uint8_t name[] = "HirselTitlebar";
        id identifier = make_nsstring(name, sizeof(name) - 1u);
        id alloc = MSG0(id, (id)objc_getClass("NSToolbar"), sel_registerName("alloc"));
        toolbar = MSG1(id, alloc, sel_registerName("initWithIdentifier:"), id, identifier);
        MSG0(void, identifier, sel_registerName("release"));
    }
    // NSWindowToolbarStyleUnifiedCompact / Automatic, NSTitlebarSeparatorStyleNone / Automatic.
    MSG1(void, window, sel_registerName("setToolbarStyle:"), int64_t, compact ? 4 : 0);
    MSG1(void, window, sel_registerName("setTitlebarSeparatorStyle:"), int64_t, compact ? 1 : 0);
    MSG1(void, window, sel_registerName("setToolbar:"), id, toolbar);
    if (toolbar) MSG0(void, toolbar, sel_registerName("release"));
}

// Window operations the app asks for (ui_core.window CMD_*).
void hdarw_window_command(void *win, uint32_t command) {
    DarwinWinState *st = (DarwinWinState *)win;
    if (!st || !st->window || st->closed) return;
    void *pool = objc_autoreleasePoolPush();
    uint64_t style = MSG0(uint64_t, st->window, sel_registerName("styleMask"));
    BOOL fullscreen = (style & NS_STYLE_FULLSCREEN) != 0u;
    switch (command) {
        case CMD_MINIMIZE:
            MSG1(void, st->window, sel_registerName("miniaturize:"), id, NULL);
            break;
        case CMD_TOGGLE_MAXIMIZE:
            MSG1(void, st->window, sel_registerName("zoom:"), id, NULL);
            break;
        case CMD_ENTER_FULLSCREEN:
            if (!fullscreen) MSG1(void, st->window, sel_registerName("toggleFullScreen:"), id, NULL);
            break;
        case CMD_EXIT_FULLSCREEN:
            if (fullscreen) MSG1(void, st->window, sel_registerName("toggleFullScreen:"), id, NULL);
            break;
        case CMD_BEGIN_MOVE:
            // AppKit tracks the drag in a nested loop, which has to run on the event fiber.
            st->pending_drag = 1;
            break;
        case CMD_INTEGRATED_TITLEBAR_ON:
        case CMD_COMPACT_TITLEBAR:
        case CMD_INTEGRATED_TITLEBAR_OFF: {
            BOOL on = command != CMD_INTEGRATED_TITLEBAR_OFF;
            BOOL compact = command == CMD_COMPACT_TITLEBAR;
            if (on == st->integrated_titlebar && compact == st->compact_titlebar) break;
            st->integrated_titlebar = on;
            uint64_t next = on ? (style | NS_STYLE_FULL_SIZE_CONTENT) : (style & ~NS_STYLE_FULL_SIZE_CONTENT);
            MSG1(void, st->window, sel_registerName("setStyleMask:"), uint64_t, next);
            MSG1(void, st->window, sel_registerName("setTitlebarAppearsTransparent:"), BOOL, on);
            // NSWindowTitleVisible = 0, NSWindowTitleHidden = 1.
            MSG1(void, st->window, sel_registerName("setTitleVisibility:"), int64_t, on ? 1 : 0);
            if (compact != st->compact_titlebar) {
                st->compact_titlebar = compact;
                set_compact_toolbar(st->window, compact);
            }
            // WindowServer can start moving the native titlebar before our event
            // pump gets the press. Reserve it for the app while tabs occupy it.
            MSG1(void, st->window, sel_registerName("setMovable:"), BOOL, !on);
            // Changing the style mask can drop the first responder.
            MSG1(BOOL, st->window, sel_registerName("makeFirstResponder:"), id, st->view);
            break;
        }
        case CMD_TITLEBAR_DOUBLE_CLICK: {
            // AppKit's title bar may have handled the same double click already.
            if (st->titlebar_acted) {
                st->titlebar_acted = 0;
                break;
            }
            // System Settings > Desktop & Dock > "Double-click a window's title bar to".
            id defaults = MSG0(id, (id)objc_getClass("NSUserDefaults"), sel_registerName("standardUserDefaults"));
            id key = make_nsstring((const uint8_t *)"AppleActionOnDoubleClick", 24u);
            id action = MSG1(id, defaults, sel_registerName("stringForKey:"), id, key);
            MSG0(void, key, sel_registerName("release"));
            const char *name = action ? MSG0(const char *, action, sel_registerName("UTF8String")) : NULL;
            if (name && strcmp(name, "None") == 0) break;
            if (name && strcmp(name, "Minimize") == 0) {
                MSG1(void, st->window, sel_registerName("miniaturize:"), id, NULL);
            } else {
                MSG1(void, st->window, sel_registerName("zoom:"), id, NULL);
            }
            break;
        }
        default:
            // CMD_WINDOW_MENU: macOS has no per-window menu.
            break;
    }
    if (!st->closed) emit_window_state(st);
    objc_autoreleasePoolPop(pool);
}

// Smallest content size the user can resize the window to, in points. Zero lifts the limit.
void hdarw_set_min_size(void *win, uint32_t width, uint32_t height) {
    DarwinWinState *st = (DarwinWinState *)win;
    if (!st || !st->window || st->closed) return;
    void *pool = objc_autoreleasePoolPush();
    CGSize max = MSG0(CGSize, st->window, sel_registerName("contentMaxSize"));
    if (width <= max.width && height <= max.height &&
        width * st->scale <= MAX_SURFACE && height * st->scale <= MAX_SURFACE) {
        CGSize size = { (CGFloat)width, (CGFloat)height };
        MSG1(void, st->window, sel_registerName("setContentMinSize:"), CGSize, size);
    }
    objc_autoreleasePoolPop(pool);
}

// ui_core.style.cursor_to_u32
void hdarw_set_cursor(void *win, uint32_t cursor_kind) {
    void *pool = objc_autoreleasePoolPush();
    DarwinWinState *st = (DarwinWinState *)win;
    if (st && !st->closed) {
        // NSCursor is shared. A background window draining a stale leave
        // event must not change the cursor over the new key window.
        st->cursor_kind = cursor_kind;
        if ((st->pointer_inside || st->buttons_down) && !st->sheet &&
            MSG0(BOOL, st->window, sel_registerName("isKeyWindow"))) apply_cursor(cursor_kind);
    }
    objc_autoreleasePoolPop(pool);
}

// ============================================================================
// NSAccessibility bridge
// ============================================================================

static float a11y_f32(uint32_t bits) {
    float f;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

// ui_core.a11y.A11Y_FLAG_*.
#define A11Y_FOCUSED    (1u << 0)
#define A11Y_DISABLED   (1u << 1)
#define A11Y_CHECKABLE  (1u << 2)
#define A11Y_CHECKED    (1u << 3)
#define A11Y_MIXED      (1u << 4)
#define A11Y_SELECTABLE (1u << 5)
#define A11Y_SELECTED   (1u << 6)
#define A11Y_EXPANDABLE (1u << 7)
#define A11Y_EXPANDED   (1u << 8)
#define A11Y_TOGGLE     (1u << 9)
#define A11Y_PRESSED    (1u << 10)
#define A11Y_POPUP      (1u << 11)
#define A11Y_MODAL      (1u << 12)
#define A11Y_READ_ONLY  (1u << 13)
#define A11Y_MULTILINE  (1u << 14)
#define A11Y_RANGE      (1u << 15)
#define A11Y_VERTICAL   (1u << 16)
#define A11Y_CLICKABLE  (1u << 17)
#define A11Y_INCREMENT  (1u << 18)
#define A11Y_DECREMENT  (1u << 19)

// ui_core.a11y.role_to_u32.
enum {
    AR_WINDOW = 0, AR_GROUP, AR_BUTTON, AR_LABEL, AR_TEXT_INPUT, AR_SCROLL_VIEW, AR_IMAGE,
    AR_DIALOG, AR_CHECKBOX, AR_SWITCH, AR_RADIO, AR_RADIO_GROUP, AR_SLIDER, AR_SPIN_BUTTON,
    AR_PROGRESS_BAR, AR_COMBO_BOX, AR_LIST_BOX, AR_OPTION, AR_MENU, AR_MENU_BAR, AR_MENU_ITEM,
    AR_MENU_ITEM_CHECKBOX, AR_MENU_ITEM_RADIO, AR_TAB_LIST, AR_TAB, AR_TAB_PANEL, AR_TREE,
    AR_TREE_ITEM, AR_TABLE, AR_ROW, AR_CELL, AR_COLUMN_HEADER, AR_LIST, AR_LIST_ITEM,
    AR_TOOLBAR, AR_SEPARATOR, AR_TOOLTIP, AR_ALERT, AR_STATUS, AR_HEADING, AR_LINK
};

// The NSAccessibilityRole of a node. Where AppKit has no role of its own it is the role its
// own controls use: a tab is a radio button with the tab-button subrole, a list option is
// static text, a tree row is an outline row.
static const char *a11y_role_name(uint32_t role, uint32_t flags) {
    switch (role) {
        case AR_BUTTON:
            if (flags & A11Y_TOGGLE) return "AXCheckBox";
            return (flags & A11Y_POPUP) ? "AXPopUpButton" : "AXButton";
        case AR_LABEL: return "AXStaticText";
        case AR_TEXT_INPUT: return (flags & A11Y_MULTILINE) ? "AXTextArea" : "AXTextField";
        case AR_SCROLL_VIEW: return "AXScrollArea";
        case AR_IMAGE: return "AXImage";
        case AR_CHECKBOX: return "AXCheckBox";
        case AR_SWITCH: return "AXCheckBox";
        case AR_RADIO: return "AXRadioButton";
        case AR_RADIO_GROUP: return "AXRadioGroup";
        case AR_SLIDER: return "AXSlider";
        case AR_SPIN_BUTTON: return "AXIncrementor";
        case AR_PROGRESS_BAR: return "AXProgressIndicator";
        // One that is pressed to open its list is a pop-up button; one that is typed into is
        // a combo box around its text field.
        case AR_COMBO_BOX: return (flags & A11Y_CLICKABLE) ? "AXPopUpButton" : "AXComboBox";
        case AR_LIST_BOX: return "AXList";
        case AR_OPTION: return "AXStaticText";
        case AR_MENU: return "AXMenu";
        case AR_MENU_BAR: return "AXMenuBar";
        case AR_MENU_ITEM:
        case AR_MENU_ITEM_CHECKBOX:
        case AR_MENU_ITEM_RADIO: return "AXMenuItem";
        case AR_TAB_LIST: return "AXTabGroup";
        case AR_TAB: return "AXRadioButton";
        case AR_TREE: return "AXOutline";
        case AR_TREE_ITEM: return "AXRow";
        case AR_TABLE: return "AXTable";
        case AR_ROW: return "AXRow";
        case AR_CELL:
        case AR_COLUMN_HEADER: return "AXCell";
        case AR_LIST: return "AXList";
        case AR_TOOLBAR: return "AXToolbar";
        case AR_SEPARATOR: return "AXSplitter";
        case AR_TOOLTIP: return "AXHelpTag";
        case AR_HEADING: return "AXHeading";
        case AR_LINK: return "AXLink";
        default: return "AXGroup";
    }
}

static const char *a11y_subrole_name(uint32_t role, uint32_t flags) {
    switch (role) {
        case AR_BUTTON: return (flags & A11Y_TOGGLE) ? "AXToggle" : NULL;
        case AR_DIALOG: return "AXDialog";
        case AR_SWITCH: return "AXSwitch";
        case AR_TAB: return "AXTabButton";
        case AR_TAB_PANEL: return "AXTabPanel";
        case AR_TREE_ITEM: return "AXOutlineRow";
        case AR_ROW: return "AXTableRow";
        case AR_ALERT: return "AXApplicationAlert";
        case AR_STATUS: return "AXApplicationStatus";
        default: return NULL;
    }
}

// Read as static text: what it says is its value, not a label on top of one.
static BOOL a11y_is_static_text(uint32_t role) {
    return role == AR_LABEL || role == AR_OPTION;
}

static id a11y_number(double v) {
    return MSG1(id, (id)objc_getClass("NSNumber"), sel_registerName("numberWithDouble:"), double, v);
}

// UTF-16 length of the first `bytes` bytes of UTF-8 text (text selections are sent as byte
// offsets, NSAccessibility counts UTF-16 units).
static uint64_t a11y_utf16_units(const uint8_t *utf8, uint32_t len, uint32_t bytes) {
    uint64_t units = 0u;
    if (bytes > len) bytes = len;
    for (uint32_t i = 0; i < bytes; i++) {
        uint8_t c = utf8[i];
        if ((c & 0xC0u) == 0x80u) continue;
        units += (c >= 0xF0u) ? 2u : 1u;
    }
    return units;
}

static id a11y_string(const uint8_t *utf8, uint64_t utf8_len, uint32_t off, uint32_t len) {
    if ((uint64_t)off + (uint64_t)len > utf8_len) return NULL;
    id s = make_nsstring(utf8 + off, len);
    return s ? MSG0(id, s, sel_registerName("autorelease")) : NULL;
}

static id a11y_cstring(const char *text) {
    return MSG1(id, (id)objc_getClass("NSString"), sel_registerName("stringWithUTF8String:"), const char *, text);
}

// Screen frames follow the window: recomputed on every sync and whenever the window moves.
static void a11y_update_frames(DarwinWinState *st) {
    if (!st->view || !st->window) return;
    for (uint32_t k = 0; k < st->a11y_count; k++) {
        if (!st->a11y_elems[k]) continue;
        CGRect r = MSG2(CGRect, st->view, sel_registerName("convertRect:toView:"), CGRect, st->a11y_rects[k], id, NULL);
        r = MSG1(CGRect, st->window, sel_registerName("convertRectToScreen:"), CGRect, r);
        MSG1(void, st->a11y_elems[k], sel_registerName("setAccessibilityFrame:"), CGRect, r);
    }
}

static uint32_t a11y_action(SEL selector) {
    if (selector == sel_registerName("accessibilityPerformPress")) return A11Y_CLICKABLE;
    if (selector == sel_registerName("accessibilityPerformShowMenu")) return A11Y_POPUP;
    if (selector == sel_registerName("accessibilityPerformIncrement")) return A11Y_INCREMENT;
    if (selector == sel_registerName("accessibilityPerformDecrement")) return A11Y_DECREMENT;
    return 0;
}

static BOOL a11y_activate(id self, uint32_t action, BOOL perform) {
    for (DarwinWinState *st = g_windows; st; st = st->next) {
        if (st->closed || st->sheet) continue;
        for (uint32_t k = 0; k < st->a11y_count; k++) {
            if (st->a11y_elems[k] != self) continue;
            if (!(st->a11y_actions[k] & action) || !SEND0(BOOL, self, "isAccessibilityEnabled")) return 0;
            CGRect r = st->a11y_rects[k];
            double cx = r.origin.x + r.size.width * 0.5, cy = r.origin.y + r.size.height * 0.5;
            if (!(r.size.width > 0 && r.size.height > 0 &&
                  cx >= 0 && cx < st->width && cy >= 0 && cy < st->height)) return 0;
            if (native_hit(st, (CGPoint){cx, cy})) return 0;
            if (!perform) return 1;
            if (action == A11Y_INCREMENT || action == A11Y_DECREMENT) {
                push_event(st, EV_ACCESSIBILITY_STEP, st->a11y_ids[k], action == A11Y_INCREMENT ? 1 : 2,
                           (uint32_t)st->a11y_version, (uint32_t)(st->a11y_version >> 32));
                if (g_waiting) notify_wake();
                return 1;
            }
            // Press and Show Menu use the control's ordinary click.
            uint32_t x = f32_bits((float)cx), y = f32_bits((float)cy);
            push_event(st, EV_POINTER_MOVE, x, y, 0, 0);
            push_event(st, EV_POINTER_DOWN, x, y, 0, 1u << 8);
            push_event(st, EV_POINTER_UP, x, y, 0, 0);
            // An idle pump is asleep in its event wait; hand it the click now.
            if (g_on_fiber && g_dispatching == 0 && g_waiting) notify_wake();
            return 1;
        }
    }
    return 0;
}

static BOOL a11y_perform(id self, SEL cmd) {
    return a11y_activate(self, a11y_action(cmd), 1);
}

#include "darwin_accessibility_text.h"

// A label can share its bounds with a real control. Do not offer a press
// on passive text, images or containers just because the class implements it.
static IMP a11y_base_allows;
static BOOL a11y_allows(id self, SEL cmd, SEL selector) {
    uint32_t action = a11y_action(selector);
    if (action) return a11y_activate(self, action, 0);
    uint32_t text = ax_text_action(selector);
    if (text) return ax_text_target(self, text) != NULL;
    return ((BOOL (*)(id, SEL, SEL))a11y_base_allows)(self, cmd, selector);
}

// Only advertise actions that the current live control can perform.
static Class a11y_element_class(void) {
    static Class cls = NULL;
    if (cls) return cls;
    Class base = objc_getClass("NSAccessibilityElement");
    Class made = objc_allocateClassPair(base, "hdarw_A11yElement", 0);
    if (!made) return base;
    class_addMethod(made, sel_registerName("accessibilityPerformPress"), (IMP)a11y_perform, "B@:");
    class_addMethod(made, sel_registerName("accessibilityPerformShowMenu"), (IMP)a11y_perform, "B@:");
    class_addMethod(made, sel_registerName("accessibilityPerformIncrement"), (IMP)a11y_perform, "B@:");
    class_addMethod(made, sel_registerName("accessibilityPerformDecrement"), (IMP)a11y_perform, "B@:");
    ax_text_methods(base, made);
    SEL allowed = sel_registerName("isAccessibilitySelectorAllowed:");
    a11y_base_allows = MSG1(IMP, base, sel_registerName("instanceMethodForSelector:"), SEL, allowed);
    if (a11y_base_allows) class_addMethod(made, allowed, (IMP)a11y_allows, "B@::");
    objc_registerClassPair(made);
    cls = made;
    return cls;
}

// Mirrors the packed ui_core.a11y tree (pack_wire; nodes in pre-order with child counts) as
// NSAccessibilityElement objects under the view, with each node's role, name, value and
// state, and tells assistive clients when the focused node changes. Returns the number of
// elements.
//
// The core has already left out what says nothing (unnamed layout boxes, the text inside a
// control), so every node gets an element. The one exception is the root: the NSWindow is
// the accessibility window, and the root's children attach directly to the view.
uint32_t hdarw_sync_a11y(
    void *win, uint32_t root_id, uint32_t focused_id, uint64_t version,
    const uint32_t *nodes_ptr, uint64_t nodes_len,
    const uint8_t *utf8_ptr, uint64_t utf8_len)
{
    void *pool = objc_autoreleasePoolPush();
    DarwinWinState *st = (DarwinWinState *)win;
    if (!st || !st->view || !st->window) {
        objc_autoreleasePoolPop(pool);
        return 0u;
    }
    uint64_t n = nodes_len / A11Y_WORDS;

    static id elems[A11Y_MAX];
    static uint32_t ids[A11Y_MAX];
    static uint32_t actions[A11Y_MAX];
    static uint8_t changed[A11Y_MAX];
    static CGRect rects[A11Y_MAX];
    static id kids[A11Y_MAX];            // NSMutableArray of an element's children, or NULL
    static uint32_t el_role[A11Y_MAX];
    static uint32_t el_parent[A11Y_MAX]; // element index of the parent, or A11Y_TOP
    static uint32_t el_pos[A11Y_MAX];
    // One entry per open ancestor: its element index (A11Y_NONE when the subtree is left out,
    // A11Y_TOP when its children attach to the view) and how many children are still to come.
    static uint32_t stack_elem[A11Y_MAX];
    static uint32_t stack_left[A11Y_MAX];
    uint32_t depth = 0u;
    uint32_t count = 0u;
    Class elem_cls = a11y_element_class();
    Class array_cls = objc_getClass("NSMutableArray");
    id top_level = MSG0(id, (id)array_cls, sel_registerName("array"));
    id focused = NULL;

    for (uint64_t i = 0; i < n; i++) {
        const uint32_t *w = nodes_ptr + i * A11Y_WORDS;
        uint32_t node_id = w[0];
        uint32_t role = w[1];
        uint32_t flags = w[2];
        uint32_t child_count = w[11];

        // Pre-order with child counts: the parent is the innermost ancestor still expecting children.
        while (depth > 0u && stack_left[depth - 1u] == 0u) depth -= 1u;
        BOOL has_parent = depth > 0u;
        uint32_t parent = has_parent ? stack_elem[depth - 1u] : A11Y_TOP;
        if (has_parent) stack_left[depth - 1u] -= 1u;
        // Out of room (or inside a subtree that was): no element.
        BOOL skip = parent == A11Y_NONE || count >= A11Y_MAX || depth >= A11Y_MAX;
        if (skip) {
            if (child_count > 0u && depth < A11Y_MAX) {
                stack_elem[depth] = A11Y_NONE;
                stack_left[depth] = child_count;
                depth += 1u;
            }
            continue;
        }
        if (node_id == root_id && role == AR_WINDOW) {
            if (child_count > 0u) {
                stack_elem[depth] = A11Y_TOP;
                stack_left[depth] = child_count;
                depth += 1u;
            }
            continue;
        }

        // Keep the element this node had, so its identity survives the update.
        id el = NULL;
        for (uint32_t k = 0; k < st->a11y_count; k++) {
            if (st->a11y_ids[k] == node_id && st->a11y_elems[k]) {
                el = st->a11y_elems[k];
                st->a11y_elems[k] = NULL;
                break;
            }
        }
        if (!el) el = MSG0(id, MSG0(id, (id)elem_cls, sel_registerName("alloc")), sel_registerName("init"));
        uint32_t idx = count;
        count += 1u;
        elems[idx] = el;
        ids[idx] = node_id;
        actions[idx] = (flags & A11Y_CLICKABLE) || role == AR_TEXT_INPUT ? A11Y_CLICKABLE : 0;
        if (flags & A11Y_CLICKABLE) actions[idx] |= flags & A11Y_POPUP;
        if ((flags & (A11Y_RANGE | A11Y_READ_ONLY)) == A11Y_RANGE)
            actions[idx] |= flags & (A11Y_INCREMENT | A11Y_DECREMENT);
        if (role == AR_TEXT_INPUT) {
            actions[idx] |= AX_TEXT_READ;
            if (node_id == focused_id && (flags & A11Y_FOCUSED) && !(flags & A11Y_DISABLED)) {
                actions[idx] |= AX_TEXT_SELECT;
                if (!(flags & A11Y_READ_ONLY)) actions[idx] |= AX_TEXT_EDIT;
            }
        }
        kids[idx] = NULL;
        el_role[idx] = role;
        el_parent[idx] = parent;
        el_pos[idx] = w[16];
        rects[idx].origin.x = (CGFloat)a11y_f32(w[3]);
        rects[idx].origin.y = (CGFloat)a11y_f32(w[4]);
        rects[idx].size.width = (CGFloat)a11y_f32(w[5]);
        rects[idx].size.height = (CGFloat)a11y_f32(w[6]);

        id label = a11y_string(utf8_ptr, utf8_len, w[7], w[8]);
        id text = a11y_string(utf8_ptr, utf8_len, w[9], w[10]);
        const char *subrole = a11y_subrole_name(role, flags);
        MSG1(void, el, sel_registerName("setAccessibilityElement:"), BOOL, 1);
        MSG1(void, el, sel_registerName("setAccessibilityRole:"), id, a11y_cstring(a11y_role_name(role, flags)));
        MSG1(void, el, sel_registerName("setAccessibilitySubrole:"), id, subrole ? a11y_cstring(subrole) : NULL);

        // An element is reused for as long as its node id lives, and a node id can come back
        // as a different kind of node: every attribute is set each time, to its value or to
        // nothing.
        //
        // A title too would make VoiceOver read a control's name twice, so the name is the
        // label only; static text is read from its value.
        BOOL static_text = a11y_is_static_text(role);
        MSG1(void, el, sel_registerName("setAccessibilityLabel:"), id, static_text ? NULL : label);

        id value = (w[10] > 0u) ? text : NULL;
        id value_text = NULL;
        id min_value = NULL;
        id max_value = NULL;
        if (flags & A11Y_RANGE) {
            value = a11y_number((double)a11y_f32(w[12]));
            min_value = a11y_number((double)a11y_f32(w[13]));
            max_value = a11y_number((double)a11y_f32(w[14]));
            value_text = (w[10] > 0u) ? text : NULL;
        } else if (flags & A11Y_CHECKABLE) {
            // 0 off, 1 on, 2 mixed: what a check box, switch, radio button or marked menu item holds.
            value = a11y_number((flags & A11Y_MIXED) ? 2.0 : ((flags & A11Y_CHECKED) ? 1.0 : 0.0));
        } else if (flags & A11Y_TOGGLE) {
            value = a11y_number((flags & A11Y_PRESSED) ? 1.0 : 0.0);
        } else if (role == AR_TAB) {
            value = a11y_number((flags & A11Y_SELECTED) ? 1.0 : 0.0);
        } else if (role == AR_HEADING) {
            value = a11y_number((double)(w[15] > 0u ? w[15] : 1u));
        } else if (role == AR_TEXT_INPUT) {
            value = text ? text : a11y_cstring("");
        } else if (static_text && w[10] == 0u) {
            value = label;
        }
        id old_value = ((flags & A11Y_RANGE) || role == AR_TEXT_INPUT) ? SEND0(id, el, "accessibilityValue") : NULL;
        changed[idx] = old_value && !SEND1(BOOL, old_value, "isEqual:", id, value);
        ax_publish_value(el, value);
        MSG1(void, el, sel_registerName("setAccessibilityValueDescription:"), id, value_text);
        MSG1(void, el, sel_registerName("setAccessibilityMinValue:"), id, min_value);
        MSG1(void, el, sel_registerName("setAccessibilityMaxValue:"), id, max_value);

        MSG1(void, el, sel_registerName("setAccessibilityEnabled:"), BOOL, (flags & A11Y_DISABLED) ? 0 : 1);
        MSG1(void, el, sel_registerName("setAccessibilityFocused:"), BOOL, (flags & A11Y_FOCUSED) ? 1 : 0);
        MSG1(void, el, sel_registerName("setAccessibilitySelected:"), BOOL, (flags & A11Y_SELECTED) ? 1 : 0);
        MSG1(void, el, sel_registerName("setAccessibilityModal:"), BOOL, (flags & A11Y_MODAL) ? 1 : 0);
        if (role == AR_TREE_ITEM) {
            // An outline row is disclosed (open) at a disclosure level counted from 0.
            MSG1(void, el, sel_registerName("setAccessibilityDisclosed:"), BOOL, (flags & A11Y_EXPANDED) ? 1 : 0);
            MSG1(void, el, sel_registerName("setAccessibilityDisclosureLevel:"), long, w[15] > 0u ? (long)w[15] - 1 : 0);
            MSG1(void, el, sel_registerName("setAccessibilityExpanded:"), BOOL, 0);
        } else {
            MSG1(void, el, sel_registerName("setAccessibilityDisclosed:"), BOOL, 0);
            MSG1(void, el, sel_registerName("setAccessibilityDisclosureLevel:"), long, 0);
            MSG1(void, el, sel_registerName("setAccessibilityExpanded:"), BOOL, (flags & A11Y_EXPANDED) ? 1 : 0);
        }
        // NSAccessibilityOrientation: 0 unknown, 1 vertical, 2 horizontal. Sliders, splitters,
        // tab groups and toolbars lie flat unless the view says otherwise.
        long orientation = 0;
        if (flags & A11Y_VERTICAL) orientation = 1;
        else if (role == AR_SLIDER || role == AR_SEPARATOR || role == AR_TAB_LIST || role == AR_TOOLBAR) orientation = 2;
        MSG1(void, el, sel_registerName("setAccessibilityOrientation:"), long, orientation);
        // A row's place in its table or outline, counted from 0; the tree may hold only the
        // rows on screen.
        if ((role == AR_ROW || role == AR_TREE_ITEM) && w[16] > 0u) {
            MSG1(void, el, sel_registerName("setAccessibilityIndex:"), long, (long)w[16] - 1);
        }
        if (role == AR_TEXT_INPUT && (uint64_t)w[9] + w[10] <= utf8_len) {
            const uint8_t *val = utf8_ptr + w[9];
            uint64_t a = a11y_utf16_units(val, w[10], w[18]);
            uint64_t f = a11y_utf16_units(val, w[10], w[19]);
            NSRange sel;
            sel.location = a < f ? a : f;
            sel.length = a < f ? f - a : a - f;
            NSRange old = SEND0(NSRange, el, "accessibilitySelectedTextRange");
            if (old_value && (old.location != sel.location || old.length != sel.length)) changed[idx] |= 2;
            ax_publish_range(el, sel);
            MSG1(void, el, sel_registerName("setAccessibilityNumberOfCharacters:"), long, (long)a11y_utf16_units(val, w[10], w[10]));
        }

        // Rows and cells tell their table how many there are of them, and a cell where it is.
        if ((role == AR_ROW || role == AR_CELL || role == AR_COLUMN_HEADER) && (w[16] > 0u || w[17] > 0u)) {
            uint32_t row = A11Y_TOP;
            uint32_t table = parent;
            while (table != A11Y_TOP && el_role[table] != AR_TABLE) {
                if (row == A11Y_TOP && el_role[table] == AR_ROW) row = table;
                table = el_parent[table];
            }
            if (table != A11Y_TOP && w[17] > 0u) {
                const char *setter = (role == AR_ROW) ? "setAccessibilityRowCount:" : "setAccessibilityColumnCount:";
                MSG1(void, elems[table], sel_registerName(setter), long, (long)w[17]);
            }
            if (role != AR_ROW && w[16] > 0u) {
                NSRange col;
                col.location = (uint64_t)w[16] - 1u;
                col.length = 1u;
                MSG1(void, el, sel_registerName("setAccessibilityColumnIndexRange:"), NSRange, col);
                if (row != A11Y_TOP && el_pos[row] > 0u) {
                    NSRange rr;
                    rr.location = (uint64_t)el_pos[row] - 1u;
                    rr.length = 1u;
                    MSG1(void, el, sel_registerName("setAccessibilityRowIndexRange:"), NSRange, rr);
                }
            }
        }

        if (parent != A11Y_TOP) {
            if (!kids[parent]) kids[parent] = MSG0(id, (id)array_cls, sel_registerName("array"));
            MSG1(void, kids[parent], sel_registerName("addObject:"), id, el);
            MSG1(void, el, sel_registerName("setAccessibilityParent:"), id, elems[parent]);
        } else {
            MSG1(void, top_level, sel_registerName("addObject:"), id, el);
            MSG1(void, el, sel_registerName("setAccessibilityParent:"), id, st->view);
        }
        if (child_count > 0u) {
            stack_elem[depth] = idx;
            stack_left[depth] = child_count;
            depth += 1u;
        }
        if (node_id == focused_id && focused_id != A11Y_NONE) focused = el;
    }
    for (uint32_t i = 0; i < count; i++) {
        MSG1(void, elems[i], sel_registerName("setAccessibilityChildren:"), id, kids[i]);
    }

    // Elements of nodes that are gone, then the new set (each retained once by this state).
    for (uint32_t k = 0; k < st->a11y_count; k++) {
        if (st->a11y_elems[k]) MSG0(void, st->a11y_elems[k], sel_registerName("release"));
    }
    for (uint32_t i = 0; i < count; i++) {
        st->a11y_elems[i] = elems[i];
        st->a11y_ids[i] = ids[i];
        st->a11y_actions[i] = actions[i];
        st->a11y_rects[i] = rects[i];
    }
    st->a11y_count = count;
    st->a11y_version = version;
    st->a11y_focused = focused;
    a11y_update_frames(st);

    // The view itself is only a container.
    MSG1(void, st->view, sel_registerName("setAccessibilityElement:"), BOOL, 0);
    SEND0(void, st->a11y_roots, "release");
    st->a11y_roots = SEND0(id, top_level, "copy");
    plugin_accessibility(st);
    for (uint32_t i = 0; i < count; ++i) {
        if (changed[i] & 1) NSAccessibilityPostNotification(elems[i], a11y_cstring("AXValueChanged"));
        if (changed[i] & 2) NSAccessibilityPostNotification(elems[i], a11y_cstring("AXSelectedTextChanged"));
    }

    if (focused_id != st->a11y_focused_id) {
        st->a11y_focused_id = focused_id;
        // NSAccessibilityFocusedUIElementChangedNotification
        NSAccessibilityPostNotification(focused ? focused : st->view, a11y_cstring("AXFocusedUIElementChanged"));
    }
    objc_autoreleasePoolPop(pool);
    return count;
}

void hdarw_set_ime_active(void *win, uint32_t active) {
    void *pool = objc_autoreleasePoolPush();
    DarwinWinState *st = (DarwinWinState *)win;
    if (st && !st->closed) {
        BOOL on = active ? 1 : 0;
        if (on && !st->sheet && !focused_plugin(st) && MSG0(id, st->window, sel_registerName("firstResponder")) != st->view)
            MSG1(BOOL, st->window, sel_registerName("makeFirstResponder:"), id, st->view);
        if (!on) {
            clear_mark(st);
            clear_ime_context(st);
        }
        if (!on && st->ime_active && st->view) {
            // Leaving the field abandons an unfinished composition.
            id ctx = MSG0(id, st->view, sel_registerName("inputContext"));
            if (ctx) MSG0(void, ctx, sel_registerName("discardMarkedText"));
        }
        st->ime_active = on;
    }
    objc_autoreleasePoolPop(pool);
}

// Copies the text of the oldest pending IME event into `out` and returns its length in bytes.
uint32_t hdarw_ime_take_text(void *win, uint8_t *out_ptr, uint64_t out_len) {
    return take_payload(win, EV_IME_COMMIT, out_ptr, out_len);
}

#include "darwin_transfer.h"
#include "darwin_panels.h"
#include "darwin_print.h"

// ============================================================================
// System notifications (UNUserNotificationCenter), ported from Rune's rune-notify
// ============================================================================
// macOS shows notifications only for a bundled app, so outside a .app bundle nothing posts and
// the permission is Unavailable. The first post asks the user for permission; until it is
// given, posts are dropped. The buttons and the text box of a notification are a category of
// its own (one per set of actions, registered with the centre before the post).
//
// The centre calls its delegate and its completion handlers on queues of its own. Nothing
// here touches this module's state from those: each hands an object to the main thread
// (performSelectorOnMainThread:) and posts an application-defined event so the pump returns.
// Completion blocks capture only integer ids. No borrowed buffers or
// window pointers escape the call that starts an asynchronous request.

// ui_core.notify permission codes.
enum {
    PERM_ALLOWED = 0,
    PERM_PROVISIONAL = 1,
    PERM_NOT_DETERMINED = 2,
    PERM_DENIED = 3,
    PERM_UNAVAILABLE = 4,
};

// UNAuthorizationOptionBadge | Alert; sound only when a notification asks for it.
#define UN_AUTH_OPTIONS ((1ull << 0) | (1ull << 2))
#define UN_AUTH_SOUND (1ull << 1)
// UNNotificationPresentationOptionList | Banner: shown even while the app is in front.
#define UN_PRESENT_LIST_BANNER ((1ull << 3) | (1ull << 4))
#define UN_PRESENT_SOUND (1ull << 1)

#define NOTIFY_PENDING_MAX 16u
#define NOTIFY_CLICKS_MAX 16u
#define NOTIFY_ACTIONS_MAX 10u
#define NOTIFY_CATEGORIES_MAX 64u

// Delegate messages can arrive inside finishLaunching, before the first
// window exists. Keep only those messages here, then hand them off once.
typedef struct { uint32_t arg; Payload payload; } LaunchEvent;
static LaunchEvent g_launch[NOTIFY_CLICKS_MAX];
static uint32_t g_launch_count;
static uint32_t g_launch_bytes;

static void app_payload(uint32_t kind, uint32_t arg, const void *bytes, uint64_t len) {
    DarwinWinState *st = front_window();
    if (st) {
        push_bytes(st, kind, arg, 0, 0, bytes, len);
        return;
    }
    if (g_launch_count == NOTIFY_CLICKS_MAX || !len || len > PAYLOAD_LIMIT - g_launch_bytes) return;
    uint8_t *copy = malloc((size_t)len);
    if (!copy) return;
    memcpy(copy, bytes, (size_t)len);
    g_launch[g_launch_count++] = (LaunchEvent){arg, {copy, (uint32_t)len, kind, NULL}};
    g_launch_bytes += (uint32_t)len;
}

static void deliver_launch_events(DarwinWinState *st) {
    for (uint32_t i = 0; i < g_launch_count; ++i) {
        LaunchEvent e = g_launch[i];
        push_record(st, e.payload.kind, e.arg, 0, 0, 0, e.payload);
        g_launch[i] = (LaunchEvent){0};
    }
    g_launch_count = 0;
    g_launch_bytes = 0;
}

// Notifications posted while the answer about permission is on its way (their wire form).
typedef struct { uint8_t *bytes; uint64_t len; uint32_t owner, token; } NotifyPending;
static uint32_t next_post;
static id notify_owner_key; // unique per launch, immutable once the delegate is installed
static NotifyPending g_pending[NOTIFY_PENDING_MAX];
static uint32_t g_pending_count = 0u;

// The categories registered this run. The centre holds one set, replaced whole, so each new
// one is sent with all the others; past the limit the oldest goes.
typedef struct { uint64_t hash; id category; } NotifyCategory;
static NotifyCategory g_categories[NOTIFY_CATEGORIES_MAX];
static uint32_t g_category_count = 0u;

static id g_notify_delegate = NULL;
static int g_notify_checked = 0;
static BOOL g_notify_bundled = 0;

// A bundled app with a bundle identifier, and the UserNotifications classes loaded.
static BOOL notify_bundled(void) {
    if (g_notify_checked) return g_notify_bundled;
    g_notify_checked = 1;
    id bundle = MSG0(id, (id)objc_getClass("NSBundle"), sel_registerName("mainBundle"));
    id ident = bundle ? MSG0(id, bundle, sel_registerName("bundleIdentifier")) : NULL;
    id path = bundle ? MSG0(id, bundle, sel_registerName("bundlePath")) : NULL;
    if (!ident || !path) return 0;
    if (!MSG1(BOOL, path, sel_registerName("hasSuffix:"), id, auto_nsstring((const uint8_t *)".app", 4u))) return 0;
    g_notify_bundled = objc_getClass("UNUserNotificationCenter") != NULL
        && objc_getClass("UNMutableNotificationContent") != NULL
        && objc_getClass("UNNotificationRequest") != NULL;
    return g_notify_bundled;
}

static id notify_center(void) {
    return MSG0(id, (id)objc_getClass("UNUserNotificationCenter"), sel_registerName("currentNotificationCenter"));
}

// Wakes the pump out of its wait for an event (thread-safe).
static void notify_wake(void) {
    id app = MSG0(id, (id)objc_getClass("NSApplication"), sel_registerName("sharedApplication"));
    if (!app) return;
    CGPoint origin = { 0.0, 0.0 };
    id ev = ((id (*)(id, SEL, uint64_t, CGPoint, uint64_t, double, int64_t, id, int16_t, int64_t, int64_t))(void *)objc_msgSend)(
        (id)objc_getClass("NSEvent"),
        sel_registerName("otherEventWithType:location:modifierFlags:timestamp:windowNumber:context:subtype:data1:data2:"),
        15ull /* NSEventTypeApplicationDefined */, origin, 0ull, 0.0, 0, NULL, 0, 0, 0);
    if (ev) MSG2(void, app, sel_registerName("postEvent:atStart:"), id, ev, BOOL, 0);
}

// Hands `object` to `selector` of the delegate on the main thread. Any thread.
static void notify_to_main(const char *selector, id object) {
    if (!g_notify_delegate) return;
    MSG3(void, g_notify_delegate, sel_registerName("performSelectorOnMainThread:withObject:waitUntilDone:"),
         SEL, sel_registerName(selector), id, object, BOOL, 0);
    notify_wake();
}

static void notify_reply(const char *selector, uint32_t target, uint32_t result) {
    void *pool = objc_autoreleasePoolPush();
    uint64_t packed = ((uint64_t)target << 32) | result;
    id number = MSG1(id, (id)objc_getClass("NSNumber"), sel_registerName("numberWithUnsignedLongLong:"),
                     uint64_t, packed);
    notify_to_main(selector, number);
    objc_autoreleasePoolPop(pool);
}

// ---- posting ----------------------------------------------------------------------------

// The category for the actions at `w` (made and registered the first time), or NULL when
// there are none. Leaves `w` after the actions.
static id notify_category(WireIn *w) {
    uint64_t start = w->at;
    uint32_t count = wire_u32(w);
    if (!w->ok || count == 0u) return NULL;
    id made[NOTIFY_ACTIONS_MAX];
    uint32_t n_made = 0u;
    Class action_cls = objc_getClass("UNNotificationAction");
    Class reply_cls = objc_getClass("UNTextInputNotificationAction");
    for (uint32_t i = 0; i < count && w->ok; i++) {
        uint32_t reply = wire_u32(w);
        id ident = wire_text(w);
        id label = wire_text(w);
        id placeholder = wire_text(w);
        if (!w->ok || n_made >= NOTIFY_ACTIONS_MAX) continue;
        id action = NULL;
        // Options 0: no foreground, no authentication, not destructive.
        if (reply && reply_cls) {
            action = ((id (*)(id, SEL, id, id, uint64_t, id, id))(void *)objc_msgSend)(
                (id)reply_cls,
                sel_registerName("actionWithIdentifier:title:options:textInputButtonTitle:textInputPlaceholder:"),
                ident, label, 0ull, label, placeholder);
        } else if (!reply && action_cls) {
            action = MSG3(id, (id)action_cls, sel_registerName("actionWithIdentifier:title:options:"),
                          id, ident, id, label, uint64_t, 0ull);
        }
        if (action) made[n_made++] = action;
    }
    if (!w->ok || n_made == 0u) return NULL;

    // The category is named by its actions' bytes (FNV-1a), so the same buttons share one.
    uint64_t hash = 1469598103934665603ull;
    for (uint64_t k = start; k < w->at; k++) hash = (hash ^ w->p[k]) * 1099511628211ull;
    char name[32];
    static const char hex[] = "0123456789abcdef";
    memcpy(name, "hirsel.", 7u);
    for (uint32_t k = 0; k < 16u; k++) name[7u + k] = hex[(hash >> (60u - 4u * k)) & 0xfu];
    name[23] = 0;
    id name_str = auto_nsstring((const uint8_t *)name, 23u);
    for (uint32_t k = 0; k < g_category_count; k++) {
        if (g_categories[k].hash == hash) return name_str;
    }

    Class array_cls = objc_getClass("NSArray");
    id actions = MSG2(id, (id)array_cls, sel_registerName("arrayWithObjects:count:"), id *, made, uint64_t, (uint64_t)n_made);
    id none = MSG0(id, (id)array_cls, sel_registerName("array"));
    id category = MSG4(id, (id)objc_getClass("UNNotificationCategory"),
                       sel_registerName("categoryWithIdentifier:actions:intentIdentifiers:options:"),
                       id, name_str, id, actions, id, none, uint64_t, 0ull);
    if (!category) return NULL;
    if (g_category_count >= NOTIFY_CATEGORIES_MAX) {
        MSG0(void, g_categories[0].category, sel_registerName("release"));
        memmove(&g_categories[0], &g_categories[1], (NOTIFY_CATEGORIES_MAX - 1u) * sizeof(NotifyCategory));
        g_category_count -= 1u;
    }
    g_categories[g_category_count].hash = hash;
    g_categories[g_category_count].category = MSG0(id, category, sel_registerName("retain"));
    g_category_count += 1u;
    id all[NOTIFY_CATEGORIES_MAX];
    for (uint32_t k = 0; k < g_category_count; k++) all[k] = g_categories[k].category;
    id set = MSG2(id, (id)objc_getClass("NSSet"), sel_registerName("setWithObjects:count:"),
                  id *, all, uint64_t, (uint64_t)g_category_count);
    MSG1(void, notify_center(), sel_registerName("setNotificationCategories:"), id, set);
    return name_str;
}

// Hands the notification in `bytes` to the centre. Main thread, inside a pool.
static void notify_add(const uint8_t *bytes, uint64_t len, uint32_t owner) {
    WireIn w = { bytes, 0u, len, 1 };
    uint32_t sound = wire_u32(&w);
    id ident = wire_text(&w);
    id title = wire_text(&w);
    id body = wire_text(&w);
    uint32_t pairs = wire_u32(&w);
    if (!w.ok) return;
    id info = MSG0(id, (id)objc_getClass("NSMutableDictionary"), sel_registerName("dictionary"));
    for (uint32_t i = 0; i < pairs && w.ok; i++) {
        id key = wire_text(&w);
        id value = wire_text(&w);
        if (w.ok && info) MSG2(void, info, sel_registerName("setObject:forKey:"), id, value, id, key);
    }
    if (!w.ok) return;
    id category = notify_category(&w);
    if (!w.ok) return;

    id content = MSG0(id, (id)objc_getClass("UNMutableNotificationContent"), sel_registerName("new"));
    if (!content) return;
    MSG1(void, content, sel_registerName("setTitle:"), id, title);
    MSG1(void, content, sel_registerName("setBody:"), id, body);
    // NSNumber metadata is omitted by the string-pairs click encoder.
    // The per-launch key prevents old clicks targeting recycled window ids.
    id target = MSG1(id, (id)objc_getClass("NSNumber"), sel_registerName("numberWithUnsignedInt:"), uint32_t, owner);
    if (notify_owner_key) MSG2(void, info, sel_registerName("setObject:forKey:"), id, target, id, notify_owner_key);
    MSG1(void, content, sel_registerName("setUserInfo:"), id, info);
    if (sound) {
        id snd = MSG0(id, (id)objc_getClass("UNNotificationSound"), sel_registerName("defaultSound"));
        if (snd) MSG1(void, content, sel_registerName("setSound:"), id, snd);
    }
    if (category) MSG1(void, content, sel_registerName("setCategoryIdentifier:"), id, category);
    id request = MSG3(id, (id)objc_getClass("UNNotificationRequest"),
                      sel_registerName("requestWithIdentifier:content:trigger:"),
                      id, ident, id, content, id, NULL);
    if (request) {
        MSG2(void, notify_center(), sel_registerName("addNotificationRequest:withCompletionHandler:"),
             id, request, id, NULL);
    }
    MSG0(void, content, sel_registerName("release"));
}

// UNAuthorizationStatus to the ui_core.notify code, on the centre's queue.
static uint32_t permission_code(id settings) {
    uint32_t code = PERM_UNAVAILABLE;
    if (settings) {
        int64_t status = MSG0(int64_t, settings, sel_registerName("authorizationStatus"));
        if (status == 0) code = PERM_NOT_DETERMINED;
        else if (status == 1) code = PERM_DENIED;
        else if (status == 2 || status == 4) code = PERM_ALLOWED; // authorized, ephemeral
        else if (status == 3) code = PERM_PROVISIONAL;
    }
    return code;
}

// ---- the delegate ---------------------------------------------------------------------------

// The click of a UNNotificationResponse in decode_click's wire form: id, action, input, an
// empty token, then the string pairs of the user info. Any thread, inside a pool.
static id notify_click_data(id response) {
    id notification = response ? MSG0(id, response, sel_registerName("notification")) : NULL;
    id request = notification ? MSG0(id, notification, sel_registerName("request")) : NULL;
    if (!request) return NULL;
    Class str_cls = objc_getClass("NSString");
    SEL is_kind = sel_registerName("isKindOfClass:");
    id ident = MSG0(id, request, sel_registerName("identifier"));
    id content = MSG0(id, request, sel_registerName("content"));
    id info = content ? MSG0(id, content, sel_registerName("userInfo")) : NULL;

    // A button: its identifier, not the notification's own default or dismiss action.
    id action = MSG0(id, response, sel_registerName("actionIdentifier"));
    const char *action_utf8 = action ? MSG0(const char *, action, sel_registerName("UTF8String")) : NULL;
    static const char own[] = "com.apple.UNNotification";
    if (action_utf8 && strncmp(action_utf8, own, sizeof(own) - 1u) == 0) action_utf8 = NULL;
    id typed = NULL;
    Class text_cls = objc_getClass("UNTextInputNotificationResponse");
    if (action_utf8 && text_cls && MSG1(BOOL, response, is_kind, Class, text_cls)) {
        typed = MSG0(id, response, sel_registerName("userText"));
    }

    WireOut o = { NULL, 0u, 0u, 1 };
    // A private routing word precedes the public wire bytes until the
    // main thread looks up the owner. Never inspect g_windows on this queue.
    id target = notify_owner_key ? MSG1(id, info, sel_registerName("objectForKey:"), id, notify_owner_key) : NULL;
    uint32_t owner = MSG1(BOOL, target, is_kind, Class, objc_getClass("NSNumber")) ?
        MSG0(uint32_t, target, sel_registerName("unsignedIntValue")) : 0;
    out_u32(&o, owner);
    out_nsstring(&o, ident);
    out_cstr(&o, action_utf8);
    out_nsstring(&o, typed);
    out_cstr(&o, NULL);
    uint64_t count_at = o.len;
    out_u32(&o, 0u);
    uint32_t pairs = 0u;
    id keys = info ? MSG0(id, info, sel_registerName("allKeys")) : NULL;
    uint64_t n = keys ? MSG0(uint64_t, keys, sel_registerName("count")) : 0u;
    for (uint64_t i = 0; i < n; i++) {
        id key = MSG1(id, keys, sel_registerName("objectAtIndex:"), uint64_t, i);
        id value = key ? MSG1(id, info, sel_registerName("objectForKey:"), id, key) : NULL;
        if (!key || !value) continue;
        if (!MSG1(BOOL, key, is_kind, Class, str_cls) || !MSG1(BOOL, value, is_kind, Class, str_cls)) continue;
        out_nsstring(&o, key);
        out_nsstring(&o, value);
        pairs += 1u;
    }
    id data = NULL;
    if (o.ok && o.p) {
        o.p[count_at] = (uint8_t)pairs;
        o.p[count_at + 1u] = (uint8_t)(pairs >> 8);
        o.p[count_at + 2u] = (uint8_t)(pairs >> 16);
        o.p[count_at + 3u] = (uint8_t)(pairs >> 24);
        data = MSG2(id, (id)objc_getClass("NSData"), sel_registerName("dataWithBytes:length:"),
                    const void *, o.p, uint64_t, o.len);
    }
    free(o.p);
    return data;
}

// userNotificationCenter:didReceiveNotificationResponse:withCompletionHandler:
static void delegate_did_receive(id self, SEL _cmd, id center, id response, void (^done)(void)) {
    (void)self; (void)_cmd; (void)center;
    void *pool = objc_autoreleasePoolPush();
    id data = notify_click_data(response);
    if (data) notify_to_main("hdarwNotifyClick:", data);
    objc_autoreleasePoolPop(pool);
    if (done) done();
}

// userNotificationCenter:willPresentNotification:withCompletionHandler: shown as a banner and
// in the list while the app is in front, with its sound when it has one.
static void delegate_will_present(id self, SEL _cmd, id center, id notification, void (^done)(uint64_t)) {
    (void)self; (void)_cmd; (void)center;
    void *pool = objc_autoreleasePoolPush();
    id request = notification ? MSG0(id, notification, sel_registerName("request")) : NULL;
    id content = request ? MSG0(id, request, sel_registerName("content")) : NULL;
    id sound = content ? MSG0(id, content, sel_registerName("sound")) : NULL;
    uint64_t options = sound ? (UN_PRESENT_LIST_BANNER | UN_PRESENT_SOUND) : UN_PRESENT_LIST_BANNER;
    objc_autoreleasePoolPop(pool);
    if (done) done(options);
}

// Main thread: a click arrived. `data` holds its wire form.
static void delegate_on_click(id self, SEL _cmd, id data) {
    (void)self; (void)_cmd;
    if (!data) return;
    uint64_t len = MSG0(uint64_t, data, sel_registerName("length"));
    const uint8_t *bytes = MSG0(const uint8_t *, data, sel_registerName("bytes"));
    if (!bytes || len <= 4 || len - 4 > PAYLOAD_LIMIT) return;
    uint32_t owner;
    memcpy(&owner, bytes, 4);
    DarwinWinState *st = for_id(owner);
    if (st) push_bytes(st, EV_NOTIFY_CLICK, 0, 0, 0, bytes + 4, len - 4);
    else app_payload(EV_NOTIFY_CLICK, 0, bytes + 4, len - 4);
}

static void delegate_on_permission(id self, SEL _cmd, id number) {
    (void)self; (void)_cmd;
    uint64_t reply = MSG0(uint64_t, number, sel_registerName("unsignedLongLongValue"));
    DarwinWinState *st = for_id((uint32_t)(reply >> 32));
    if (st) push_event(st, EV_NOTIFY_PERMISSION, (uint32_t)reply, 0, 0, 0);
}

static void remove_pending_post(uint32_t at) {
    free(g_pending[at].bytes);
    --g_pending_count;
    memmove(g_pending + at, g_pending + at + 1, (g_pending_count - at) * sizeof(*g_pending));
    g_pending[g_pending_count] = (NotifyPending){0};
}

// Each answer applies to the matching post, even when two simultaneous
// requests complete out of order or a notification was removed meanwhile.
static void delegate_on_authorized(id self, SEL _cmd, id number) {
    (void)self; (void)_cmd;
    uint64_t reply = MSG0(uint64_t, number, sel_registerName("unsignedLongLongValue"));
    for (uint32_t i = 0; i < g_pending_count; ++i) {
        NotifyPending post = g_pending[i];
        if (post.token != (uint32_t)(reply >> 32)) continue;
        if ((uint32_t)reply) notify_add(post.bytes, post.len, post.owner);
        remove_pending_post(i);
        break;
    }
}

// The centre holds its delegate weakly: this one lives as long as the process.
static void notify_install_delegate(void) {
    if (g_notify_delegate || !notify_bundled()) return;
    Class cls = objc_getClass("hdarw_NotifyDelegate");
    if (!cls) {
        cls = objc_allocateClassPair(objc_getClass("NSObject"), "hdarw_NotifyDelegate", 0);
        if (!cls) return;
        class_addMethod(cls, sel_registerName("userNotificationCenter:didReceiveNotificationResponse:withCompletionHandler:"),
                        (IMP)delegate_did_receive, "v@:@@@?");
        class_addMethod(cls, sel_registerName("userNotificationCenter:willPresentNotification:withCompletionHandler:"),
                        (IMP)delegate_will_present, "v@:@@@?");
        class_addMethod(cls, sel_registerName("hdarwNotifyClick:"), (IMP)delegate_on_click, "v@:@");
        class_addMethod(cls, sel_registerName("hdarwNotifyPermission:"), (IMP)delegate_on_permission, "v@:@");
        class_addMethod(cls, sel_registerName("hdarwNotifyAuthorized:"), (IMP)delegate_on_authorized, "v@:@");
        void *proto = objc_getProtocol("UNUserNotificationCenterDelegate");
        if (proto) class_addProtocol(cls, proto);
        objc_registerClassPair(cls);
    }
    id uuid = MSG0(id, (id)objc_getClass("NSUUID"), sel_registerName("UUID"));
    notify_owner_key = MSG0(id, MSG0(id, uuid, sel_registerName("UUIDString")), sel_registerName("copy"));
    g_notify_delegate = MSG0(id, (id)cls, sel_registerName("new"));
    if (g_notify_delegate) MSG1(void, notify_center(), sel_registerName("setDelegate:"), id, g_notify_delegate);
}

// ---- foreign entry points -------------------------------------------------------------------

// 1 when this process can post: it runs from a .app bundle with a bundle identifier.
uint32_t hdarw_notify_available(void *win) {
    (void)win;
    void *pool = objc_autoreleasePoolPush();
    uint32_t ok = notify_bundled() ? 1u : 0u;
    objc_autoreleasePoolPop(pool);
    return ok;
}

// Posts the notification in `wire` (ui_core.notify.encode). The first post asks the user for
// permission; the notification goes to the centre once it is given. Returns 1 when it was
// taken, 0 when there is no notification service here or no room.
uint32_t hdarw_notify_post(void *win, const uint8_t *wire_ptr, uint64_t wire_len) {
    DarwinWinState *st = win;
    if (!st || st->closed || !wire_ptr || wire_len > PAYLOAD_LIMIT) return 0;
    void *pool = objc_autoreleasePoolPush();
    uint32_t taken = 0u;
    notify_install_delegate();
    if (g_notify_delegate && wire_len >= 4u && g_pending_count < NOTIFY_PENDING_MAX) {
        uint8_t *copy = (uint8_t *)malloc((size_t)wire_len);
        if (copy) {
            memcpy(copy, wire_ptr, (size_t)wire_len);
            uint32_t token = ++next_post;
            g_pending[g_pending_count++] = (NotifyPending){copy, wire_len, st->window_id, token};
            uint64_t options = wire_ptr[0] ? (UN_AUTH_OPTIONS | UN_AUTH_SOUND) : UN_AUTH_OPTIONS;
            void (^done)(BOOL, id) = ^(BOOL granted, id error) {
                notify_reply("hdarwNotifyAuthorized:", token, granted && !error);
            };
            MSG2(void, notify_center(), sel_registerName("requestAuthorizationWithOptions:completionHandler:"),
                 uint64_t, options, id, (id)done);
            taken = 1u;
        }
    }
    objc_autoreleasePoolPop(pool);
    return taken;
}

// Takes the notifications whose ids are in `wire` (ui_core.notify.encode_ids) back out of
// the system's list, delivered or still waiting.
void hdarw_notify_remove(void *win, const uint8_t *wire_ptr, uint64_t wire_len) {
    (void)win;
    void *pool = objc_autoreleasePoolPush();
    if (notify_bundled()) {
        WireIn w = { wire_ptr, 0u, wire_len, 1 };
        uint32_t count = wire_u32(&w);
        id ids = MSG0(id, (id)objc_getClass("NSMutableArray"), sel_registerName("array"));
        for (uint32_t i = 0; i < count && w.ok; i++) {
            id ident = wire_text(&w);
            if (w.ok && ids && ident) MSG1(void, ids, sel_registerName("addObject:"), id, ident);
        }
        if (w.ok && ids) {
            for (uint32_t i = g_pending_count; i > 0; --i) {
                NotifyPending post = g_pending[i - 1];
                WireIn pending = {post.bytes, 4, post.len, 1};
                id ident = wire_text(&pending);
                if (ident && MSG1(BOOL, ids, sel_registerName("containsObject:"), id, ident))
                    remove_pending_post(i - 1);
            }
            id center = notify_center();
            MSG1(void, center, sel_registerName("removeDeliveredNotificationsWithIdentifiers:"), id, ids);
            MSG1(void, center, sel_registerName("removePendingNotificationRequestsWithIdentifiers:"), id, ids);
        }
    }
    objc_autoreleasePoolPop(pool);
}

// Reads the permission to post, or with `ask` puts the question to the user first. The answer
// comes as EV_NOTIFY_PERMISSION: at once when there is no notification service here.
void hdarw_notify_permission(void *win, uint32_t ask) {
    DarwinWinState *st = (DarwinWinState *)win;
    void *pool = objc_autoreleasePoolPush();
    notify_install_delegate();
    uint32_t owner = st ? st->window_id : 0;
    if (!g_notify_delegate) {
        push_event(st, EV_NOTIFY_PERMISSION, PERM_UNAVAILABLE, 0, 0, 0);
    } else if (ask) {
        void (^done)(BOOL, id) = ^(BOOL granted, id error) {
            uint32_t code = error ? PERM_UNAVAILABLE : granted ? PERM_ALLOWED : PERM_DENIED;
            notify_reply("hdarwNotifyPermission:", owner, code);
        };
        MSG2(void, notify_center(), sel_registerName("requestAuthorizationWithOptions:completionHandler:"),
             uint64_t, UN_AUTH_OPTIONS, id, (id)done);
    } else {
        void (^done)(id) = ^(id settings) {
            notify_reply("hdarwNotifyPermission:", owner, permission_code(settings));
        };
        MSG1(void, notify_center(), sel_registerName("getNotificationSettingsWithCompletionHandler:"), id, (id)done);
    }
    objc_autoreleasePoolPop(pool);
}

// Copies the oldest pending click (ui_core.notify.decode_click's wire form) into `out` and
// returns its length in bytes; 0 when there is none or it does not fit.
uint32_t hdarw_notify_take_click(void *win, uint8_t *out_ptr, uint64_t out_len) {
    return take_payload(win, EV_NOTIFY_CLICK, out_ptr, out_len);
}

// Brings the window forward and focuses it, restoring it when it is miniaturized: what a
// click on a notification asks for.
void hdarw_window_activate(void *win) {
    DarwinWinState *st = (DarwinWinState *)win;
    if (!st || !st->window || st->closed) return;
    void *pool = objc_autoreleasePoolPush();
    id app = MSG0(id, (id)objc_getClass("NSApplication"), sel_registerName("sharedApplication"));
    if (MSG0(BOOL, st->window, sel_registerName("isMiniaturized"))) {
        MSG1(void, st->window, sel_registerName("deminiaturize:"), id, NULL);
    }
    MSG1(void, st->window, sel_registerName("makeKeyAndOrderFront:"), id, NULL);
    if (app) MSG1(void, app, sel_registerName("activateIgnoringOtherApps:"), BOOL, 1);
    objc_autoreleasePoolPop(pool);
}

void hdarw_set_title(void *win, const uint8_t *title_ptr, uint64_t title_len) {
    void *pool = objc_autoreleasePoolPush();
    DarwinWinState *st = (DarwinWinState *)win;
    if (st && st->window) {
        id title = make_nsstring(title_ptr, title_len);
        MSG1(void, st->window, sel_registerName("setTitle:"), id, title);
        MSG0(void, title, sel_registerName("release"));
    }
    objc_autoreleasePoolPop(pool);
}

void hdarw_set_ime_rect(void *win, float x, float y, float w, float h) {
    DarwinWinState *st = (DarwinWinState *)win;
    if (!st) return;
    st->ime_rect.origin.x = (CGFloat)x;
    st->ime_rect.origin.y = (CGFloat)y;
    st->ime_rect.size.width = (CGFloat)w;
    st->ime_rect.size.height = (CGFloat)h;
}

uint32_t hdarw_sync_sublayers(void *win, const uint32_t *layers_ptr, uint64_t layers_len) {
    void *pool = objc_autoreleasePoolPush();
    DarwinWinState *st = (DarwinWinState *)win;
    if (!st || !st->metal_layer) {
        objc_autoreleasePoolPop(pool);
        return 0u;
    }
    uint64_t want = layers_len / 8u;
    if (want > MAX_SUBLAYERS) want = MAX_SUBLAYERS;
    while (st->sublayer_count > (uint32_t)want) {
        st->sublayer_count -= 1u;
        id lyr = st->sublayers[st->sublayer_count];
        if (lyr) MSG0(void, lyr, sel_registerName("removeFromSuperlayer"));
        st->sublayers[st->sublayer_count] = NULL;
    }
    Class ca_layer_cls = objc_getClass("CALayer");
    while (st->sublayer_count < (uint32_t)want) {
        id lyr = MSG0(id, ca_layer_cls, sel_registerName("layer"));
        MSG1(void, st->metal_layer, sel_registerName("addSublayer:"), id, lyr);
        st->sublayers[st->sublayer_count] = lyr;
        st->sublayer_count += 1u;
    }
    for (uint32_t i = 0; i < st->sublayer_count; i++) {
        const uint32_t *w = &layers_ptr[(uint64_t)i * 8u];
        float x = 0, y = 0, bw = 0, bh = 0, op = 1.0f;
        memcpy(&x, &w[1], 4);
        memcpy(&y, &w[2], 4);
        memcpy(&bw, &w[3], 4);
        memcpy(&bh, &w[4], 4);
        memcpy(&op, &w[5], 4);
        CGRect f = { { x, y }, { bw, bh } };
        MSG1(void, st->sublayers[i], sel_registerName("setFrame:"), CGRect, f);
        MSG1(void, st->sublayers[i], sel_registerName("setOpacity:"), float, op);
    }
    objc_autoreleasePoolPop(pool);
    return st->sublayer_count;
}
