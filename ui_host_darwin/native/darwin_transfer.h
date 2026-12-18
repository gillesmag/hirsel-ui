// NSPasteboard is shared by copy/paste and dragging. The formats are the
// bits in host.ClipboardFormats. Only read data in response to a request
// or a completed drop. In particular, draggingEntered: only checks types.
enum {
    PB_TEXT = 1, PB_HTML = 2, PB_RTF = 4, PB_PNG = 8, PB_FILES = 16, PB_URL = 32,
};

static id pb_type(uint32_t format) {
    switch (format) {
        case PB_TEXT: return ns("public.utf8-plain-text");
        case PB_HTML: return ns("public.html");
        case PB_RTF: return ns("public.rtf");
        case PB_PNG: return ns("public.png");
        case PB_FILES: return ns("public.file-url");
        case PB_URL: return ns("public.url");
        default: return NULL;
    }
}

static id pasteboard(void) {
    return MSG0(id, (id)objc_getClass("NSPasteboard"), sel_registerName("generalPasteboard"));
}

static uint32_t pb_formats(id board) {
    id types = MSG0(id, board, sel_registerName("types"));
    uint32_t flags = 0;
    for (uint32_t bit = 1; bit <= PB_URL; bit <<= 1)
        if (MSG1(BOOL, types, sel_registerName("containsObject:"), id, pb_type(bit))) flags |= bit;
    if (MSG1(BOOL, types, sel_registerName("containsObject:"), id, ns("public.tiff"))) flags |= PB_PNG;
    return flags;
}

static id file_url(id path) {
    if (!MSG1(BOOL, path, sel_registerName("hasPrefix:"), id, ns("/"))) return NULL;
    const char *s = MSG0(const char *, path, sel_registerName("UTF8String"));
    if (!s || strlen(s) != MSG1(uint64_t, path, sel_registerName("lengthOfBytesUsingEncoding:"), uint64_t, 4))
        return NULL;
    return MSG1(id, (id)objc_getClass("NSURL"), sel_registerName("fileURLWithPath:"), id, path);
}

// NSURL pasteboard objects preserve multi-selection, percent escapes and
// newlines. Never split paths on whitespace or parse "file://" by hand.
static id encode_paths(id urls, BOOL require_all) {
    uint64_t n = MSG0(uint64_t, urls, sel_registerName("count"));
    if (!n || n > 65536) return NULL;
    WireOut o = { .ok = 1 };
    out_u32(&o, 0);
    uint32_t count = 0;
    for (uint64_t i = 0; i < n && o.ok; ++i) {
        id url = array_at(urls, i);
        if (!MSG0(BOOL, url, sel_registerName("isFileURL"))) continue;
        id path = MSG0(id, url, sel_registerName("path"));
        if (!path) continue;
        out_nsstring(&o, path);
        ++count;
    }
    id data = NULL;
    // Panel selection indexes are the indexes in this array. Never publish
    // a filtered list alongside a handle to the unfiltered original.
    if (o.ok && count && (!require_all || count == n)) {
        memcpy(o.p, &count, sizeof(count)); // little-endian Darwin
        data = data_of(o.p, o.len);
    }
    free(o.p);
    return data;
}

static id pb_data(id board, uint32_t format) {
    id type = pb_type(format);
    if (!type) return NULL;
    if (format == PB_FILES) {
        id urls = MSG2(id, board, sel_registerName("readObjectsForClasses:options:"),
                       id, array_of(objc_getClass("NSURL")), id, NULL);
        return encode_paths(urls, 0);
    }
    if (format == PB_TEXT || format == PB_URL) {
        id text = MSG1(id, board, sel_registerName("stringForType:"), id, type);
        return MSG1(id, text, sel_registerName("dataUsingEncoding:"), uint64_t, 4);
    }
    id data = MSG1(id, board, sel_registerName("dataForType:"), id, type);
    if (!data && format == PB_PNG) {
        // Many Mac applications put only a TIFF on the pasteboard.
        id tiff = MSG1(id, board, sel_registerName("dataForType:"), id, ns("public.tiff"));
        if (!tiff || MSG0(uint64_t, tiff, sel_registerName("length")) > PAYLOAD_LIMIT) return NULL;
        id rep = MSG1(id, (id)objc_getClass("NSBitmapImageRep"), sel_registerName("imageRepWithData:"), id, tiff);
        // A small compressed TIFF can expand to an enormous bitmap. Bound
        // the size of the image we hand to AppKit's PNG encoder as well.
        uint64_t width = MSG0(uint64_t, rep, sel_registerName("pixelsWide"));
        uint64_t height = MSG0(uint64_t, rep, sel_registerName("pixelsHigh"));
        if (!width || !height || width > PAYLOAD_LIMIT / height) return NULL;
        id props = MSG0(id, (id)objc_getClass("NSDictionary"), sel_registerName("dictionary"));
        data = MSG2(id, rep, sel_registerName("representationUsingType:properties:"), uint64_t, 4, id, props);
    }
    return data;
}

