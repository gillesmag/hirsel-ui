// The application owns the menu bar, each window owns its menu model.
// Keep only a window id in an item's representedObject. An action can be
// delivered after a menu was replaced or while a tracking loop is suspended.
static id menu_target;
static id default_bar;
static id services_menu;
static id new_standard_bar(id app, id target);
static void end_tracking(DarwinWinState *st);

static uint64_t menu_metadata(id sender) {
    id number = MSG0(id, sender, sel_registerName("representedObject"));
    return MSG0(uint64_t, number, sel_registerName("unsignedLongLongValue"));
}

static BOOL menu_validate(id self, SEL cmd, id sender) {
    (void)self; (void)cmd;
    if (MSG0(SEL, sender, sel_registerName("action")) != sel_registerName("hdarwAction:")) return 1;
    uint64_t meta = menu_metadata(sender);
    DarwinWinState *st = for_id((uint32_t)(meta >> 1));
    return st && !st->sheet && (meta & 1);
}

static void menu_action(id self, SEL cmd, id sender) {
    if (!menu_validate(self, cmd, sender)) return;
    DarwinWinState *st = for_id((uint32_t)(menu_metadata(sender) >> 1));
    uint32_t action = (uint32_t)MSG0(int64_t, sender, sel_registerName("tag"));
    push_event(st, EV_MENU, action, 0, 0, 0);
    if (g_waiting) notify_wake();
}

static void select_menu(DarwinWinState *st) {
    id bar = st && st->custom_menu ? st->custom_menu : default_bar;
    if (!bar || MSG0(id, NSApp, sel_registerName("mainMenu")) == bar) return;
    // new_standard_bar always creates App, File, Edit and Window in order.
    id item = MSG1(id, bar, sel_registerName("itemAtIndex:"), int64_t, 3);
    id windows = MSG0(id, item, sel_registerName("submenu"));
    // AppKit maintains one Services menu for the life of the application.
    // Reparent it when switching bars instead of registering another copy.
    id parent = MSG0(id, services_menu, sel_registerName("supermenu"));
    if (parent) {
        int64_t at = MSG1(int64_t, parent, sel_registerName("indexOfItemWithSubmenu:"), id, services_menu);
        if (at >= 0) {
            id old = MSG1(id, parent, sel_registerName("itemAtIndex:"), int64_t, at);
            MSG1(void, old, sel_registerName("setSubmenu:"), id, NULL);
        }
    }
    id app_item = MSG1(id, bar, sel_registerName("itemAtIndex:"), int64_t, 0);
    id app_menu = MSG0(id, app_item, sel_registerName("submenu"));
    id services = MSG1(id, app_menu, sel_registerName("itemWithTitle:"), id, ns("Services"));
    MSG1(void, services, sel_registerName("setSubmenu:"), id, services_menu);
    MSG1(void, NSApp, sel_registerName("setMainMenu:"), id, bar);
    MSG1(void, NSApp, sel_registerName("setWindowsMenu:"), id, windows);
}

// add_menu_item and add_submenu take C strings. Reject embedded NULs so
// the visible title and shortcut cannot be different from the supplied ones.
static const char *menu_text(WireIn *in, BOOL allow_empty) {
    id str = wire_text(in);
    const char *s = MSG0(const char *, str, sel_registerName("UTF8String"));
    if (!in->ok || !s || (!allow_empty && !s[0]) ||
        strlen(s) != MSG1(uint64_t, str, sel_registerName("lengthOfBytesUsingEncoding:"), uint64_t, 4))
        return NULL;
    return s;
}

