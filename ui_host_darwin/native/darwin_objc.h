// Subset of the Apple arm64 Objective-C runtime and Foundation ABI shared
// by the SDK-independent foreign archives. Each entry owns its own pool.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef void *id;
typedef void *Class;
typedef void *SEL;
typedef void (*IMP)(void);
typedef signed char BOOL;
typedef double CGFloat;

typedef struct { CGFloat x; CGFloat y; } CGPoint;
typedef struct { CGFloat width; CGFloat height; } CGSize;
typedef struct { CGPoint origin; CGSize size; } CGRect;

// objc
extern Class objc_getClass(const char *name);
extern SEL sel_registerName(const char *name);
extern Class objc_allocateClassPair(Class superclass, const char *name, size_t extraBytes);
extern void objc_registerClassPair(Class cls);
extern BOOL class_addMethod(Class cls, SEL name, IMP imp, const char *types);
extern BOOL class_addProtocol(Class cls, void *protocol);
extern void *objc_getProtocol(const char *name);
extern id objc_msgSend(id self, SEL op, ...);
extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);

// Helper typed msgSend casts (arm64 ABI requires exact signature casts for objc_msgSend!)
#define MSG0(ret, obj, sel) ((ret (*)(id, SEL))(void *)objc_msgSend)((obj), (sel))
#define MSG1(ret, obj, sel, t1, a1) ((ret (*)(id, SEL, t1))(void *)objc_msgSend)((obj), (sel), (a1))
#define MSG2(ret, obj, sel, t1, a1, t2, a2) ((ret (*)(id, SEL, t1, t2))(void *)objc_msgSend)((obj), (sel), (a1), (a2))
#define MSG3(ret, obj, sel, t1, a1, t2, a2, t3, a3) ((ret (*)(id, SEL, t1, t2, t3))(void *)objc_msgSend)((obj), (sel), (a1), (a2), (a3))
#define MSG4(ret, obj, sel, t1, a1, t2, a2, t3, a3, t4, a4) ((ret (*)(id, SEL, t1, t2, t3, t4))(void *)objc_msgSend)((obj), (sel), (a1), (a2), (a3), (a4))

static inline id make_nsstring(const uint8_t *ptr, uint64_t len) {
    Class ns_str = objc_getClass("NSString");
    id alloc = MSG0(id, ns_str, sel_registerName("alloc"));
    return MSG3(id, alloc, sel_registerName("initWithBytes:length:encoding:"),
                const void *, ptr, size_t, (size_t)len, uint64_t, 4ull /* NSUTF8StringEncoding */);
}

// For compile-time selector names.
#define SEND0(r, o, s) MSG0(r, (o), sel_registerName(s))
#define SEND1(r, o, s, t, a) MSG1(r, (o), sel_registerName(s), t, (a))
#define SEND2(r, o, s, t, a, u, b) MSG2(r, (o), sel_registerName(s), t, (a), u, (b))
#define SEND3(r, o, s, t, a, u, b, v, c) MSG3(r, (o), sel_registerName(s), t, (a), u, (b), v, (c))

static inline BOOL instance_of(id obj, const char *name) {
    return SEND1(BOOL, obj, "isKindOfClass:", Class, objc_getClass(name));
}

// Use Foundation's class resolver for Foundation-only archives. Linking
// this symbol also loads Foundation when no AppKit archive is present.
extern Class NSClassFromString(id name);
static inline Class foundation_class(const char *name) {
    id text = SEND1(id, objc_getClass("NSString"), "stringWithUTF8String:", const char *, name);
    return NSClassFromString(text);
}

static inline id app_bundle(void) {
    id bundle = SEND0(id, foundation_class("NSBundle"), "mainBundle");
    id path = SEND0(id, bundle, "bundlePath");
    id ext = SEND0(id, path, "pathExtension");
    const char *s = SEND0(const char *, ext, "UTF8String");
    return s && s[0] == 'a' && s[1] == 'p' && s[2] == 'p' && !s[3] ? bundle : NULL;
}

static inline id auto_nsstring(const uint8_t *ptr, uint64_t len) {
    id str = make_nsstring(ptr, len);
    if (!str) str = make_nsstring((const uint8_t *)"", 0u);
    return str ? MSG0(id, str, sel_registerName("autorelease")) : NULL;
}

static inline id ns(const char *s) {
    return MSG1(id, (id)objc_getClass("NSString"), sel_registerName("stringWithUTF8String:"), const char *, s);
}

static inline id array_of(id value) {
    return MSG1(id, (id)objc_getClass("NSArray"), sel_registerName("arrayWithObject:"), id, value);
}

static inline id array_at(id a, uint64_t i) {
    return MSG1(id, a, sel_registerName("objectAtIndex:"), uint64_t, i);
}

static inline id data_of(const void *src, uint64_t n) {
    return MSG2(id, (id)objc_getClass("NSData"), sel_registerName("dataWithBytes:length:"), const void *, src, uint64_t, n);
}

// A shared check for outward web links, WebKit and AVFoundation. Keep
// credentials and file URLs out of APIs that expect web addresses.
static inline BOOL web_url(id url, BOOL allow_http) {
    id scheme = SEND0(id, SEND0(id, url, "scheme"), "lowercaseString");
    if (!SEND1(BOOL, scheme, "isEqualToString:", id, ns("https")) &&
        !(allow_http && SEND1(BOOL, scheme, "isEqualToString:", id, ns("http")))) return 0;
    return SEND0(uint64_t, SEND0(id, url, "host"), "length") &&
           !SEND0(id, url, "user") && !SEND0(id, url, "password");
}