uint32_t hdarw_clipboard_formats(void *win) {
    (void)win;
    void *pool = objc_autoreleasePoolPush();
    uint32_t flags = pb_formats(pasteboard());
    objc_autoreleasePoolPop(pool);
    return flags;
}

uint64_t hdarw_clipboard_change_count(void *win) {
    (void)win;
    void *pool = objc_autoreleasePoolPush();
    uint64_t count = MSG0(uint64_t, pasteboard(), sel_registerName("changeCount"));
    objc_autoreleasePoolPop(pool);
    return count;
}

// NSPasteboard has a version counter, with no change notification. Share
// one sample among interested windows and cap only their idle wait. No
// background timer or automatic content reads, even while the app is hidden.
static uint64_t next_clipboard_sample;

void hdarw_watch_clipboard(void *win, uint32_t enabled) {
    DarwinWinState *st = win;
    if (!st || st->closed || st->watch_clipboard == !!enabled) return;
    st->watch_clipboard = enabled != 0;
    if (enabled) st->clipboard_count = hdarw_clipboard_change_count(win);
}

static uint32_t sample_clipboard(uint32_t timeout_ms) {
    DarwinWinState *first = g_windows;
    while (first && (first->closed || !first->watch_clipboard)) first = first->next;
    if (!first) return timeout_ms;
    uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    if (now >= next_clipboard_sample) {
        next_clipboard_sample = now + 250000000;
        uint64_t count = hdarw_clipboard_change_count(first);
        for (DarwinWinState *st = first; st; st = st->next) {
            if (st->closed || !st->watch_clipboard || st->clipboard_count == count) continue;
            st->clipboard_count = count;
            push_event(st, EV_CLIPBOARD_CHANGED, (uint32_t)count, (uint32_t)(count >> 32), 0, 0);
        }
    }
    uint32_t ms = (uint32_t)((next_clipboard_sample - now + 999999) / 1000000);
    return timeout_ms < ms ? timeout_ms : ms;
}

void hdarw_clipboard_clear(void *win) {
    (void)win;
    void *pool = objc_autoreleasePoolPush();
    MSG0(int64_t, pasteboard(), sel_registerName("clearContents"));
    objc_autoreleasePoolPop(pool);
}

// One short-lived immutable snapshot per reader. No second pasteboard read
// after allocation, even if a different process replaces it in between.
// 0 = unavailable, otherwise one plus the exact byte count (including 0).
uint32_t hdarw_clipboard_prepare(void *win, uint32_t format) {
    DarwinWinState *st = win;
    if (!st) return 0;
    void *pool = objc_autoreleasePoolPush();
    MSG0(void, st->clipboard_data, sel_registerName("release"));
    id data = pb_data(pasteboard(), format);
    uint64_t n = MSG0(uint64_t, data, sel_registerName("length"));
    st->clipboard_data = n <= PAYLOAD_LIMIT ? MSG0(id, data, sel_registerName("retain")) : NULL;
    objc_autoreleasePoolPop(pool);
    return st->clipboard_data ? (uint32_t)n + 1u : 0;
}

