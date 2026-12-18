// The C plugin adapter is a normal pinned foreign archive. The optional
// Swift library is part of the signed application host. No loading by name
// or lookup of arbitrary selectors. Each factory has a separate grant.
#include <stdlib.h>
#include "happle_abi.h"
#include "darwin_objc.h"
#include "hirsel_plugin.h"

HIRSEL_ABI_TEXT

typedef struct {
    id instance;
    uint64_t token;
} Service;

static void invoke(void *user, uint64_t ticket, uint32_t method, const uint8_t *bytes, uint64_t len) {
    Service *s = user;
    id window = hdarw_plugin_window(s->token);
    // Copy the loan into an immutable NSData before entering async Swift.
    id message = data_of(bytes, len);
    if (!window || !message) {
        hdarw_plugin_reply(ticket, HIRSEL_PLUGIN_OVERFLOW, NULL, 0);
        return;
    }
    void (^reply)(uint32_t, id) = ^(uint32_t status, id result) {
        hdarw_plugin_reply(ticket, status, SEND0(const uint8_t *, result, "bytes"),
                           SEND0(uint64_t, result, "length"));
    };
    ((void (*)(id, SEL, uint32_t, uint64_t, id, id, id))(void *)objc_msgSend)(
        s->instance, sel_registerName("invoke:ticket:window:data:reply:"), method, ticket, window, message, (id)reply);
}

static void cancel(void *user, uint64_t ticket) {
    Service *s = user;
    SEND1(void, s->instance, "cancel:", uint64_t, ticket);
}

static void dispose(void *user) {
    Service *s = user;
    SEND0(void, s->instance, "invalidate");
    SEND0(void, s->instance, "release");
    free(s);
}

#if defined(GOOGLE)
static uint32_t handle_url(void *user, void *url) {
    Service *s = user;
    return SEND1(BOOL, s->instance, "handleURL:", id, url);
}
#endif

static uint32_t install(uint32_t window, uint32_t channel, Class cls) {
    if (!cls) return 0;
    Service *s = calloc(1, sizeof(*s));
    if (!s) return 0;
    s->instance = SEND0(id, cls, "new");
    if (!s->instance) { free(s); return 0; }
    HirselPluginV1 plugin = {s, NULL, invoke, cancel, dispose};
    uint64_t token = hdarw_register_plugin_v1(window, channel, &plugin);
    if (!token) { dispose(s); return 0; }
    s->token = token;
#if defined(GOOGLE)
    id scheme = SEND0(id, s->instance, "callbackScheme");
    const char *name = SEND0(const char *, scheme, "UTF8String");
    // On failure install_plugin rolls back the new registration.
    if (!name || !hdarw_plugin_url_handler_v1(token, name, handle_url)) return 0;
#endif
    void (^events)(uint32_t, id) = ^(uint32_t topic, id data) {
        hdarw_plugin_event(token, topic, SEND0(const uint8_t *, data, "bytes"), SEND0(uint64_t, data, "length"));
    };
    SEND1(void, s->instance, "startWithEvents:", id, (id)events);
    return 1;
}

#define SERVICE(name, class_name) \
    static uint32_t name(uint32_t w, uint32_t ch, const uint8_t *options, uint64_t len) { \
        (void)options; \
        return !len && install(w, ch, objc_getClass(class_name)); \
    } \
    uint32_t happle_##name##_register(void) { return hdarw_register_factory_v1(name); }

#if defined(STORE)
SERVICE(store, "happle_StoreV1")
#elif defined(KEYCHAIN)
SERVICE(keychain, "happle_KeychainV1")
#elif defined(GOOGLE)
SERVICE(google, "happle_GoogleV1")
#elif defined(PHOTOS)
SERVICE(photos, "happle_PhotosV1")
#elif defined(CAMERA)
SERVICE(camera, "happle_CameraV1")
#elif defined(MICROPHONE)
SERVICE(microphone, "happle_MicrophoneV1")
#elif defined(AUDIO)
SERVICE(audio, "happle_AudioV1")
#elif defined(SCREEN)
SERVICE(screen, "happle_ScreenCaptureV1")
#elif defined(LOCATION)
SERVICE(location, "happle_LocationV1")
#elif defined(BLUETOOTH)
SERVICE(bluetooth, "happle_BluetoothV1")
#elif defined(CONTACTS)
SERVICE(contacts, "happle_ContactsV1")
#elif defined(CALENDAR)
SERVICE(calendar, "happle_CalendarV1")
#elif defined(SPOTLIGHT)
SERVICE(spotlight, "happle_SpotlightV1")
#elif defined(ICLOUD)
SERVICE(icloud, "happle_ICloudV1")
#elif defined(HOTKEYS)
SERVICE(hotkeys, "happle_HotKeysV1")
#else
#error Missing service kind
#endif
