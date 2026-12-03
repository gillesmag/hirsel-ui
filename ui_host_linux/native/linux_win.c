// Single-TU Linux Wayland + XKB + eventfd window pump for Hirsel UI.
// Admitted by FFI-3:
// - Every internal symbol and xdg-shell/fractional-scale wl_interface is `static` (no unprefixed globals).
// - Only imports symbols from glibc.symbols, wayland-client.symbols, and xkbcommon.symbols.
// - No dlopen, no constructors, no executable stack.

#define _GNU_SOURCE
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/eventfd.h>
#include <sys/syscall.h>

#include "hlinw_abi.h"

static ssize_t fd_read_bytes(int fd, void *buf, size_t len) {
    return (ssize_t)syscall(SYS_read, fd, buf, len);
}

HIRSEL_ABI_TEXT

// ============================================================================
// Frozen Wayland Client C ABI declarations (libwayland-client.so.0)
// ============================================================================

struct wl_proxy;
struct wl_display;
struct wl_event_queue;

struct wl_message {
    const char *name;
    const char *signature;
    const struct wl_interface **types;
};

struct wl_interface {
    const char *name;
    int version;
    int method_count;
    const struct wl_message *methods;
    int event_count;
    const struct wl_message *events;
};

extern const struct wl_interface wl_display_interface;
extern const struct wl_interface wl_registry_interface;
extern const struct wl_interface wl_compositor_interface;
extern const struct wl_interface wl_subcompositor_interface;
extern const struct wl_interface wl_surface_interface;
extern const struct wl_interface wl_subsurface_interface;
extern const struct wl_interface wl_seat_interface;
extern const struct wl_interface wl_pointer_interface;
extern const struct wl_interface wl_keyboard_interface;
extern const struct wl_interface wl_callback_interface;
extern const struct wl_interface wl_output_interface;
extern const struct wl_interface wl_data_device_manager_interface;
extern const struct wl_interface wl_data_device_interface;
extern const struct wl_interface wl_data_source_interface;
extern const struct wl_interface wl_data_offer_interface;

extern struct wl_display *wl_display_connect(const char *name);
extern void wl_display_disconnect(struct wl_display *display);
extern int wl_display_get_fd(struct wl_display *display);
extern int wl_display_dispatch_pending(struct wl_display *display);
extern int wl_display_flush(struct wl_display *display);
extern int wl_display_roundtrip(struct wl_display *display);
extern int wl_display_prepare_read(struct wl_display *display);
extern void wl_display_cancel_read(struct wl_display *display);
extern int wl_display_read_events(struct wl_display *display);

extern struct wl_proxy *wl_proxy_marshal_flags(
    struct wl_proxy *proxy, uint32_t opcode,
    const struct wl_interface *interface, uint32_t version, uint32_t flags, ...);
extern int wl_proxy_add_listener(struct wl_proxy *proxy, void (**implementation)(void), void *data);
extern void wl_proxy_destroy(struct wl_proxy *proxy);
extern uint32_t wl_proxy_get_version(struct wl_proxy *proxy);

#define WL_MARSHAL_FLAG_DESTROY (1u << 0)

// ============================================================================
// Frozen XKBCommon C ABI declarations (libxkbcommon.so.0)
// ============================================================================

struct xkb_context;
struct xkb_keymap;
struct xkb_state;
struct xkb_compose_table;
struct xkb_compose_state;

extern struct xkb_context *xkb_context_new(uint32_t flags);
extern void xkb_context_unref(struct xkb_context *ctx);
extern struct xkb_keymap *xkb_keymap_new_from_string(
    struct xkb_context *ctx, const char *str, uint32_t format, uint32_t flags);
extern void xkb_keymap_unref(struct xkb_keymap *km);
extern struct xkb_state *xkb_state_new(struct xkb_keymap *km);
extern void xkb_state_unref(struct xkb_state *st);
extern uint32_t xkb_state_update_mask(
    struct xkb_state *st, uint32_t dep_mods, uint32_t lat_mods,
    uint32_t lock_mods, uint32_t dep_layout, uint32_t lat_layout, uint32_t lock_layout);
extern uint32_t xkb_state_key_get_one_sym(struct xkb_state *st, uint32_t key);
extern uint32_t xkb_state_key_get_utf32(struct xkb_state *st, uint32_t key);
extern struct xkb_compose_table *xkb_compose_table_new_from_locale(
    struct xkb_context *ctx, const char *locale, uint32_t flags);
extern void xkb_compose_table_unref(struct xkb_compose_table *t);
extern struct xkb_compose_state *xkb_compose_state_new(struct xkb_compose_table *t, uint32_t flags);
extern void xkb_compose_state_unref(struct xkb_compose_state *s);
extern int xkb_compose_state_feed(struct xkb_compose_state *s, uint32_t sym);
extern int xkb_compose_state_get_status(struct xkb_compose_state *s);
extern uint32_t xkb_compose_state_get_one_sym(struct xkb_compose_state *s);
extern uint32_t xkb_keysym_to_utf32(uint32_t keysym);

// ============================================================================
// Static xdg-shell + wp-fractional-scale protocol definitions (zero unprefixed globals!)
// ============================================================================

static const struct wl_interface *xdg_types_none[] = { NULL, NULL, NULL, NULL };

static const struct wl_interface xdg_surface_iface;
static const struct wl_interface xdg_toplevel_iface;

static const struct wl_interface *xdg_wm_base_get_xdg_surface_types[] = {
    &xdg_surface_iface, &wl_surface_interface
};
static const struct wl_message xdg_wm_base_requests[] = {
    { "destroy", "", xdg_types_none },
    { "create_positioner", "n", xdg_types_none },
    { "get_xdg_surface", "no", xdg_wm_base_get_xdg_surface_types },
    { "pong", "u", xdg_types_none },
};
static const struct wl_message xdg_wm_base_events[] = {
    { "ping", "u", xdg_types_none },
};
static const struct wl_interface xdg_wm_base_iface = {
    "xdg_wm_base", 6, 4, xdg_wm_base_requests, 1, xdg_wm_base_events
};

static const struct wl_interface *xdg_surface_get_toplevel_types[] = {
    &xdg_toplevel_iface
};
static const struct wl_message xdg_surface_requests[] = {
    { "destroy", "", xdg_types_none },
    { "get_toplevel", "n", xdg_surface_get_toplevel_types },
    { "get_popup", "n?oo", xdg_types_none },
    { "set_window_geometry", "iiii", xdg_types_none },
    { "ack_configure", "u", xdg_types_none },
};
static const struct wl_message xdg_surface_events[] = {
    { "configure", "u", xdg_types_none },
};
static const struct wl_interface xdg_surface_iface = {
    "xdg_surface", 6, 5, xdg_surface_requests, 1, xdg_surface_events
};

static const struct wl_message xdg_toplevel_requests[] = {
    { "destroy", "", xdg_types_none },
    { "set_parent", "?o", xdg_types_none },
    { "set_title", "s", xdg_types_none },
    { "set_app_id", "s", xdg_types_none },
};
static const struct wl_message xdg_toplevel_events[] = {
    { "configure", "iia", xdg_types_none },
    { "close", "", xdg_types_none },
    { "configure_bounds", "4ii", xdg_types_none },
    { "wm_capabilities", "5a", xdg_types_none },
};
static const struct wl_interface xdg_toplevel_iface = {
    "xdg_toplevel", 6, 4, xdg_toplevel_requests, 4, xdg_toplevel_events
};

