// Initial-thread window management, display metrics and AppKit preferences.
// NSWindow frames use bottom-left screen coordinates. All Hirsel desktop
// coordinates use the upper left of screens[0] and grow to the right/down.
static id workspace(void) {
    return MSG0(id, (id)objc_getClass("NSWorkspace"), sel_registerName("sharedWorkspace"));
}

static id screen_list(void) {
    return MSG0(id, (id)objc_getClass("NSScreen"), sel_registerName("screens"));
}

static double primary_top(void) {
    id primary = MSG0(id, screen_list(), sel_registerName("firstObject"));
    CGRect frame = MSG0(CGRect, primary, sel_registerName("frame"));
    return frame.origin.y + frame.size.height;
}

static uint32_t screen_id(id screen) {
    id desc = MSG0(id, screen, sel_registerName("deviceDescription"));
    id code = MSG1(id, desc, sel_registerName("objectForKey:"), id, ns("NSScreenNumber"));
    return MSG0(uint32_t, code, sel_registerName("unsignedIntValue"));
}

static void store_frame(uint32_t *dst, CGRect frame, double top) {
    dst[0] = f32_bits(frame.origin.x);
    dst[1] = f32_bits(top - frame.origin.y - frame.size.height);
    dst[2] = f32_bits(frame.size.width);
    dst[3] = f32_bits(frame.size.height);
}

uint32_t hdarw_screens(void *win, uint32_t *words, uint64_t cap) {
    (void)win;
    void *pool = objc_autoreleasePoolPush();
    id screens = screen_list();
    uint64_t n = MSG0(uint64_t, screens, sel_registerName("count"));
    double top = primary_top();
    if (n <= cap / 11) {
        for (uint64_t i = 0; i < n; ++i) {
            id screen = array_at(screens, i);
            uint32_t *dst = words + 11*i;
            dst[0] = screen_id(screen);
            store_frame(dst + 1, MSG0(CGRect, screen, sel_registerName("frame")), top);
            store_frame(dst + 5, MSG0(CGRect, screen, sel_registerName("visibleFrame")), top);
            dst[9] = f32_bits(MSG0(CGFloat, screen, sel_registerName("backingScaleFactor")));
            dst[10] = (uint32_t)MSG0(int64_t, screen, sel_registerName("maximumFramesPerSecond"));
        }
    }
    objc_autoreleasePoolPop(pool);
    return (uint32_t)n;
}

uint32_t hdarw_window_info(void *win, uint32_t *words, uint64_t cap) {
    DarwinWinState *st = win;
    if (!st || st->closed || cap < 9) return 0;
    void *pool = objc_autoreleasePoolPush();
    id w = st->window;
    uint64_t style = MSG0(uint64_t, w, sel_registerName("styleMask"));
    store_frame(words, MSG0(CGRect, w, sel_registerName("frame")), primary_top());
    CGRect content = MSG0(CGRect, st->view, sel_registerName("bounds"));
    words[4] = f32_bits(content.size.width);
    words[5] = f32_bits(content.size.height);
    words[6] = f32_bits(MSG0(CGFloat, w, sel_registerName("backingScaleFactor")));
    words[7] = screen_id(MSG0(id, w, sel_registerName("screen")));
    words[8] = (MSG0(BOOL, w, sel_registerName("isKeyWindow")) ? 1u : 0u)
             | (MSG0(BOOL, w, sel_registerName("isVisible")) ? 2u : 0u)
             | (MSG0(BOOL, w, sel_registerName("isMiniaturized")) ? 4u : 0u)
             | ((MSG0(uint64_t, w, sel_registerName("occlusionState")) & 2) ? 0u : 8u)
             | (style & 8u ? 16u : 0u)
             | (MSG0(int64_t, w, sel_registerName("level")) > 0 ? 32u : 0u)
             | (MSG0(BOOL, w, sel_registerName("isDocumentEdited")) ? 64u : 0u)
             | (style & NS_STYLE_FULLSCREEN ? 128u : 0u)
             | (!(style & NS_STYLE_FULLSCREEN) && MSG0(BOOL, w, sel_registerName("isZoomed")) ? 256u : 0u);
    objc_autoreleasePoolPop(pool);
    return 1;
}

