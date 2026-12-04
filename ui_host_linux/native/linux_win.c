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
#include <stdio.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <errno.h>
#include <time.h>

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
extern uint32_t xkb_keymap_mod_get_index(struct xkb_keymap *km, const char *name);
extern int xkb_keymap_key_repeats(struct xkb_keymap *km, uint32_t key);
extern uint32_t xkb_keymap_num_layouts(struct xkb_keymap *km);
extern int xkb_keymap_key_get_syms_by_level(
    struct xkb_keymap *km, uint32_t key, uint32_t layout, uint32_t level, const uint32_t **syms_out);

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
    { "show_window_menu", "ouii", xdg_types_none },
    { "move", "ou", xdg_types_none },
    { "resize", "ouu", xdg_types_none },
    { "set_max_size", "ii", xdg_types_none },
    { "set_min_size", "ii", xdg_types_none },
    { "set_maximized", "", xdg_types_none },
    { "unset_maximized", "", xdg_types_none },
    { "set_fullscreen", "?o", xdg_types_none },
    { "unset_fullscreen", "", xdg_types_none },
    { "set_minimized", "", xdg_types_none },
};
enum {
    TL_SET_TITLE = 2, TL_SHOW_WINDOW_MENU = 4, TL_MOVE = 5, TL_RESIZE = 6, TL_SET_MIN_SIZE = 8,
    TL_SET_MAXIMIZED = 9, TL_UNSET_MAXIMIZED = 10, TL_SET_FULLSCREEN = 11, TL_UNSET_FULLSCREEN = 12,
    TL_SET_MINIMIZED = 13,
};
static const struct wl_message xdg_toplevel_events[] = {
    { "configure", "iia", xdg_types_none },
    { "close", "", xdg_types_none },
    { "configure_bounds", "4ii", xdg_types_none },
    { "wm_capabilities", "5a", xdg_types_none },
};
static const struct wl_interface xdg_toplevel_iface = {
    "xdg_toplevel", 6, 14, xdg_toplevel_requests, 4, xdg_toplevel_events
};

// Static zxdg_decoration_manager_v1 protocol definitions: asks the compositor to draw the title
// bar and borders. Where it is missing (GNOME), the window is client-decorated.
static const struct wl_interface zxdg_toplevel_decoration_v1_iface;
static const struct wl_interface *zxdg_deco_mgr_get_types[] = {
    &zxdg_toplevel_decoration_v1_iface, &xdg_toplevel_iface
};
static const struct wl_message zxdg_deco_mgr_requests[] = {
    { "destroy", "", xdg_types_none },
    { "get_toplevel_decoration", "no", zxdg_deco_mgr_get_types },
};
static const struct wl_interface zxdg_decoration_manager_v1_iface = {
    "zxdg_decoration_manager_v1", 1, 2, zxdg_deco_mgr_requests, 0, NULL
};
static const struct wl_message zxdg_deco_requests[] = {
    { "destroy", "", xdg_types_none },
    { "set_mode", "u", xdg_types_none },
    { "unset_mode", "", xdg_types_none },
};
static const struct wl_message zxdg_deco_events[] = {
    { "configure", "u", xdg_types_none },
};
static const struct wl_interface zxdg_toplevel_decoration_v1_iface = {
    "zxdg_toplevel_decoration_v1", 1, 3, zxdg_deco_requests, 1, zxdg_deco_events
};
#define DECO_CLIENT_SIDE 1u
#define DECO_SERVER_SIDE 2u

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

// xdg_activation_v1: only `activate` is sent, with the token a notification click carried.
static const struct wl_interface xdg_activation_token_v1_iface;
static const struct wl_interface *xdg_activation_get_token_types[] = { &xdg_activation_token_v1_iface };
static const struct wl_interface *xdg_activation_activate_types[] = { NULL, &wl_surface_interface };
static const struct wl_interface *xdg_activation_token_serial_types[] = { NULL, &wl_seat_interface };
static const struct wl_interface *xdg_activation_token_surface_types[] = { &wl_surface_interface };
static const struct wl_message xdg_activation_requests[] = {
    { "destroy", "", xdg_types_none },
    { "get_activation_token", "n", xdg_activation_get_token_types },
    { "activate", "so", xdg_activation_activate_types },
};
static const struct wl_interface xdg_activation_v1_iface = {
    "xdg_activation_v1", 1, 3, xdg_activation_requests, 0, NULL
};
static const struct wl_message xdg_activation_token_requests[] = {
    { "set_serial", "uo", xdg_activation_token_serial_types },
    { "set_app_id", "s", xdg_types_none },
    { "set_surface", "o", xdg_activation_token_surface_types },
    { "commit", "", xdg_types_none },
    { "destroy", "", xdg_types_none },
};
static const struct wl_message xdg_activation_token_events[] = {
    { "done", "s", xdg_types_none },
};
static const struct wl_interface xdg_activation_token_v1_iface = {
    "xdg_activation_token_v1", 1, 5, xdg_activation_token_requests, 1, xdg_activation_token_events
};
#define XDG_ACTIVATION_ACTIVATE 2u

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
    EV_WINDOW_STATE  = 15,
};

