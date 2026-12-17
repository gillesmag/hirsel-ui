// AX uses UTF-16. The retained editor stores UTF-8 byte offsets. Only
// attributes the renderer has just published are used for translation.
// Never mutate an accessibility mirror ahead of a successful edit.
#define AX_TEXT_READ   (1u << 20)
#define AX_TEXT_SELECT (1u << 21)
#define AX_TEXT_EDIT   (1u << 22)

static IMP base_set_value, base_set_range;

static uint32_t ax_text_action(SEL selector) {
    if (selector == sel_registerName("setAccessibilityValue:") ||
        selector == sel_registerName("setAccessibilitySelectedText:")) return AX_TEXT_EDIT;
    if (selector == sel_registerName("setAccessibilitySelectedTextRange:")) return AX_TEXT_SELECT;
    if (selector == sel_registerName("accessibilityStringForRange:") ||
        selector == sel_registerName("accessibilitySelectedText")) return AX_TEXT_READ;
    return 0;
}

static DarwinWinState *ax_text_target(id self, uint32_t action) {
    if (!on_main_thread()) return NULL;
    for (DarwinWinState *st = g_windows; st; st = st->next) {
        if (st->closed || st->sheet) continue;
        if (action != AX_TEXT_READ && (st->a11y_focused != self || st->native_focus || st->ime_marked)) continue;
        for (uint32_t k = 0; k < st->a11y_count; ++k) {
            if (st->a11y_elems[k] != self) continue;
            if (!(st->a11y_actions[k] & action)) return NULL;
            if (action != AX_TEXT_READ && !a11y_activate(self, action, 0)) return NULL;
            return st;
        }
    }
    return NULL;
}

static BOOL ax_valid_range(id text, NSRange range) {
    if (!instance_of(text, "NSString")) return 0;
    uint64_t n = SEND0(uint64_t, text, "length");
    return range.location <= n && range.length <= n - range.location &&
        scalar_boundary(text, range.location) && scalar_boundary(text, range.location + range.length);
}

static id ax_string_for_range(id self, SEL cmd, NSRange range) {
    (void)cmd;
    if (!ax_text_target(self, AX_TEXT_READ)) return NULL;
    id text = SEND0(id, self, "accessibilityValue");
    return ax_valid_range(text, range) ? SEND1(id, text, "substringWithRange:", NSRange, range) : NULL;
}

static id ax_selected_text(id self, SEL cmd) {
    return ax_string_for_range(self, cmd, SEND0(NSRange, self, "accessibilitySelectedTextRange"));
}

static void ax_edit(DarwinWinState *st, uint32_t command, const void *bytes, uint64_t count) {
    if (!st || count > IME_CONTEXT_LIMIT ||
        !push_bytes(st, EV_ACCESSIBILITY_EDIT, st->a11y_focused_id, command,
                    (uint32_t)st->a11y_version, bytes, count)) return;
    uint32_t *record = st->ring + ring_slot(st, st->ring_count - 1) * EV_WORDS;
    record[4] = (uint32_t)(st->a11y_version >> 32);
    if (g_waiting) notify_wake();
}

static void ax_select(id self, SEL cmd, NSRange range) {
    (void)cmd;
    DarwinWinState *st = ax_text_target(self, AX_TEXT_SELECT);
    if (!st) return;
    id text = SEND0(id, self, "accessibilityValue");
    if (!ax_valid_range(text, range)) return;
    uint32_t span[] = {utf8_offset(text, range.location), utf8_offset(text, range.location + range.length)};
    ax_edit(st, 1, span, sizeof span);
}

static void ax_replace(id self, SEL cmd, id text) {
    DarwinWinState *st = ax_text_target(self, AX_TEXT_EDIT);
    if (!st || !instance_of(text, "NSString") ||
        SEND1(uint64_t, text, "lengthOfBytesUsingEncoding:", uint64_t, 4) > IME_CONTEXT_LIMIT) return;
    id data = SEND1(id, text, "dataUsingEncoding:", uint64_t, 4);
    if (data) ax_edit(st, cmd == sel_registerName("setAccessibilitySelectedText:") ? 2 : 3,
                      SEND0(const void *, data, "bytes"), SEND0(uint64_t, data, "length"));
}

static void ax_text_methods(Class base, Class made) {
    SEL value = sel_registerName("setAccessibilityValue:");
    SEL range = sel_registerName("setAccessibilitySelectedTextRange:");
    base_set_value = SEND1(IMP, base, "instanceMethodForSelector:", SEL, value);
    base_set_range = SEND1(IMP, base, "instanceMethodForSelector:", SEL, range);
    if (!base_set_value || !base_set_range) return;
    class_addMethod(made, value, (IMP)ax_replace, "v@:@");
    class_addMethod(made, range, (IMP)ax_select, "v@:{_NSRange=QQ}");
    class_addMethod(made, sel_registerName("setAccessibilitySelectedText:"), (IMP)ax_replace, "v@:@");
    class_addMethod(made, sel_registerName("accessibilitySelectedText"), (IMP)ax_selected_text, "@@:");
    class_addMethod(made, sel_registerName("accessibilityStringForRange:"), (IMP)ax_string_for_range, "@@:{_NSRange=QQ}");
}

// Updates from Hirsel write the superclass attributes directly. Requests
// from accessibility clients go through the checked overrides above.
static void ax_publish_value(id el, id value) {
    SEL selector = sel_registerName("setAccessibilityValue:");
    if (base_set_value) ((void (*)(id, SEL, id))base_set_value)(el, selector, value);
    else MSG1(void, el, selector, id, value);
}

static void ax_publish_range(id el, NSRange range) {
    SEL selector = sel_registerName("setAccessibilitySelectedTextRange:");
    if (base_set_range) ((void (*)(id, SEL, NSRange))base_set_range)(el, selector, range);
    else MSG1(void, el, selector, NSRange, range);
}