static const struct wl_interface wp_fractional_scale_v1_iface;
static const struct wl_interface *wp_frac_mgr_get_types[] = {
    &wp_fractional_scale_v1_iface, &wl_surface_interface
};
static const struct wl_message wp_frac_mgr_requests[] = {
    { "destroy", "", xdg_types_none },
    { "get_fractional_scale", "no", wp_frac_mgr_get_types },
};
static const struct wl_interface wp_fractional_scale_manager_v1_iface = {
    "wp_fractional_scale_manager_v1", 1, 2, wp_frac_mgr_requests, 0, NULL
};
static const struct wl_message wp_frac_requests[] = {
    { "destroy", "", xdg_types_none },
};
static const struct wl_message wp_frac_events[] = {
    { "preferred_scale", "u", xdg_types_none },
};
static const struct wl_interface wp_fractional_scale_v1_iface = {
    "wp_fractional_scale_v1", 1, 1, wp_frac_requests, 1, wp_frac_events
};

// Static wp_cursor_shape_v1 protocol definitions (zero unprefixed globals).
static const struct wl_interface wp_cursor_shape_device_v1_iface;
static const struct wl_interface *wp_cursor_mgr_get_ptr_types[] = {
    &wp_cursor_shape_device_v1_iface, &wl_pointer_interface
};
static const struct wl_message wp_cursor_mgr_requests[] = {
    { "destroy", "", xdg_types_none },
    { "get_pointer", "no", wp_cursor_mgr_get_ptr_types },
    { "get_tablet_tool_v2", "no", xdg_types_none },
};
static const struct wl_interface wp_cursor_shape_manager_v1_iface = {
    "wp_cursor_shape_manager_v1", 1, 3, wp_cursor_mgr_requests, 0, NULL
};
static const struct wl_message wp_cursor_dev_requests[] = {
    { "destroy", "", xdg_types_none },
    { "set_shape", "uu", xdg_types_none },
};
static const struct wl_interface wp_cursor_shape_device_v1_iface = {
    "wp_cursor_shape_device_v1", 1, 2, wp_cursor_dev_requests, 0, NULL
};

// Static zwp_text_input_v3 protocol definitions (zero unprefixed globals).
static const struct wl_interface zwp_text_input_v3_iface;
static const struct wl_interface *zwp_ti_mgr_get_types[] = {
    &zwp_text_input_v3_iface, &wl_seat_interface
};
static const struct wl_message zwp_ti_mgr_requests[] = {
    { "destroy", "", xdg_types_none },
    { "get_text_input", "no", zwp_ti_mgr_get_types },
};
static const struct wl_interface zwp_text_input_manager_v3_iface = {
    "zwp_text_input_manager_v3", 1, 2, zwp_ti_mgr_requests, 0, NULL
};
static const struct wl_message zwp_ti_requests[] = {
    { "destroy", "", xdg_types_none },
    { "enable", "", xdg_types_none },
    { "disable", "", xdg_types_none },
    { "set_surrounding_text", "sii", xdg_types_none },
    { "set_text_change_cause", "u", xdg_types_none },
    { "set_content_type", "uu", xdg_types_none },
    { "set_cursor_rectangle", "iiii", xdg_types_none },
    { "commit", "", xdg_types_none },
};
static const struct wl_interface *zwp_ti_enter_types[] = { &wl_surface_interface };
static const struct wl_message zwp_ti_events[] = {
    { "enter", "o", zwp_ti_enter_types },
    { "leave", "o", zwp_ti_enter_types },
    { "preedit_string", "?sii", xdg_types_none },
    { "commit_string", "?s", xdg_types_none },
    { "delete_surrounding_text", "uu", xdg_types_none },
    { "done", "u", xdg_types_none },
};
static const struct wl_interface zwp_text_input_v3_iface = {
    "zwp_text_input_v3", 1, 8, zwp_ti_requests, 6, zwp_ti_events
};

// ============================================================================
// Event ring & Linux window state
// ============================================================================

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
};

#define RING_CAP 256u
#define EV_WORDS 8u
#define MAX_SUBLAYERS 32u
#define CLIP_MAX 65536u
#define IME_BUF_MAX 4096u

typedef struct {
    uint32_t layer_id;
    struct wl_proxy *surface;
    struct wl_proxy *subsurface;
} SublayerSlot;

typedef struct {
    struct wl_display *display;
    struct wl_proxy *registry;
    struct wl_proxy *compositor;
    struct wl_proxy *subcompositor;
    struct wl_proxy *seat;
    struct wl_proxy *pointer;
    struct wl_proxy *keyboard;
    struct wl_proxy *xdg_wm_base;
    struct wl_proxy *frac_mgr;
    struct wl_proxy *frac_scale;
    struct wl_proxy *cursor_mgr;
    struct wl_proxy *cursor_dev;
    struct wl_proxy *data_mgr;
    struct wl_proxy *data_dev;
    struct wl_proxy *data_src;
    struct wl_proxy *data_offer;
    struct wl_proxy *ti_mgr;
    struct wl_proxy *text_input;
    struct wl_proxy *surface;
    struct wl_proxy *xdg_surface;
    struct wl_proxy *xdg_toplevel;
    struct wl_proxy *frame_cb;

    struct xkb_context *xkb_ctx;
    struct xkb_keymap *xkb_keymap;
    struct xkb_state *xkb_state;
    struct xkb_compose_table *compose_tbl;
    struct xkb_compose_state *compose_st;

    int wake_fd;
    uint32_t width;
    uint32_t height;
    uint32_t pending_w;
    uint32_t pending_h;
    uint32_t scale_x120;
    float pointer_x;
    float pointer_y;
    uint32_t mods;
    uint32_t last_serial;
    uint32_t ptr_enter_serial;
    int configured;

    char clip_buf[CLIP_MAX];
    uint32_t clip_len;
    int clip_self_owned;
    int offer_has_utf8;

    char ime_pending_preedit[IME_BUF_MAX];
    uint32_t ime_pending_preedit_len;
    int32_t ime_preedit_c0;
    int32_t ime_preedit_c1;
    int ime_has_preedit;
    char ime_pending_commit[IME_BUF_MAX];
    uint32_t ime_pending_commit_len;
    int ime_has_commit;
    char ime_ready_buf[IME_BUF_MAX];
    uint32_t ime_ready_len;

    uint32_t ring[RING_CAP * EV_WORDS];
    uint32_t ring_head;
    uint32_t ring_count;

    SublayerSlot sublayers[MAX_SUBLAYERS];
    uint32_t sublayer_count;

    // Retained AccessKit-style A11yWire snapshot (FFI-3 compliant; no raw sockets).
    uint32_t *a11y_words;
    uint64_t a11y_word_count;
    uint8_t *a11y_utf8;
    uint64_t a11y_utf8_len;
    uint32_t a11y_root_id;
    uint32_t a11y_focused_id;
    uint64_t a11y_seq;
} LinuxWinState;

