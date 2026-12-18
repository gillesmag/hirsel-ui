// Nonblocking AppKit sheets. A completion block holds only integer ids,
// never a borrowed Hirsel buffer, Objective-C pointer or DarwinWinState.
enum { PANEL_OPEN = 1, PANEL_FOLDER, PANEL_SAVE, PANEL_ALERT };
enum { DIALOG_CANCELLED, DIALOG_FILES, DIALOG_BUTTON, DIALOG_FAILED, DIALOG_PRINT };

static id new_alert(WireIn *in) {
    uint32_t style = wire_u32(in);
    uint32_t cancel = wire_u32(in);
    id title = wire_text(in);
    id message = wire_text(in);
    uint32_t count = wire_u32(in);
    if (!in->ok || style > 2 || !count || count > 16 || (cancel != UINT32_MAX && cancel >= count)) return NULL;
    id alert = MSG0(id, (id)objc_getClass("NSAlert"), sel_registerName("new"));
    MSG1(void, alert, sel_registerName("setAlertStyle:"), int64_t, style);
    MSG1(void, alert, sel_registerName("setMessageText:"), id, title);
    MSG1(void, alert, sel_registerName("setInformativeText:"), id, message);
    for (uint32_t i = 0; i < count; ++i) {
        id label = wire_text(in);
        if (!in->ok || !MSG0(uint64_t, label, sel_registerName("length"))) {
            MSG0(void, alert, sel_registerName("release"));
            return NULL;
        }
        id button = MSG1(id, alert, sel_registerName("addButtonWithTitle:"), id, label);
        if (i == cancel) MSG1(void, button, sel_registerName("setKeyEquivalent:"), id, ns("\033"));
    }
    return alert;
}

static BOOL plain_component(id text) {
    const char *s = MSG0(const char *, text, sel_registerName("UTF8String"));
    return s && s[0] && strlen(s) == MSG1(uint64_t, text, sel_registerName("lengthOfBytesUsingEncoding:"), uint64_t, 4)
        && !strchr(s, '/') && strcmp(s, ".") && strcmp(s, "..");
}

// UTI or concrete MIME type, without wildcards, parameters or paths.
// Reject an unrecognized identifier instead of accidentally offering
// an unrestricted panel when the caller supplied a bad filter.
static id content_type(uint32_t format, id text) {
    const char *s = SEND0(const char *, text, "UTF8String");
    if (!s || !*s || strlen(s) > 256 || strlen(s) != SEND1(uint64_t, text, "lengthOfBytesUsingEncoding:", uint64_t, 4))
        return NULL;
    int slash = 0;
    for (const char *p = s; *p; ++p) {
        if (*p == '/' && p != s && p[1] && !slash) { slash = 1; continue; }
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
            (*p >= '0' && *p <= '9') || strchr(".+-_", *p)) continue;
        return NULL;
    }
    Class uti = objc_getClass("UTType");
    if (format == 1 && !slash) return SEND1(id, uti, "typeWithIdentifier:", id, text);
    if (format == 2 && slash) return SEND1(id, uti, "typeWithMIMEType:", id, text);
    return NULL;
}

