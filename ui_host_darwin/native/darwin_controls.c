// Ready-made AppKit controls using the same API as third-party views.
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "hdarc_abi.h"
#include "darwin_objc.h"
#include "hirsel_plugin.h"
#define PAYLOAD_LIMIT HIRSEL_PLUGIN_MAX_BYTES
#include "darwin_wire.h"

HIRSEL_ABI_TEXT

enum { BUTTON = 1, CHECK, SWITCH, SEARCH, FIELD, SLIDER, POPUP, SEGMENTS, DATE, FORM };
enum { CLICK = 1, CHECKED, TEXT, NUMBER, INDEX, SECONDS };
static const uint32_t values[] = {0, CLICK, CHECKED, CHECKED, TEXT, TEXT, NUMBER, INDEX, INDEX, SECONDS, TEXT};

extern id const NSTextContentTypeUsername, NSTextContentTypePassword, NSTextContentTypeNewPassword;
extern id const NSTextContentTypeOneTimeCode, NSTextContentTypeEmailAddress, NSTextContentTypeName;
extern id const NSTextContentTypeGivenName, NSTextContentTypeFamilyName, NSTextContentTypeTelephoneNumber;
extern id const NSTextContentTypePostalCode, NSTextContentTypeFullStreetAddress, NSTextContentTypeCountryName;

typedef struct Control {
    struct Control *next;
    id view;
    uint64_t token;
    uint32_t kind;
} Control;
static Control *controls;
static id target;

static void emit(Control *c, uint32_t topic, uint64_t ticket) {
    WireOut out = {.ok = 1};
    id v = c->view;
    out_u32(&out, values[c->kind]);
    switch (c->kind) {
        case CHECK: case SWITCH: out_u32(&out, SEND0(int64_t, v, "state") == 1); break;
        case SEARCH: case FIELD: case FORM: out_nsstring(&out, SEND0(id, v, "stringValue")); break;
        case SLIDER: {
            float value = SEND0(float, v, "floatValue");
            out_bytes(&out, &value, sizeof value);
            break;
        }
        case POPUP: out_u32(&out, (uint32_t)SEND0(int64_t, v, "indexOfSelectedItem")); break;
        case SEGMENTS: out_u32(&out, (uint32_t)SEND0(int64_t, v, "selectedSegment")); break;
        case DATE: {
            double seconds = SEND0(double, SEND0(id, v, "dateValue"), "timeIntervalSince1970");
            out_bytes(&out, &seconds, sizeof seconds);
            break;
        }
    }
    if (ticket) {
        if (out.ok) hdarw_plugin_reply(ticket, 0, out.p, out.len);
        else hdarw_plugin_reply(ticket, HIRSEL_PLUGIN_OVERFLOW, NULL, 0);
    } else if (out.ok) hdarw_plugin_event(c->token, topic, out.p, out.len);
    free(out.p);
}

static void action(id self, SEL sel, id sender) {
    (void)self;
    BOOL editing = sel == sel_registerName("controlTextDidChange:");
    id view = editing ? SEND0(id, sender, "object") : sender;
    for (Control *c = controls; c; c = c->next) {
        if (c->view != view) continue;
        if (c->kind == FORM) {
            if (!editing) hdarw_plugin_event(c->token, 3, NULL, 0);
            return;
        }
        emit(c, editing ? 2 : 1, 0);
        return;
    }
}

static id action_target(void) {
    if (!target) {
        Class cls = objc_allocateClassPair(objc_getClass("NSObject"), "hdarc_HirselControlTarget", 0);
        if (!cls) return NULL;
        class_addMethod(cls, sel_registerName("changed:"), (IMP)action, "v@:@");
        class_addMethod(cls, sel_registerName("controlTextDidChange:"), (IMP)action, "v@:@");
        objc_registerClassPair(cls);
        target = SEND0(id, cls, "new");
    }
    return target;
}

static float number(WireIn *in) {
    uint32_t bits = wire_u32(in);
    float value;
    memcpy(&value, &bits, sizeof value);
    if (!isfinite(value)) in->ok = 0;
    return value;
}

static id date(WireIn *in) {
    uint64_t bits = wire_u32(in);
    bits |= (uint64_t)wire_u32(in) << 32;
    double seconds;
    memcpy(&seconds, &bits, sizeof seconds);
    // Gregorian years 1 through 9999.
    if (!in->ok || !isfinite(seconds) || seconds < -62135596800.0 || seconds >= 253402300800.0) return NULL;
    return SEND1(id, objc_getClass("NSDate"), "dateWithTimeIntervalSince1970:", double, seconds);
}

