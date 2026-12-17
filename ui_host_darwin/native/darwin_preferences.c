// The standard app domain only. Keep the namespace distinct from AppKit,
// document bookmarks and any other native defaults sharing this process.
#include <stdlib.h>
#include <string.h>
#include "hdarp_abi.h"
#include "darwin_objc.h"
#define PAYLOAD_LIMIT (1u << 20)
#include "darwin_wire.h"

HIRSEL_ABI_TEXT

#define PREF_PREFIX "hirsel.ui."
enum { ABSENT, BOOLEAN, INTEGER, REAL, TEXT, STRINGS, DATA };
extern unsigned long CFGetTypeID(const void *);
extern unsigned long CFBooleanGetTypeID(void);

static id defaults(void) {
    return SEND0(id, foundation_class("NSUserDefaults"), "standardUserDefaults");
}

// Do not inherit system, global, argument or registration-domain keys.
static id domain_values(id store) {
    id domain = SEND0(id, SEND0(id, objc_getClass("NSBundle"), "mainBundle"), "bundleIdentifier");
    if (!domain) domain = SEND0(id, SEND0(id, objc_getClass("NSProcessInfo"), "processInfo"), "processName");
    return domain ? SEND1(id, store, "persistentDomainForName:", id, domain) : NULL;
}

static id pref_key(const uint8_t *key, uint64_t len) {
    if (!key || !len || len > 1024 || memchr(key, 0, len)) return NULL;
    id suffix = make_nsstring(key, len);
    id name = suffix ? SEND1(id, ns(PREF_PREFIX), "stringByAppendingString:", id, suffix) : NULL;
    SEND0(void, suffix, "release");
    return name;
}

// Snapshot the keys before removing anything. No unprefixed default or
// value leaves Foundation, including when a malformed key is encountered.
static id our_keys(id store) {
    id all = SEND0(id, domain_values(store), "allKeys");
    id prefix = ns(PREF_PREFIX);
    id keys = SEND0(id, objc_getClass("NSMutableArray"), "array");
    uint64_t count = SEND0(uint64_t, all, "count");
    for (uint64_t i = 0; i < count; ++i) {
        id key = array_at(all, i);
        if (!SEND1(BOOL, key, "hasPrefix:", id, prefix)) continue;
        id name = SEND1(id, key, "substringFromIndex:", uint64_t, sizeof(PREF_PREFIX) - 1);
        SEND1(void, keys, "addObject:", id, name);
    }
    SEND1(void, keys, "sortUsingSelector:", SEL, sel_registerName("compare:"));
    return keys;
}

static void encode_value(id value, uint64_t *meta, WireOut *out) {
    if (!value) {
        meta[0] = ABSENT;
    } else if (instance_of(value, "NSString")) {
        meta[0] = TEXT;
        id data = SEND1(id, value, "dataUsingEncoding:", uint64_t, 4);
        if (!data) { out->ok = 0; return; }
        out_bytes(out, SEND0(const void *, data, "bytes"), SEND0(uint64_t, data, "length"));
    } else if (instance_of(value, "NSNumber")) {
        const char *type = SEND0(const char *, value, "objCType");
        if (CFGetTypeID(value) == CFBooleanGetTypeID()) {
            meta[0] = BOOLEAN;
            meta[1] = SEND0(BOOL, value, "boolValue") ? 1 : 0;
        } else if (type && (*type == 'd' || *type == 'f')) {
            meta[0] = REAL;
            double n = SEND0(double, value, "doubleValue");
            if (!__builtin_isfinite(n)) out->ok = 0;
            memcpy(meta + 1, &n, sizeof(n));
        } else {
            meta[0] = INTEGER;
            meta[1] = (uint64_t)SEND0(int64_t, value, "longLongValue");
        }
    } else if (instance_of(value, "NSArray")) {
        meta[0] = STRINGS;
        uint64_t count = SEND0(uint64_t, value, "count");
        if (count > 65536) { out->ok = 0; return; }
        out_u32(out, (uint32_t)count);
        for (uint64_t i = 0; i < count && out->ok; ++i) {
            id text = array_at(value, i);
            if (!instance_of(text, "NSString")) { out->ok = 0; return; }
            out_nsstring(out, text);
        }
    } else if (instance_of(value, "NSData")) {
        meta[0] = DATA;
        out_bytes(out, SEND0(const void *, value, "bytes"), SEND0(uint64_t, value, "length"));
    } else out->ok = 0;
}

