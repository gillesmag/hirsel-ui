// Shared by notifications, desktop events, file panels and the pasteboard.
// Included once from darwin_win.c. Every Objective-C object returned by
// these helpers is autoreleased, except make_nsstring (defined in the pump).
static id auto_nsstring(const uint8_t *ptr, uint64_t len) {
    id str = make_nsstring(ptr, len);
    if (!str) str = make_nsstring((const uint8_t *)"", 0u);
    return str ? MSG0(id, str, sel_registerName("autorelease")) : NULL;
}

static id ns(const char *s) {
    return MSG1(id, (id)objc_getClass("NSString"), sel_registerName("stringWithUTF8String:"), const char *, s);
}

static id array_of(id value) {
    return MSG1(id, (id)objc_getClass("NSArray"), sel_registerName("arrayWithObject:"), id, value);
}

static id array_at(id a, uint64_t i) {
    return MSG1(id, a, sel_registerName("objectAtIndex:"), uint64_t, i);
}

static id data_of(const void *src, uint64_t n) {
    return MSG2(id, (id)objc_getClass("NSData"), sel_registerName("dataWithBytes:length:"), const void *, src, uint64_t, n);
}

// The FFI transport uses u32 little-endian lengths, with no terminators.

typedef struct { const uint8_t *p; uint64_t at; uint64_t end; int ok; } WireIn;

static uint32_t wire_u32(WireIn *w) {
    if (!w->ok || w->at + 4u > w->end) { w->ok = 0; return 0u; }
    const uint8_t *b = w->p + w->at;
    w->at += 4u;
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

// The next text as an autoreleased NSString (empty when the bytes are short or not UTF-8).
static id wire_text(WireIn *w) {
    uint64_t n = wire_u32(w);
    if (!w->ok || w->at + n > w->end) { w->ok = 0; return auto_nsstring((const uint8_t *)"", 0u); }
    id str = make_nsstring(w->p + w->at, n);
    if (!str) { w->ok = 0; return ns(""); }
    w->at += n;
    return MSG0(id, str, sel_registerName("autorelease"));
}

typedef struct { uint8_t *p; uint64_t len; uint64_t cap; int ok; } WireOut;

static void out_bytes(WireOut *o, const void *src, uint64_t n) {
    if (!o->ok || n > PAYLOAD_LIMIT - o->len) { o->ok = 0; return; }
    if (o->len + n > o->cap) {
        uint64_t cap = o->cap ? o->cap * 2u : 256u;
        while (cap < o->len + n) cap *= 2u;
        uint8_t *grown = (uint8_t *)realloc(o->p, (size_t)cap);
        if (!grown) { o->ok = 0; return; }
        o->p = grown;
        o->cap = cap;
    }
    if (n) memcpy(o->p + o->len, src, (size_t)n);
    o->len += n;
}

static void out_u32(WireOut *o, uint32_t v) {
    uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    out_bytes(o, b, 4u);
}

static void out_cstr(WireOut *o, const char *text) {
    uint64_t n = text ? strlen(text) : 0u;
    out_u32(o, (uint32_t)n);
    out_bytes(o, text, n);
}

static void out_nsstring(WireOut *o, id str) {
    id data = MSG1(id, str, sel_registerName("dataUsingEncoding:"), uint64_t, 4ull);
    uint64_t n = MSG0(uint64_t, data, sel_registerName("length"));
    if ((str && !data) || n > PAYLOAD_LIMIT) { o->ok = 0; return; }
    out_u32(o, (uint32_t)n);
    out_bytes(o, MSG0(const void *, data, sel_registerName("bytes")), n);
}