static BOOL complete(WireIn *in) { return in->ok && in->at == in->end; }

static BOOL update(Control *c, uint32_t method, WireIn *in) {
    id v = c->view;
    if (method == 1) {
        uint32_t enabled = wire_u32(in);
        if (!complete(in) || enabled > 1) return 0;
        SEND1(void, v, "setEnabled:", BOOL, enabled);
        return 1;
    }
    if (method == 2) {
        id label = wire_text(in);
        if (!complete(in)) return 0;
        SEND1(void, v, "setAccessibilityLabel:", id, label);
        return 1;
    }
    if (wire_u32(in) != values[c->kind]) return 0;
    switch (c->kind) {
        case CHECK: case SWITCH: {
            uint32_t checked = wire_u32(in);
            if (!complete(in) || checked > 1) return 0;
            SEND1(void, v, "setState:", int64_t, checked);
            break;
        }
        case SEARCH: case FIELD: case FORM: {
            id text = wire_text(in);
            if (!complete(in)) return 0;
            SEND1(void, v, "setStringValue:", id, text);
            break;
        }
        case SLIDER: {
            float value = number(in);
            if (!complete(in) || value < SEND0(double, v, "minValue") || value > SEND0(double, v, "maxValue")) return 0;
            SEND1(void, v, "setFloatValue:", float, value);
            break;
        }
        case POPUP: case SEGMENTS: {
            uint32_t index = wire_u32(in);
            BOOL popup = c->kind == POPUP;
            if (!complete(in) || index >= SEND0(int64_t, v, popup ? "numberOfItems" : "segmentCount")) return 0;
            SEND1(void, v, popup ? "selectItemAtIndex:" : "setSelectedSegment:", int64_t, index);
            break;
        }
        case DATE: {
            id value = date(in);
            if (!complete(in) || !value) return 0;
            SEND1(void, v, "setDateValue:", id, value);
            break;
        }
        default: return 0;
    }
    return 1;
}

static void control_call(void *user, uint64_t ticket, uint32_t method, const uint8_t *data, uint64_t len) {
    Control *c = user;
    if (method == 4 && !len) { emit(c, 0, ticket); return; }
    WireIn in = {data, 0, len, 1};
    uint32_t status = method < 1 || method > 4 ? HIRSEL_PLUGIN_UNSUPPORTED :
                      method == 4 || !update(c, method, &in) ? 1 : 0;
    hdarw_plugin_reply(ticket, status, NULL, 0);
}

static void control_dispose(void *user) {
    Control *c = user;
    Control **ptr = &controls;
    while (*ptr && *ptr != c) ptr = &(*ptr)->next;
    if (*ptr) *ptr = c->next;
    SEND1(void, c->view, "setTarget:", id, NULL);
    SEND1(void, c->view, "setAction:", SEL, NULL);
    if (c->kind == FIELD || c->kind == SEARCH) SEND1(void, c->view, "setDelegate:", id, NULL);
    if (c->kind == FORM) SEND1(void, c->view, "setStringValue:", id, ns(""));
    SEND0(void, c->view, "release");
    free(c);
}

