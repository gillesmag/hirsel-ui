// Support for tools/pyra/macos-bindings. The generated decoder only
// borrows arguments until the plugin's on_* function returns.
#pragma once
#include <stdlib.h>
#include <string.h>
#include "hirsel_plugin.h"
#include "darwin_objc.h"
#ifndef PAYLOAD_LIMIT
#define PAYLOAD_LIMIT HIRSEL_PLUGIN_MAX_BYTES
#endif
#include "darwin_wire.h"

typedef struct { const uint8_t *data; uint64_t size; } HirselPluginBytes;

static inline HirselPluginBytes wire_blob(WireIn *in) {
    uint64_t n = wire_u32(in);
    if (!in->ok || n > in->end - in->at) {
        in->ok = 0;
        return (HirselPluginBytes){0};
    }
    const uint8_t *p = in->p + in->at;
    in->at += n;
    return (HirselPluginBytes){p, n};
}

static inline void out_blob(WireOut *out, HirselPluginBytes b) {
    if ((!b.data && b.size) || b.size > HIRSEL_PLUGIN_MAX_BYTES) { out->ok = 0; return; }
    out_u32(out, (uint32_t)b.size);
    out_bytes(out, b.data, b.size);
}

static inline BOOL wire_bool(WireIn *in) {
    uint32_t v = wire_u32(in);
    if (v > 1) in->ok = 0;
    return v == 1;
}

static inline uint64_t wire_u64(WireIn *in) {
    uint64_t low = wire_u32(in);
    return low | ((uint64_t)wire_u32(in) << 32);
}

static inline void out_u64(WireOut *out, uint64_t v) {
    out_u32(out, (uint32_t)v);
    out_u32(out, (uint32_t)(v >> 32));
}

// Preserve float and integer bits. Use memcpy to avoid type-punning.
#define HIRSEL_WIRE_BITS(name, type, word, width)                           \
static inline type wire_##name(WireIn *in) {                                \
    word bits = wire_##width(in);                                           \
    type v;                                                                 \
    memcpy(&v, &bits, sizeof v);                                            \
    return v;                                                               \
}                                                                           \
static inline void out_##name(WireOut *out, type v) {                       \
    word bits;                                                              \
    memcpy(&bits, &v, sizeof bits);                                         \
    out_##width(out, bits);                                                 \
}
HIRSEL_WIRE_BITS(i64, int64_t, uint64_t, u64)
HIRSEL_WIRE_BITS(f64, double, uint64_t, u64)
HIRSEL_WIRE_BITS(f32, float, uint32_t, u32)
#undef HIRSEL_WIRE_BITS

static inline void out_bool(WireOut *out, BOOL v) { out_u32(out, v ? 1 : 0); }

static inline void out_text(WireOut *out, id v) {
    if (!v || !instance_of(v, "NSString")) { out->ok = 0; return; }
    out_nsstring(out, v);
}