static id new_panel(WireIn *in, uint32_t kind) {
    uint32_t multiple = wire_u32(in);
    uint32_t hidden = wire_u32(in);
    id title = wire_text(in);
    id prompt = wire_text(in);
    id directory = wire_text(in);
    id name = wire_text(in);
    uint32_t count = wire_u32(in);
    if (!in->ok || kind < PANEL_OPEN || kind > PANEL_SAVE || count > 256 ||
        (kind == PANEL_SAVE && multiple) || (kind == PANEL_FOLDER && count)) return NULL;
    id dir = NULL;
    if (MSG0(uint64_t, directory, sel_registerName("length"))) {
        dir = file_url(directory);
        if (!dir) return NULL;
    }
    if (MSG0(uint64_t, name, sel_registerName("length")) && (kind != PANEL_SAVE || !plain_component(name)))
        return NULL;
    id types = MSG0(id, (id)objc_getClass("NSMutableArray"), sel_registerName("array"));
    for (uint32_t i = 0; i < count; ++i) {
        id ext = wire_text(in);
        if (!in->ok || !plain_component(ext) || MSG1(BOOL, ext, sel_registerName("hasPrefix:"), id, ns("."))) return NULL;
        id type = MSG1(id, (id)objc_getClass("UTType"), sel_registerName("typeWithFilenameExtension:"), id, ext);
        if (!type) return NULL;
        MSG1(void, types, sel_registerName("addObject:"), id, type);
    }
    // Optional tagged filters follow the original list of extensions.
    if (in->at < in->end) {
        uint32_t extra = wire_u32(in);
        if (!in->ok || kind == PANEL_FOLDER || !extra || extra > 256 - count) return NULL;
        for (uint32_t i = 0; i < extra; ++i) {
            uint32_t format = wire_u32(in);
            id type = content_type(format, wire_text(in));
            if (!in->ok || !type) return NULL;
            SEND1(void, types, "addObject:", id, type);
        }
        count += extra;
    }
    id panel;
    if (kind == PANEL_SAVE) {
        panel = MSG0(id, (id)objc_getClass("NSSavePanel"), sel_registerName("savePanel"));
        if (MSG0(uint64_t, name, sel_registerName("length")))
            MSG1(void, panel, sel_registerName("setNameFieldStringValue:"), id, name);
    } else {
        panel = MSG0(id, (id)objc_getClass("NSOpenPanel"), sel_registerName("openPanel"));
        MSG1(void, panel, sel_registerName("setCanChooseFiles:"), BOOL, kind == PANEL_OPEN);
        MSG1(void, panel, sel_registerName("setCanChooseDirectories:"), BOOL, kind == PANEL_FOLDER);
        MSG1(void, panel, sel_registerName("setAllowsMultipleSelection:"), BOOL, multiple != 0);
    }
    if (count) MSG1(void, panel, sel_registerName("setAllowedContentTypes:"), id, types);
    if (dir) MSG1(void, panel, sel_registerName("setDirectoryURL:"), id, dir);
    if (MSG0(uint64_t, title, sel_registerName("length"))) {
        MSG1(void, panel, sel_registerName("setTitle:"), id, title);
        // Attached sheets can omit the title bar. Keep the caller's
        // instructions visible in the panel itself as well.
        MSG1(void, panel, sel_registerName("setMessage:"), id, title);
    }
    if (MSG0(uint64_t, prompt, sel_registerName("length"))) MSG1(void, panel, sel_registerName("setPrompt:"), id, prompt);
    MSG1(void, panel, sel_registerName("setCanCreateDirectories:"), BOOL, 1);
    MSG1(void, panel, sel_registerName("setShowsHiddenFiles:"), BOOL, hidden != 0);
    return MSG0(id, panel, sel_registerName("retain"));
}

static void dialog_finished(uint32_t window_id, uint32_t request, uint64_t generation,
                            uint32_t kind, int64_t response) {
    DarwinWinState *st = for_id(window_id);
    if (!st || !st->sheet || st->sheet_id != request || st->sheet_generation != generation) return;
    id sheet = st->sheet;
    st->sheet = NULL;
    if (kind == PANEL_ALERT && response >= 1000 && response < 1016) {
        push_event(st, EV_DIALOG, request, DIALOG_BUTTON, (uint32_t)(response - 1000), 0);
    } else if (kind != PANEL_ALERT && response == 1) {
        id urls;
        if (kind == PANEL_SAVE) {
            id url = MSG0(id, sheet, sel_registerName("URL"));
            urls = url ? array_of(url) : NULL;
        } else {
            urls = MSG0(id, sheet, sel_registerName("URLs"));
        }
        id data = encode_paths(urls, 1);
        Selection *selection = data ? calloc(1, sizeof(*selection)) : NULL;
        if (!selection || !push_bytes(st, EV_DIALOG, request, DIALOG_FILES, 0,
                                  MSG0(const void *, data, sel_registerName("bytes")),
                                  MSG0(uint64_t, data, sel_registerName("length")))) {
            end_panel_access(urls);
            free(selection);
            push_event(st, EV_DIALOG, request, DIALOG_FAILED, 0, 0);
        } else {
            selection->window_id = st->window_id;
            selection->request = request;
            selection->writable = kind == PANEL_SAVE;
            selection->folder = kind == PANEL_FOLDER;
            selection->urls = MSG0(id, urls, sel_registerName("copy"));
            st->queued[ring_slot(st, st->ring_count - 1)].selection = selection;
        }
    } else {
        push_event(st, EV_DIALOG, request, response == 0 ? DIALOG_CANCELLED : DIALOG_FAILED, 0, 0);
    }
    MSG0(void, sheet, sel_registerName("release"));
    if (g_waiting) notify_wake();
}

static BOOL sheet_available(DarwinWinState *st, uint32_t request) {
    if (!st || st->closed || st->sheet || st->sheet_parent || SEND0(id, st->window, "attachedSheet")) return 0;
    // A later poll must never contain two responses (and, potentially,
    // two different user-selected files) under the same request id.
    uint32_t completed = 0;
    for (uint32_t i = 0; i < st->ring_count; ++i) {
        const uint32_t *record = st->ring + ring_slot(st, i) * EV_WORDS;
        if (record[0] == EV_DIALOG && (record[1] == request || ++completed >= 32)) return 0;
    }
    return 1;
}

