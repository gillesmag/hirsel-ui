// Optional, per-window flight recorder. Only the presentation slot is shared
// with Metal. No event payload, device identity, text or pixels enter the log.
#include <time.h>
#include <stdatomic.h>

#define TRACE_SLOTS 640u
#define TRACE_FIELDS 15u
#define TRACE_WINDOW_US 5000000ull
enum TraceField {
    SEQ, INPUT_COUNT, INPUT_MASK, INPUT_US, POLL_US, DISPATCH_US, UPDATE_US,
    LAYOUT_US, PAINT_US, DRAWABLE_US, COMMIT_US, DISPLAY_US,
    LAYOUT_NODES, PAINT_NODES, REUSED_NODES
};

typedef struct {
    uint64_t row[TRACE_FIELDS];
    _Atomic uint64_t display;
} TimingSlot;

typedef struct {
    _Atomic unsigned refs;
    uint64_t frames;
    uint64_t pending[TRACE_FIELDS];
    TimingSlot slots[TRACE_SLOTS];
} FrameTrace;

static uint64_t trace_us(void) {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000u;
}

static void trace_release(FrameTrace *t) {
    if (t && atomic_fetch_sub_explicit(&t->refs, 1, memory_order_acq_rel) == 1) free(t);
}

static TimingSlot *trace_frame(FrameTrace *t) {
    if (!t) return NULL;
    TimingSlot *slot = &t->slots[t->frames % TRACE_SLOTS];
    memcpy(slot->row, t->pending, sizeof(t->pending));
    memset(t->pending, 0, sizeof(t->pending));
    slot->row[SEQ] = ++t->frames;
    // A very late callback must never mark a newer frame as displayed.
    atomic_store(&slot->display, ~t->frames);
    return slot;
}

// Relative microseconds in chronological order. Zero means unavailable,
// including an occluded window, a discarded drawable or a pending present.
static uint32_t trace_dump(FrameTrace *t, uint8_t *buf, size_t cap) {
    if (!t || !buf || cap < 4) return 0;
    uint64_t end = trace_us(), start = end > TRACE_WINDOW_US ? end - TRACE_WINDOW_US : 0;
    uint64_t first = t->frames > TRACE_SLOTS ? t->frames - TRACE_SLOTS : 0;
    size_t pos = 0;
    buf[pos++] = '[';
    for (uint64_t i = first; i < t->frames; ++i) {
        TimingSlot *slot = &t->slots[i % TRACE_SLOTS];
        if (slot->row[POLL_US] < start) continue;
        uint64_t displayed = atomic_load(&slot->display);
        if (displayed == ~slot->row[SEQ]) displayed = 0;
        if (cap - pos < 4) return 0;
        if (pos > 1) buf[pos++] = ',';
        buf[pos++] = '[';
        for (unsigned j = 0; j < TRACE_FIELDS; ++j) {
            uint64_t v = j == DISPLAY_US ? displayed : slot->row[j];
            if (j >= INPUT_US && j <= DISPLAY_US) v = v > start && v <= end ? v - start : 0;
            int n = snprintf((char *)buf + pos, cap - pos, "%s%llu", j ? "," : "", (unsigned long long)v);
            if (n <= 0 || (size_t)n + 2 >= cap - pos) return 0;
            pos += (size_t)n;
        }
        buf[pos++] = ']';
    }
    buf[pos++] = ']';
    return (uint32_t)pos;
}