static id build(uint32_t kind, WireIn *in) {
    id view = NULL;
    switch (kind) {
        case BUTTON: case CHECK: case SWITCH: {
            id title = kind != SWITCH ? wire_text(in) : NULL;
            uint32_t checked = kind == BUTTON ? 0 : wire_u32(in);
            if (!complete(in) || checked > 1) return NULL;
            if (kind == SWITCH) view = SEND0(id, objc_getClass("NSSwitch"), "new");
            else {
                const char *name = kind == BUTTON ? "buttonWithTitle:target:action:" : "checkboxWithTitle:target:action:";
                id button = SEND3(id, objc_getClass("NSButton"), name, id, title, id, NULL, SEL, NULL);
                view = SEND0(id, button, "retain");
            }
            if (kind != BUTTON) SEND1(void, view, "setState:", int64_t, checked);
            break;
        }
        case FORM: {
            uint32_t hint = wire_u32(in);
            id placeholder = wire_text(in);
            id const types[] = {NULL, NSTextContentTypeUsername, NSTextContentTypePassword,
                NSTextContentTypeNewPassword, NSTextContentTypeOneTimeCode, NSTextContentTypeEmailAddress,
                NSTextContentTypeName, NSTextContentTypeGivenName, NSTextContentTypeFamilyName,
                NSTextContentTypeTelephoneNumber, NSTextContentTypePostalCode,
                NSTextContentTypeFullStreetAddress, NSTextContentTypeCountryName};
            if (!complete(in) || !hint || hint >= sizeof types / sizeof types[0]) return NULL;
            const char *name = hint >= 2 && hint <= 4 ? "NSSecureTextField" : "NSTextField";
            view = SEND0(id, objc_getClass(name), "new");
            SEND1(void, view, "setPlaceholderString:", id, placeholder);
            SEND1(void, view, "setContentType:", id, types[hint]);
            break;
        }
        case SEARCH: case FIELD: {
            id hint = wire_text(in);
            id text = wire_text(in);
            if (!complete(in)) return NULL;
            view = SEND0(id, objc_getClass(kind == SEARCH ? "NSSearchField" : "NSTextField"), "new");
            SEND1(void, view, "setPlaceholderString:", id, hint);
            SEND1(void, view, "setStringValue:", id, text);
            SEND1(void, view, "setDelegate:", id, target);
            if (kind == SEARCH) SEND1(void, view, "setSendsWholeSearchString:", BOOL, 1);
            break;
        }
        case SLIDER: {
            float lo = number(in);
            float hi = number(in);
            float value = number(in);
            if (!complete(in) || lo >= hi || value < lo || value > hi) return NULL;
            view = SEND0(id, objc_getClass("NSSlider"), "new");
            SEND1(void, view, "setMinValue:", double, lo);
            SEND1(void, view, "setMaxValue:", double, hi);
            SEND1(void, view, "setFloatValue:", float, value);
            SEND1(void, view, "setContinuous:", BOOL, 1);
            break;
        }
        case POPUP: case SEGMENTS: {
            uint32_t index = wire_u32(in);
            uint32_t count = wire_u32(in);
            if (!in->ok || index >= count || count > (kind == POPUP ? 512u : 32u)) return NULL;
            id items = SEND0(id, objc_getClass("NSMutableArray"), "array");
            for (uint32_t i = 0; i < count; ++i) {
                id label = wire_text(in);
                if (!in->ok || !SEND0(uint64_t, label, "length") ||
                    (kind == POPUP && SEND1(BOOL, items, "containsObject:", id, label))) return NULL;
                SEND1(void, items, "addObject:", id, label);
            }
            if (!complete(in)) return NULL;
            if (kind == POPUP) {
                view = SEND0(id, objc_getClass("NSPopUpButton"), "new");
                SEND1(void, view, "addItemsWithTitles:", id, items);
                SEND1(void, view, "selectItemAtIndex:", int64_t, index);
            } else {
                view = SEND0(id, objc_getClass("NSSegmentedControl"), "new");
                SEND1(void, view, "setSegmentCount:", int64_t, count);
                for (uint32_t i = 0; i < count; ++i)
                    SEND2(void, view, "setLabel:forSegment:", id, array_at(items, i), int64_t, i);
                SEND1(void, view, "setSelectedSegment:", int64_t, index);
            }
            break;
        }
        case DATE: {
            id value = date(in);
            uint32_t include_time = wire_u32(in);
            if (!complete(in) || !value || include_time > 1) return NULL;
            view = SEND0(id, objc_getClass("NSDatePicker"), "new");
            SEND1(void, view, "setDatePickerElements:", uint64_t, include_time ? 0xec : 0xe0);
            SEND1(void, view, "setDateValue:", id, value);
            break;
        }
        default: break;
    }
    return view;
}

static uint32_t install_controls(uint32_t window_id, uint32_t channel, const uint8_t *options, uint64_t len) {
    WireIn in = {options, 0, len, 1};
    uint32_t kind = wire_u32(&in);
    if (!in.ok || !action_target()) return 0;
    Control *c = calloc(1, sizeof(*c));
    if (!c) return 0;
    c->kind = kind;
    c->view = build(kind, &in);
    if (!c->view) { free(c); return 0; }
    SEND1(void, c->view, "setTarget:", id, target);
    SEND1(void, c->view, "setAction:", SEL, sel_registerName("changed:"));
    HirselPluginV1 plugin = {c, c->view, control_call, NULL, control_dispose};
    c->token = hdarw_register_plugin_v1(window_id, channel, &plugin);
    if (!c->token) { control_dispose(c); return 0; }
    c->next = controls;
    controls = c;
    return 1;
}

uint32_t hdarc_register(void) {
    return hdarw_register_factory_v1(install_controls);
}