static inline uint32_t f32_bits(float v) {
    uint32_t b = 0;
    memcpy(&b, &v, sizeof(b));
    return b;
}

static void push_event(LinuxWinState *st, uint32_t kind, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    if (st->ring_count >= RING_CAP) {
        st->ring_head = (st->ring_head + 1u) % RING_CAP;
        st->ring_count -= 1u;
    }
    uint32_t slot = (st->ring_head + st->ring_count) % RING_CAP;
    uint32_t *dst = &st->ring[slot * EV_WORDS];
    dst[0] = kind;
    dst[1] = a0;
    dst[2] = a1;
    dst[3] = a2;
    dst[4] = a3;
    dst[5] = 0;
    dst[6] = 0;
    dst[7] = 0;
    st->ring_count += 1u;
}

// --- Wayland listeners ---

static void on_wm_ping(void *data, struct wl_proxy *wm, uint32_t serial) {
    (void)data;
    wl_proxy_marshal_flags(wm, 3u, NULL, wl_proxy_get_version(wm), 0u, serial);
}
static void (*wm_base_listener[])(void) = { (void (*)(void))on_wm_ping };

static void on_xdg_surface_configure(void *data, struct wl_proxy *xs, uint32_t serial) {
    LinuxWinState *st = (LinuxWinState *)data;
    wl_proxy_marshal_flags(xs, 4u, NULL, wl_proxy_get_version(xs), 0u, serial);
    st->configured = 1;
    // Emit one coalesced resize event per xdg_surface.configure commit.
    if (st->pending_w > 0u && st->pending_h > 0u &&
        (st->pending_w != st->width || st->pending_h != st->height))
    {
        st->width = st->pending_w;
        st->height = st->pending_h;
        push_event(st, EV_RESIZE, st->width, st->height, 0, 0);
    }
    st->pending_w = 0u;
    st->pending_h = 0u;
}
static void (*xdg_surface_listener[])(void) = { (void (*)(void))on_xdg_surface_configure };

static void on_toplevel_configure(void *data, struct wl_proxy *tl, int32_t w, int32_t h, void *states) {
    (void)tl;
    (void)states;
    LinuxWinState *st = (LinuxWinState *)data;
    if (w > 0 && h > 0) {
        st->pending_w = (uint32_t)w;
        st->pending_h = (uint32_t)h;
    }
}
static void on_toplevel_close(void *data, struct wl_proxy *tl) {
    (void)tl;
    LinuxWinState *st = (LinuxWinState *)data;
    push_event(st, EV_CLOSE_REQ, 0, 0, 0, 0);
}
static void on_toplevel_bounds(void *data, struct wl_proxy *tl, int32_t w, int32_t h) {
    (void)data; (void)tl; (void)w; (void)h;
}
static void on_toplevel_caps(void *data, struct wl_proxy *tl, void *caps) {
    (void)data; (void)tl; (void)caps;
}
static void (*xdg_toplevel_listener[])(void) = {
    (void (*)(void))on_toplevel_configure,
    (void (*)(void))on_toplevel_close,
    (void (*)(void))on_toplevel_bounds,
    (void (*)(void))on_toplevel_caps,
};

static void on_frac_scale(void *data, struct wl_proxy *fs, uint32_t scale) {
    (void)fs;
    LinuxWinState *st = (LinuxWinState *)data;
    if (scale > 0 && scale != st->scale_x120) {
        st->scale_x120 = scale;
        push_event(st, EV_SCALE, scale, 0, 0, 0);
    }
}
static void (*frac_scale_listener[])(void) = { (void (*)(void))on_frac_scale };

static void on_ptr_enter(void *data, struct wl_proxy *p, uint32_t serial, struct wl_proxy *s, int32_t sx, int32_t sy) {
    (void)p; (void)s;
    LinuxWinState *st = (LinuxWinState *)data;
    st->last_serial = serial;
    st->ptr_enter_serial = serial;
    st->pointer_x = (float)sx / 256.0f;
    st->pointer_y = (float)sy / 256.0f;
    push_event(st, EV_POINTER_MOVE, f32_bits(st->pointer_x), f32_bits(st->pointer_y), 0, 0);
}
static void on_ptr_leave(void *data, struct wl_proxy *p, uint32_t serial, struct wl_proxy *s) {
    (void)p; (void)serial; (void)s;
    LinuxWinState *st = (LinuxWinState *)data;
    push_event(st, EV_POINTER_LEAVE, 0, 0, 0, 0);
}
static void on_ptr_motion(void *data, struct wl_proxy *p, uint32_t t, int32_t sx, int32_t sy) {
    (void)p; (void)t;
    LinuxWinState *st = (LinuxWinState *)data;
    st->pointer_x = (float)sx / 256.0f;
    st->pointer_y = (float)sy / 256.0f;
    push_event(st, EV_POINTER_MOVE, f32_bits(st->pointer_x), f32_bits(st->pointer_y), 0, 0);
}
static void on_ptr_button(void *data, struct wl_proxy *p, uint32_t serial, uint32_t t, uint32_t btn, uint32_t state) {
    (void)p; (void)t;
    LinuxWinState *st = (LinuxWinState *)data;
    st->last_serial = serial;
    uint32_t mapped = (btn == 0x110u) ? 0u : (btn == 0x111u ? 1u : 2u);
    push_event(st, state ? EV_POINTER_DOWN : EV_POINTER_UP, f32_bits(st->pointer_x), f32_bits(st->pointer_y), mapped, 0);
}
static void on_ptr_axis(void *data, struct wl_proxy *p, uint32_t t, uint32_t axis, int32_t val) {
    (void)p; (void)t;
    LinuxWinState *st = (LinuxWinState *)data;
    float d = (float)val / 256.0f;
    float dx = (axis == 1u) ? d : 0.0f;
    float dy = (axis == 0u) ? d : 0.0f;
    push_event(st, EV_POINTER_WHEEL, f32_bits(st->pointer_x), f32_bits(st->pointer_y), f32_bits(dx), f32_bits(dy));
}
static void on_ptr_frame(void *data, struct wl_proxy *p) { (void)data; (void)p; }
static void on_ptr_axis_source(void *data, struct wl_proxy *p, uint32_t s) { (void)data; (void)p; (void)s; }
static void on_ptr_axis_stop(void *data, struct wl_proxy *p, uint32_t t, uint32_t a) { (void)data; (void)p; (void)t; (void)a; }
static void on_ptr_axis_discrete(void *data, struct wl_proxy *p, uint32_t a, int32_t d) { (void)data; (void)p; (void)a; (void)d; }
static void on_ptr_axis_value120(void *data, struct wl_proxy *p, uint32_t a, int32_t d) { (void)data; (void)p; (void)a; (void)d; }
static void on_ptr_axis_rel_dir(void *data, struct wl_proxy *p, uint32_t a, uint32_t d) { (void)data; (void)p; (void)a; (void)d; }
static void (*pointer_listener[])(void) = {
    (void (*)(void))on_ptr_enter,
    (void (*)(void))on_ptr_leave,
    (void (*)(void))on_ptr_motion,
    (void (*)(void))on_ptr_button,
    (void (*)(void))on_ptr_axis,
    (void (*)(void))on_ptr_frame,
    (void (*)(void))on_ptr_axis_source,
    (void (*)(void))on_ptr_axis_stop,
    (void (*)(void))on_ptr_axis_discrete,
    (void (*)(void))on_ptr_axis_value120,
    (void (*)(void))on_ptr_axis_rel_dir,
};