// These commands carry either two coordinates or a boolean. Bad dimensions
// must never be passed to AppKit (which can raise an Objective-C exception).
uint32_t hdarw_configure(void *win, uint32_t action, float x, float y) {
    DarwinWinState *st = win;
    if (!st || st->closed || !__builtin_isfinite(x) || !__builtin_isfinite(y)) return 0;
    void *pool = objc_autoreleasePoolPush();
    id w = st->window;
    uint64_t style = MSG0(uint64_t, w, sel_registerName("styleMask"));
    BOOL ok = 1, changed = 0;
    switch (action) {
        case 1: { // content size
            CGSize min = MSG0(CGSize, w, sel_registerName("contentMinSize"));
            CGSize max = MSG0(CGSize, w, sel_registerName("contentMaxSize"));
            if (x < 1 || y < 1 || x < min.width || y < min.height || x > max.width || y > max.height ||
                x * st->scale > MAX_SURFACE || y * st->scale > MAX_SURFACE || (style & NS_STYLE_FULLSCREEN)) {
                ok = 0;
                break;
            }
            if (x == st->width && y == st->height) break;
            CGSize size = {x, y};
            MSG1(void, w, sel_registerName("setContentSize:"), CGSize, size);
            note_geometry(st);
            break;
        }
        case 2: { // frame top left
            if ((style & NS_STYLE_FULLSCREEN) || x < INT32_MIN || x >= 2147483648.0f ||
                y < INT32_MIN || y >= 2147483648.0f) { ok = 0; break; }
            CGPoint top_left = {x, primary_top() - y};
            CGRect current = MSG0(CGRect, w, sel_registerName("frame"));
            if (current.origin.x == x && current.origin.y + current.size.height == top_left.y) break;
            MSG1(void, w, sel_registerName("setFrameTopLeftPoint:"), CGPoint, top_left);
            break;
        }
        case 3: { // maximum content size, zero lifts the limit on that axis
            CGSize min = MSG0(CGSize, w, sel_registerName("contentMinSize"));
            if ((x && x < min.width) || (y && y < min.height)) { ok = 0; break; }
            CGSize size = {x ? x : __FLT_MAX__, y ? y : __FLT_MAX__};
            MSG1(void, w, sel_registerName("setContentMaxSize:"), CGSize, size);
            break;
        }
        case 4:
            if (style & NS_STYLE_FULLSCREEN) { ok = 0; break; }
            MSG0(void, w, sel_registerName("center"));
            break;
        case 5:
            if (!!(style & 8u) == !!x) break;
            if (style & NS_STYLE_FULLSCREEN) { ok = 0; break; }
            MSG1(void, w, sel_registerName("setStyleMask:"), uint64_t, x ? style | 8ull : style & ~8ull);
            if (st->ime_active && !st->sheet)
                MSG1(BOOL, w, sel_registerName("makeFirstResponder:"), id, st->view);
            emit_window_state(st);
            changed = 1;
            break;
        case 6:
            if (MSG0(int64_t, w, sel_registerName("level")) == (x ? 3 : 0)) break;
            MSG1(void, w, sel_registerName("setLevel:"), int64_t, x ? 3 : 0);
            changed = 1;
            break;
        case 7:
            changed = !!x != !!MSG0(BOOL, w, sel_registerName("isVisible"));
            if (x) {
                if (MSG0(BOOL, w, sel_registerName("isMiniaturized")))
                    MSG1(void, w, sel_registerName("deminiaturize:"), id, NULL);
                MSG1(void, w, sel_registerName("orderFront:"), id, NULL);
            } else MSG1(void, w, sel_registerName("orderOut:"), id, NULL);
            break;
        case 8:
            MSG1(void, w, sel_registerName("deminiaturize:"), id, NULL);
            break;
        case 9:
            if (!!x == !!MSG0(BOOL, w, sel_registerName("isDocumentEdited"))) break;
            MSG1(void, w, sel_registerName("setDocumentEdited:"), BOOL, x != 0);
            changed = 1;
            break;
        case 10:
            st->prevent_close = x != 0;
            break;
        case 11:
            if (x < 0 || x > 1) { ok = 0; break; }
            if (x == MSG0(CGFloat, w, sel_registerName("alphaValue"))) break;
            MSG1(void, w, sel_registerName("setAlphaValue:"), CGFloat, (CGFloat)x);
            changed = 1;
            break;
        case 12: st->trackpad_gestures = x != 0; break;
        case 13: st->watch_keyboard = x != 0; break;
        default: ok = 0;
    }
    // Position, geometry and miniaturization already arrive via NSWindow.
    // Reapplying an unchanged property in a handler must not start a loop.
    if (changed) push_event(st, EV_WINDOW_CHANGED, 0, 0, 0, 0);
    objc_autoreleasePoolPop(pool);
    return ok;
}

