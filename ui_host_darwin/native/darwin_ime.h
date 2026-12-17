// NSTextInputClient. AppKit makes these queries during key dispatch, before
// Hirsel can process the next batch. Keep the last committed text separate
// from marked text. All NSRanges here are UTF-16, all event offsets UTF-8.
#define IME_CONTEXT_LIMIT (1024u * 1024u)

static id plain_string(id text) {
    if (MSG1(BOOL, text, sel_registerName("isKindOfClass:"), Class, objc_getClass("NSAttributedString")))
        return MSG0(id, text, sel_registerName("string"));
    return text;
}

static void clear_mark(DarwinWinState *st) {
    MSG0(void, st->marked_text, sel_registerName("release"));
    st->marked_text = NULL;
    st->ime_marked = 0;
    st->marked_selection = (NSRange){0, 0};
}

static void clear_ime_context(DarwinWinState *st) {
    MSG0(void, st->ime_text, sel_registerName("release"));
    st->ime_text = NULL;
    st->ime_selection = (NSRange){0, 0};
}

// Count UTF-16 code units in a prefix of validated UTF-8.
static uint64_t utf16_length(const uint8_t *s, uint64_t n) {
    uint64_t units = 0;
    for (uint64_t i = 0; i < n; ++i) {
        if ((s[i] & 0xc0) != 0x80) units += s[i] >= 0xf0 ? 2 : 1;
    }
    return units;
}

void hdarw_set_ime_context(void *win, const uint8_t *text, uint64_t n, uint64_t start, uint64_t end) {
    DarwinWinState *st = win;
    if (!st || st->closed) return;
    void *pool = objc_autoreleasePoolPush();
    clear_ime_context(st);
    // A very large field still receives commits and compositions. Decline
    // synchronous surrounding-text queries instead of retaining a partial copy.
    if (start <= end && end <= n && n <= IME_CONTEXT_LIMIT &&
        (start == n || (text[start] & 0xc0) != 0x80) && (end == n || (text[end] & 0xc0) != 0x80)) {
        st->ime_text = make_nsstring(text, n);
        if (st->ime_text) {
            uint64_t location = utf16_length(text, start);
            uint64_t length = end > start ? utf16_length(text + start, end - start) : 0;
            uint64_t limit = MSG0(uint64_t, st->ime_text, sel_registerName("length"));
            if (location + length <= limit) st->ime_selection = (NSRange){location, length};
            else clear_ime_context(st);
        }
    }
    objc_autoreleasePoolPop(pool);
}

static BOOL scalar_boundary(id text, uint64_t i) {
    uint64_t n = MSG0(uint64_t, text, sel_registerName("length"));
    if (i >= n) return i == n;
    uint16_t unit = MSG1(uint16_t, text, sel_registerName("characterAtIndex:"), uint64_t, i);
    return unit < 0xdc00 || unit > 0xdfff;
}

static uint32_t utf8_offset(id text, uint64_t units) {
    if (!units) return 0;
    id prefix = MSG1(id, text, sel_registerName("substringToIndex:"), uint64_t, units);
    return (uint32_t)MSG1(uint64_t, prefix, sel_registerName("lengthOfBytesUsingEncoding:"), uint64_t, 4);
}

// Map a replacement in the displayed document through the current mark.
// A new composition can replace an existing word (for example accent input).
static BOOL replacement_range(DarwinWinState *st, NSRange proposed, NSRange *out) {
    if (!st->ime_text || proposed.location == NS_NOT_FOUND) return 0;
    uint64_t n = MSG0(uint64_t, st->ime_text, sel_registerName("length"));
    NSRange sel = st->ime_selection;
    uint64_t marked = MSG0(uint64_t, st->marked_text, sel_registerName("length"));
    uint64_t shown = marked ? n - sel.length + marked : n;
    if (proposed.location > shown || proposed.length > shown - proposed.location) return 0;
    uint64_t a = proposed.location, b = a + proposed.length;
    if (marked) {
        uint64_t end = sel.location + marked;
        if (a >= end) a = a - marked + sel.length;
        else if (a > sel.location) a = sel.location;
        if (b >= end) b = b - marked + sel.length;
        else if (b > sel.location) b = sel.location + sel.length;
    }
    if (!scalar_boundary(st->ime_text, a) || !scalar_boundary(st->ime_text, b)) return 0;
    *out = (NSRange){a, b - a};
    return 1;
}

static BOOL ime_push(DarwinWinState *st, uint32_t kind, id text, NSRange selected, NSRange replacement) {
    id data = MSG1(id, text, sel_registerName("dataUsingEncoding:"), uint64_t, 4);
    uint64_t n = MSG0(uint64_t, data, sel_registerName("length"));
    if ((text && !data) || n > PAYLOAD_LIMIT) return 0;
    NSRange range = st->ime_selection;
    BOOL replace = replacement_range(st, replacement, &range);
    if (!push_bytes(st, kind, replace, utf8_offset(text, selected.location),
                    utf8_offset(text, selected.location + selected.length),
                    MSG0(const void *, data, sel_registerName("bytes")), n)) return 0;
    if (replace) {
        uint32_t *record = st->ring + ring_slot(st, st->ring_count - 1) * EV_WORDS;
        record[4] = utf8_offset(st->ime_text, range.location);
        record[5] = utf8_offset(st->ime_text, range.location + range.length);
        st->ime_selection = range;
    }
    return 1;
}