static void on_kbd_keymap(void *data, struct wl_proxy *k, uint32_t fmt, int fd, uint32_t size) {
    (void)k;
    LinuxWinState *st = (LinuxWinState *)data;
    if (fmt == 1u && size > 0 && st->xkb_ctx) {
        char *map = (char *)mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (map != MAP_FAILED) {
            if (st->xkb_state) xkb_state_unref(st->xkb_state);
            if (st->xkb_keymap) xkb_keymap_unref(st->xkb_keymap);
            st->xkb_keymap = xkb_keymap_new_from_string(st->xkb_ctx, map, 1u, 0u);
            st->xkb_state = st->xkb_keymap ? xkb_state_new(st->xkb_keymap) : NULL;
            munmap(map, size);
        }
    }
    close(fd);
}
static void on_kbd_enter(void *data, struct wl_proxy *k, uint32_t s, struct wl_proxy *surf, void *keys) {
    (void)k; (void)s; (void)surf; (void)keys;
    push_event((LinuxWinState *)data, EV_FOCUS, 1, 0, 0, 0);
}
static void on_kbd_leave(void *data, struct wl_proxy *k, uint32_t s, struct wl_proxy *surf) {
    (void)k; (void)s; (void)surf;
    push_event((LinuxWinState *)data, EV_FOCUS, 0, 0, 0, 0);
}
static void on_kbd_key(void *data, struct wl_proxy *k, uint32_t s, uint32_t t, uint32_t key, uint32_t state) {
    (void)k; (void)t;
    LinuxWinState *st = (LinuxWinState *)data;
    st->last_serial = s;
    uint32_t cp = 0;
    uint32_t xkb_key = key + 8u;
    if (st->xkb_state) {
        uint32_t sym = xkb_state_key_get_one_sym(st->xkb_state, xkb_key);
        if (state && st->compose_st) {
            xkb_compose_state_feed(st->compose_st, sym);
            int cst = xkb_compose_state_get_status(st->compose_st);
            if (cst == 2) { // XKB_COMPOSE_COMPOSED
                uint32_t csym = xkb_compose_state_get_one_sym(st->compose_st);
                cp = xkb_keysym_to_utf32(csym);
            } else if (cst == 0) { // XKB_COMPOSE_NOTHING
                cp = xkb_state_key_get_utf32(st->xkb_state, xkb_key);
            }
        } else {
            cp = xkb_state_key_get_utf32(st->xkb_state, xkb_key);
        }
    }
    push_event(st, state ? EV_KEY_DOWN : EV_KEY_UP, cp, key, st->mods, 0);
}
static void on_kbd_mods(void *data, struct wl_proxy *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
    (void)k; (void)s;
    LinuxWinState *st = (LinuxWinState *)data;
    st->mods = dep | lat;
    if (st->xkb_state) {
        xkb_state_update_mask(st->xkb_state, dep, lat, lock, 0, 0, grp);
    }
}
static void on_kbd_repeat(void *data, struct wl_proxy *k, int32_t rate, int32_t delay) {
    (void)data; (void)k; (void)rate; (void)delay;
}
static void (*keyboard_listener[])(void) = {
    (void (*)(void))on_kbd_keymap,
    (void (*)(void))on_kbd_enter,
    (void (*)(void))on_kbd_leave,
    (void (*)(void))on_kbd_key,
    (void (*)(void))on_kbd_mods,
    (void (*)(void))on_kbd_repeat,
};

// --- Wayland Clipboard (wl_data_device / wl_data_source / wl_data_offer) ---

static void on_data_offer_offer(void *data, struct wl_proxy *offer, const char *mime) {
    (void)offer;
    LinuxWinState *st = (LinuxWinState *)data;
    if (mime && (strcmp(mime, "text/plain;charset=utf-8") == 0 || strcmp(mime, "UTF8_STRING") == 0 || strcmp(mime, "text/plain") == 0)) {
        st->offer_has_utf8 = 1;
    }
}
static void on_data_offer_src_actions(void *data, struct wl_proxy *offer, uint32_t actions) { (void)data; (void)offer; (void)actions; }
static void on_data_offer_action(void *data, struct wl_proxy *offer, uint32_t action) { (void)data; (void)offer; (void)action; }
static void (*data_offer_listener[])(void) = {
    (void (*)(void))on_data_offer_offer,
    (void (*)(void))on_data_offer_src_actions,
    (void (*)(void))on_data_offer_action,
};

static void on_data_dev_offer(void *data, struct wl_proxy *dev, struct wl_proxy *offer) {
    (void)dev;
    LinuxWinState *st = (LinuxWinState *)data;
    if (offer) {
        st->offer_has_utf8 = 0;
        wl_proxy_add_listener(offer, data_offer_listener, st);
    }
}
static void on_data_dev_enter(void *data, struct wl_proxy *d, uint32_t s, struct wl_proxy *sf, int32_t x, int32_t y, struct wl_proxy *o) {
    (void)data; (void)d; (void)s; (void)sf; (void)x; (void)y; (void)o;
}
static void on_data_dev_leave(void *data, struct wl_proxy *d) { (void)data; (void)d; }
static void on_data_dev_motion(void *data, struct wl_proxy *d, uint32_t t, int32_t x, int32_t y) { (void)data; (void)d; (void)t; (void)x; (void)y; }
static void on_data_dev_drop(void *data, struct wl_proxy *d) { (void)data; (void)d; }
static void on_data_dev_selection(void *data, struct wl_proxy *dev, struct wl_proxy *offer) {
    (void)dev;
    LinuxWinState *st = (LinuxWinState *)data;
    if (st->data_offer && st->data_offer != offer) {
        wl_proxy_destroy(st->data_offer);
    }
    st->data_offer = offer;
    if (offer) {
        st->clip_self_owned = 0;
    }
}
static void (*data_device_listener[])(void) = {
    (void (*)(void))on_data_dev_offer,
    (void (*)(void))on_data_dev_enter,
    (void (*)(void))on_data_dev_leave,
    (void (*)(void))on_data_dev_motion,
    (void (*)(void))on_data_dev_drop,
    (void (*)(void))on_data_dev_selection,
};