static uint32_t color_byte(double value) {
    return value > 1 ? 255u : value > 0 ? (uint32_t)(value * 255 + 0.5) : 0;
}

// A settings snapshot is always available, even before the first focus event.
uint32_t hdarw_settings(void *win, uint32_t *words, uint64_t cap, uint8_t *locale, uint64_t len) {
    DarwinWinState *st = win;
    if (!st || st->closed || cap < 2) return 0;
    void *pool = objc_autoreleasePoolPush();
    id appearance = MSG0(id, st->view, sel_registerName("effectiveAppearance"));
    id names = MSG1(id, (id)objc_getClass("NSMutableArray"), sel_registerName("arrayWithObject:"),
                    id, ns("NSAppearanceNameAqua"));
    id dark = ns("NSAppearanceNameDarkAqua");
    MSG1(void, names, sel_registerName("addObject:"), id, dark);
    id best = MSG1(id, appearance, sel_registerName("bestMatchFromAppearancesWithNames:"), id, names);
    id ws = workspace();
    words[0] = (MSG1(BOOL, best, sel_registerName("isEqualToString:"), id, dark) ? 1u : 0u)
             | (MSG0(BOOL, ws, sel_registerName("accessibilityDisplayShouldIncreaseContrast")) ? 2u : 0u)
             | (MSG0(BOOL, ws, sel_registerName("accessibilityDisplayShouldReduceMotion")) ? 4u : 0u)
             | (MSG0(BOOL, ws, sel_registerName("accessibilityDisplayShouldReduceTransparency")) ? 8u : 0u)
             | (MSG0(BOOL, ws, sel_registerName("accessibilityDisplayShouldDifferentiateWithoutColor")) ? 16u : 0u)
             | (MSG0(BOOL, ws, sel_registerName("isVoiceOverEnabled")) ? 32u : 0u)
             | (MSG0(BOOL, NSApp, sel_registerName("isActive")) ? 64u : 0u)
             | (MSG0(BOOL, NSApp, sel_registerName("isHidden")) ? 128u : 0u);
    // Resolve the dynamic color under this window's appearance, even if a
    // different window is key or AppKit isn't currently drawing a view.
    void (^resolve)(void) = ^{
        id accent = MSG0(id, (id)objc_getClass("NSColor"), sel_registerName("controlAccentColor"));
        id srgb = MSG0(id, (id)objc_getClass("NSColorSpace"), sel_registerName("sRGBColorSpace"));
        id color = MSG1(id, accent, sel_registerName("colorUsingColorSpace:"), id, srgb);
        words[1] = color_byte(MSG0(CGFloat, color, sel_registerName("redComponent"))) << 16
                 | color_byte(MSG0(CGFloat, color, sel_registerName("greenComponent"))) << 8
                 | color_byte(MSG0(CGFloat, color, sel_registerName("blueComponent")));
    };
    MSG1(void, appearance, sel_registerName("performAsCurrentDrawingAppearance:"), id, (id)resolve);
    id current = MSG0(id, (id)objc_getClass("NSLocale"), sel_registerName("currentLocale"));
    id identifier = MSG0(id, current, sel_registerName("localeIdentifier"));
    const char *s = MSG0(const char *, identifier, sel_registerName("UTF8String"));
    size_t n = s ? strlen(s) : 0;
    if (n && n <= len) memcpy(locale, s, n);
    objc_autoreleasePoolPop(pool);
    return (uint32_t)n;
}

