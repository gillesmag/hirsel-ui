// The document archive runs on the Any lane. It cannot borrow a window
// pointer, touch AppKit, or turn a caller-supplied path into a file handle.
// Publish a file panel's immutable URLs only while its result is in the
// current poll batch. Retain the array under the lock, do all I/O outside.
#include <stdatomic.h>

typedef struct Selection {
    struct Selection *next;
    uint32_t window_id, request, writable;
    id urls;
} Selection;

static atomic_flag selection_lock = ATOMIC_FLAG_INIT;
static Selection *selections;

static void lock_selections(void) {
    while (atomic_flag_test_and_set_explicit(&selection_lock, memory_order_acquire)) {}
}

static void unlock_selections(void) {
    atomic_flag_clear_explicit(&selection_lock, memory_order_release);
}

static void publish_selection(Selection *s) {
    if (!s) return;
    lock_selections();
    s->next = selections;
    selections = s;
    unlock_selections();
}

static void free_selection(Selection *s) {
    if (!s) return;
    lock_selections();
    Selection **at = &selections;
    while (*at && *at != s) at = &(*at)->next;
    if (*at) *at = s->next;
    unlock_selections();
    MSG0(void, s->urls, sel_registerName("release"));
    free(s);
}

// Private archive-to-archive operation. A document retains its own URL
// and can outlive both the originating batch and its DarwinWindow.
void *hdarw_copy_selected_url(uint32_t window_id, uint32_t request, uint32_t index, uint32_t *writable) {
    id urls = NULL;
    lock_selections();
    for (Selection *s = selections; s; s = s->next) {
        if (s->window_id != window_id || s->request != request) continue;
        urls = MSG0(id, s->urls, sel_registerName("retain"));
        *writable = s->writable;
        break;
    }
    unlock_selections();
    id result = NULL;
    if (index < MSG0(uint64_t, urls, sel_registerName("count"))) {
        id url = MSG1(id, urls, sel_registerName("objectAtIndex:"), uint64_t, index);
        if (MSG0(BOOL, url, sel_registerName("isFileURL")))
            result = MSG0(id, url, sel_registerName("retain"));
    }
    MSG0(void, urls, sel_registerName("release"));
    return result;
}