static void on_data_src_target(void *data, struct wl_proxy *src, const char *mime) { (void)data; (void)src; (void)mime; }
static void on_data_src_send(void *data, struct wl_proxy *src, const char *mime, int fd) {
    (void)src; (void)mime;
    LinuxWinState *st = (LinuxWinState *)data;
    if (fd >= 0) {
        if (st->clip_len > 0u) {
            ssize_t _w = write(fd, st->clip_buf, st->clip_len);
            (void)_w;
        }
        close(fd);
    }
}
static void on_data_src_cancelled(void *data, struct wl_proxy *src) {
    LinuxWinState *st = (LinuxWinState *)data;
    if (st->data_src == src) {
        wl_proxy_destroy(src);
        st->data_src = NULL;
        st->clip_self_owned = 0;
    }
}
static void on_data_src_dnd_drop(void *data, struct wl_proxy *s) { (void)data; (void)s; }
static void on_data_src_dnd_fin(void *data, struct wl_proxy *s) { (void)data; (void)s; }
static void on_data_src_action(void *data, struct wl_proxy *s, uint32_t a) { (void)data; (void)s; (void)a; }
static void (*data_source_listener[])(void) = {
    (void (*)(void))on_data_src_target,
    (void (*)(void))on_data_src_send,
    (void (*)(void))on_data_src_cancelled,
    (void (*)(void))on_data_src_dnd_drop,
    (void (*)(void))on_data_src_dnd_fin,
    (void (*)(void))on_data_src_action,
};

// --- Wayland IME (zwp_text_input_v3) ---

static void on_ti_enter(void *data, struct wl_proxy *ti, struct wl_proxy *surf) { (void)data; (void)ti; (void)surf; }
static void on_ti_leave(void *data, struct wl_proxy *ti, struct wl_proxy *surf) { (void)data; (void)ti; (void)surf; }
static void on_ti_preedit(void *data, struct wl_proxy *ti, const char *text, int32_t c0, int32_t c1) {
    (void)ti;
    LinuxWinState *st = (LinuxWinState *)data;
    st->ime_has_preedit = 1;
    st->ime_preedit_c0 = c0 < 0 ? 0 : c0;
    st->ime_preedit_c1 = c1 < 0 ? 0 : c1;
    if (text) {
        size_t n = strlen(text);
        if (n >= IME_BUF_MAX) n = IME_BUF_MAX - 1u;
        memcpy(st->ime_pending_preedit, text, n);
        st->ime_pending_preedit_len = (uint32_t)n;
    } else {
        st->ime_pending_preedit_len = 0u;
    }
}
static void on_ti_commit(void *data, struct wl_proxy *ti, const char *text) {
    (void)ti;
    LinuxWinState *st = (LinuxWinState *)data;
    if (text && *text) {
        st->ime_has_commit = 1;
        size_t n = strlen(text);
        if (n >= IME_BUF_MAX) n = IME_BUF_MAX - 1u;
        memcpy(st->ime_pending_commit, text, n);
        st->ime_pending_commit_len = (uint32_t)n;
    }
}
static void on_ti_delete_surrounding(void *data, struct wl_proxy *ti, uint32_t before, uint32_t after) {
    (void)data; (void)ti; (void)before; (void)after;
}
static void on_ti_done(void *data, struct wl_proxy *ti, uint32_t serial) {
    (void)ti; (void)serial;
    LinuxWinState *st = (LinuxWinState *)data;
    if (st->ime_has_commit) {
        memcpy(st->ime_ready_buf, st->ime_pending_commit, st->ime_pending_commit_len);
        st->ime_ready_len = st->ime_pending_commit_len;
        push_event(st, EV_IME_COMMIT, st->ime_ready_len, 0u, 0u, 0u);
        st->ime_has_commit = 0;
        st->ime_pending_commit_len = 0u;
    } else if (st->ime_has_preedit) {
        memcpy(st->ime_ready_buf, st->ime_pending_preedit, st->ime_pending_preedit_len);
        st->ime_ready_len = st->ime_pending_preedit_len;
        push_event(st, EV_IME_PREEDIT, st->ime_ready_len, (uint32_t)st->ime_preedit_c0, (uint32_t)st->ime_preedit_c1, 0u);
        st->ime_has_preedit = 0;
        st->ime_pending_preedit_len = 0u;
    }
}
static void (*text_input_listener[])(void) = {
    (void (*)(void))on_ti_enter,
    (void (*)(void))on_ti_leave,
    (void (*)(void))on_ti_preedit,
    (void (*)(void))on_ti_commit,
    (void (*)(void))on_ti_delete_surrounding,
    (void (*)(void))on_ti_done,
};

static void on_seat_caps(void *data, struct wl_proxy *seat, uint32_t caps) {
    LinuxWinState *st = (LinuxWinState *)data;
    if ((caps & 1u) && !st->pointer) {
        st->pointer = wl_proxy_marshal_flags(seat, 0u, &wl_pointer_interface, wl_proxy_get_version(seat), 0u, NULL);
        if (st->pointer) {
            wl_proxy_add_listener(st->pointer, pointer_listener, st);
            if (st->cursor_mgr && !st->cursor_dev) {
                st->cursor_dev = wl_proxy_marshal_flags(
                    st->cursor_mgr, 1u, &wp_cursor_shape_device_v1_iface, 1u, 0u, NULL, st->pointer);
            }
        }
    }
    if ((caps & 2u) && !st->keyboard) {
        st->keyboard = wl_proxy_marshal_flags(seat, 1u, &wl_keyboard_interface, wl_proxy_get_version(seat), 0u, NULL);
        if (st->keyboard) wl_proxy_add_listener(st->keyboard, keyboard_listener, st);
    }
}
static void on_seat_name(void *data, struct wl_proxy *seat, const char *name) {
    (void)data; (void)seat; (void)name;
}
static void (*seat_listener[])(void) = {
    (void (*)(void))on_seat_caps,
    (void (*)(void))on_seat_name,
};

static void on_registry_global(void *data, struct wl_proxy *reg, uint32_t name, const char *iface, uint32_t ver) {
    LinuxWinState *st = (LinuxWinState *)data;
    if (strcmp(iface, "wl_compositor") == 0 && !st->compositor) {
        uint32_t v = ver < 6u ? ver : 6u;
        st->compositor = wl_proxy_marshal_flags(reg, 0u, &wl_compositor_interface, v, 0u, name, "wl_compositor", v, NULL);
    } else if (strcmp(iface, "wl_subcompositor") == 0 && !st->subcompositor) {
        st->subcompositor = wl_proxy_marshal_flags(reg, 0u, &wl_subcompositor_interface, 1u, 0u, name, "wl_subcompositor", 1u, NULL);
    } else if (strcmp(iface, "wl_seat") == 0 && !st->seat) {
        uint32_t v = ver < 7u ? ver : 7u;
        st->seat = wl_proxy_marshal_flags(reg, 0u, &wl_seat_interface, v, 0u, name, "wl_seat", v, NULL);
        if (st->seat) wl_proxy_add_listener(st->seat, seat_listener, st);
    } else if (strcmp(iface, "xdg_wm_base") == 0 && !st->xdg_wm_base) {
        uint32_t v = ver < 6u ? ver : 6u;
        st->xdg_wm_base = wl_proxy_marshal_flags(reg, 0u, &xdg_wm_base_iface, v, 0u, name, "xdg_wm_base", v, NULL);
        if (st->xdg_wm_base) wl_proxy_add_listener(st->xdg_wm_base, wm_base_listener, st);
    } else if (strcmp(iface, "wp_fractional_scale_manager_v1") == 0 && !st->frac_mgr) {
        st->frac_mgr = wl_proxy_marshal_flags(reg, 0u, &wp_fractional_scale_manager_v1_iface, 1u, 0u, name, "wp_fractional_scale_manager_v1", 1u, NULL);
    } else if (strcmp(iface, "wp_cursor_shape_manager_v1") == 0 && !st->cursor_mgr) {
        st->cursor_mgr = wl_proxy_marshal_flags(reg, 0u, &wp_cursor_shape_manager_v1_iface, 1u, 0u, name, "wp_cursor_shape_manager_v1", 1u, NULL);
    } else if (strcmp(iface, "wl_data_device_manager") == 0 && !st->data_mgr) {
        uint32_t v = ver < 3u ? ver : 3u;
        st->data_mgr = wl_proxy_marshal_flags(reg, 0u, &wl_data_device_manager_interface, v, 0u, name, "wl_data_device_manager", v, NULL);
    } else if (strcmp(iface, "zwp_text_input_manager_v3") == 0 && !st->ti_mgr) {
        st->ti_mgr = wl_proxy_marshal_flags(reg, 0u, &zwp_text_input_manager_v3_iface, 1u, 0u, name, "zwp_text_input_manager_v3", 1u, NULL);
    }
}
static void on_registry_remove(void *data, struct wl_proxy *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}
static void (*registry_listener[])(void) = {
    (void (*)(void))on_registry_global,
    (void (*)(void))on_registry_remove,
};