// A custom sheet is another host-owned NSWindow. Never capture either
// DarwinWinState in the escaping block. Destruction may precede completion.
static void finish_hirsel_sheet(uint32_t parent_id, uint32_t child_id, uint64_t generation, int64_t result) {
    DarwinWinState *parent = for_id(parent_id);
    if (!parent || parent->sheet_child != child_id || parent->sheet_generation != generation) return;
    DarwinWinState *child = for_id(child_id);
    if (child && child->sheet_parent == parent_id) child->sheet_parent = 0;
    id panel = parent->sheet;
    parent->sheet_child = 0;
    parent->sheet = NULL;
    parent->ending_sheet = 0;
    if (result >= 1000 && result - 1000 <= UINT32_MAX)
        push_event(parent, EV_DIALOG, parent->sheet_id, DIALOG_BUTTON, (uint32_t)(result - 1000), 0);
    else
        push_event(parent, EV_DIALOG, parent->sheet_id, DIALOG_CANCELLED, 0, 0);
    SEND0(void, panel, "release");
    if (g_waiting) notify_wake();
}

uint32_t hdarw_begin_sheet(void *win, void *target, uint32_t request) {
    DarwinWinState *parent = win, *child = target;
    if (!parent || !child || parent == child || child->closed || child->sheet || child->sheet_parent) return 0;
    void *pool = objc_autoreleasePoolPush();
    if (!sheet_available(parent, request) || SEND0(BOOL, child->window, "isVisible") ||
        SEND0(id, child->window, "attachedSheet") || SEND0(id, child->window, "sheetParent") ||
        SEND0(id, child->window, "parentWindow")) {
        objc_autoreleasePoolPop(pool);
        return 0;
    }
    uint32_t parent_id = parent->window_id, child_id = child->window_id;
    uint64_t generation = ++parent->sheet_generation;
    parent->sheet_id = request;
    parent->sheet = SEND0(id, child->window, "retain");
    parent->sheet_child = child_id;
    child->sheet_parent = parent_id;
    void (^done)(int64_t) = ^(int64_t result) { finish_hirsel_sheet(parent_id, child_id, generation, result); };
    SEND2(void, parent->window, "beginSheet:completionHandler:", id, child->window, id, (id)done);
    objc_autoreleasePoolPop(pool);
    return 1;
}

static uint32_t end_hirsel_sheet(DarwinWinState *parent, int64_t response) {
    if (!parent->sheet_child || parent->ending_sheet) return 0;
    void *pool = objc_autoreleasePoolPush();
    parent->ending_sheet = 1;
    SEND2(void, parent->window, "endSheet:returnCode:", id, parent->sheet, int64_t, response);
    objc_autoreleasePoolPop(pool);
    return 1;
}

uint32_t hdarw_end_sheet(void *win, void *target, uint32_t button) {
    DarwinWinState *parent = win, *child = target;
    if (!parent || !child || parent->sheet_child != child->window_id || parent->sheet != child->window) return 0;
    return end_hirsel_sheet(parent, 1000LL + button);
}

uint32_t hdarw_begin_dialog(void *win, uint32_t request, const uint8_t *options, uint64_t len) {
    DarwinWinState *st = win;
    if (!options || len > PAYLOAD_LIMIT) return 0;
    void *pool = objc_autoreleasePoolPush();
    if (!sheet_available(st, request)) { objc_autoreleasePoolPop(pool); return 0; }
    WireIn in = {options, 0, len, 1};
    uint32_t kind = wire_u32(&in);
    id sheet = kind == PANEL_ALERT ? new_alert(&in) : new_panel(&in, kind);
    if (!sheet || !in.ok || in.at != in.end) {
        MSG0(void, sheet, sel_registerName("release"));
        objc_autoreleasePoolPop(pool);
        return 0;
    }
    st->sheet = sheet;
    st->sheet_id = request;
    uint64_t generation = ++st->sheet_generation;
    uint32_t window_id = st->window_id;
    void (^done)(int64_t) = ^(int64_t response) { dialog_finished(window_id, request, generation, kind, response); };
    MSG2(void, sheet, sel_registerName("beginSheetModalForWindow:completionHandler:"), id, st->window, id, (id)done);
    objc_autoreleasePoolPop(pool);
    return 1;
}

uint32_t hdarw_cancel_dialog(void *win) {
    DarwinWinState *st = win;
    if (!st || !st->sheet) return 0;
    if (st->sheet_child) return end_hirsel_sheet(st, 0);
    void *pool = objc_autoreleasePoolPush();
    if (instance_of(st->sheet, "NSPrintOperation")) {
        id panel = SEND0(id, st->window, "attachedSheet");
        if (!panel) { objc_autoreleasePoolPop(pool); return 0; }
        SEND2(void, st->window, "endSheet:returnCode:", id, panel, int64_t, 0);
    } else if (MSG1(BOOL, st->sheet, sel_registerName("isKindOfClass:"), Class, objc_getClass("NSAlert"))) {
        id panel = MSG0(id, st->sheet, sel_registerName("window"));
        MSG2(void, st->window, sel_registerName("endSheet:returnCode:"), id, panel, int64_t, 0);
    } else {
        MSG1(void, st->sheet, sel_registerName("cancel:"), id, NULL);
    }
    objc_autoreleasePoolPop(pool);
    return 1;
}