// EV_WINDOW_STATE a0 bits (ui_core.window).
#define WIN_MAXIMIZED       1u
#define WIN_FULLSCREEN      2u
#define WIN_SYSTEM_TITLEBAR 4u

// hlinw_window_command commands (ui_core.window).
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
};

// ui_core.root key codes and modifier bits.
#define MOD_SHIFT 1u
#define MOD_CTRL  2u
#define MOD_ALT   4u
#define MOD_META  8u
#define XKB_MOD_INVALID 0xffffffffu

// Presses within this time and distance of the previous one count as a double or triple click.
#define MULTI_CLICK_MS 400u
#define MULTI_CLICK_SLOP 4.0f

// A client-decorated window is resized by pressing within this many pixels of its edge.
#define RESIZE_MARGIN 6.0f
// One wheel notch scrolls this many pixels (about three lines of text).
#define WHEEL_NOTCH_PX 48.0f

#define RING_CAP 256u
#define EV_WAKE_SOURCE 16u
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
    struct wl_proxy *deco_mgr;
    struct wl_proxy *deco;

    struct xkb_context *xkb_ctx;
    struct xkb_keymap *xkb_keymap;
    struct xkb_state *xkb_state;
    struct xkb_compose_table *compose_tbl;
    struct xkb_compose_state *compose_st;

    int wake_fd;
    int extra_fd; // a second descriptor to wake on (the session bus), or -1
    struct wl_proxy *activation;
    uint32_t width;
    uint32_t height;
    uint32_t pending_w;
    uint32_t pending_h;
    uint32_t scale_x120;
    float pointer_x;
    float pointer_y;
    uint32_t mods; // ui_core.root MOD_* bits
    uint32_t mod_shift, mod_ctrl, mod_alt, mod_meta; // xkb modifier indices of the keymap
    uint32_t last_serial;
    uint32_t ptr_enter_serial;
    uint32_t press_serial; // serial of the latest pointer press, for move and resize requests
    int configured;

    // Window state reported by the compositor, and what was last sent as EV_WINDOW_STATE.
    uint32_t pending_state;
    uint32_t win_state;
    uint32_t sent_state;
    int state_sent;
    int integrated_titlebar; // the app draws its own title bar
    int server_decorated;

    // Multi-click detection: presses of one button in quick succession at one spot.
    uint32_t click_button;
    uint32_t click_time_ms;
    float click_x;
    float click_y;
    uint32_t click_count;

    // Edge of a client-decorated window under the pointer (xdg_toplevel resize_edge), or 0.
    uint32_t resize_edge;
    uint32_t app_cursor;

    // Scroll deltas of the wl_pointer frame being received.
    float axis_px[2];
    int32_t axis_v120[2];
    int32_t axis_discrete[2];
    uint32_t axis_source;
    int axis_pending;

    // Key repeat (wl_keyboard.repeat_info); the pump synthesizes the repeats.
    int32_t repeat_rate;     // repeats per second, 0 disables
    int32_t repeat_delay_ms;
    uint32_t repeat_key;     // evdev code of the held key, 0 when none
    uint64_t repeat_next_ms;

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

    // Latest packed accessibility tree (hlinw_sync_a11y).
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

static void emit_window_state(LinuxWinState *st);
static void update_resize_edge(LinuxWinState *st);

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
    st->win_state = st->pending_state;
    emit_window_state(st);
    update_resize_edge(st);
}
static void (*xdg_surface_listener[])(void) = { (void (*)(void))on_xdg_surface_configure };

// The window state the app sees: what the compositor reported plus who draws the title bar.
static void emit_window_state(LinuxWinState *st) {
    uint32_t bits = st->win_state | (st->server_decorated ? WIN_SYSTEM_TITLEBAR : 0u);
    if (st->state_sent && bits == st->sent_state) return;
    st->state_sent = 1;
    st->sent_state = bits;
    push_event(st, EV_WINDOW_STATE, bits, 0, 0, 0);
}

struct wl_array {
    size_t size;
    size_t alloc;
    void *data;
};

