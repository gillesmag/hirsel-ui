// AVFoundation playback with optional AVKit controls. The view and player
// are owned on the AppKit thread. System observers carry a token only.
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "hdarv_abi.h"
#include "darwin_objc.h"
#include "darwin_assets.h"
#include "hirsel_plugin.h"

HIRSEL_ABI_TEXT

typedef struct { int64_t value; int32_t timescale; uint32_t flags; int64_t epoch; } CMTime;
extern CMTime CMTimeMake(int64_t value, int32_t timescale);
extern double CMTimeGetSeconds(CMTime time);
extern id hdarw_copy_selected_url(uint32_t, uint32_t, uint32_t, uint32_t *);
extern id const kCVPixelBufferPixelFormatTypeKey;
extern id const kCVPixelBufferMetalCompatibilityKey;
extern id const kCVPixelBufferIOSurfacePropertiesKey;
extern void CVBufferRelease(void *);

typedef struct Player {
    struct Player *next;
    id view, player, item, scoped, output;
    id end, failure;
    uint64_t token;
    uint32_t window_id;
    BOOL loop;
} Player;

static Player *players;
static id observer;

static Player *find_player(uint64_t token) {
    for (Player *p = players; p; p = p->next)
        if (p->token == token) return p;
    return NULL;
}

static uint32_t millis(CMTime time, uint32_t fallback) {
    double ms = CMTimeGetSeconds(time) * 1000;
    return isfinite(ms) && ms >= 0 && ms < UINT32_MAX ? (uint32_t)ms : fallback;
}

static void snapshot(Player *p, uint32_t topic, uint64_t ticket) {
    // All supported Darwin targets are little endian.
    uint32_t words[7] = {0, 0, 0, UINT32_MAX, 0, 0, 0};
    if (p->item) {
        words[0] = 1u + (uint32_t)SEND0(int64_t, p->item, "status");
        words[1] = (uint32_t)SEND0(int64_t, p->player, "timeControlStatus");
        words[2] = millis(SEND0(CMTime, p->player, "currentTime"), 0);
        words[3] = millis(SEND0(CMTime, p->item, "duration"), UINT32_MAX);
    }
    float volume = SEND0(float, p->player, "volume");
    float rate = SEND0(float, p->player, "rate");
    memcpy(&words[4], &volume, 4);
    memcpy(&words[5], &rate, 4);
    words[6] = (SEND0(BOOL, p->player, "isMuted") ? 1u : 0u) | (p->loop ? 2u : 0u);
    if (ticket) hdarw_plugin_reply(ticket, 0, (const uint8_t *)words, sizeof words);
    else hdarw_plugin_event(p->token, topic, (const uint8_t *)words, sizeof words);
}

static void changed(id self, SEL sel, id key, id object, id change, void *context) {
    (void)self; (void)sel; (void)key; (void)object; (void)change;
    // KVO can arrive off the initial thread. Always take a fresh snapshot
    // on main, even if the player has switched sources in the meantime.
    uint64_t token = (uintptr_t)context;
    void *pool = objc_autoreleasePoolPush();
    void (^done)(void) = ^{
        Player *p = find_player(token);
        if (p && p->item) snapshot(p, SEND0(int64_t, p->item, "status") == 2 ? 3 : 1, 0);
    };
    SEND1(void, SEND0(id, objc_getClass("NSOperationQueue"), "mainQueue"), "addOperationWithBlock:", id, (id)done);
    objc_autoreleasePoolPop(pool);
}

static id video_observer(void) {
    if (!observer) {
        Class cls = objc_allocateClassPair(objc_getClass("NSObject"), "hdarv_HirselAVObserver", 0);
        if (!cls) return NULL;
        class_addMethod(cls, sel_registerName("observeValueForKeyPath:ofObject:change:context:"),
                        (IMP)changed, "v@:@@@^v");
        objc_registerClassPair(cls);
        observer = SEND0(id, cls, "new");
    }
    return observer;
}

static void observe(Player *p, id obj, const char *path, BOOL add) {
    void *context = (void *)(uintptr_t)p->token;
    if (add)
        MSG4(void, obj, sel_registerName("addObserver:forKeyPath:options:context:"),
             id, observer, id, ns(path), uint64_t, 4 /* Initial */, void *, context);
    else
        SEND3(void, obj, "removeObserver:forKeyPath:context:", id, observer, id, ns(path), void *, context);
}

static id item_notification(Player *p, const char *name, BOOL failed) {
    uint64_t token = p->token;
    void (^block)(id) = ^(id note) {
        Player *current = find_player(token);
        if (!current || SEND0(id, note, "object") != current->item) return;
        snapshot(current, failed ? 3 : 2, 0);
        if (!failed && current->loop) {
            SEND1(void, current->player, "seekToTime:", CMTime, CMTimeMake(0, 1));
            SEND0(void, current->player, "play");
        }
    };
    id center = SEND0(id, objc_getClass("NSNotificationCenter"), "defaultCenter");
    id queue = SEND0(id, objc_getClass("NSOperationQueue"), "mainQueue");
    id handle = MSG4(id, center, sel_registerName("addObserverForName:object:queue:usingBlock:"),
                     id, ns(name), id, p->item, id, queue, id, (id)block);
    return SEND0(id, handle, "retain");
}

