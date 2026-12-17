// Public native plugin API v1 for a pinned, statically linked foreign archive.
// No Hirsel callback or raw window or view pointer crosses the Hirsel FFI.
// See docs/macos-plugins.md. Only factory registration and reply are
// thread safe. The AppKit host calls each factory on the initial thread.
#ifndef HIRSEL_DARWIN_PLUGIN_H
#define HIRSEL_DARWIN_PLUGIN_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define HIRSEL_PLUGIN_MAX_BYTES (1024u * 1024u)
#define HIRSEL_PLUGIN_SUCCESS 0u
#define HIRSEL_PLUGIN_UNSUPPORTED UINT32_MAX
#define HIRSEL_PLUGIN_CANCELLED (UINT32_MAX - 1u)
#define HIRSEL_PLUGIN_OVERFLOW (UINT32_MAX - 2u)
// Other nonzero statuses are application-defined error codes.

typedef struct {
    void *user;
    // Optional unattached NSView. The host retains it until disposal.
    void *view;
    // Arguments are borrowed only until invoke returns. A ticket identifies
    // this invocation even after the caller reuses its request id.
    void (*invoke)(void *user, uint64_t ticket, uint32_t method, const uint8_t *data, uint64_t size);
    // Optional. The host invalidates the ticket before calling cancel.
    void (*cancel)(void *user, uint64_t ticket);
    // Called exactly once after a successful registration ends. Stop
    // observers here. Do not retain or use the user pointer after this.
    void (*dispose)(void *user);
} HirselPluginV1;

// Register immutable, statically linked code. Returns the same nonzero
// handle on repeat registration. Options are borrowed for this call only.
// A factory returns 1 after registering the requested plugin, 0 on failure.
// If it fails after registration the host disposes the new descriptor.
typedef uint32_t (*HirselPluginFactoryV1)(uint32_t window_id, uint32_t channel,
                                         const uint8_t *options, uint64_t size);
uint32_t hdarw_register_factory_v1(HirselPluginFactoryV1 factory);

// Copies the descriptor. Returns a nonzero event token on success. On
// failure, the caller retains ownership. Channel zero is reserved.
uint64_t hdarw_register_plugin_v1(uint32_t window_id, uint32_t channel, const HirselPluginV1 *plugin);

// Borrow the plugin's NSWindow on the initial thread for presentation.
// Never store this pointer. Query the live token at the point of use.
void *hdarw_plugin_window(uint64_t token);

// Optionally handle one custom reverse-domain URL scheme per plugin.
// The scheme is copied. The NSURL is borrowed during the callback only.
// Return 1 to consume a URL, 0 to deliver the normal OpenUrl event.
// Only one live handler may own a scheme across all windows.
typedef uint32_t (*HirselPluginURLV1)(void *user, void *url);
uint32_t hdarw_plugin_url_handler_v1(uint64_t token, const char *scheme, HirselPluginURLV1 handler);

// Exactly one reply per accepted call. Copies the bytes before returning.
// Duplicates, late completions and replies for retired windows are ignored.
void hdarw_plugin_reply(uint64_t ticket, uint32_t status, const uint8_t *data, uint64_t size);

// Unsolicited events are best effort. Use replies for required completions.
// Returns zero if the token expired or the payload cannot be queued.
uint32_t hdarw_plugin_event(uint64_t token, uint32_t topic, const uint8_t *data, uint64_t size);

// Publish a completed, premultiplied 32BGRA or 420v/420f CVPixelBuffer on
// the main thread. The host retains the latest frame until consumed,
// replaced or disposed. Do not write to the buffer after publishing it.
// NULL discards any unpublished pixels (for example, on source change).
uint32_t hdarw_plugin_frame(uint64_t token, void *pixel_buffer);

#ifdef __cplusplus
}
#endif
#endif
