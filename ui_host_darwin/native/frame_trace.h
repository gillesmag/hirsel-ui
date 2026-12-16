// Optional, per-window flight recorder. Only sequence-tagged atomic values
// cross threads. No event payload, device identity, text or pixels enter the log.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdatomic.h>

#define TRACE_SLOTS 640u
#define TRACE_WINDOW_US 5000000ull
#define TRACE_HITCH_US 50000ull
enum TraceField {
    // v1 prefix
    SEQ, INPUT_COUNT, INPUT_MASK, INPUT_US, POLL_US, DISPATCH_US, UPDATE_US,
    LAYOUT_US, PAINT_US, DRAWABLE_US, COMMIT_US, DISPLAY_US,
    LAYOUT_NODES, PAINT_NODES, REUSED_NODES,
    // v2
    SCHEDULED_US, GPU_START_US, GPU_END_US, KERNEL_START_US, KERNEL_END_US,
    IN_FLIGHT, ACQUIRE_START_US, REFRESH_US, NOMINAL_US,
    ROUTING_US, ACTIONS_US, RECONCILE_US, HOST_US,
    LONGEST_START_US, LONGEST_DURATION_US, LONGEST_KIND, TRIGGER,
    // v3. Effective mode at submit, including synchronized resize overrides.
    PRESENTATION_MODE,
    // v4. Transaction scheduling is distinct from presentation. A zero
    // presentedTime on a delivered callback differs from a pending callback.
    TRANSACTION_READY_US, PRESENT_CALLBACK_US, PRESENT_RESULT, TRACE_FIELDS
};

typedef struct {
    uint64_t row[TRACE_FIELDS];
    _Atomic uint64_t display, callback;
    _Atomic uint64_t command[5];
} TimingSlot;

typedef struct {
    _Atomic unsigned refs, in_flight;
    _Atomic uint64_t hitch;
    uint64_t frames;
    uint64_t pending[TRACE_FIELDS];
    uint64_t detail_start;
    unsigned detail_kind, capturing;
    TimingSlot slots[TRACE_SLOTS];
    uint64_t frozen[TRACE_SLOTS][TRACE_FIELDS];
    uint64_t frozen_seq, frozen_count;
} FrameTrace;

static uint64_t trace_us(void) {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000u;
}

static void trace_release(FrameTrace *t) {
    if (t && atomic_fetch_sub_explicit(&t->refs, 1, memory_order_acq_rel) == 1) free(t);
}

// A callback may run after the slot has been recycled or the window closed.
static int trace_publish(_Atomic uint64_t *field, uint64_t seq, uint64_t value) {
    uint64_t pending = ~seq;
    return atomic_compare_exchange_strong(field, &pending, value);
}

static uint64_t trace_value(_Atomic uint64_t *field, uint64_t seq) {
    uint64_t value = atomic_load(field);
    return value == ~seq ? 0 : value;
}

static void trace_resolve(TimingSlot *slot, uint64_t *row) {
    uint64_t display = atomic_load(&slot->display);
    int pending = display == ~row[SEQ];
    row[DISPLAY_US] = pending ? 0 : display;
    row[PRESENT_CALLBACK_US] = pending ? 0 : trace_value(&slot->callback, row[SEQ]);
    row[PRESENT_RESULT] = !row[COMMIT_US] ? 0 : pending ? 1 : display ? 2 : 3;
    for (unsigned i = 0; i < 5; ++i)
        row[SCHEDULED_US+i] = trace_value(&slot->command[i], row[SEQ]);
}

// Only defer animation-only work. The next input always gets its own
// frame, and an occluded window cannot suppress animation indefinitely.
static int trace_input_pending(FrameTrace *t, uint64_t now, uint32_t limit_us) {
    if (!t || !t->frames) return 0;
    TimingSlot *s = &t->slots[(t->frames - 1) % TRACE_SLOTS];
    uint64_t commit = s->row[COMMIT_US];
    return s->row[INPUT_COUNT] && commit && now >= commit && now - commit < limit_us
        && atomic_load(&s->display) == ~s->row[SEQ];
}

static uint64_t trace_start(const uint64_t *row) {
    return row[INPUT_US] ? row[INPUT_US] : row[POLL_US];
}

// The callbacks only publish an ID. The UI thread takes the copy before it
// can overwrite any history. A late presentation cannot replace a newer hitch.
static void trace_detect(FrameTrace *t, uint64_t seq, uint64_t start, uint64_t end) {
    if (!start || end <= start + TRACE_HITCH_US) return;
    uint64_t last = atomic_load(&t->hitch);
    while (last < seq && !atomic_compare_exchange_weak(&t->hitch, &last, seq)) {}
}

static void trace_freeze(FrameTrace *t) {
    uint64_t seq = atomic_load(&t->hitch);
    if (seq <= t->frozen_seq || seq > t->frames || t->frames - seq >= TRACE_SLOTS) return;
    uint64_t first = t->frames > TRACE_SLOTS ? t->frames - TRACE_SLOTS : 0;
    t->frozen_count = 0;
    t->frozen_seq = seq;
    for (uint64_t i = first; i < seq; ++i) {
        TimingSlot *slot = &t->slots[i % TRACE_SLOTS];
        uint64_t *row = t->frozen[t->frozen_count++];
        memcpy(row, slot->row, sizeof(slot->row));
        trace_resolve(slot, row);
    }
    uint64_t *last = t->frozen[t->frozen_count-1];
    // 1 = already slow on the CPU, 2 = crossed the threshold by display.
    last[TRIGGER] = !last[COMMIT_US] || last[COMMIT_US] > trace_start(last) + TRACE_HITCH_US ? 1 : 2;
}