static void on_toplevel_configure(void *data, struct wl_proxy *tl, int32_t w, int32_t h, struct wl_array *states) {
    (void)tl;
    LinuxWinState *st = (LinuxWinState *)data;
    if (w > 0 && h > 0) {
        st->pending_w = (uint32_t)w;
        st->pending_h = (uint32_t)h;
    }
    uint32_t bits = 0u;
    if (states && states->data) {
        const uint32_t *v = (const uint32_t *)states->data;
        size_t n = states->size / sizeof(uint32_t);
        for (size_t i = 0; i < n; i++) {
            if (v[i] == 1u) bits |= WIN_MAXIMIZED;       // xdg_toplevel.state.maximized
            else if (v[i] == 2u) bits |= WIN_FULLSCREEN; // xdg_toplevel.state.fullscreen
        }
    }
    st->pending_state = bits;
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

static void on_deco_configure(void *data, struct wl_proxy *deco, uint32_t mode) {
    (void)deco;
    LinuxWinState *st = (LinuxWinState *)data;
    st->server_decorated = (mode == DECO_SERVER_SIDE);
    if (st->configured) emit_window_state(st);
}
static void (*deco_listener[])(void) = { (void (*)(void))on_deco_configure };

// Asks for the decoration mode the app wants; the compositor answers with the one it grants.
static void request_decoration_mode(LinuxWinState *st) {
    if (!st->deco) return;
    // zxdg_toplevel_decoration_v1.set_mode (opcode 1)
    wl_proxy_marshal_flags(st->deco, 1u, NULL, 1u, 0u,
                           st->integrated_titlebar ? DECO_CLIENT_SIDE : DECO_SERVER_SIDE);
}

static void on_frac_scale(void *data, struct wl_proxy *fs, uint32_t scale) {
    (void)fs;
    LinuxWinState *st = (LinuxWinState *)data;
    if (scale > 0 && scale != st->scale_x120) {
        st->scale_x120 = scale;
        push_event(st, EV_SCALE, scale, 0, 0, 0);
    }
}
static void (*frac_scale_listener[])(void) = { (void (*)(void))on_frac_scale };

// wp_cursor_shape_device_v1.shape of a ui_core.style cursor kind:
// 0 default, 1 pointer, 2 text, 3 col-resize, 4 row-resize, 5 grab.
static uint32_t app_cursor_shape(uint32_t kind) {
    switch (kind) {
        case 1u: return 4u;  // pointer
        case 2u: return 9u;  // text
        case 3u: return 30u; // col_resize
        case 4u: return 31u; // row_resize
        case 5u: return 16u; // grab
        default: return 1u;  // default
    }
}

// wp_cursor_shape_device_v1.shape of an xdg_toplevel.resize_edge.
static uint32_t edge_cursor_shape(uint32_t edge) {
    switch (edge) {
        case 1u: return 19u;  // top: n_resize
        case 2u: return 22u;  // bottom: s_resize
        case 4u: return 25u;  // left: w_resize
        case 8u: return 18u;  // right: e_resize
        case 5u: return 21u;  // top_left: nw_resize
        case 9u: return 20u;  // top_right: ne_resize
        case 6u: return 24u;  // bottom_left: sw_resize
        case 10u: return 23u; // bottom_right: se_resize
        default: return 1u;
    }
}

static void apply_cursor(LinuxWinState *st) {
    if (!st->cursor_dev) return;
    uint32_t shape = st->resize_edge ? edge_cursor_shape(st->resize_edge) : app_cursor_shape(st->app_cursor);
    // wp_cursor_shape_device_v1.set_shape (opcode 1)
    wl_proxy_marshal_flags(st->cursor_dev, 1u, NULL, 1u, 0u, st->ptr_enter_serial, shape);
}

// The compositor resizes a window it decorates. One the app decorates is resized from its
// edges here, since nothing else would.
static void update_resize_edge(LinuxWinState *st) {
    uint32_t edge = 0u;
    if (!st->server_decorated && (st->win_state & (WIN_MAXIMIZED | WIN_FULLSCREEN)) == 0u) {
        // Corners reach further along each edge, so they are easy to hit.
        float corner = RESIZE_MARGIN * 3.0f;
        float w = (float)st->width, h = (float)st->height;
        float x = st->pointer_x, y = st->pointer_y;
        int near_l = x < RESIZE_MARGIN, near_r = x >= w - RESIZE_MARGIN;
        int near_t = y < RESIZE_MARGIN, near_b = y >= h - RESIZE_MARGIN;
        if (near_l || near_r || near_t || near_b) {
            if (y < corner && (near_l || near_r || near_t)) edge |= 1u;
            else if (y >= h - corner && (near_l || near_r || near_b)) edge |= 2u;
            if (x < corner && (near_t || near_b || near_l)) edge |= 4u;
            else if (x >= w - corner && (near_t || near_b || near_r)) edge |= 8u;
        }
    }
    if (edge != st->resize_edge) {
        st->resize_edge = edge;
        apply_cursor(st);
    }
}

static void on_ptr_enter(void *data, struct wl_proxy *p, uint32_t serial, struct wl_proxy *s, int32_t sx, int32_t sy) {
    (void)p; (void)s;
    LinuxWinState *st = (LinuxWinState *)data;
    st->last_serial = serial;
    st->ptr_enter_serial = serial;
    st->pointer_x = (float)sx / 256.0f;
    st->pointer_y = (float)sy / 256.0f;
    // The cursor is undefined on entry until the client sets one.
    st->resize_edge = 0u;
    update_resize_edge(st);
    if (st->resize_edge == 0u) apply_cursor(st);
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
    update_resize_edge(st);
    push_event(st, EV_POINTER_MOVE, f32_bits(st->pointer_x), f32_bits(st->pointer_y), 0, 0);
}
static void on_ptr_button(void *data, struct wl_proxy *p, uint32_t serial, uint32_t t, uint32_t btn, uint32_t state) {
    (void)p;
    LinuxWinState *st = (LinuxWinState *)data;
    st->last_serial = serial;
    // evdev BTN_LEFT / BTN_RIGHT / BTN_MIDDLE -> ui_core buttons 0 / 1 / 2; others are not forwarded.
    uint32_t mapped;
    if (btn == 0x110u) mapped = 0u;
    else if (btn == 0x111u) mapped = 1u;
    else if (btn == 0x112u) mapped = 2u;
    else return;
    if (state) {
        st->press_serial = serial;
        if (mapped == 0u && st->resize_edge && st->xdg_toplevel && st->seat) {
            // The compositor takes the pointer for the resize; the app never sees this press.
            wl_proxy_marshal_flags(st->xdg_toplevel, TL_RESIZE, NULL, wl_proxy_get_version(st->xdg_toplevel), 0u,
                                   st->seat, serial, st->resize_edge);
            return;
        }
        float dx = st->pointer_x - st->click_x, dy = st->pointer_y - st->click_y;
        int again = st->click_count > 0u && mapped == st->click_button && t - st->click_time_ms <= MULTI_CLICK_MS
            && dx >= -MULTI_CLICK_SLOP && dx <= MULTI_CLICK_SLOP && dy >= -MULTI_CLICK_SLOP && dy <= MULTI_CLICK_SLOP;
        st->click_count = again ? st->click_count + 1u : 1u;
        st->click_button = mapped;
        st->click_time_ms = t;
        st->click_x = st->pointer_x;
        st->click_y = st->pointer_y;
        // Pointer events carry the held modifiers in the low byte of a3 and, for a press, the click count above it.
        push_event(st, EV_POINTER_DOWN, f32_bits(st->pointer_x), f32_bits(st->pointer_y), mapped, st->mods | (st->click_count << 8));
        return;
    }
    push_event(st, EV_POINTER_UP, f32_bits(st->pointer_x), f32_bits(st->pointer_y), mapped, st->mods);
}

#define AXIS_SOURCE_NONE 0xffffffffu

// Emits the scroll of one wl_pointer frame. ui_core moves content by the delta (positive dy
// shows what is above), the opposite sign of a Wayland axis value.
static void flush_axis(LinuxWinState *st) {
    if (!st->axis_pending) return;
    float d[2];
    // wl_pointer.axis_source: 0 wheel, 1 finger, 2 continuous, 3 wheel_tilt.
    int wheel = (st->axis_source == 0u || st->axis_source == 3u);
    for (int a = 0; a < 2; a++) {
        float px = st->axis_px[a];
        if (wheel) {
            // A wheel reports notches; its axis value is in an arbitrary unit (15 per notch from libinput).
            if (st->axis_v120[a] != 0) px = (float)st->axis_v120[a] / 120.0f * WHEEL_NOTCH_PX;
            else if (st->axis_discrete[a] != 0) px = (float)st->axis_discrete[a] * WHEEL_NOTCH_PX;
            else px = px / 15.0f * WHEEL_NOTCH_PX;
        }
        d[a] = -px;
        st->axis_px[a] = 0.0f;
        st->axis_v120[a] = 0;
        st->axis_discrete[a] = 0;
    }
    st->axis_pending = 0;
    st->axis_source = AXIS_SOURCE_NONE;
    if (d[0] != 0.0f || d[1] != 0.0f) {
        // wl_pointer.axis: 0 vertical, 1 horizontal.
        push_event(st, EV_POINTER_WHEEL, f32_bits(st->pointer_x), f32_bits(st->pointer_y), f32_bits(d[1]), f32_bits(d[0]));
        // The modifiers held ride in the record's sixth word.
        st->ring[((st->ring_head + st->ring_count - 1u) % RING_CAP) * EV_WORDS + 5u] = st->mods;
    }
}
static void on_ptr_axis(void *data, struct wl_proxy *p, uint32_t t, uint32_t axis, int32_t val) {
    (void)t;
    LinuxWinState *st = (LinuxWinState *)data;
    if (axis > 1u) return;
    st->axis_px[axis] += (float)val / 256.0f;
    st->axis_pending = 1;
    // wl_pointer.frame groups axis events since version 5; before that each one stands alone.
    if (wl_proxy_get_version(p) < 5u) flush_axis(st);
}
static void on_ptr_frame(void *data, struct wl_proxy *p) {
    (void)p;
    flush_axis((LinuxWinState *)data);
}
static void on_ptr_axis_source(void *data, struct wl_proxy *p, uint32_t s) {
    (void)p;
    ((LinuxWinState *)data)->axis_source = s;
}
static void on_ptr_axis_stop(void *data, struct wl_proxy *p, uint32_t t, uint32_t a) { (void)data; (void)p; (void)t; (void)a; }
static void on_ptr_axis_discrete(void *data, struct wl_proxy *p, uint32_t a, int32_t d) {
    (void)p;
    LinuxWinState *st = (LinuxWinState *)data;
    if (a > 1u) return;
    st->axis_discrete[a] += d;
    st->axis_pending = 1;
}
static void on_ptr_axis_value120(void *data, struct wl_proxy *p, uint32_t a, int32_t d) {
    (void)p;
    LinuxWinState *st = (LinuxWinState *)data;
    if (a > 1u) return;
    st->axis_v120[a] += d;
    st->axis_pending = 1;
}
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

static uint64_t now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0u;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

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
            if (st->xkb_keymap) {
                st->mod_shift = xkb_keymap_mod_get_index(st->xkb_keymap, "Shift");
                st->mod_ctrl = xkb_keymap_mod_get_index(st->xkb_keymap, "Control");
                st->mod_alt = xkb_keymap_mod_get_index(st->xkb_keymap, "Mod1");
                st->mod_meta = xkb_keymap_mod_get_index(st->xkb_keymap, "Mod4");
            }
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
    LinuxWinState *st = (LinuxWinState *)data;
    st->repeat_key = 0u;
    push_event(st, EV_FOCUS, 0, 0, 0, 0);
}

