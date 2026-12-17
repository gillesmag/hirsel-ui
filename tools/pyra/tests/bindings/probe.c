// The generated header declares a typed callback for every method.
#include "probe_abi.h"
#include "probe_api.h"
HIRSEL_ABI_TEXT

static void probe_api_on_round_trip(void *user, uint64_t ticket, probe_api_round_trip_args input) {
    uint64_t token = *(uint64_t *)user;
    probe_api_emit_updated(token, (probe_api_updated_event){input.title, input.count});
    probe_api_reply_round_trip(ticket, (probe_api_round_trip_result){
        input.enabled, input.count, input.offset, input.sequence,
        input.fraction, input.time, input.title, input.payload
    });
}

static void probe_api_on_ping(void *user, uint64_t ticket) {
    probe_api_emit_done(*(uint64_t *)user);
    probe_api_reply_ping(ticket);
}

static void probe_api_on_too_large(void *user, uint64_t ticket) {
    (void)user;
    probe_api_reply_too_large(ticket, (probe_api_too_large_result){ns("oversized")});
}

static uint32_t install(uint32_t window, uint32_t channel, const uint8_t *options, uint64_t len) {
    (void)options;
    if (len) return 0;
    uint64_t *token = malloc(sizeof(*token));
    if (!token) return 0;
    HirselPluginV1 plugin = {.user = token, .invoke = probe_api_invoke, .dispose = free};
    *token = hdarw_register_plugin_v1(window, channel, &plugin);
    if (*token) return 1;
    free(token);
    return 0;
}

uint32_t probe_register(void) {
    return hdarw_register_factory_v1(install);
}
