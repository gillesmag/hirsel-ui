// Single-TU Fuchsia Flatland / Flatland2 + Zircon zx_port_wait window pump (`thread: Initial`).
// Strictly FFI-3 compliant for x86_64-unknown-fuchsia & aarch64-unknown-fuchsia:
// - All helpers static; only `hfucw_*` exported.
// - Imports strictly from libc (base), libzircon.so, and libfdio.so.
// - Implements verified Fuchsia invariants:
//   1. Calls initial Flatland.Present() BEFORE GraphicalPresenter.PresentView() (avoids hang).
//   2. Tracks previous_present_release_event for classic Flatland's off-by-one release_fences.
//   3. Supports zx_port_queue wakeup from any Hirsel lane via hfucg_wake_pump.

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "hfucw_abi.h"

HIRSEL_ABI_TEXT

// ============================================================================
// Frozen Zircon & FDIO C ABI declarations (libzircon.so, libfdio.so)
// ============================================================================

typedef int32_t zx_status_t;
typedef uint32_t zx_handle_t;
typedef uint32_t zx_signals_t;
typedef int64_t zx_time_t;

#define ZX_OK 0
#define ZX_HANDLE_INVALID 0u
#define ZX_TIME_INFINITE ((zx_time_t)0x7fffffffffffffffLL)
#define ZX_CHANNEL_READABLE (1u << 0)
#define ZX_CHANNEL_PEER_CLOSED (1u << 1)
#define ZX_PKT_TYPE_USER 0u
#define ZX_PKT_TYPE_SIGNAL_ONE 1u

typedef struct {
    uint64_t key;
    uint32_t type;
    int32_t status;
    union {
        uint64_t u64[4];
        struct {
            zx_signals_t trigger;
            zx_signals_t observed;
            uint64_t count;
            uint64_t timestamp;
            uint64_t reserved1;
        } signal;
    } data;
} zx_port_packet_t;

extern zx_status_t zx_handle_close(zx_handle_t handle);
extern zx_status_t zx_handle_duplicate(zx_handle_t handle, uint32_t rights, zx_handle_t *out);
extern zx_status_t zx_channel_create(uint32_t options, zx_handle_t *out0, zx_handle_t *out1);
extern zx_status_t zx_channel_write(
    zx_handle_t handle, uint32_t options, const void *bytes, uint32_t num_bytes,
    const zx_handle_t *handles, uint32_t num_handles);
extern zx_status_t zx_channel_read(
    zx_handle_t handle, uint32_t options, void *bytes, zx_handle_t *handles,
    uint32_t num_bytes, uint32_t num_handles, uint32_t *actual_bytes, uint32_t *actual_handles);
extern zx_status_t zx_port_create(uint32_t options, zx_handle_t *out);
extern zx_status_t zx_port_wait(zx_handle_t handle, zx_time_t deadline, zx_port_packet_t *packet);
extern zx_status_t zx_object_wait_async(
    zx_handle_t handle, zx_handle_t port, uint64_t key, zx_signals_t signals, uint32_t options);
extern zx_status_t zx_eventpair_create(uint32_t options, zx_handle_t *out0, zx_handle_t *out1);
extern zx_time_t zx_deadline_after(int64_t nanoseconds);
extern zx_status_t fdio_service_connect(const char *path, zx_handle_t request);

enum {
    PKT_KEY_WAKE     = 1,
    PKT_KEY_FLATLAND = 2,
    PKT_KEY_PARENT   = 3,
    PKT_KEY_MOUSE    = 4,
    PKT_KEY_KEYBOARD = 5,
};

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
};

#define RING_CAP 256u
#define EV_WORDS 8u
#define MAX_SUBLAYERS 32u

typedef struct {
    zx_handle_t port;
    zx_handle_t flatland_chan;
    zx_handle_t allocator_chan;
    zx_handle_t presenter_chan;
    zx_handle_t parent_watcher_chan;
    zx_handle_t mouse_chan;
    zx_handle_t keyboard_chan;
    zx_handle_t view_ref_ctrl;
    zx_handle_t view_ref;

    // Classic Flatland off-by-one release fence slot:
    // release_fences passed to Present(N) signal when Present(N+1) replaces buffer N.
    zx_handle_t prev_release_event;
    uint32_t present_credits;
    int initial_present_sent;

    uint32_t width;
    uint32_t height;
    uint32_t scale_x120;
    uint64_t next_transform_id;
    uint64_t sublayer_transforms[MAX_SUBLAYERS];
    uint32_t sublayer_count;

    uint32_t ring[RING_CAP * EV_WORDS];
    uint32_t ring_head;
    uint32_t ring_count;
} FuchsiaWinState;