static void unload(Player *p) {
    if (!p->item) return;
    observe(p, p->item, "status", 0);
    id center = SEND0(id, objc_getClass("NSNotificationCenter"), "defaultCenter");
    if (p->end) SEND1(void, center, "removeObserver:", id, p->end);
    if (p->failure) SEND1(void, center, "removeObserver:", id, p->failure);
    SEND0(void, p->end, "release");
    SEND0(void, p->failure, "release");
    SEND0(void, p->player, "pause");
    if (p->output) {
        SEND1(void, p->item, "removeOutput:", id, p->output);
        hdarw_plugin_frame(p->token, NULL);
    }
    SEND1(void, p->player, "replaceCurrentItemWithPlayerItem:", id, NULL);
    SEND0(void, p->item, "release");
    p->item = NULL;
    if (p->scoped) {
        SEND0(void, p->scoped, "stopAccessingSecurityScopedResource");
        SEND0(void, p->scoped, "release");
        p->scoped = NULL;
    }
}

static void video_dispose(void *user) {
    Player *p = user;
    if (p->token) {
        Player **link = &players;
        while (*link && *link != p) link = &(*link)->next;
        if (*link) *link = p->next;
        observe(p, p->player, "timeControlStatus", 0);
        unload(p);
    }
    SEND1(void, p->view, "setPlayer:", id, NULL);
    SEND0(void, p->output, "release");
    SEND0(void, p->view, "release");
    SEND0(void, p->player, "release");
    free(p);
}

// Use a file reference to the same regular file opened under the app's
// Resources directory. Reject symlinks, invalid UTF-8 and swapped files.
static id media_resource(const uint8_t *data, uint64_t len) {
    int fd = open_asset(data, len);
    if (fd < 0) return NULL;
    struct stat expected, actual;
    id result = NULL;
    id name = SEND0(id, make_nsstring(data, len), "autorelease");
    if (name && !fstat(fd, &expected) && S_ISREG(expected.st_mode)) {
        id base = SEND0(id, app_bundle(), "resourceURL");
        id url = SEND2(id, base, "URLByAppendingPathComponent:isDirectory:", id, name, BOOL, 0);
        id ref = SEND0(id, url, "fileReferenceURL");
        const char *path = SEND0(const char *, SEND0(id, ref, "filePathURL"), "fileSystemRepresentation");
        if (path && !lstat(path, &actual) && expected.st_dev == actual.st_dev &&
            expected.st_ino == actual.st_ino) result = ref;
    }
    close(fd);
    return result;
}

// Obtain an item before dropping the old one. A rejected URL or expired
// selection should not interrupt current playback.
static uint32_t load(Player *p, uint32_t method, const uint8_t *data, uint64_t len) {
    id url = NULL;
    BOOL scoped = 0;
    if (method == 1) {
        if (!len || len > 16384 || memchr(data, 0, len)) return 1;
        id text = SEND0(id, make_nsstring(data, len), "autorelease");
        if (!text) return 1;
        url = SEND2(id, objc_getClass("NSURL"), "URLWithString:encodingInvalidCharacters:", id, text, BOOL, 0);
        if (!web_url(url, 0)) return 1;
    } else if (method == 13) {
        url = media_resource(data, len);
        if (!url) return 2;
    } else {
        if (len != 8) return 1;
        uint32_t pair[2], writable = 0;
        memcpy(pair, data, 8);
        url = hdarw_copy_selected_url(p->window_id, pair[0], pair[1], &writable);
        SEND0(void, url, "autorelease");
        if (!url || writable) return 2;
        scoped = SEND0(BOOL, url, "startAccessingSecurityScopedResource");
    }
    // Local playback is restricted to self-contained media. A remote
    // playlist must never cause the player to open a local file.
    uint64_t mask = method == 1 ? 1 /* ForbidRemoteReferenceToLocal */ : 0xffff /* ForbidAll */;
    id restriction = SEND1(id, objc_getClass("NSNumber"), "numberWithUnsignedInteger:", uint64_t, mask);
    id options = SEND2(id, objc_getClass("NSDictionary"), "dictionaryWithObject:forKey:",
                       id, restriction, id, ns("AVURLAssetReferenceRestrictionsKey"));
    id asset = SEND2(id, objc_getClass("AVURLAsset"), "URLAssetWithURL:options:", id, url, id, options);
    id item = asset && SEND0(uint64_t, asset, "referenceRestrictions") == mask
        ? SEND1(id, objc_getClass("AVPlayerItem"), "playerItemWithAsset:", id, asset) : NULL;
    if (!item) {
        if (scoped) SEND0(void, url, "stopAccessingSecurityScopedResource");
        return 3;
    }
    unload(p);
    if (scoped) p->scoped = SEND0(id, url, "retain");
    p->item = SEND0(id, item, "retain");
    if (p->output) SEND1(void, item, "addOutput:", id, p->output);
    p->end = item_notification(p, "AVPlayerItemDidPlayToEndTimeNotification", 0);
    p->failure = item_notification(p, "AVPlayerItemFailedToPlayToEndTimeNotification", 1);
    observe(p, p->item, "status", 1);
    SEND1(void, p->player, "replaceCurrentItemWithPlayerItem:", id, item);
    return 0;
}

