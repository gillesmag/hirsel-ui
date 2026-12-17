// AppKit translates scan codes using the selected keyboard layout.
// This is separate from IME composition and text delivery. No global
// event monitor or event posting is involved.

static id key_characters(id ev, uint64_t modifiers) {
    return SEND1(id, ev, "charactersByApplyingModifiers:", uint64_t, modifiers);
}

static BOOL letter_or_digit(uint32_t c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// ui_core binds shortcuts to upper-case ASCII, named editing keys and
// otherwise to 0x1000 + scan code. Prefer a layout's alphanumeric keys,
// including digits behind Shift on AZERTY. Non-Latin layouts may have a
// separate set of Command characters. Preserve their original text input.
static uint32_t shortcut_code(uint16_t kc, id unmodified, id shifted, id command) {
    uint32_t base = first_scalar(unmodified);
    if (kc <= 50 && !letter_or_digit(base)) {
        uint32_t upper = first_scalar(shifted);
        if (letter_or_digit(upper)) base = upper;
        else if (base > 127 || !base) {
            uint32_t shortcut = first_scalar(command);
            if (letter_or_digit(shortcut)) base = shortcut;
            else {
                // ANSI positions on layouts with no Latin shortcut key.
                static const char keys[] = "ASDFHGZXCV\0BQWERYT123465=97-80]OU[IP\0LJ'K;\\,/NM.\0 \x60";
                if (kc < sizeof(keys) - 1 && keys[kc]) base = keys[kc];
            }
        }
    }
    return virtual_key(kc, base);
}

static uint32_t event_key_code(DarwinWinState *st, id ev, uint16_t kc, BOOL release_key) {
    // Match up and repeat with the original press, even if the user
    // switches input source or releases Shift in the meantime.
    BOOL repeat = !release_key && SEND0(BOOL, ev, "isARepeat");
    if (kc < 128 && (release_key || repeat) && st->pressed_keys[kc]) {
        uint32_t code = st->pressed_keys[kc];
        if (release_key) st->pressed_keys[kc] = 0;
        return code;
    }
    id text = SEND0(id, ev, "charactersIgnoringModifiers");
    id shift = NULL, command = NULL;
    if (kc <= 50) {
        id base = key_characters(ev, 0);
        if (base) text = base;
        if (!letter_or_digit(first_scalar(text))) {
            shift = key_characters(ev, NS_SHIFT);
            command = key_characters(ev, NS_COMMAND);
        }
    }
    uint32_t code = shortcut_code(kc, text, shift, command);
    if (!release_key && kc < 128) st->pressed_keys[kc] = code;
    return code;
}

// Return what the current layout would print for this scan code. A
// synthetic, never-dispatched key event lets AppKit perform translation
// without changing the state of any dead key or marked text.
uint32_t hdarw_keyboard_mapping(void *win, uint32_t scan, uint8_t *dst, uint64_t cap) {
    DarwinWinState *st = win;
    if (!st || st->closed || scan >= 128 || !dst) return 0;
    void *pool = objc_autoreleasePoolPush();
    id ev = ((id (*)(id, SEL, uint64_t, CGPoint, uint64_t, double, int64_t, id, id, id, BOOL, uint16_t))(void *)objc_msgSend)(
        objc_getClass("NSEvent"), sel_registerName("keyEventWithType:location:modifierFlags:timestamp:"
            "windowNumber:context:characters:charactersIgnoringModifiers:isARepeat:keyCode:"),
        10, (CGPoint){0, 0}, 0, 0.0, 0, NULL, ns(""), ns(""), 0, (uint16_t)scan);
    WireOut out = {.ok = ev != NULL};
    id plain = key_characters(ev, 0);
    id shifted = key_characters(ev, NS_SHIFT);
    id command = key_characters(ev, NS_COMMAND);
    out_u32(&out, shortcut_code((uint16_t)scan, plain, shifted, command));
    out_nsstring(&out, plain);
    out_nsstring(&out, shifted);
    out_nsstring(&out, key_characters(ev, NS_OPTION));
    out_nsstring(&out, key_characters(ev, NS_OPTION | NS_SHIFT));
    out_nsstring(&out, command);
    uint32_t n = out.ok && out.len <= cap ? (uint32_t)out.len : 0;
    if (n) memcpy(dst, out.p, n);
    free(out.p);
    objc_autoreleasePoolPop(pool);
    return n;
}