static BOOL read_items(WireIn *in, DarwinWinState *st, id menu, uint32_t depth, uint32_t *remaining,
                       MenuKeys *keys, BOOL file) {
    uint32_t n = wire_u32(in);
    if (!in->ok || depth > 16 || n > *remaining) return 0;
    *remaining -= n;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t kind = wire_u32(in);
        if (!in->ok) return 0;
        if (kind == 0) {
            add_menu_separator(menu);
        } else if (kind == 1) {
            uint32_t action = wire_u32(in);
            uint32_t flags = wire_u32(in);
            uint32_t mods = wire_u32(in);
            const char *title = menu_text(in, 0);
            const char *key = menu_text(in, 1);
            if (!title || !key || flags > 3 || mods > 15) return 0;
            if (key[0] && (key[1] || key[0] < ' ' || key[0] > '~' || !(mods & (MOD_META | MOD_CTRL | MOD_ALT)))) return 0;
            uint64_t mask = (mods & MOD_META ? NS_COMMAND : 0) | (mods & MOD_CTRL ? NS_CONTROL : 0)
                          | (mods & MOD_ALT ? NS_OPTION : 0) | (mods & MOD_SHIFT ? NS_SHIFT : 0);
            id item = add_menu_item(menu, title, "hdarwAction:", key, mask, menu_target, action);
            if (keys && key[0] >= 'a' && key[0] <= 'z') {
                unsigned index = key[0] - 'a';
                if (mask == NS_COMMAND) keys->unshifted |= 1u << index;
                if (mask == (NS_COMMAND | NS_SHIFT) && !keys->shifted[index]) keys->shifted[index] = item;
            }
            // A top-level File command may claim Command-W. Keep Close Window
            // available with Shift, including when its replacement is disabled.
            if (file && !keys->close && mask == NS_COMMAND && !strcmp(key, "w")) {
                keys->close = item;
                // new_standard_bar puts Close Window first in File.
                id close = MSG1(id, menu, sel_registerName("itemAtIndex:"), int64_t, 0);
                MSG1(void, close, sel_registerName("setKeyEquivalentModifierMask:"), uint64_t, NS_COMMAND | NS_SHIFT);
            }
            uint64_t meta = ((uint64_t)st->window_id << 1) | (flags & 1);
            id number = MSG1(id, (id)objc_getClass("NSNumber"), sel_registerName("numberWithUnsignedLongLong:"),
                             uint64_t, meta);
            MSG1(void, item, sel_registerName("setRepresentedObject:"), id, number);
            MSG1(void, item, sel_registerName("setEnabled:"), BOOL, flags & 1);
            MSG1(void, item, sel_registerName("setState:"), int64_t, (flags & 2) != 0);
        } else if (kind == 2) {
            const char *title = menu_text(in, 0);
            if (!title || !read_items(in, st, add_submenu(menu, title), depth + 1, remaining, keys, 0)) return 0;
        } else if (kind == 3) {
            // The native item owns its picker. Only choosing a service in
            // that picker performs a share. Never start a service ourselves.
            id text = wire_text(in);
            if (!in->ok || !MSG0(uint64_t, text, sel_registerName("length"))) return 0;
            id picker = MSG1(id, MSG0(id, (id)objc_getClass("NSSharingServicePicker"), sel_registerName("alloc")),
                             sel_registerName("initWithItems:"), id, array_of(text));
            id item = MSG0(id, picker, sel_registerName("standardShareMenuItem"));
            if (item) MSG1(void, menu, sel_registerName("addItem:"), id, item);
            MSG0(void, picker, sel_registerName("release"));
            if (!item) return 0;
        } else return 0;
    }
    return 1;
}

uint32_t hdarw_set_menu(void *win, const uint8_t *wire, uint64_t len) {
    DarwinWinState *st = win;
    if (!st || st->closed || !wire || len > PAYLOAD_LIMIT || !menu_target) return 0;
    void *pool = objc_autoreleasePoolPush();
    WireIn in = {wire, 0, len, 1};
    uint32_t count = wire_u32(&in);
    uint32_t remaining = 1024;
    BOOL ok = in.ok && count <= 64;
    MenuKeys keys = {0};
    id bar = ok && count ? new_standard_bar(NSApp, menu_target) : NULL;
    for (uint32_t i = 0; ok && i < count; ++i) {
        const char *name = menu_text(&in, 0);
        if (!name) { ok = 0; break; }
        static const char *const titles[] = {"App", "File", "Edit", "Window"};
        id menu = NULL;
        for (int j = 0; j < 4; ++j) {
            if (strcmp(name, titles[j])) continue;
            id item = MSG1(id, bar, sel_registerName("itemAtIndex:"), int64_t, j);
            menu = MSG0(id, item, sel_registerName("submenu"));
            add_menu_separator(menu);
            break;
        }
        if (!menu) menu = add_submenu(bar, name);
        ok = read_items(&in, st, menu, 1, &remaining, &keys, !strcmp(name, "File"));
    }
    ok = ok && in.at == in.end;
    if (ok) {
        id old = st->custom_menu;
        st->custom_menu = bar;
        st->menu_keys = keys;
        if (front_window() == st || (old && MSG0(id, NSApp, sel_registerName("mainMenu")) == old))
            select_menu(st);
        MSG0(void, old, sel_registerName("release"));
    } else MSG0(void, bar, sel_registerName("release"));
    objc_autoreleasePoolPop(pool);
    return ok;
}