static BOOL commit_text(DarwinWinState *st, id text, NSRange replacement) {
    if (!text || !ime_push(st, EV_IME_COMMIT, text, (NSRange){0, 0}, replacement)) return 0;
    clear_mark(st);
    // Keep consecutive callbacks in the same poll in agreement. The next
    // rendered value remains authoritative (including single-line filtering).
    if (st->ime_text) {
        uint64_t units = MSG0(uint64_t, text, sel_registerName("length"));
        uint64_t n = MSG0(uint64_t, st->ime_text, sel_registerName("length"));
        if (n - st->ime_selection.length + units > IME_CONTEXT_LIMIT) {
            clear_ime_context(st);
            return 1;
        }
        id next = MSG2(id, st->ime_text, sel_registerName("stringByReplacingCharactersInRange:withString:"),
                       NSRange, st->ime_selection, id, text);
        if (MSG1(uint64_t, next, sel_registerName("lengthOfBytesUsingEncoding:"), uint64_t, 4) > IME_CONTEXT_LIMIT) {
            clear_ime_context(st);
            return 1;
        }
        MSG0(id, next, sel_registerName("retain"));
        MSG0(void, st->ime_text, sel_registerName("release"));
        st->ime_text = next;
        st->ime_selection = (NSRange){st->ime_selection.location + units, 0};
    }
    return 1;
}

static void view_insert_text(id self, SEL cmd, id text, NSRange replacement) {
    (void)cmd;
    DarwinWinState *st = for_view(self);
    if (!st) return;
    st->ime_consumed = 1;
    commit_text(st, plain_string(text), replacement);
}

static void view_set_marked_text(id self, SEL cmd, id text, NSRange selected, NSRange replacement) {
    (void)cmd;
    DarwinWinState *st = for_view(self);
    if (!st) return;
    st->ime_consumed = 1;
    text = plain_string(text);
    uint64_t n = MSG0(uint64_t, text, sel_registerName("length"));
    if (selected.location > n || selected.length > n - selected.location ||
        !scalar_boundary(text, selected.location) || !scalar_boundary(text, selected.location + selected.length))
        selected = (NSRange){n, 0};
    if (!ime_push(st, EV_IME_PREEDIT, text, selected, replacement)) return;
    clear_mark(st);
    if (n) {
        st->marked_text = MSG0(id, text, sel_registerName("copy"));
        st->marked_selection = selected;
        st->ime_marked = 1;
    }
}

static void view_unmark_text(id self, SEL cmd) {
    (void)cmd;
    DarwinWinState *st = for_view(self);
    if (!st || !st->ime_marked) return;
    clear_mark(st);
    ime_push(st, EV_IME_PREEDIT, NULL, (NSRange){0, 0}, (NSRange){NS_NOT_FOUND, 0});
}

static NSRange view_selected_range(id self, SEL cmd) {
    (void)cmd;
    DarwinWinState *st = for_view(self);
    if (st && st->ime_marked)
        return (NSRange){st->ime_selection.location + st->marked_selection.location, st->marked_selection.length};
    return st && st->ime_text ? st->ime_selection : (NSRange){NS_NOT_FOUND, 0};
}

static NSRange view_marked_range(id self, SEL cmd) {
    (void)cmd;
    DarwinWinState *st = for_view(self);
    if (!st || !st->ime_marked) return (NSRange){NS_NOT_FOUND, 0};
    return (NSRange){st->ime_selection.location, MSG0(uint64_t, st->marked_text, sel_registerName("length"))};
}

static BOOL view_has_marked_text(id self, SEL cmd) {
    (void)cmd;
    DarwinWinState *st = for_view(self);
    return st && st->ime_marked;
}

static id view_attributed_substring(id self, SEL cmd, NSRange range, NSRange *actual) {
    (void)cmd;
    DarwinWinState *st = for_view(self);
    if (actual) *actual = (NSRange){NS_NOT_FOUND, 0};
    if (!st) return NULL;
    id text = st->ime_text;
    if (st->ime_marked) {
        text = text ? MSG2(id, text, sel_registerName("stringByReplacingCharactersInRange:withString:"),
                           NSRange, st->ime_selection, id, st->marked_text) : st->marked_text;
    }
    uint64_t n = MSG0(uint64_t, text, sel_registerName("length"));
    if (!text || range.location >= n || !range.length) return NULL;
    if (range.length > n - range.location) range.length = n - range.location;
    if (!scalar_boundary(text, range.location)) { --range.location; ++range.length; }
    if (!scalar_boundary(text, range.location + range.length)) ++range.length;
    id part = MSG1(id, text, sel_registerName("substringWithRange:"), NSRange, range);
    if (actual) *actual = range;
    id result = MSG1(id, MSG0(id, (id)objc_getClass("NSAttributedString"), sel_registerName("alloc")),
                     sel_registerName("initWithString:"), id, part);
    return MSG0(id, result, sel_registerName("autorelease"));
}
