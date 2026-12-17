// The Foundation-only entry points in the document and authentication
// archives must link even when there is no DarwinWin grant. When a window
// exists, the host exposes this immutable table on its registered class.
// No mutable window state or AppKit object is sent to a worker.
#pragma once
#include "darwin_objc.h"
#include "hirsel_plugin.h"

typedef struct {
    id (*copy_selection)(uint32_t, uint32_t, uint32_t, uint32_t *);
    uint32_t (*register_factory)(HirselPluginFactoryV1);
    uint64_t (*register_plugin)(uint32_t, uint32_t, const HirselPluginV1 *);
    void (*reply)(uint64_t, uint32_t, const uint8_t *, uint64_t);
    id (*copy_folder)(uint32_t, uint32_t, uint32_t);
} DarwinServicesV1;

static inline const DarwinServicesV1 *window_services(void) {
    return SEND0(const DarwinServicesV1 *, objc_getClass("hdarw_HirselView"), "hdarwServicesV1");
}