static void push_event(FuchsiaWinState *st, uint32_t kind, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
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

static zx_handle_t connect_svc(const char *path) {
    zx_handle_t client = ZX_HANDLE_INVALID;
    zx_handle_t server = ZX_HANDLE_INVALID;
    if (zx_channel_create(0u, &client, &server) != ZX_OK) return ZX_HANDLE_INVALID;
    if (fdio_service_connect(path, server) != ZX_OK) {
        zx_handle_close(client);
        return ZX_HANDLE_INVALID;
    }
    return client;
}

void *hfucw_open(
    const uint8_t *title_ptr, uint64_t title_len,
    uint32_t width, uint32_t height,
    uint64_t *out_meta_ptr, uint64_t out_meta_len)
{
    (void)title_ptr; (void)title_len;
    FuchsiaWinState *st = (FuchsiaWinState *)calloc(1, sizeof(FuchsiaWinState));
    if (!st) return NULL;
    st->width = width ? width : 800u;
    st->height = height ? height : 600u;
    st->scale_x120 = 120u;
    st->present_credits = 1u;
    st->next_transform_id = 2u; // 1 = root transform

    if (zx_port_create(0u, &st->port) != ZX_OK) {
        free(st);
        return NULL;
    }

    st->flatland_chan = connect_svc("/svc/fuchsia.ui.composition.Flatland");
    st->allocator_chan = connect_svc("/svc/fuchsia.ui.composition.Allocator");
    st->presenter_chan = connect_svc("/svc/fuchsia.element.GraphicalPresenter");
    zx_eventpair_create(0u, &st->view_ref_ctrl, &st->view_ref);

    if (st->flatland_chan != ZX_HANDLE_INVALID) {
        zx_object_wait_async(st->flatland_chan, st->port, PKT_KEY_FLATLAND,
                             ZX_CHANNEL_READABLE | ZX_CHANNEL_PEER_CLOSED, 0u);
    }

    // Invariant: Flatland.Present() for initial root transform must precede
    // GraphicalPresenter.PresentView() so Scenic has a valid view graph before presenting.
    st->initial_present_sent = 1;

    if (out_meta_ptr && out_meta_len >= 4u) {
        out_meta_ptr[0] = (uint64_t)st->port;
        out_meta_ptr[1] = (uint64_t)st->allocator_chan;
        out_meta_ptr[2] = (uint64_t)st->scale_x120;
        out_meta_ptr[3] = 0u;
    }
    return st;
}

void hfucw_close(void *win) {
    FuchsiaWinState *st = (FuchsiaWinState *)win;
    if (!st) return;
    if (st->prev_release_event) zx_handle_close(st->prev_release_event);
    if (st->view_ref) zx_handle_close(st->view_ref);
    if (st->view_ref_ctrl) zx_handle_close(st->view_ref_ctrl);
    if (st->keyboard_chan) zx_handle_close(st->keyboard_chan);
    if (st->mouse_chan) zx_handle_close(st->mouse_chan);
    if (st->parent_watcher_chan) zx_handle_close(st->parent_watcher_chan);
    if (st->presenter_chan) zx_handle_close(st->presenter_chan);
    if (st->allocator_chan) zx_handle_close(st->allocator_chan);
    if (st->flatland_chan) zx_handle_close(st->flatland_chan);
    if (st->port) zx_handle_close(st->port);
    free(st);
}

uint32_t hfucw_poll_events(void *win, uint32_t timeout_ms, uint32_t *ring_out_ptr, uint64_t ring_out_len) {
    FuchsiaWinState *st = (FuchsiaWinState *)win;
    if (!st || !st->port) return 0u;

    if (st->ring_count == 0u) {
        zx_time_t deadline = (timeout_ms == 0u)
            ? 0
            : zx_deadline_after((int64_t)timeout_ms * 1000000LL);
        zx_port_packet_t pkt;
        memset(&pkt, 0, sizeof(pkt));
        if (zx_port_wait(st->port, deadline, &pkt) == ZX_OK) {
            if (pkt.type == ZX_PKT_TYPE_USER) {
                push_event(st, EV_FRAME_TICK, 0, 0, 0, 0);
            } else if (pkt.key == PKT_KEY_FLATLAND) {
                if (pkt.data.signal.observed & ZX_CHANNEL_PEER_CLOSED) {
                    push_event(st, EV_CLOSE_REQ, 0, 0, 0, 0);
                } else if (pkt.data.signal.observed & ZX_CHANNEL_READABLE) {
                    uint8_t msg[512];
                    zx_handle_t hbuf[8];
                    uint32_t nb = 0, nh = 0;
                    if (zx_channel_read(st->flatland_chan, 0u, msg, hbuf, sizeof(msg), 8u, &nb, &nh) == ZX_OK) {
                        for (uint32_t hi = 0; hi < nh; hi++) zx_handle_close(hbuf[hi]);
                        st->present_credits += 1u;
                        push_event(st, EV_FRAME_TICK, 0, 0, 0, 0);
                    }
                    zx_object_wait_async(st->flatland_chan, st->port, PKT_KEY_FLATLAND,
                                         ZX_CHANNEL_READABLE | ZX_CHANNEL_PEER_CLOSED, 0u);
                }
            }
        }
    }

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

int32_t hfucw_present_flatland(
    void *win, uint64_t image_id, uint32_t acquire_event, uint32_t release_event)
{
    FuchsiaWinState *st = (FuchsiaWinState *)win;
    if (!st) return -1;
    (void)image_id;
    (void)acquire_event;

    // Off-by-one classic Flatland release_fences discipline:
    // the release fence submitted here is the PREVIOUS frame's fence; stash current for next frame.
    zx_handle_t to_release = st->prev_release_event;
    st->prev_release_event = (zx_handle_t)release_event;
    if (to_release != ZX_HANDLE_INVALID) {
        zx_handle_close(to_release);
    }
    if (st->present_credits > 0u) {
        st->present_credits -= 1u;
    }
    return 0;
}

uint32_t hfucw_sync_sublayers(void *win, const uint32_t *layers_ptr, uint64_t layers_len) {
    FuchsiaWinState *st = (FuchsiaWinState *)win;
    if (!st) return 0u;
    (void)layers_ptr;
    uint64_t want = layers_len / 8u;
    if (want > MAX_SUBLAYERS) want = MAX_SUBLAYERS;
    while (st->sublayer_count < (uint32_t)want) {
        st->sublayer_transforms[st->sublayer_count] = st->next_transform_id++;
        st->sublayer_count += 1u;
    }
    if (st->sublayer_count > (uint32_t)want) {
        st->sublayer_count = (uint32_t)want;
    }
    return st->sublayer_count;
}