static void window_changed(id self, SEL cmd, id note) {
    (void)cmd; (void)note;
    DarwinWinState *st = for_view(self);
    if (!st) return;
    note_geometry(st);
    request_full_frame_rate(st);
    push_event(st, EV_WINDOW_CHANGED, 0, 0, 0, 0);
    if (g_waiting) notify_wake();
}

static void settings_changed(id self, SEL cmd, id note) {
    (void)cmd; (void)note;
    // The locale notification can originate on a background thread. Only
    // touch AppKit, the window registry and the event rings on the main one.
    if (!MSG0(BOOL, (id)objc_getClass("NSThread"), sel_registerName("isMainThread"))) {
        MSG3(void, self, sel_registerName("performSelectorOnMainThread:withObject:waitUntilDone:"),
             SEL, sel_registerName("hdarwOnSettings:"), id, NULL, BOOL, 0);
        return;
    }
    for (DarwinWinState *st = g_windows; st; st = st->next)
        push_event(st, EV_SETTINGS, 0, 0, 0, 0);
    if (g_waiting) notify_wake();
}

static void appearance_changed(id self, SEL cmd, id path, id object, id change, void *context) {
    (void)path; (void)object; (void)change; (void)context;
    settings_changed(self, cmd, NULL);
}

static void app_changed(id self, SEL cmd, id note) {
    (void)self; (void)cmd; (void)note;
    BOOL active = MSG0(BOOL, NSApp, sel_registerName("isActive"));
    BOOL hidden = MSG0(BOOL, NSApp, sel_registerName("isHidden"));
    for (DarwinWinState *st = g_windows; st; st = st->next)
        push_event(st, EV_APP_STATE, active, hidden, 0, 0);
    if (g_waiting) notify_wake();
}

static BOOL app_reopen(id self, SEL cmd, id app, BOOL visible) {
    (void)self; (void)cmd; (void)app;
    DarwinWinState *st = front_window();
    if (!st) return 1;
    if (!visible) hdarw_window_activate(st);
    push_event(st, EV_APP_STATE, 0, 0, 1, 0);
    if (g_waiting) notify_wake();
    return 0;
}

static void observe(id center, id target, const char *selector, const char *name, id object) {
    MSG4(void, center, sel_registerName("addObserver:selector:name:object:"),
         id, target, SEL, sel_registerName(selector), id, ns(name), id, object);
}

static void observe_desktop(id app, id target) {
    id center = MSG0(id, (id)objc_getClass("NSNotificationCenter"), sel_registerName("defaultCenter"));
    observe(center, target, "hdarwOnAppState:", "NSApplicationDidBecomeActiveNotification", app);
    observe(center, target, "hdarwOnAppState:", "NSApplicationDidResignActiveNotification", app);
    observe(center, target, "hdarwOnAppState:", "NSApplicationDidHideNotification", app);
    observe(center, target, "hdarwOnAppState:", "NSApplicationDidUnhideNotification", app);
    observe(center, target, "hdarwOnSettings:", "NSApplicationDidChangeScreenParametersNotification", app);
    observe(center, target, "hdarwOnSettings:", "NSSystemColorsDidChangeNotification", NULL);
    observe(center, target, "hdarwOnSettings:", "NSTextInputContextKeyboardSelectionDidChangeNotification", NULL);
    observe(center, target, "hdarwOnSettings:", "kCFLocaleCurrentLocaleDidChangeNotification", NULL);
    observe(center, target, "hdarwOnSettings:", "kCFTimeZoneSystemTimeZoneDidChangeNotification", NULL);
    observe(MSG0(id, workspace(), sel_registerName("notificationCenter")), target, "hdarwOnSettings:",
            "NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification", NULL);
    // The delegate and the application both live until process exit.
    MSG4(void, app, sel_registerName("addObserver:forKeyPath:options:context:"),
         id, target, id, ns("effectiveAppearance"), uint64_t, 0, void *, NULL);
}

