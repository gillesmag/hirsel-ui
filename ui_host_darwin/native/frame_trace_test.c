// Deterministic tests for the flight recorder, independent of AppKit and VSync.
#include <assert.h>
#include "frame_trace.h"

int main(void) {
    FrameTrace *t = calloc(1, sizeof(*t));
    atomic_init(&t->refs, 1);
    uint8_t bytes[262144];
    assert(trace_dump(t, bytes, sizeof(bytes), 1) == 2);
    uint64_t base = 10000000;
    assert(!trace_input_pending(NULL, base, 20000));
    assert(!trace_input_pending(t, base, 20000));
    t->pending[INPUT_COUNT] = 1;
    t->pending[POLL_US] = base;
    trace_detail(t, 1, base);
    trace_detail(t, 3, base + 5);
    trace_detail(t, 1, base + 61005);
    trace_detail(t, 0, base + 61009);
    TimingSlot *s = trace_frame(t);
    assert(s->row[ROUTING_US] == 9 && s->row[RECONCILE_US] == 61000);
    assert(s->row[LONGEST_KIND] == 3 && s->row[LONGEST_START_US] == base + 5);
    assert(s->row[LONGEST_DURATION_US] == 61000);
    trace_detect(t, 1, base, base + 50000);
    trace_detect(t, 1, 0, base + 50001);
    assert(!atomic_load(&t->hitch));
    s->row[COMMIT_US] = base + 62000;
    assert(trace_input_pending(t, base + 62001, 20000));
    assert(!trace_input_pending(t, base + 82000, 20000));
    trace_detect(t, 1, base, s->row[COMMIT_US]);
    trace_freeze(t);
    assert(t->frozen_seq == 1 && t->frozen[0][TRIGGER] == 1);
    assert(trace_publish(&s->command[2], 1, base + 63000));
    assert(t->frozen[0][PRESENT_RESULT] == 1);
    assert(trace_publish(&s->callback, 1, base + 70100));
    assert(trace_publish(&s->display, 1, base + 70000));
    assert(!trace_input_pending(t, base + 70100, 20000));
    for (unsigned i = 1; i <= TRACE_SLOTS; i++) {
        t->pending[POLL_US] = base + 70000 + 10000 * i;
        trace_frame(t);
    }
    assert(!trace_publish(&s->display, 1, base + 80000));
    assert(!trace_publish(&s->callback, 1, base + 80100));
    assert(!trace_publish(&s->command[2], 1, base + 64000));
    assert(trace_dump(t, bytes, sizeof(bytes), 1) > 2);
    assert(t->frozen_count == 1 && t->frozen[0][DISPLAY_US] == base + 70000);
    assert(t->frozen[0][GPU_END_US] == base + 63000);
    assert(t->frozen[0][PRESENT_RESULT] == 2 && t->frozen[0][PRESENT_CALLBACK_US] == base + 70100);
    assert(trace_dump(t, bytes, 10, 1) == 0);
    uint64_t seq = t->frames;
    uint64_t start = s->row[POLL_US];
    s->row[COMMIT_US] = start + 100;
    trace_publish(&s->display, seq, start + 50001);
    trace_detect(t, seq, start, start + 50001);
    trace_detect(t, seq-1, start, start + 55000);
    trace_freeze(t);
    assert(t->frozen_seq == seq && t->frozen_count == TRACE_SLOTS);
    assert(t->frozen[TRACE_SLOTS-1][TRIGGER] == 2);
    assert(trace_dump(t, bytes, sizeof(bytes), 1) > 2);
    assert(trace_dump(t, bytes, sizeof(bytes), 0) == 2);
    t->pending[POLL_US] = trace_us();
    s = trace_frame(t);
    trace_commit(t, s, 0);
    assert(s->row[IN_FLIGHT] == 1 && trace_dump(t, bytes, sizeof(bytes), 0) > 2);
    assert(t->frozen_seq == seq);
    assert(!trace_input_pending(t, s->row[COMMIT_US]+1, 20000));
    t->pending[INPUT_COUNT] = 1;
    s = trace_frame(t);
    trace_commit(t, s, 0);
    uint64_t at = s->row[COMMIT_US]+10;
    assert(trace_publish(&s->callback, s->row[SEQ], at));
    assert(trace_input_pending(t, at, 20000));
    assert(trace_publish(&s->display, s->row[SEQ], 0));
    assert(!trace_input_pending(t, at, 20000));
    trace_resolve(s, s->row);
    assert(!s->row[DISPLAY_US] && s->row[PRESENT_RESULT] == 3 && s->row[PRESENT_CALLBACK_US] == at);
    trace_release(t);
    return 0;
}
