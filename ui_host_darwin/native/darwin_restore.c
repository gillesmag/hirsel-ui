// The only persisted bookmark data comes from an open regular document.
// Read only the app's persistent domain. Ignore global and argument defaults.
#include <stdlib.h>
#include <string.h>
#include "hdarr_abi.h"
#include "darwin_objc.h"
#define PAYLOAD_LIMIT (1u << 20)
#include "darwin_wire.h"

HIRSEL_ABI_TEXT

#define BOOKMARK_PREFIX "hirsel.bookmark.v1."
extern int objc_sync_enter(id object);
extern int objc_sync_exit(id object);

static id bookmark_key(const uint8_t *key, uint64_t len) {
    if (!key || !len || len > 1024 || memchr(key, 0, len)) return NULL;
    id suffix = make_nsstring(key, len);
    id name = suffix ? SEND1(id, ns(BOOKMARK_PREFIX), "stringByAppendingString:", id, suffix) : NULL;
    SEND0(void, suffix, "release");
    return name;
}

static id identifier(void) {
    id name = SEND0(id, app_bundle(), "bundleIdentifier");
    return SEND0(uint64_t, name, "length") ? name : NULL;
}

static id saved(id store, id domain) {
    return SEND1(id, store, "persistentDomainForName:", id, domain);
}

static void names(WireOut *out, id values) {
    id keys = SEND0(id, values, "allKeys");
    id prefix = ns(BOOKMARK_PREFIX);
    id result = SEND0(id, objc_getClass("NSMutableArray"), "array");
    uint64_t count = SEND0(uint64_t, keys, "count");
    for (uint64_t i = 0; i < count; ++i) {
        id key = array_at(keys, i);
        if (!SEND1(BOOL, key, "hasPrefix:", id, prefix)) continue;
        id name = SEND1(id, key, "substringFromIndex:", uint64_t, sizeof(BOOKMARK_PREFIX) - 1);
        SEND1(void, result, "addObject:", id, name);
    }
    SEND1(void, result, "sortUsingSelector:", SEL, sel_registerName("compare:"));
    count = SEND0(uint64_t, result, "count");
    if (count > 65536) { out->ok = 0; return; }
    out_u32(out, (uint32_t)count);
    for (uint64_t i = 0; i < count && out->ok; ++i) out_nsstring(out, array_at(result, i));
}

int64_t hdarr_fetch(const uint8_t *key, uint64_t len, uint8_t *dst, uint64_t cap) {
    void *pool = objc_autoreleasePoolPush();
    id domain = identifier();
    id store = SEND0(id, objc_getClass("NSUserDefaults"), "standardUserDefaults");
    id name = bookmark_key(key, len);
    WireOut out = {.ok = domain && store && (!len || name)};
    if (out.ok) {
        id values = saved(store, domain);
        if (len) {
            id data = SEND1(id, values, "objectForKey:", id, name);
            if (data && !instance_of(data, "NSData")) out.ok = 0;
            else if (data) out_bytes(&out, SEND0(const void *, data, "bytes"), SEND0(uint64_t, data, "length"));
        } else names(&out, values);
    }
    if (out.ok && dst && out.len && out.len <= cap) memcpy(dst, out.p, out.len);
    free(out.p);
    objc_autoreleasePoolPop(pool);
    return out.ok ? (int64_t)out.len : -1;
}

uint32_t hdarr_save(const uint8_t *key, uint64_t len, const uint8_t *src, uint64_t n,
                     const uint8_t *expected, uint64_t old_len) {
    if (n > PAYLOAD_LIMIT || old_len > PAYLOAD_LIMIT || (n && !src) || (old_len && !expected)) return 0;
    void *pool = objc_autoreleasePoolPush();
    id domain = identifier();
    id store = SEND0(id, objc_getClass("NSUserDefaults"), "standardUserDefaults");
    id name = bookmark_key(key, len);
    BOOL ok = domain && store && name && !SEND1(BOOL, store, "objectIsForcedForKey:", id, name);
    if (ok) {
        // Serialize in-process changes so a stale refresh cannot recreate
        // a key concurrently forgotten or replaced by another window.
        objc_sync_enter(store);
        if (old_len) {
            id old = SEND1(id, saved(store, domain), "objectForKey:", id, name);
            ok = instance_of(old, "NSData") && SEND1(BOOL, old, "isEqualToData:", id, data_of(expected, old_len));
        }
        if (ok && n) SEND2(void, store, "setObject:forKey:", id, data_of(src, n), id, name);
        else if (ok) SEND1(void, store, "removeObjectForKey:", id, name);
        objc_sync_exit(store);
    }
    objc_autoreleasePoolPop(pool);
    return ok;
}