// Opening a web link and asking Finder to reveal a local path are distinct
// operations. Never send a file URL or an arbitrary app scheme to openURL:.
static id external_link(id text) {
    id url = MSG2(id, (id)objc_getClass("NSURL"), sel_registerName("URLWithString:encodingInvalidCharacters:"),
                  id, text, BOOL, 0);
    id scheme = MSG0(id, MSG0(id, url, sel_registerName("scheme")), sel_registerName("lowercaseString"));
    if (web_url(url, 1)) return url;
    if (MSG1(BOOL, scheme, sel_registerName("isEqualToString:"), id, ns("mailto")))
        return MSG0(uint64_t, MSG0(id, url, sel_registerName("resourceSpecifier")), sel_registerName("length")) ? url : NULL;
    return NULL;
}

// Custom schemes are an explicit app-bundle policy. The ordinary web
// helper never consults it, including when a link comes from a document.
static id external_app_link(id text) {
    id bundle = SEND0(id, objc_getClass("NSBundle"), "mainBundle");
    id path = SEND0(id, bundle, "bundlePath");
    if (!SEND1(BOOL, SEND0(id, path, "pathExtension"), "isEqualToString:", id, ns("app"))) return NULL;
    id allowed = SEND1(id, SEND0(id, bundle, "infoDictionary"), "objectForKey:", id, ns("HirselExternalURLSchemes"));
    if (!instance_of(allowed, "NSArray")) return NULL;
    id url = SEND2(id, objc_getClass("NSURL"), "URLWithString:encodingInvalidCharacters:", id, text, BOOL, 0);
    id scheme = SEND0(id, SEND0(id, url, "scheme"), "lowercaseString");
    if (!scheme || !SEND1(BOOL, allowed, "containsObject:", id, scheme) ||
        SEND0(BOOL, url, "isFileURL") || SEND0(id, url, "user") || SEND0(id, url, "password") ||
        !SEND0(uint64_t, SEND0(id, url, "resourceSpecifier"), "length")) return NULL;
    const char *blocked[] = {"file", "http", "https", "mailto", "javascript", "data", "about", "blob"};
    for (size_t i = 0; i < sizeof(blocked) / sizeof(*blocked); ++i)
        if (SEND1(BOOL, scheme, "isEqualToString:", id, ns(blocked[i]))) return NULL;
    id lower = SEND0(id, text, "lowercaseString");
    if (SEND1(BOOL, lower, "containsString:", id, ns("%00")) ||
        SEND1(BOOL, lower, "containsString:", id, ns("%0d")) ||
        SEND1(BOOL, lower, "containsString:", id, ns("%0a"))) return NULL;
    return url;
}

uint32_t hdarw_workspace_action(void *win, uint32_t action, const uint8_t *utf8, uint64_t len) {
    DarwinWinState *st = win;
    BOOL custom = action == 6 || action == 7;
    if (!st || st->closed || len > (custom ? 8192u : PAYLOAD_LIMIT) ||
        (len && (!utf8 || memchr(utf8, 0, len)))) return 0;
    void *pool = objc_autoreleasePoolPush();
    id text = make_nsstring(utf8, len);
    BOOL ok = 0;
    if (text && (action == 1 || action == 2 || custom)) {
        id url = custom ? external_app_link(text) : external_link(text);
        if (url && (action == 1 || action == 6))
            ok = MSG1(id, workspace(), sel_registerName("URLForApplicationToOpenURL:"), id, url) != NULL;
        else if (url)
            ok = MSG1(BOOL, workspace(), sel_registerName("openURL:"), id, url);
    } else if (text && action == 3) {
        id file = file_url(text);
        if (file) {
            MSG1(void, workspace(), sel_registerName("activateFileViewerSelectingURLs:"), id, array_of(file));
            ok = 1;
        }
    } else if (text && action == 4) {
        id file = len ? file_url(text) : NULL;
        if (!len || file) {
            MSG1(void, st->window, sel_registerName("setRepresentedURL:"), id, file);
            ok = 1;
        }
    } else if (text && action == 5) {
        id tile = MSG0(id, NSApp, sel_registerName("dockTile"));
        MSG1(void, tile, sel_registerName("setBadgeLabel:"), id, len ? text : NULL);
        ok = tile != NULL;
    }
    MSG0(void, text, sel_registerName("release"));
    objc_autoreleasePoolPop(pool);
    return ok;
}

