// NSBundle, regional settings and path lookup. No file opens or directory
// creation. This archive can be used without AppKit or a window.
#include <stdlib.h>
#include <string.h>
#include "hdarf_abi.h"
#include "darwin_paths.h"
#define PAYLOAD_LIMIT (1u << 20)
#include "darwin_wire.h"

HIRSEL_ABI_TEXT

static id bundle_text(id bundle, const char *key) {
    id value = SEND1(id, bundle, "objectForInfoDictionaryKey:", id, ns(key));
    return instance_of(value, "NSString") ? value : NULL;
}

static void app_info(WireOut *out) {
    id proc = SEND0(id, objc_getClass("NSProcessInfo"), "processInfo");
    id bundle = app_bundle();
    id name = bundle_text(bundle, "CFBundleDisplayName");
    if (!name) name = bundle_text(bundle, "CFBundleName");
    if (!name) name = SEND0(id, proc, "processName");
    out_u32(out, 5);
    out_nsstring(out, name);
    out_nsstring(out, SEND0(id, bundle, "bundleIdentifier"));
    out_nsstring(out, bundle_text(bundle, "CFBundleShortVersionString"));
    out_nsstring(out, bundle_text(bundle, "CFBundleVersion"));
    out_nsstring(out, SEND0(id, proc, "operatingSystemVersionString"));
}

static void regional_settings(WireOut *out) {
    id locale = SEND0(id, objc_getClass("NSLocale"), "currentLocale");
    id zones = SEND0(id, objc_getClass("NSTimeZone"), "localTimeZone");
    id languages = SEND0(id, objc_getClass("NSLocale"), "preferredLanguages");
    uint64_t count = SEND0(uint64_t, languages, "count");
    if (count > 65532) { out->ok = 0; return; }
    // The locale's preferred hour cycle includes the user's 24-hour override.
    id pattern = SEND3(id, objc_getClass("NSDateFormatter"), "dateFormatFromTemplate:options:locale:",
                       id, ns("j"), uint64_t, 0, id, locale);
    BOOL h24 = SEND1(BOOL, pattern, "containsString:", id, ns("H")) ||
               SEND1(BOOL, pattern, "containsString:", id, ns("k"));
    out_u32(out, (uint32_t)count + 4);
    out_nsstring(out, SEND0(id, locale, "localeIdentifier"));
    out_nsstring(out, SEND0(id, zones, "name"));
    out_cstr(out, h24 ? "1" : "0");
    out_cstr(out, SEND0(BOOL, locale, "usesMetricSystem") ? "1" : "0");
    for (uint64_t i = 0; i < count && out->ok; ++i) out_nsstring(out, array_at(languages, i));
}

static id directory_url(uint32_t kind) {
    id manager = SEND0(id, objc_getClass("NSFileManager"), "defaultManager");
    switch (kind) {
        case 0: return SEND0(id, manager, "temporaryDirectory");
        case 100: return SEND0(id, app_bundle(), "resourceURL");
        // NSSearchPathDirectory in NSUserDomainMask. Nothing else can be
        // selected by sending a different number through the foreign API.
        case 5: case 9: case 12: case 13: case 14: case 15: case 17: case 18: case 19: break;
        default: return NULL;
    }
    id base = search_directory(kind, 0);
    id ident = storage_identifier();
    if ((kind == 13 || kind == 14) && ident)
        return SEND2(id, base, "URLByAppendingPathComponent:isDirectory:", id, ident, BOOL, 1);
    return base;
}

uint32_t hdarf_query(uint32_t kind, uint8_t *dst, uint64_t cap) {
    void *pool = objc_autoreleasePoolPush();
    WireOut out = {.ok = 1};
    if (kind == 101) app_info(&out);
    else if (kind == 102) regional_settings(&out);
    else {
        id path = SEND0(id, directory_url(kind), "path");
        id data = SEND1(id, path, "dataUsingEncoding:", uint64_t, 4);
        out_bytes(&out, SEND0(const void *, data, "bytes"), SEND0(uint64_t, data, "length"));
    }
    uint32_t n = out.ok ? (uint32_t)out.len : 0;
    if (dst && n && n <= cap) memcpy(dst, out.p, n);
    free(out.p);
    objc_autoreleasePoolPop(pool);
    return n;
}