static void on_frame_done(void *data, struct wl_proxy *cb, uint32_t time_ms) {
    LinuxWinState *st = (LinuxWinState *)data;
    if (st->frame_cb == cb) {
        wl_proxy_destroy(cb);
        st->frame_cb = NULL;
    }
    push_event(st, EV_FRAME_TICK, time_ms, 0, 0, 0);
}
static void (*frame_listener[])(void) = { (void (*)(void))on_frame_done };

static void arm_frame_callback(LinuxWinState *st) {
    if (st->surface && !st->frame_cb) {
        st->frame_cb = wl_proxy_marshal_flags(st->surface, 3u, &wl_callback_interface, 1u, 0u, NULL);
        if (st->frame_cb) wl_proxy_add_listener(st->frame_cb, frame_listener, st);
    }
}

// ============================================================================
// Exported FFI functions (`hlinw_` prefix)
// ============================================================================

void *hlinw_open(
    const uint8_t *title_ptr, uint64_t title_len,
    uint32_t width, uint32_t height,
    uint64_t *out_meta_ptr, uint64_t out_meta_len)
{
    LinuxWinState *st = (LinuxWinState *)calloc(1, sizeof(LinuxWinState));
    if (!st) return NULL;
    st->width = width ? width : 800u;
    st->height = height ? height : 600u;
    st->scale_x120 = 120u;
    st->wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (st->wake_fd < 0) {
        free(st);
        return NULL;
    }

    st->xkb_ctx = xkb_context_new(0u);
    if (st->xkb_ctx) {
        // Avoid getenv() so the archive stays FFI-3 admitted without env authority.
        st->compose_tbl = xkb_compose_table_new_from_locale(st->xkb_ctx, "en_US.UTF-8", 0u);
        if (!st->compose_tbl) {
            st->compose_tbl = xkb_compose_table_new_from_locale(st->xkb_ctx, "C.UTF-8", 0u);
        }
        if (!st->compose_tbl) {
            st->compose_tbl = xkb_compose_table_new_from_locale(st->xkb_ctx, "C", 0u);
        }
        if (st->compose_tbl) {
            st->compose_st = xkb_compose_state_new(st->compose_tbl, 0u);
        }
    }

    st->display = wl_display_connect(NULL);
    if (!st->display) {
        close(st->wake_fd);
        if (st->compose_st) xkb_compose_state_unref(st->compose_st);
        if (st->compose_tbl) xkb_compose_table_unref(st->compose_tbl);
        if (st->xkb_ctx) xkb_context_unref(st->xkb_ctx);
        free(st);
        return NULL;
    }

    st->registry = wl_proxy_marshal_flags(
        (struct wl_proxy *)st->display, 1u, &wl_registry_interface, 1u, 0u, NULL);
    wl_proxy_add_listener(st->registry, registry_listener, st);
    wl_display_roundtrip(st->display);
    wl_display_roundtrip(st->display);

    if (!st->compositor || !st->xdg_wm_base) {
        hlinw_close(st);
        return NULL;
    }

    st->surface = wl_proxy_marshal_flags(
        st->compositor, 0u, &wl_surface_interface, wl_proxy_get_version(st->compositor), 0u, NULL);
    st->xdg_surface = wl_proxy_marshal_flags(
        st->xdg_wm_base, 2u, &xdg_surface_iface, wl_proxy_get_version(st->xdg_wm_base), 0u, NULL, st->surface);
    wl_proxy_add_listener(st->xdg_surface, xdg_surface_listener, st);

    st->xdg_toplevel = wl_proxy_marshal_flags(
        st->xdg_surface, 1u, &xdg_toplevel_iface, wl_proxy_get_version(st->xdg_surface), 0u, NULL);
    wl_proxy_add_listener(st->xdg_toplevel, xdg_toplevel_listener, st);

    if (st->frac_mgr) {
        st->frac_scale = wl_proxy_marshal_flags(
            st->frac_mgr, 1u, &wp_fractional_scale_v1_iface, 1u, 0u, NULL, st->surface);
        if (st->frac_scale) wl_proxy_add_listener(st->frac_scale, frac_scale_listener, st);
    }
    if (st->cursor_mgr && st->pointer && !st->cursor_dev) {
        st->cursor_dev = wl_proxy_marshal_flags(
            st->cursor_mgr, 1u, &wp_cursor_shape_device_v1_iface, 1u, 0u, NULL, st->pointer);
    }
    if (st->data_mgr && st->seat) {
        // wl_data_device_manager.get_data_device (opcode 1)
        st->data_dev = wl_proxy_marshal_flags(
            st->data_mgr, 1u, &wl_data_device_interface, wl_proxy_get_version(st->data_mgr), 0u, NULL, st->seat);
        if (st->data_dev) wl_proxy_add_listener(st->data_dev, data_device_listener, st);
    }
    if (st->ti_mgr && st->seat) {
        // zwp_text_input_manager_v3.get_text_input (opcode 1)
        st->text_input = wl_proxy_marshal_flags(
            st->ti_mgr, 1u, &zwp_text_input_v3_iface, 1u, 0u, NULL, st->seat);
        if (st->text_input) wl_proxy_add_listener(st->text_input, text_input_listener, st);
    }

    hlinw_set_title(st, title_ptr, title_len);
    arm_frame_callback(st);
    // wl_surface.commit (opcode 6)
    wl_proxy_marshal_flags(st->surface, 6u, NULL, wl_proxy_get_version(st->surface), 0u);
    wl_display_roundtrip(st->display);

    if (out_meta_ptr && out_meta_len >= 4u) {
        out_meta_ptr[0] = (uint64_t)(uintptr_t)st->display;
        out_meta_ptr[1] = (uint64_t)(uintptr_t)st->surface;
        out_meta_ptr[2] = (uint64_t)(uint32_t)st->wake_fd;
        out_meta_ptr[3] = (uint64_t)st->scale_x120;
    }
    return st;
}