int64_t hdarw_request_attention(void *win) {
    (void)win;
    void *pool = objc_autoreleasePoolPush();
    int64_t request = MSG1(int64_t, NSApp, sel_registerName("requestUserAttention:"), int64_t, 10);
    objc_autoreleasePoolPop(pool);
    return request;
}

void hdarw_cancel_attention(void *win, int64_t request) {
    (void)win;
    void *pool = objc_autoreleasePoolPush();
    MSG1(void, NSApp, sel_registerName("cancelUserAttentionRequest:"), int64_t, request);
    objc_autoreleasePoolPop(pool);
}

typedef struct { CGFloat top, left, bottom, right; } DesktopInsets;

// Probe classes already provided by this application host. No loading.
uint32_t hdarw_native_services(void) {
    uint32_t flags = 0;
    if (objc_getClass("WKWebView")) flags |= 1;
    if (objc_getClass("AVPlayerView")) flags |= 2;
    if (objc_getClass("AVPlayerItemVideoOutput")) flags |= 4;
    if (objc_getClass("LAContext")) flags |= 8;
    if (objc_getClass("CIImage")) flags |= 16;
    if (objc_getClass("UTType")) flags |= 32;
    if (objc_getClass("UNUserNotificationCenter")) flags |= 64;
    if (objc_getClass("PDFDocument")) flags |= 128;
    if (objc_getClass("ASWebAuthenticationSession")) flags |= 256;
    if (objc_getClass("MKMapView")) flags |= 512;
    if (objc_getClass("QLPreviewView")) flags |= 1024;
    return flags;
}

uint32_t hdarw_safe_area(void *win, uint32_t *edges, uint64_t cap) {
    DarwinWinState *st = win;
    if (!st || st->closed || !edges || cap < 4) return 0;
    void *pool = objc_autoreleasePoolPush();
    DesktopInsets area = SEND0(DesktopInsets, st->view, "safeAreaInsets");
    edges[0] = f32_bits(area.top);
    edges[1] = f32_bits(area.right);
    edges[2] = f32_bits(area.bottom);
    edges[3] = f32_bits(area.left);
    objc_autoreleasePoolPop(pool);
    return 1;
}

extern void NSBeep(void);
extern void NSAccessibilityPostNotificationWithUserInfo(id element, id notification, id info);
extern id const NSAccessibilityAnnouncementRequestedNotification;
extern id const NSAccessibilityAnnouncementKey;
extern id const NSAccessibilityPriorityKey;

uint32_t hdarw_feedback(void *win, uint32_t kind, const uint8_t *text, uint64_t len) {
    DarwinWinState *st = win;
    if (!st || st->closed || len > 65536 || (len && !text)) return 0;
    void *pool = objc_autoreleasePoolPush();
    BOOL ok = 0;
    if ((kind == 1 || kind == 2) && len) {
        id message = make_nsstring(text, len);
        if (message) {
            id priority = SEND1(id, objc_getClass("NSNumber"), "numberWithInteger:", int64_t, kind == 1 ? 50 : 90);
            id info = SEND0(id, objc_getClass("NSMutableDictionary"), "dictionary");
            SEND2(void, info, "setObject:forKey:", id, message, id, NSAccessibilityAnnouncementKey);
            SEND2(void, info, "setObject:forKey:", id, priority, id, NSAccessibilityPriorityKey);
            NSAccessibilityPostNotificationWithUserInfo(NSApp, NSAccessibilityAnnouncementRequestedNotification, info);
            SEND0(void, message, "release");
            ok = 1;
        }
    } else if (kind == 3 && !len) {
        NSBeep();
        ok = 1;
    } else if (kind >= 4 && kind <= 6 && !len) {
        id performer = SEND0(id, objc_getClass("NSHapticFeedbackManager"), "defaultPerformer");
        SEND2(void, performer, "performFeedbackPattern:performanceTime:", int64_t, kind - 4, uint64_t, 0);
        ok = performer != NULL;
    }
    objc_autoreleasePoolPop(pool);
    return ok;
}