static TimingSlot *trace_frame(FrameTrace *t) {
    if (!t) return NULL;
    trace_freeze(t);
    TimingSlot *slot = &t->slots[t->frames % TRACE_SLOTS];
    // A CPU hitch can be frozen before Metal is done. Collect its late
    // timestamps before the ring wraps, even if nobody ever exports it.
    uint64_t old = slot->row[SEQ];
    if (old <= t->frozen_seq && t->frozen_seq - old < t->frozen_count)
        trace_resolve(slot, t->frozen[t->frozen_count - 1 - (t->frozen_seq - old)]);
    memcpy(slot->row, t->pending, sizeof(t->pending));
    memset(t->pending, 0, sizeof(t->pending));
    slot->row[SEQ] = ++t->frames;
    atomic_store(&slot->display, ~t->frames);
    atomic_store(&slot->callback, ~t->frames);
    for (unsigned i = 0; i < 5; ++i) atomic_store(&slot->command[i], ~t->frames);
    return slot;
}

static void trace_commit(FrameTrace *t, TimingSlot *slot, uint64_t start) {
    if (!slot) return;
    slot->row[IN_FLIGHT] = atomic_fetch_add(&t->in_flight, 1) + 1;
    slot->row[COMMIT_US] = trace_us();
    trace_detect(t, slot->row[SEQ], start, slot->row[COMMIT_US]);
}

// Each transition closes the preceding span. Sums may be discontiguous,
// so only the longest single span carries a timestamp in the exported trace.
static void trace_detail(FrameTrace *t, unsigned kind, uint64_t now) {
    uint64_t *row = t->pending;
    if (t->detail_kind) {
        uint64_t elapsed = now - t->detail_start;
        row[ROUTING_US + t->detail_kind - 1] += elapsed;
        if (elapsed > row[LONGEST_DURATION_US]) {
            row[LONGEST_START_US] = t->detail_start;
            row[LONGEST_DURATION_US] = elapsed;
            row[LONGEST_KIND] = t->detail_kind;
        }
    }
    t->detail_kind = kind <= 4 ? kind : 0;
    t->detail_start = now;
}

static int trace_stamp(unsigned j) {
    return (j >= INPUT_US && j <= DISPLAY_US) || (j >= SCHEDULED_US && j <= KERNEL_END_US)
        || j == ACQUIRE_START_US || j == LONGEST_START_US
        || j == TRANSACTION_READY_US || j == PRESENT_CALLBACK_US;
}

// Zero means unavailable, including an occluded window or a pending present.
// Frozen time is anchored to the hitch, independent of when it is saved.
static uint32_t trace_dump(FrameTrace *t, uint8_t *buf, size_t cap, int frozen) {
    if (!t || !buf || cap < 4) return 0;
    t->capturing = 1;
    trace_freeze(t);
    uint64_t end = trace_us();
    uint64_t first = t->frames > TRACE_SLOTS ? t->frames - TRACE_SLOTS : 0;
    uint64_t count = t->frames - first;
    if (frozen) {
        count = t->frozen_count;
        for (uint64_t i = 0; i < count; ++i) {
            uint64_t *row = t->frozen[i];
            TimingSlot *slot = &t->slots[(row[SEQ]-1) % TRACE_SLOTS];
            if (slot->row[SEQ] == row[SEQ]) trace_resolve(slot, row);
        }
        if (count) {
            uint64_t *last = t->frozen[count-1];
            end = last[POLL_US];
            for (unsigned j = 0; j < TRACE_FIELDS; ++j)
                if (trace_stamp(j) && last[j] > end) end = last[j];
        }
    }
    uint64_t start = end > TRACE_WINDOW_US ? end - TRACE_WINDOW_US : 0;
    size_t pos = 0;
    buf[pos++] = '[';
    for (uint64_t i = 0; i < count; ++i) {
        TimingSlot *slot = &t->slots[(first+i) % TRACE_SLOTS];
        uint64_t *row = frozen ? t->frozen[i] : slot->row;
        if (row[POLL_US] <= start && !row[TRIGGER]) continue;
        if (!frozen) trace_resolve(slot, row);
        if (cap - pos < 4) return 0;
        if (pos > 1) buf[pos++] = ',';
        buf[pos++] = '[';
        for (unsigned j = 0; j < TRACE_FIELDS; ++j) {
            uint64_t v = row[j];
            if (trace_stamp(j)) v = v > start && v <= end ? v - start : 0;
            int n = snprintf((char *)buf + pos, cap - pos, "%s%llu", j ? "," : "", (unsigned long long)v);
            if (n <= 0 || (size_t)n + 2 >= cap - pos) return 0;
            pos += (size_t)n;
        }
        buf[pos++] = ']';
    }
    buf[pos++] = ']';
    return (uint32_t)pos;
}