// A printable ASCII keysym as a ui_core.root key code (letters upper-case), or 0.
static uint32_t ascii_key(uint32_t sym) {
    if (sym >= 'a' && sym <= 'z') return sym - 'a' + 'A';
    if (sym >= 0x20u && sym < 0x7fu) return sym;
    return 0u;
}

// The ui_core.root key code (KEY_TAB = 9, KEY_LEFT = 0x125, KEY_A = 65, ...) of a key.
static uint32_t core_key_code(LinuxWinState *st, uint32_t xkb_key, uint32_t sym) {
    switch (sym) {
        case 0xff08u: return 8u;                    // BackSpace
        case 0xff09u: case 0xfe20u: return 9u;      // Tab, ISO_Left_Tab
        case 0xff0du: case 0xff8du: return 13u;     // Return, KP_Enter
        case 0xff1bu: return 27u;                   // Escape
        case 0xffffu: case 0xff9fu: return 127u;    // Delete, KP_Delete
        case 0xff55u: case 0xff9au: return 0x121u;  // Page_Up, KP_Page_Up
        case 0xff56u: case 0xff9bu: return 0x122u;  // Page_Down, KP_Page_Down
        case 0xff57u: case 0xff9cu: return 0x123u;  // End, KP_End
        case 0xff50u: case 0xff95u: return 0x124u;  // Home, KP_Home
        case 0xff51u: case 0xff96u: return 0x125u;  // Left, KP_Left
        case 0xff52u: case 0xff97u: return 0x126u;  // Up, KP_Up
        case 0xff53u: case 0xff98u: return 0x127u;  // Right, KP_Right
        case 0xff54u: case 0xff99u: return 0x128u;  // Down, KP_Down
        default: break;
    }
    uint32_t code = ascii_key(sym);
    if (code) return code;
    // A non-Latin layout: shortcuts follow the Latin letter another layout has on this key.
    if (st->xkb_keymap) {
        uint32_t layouts = xkb_keymap_num_layouts(st->xkb_keymap);
        for (uint32_t l = 0; l < layouts; l++) {
            const uint32_t *syms = NULL;
            if (xkb_keymap_key_get_syms_by_level(st->xkb_keymap, xkb_key, l, 0u, &syms) > 0 && syms) {
                code = ascii_key(syms[0]);
                if (code) return code;
            }
        }
    }
    return 0x1000u + (xkb_key - 8u);
}