uint32_t hdarw_clipboard_take(void *win, uint8_t *out, uint64_t cap) {
    DarwinWinState *st = win;
    if (!st || !st->clipboard_data) return 0;
    void *pool = objc_autoreleasePoolPush();
    uint64_t n = MSG0(uint64_t, st->clipboard_data, sel_registerName("length"));
    if (n <= cap) {
        if (n) memcpy(out, MSG0(const void *, st->clipboard_data, sel_registerName("bytes")), n);
        MSG0(void, st->clipboard_data, sel_registerName("release"));
        st->clipboard_data = NULL;
    }
    objc_autoreleasePoolPop(pool);
    return (uint32_t)n;
}

uint32_t hdarw_clipboard_get(void *win, uint8_t *out, uint64_t cap) {
    if (!hdarw_clipboard_prepare(win, PB_TEXT)) return 0;
    return hdarw_clipboard_take(win, out, cap);
}

static id pb_items(uint32_t format, const uint8_t *bytes, uint64_t n, const uint8_t *plain, uint64_t plain_len) {
    if (n > PAYLOAD_LIMIT || plain_len > PAYLOAD_LIMIT) return NULL;
    if (format == PB_FILES) {
        WireIn w = {bytes, 0, n, 1};
        uint32_t count = wire_u32(&w);
        if (!count || count > 65536) return NULL;
        id urls = MSG0(id, (id)objc_getClass("NSMutableArray"), sel_registerName("array"));
        for (uint32_t i = 0; i < count; ++i) {
            id url = file_url(wire_text(&w));
            if (!w.ok || !url) return NULL;
            MSG1(void, urls, sel_registerName("addObject:"), id, url);
        }
        return w.at == n ? urls : NULL;
    }
    id type = pb_type(format);
    if (!type) return NULL;
    id item = MSG0(id, MSG0(id, (id)objc_getClass("NSPasteboardItem"), sel_registerName("new")), sel_registerName("autorelease"));
    if (format == PB_TEXT || format == PB_URL) {
        id text = make_nsstring(bytes, n);
        if (format == PB_URL && text) {
            id url = MSG1(id, (id)objc_getClass("NSURL"), sel_registerName("URLWithString:"), id, text);
            if (!MSG0(id, url, sel_registerName("scheme")) ||
                !MSG0(uint64_t, MSG0(id, url, sel_registerName("resourceSpecifier")), sel_registerName("length"))) {
                MSG0(void, text, sel_registerName("release"));
                return NULL;
            }
        }
        BOOL ok = text && MSG2(BOOL, item, sel_registerName("setString:forType:"), id, text, id, type);
        MSG0(void, text, sel_registerName("release"));
        if (!ok) return NULL;
    } else {
        // Require the signature and the full leading IHDR. The host
        // transfers the bytes without decoding or modifying PNG images.
        if (format == PB_PNG && (n < 33 || memcmp(bytes, "\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16))) return NULL;
        if (!n || !MSG2(BOOL, item, sel_registerName("setData:forType:"), id, data_of(bytes, n), id, type)) return NULL;
    }
    if (format == PB_HTML || format == PB_RTF || format == PB_URL) {
        id text = make_nsstring(plain, plain_len);
        BOOL ok = text && MSG2(BOOL, item, sel_registerName("setString:forType:"), id, text, id, pb_type(PB_TEXT));
        MSG0(void, text, sel_registerName("release"));
        if (!ok) return NULL;
    }
    return array_of(item);
}

uint32_t hdarw_clipboard_write(void *win, uint32_t format, const uint8_t *data, uint64_t n,
                               const uint8_t *plain, uint64_t plain_len) {
    (void)win;
    void *pool = objc_autoreleasePoolPush();
    id items = pb_items(format, data, n, plain, plain_len);
    BOOL ok = 0;
    if (items) {
        // Validate and build every representation before changing the board.
        id board = pasteboard();
        MSG0(int64_t, board, sel_registerName("clearContents"));
        ok = MSG1(BOOL, board, sel_registerName("writeObjects:"), id, items);
    }
    objc_autoreleasePoolPop(pool);
    return ok;
}

int32_t hdarw_clipboard_set(void *win, const uint8_t *utf8, uint64_t n) {
    return hdarw_clipboard_write(win, PB_TEXT, utf8, n, NULL, 0) ? 0 : -1;
}

void hdarw_set_drop_types(void *win, uint32_t formats) {
    DarwinWinState *st = win;
    if (!st || st->closed) return;
    void *pool = objc_autoreleasePoolPush();
    st->drop_types = formats & (PB_TEXT | PB_URL | PB_FILES);
    MSG0(void, st->view, sel_registerName("unregisterDraggedTypes"));
    if (st->drop_types) {
        id types = MSG0(id, (id)objc_getClass("NSMutableArray"), sel_registerName("array"));
        for (uint32_t bit = 1; bit <= PB_URL; bit <<= 1)
            if (st->drop_types & bit) MSG1(void, types, sel_registerName("addObject:"), id, pb_type(bit));
        MSG1(void, st->view, sel_registerName("registerForDraggedTypes:"), id, types);
    }
    objc_autoreleasePoolPop(pool);
}

// Offer a copy only, even when both ends of a drag belong to this app.
static uint64_t source_mask(id self, SEL cmd, id session, int64_t context) {
    (void)cmd; (void)session; (void)context;
    return for_view(self) ? 1u : 0u;
}

static void source_finished(id self, SEL cmd, id session, CGPoint screen, uint64_t operation) {
    (void)cmd; (void)screen;
    DarwinWinState *st = for_view(self);
    if (!st || !session || session != st->drag_session) return;
    st->drag_session = NULL;
    MSG0(void, session, sel_registerName("release"));
    push_event(st, EV_DRAG_FINISHED, (operation & 1u) != 0, 0, 0, 0);
    if (g_waiting) notify_wake();
}

uint32_t hdarw_begin_drag(void *win, uint32_t format, const uint8_t *bytes, uint64_t n) {
    DarwinWinState *st = win;
    if (!st || st->closed || st->sheet || st->popup || st->drag_session || st->pending_drag ||
        !(st->buttons_down & 1u) || !st->last_down_event || !st->drag_event || !n || n > PAYLOAD_LIMIT ||
        (format != PB_FILES && format != PB_URL && format != PB_TEXT)) return 0;
    void *pool = objc_autoreleasePoolPush();
    BOOL ok = 0;
    // Buttons may have been released while Hirsel processed the previous
    // batch. A stale event must never be able to start a new drag.
    if (!(MSG0(uint64_t, (id)objc_getClass("NSEvent"), sel_registerName("pressedMouseButtons")) & 1u)) goto done;
    CGPoint down = MSG0(CGPoint, st->last_down_event, sel_registerName("locationInWindow"));
    CGPoint loc = MSG0(CGPoint, st->drag_event, sel_registerName("locationInWindow"));
    double dx = loc.x - down.x, dy = loc.y - down.y;
    if (dx * dx + dy * dy < 16) goto done;
    if (format == PB_FILES) {
        WireIn in = {bytes, 0, n, 1};
        if (wire_u32(&in) > 256 || !in.ok) goto done;
    }
    id writers = pb_items(format, bytes, n, bytes, n);
    uint64_t count = MSG0(uint64_t, writers, sel_registerName("count"));
    if (!count) goto done;
    id symbol = ns(format == PB_FILES ? "doc.fill" : format == PB_URL ? "link" : "doc.text.fill");
    id icon = MSG2(id, (id)objc_getClass("NSImage"), sel_registerName("imageWithSystemSymbolName:accessibilityDescription:"),
                   id, symbol, id, NULL);
    if (!icon) goto done;
    id items = MSG0(id, (id)objc_getClass("NSMutableArray"), sel_registerName("array"));
    CGPoint p = content_point(st, loc);
    for (uint64_t i = 0; i < count; ++i) {
        id alloc = MSG0(id, (id)objc_getClass("NSDraggingItem"), sel_registerName("alloc"));
        id item = MSG1(id, alloc, sel_registerName("initWithPasteboardWriter:"), id, array_at(writers, i));
        if (!item) goto done;
        CGRect frame = {{p.x - 16, p.y - 16}, {32, 32}};
        MSG2(void, item, sel_registerName("setDraggingFrame:contents:"), CGRect, frame, id, icon);
        MSG1(void, items, sel_registerName("addObject:"), id, item);
        MSG0(void, item, sel_registerName("release"));
    }
    id session = MSG3(id, st->view, sel_registerName("beginDraggingSessionWithItems:event:source:"),
                      id, items, id, st->drag_event, id, st->view);
    if (session) {
        st->drag_session = MSG0(id, session, sel_registerName("retain"));
        // AppKit now owns the release. Cancel the in-app drag without
        // clicking a control, even if the user later cancels with Escape.
        st->buttons_down &= ~1u;
        clear_drag_event(st);
        pointer_left(st);
        ok = 1;
    }
done:
    objc_autoreleasePoolPop(pool);
    return ok;
}

static uint32_t drag_format(DarwinWinState *st, id info) {
    if (!st || !st->drop_types || st->sheet) return 0;
    uint64_t mask = MSG0(uint64_t, info, sel_registerName("draggingSourceOperationMask"));
    if (!(mask & 1u)) return 0; // copy only, never ask the source to delete
    id board = MSG0(id, info, sel_registerName("draggingPasteboard"));
    uint32_t formats = st->drop_types & pb_formats(board);
    return formats & PB_FILES ? PB_FILES : formats & PB_URL ? PB_URL : formats & PB_TEXT;
}

static uint64_t drag_updated(id self, SEL cmd, id info) {
    (void)cmd;
    DarwinWinState *st = for_view(self);
    uint32_t format = drag_format(st, info);
    if (!format) return 0;
    CGPoint p = content_point(st, MSG0(CGPoint, info, sel_registerName("draggingLocation")));
    push_event(st, EV_DRAG, f32_bits(p.x), f32_bits(p.y), format, 0);
    return 1;
}

static void drag_exited(id self, SEL cmd, id info) {
    (void)cmd; (void)info;
    push_event(for_view(self), EV_DRAG, 0, 0, 0, 0);
}

static BOOL perform_drop(id self, SEL cmd, id info) {
    DarwinWinState *st = for_view(self);
    uint32_t format = drag_format(st, info);
    if (!format) return 0;
    CGPoint p = content_point(st, MSG0(CGPoint, info, sel_registerName("draggingLocation")));
    id data = pb_data(MSG0(id, info, sel_registerName("draggingPasteboard")), format);
    if (data && push_bytes(st, EV_DROP, f32_bits(p.x), f32_bits(p.y), format,
                           MSG0(const void *, data, sel_registerName("bytes")),
                           MSG0(uint64_t, data, sel_registerName("length")))) return 1;
    drag_exited(self, cmd, info);
    return 0;
}

// Services operate on the selected text through a pasteboard chosen by
// AppKit. A service never gets the surrounding text or an inactive field.
static id service_requestor(id self, SEL cmd, id send, id receive) {
    (void)cmd;
    DarwinWinState *st = for_view(self);
    if (!st || !st->ime_active || !st->ime_text || st->ime_marked || st->sheet || (!send && !receive))
        return NULL;
    id type = pb_type(PB_TEXT);
    if (send && (!st->ime_selection.length ||
                 !MSG1(BOOL, send, sel_registerName("isEqualToString:"), id, type))) return NULL;
    if (receive && !MSG1(BOOL, receive, sel_registerName("isEqualToString:"), id, type)) return NULL;
    return self;
}

static BOOL write_service_selection(id self, SEL cmd, id board, id types) {
    id type = pb_type(PB_TEXT);
    if (!service_requestor(self, cmd, type, NULL) ||
        !MSG1(BOOL, types, sel_registerName("containsObject:"), id, type)) return 0;
    DarwinWinState *st = for_view(self);
    id text = MSG1(id, st->ime_text, sel_registerName("substringWithRange:"), NSRange, st->ime_selection);
    MSG0(int64_t, board, sel_registerName("clearContents"));
    return MSG2(BOOL, board, sel_registerName("setString:forType:"), id, text, id, type);
}

static BOOL read_service_selection(id self, SEL cmd, id board) {
    id type = pb_type(PB_TEXT);
    if (!service_requestor(self, cmd, NULL, type)) return 0;
    DarwinWinState *st = for_view(self);
    id text = MSG1(id, board, sel_registerName("stringForType:"), id, type);
    if (!commit_text(st, text, st->ime_selection)) return 0;
    if (g_waiting) notify_wake();
    return 1;
}

static void add_transfer_methods(Class cls) {
    void *services = objc_getProtocol("NSServicesMenuRequestor");
    if (services) class_addProtocol(cls, services);
    void *destination = objc_getProtocol("NSDraggingDestination");
    if (destination) class_addProtocol(cls, destination);
    void *source = objc_getProtocol("NSDraggingSource");
    if (source) class_addProtocol(cls, source);
    class_addMethod(cls, sel_registerName("draggingSession:sourceOperationMaskForDraggingContext:"),
                    (IMP)source_mask, "Q@:@q");
    class_addMethod(cls, sel_registerName("draggingSession:endedAtPoint:operation:"),
                    (IMP)source_finished, "v@:@{CGPoint=dd}Q");
    class_addMethod(cls, sel_registerName("validRequestorForSendType:returnType:"), (IMP)service_requestor, "@@:@@");
    class_addMethod(cls, sel_registerName("writeSelectionToPasteboard:types:"), (IMP)write_service_selection, "B@:@@");
    class_addMethod(cls, sel_registerName("readSelectionFromPasteboard:"), (IMP)read_service_selection, "B@:@");
    class_addMethod(cls, sel_registerName("draggingEntered:"), (IMP)drag_updated, "Q@:@");
    class_addMethod(cls, sel_registerName("draggingUpdated:"), (IMP)drag_updated, "Q@:@");
    class_addMethod(cls, sel_registerName("draggingExited:"), (IMP)drag_exited, "v@:@");
    class_addMethod(cls, sel_registerName("performDragOperation:"), (IMP)perform_drop, "B@:@");
}

// Launch Services can open documents or deliver a custom scheme before
// hdarw_open has finished. Preserve the file group and each link, without
// opening, evaluating or automatically following any of them.
static void app_open_urls(id self, SEL cmd, id app, id urls) {
    (void)self; (void)cmd; (void)app;
    id files = encode_paths(urls, 0);
    if (files) app_payload(EV_OPEN, PB_FILES, MSG0(const void *, files, sel_registerName("bytes")),
                           MSG0(uint64_t, files, sel_registerName("length")));
    uint64_t n = MSG0(uint64_t, urls, sel_registerName("count"));
    for (uint64_t i = 0; i < n; ++i) {
        id url = array_at(urls, i);
        if (MSG0(BOOL, url, sel_registerName("isFileURL"))) continue;
        if (plugin_open_url(url)) continue;
        id str = MSG0(id, url, sel_registerName("absoluteString"));
        id data = MSG1(id, str, sel_registerName("dataUsingEncoding:"), uint64_t, 4);
        if (data) app_payload(EV_OPEN, PB_URL, MSG0(const void *, data, sel_registerName("bytes")),
                              MSG0(uint64_t, data, sel_registerName("length")));
    }
    if (g_waiting) notify_wake();
}
// CSSearchableItemActionType and CSSearchableItemActivityIdentifier are
// string constants. The window host need not link CoreSpotlight. Only
// activities with the optional service's prefix become SpotlightItem.
static BOOL app_continue_activity(id self, SEL cmd, id app, id activity, id restore) {
    (void)self; (void)cmd; (void)app; (void)restore;
    id type = SEND0(id, activity, "activityType");
    if (!SEND1(BOOL, type, "isEqualToString:", id, ns("com.apple.corespotlightitem"))) return 0;
    id info = SEND0(id, activity, "userInfo");
    id item = SEND1(id, info, "objectForKey:", id, ns("kCSSearchableItemActivityIdentifier"));
    if (!instance_of(item, "NSString")) return 0;
    static const char prefix[] = "hirsel.ui.v1.";
    id data = SEND1(id, item, "dataUsingEncoding:", uint64_t, 4);
    const uint8_t *bytes = SEND0(const uint8_t *, data, "bytes");
    uint64_t len = SEND0(uint64_t, data, "length"), n = sizeof(prefix) - 1;
    if (!bytes || len <= n || len > n + 255 || memcmp(bytes, prefix, n) || memchr(bytes, 0, len)) return 0;
    app_payload(EV_OPEN, 64, bytes + n, len - n);
    if (g_waiting) notify_wake();
    return 1;
}