static void video_call(void *user, uint64_t ticket, uint32_t method, const uint8_t *data, uint64_t len) {
    Player *p = user;
    uint32_t result = 0;
    if (method == 1 || method == 2 || method == 13) {
        result = load(p, method, data, len);
    } else if (method < 3 || method > 12) {
        result = HIRSEL_PLUGIN_UNSUPPORTED;
    } else if (len != (method >= 5 && method <= 7 ? 4u : method == 8 || method == 9 ? 1u : 0u)) {
        result = 1;
    } else if (method <= 5 && !p->item) {
        result = 3;
    } else {
        switch (method) {
            case 3: SEND0(void, p->player, "play"); break;
            case 4: SEND0(void, p->player, "pause"); break;
            case 5: {
                uint32_t ms;
                memcpy(&ms, data, 4);
                SEND1(void, p->player, "seekToTime:", CMTime, CMTimeMake(ms, 1000));
                break;
            }
            case 6: case 7: {
                float value;
                memcpy(&value, data, 4);
                if (method == 6 && value >= 0 && value <= 1)
                    SEND1(void, p->player, "setVolume:", float, value);
                else if (method == 7 && value >= 0.25f && value <= 4) {
                    SEND1(void, p->player, "setDefaultRate:", float, value);
                    if (SEND0(float, p->player, "rate") != 0)
                        SEND1(void, p->player, "setRate:", float, value);
                } else result = 1;
                break;
            }
            case 8: case 9:
                if (*data > 1) result = 1;
                else if (method == 8) SEND1(void, p->player, "setMuted:", BOOL, *data);
                else p->loop = *data;
                break;
            case 10: snapshot(p, 0, ticket); return;
            case 11: unload(p); break;
            case 12: {
                if (!p->output || !p->item) { result = 3; break; }
                CMTime time = SEND0(CMTime, p->item, "currentTime");
                uint8_t published = 0;
                if (SEND1(BOOL, p->output, "hasNewPixelBufferForItemTime:", CMTime, time)) {
                    void *buf = SEND2(void *, p->output, "copyPixelBufferForItemTime:itemTimeForDisplay:",
                                      CMTime, time, CMTime *, NULL);
                    if (buf) {
                        published = hdarw_plugin_frame(p->token, buf);
                        CVBufferRelease(buf);
                        if (!published) { result = 4; break; }
                    }
                }
                hdarw_plugin_reply(ticket, 0, &published, 1);
                return;
            }
        }
    }
    hdarw_plugin_reply(ticket, result, NULL, 0);
}

static uint32_t install_video(uint32_t window_id, uint32_t channel, const uint8_t *options, uint64_t len) {
    if (len != 1 || *options > 4) return 0;
    BOOL texture = *options == 4;
    Class cls = objc_getClass(texture ? "AVPlayerItemVideoOutput" : "AVPlayerView");
    if (!cls || !video_observer()) return 0;
    Player *p = calloc(1, sizeof(*p));
    if (!p) return 0;
    p->window_id = window_id;
    if (texture) {
        id format = SEND1(id, objc_getClass("NSNumber"), "numberWithUnsignedInt:", uint32_t, 0x42475241);
        id attrs = SEND0(id, objc_getClass("NSMutableDictionary"), "dictionary");
        id yes = SEND1(id, objc_getClass("NSNumber"), "numberWithBool:", BOOL, 1);
        id surface = SEND0(id, objc_getClass("NSDictionary"), "dictionary");
        SEND2(void, attrs, "setObject:forKey:", id, format, id, kCVPixelBufferPixelFormatTypeKey);
        SEND2(void, attrs, "setObject:forKey:", id, yes, id, kCVPixelBufferMetalCompatibilityKey);
        SEND2(void, attrs, "setObject:forKey:", id, surface, id, kCVPixelBufferIOSurfacePropertiesKey);
        p->output = SEND1(id, SEND0(id, cls, "alloc"), "initWithPixelBufferAttributes:", id, attrs);
    } else p->view = SEND0(id, cls, "new");
    p->player = SEND0(id, objc_getClass("AVPlayer"), "new");
    if (p->player && (p->view || p->output)) {
        SEND1(void, p->view, "setControlsStyle:", int64_t, *options);
        SEND1(void, p->view, "setPlayer:", id, p->player);
        HirselPluginV1 plugin = {p, p->view, video_call, NULL, video_dispose};
        p->token = hdarw_register_plugin_v1(window_id, channel, &plugin);
    }
    if (!p->token) { video_dispose(p); return 0; }
    p->next = players;
    players = p;
    observe(p, p->player, "timeControlStatus", 1);
    return 1;
}

uint32_t hdarv_register(void) {
    return hdarw_register_factory_v1(install_video);
}