int64_t hdarp_preference(const uint8_t *key, uint64_t len, uint64_t *meta, uint64_t words,
                         uint8_t *dst, uint64_t cap) {
    if (!meta || words < 2) return -1;
    void *pool = objc_autoreleasePoolPush();
    id store = defaults();
    id name = pref_key(key, len);
    WireOut out = {.ok = store && (!len || name)};
    meta[0] = meta[1] = 0;
    if (out.ok) {
        id value = len ? SEND1(id, domain_values(store), "objectForKey:", id, name) : our_keys(store);
        encode_value(value, meta, &out);
    }
    if (out.ok && dst && out.len && out.len <= cap) memcpy(dst, out.p, out.len);
    free(out.p);
    objc_autoreleasePoolPop(pool);
    return out.ok ? (int64_t)out.len : -1;
}

static id decode_value(uint32_t type, uint64_t bits, const uint8_t *src, uint64_t n) {
    if (n > PAYLOAD_LIMIT || (n && !src) || (type < TEXT && n)) return NULL;
    id number = objc_getClass("NSNumber");
    switch (type) {
        case BOOLEAN: return bits > 1 ? NULL : SEND1(id, number, "numberWithBool:", BOOL, bits);
        case INTEGER: return SEND1(id, number, "numberWithLongLong:", int64_t, (int64_t)bits);
        case REAL: {
            double value;
            memcpy(&value, &bits, sizeof(value));
            return __builtin_isfinite(value) ? SEND1(id, number, "numberWithDouble:", double, value) : NULL;
        }
        case TEXT: return SEND0(id, make_nsstring(src, n), "autorelease");
        case DATA: return data_of(src, n);
        case STRINGS: {
            WireIn in = {src, 0, n, 1};
            uint32_t count = wire_u32(&in);
            if (!in.ok || count > 65536 || count > (n - 4) / 4) return NULL;
            id items = SEND0(id, objc_getClass("NSMutableArray"), "array");
            for (uint32_t i = 0; i < count; ++i) {
                id text = wire_text(&in);
                if (!in.ok) return NULL;
                SEND1(void, items, "addObject:", id, text);
            }
            return in.at == n ? items : NULL;
        }
        default: return NULL;
    }
}

uint32_t hdarp_set_preference(const uint8_t *key, uint64_t len, uint32_t type, uint64_t bits,
                              const uint8_t *src, uint64_t n) {
    void *pool = objc_autoreleasePoolPush();
    id store = defaults();
    id name = pref_key(key, len);
    uint32_t status = 0;
    if (store && name && !SEND1(BOOL, store, "objectIsForcedForKey:", id, name)) {
        if (type == ABSENT && !n) {
            SEND1(void, store, "removeObjectForKey:", id, name);
            status = 1;
        } else {
            id value = decode_value(type, bits, src, n);
            if (value) SEND2(void, store, "setObject:forKey:", id, value, id, name);
            status = value ? 1 : 2;
        }
    }
    objc_autoreleasePoolPop(pool);
    return status;
}

uint32_t hdarp_clear_preferences(void) {
    void *pool = objc_autoreleasePoolPush();
    id store = defaults();
    id keys = our_keys(store);
    uint64_t count = SEND0(uint64_t, keys, "count");
    BOOL ok = store && keys;
    for (uint64_t i = 0; i < count; ++i) {
        id name = SEND1(id, ns(PREF_PREFIX), "stringByAppendingString:", id, array_at(keys, i));
        if (SEND1(BOOL, store, "objectIsForcedForKey:", id, name)) ok = 0;
        else SEND1(void, store, "removeObjectForKey:", id, name);
    }
    objc_autoreleasePoolPop(pool);
    return ok;
}