void hlinw_close(void *win) {
    LinuxWinState *st = (LinuxWinState *)win;
    if (!st) return;
    for (uint32_t i = 0; i < st->sublayer_count; i++) {
        if (st->sublayers[i].subsurface) wl_proxy_destroy(st->sublayers[i].subsurface);
        if (st->sublayers[i].surface) wl_proxy_destroy(st->sublayers[i].surface);
    }
    if (st->frame_cb) wl_proxy_destroy(st->frame_cb);
    if (st->frac_scale) wl_proxy_destroy(st->frac_scale);
    if (st->text_input) wl_proxy_destroy(st->text_input);
    if (st->ti_mgr) wl_proxy_destroy(st->ti_mgr);
    if (st->data_offer) wl_proxy_destroy(st->data_offer);
    if (st->data_src) wl_proxy_destroy(st->data_src);
    if (st->data_dev) wl_proxy_destroy(st->data_dev);
    if (st->data_mgr) wl_proxy_destroy(st->data_mgr);
    if (st->cursor_dev) wl_proxy_destroy(st->cursor_dev);
    if (st->cursor_mgr) wl_proxy_destroy(st->cursor_mgr);
    if (st->xdg_toplevel) wl_proxy_destroy(st->xdg_toplevel);
    if (st->xdg_surface) wl_proxy_destroy(st->xdg_surface);
    if (st->surface) wl_proxy_destroy(st->surface);
    if (st->keyboard) wl_proxy_destroy(st->keyboard);
    if (st->pointer) wl_proxy_destroy(st->pointer);
    if (st->seat) wl_proxy_destroy(st->seat);
    if (st->frac_mgr) wl_proxy_destroy(st->frac_mgr);
    if (st->xdg_wm_base) wl_proxy_destroy(st->xdg_wm_base);
    if (st->subcompositor) wl_proxy_destroy(st->subcompositor);
    if (st->compositor) wl_proxy_destroy(st->compositor);
    if (st->registry) wl_proxy_destroy(st->registry);
    if (st->display) wl_display_disconnect(st->display);
    if (st->compose_st) xkb_compose_state_unref(st->compose_st);
    if (st->compose_tbl) xkb_compose_table_unref(st->compose_tbl);
    if (st->xkb_state) xkb_state_unref(st->xkb_state);
    if (st->xkb_keymap) xkb_keymap_unref(st->xkb_keymap);
    if (st->xkb_ctx) xkb_context_unref(st->xkb_ctx);
    if (st->wake_fd >= 0) close(st->wake_fd);
    free(st->a11y_words);
    free(st->a11y_utf8);
    free(st);
}

uint32_t hlinw_poll_events(void *win, uint32_t timeout_ms, uint32_t *ring_out_ptr, uint64_t ring_out_len) {
    LinuxWinState *st = (LinuxWinState *)win;
    if (!st || !st->display) return 0u;

    while (wl_display_prepare_read(st->display) != 0) {
        wl_display_dispatch_pending(st->display);
    }
    wl_display_flush(st->display);

    if (st->ring_count == 0u) {
        struct pollfd fds[2];
        fds[0].fd = wl_display_get_fd(st->display);
        fds[0].events = POLLIN;
        fds[0].revents = 0;
        fds[1].fd = st->wake_fd;
        fds[1].events = POLLIN;
        fds[1].revents = 0;

        int rc = poll(fds, 2, (int)timeout_ms);
        if (rc > 0 && (fds[0].revents & POLLIN)) {
            wl_display_read_events(st->display);
            wl_display_dispatch_pending(st->display);
        } else {
            wl_display_cancel_read(st->display);
        }
        if (rc > 0 && (fds[1].revents & POLLIN)) {
            uint64_t val = 0;
            ssize_t _r = fd_read_bytes(st->wake_fd, &val, sizeof(val));
            (void)_r;
            push_event(st, EV_FRAME_TICK, 0, 0, 0, 0);
        }
    } else {
        wl_display_cancel_read(st->display);
    }

    arm_frame_callback(st);

    uint64_t max_ev = ring_out_len / EV_WORDS;
    uint32_t emitted = 0u;
    while (st->ring_count > 0u && (uint64_t)emitted < max_ev) {
        uint32_t slot = st->ring_head;
        memcpy(&ring_out_ptr[(uint64_t)emitted * EV_WORDS], &st->ring[slot * EV_WORDS], EV_WORDS * sizeof(uint32_t));
        st->ring_head = (st->ring_head + 1u) % RING_CAP;
        st->ring_count -= 1u;
        emitted += 1u;
    }
    return emitted;
}

void hlinw_set_title(void *win, const uint8_t *title_ptr, uint64_t title_len) {
    LinuxWinState *st = (LinuxWinState *)win;
    if (!st || !st->xdg_toplevel) return;
    char buf[256];
    uint64_t n = title_len < 255u ? title_len : 255u;
    if (n > 0u) memcpy(buf, title_ptr, (size_t)n);
    buf[n] = '\0';
    wl_proxy_marshal_flags(st->xdg_toplevel, 2u, NULL, wl_proxy_get_version(st->xdg_toplevel), 0u, buf);
}

void hlinw_set_cursor(void *win, uint32_t cursor_kind) {
    LinuxWinState *st = (LinuxWinState *)win;
    if (!st || !st->cursor_dev) return;
    // Map Hirsel cursor kinds to wp_cursor_shape_device_v1::shape enum:
    // 0 -> default (1), 1 -> pointer (9), 2 -> text (10), 3 -> col-resize (15), 4 -> row-resize (16), 5 -> grab (11)
    uint32_t shape = 1u;
    if (cursor_kind == 1u) shape = 9u;
    else if (cursor_kind == 2u) shape = 10u;
    else if (cursor_kind == 3u) shape = 15u;
    else if (cursor_kind == 4u) shape = 16u;
    else if (cursor_kind == 5u) shape = 11u;
    // wp_cursor_shape_device_v1.set_shape (opcode 1)
    wl_proxy_marshal_flags(st->cursor_dev, 1u, NULL, 1u, 0u, st->ptr_enter_serial, shape);
    wl_display_flush(st->display);
}

void hlinw_set_ime_active(void *win, uint32_t active) {
    LinuxWinState *st = (LinuxWinState *)win;
    if (!st || !st->text_input) return;
    // zwp_text_input_v3.enable (1) / disable (2), then commit (7)
    wl_proxy_marshal_flags(st->text_input, active ? 1u : 2u, NULL, 1u, 0u);
    wl_proxy_marshal_flags(st->text_input, 7u, NULL, 1u, 0u);
    wl_display_flush(st->display);
}

void hlinw_set_ime_rect(void *win, int32_t x, int32_t y, int32_t w, int32_t h) {
    LinuxWinState *st = (LinuxWinState *)win;
    if (!st || !st->text_input) return;
    // zwp_text_input_v3.set_cursor_rectangle (opcode 6), then commit (7)
    wl_proxy_marshal_flags(st->text_input, 6u, NULL, 1u, 0u, x, y, w > 0 ? w : 1, h > 0 ? h : 1);
    wl_proxy_marshal_flags(st->text_input, 7u, NULL, 1u, 0u);
    wl_display_flush(st->display);
}

