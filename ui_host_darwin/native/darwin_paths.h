// Application support and cache use the same bundle component both for
// read-only path discovery and for the opt-in app storage grant.
#pragma once
#include "darwin_objc.h"

static inline id storage_identifier(void) {
    id ident = SEND0(id, app_bundle(), "bundleIdentifier");
    if (!instance_of(ident, "NSString")) return NULL;
    const char *s = SEND0(const char *, ident, "UTF8String");
    uint64_t n = SEND1(uint64_t, ident, "lengthOfBytesUsingEncoding:", uint64_t, 4);
    if (!s || !n || n > 255 || s[0] == '.') return NULL;
    for (uint64_t i = 0; i < n; ++i) {
        char c = s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_')) return NULL;
    }
    return ident;
}

// NSSearchPathDirectory in NSUserDomainMask. Only writes request creation.
static inline id search_directory(uint32_t kind, BOOL create) {
    id manager = SEND0(id, objc_getClass("NSFileManager"), "defaultManager");
    if (create)
        return ((id (*)(id, SEL, uint64_t, uint64_t, id, BOOL, id *))(void *)objc_msgSend)(
            manager, sel_registerName("URLForDirectory:inDomain:appropriateForURL:create:error:"),
            kind, 1, NULL, 1, NULL);
    id urls = SEND2(id, manager, "URLsForDirectory:inDomains:", uint64_t, kind, uint64_t, 1);
    return SEND0(id, urls, "firstObject");
}