static id new_item_menu(DarwinWinState *st, const uint8_t *wire, uint64_t len) {
    WireIn in = {wire, 0, len, 1};
    id menu = MSG0(id, (id)objc_getClass("NSMenu"), sel_registerName("new"));
    uint32_t remaining = 1024;
    if (read_items(&in, st, menu, 1, &remaining, NULL, 0) && in.at == in.end) return menu;
    MSG0(void, menu, sel_registerName("release"));
    return NULL;
}

static id app_dock_menu(id self, SEL cmd, id app) {
    (void)self; (void)cmd; (void)app;
    DarwinWinState *st = front_window();
    return st ? st->dock_menu : NULL;
}

static id status_bar(void) {
    return MSG0(id, (id)objc_getClass("NSStatusBar"), sel_registerName("systemStatusBar"));
}

static void remove_status_item(DarwinWinState *st) {
    if (!st->status_item) return;
    MSG1(void, status_bar(), sel_registerName("removeStatusItem:"), id, st->status_item);
    MSG0(void, st->status_item, sel_registerName("release"));
    st->status_item = NULL;
}

uint32_t hdarw_auxiliary_menu(void *win, uint32_t placement, const uint8_t *title, uint64_t n,
                              const uint8_t *wire, uint64_t len) {
    DarwinWinState *st = win;
    if (!st || st->closed || !wire || len > PAYLOAD_LIMIT || n > PAYLOAD_LIMIT || !menu_target) return 0;
    void *pool = objc_autoreleasePoolPush();
    id menu = new_item_menu(st, wire, len);
    BOOL empty = !MSG0(int64_t, menu, sel_registerName("numberOfItems"));
    BOOL ok = 0;
    if (menu && placement == 1) {
        MSG0(void, st->dock_menu, sel_registerName("release"));
        st->dock_menu = empty ? NULL : MSG0(id, menu, sel_registerName("retain"));
        ok = 1;
    } else if (menu && placement == 2 && empty) {
        remove_status_item(st);
        ok = 1;
    } else if (menu && placement == 2 && n && !memchr(title, 0, n)) {
        id label = make_nsstring(title, n);
        if (label && !st->status_item) {
            id item = MSG1(id, status_bar(), sel_registerName("statusItemWithLength:"), CGFloat, -1.0);
            st->status_item = MSG0(id, item, sel_registerName("retain"));
        }
        if (label && st->status_item) {
            id button = MSG0(id, st->status_item, sel_registerName("button"));
            MSG1(void, button, sel_registerName("setTitle:"), id, label);
            MSG1(void, st->status_item, sel_registerName("setMenu:"), id, menu);
            ok = 1;
        }
        MSG0(void, label, sel_registerName("release"));
    }
    MSG0(void, menu, sel_registerName("release"));
    objc_autoreleasePoolPop(pool);
    return ok;
}

uint32_t hdarw_popup_menu(void *win, const uint8_t *wire, uint64_t len, float x, float y) {
    DarwinWinState *st = win;
    if (!st || st->closed || st->popup || st->sheet || !wire || len > PAYLOAD_LIMIT ||
        !__builtin_isfinite(x) || !__builtin_isfinite(y)) return 0;
    void *pool = objc_autoreleasePoolPush();
    id menu = new_item_menu(st, wire, len);
    BOOL ok = MSG0(int64_t, menu, sel_registerName("numberOfItems")) > 0;
    if (ok) {
        st->popup = menu;
        st->popup_at = (CGPoint){ x, y };
    } else MSG0(void, menu, sel_registerName("release"));
    objc_autoreleasePoolPop(pool);
    return ok;
}

static void run_popup(DarwinWinState *st) {
    id menu = st->popup;
    st->popup = NULL;
    ++g_dispatching;
    MSG3(BOOL, menu, sel_registerName("popUpMenuPositioningItem:atLocation:inView:"),
         id, NULL, CGPoint, st->popup_at, id, st->view);
    --g_dispatching;
    MSG0(void, menu, sel_registerName("release"));
    end_tracking(st);
}