uint32_t hlinw_ime_take_text(void *win, uint8_t *out_ptr, uint64_t out_len) {
    LinuxWinState *st = (LinuxWinState *)win;
    if (!st || !out_ptr || out_len == 0u || st->ime_ready_len == 0u) return 0u;
    uint32_t n = st->ime_ready_len;
    if ((uint64_t)n > out_len) n = (uint32_t)out_len;
    memcpy(out_ptr, st->ime_ready_buf, n);
    st->ime_ready_len = 0u;
    return n;
}

int32_t hlinw_clipboard_set(void *win, const uint8_t *utf8_ptr, uint64_t utf8_len) {
    LinuxWinState *st = (LinuxWinState *)win;
    if (!st) return -1;
    uint32_t n = utf8_len < CLIP_MAX ? (uint32_t)utf8_len : CLIP_MAX;
    if (n > 0u && utf8_ptr) {
        memcpy(st->clip_buf, utf8_ptr, n);
    }
    st->clip_len = n;
    st->clip_self_owned = 1;

    if (!st->data_mgr || !st->data_dev) return 0;
    if (st->data_src) {
        wl_proxy_destroy(st->data_src);
        st->data_src = NULL;
    }
    // wl_data_device_manager.create_data_source (opcode 0)
    st->data_src = wl_proxy_marshal_flags(
        st->data_mgr, 0u, &wl_data_source_interface, wl_proxy_get_version(st->data_mgr), 0u, NULL);
    if (!st->data_src) return -2;
    wl_proxy_add_listener(st->data_src, data_source_listener, st);
    // wl_data_source.offer (opcode 0)
    wl_proxy_marshal_flags(st->data_src, 0u, NULL, wl_proxy_get_version(st->data_src), 0u, "text/plain;charset=utf-8");
    wl_proxy_marshal_flags(st->data_src, 0u, NULL, wl_proxy_get_version(st->data_src), 0u, "UTF8_STRING");
    // wl_data_device.set_selection (opcode 1)
    wl_proxy_marshal_flags(st->data_dev, 1u, NULL, wl_proxy_get_version(st->data_dev), 0u, st->data_src, st->last_serial);
    wl_display_flush(st->display);
    return 0;
}

uint32_t hlinw_clipboard_get(void *win, uint8_t *out_ptr, uint64_t out_len) {
    LinuxWinState *st = (LinuxWinState *)win;
    if (!st || !out_ptr || out_len == 0u) return 0u;
    if (st->clip_self_owned || !st->data_offer) {
        uint32_t n = st->clip_len;
        if ((uint64_t)n > out_len) n = (uint32_t)out_len;
        if (n > 0u) memcpy(out_ptr, st->clip_buf, n);
        return n;
    }
    int fds[2] = { -1, -1 };
    if (pipe2(fds, O_CLOEXEC) != 0) return 0u;
    // wl_data_offer.receive (opcode 1)
    wl_proxy_marshal_flags(st->data_offer, 1u, NULL, wl_proxy_get_version(st->data_offer), 0u, "text/plain;charset=utf-8", fds[1]);
    close(fds[1]);
    wl_display_flush(st->display);

    uint32_t total = 0u;
    struct pollfd pfd;
    pfd.fd = fds[0];
    pfd.events = POLLIN;
    while ((uint64_t)total < out_len && poll(&pfd, 1, 150) > 0 && (pfd.revents & POLLIN)) {
        ssize_t got = fd_read_bytes(fds[0], out_ptr + total, (size_t)(out_len - total));
        if (got <= 0) break;
        total += (uint32_t)got;
    }
    close(fds[0]);
    return total;
}

uint32_t hlinw_sync_sublayers(void *win, const uint32_t *layers_ptr, uint64_t layers_len) {
    LinuxWinState *st = (LinuxWinState *)win;
    if (!st || !st->compositor || !st->subcompositor || !st->surface) return 0u;

    uint64_t want = layers_len / 8u;
    if (want > MAX_SUBLAYERS) want = MAX_SUBLAYERS;

    // Tear down excess sublayers.
    while (st->sublayer_count > (uint32_t)want) {
        st->sublayer_count -= 1u;
        SublayerSlot *s = &st->sublayers[st->sublayer_count];
        if (s->subsurface) wl_proxy_destroy(s->subsurface);
        if (s->surface) wl_proxy_destroy(s->surface);
        s->subsurface = NULL;
        s->surface = NULL;
    }
    // Create missing wl_subsurface slots and position each one.
    while (st->sublayer_count < (uint32_t)want) {
        SublayerSlot *s = &st->sublayers[st->sublayer_count];
        s->surface = wl_proxy_marshal_flags(
            st->compositor, 0u, &wl_surface_interface, wl_proxy_get_version(st->compositor), 0u, NULL);
        s->subsurface = s->surface ? wl_proxy_marshal_flags(
            st->subcompositor, 1u, &wl_subsurface_interface, 1u, 0u, NULL, s->surface, st->surface) : NULL;
        st->sublayer_count += 1u;
    }
    for (uint32_t i = 0; i < st->sublayer_count; i++) {
        const uint32_t *w = &layers_ptr[(uint64_t)i * 8u];
        st->sublayers[i].layer_id = w[0];
        float fx = 0.0f, fy = 0.0f;
        memcpy(&fx, &w[1], sizeof(fx));
        memcpy(&fy, &w[2], sizeof(fy));
        if (st->sublayers[i].subsurface) {
            // wl_subsurface.set_position (opcode 1)
            wl_proxy_marshal_flags(st->sublayers[i].subsurface, 1u, NULL, 1u, 0u, (int32_t)fx, (int32_t)fy);
        }
    }
    return st->sublayer_count;
}

uint32_t hlinw_sync_a11y(
    void *win,
    uint32_t root_id,
    uint32_t focused_id,
    const uint32_t *nodes_ptr,
    uint64_t nodes_len,
    const uint8_t *utf8_ptr,
    uint64_t utf8_len)
{
    LinuxWinState *st = (LinuxWinState *)win;
    if (!st) return 0u;
    uint32_t node_count = (uint32_t)(nodes_len / 12u);

    if (nodes_len > 0u && nodes_ptr) {
        size_t wbytes = (size_t)nodes_len * sizeof(uint32_t);
        uint32_t *next_w = (uint32_t *)realloc(st->a11y_words, wbytes);
        if (next_w) {
            memcpy(next_w, nodes_ptr, wbytes);
            st->a11y_words = next_w;
            st->a11y_word_count = nodes_len;
        }
    } else {
        st->a11y_word_count = 0u;
    }

    if (utf8_len > 0u && utf8_ptr) {
        uint8_t *next_u = (uint8_t *)realloc(st->a11y_utf8, (size_t)utf8_len);
        if (next_u) {
            memcpy(next_u, utf8_ptr, (size_t)utf8_len);
            st->a11y_utf8 = next_u;
            st->a11y_utf8_len = utf8_len;
        }
    } else {
        st->a11y_utf8_len = 0u;
    }

    st->a11y_root_id = root_id;
    st->a11y_focused_id = focused_id;
    st->a11y_seq += 1u;
    return node_count;
}