// Text comes from printable characters typed without Control, Alt or Super.
static uint32_t text_codepoint(LinuxWinState *st, uint32_t cp) {
    if (cp < 0x20u || cp == 0x7fu || (st->mods & (MOD_CTRL | MOD_ALT | MOD_META))) return 0u;
    return cp;
}

static void on_kbd_key(void *data, struct wl_proxy *k, uint32_t s, uint32_t t, uint32_t key, uint32_t state) {
    (void)k; (void)t;
    LinuxWinState *st = (LinuxWinState *)data;
    st->last_serial = s;
    uint32_t cp = 0;
    uint32_t sym = 0;
    uint32_t xkb_key = key + 8u;
    if (st->xkb_state) {
        sym = xkb_state_key_get_one_sym(st->xkb_state, xkb_key);
        // A modifier key is not part of a sequence: the compose state ignores it (feed
        // returns 0) and keeps the status of the key before, which is not this key's.
        if (state && st->compose_st && xkb_compose_state_feed(st->compose_st, sym) == 1) {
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
    if (state) {
        if (st->repeat_rate > 0 && st->xkb_keymap && xkb_keymap_key_repeats(st->xkb_keymap, xkb_key)) {
            st->repeat_key = key;
            st->repeat_next_ms = now_ms() + (uint64_t)st->repeat_delay_ms;
        }
    } else if (key == st->repeat_key) {
        st->repeat_key = 0u;
    }
    push_event(st, state ? EV_KEY_DOWN : EV_KEY_UP, text_codepoint(st, cp), core_key_code(st, xkb_key, sym), st->mods, 0);
}

// Synthesizes the key presses of a held key that are due. Returns the milliseconds until the
// next one, or -1 when no key repeats.
static int pump_key_repeat(LinuxWinState *st) {
    if (st->repeat_key == 0u || st->repeat_rate <= 0 || !st->xkb_state) return -1;
    uint64_t now = now_ms();
    uint64_t interval = 1000u / (uint64_t)st->repeat_rate;
    if (interval == 0u) interval = 1u;
    if (now >= st->repeat_next_ms) {
        uint32_t xkb_key = st->repeat_key + 8u;
        uint32_t sym = xkb_state_key_get_one_sym(st->xkb_state, xkb_key);
        uint32_t cp = xkb_state_key_get_utf32(st->xkb_state, xkb_key);
        push_event(st, EV_KEY_DOWN, text_codepoint(st, cp), core_key_code(st, xkb_key, sym), st->mods, 0);
        // A pump that fell behind does not replay the repeats it missed.
        st->repeat_next_ms += interval;
        if (st->repeat_next_ms <= now) st->repeat_next_ms = now + interval;
    }
    return (int)(st->repeat_next_ms - now);
}

static void on_kbd_mods(void *data, struct wl_proxy *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
    (void)k; (void)s;
    LinuxWinState *st = (LinuxWinState *)data;
    uint32_t active = dep | lat;
    uint32_t mods = 0u;
    if (st->mod_shift < 32u && (active & (1u << st->mod_shift))) mods |= MOD_SHIFT;
    if (st->mod_ctrl < 32u && (active & (1u << st->mod_ctrl))) mods |= MOD_CTRL;
    if (st->mod_alt < 32u && (active & (1u << st->mod_alt))) mods |= MOD_ALT;
    if (st->mod_meta < 32u && (active & (1u << st->mod_meta))) mods |= MOD_META;
    st->mods = mods;
    if (st->xkb_state) {
        xkb_state_update_mask(st->xkb_state, dep, lat, lock, 0, 0, grp);
    }
}
static void on_kbd_repeat(void *data, struct wl_proxy *k, int32_t rate, int32_t delay) {
    (void)k;
    LinuxWinState *st = (LinuxWinState *)data;
    st->repeat_rate = rate;
    st->repeat_delay_ms = delay;
    if (rate <= 0) st->repeat_key = 0u;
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
        uint32_t v = ver < 8u ? ver : 8u; // 8: wl_pointer.axis_value120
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
    } else if (strcmp(iface, "zxdg_decoration_manager_v1") == 0 && !st->deco_mgr) {
        st->deco_mgr = wl_proxy_marshal_flags(reg, 0u, &zxdg_decoration_manager_v1_iface, 1u, 0u, name, "zxdg_decoration_manager_v1", 1u, NULL);
    } else if (strcmp(iface, "xdg_activation_v1") == 0 && !st->activation) {
        st->activation = wl_proxy_marshal_flags(reg, 0u, &xdg_activation_v1_iface, 1u, 0u, name, "xdg_activation_v1", 1u, NULL);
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
    st->axis_source = AXIS_SOURCE_NONE;
    st->mod_shift = st->mod_ctrl = st->mod_alt = st->mod_meta = XKB_MOD_INVALID;
    // wl_keyboard.repeat_info replaces these on seats that send it (version 4 and later).
    st->repeat_rate = 25;
    st->repeat_delay_ms = 600;
    st->wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    st->extra_fd = -1;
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

    if (st->deco_mgr) {
        // zxdg_decoration_manager_v1.get_toplevel_decoration (opcode 1)
        st->deco = wl_proxy_marshal_flags(
            st->deco_mgr, 1u, &zxdg_toplevel_decoration_v1_iface, 1u, 0u, NULL, st->xdg_toplevel);
        if (st->deco) {
            wl_proxy_add_listener(st->deco, deco_listener, st);
            request_decoration_mode(st);
        }
    }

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
    if (st->deco) wl_proxy_destroy(st->deco);
    if (st->deco_mgr) wl_proxy_destroy(st->deco_mgr);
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

    int repeat_in_ms = pump_key_repeat(st);
    if (repeat_in_ms >= 0 && (uint32_t)repeat_in_ms < timeout_ms) timeout_ms = (uint32_t)repeat_in_ms;

    if (st->ring_count == 0u) {
        struct pollfd fds[3];
        fds[0].fd = wl_display_get_fd(st->display);
        fds[0].events = POLLIN;
        fds[0].revents = 0;
        fds[1].fd = st->wake_fd;
        fds[1].events = POLLIN;
        fds[1].revents = 0;
        fds[2].fd = st->extra_fd;
        fds[2].events = POLLIN;
        fds[2].revents = 0;

        int rc = poll(fds, st->extra_fd >= 0 ? 3 : 2, (int)timeout_ms);
        // What is on the extra descriptor is its owner's to read: the event only says so.
        if (rc > 0 && st->extra_fd >= 0 && (fds[2].revents & (POLLIN | POLLHUP | POLLERR))) {
            push_event(st, EV_WAKE_SOURCE, 0, 0, 0, 0);
        }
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
        pump_key_repeat(st);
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
    wl_proxy_marshal_flags(st->xdg_toplevel, TL_SET_TITLE, NULL, wl_proxy_get_version(st->xdg_toplevel), 0u, buf);
}

void hlinw_window_command(void *win, uint32_t command) {
    LinuxWinState *st = (LinuxWinState *)win;
    if (!st || !st->xdg_toplevel) return;
    struct wl_proxy *tl = st->xdg_toplevel;
    uint32_t v = wl_proxy_get_version(tl);
    int maximized = (st->win_state & WIN_MAXIMIZED) != 0u;
    switch (command) {
        case CMD_MINIMIZE:
            wl_proxy_marshal_flags(tl, TL_SET_MINIMIZED, NULL, v, 0u);
            break;
        case CMD_TOGGLE_MAXIMIZE:
        case CMD_TITLEBAR_DOUBLE_CLICK:
            wl_proxy_marshal_flags(tl, maximized ? TL_UNSET_MAXIMIZED : TL_SET_MAXIMIZED, NULL, v, 0u);
            break;
        case CMD_ENTER_FULLSCREEN:
            wl_proxy_marshal_flags(tl, TL_SET_FULLSCREEN, NULL, v, 0u, NULL);
            break;
        case CMD_EXIT_FULLSCREEN:
            wl_proxy_marshal_flags(tl, TL_UNSET_FULLSCREEN, NULL, v, 0u);
            break;
        case CMD_BEGIN_MOVE:
            // Valid only in answer to a pointer press; the compositor then owns the pointer
            // until release, so the app sees a pointer leave and no release.
            if (st->seat) wl_proxy_marshal_flags(tl, TL_MOVE, NULL, v, 0u, st->seat, st->press_serial);
            break;
        case CMD_WINDOW_MENU:
            if (st->seat) {
                wl_proxy_marshal_flags(tl, TL_SHOW_WINDOW_MENU, NULL, v, 0u, st->seat, st->press_serial,
                                       (int32_t)st->pointer_x, (int32_t)st->pointer_y);
            }
            break;
        case CMD_INTEGRATED_TITLEBAR_ON:
        case CMD_INTEGRATED_TITLEBAR_OFF:
            st->integrated_titlebar = (command == CMD_INTEGRATED_TITLEBAR_ON);
            request_decoration_mode(st);
            break;
        default:
            break;
    }
    wl_display_flush(st->display);
}

void hlinw_set_min_size(void *win, uint32_t width, uint32_t height) {
    LinuxWinState *st = (LinuxWinState *)win;
    if (!st || !st->xdg_toplevel) return;
    wl_proxy_marshal_flags(st->xdg_toplevel, TL_SET_MIN_SIZE, NULL, wl_proxy_get_version(st->xdg_toplevel), 0u,
                           (int32_t)width, (int32_t)height);
    // Size limits are double-buffered state: they apply with the next wl_surface.commit.
}

void hlinw_set_cursor(void *win, uint32_t cursor_kind) {
    LinuxWinState *st = (LinuxWinState *)win;
    if (!st) return;
    st->app_cursor = cursor_kind;
    // Over a resize edge the edge's cursor stays; the app's returns when the pointer leaves it.
    if (st->resize_edge == 0u && st->cursor_dev) {
        apply_cursor(st);
        wl_display_flush(st->display);
    }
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

// Keeps the latest packed accessibility tree (ui_core.a11y.pack_wire: A11Y_WORDS words per
// node) for the window. Nothing reads it yet: there is no AT-SPI bridge. Returns the node count.
#define A11Y_WORDS 20u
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
    uint32_t node_count = (uint32_t)(nodes_len / A11Y_WORDS);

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

// A descriptor the event pump also waits on (-1 for none): data on it ends the wait with an
// EV_WAKE_SOURCE event.
void hlinw_set_wake_source(void *win, int32_t fd) {
    LinuxWinState *st = (LinuxWinState *)win;
    if (st) st->extra_fd = fd;
}

// Brings the window forward with an xdg-activation token (from a notification click). A
// compositor without the protocol, or an empty token, leaves the window where it is.
void hlinw_activate(void *win, const uint8_t *token_ptr, uint64_t token_len) {
    LinuxWinState *st = (LinuxWinState *)win;
    if (!st || !st->activation || !st->surface || !token_ptr || token_len == 0u || token_len > 1023u) return;
    char token[1024];
    memcpy(token, token_ptr, token_len);
    token[token_len] = 0;
    wl_proxy_marshal_flags(st->activation, XDG_ACTIVATION_ACTIVATE, NULL, 1u, 0u, token, st->surface);
    wl_display_flush(st->display);
}

// ============================================================================
// A non-blocking unix stream socket to the session bus. The D-Bus protocol on it is spoken in
// Hirsel (ui_host_linux/dbus.hirsel); this is only the descriptor. glibc's socket calls are
// not among the admitted imports, so they go through syscall().
// ============================================================================

typedef struct LinuxBus {
    int fd;
} LinuxBus;

// 1 inside a Flatpak sandbox, which always has /.flatpak-info.
uint32_t hlinw_in_flatpak(void) {
    return syscall(SYS_access, "/.flatpak-info", F_OK) == 0 ? 1u : 0u;
}

void *hlinw_bus_open(void) {
    LinuxBus *bus = (LinuxBus *)calloc(1, sizeof(LinuxBus));
    if (bus) bus->fd = -1;
    return bus;
}

// Connects to the socket at `path` (a leading '@' names an abstract socket), or with no
// path to the user's session bus at /run/user/<uid>/bus. 1 when connected.
uint32_t hlinw_bus_connect(void *handle, const uint8_t *path_ptr, uint64_t path_len) {
    LinuxBus *bus = (LinuxBus *)handle;
    if (!bus) return 0u;
    if (bus->fd >= 0) {
        close(bus->fd);
        bus->fd = -1;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    size_t n = 0;
    if (path_ptr && path_len > 0u) {
        if (path_len >= sizeof(addr.sun_path)) return 0u;
        memcpy(addr.sun_path, path_ptr, path_len);
        n = (size_t)path_len;
        if (addr.sun_path[0] == '@') addr.sun_path[0] = 0;
    } else {
        long uid = syscall(SYS_getuid);
        int w = snprintf(addr.sun_path, sizeof(addr.sun_path), "/run/user/%ld/bus", uid);
        if (w <= 0 || (size_t)w >= sizeof(addr.sun_path)) return 0u;
        n = (size_t)w;
    }
    int fd = (int)syscall(SYS_socket, AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return 0u;
    size_t addr_len = offsetof(struct sockaddr_un, sun_path) + n + (addr.sun_path[0] == 0 ? 0u : 1u);
    if (syscall(SYS_connect, fd, &addr, addr_len) != 0) {
        close(fd);
        return 0u;
    }
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        close(fd);
        return 0u;
    }
    bus->fd = fd;
    return 1u;
}

// The descriptor, for `hlinw_set_wake_source`; -1 when not connected.
int32_t hlinw_bus_fd(void *handle) {
    LinuxBus *bus = (LinuxBus *)handle;
    return bus ? bus->fd : -1;
}

// Writes what the socket takes now. The count written (0 when it would block), -1 when the
// connection is gone.
int32_t hlinw_bus_send(void *handle, const uint8_t *ptr, uint64_t len) {
    LinuxBus *bus = (LinuxBus *)handle;
    if (!bus || bus->fd < 0) return -1;
    if (!ptr || len == 0u) return 0;
    if (len > 0x7fffffffu) len = 0x7fffffffu;
    long r = syscall(SYS_sendto, bus->fd, ptr, (size_t)len, MSG_NOSIGNAL | MSG_DONTWAIT, NULL, 0);
    if (r >= 0) return (int32_t)r;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return 0;
    close(bus->fd);
    bus->fd = -1;
    return -1;
}

// Reads what has arrived. The count read (0 when nothing has), -1 when the connection is
// gone.
int32_t hlinw_bus_recv(void *handle, uint8_t *out_ptr, uint64_t out_len) {
    LinuxBus *bus = (LinuxBus *)handle;
    if (!bus || bus->fd < 0) return -1;
    if (!out_ptr || out_len == 0u) return 0;
    if (out_len > 0x7fffffffu) out_len = 0x7fffffffu;
    long r = syscall(SYS_recvfrom, bus->fd, out_ptr, (size_t)out_len, MSG_DONTWAIT, NULL, NULL);
    if (r > 0) return (int32_t)r;
    if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return 0;
    close(bus->fd);
    bus->fd = -1;
    return -1;
}

// Waits up to `ms` for the bus to have something to read: 1 when it has, 0 when the
// time ran out, -1 when the connection is gone.
int32_t hlinw_bus_wait(void *handle, uint32_t ms) {
    LinuxBus *bus = (LinuxBus *)handle;
    if (!bus || bus->fd < 0) return -1;
    struct pollfd p = { .fd = bus->fd, .events = POLLIN, .revents = 0 };
    int r = poll(&p, 1, (int)(ms > 60000u ? 60000u : ms));
    if (r > 0) return 1;
    return 0;
}

void hlinw_bus_close(void *handle) {
    LinuxBus *bus = (LinuxBus *)handle;
    if (!bus) return;
    if (bus->fd >= 0) close(bus->fd);
    free(bus);
}
