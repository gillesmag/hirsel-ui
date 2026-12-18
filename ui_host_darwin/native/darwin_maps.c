// Specialized MapKit surface. Keep app controls outside the map in Hirsel.
// App-supplied coordinates only. Nothing here starts a location manager.
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "hdarm_abi.h"
#include "darwin_objc.h"
#include "hirsel_plugin.h"
#define PAYLOAD_LIMIT HIRSEL_PLUGIN_MAX_BYTES
#include "darwin_wire.h"

HIRSEL_ABI_TEXT

// Same homogeneous floating-point aggregates as CLLocationCoordinate2D
// and MKCoordinateRegion on Apple Silicon.
typedef struct { double lat, lon; } Point;
typedef struct { Point center, span; } Region;
typedef struct {
    id bytes, overlays;
    float strokes[64][5];  // premultiplied RGBA and width in points
} Lines;
typedef struct Map {
    struct Map *next;
    uint64_t token;
    id view, pins;
    uint32_t ids[1024], count, style;
    Region initial;
    Lines lines;
    BOOL ready, changing;
} Map;
static Map *maps;
static id delegate;

static Map *find_map(id view) {
    for (Map *m = maps; m; m = m->next) if (m->view == view) return m;
    return NULL;
}

static BOOL valid_point(Point p) {
    return isfinite(p.lat) && isfinite(p.lon) && fabs(p.lat) <= 90 && fabs(p.lon) <= 180;
}

static BOOL valid_region(Region r) {
    return valid_point(r.center) && isfinite(r.span.lat) && isfinite(r.span.lon) &&
           r.span.lat > 0 && r.span.lat <= 180 && r.span.lon > 0 && r.span.lon <= 360;
}

static void region_changed(id self, SEL op, id view, BOOL animated) {
    (void)self; (void)op; (void)animated;
    Map *m = find_map(view);
    if (!m || m->changing || !m->ready) return;
    Region area = SEND0(Region, view, "region");
    if (valid_region(area)) hdarw_plugin_event(m->token, 1, (const uint8_t *)&area, sizeof area);
}

static void annotation_selected(id self, SEL op, id view, id item) {
    (void)self; (void)op;
    Map *m = find_map(view);
    if (!m || m->changing) return;
    id pin = SEND0(id, item, "annotation");
    if (!pin) return;
    uint64_t index = SEND1(uint64_t, m->pins, "indexOfObjectIdenticalTo:", id, pin);
    if (index < m->count) hdarw_plugin_event(m->token, 2, (const uint8_t *)&m->ids[index], 4);
}

static void map_failed(id self, SEL op, id view, id error) {
    (void)self; (void)op; (void)error;
    Map *m = find_map(view);
    if (m) hdarw_plugin_event(m->token, 3, NULL, 0);
}

static id renderer(id self, SEL op, id view, id overlay) {
    (void)self; (void)op;
    Map *m = find_map(view);
    if (!m || !m->lines.overlays) return NULL;
    uint64_t i = SEND1(uint64_t, m->lines.overlays, "indexOfObjectIdenticalTo:", id, overlay);
    if (i >= 64) return NULL;
    const float *s = m->lines.strokes[i];
    id color = MSG4(id, objc_getClass("NSColor"), sel_registerName("colorWithSRGBRed:green:blue:alpha:"),
                    CGFloat, s[0] / s[3], CGFloat, s[1] / s[3], CGFloat, s[2] / s[3], CGFloat, s[3]);
    id path = SEND1(id, SEND0(id, objc_getClass("MKPolylineRenderer"), "alloc"), "initWithPolyline:", id, overlay);
    SEND1(void, path, "setStrokeColor:", id, color);
    SEND1(void, path, "setLineWidth:", CGFloat, s[4]);
    return SEND0(id, path, "autorelease");
}

static id map_delegate(void) {
    if (delegate) return delegate;
    Class cls = objc_allocateClassPair(objc_getClass("NSObject"), "hdarm_MapDelegate", 0);
    if (!cls) return NULL;
    class_addMethod(cls, sel_registerName("mapView:regionDidChangeAnimated:"), (IMP)region_changed, "v@:@B");
    class_addMethod(cls, sel_registerName("mapView:didSelectAnnotationView:"), (IMP)annotation_selected, "v@:@@");
    class_addMethod(cls, sel_registerName("mapViewDidFailLoadingMap:withError:"), (IMP)map_failed, "v@:@@");
    class_addMethod(cls, sel_registerName("mapView:rendererForOverlay:"), (IMP)renderer, "@@:@@");
    objc_registerClassPair(cls);
    delegate = SEND0(id, cls, "new");
    return delegate;
}

static id caption(WireIn *in) {
    uint64_t start = in->at;
    id text = wire_text(in);
    if (!in->ok || in->at - start > 1028 ||
        memchr(in->p + start + 4, 0, (size_t)(in->at - start - 4))) return NULL;
    return text;
}

// Decode before mutating the map. A pan, pin edit or appearance change
// with the same path data keeps its existing MapKit objects and renderers.
static BOOL decode_lines(Map *m, WireIn *in, Lines *lines) {
    uint64_t size = in->end - in->at;
    if (!size) return 0;
    lines->bytes = data_of(in->p + in->at, size);
    if (!lines->bytes) return 0;
    if (SEND1(BOOL, m->lines.bytes, "isEqualToData:", id, lines->bytes)) {
        *lines = m->lines;
        in->at = in->end;
        return 1;
    }
    uint32_t count = wire_u32(in);
    if (!count || count > 64 || !objc_getClass("MKPolylineRenderer")) return 0;
    lines->overlays = SEND0(id, objc_getClass("NSMutableArray"), "array");
    if (!lines->overlays) return 0;
    uint32_t remaining = 16384;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t n = wire_u32(in);
        if (!in->ok || n < 2 || n > remaining || in->end - in->at < 20 + sizeof(Point) * n) return 0;
        remaining -= n;
        float *s = lines->strokes[i];
        memcpy(s, in->p + in->at, 20);
        in->at += 20;
        if (!(s[3] > 0 && s[3] <= 1 && s[4] > 0 && s[4] <= 64)) return 0;
        for (int c = 0; c < 3; ++c) if (!(s[c] >= 0 && s[c] <= s[3])) return 0;
        // Variable-length captions may leave the wire data unaligned.
        Point *points = malloc(n * sizeof(*points));
        if (!points) return 0;
        memcpy(points, in->p + in->at, n * sizeof(*points));
        in->at += n * sizeof(*points);
        for (uint32_t j = 0; j < n; ++j) {
            if (!valid_point(points[j])) { free(points); return 0; }
        }
        id path = SEND2(id, objc_getClass("MKPolyline"), "polylineWithCoordinates:count:", Point *, points, uint64_t, n);
        free(points);
        if (!path) return 0;
        SEND1(void, lines->overlays, "addObject:", id, path);
    }
    return 1;
}

static void replace_lines(Map *m, Lines lines) {
    if (lines.bytes == m->lines.bytes) return;
    if (m->lines.overlays) SEND1(void, m->view, "removeOverlays:", id, m->lines.overlays);
    SEND0(void, m->lines.overlays, "release");
    SEND0(void, m->lines.bytes, "release");
    m->lines = lines;
    if (lines.overlays) {
        SEND0(id, lines.overlays, "retain");
        SEND0(id, lines.bytes, "retain");
        SEND1(void, m->view, "addOverlays:", id, lines.overlays);
    }
}

// Decode and validate the entire model before changing the view.
static BOOL update_map(Map *m, const uint8_t *data, uint64_t len, BOOL paths) {
    if (!data || len < 44) return 0;
    Region region;
    memcpy(&region, data, sizeof region);
    WireIn in = {data, sizeof region, len, 1};
    uint32_t style = wire_u32(&in), active = wire_u32(&in), count = wire_u32(&in);
    if (!valid_region(region) || style > 2 || active > 1 || count > 1024) return 0;
    uint32_t ids[1024];
    id pins = SEND0(id, objc_getClass("NSMutableArray"), "array");
    if (!pins) return 0;
    for (uint32_t i = 0; i < count; ++i) {
        ids[i] = wire_u32(&in);
        if (!ids[i] || !in.ok || len - in.at < sizeof(Point)) return 0;
        for (uint32_t j = 0; j < i; ++j) if (ids[j] == ids[i]) return 0;
        Point point;
        memcpy(&point, data + in.at, sizeof point);
        in.at += sizeof point;
        id title = caption(&in);
        if (!title || !SEND0(uint64_t, title, "length") || !valid_point(point)) return 0;
        id subtitle = caption(&in);
        if (!subtitle) return 0;
        id pin = SEND0(id, SEND0(id, objc_getClass("MKPointAnnotation"), "new"), "autorelease");
        if (!pin) return 0;
        SEND1(void, pin, "setCoordinate:", Point, point);
        SEND1(void, pin, "setTitle:", id, title);
        SEND1(void, pin, "setSubtitle:", id, subtitle);
        SEND1(void, pins, "addObject:", id, pin);
    }
    Lines lines = {0};
    if (paths && !decode_lines(m, &in, &lines)) return 0;
    if (!in.ok || in.at != len) return 0;
    id config = NULL;
    if (!m->ready || style != m->style) {
        const char *name = style == 0 ? "MKStandardMapConfiguration" :
                           style == 1 ? "MKImageryMapConfiguration" : "MKHybridMapConfiguration";
        config = SEND0(id, SEND0(id, objc_getClass(name), "new"), "autorelease");
        if (!config) return 0;
    }
    // Keep each annotation object for the lifetime of its application
    // id. Rebuilding every annotation on a zoom, style or label change
    // would discard MapKit's selection and any open callout.
    id removed = SEND0(id, SEND0(id, m->pins, "mutableCopy"), "autorelease");
    id added = SEND0(id, objc_getClass("NSMutableArray"), "array");
    if (!added || (m->pins && !removed)) return 0;
    m->changing = 1;
    for (uint32_t i = 0; i < count; ++i) {
        id incoming = array_at(pins, i);
        id prior = NULL;
        for (uint32_t j = 0; j < m->count; ++j) {
            if (m->ids[j] == ids[i]) { prior = array_at(m->pins, j); break; }
        }
        if (!prior) {
            SEND1(void, added, "addObject:", id, incoming);
            continue;
        }
        SEND1(void, removed, "removeObjectIdenticalTo:", id, prior);
        Point point = SEND0(Point, incoming, "coordinate");
        Point old = SEND0(Point, prior, "coordinate");
        if (old.lat != point.lat || old.lon != point.lon)
            SEND1(void, prior, "setCoordinate:", Point, point);
        id title = SEND0(id, incoming, "title"), subtitle = SEND0(id, incoming, "subtitle");
        if (!SEND1(BOOL, SEND0(id, prior, "title"), "isEqualToString:", id, title))
            SEND1(void, prior, "setTitle:", id, title);
        if (!SEND1(BOOL, SEND0(id, prior, "subtitle"), "isEqualToString:", id, subtitle))
            SEND1(void, prior, "setSubtitle:", id, subtitle);
        SEND2(void, pins, "replaceObjectAtIndex:withObject:", uint64_t, i, id, prior);
    }
    if (config) SEND1(void, m->view, "setPreferredConfiguration:", id, config);
    replace_lines(m, lines);
    SEND1(void, m->view, "setScrollEnabled:", BOOL, active);
    SEND1(void, m->view, "setZoomEnabled:", BOOL, active);
    SEND1(void, m->view, "setPitchEnabled:", BOOL, active);
    SEND1(void, m->view, "setRotateEnabled:", BOOL, active);
    if (SEND0(uint64_t, removed, "count")) SEND1(void, m->view, "removeAnnotations:", id, removed);
    SEND0(void, m->pins, "release");
    m->pins = SEND0(id, pins, "copy");
    memcpy(m->ids, ids, count * sizeof(uint32_t));
    m->count = count;
    if (SEND0(uint64_t, added, "count")) SEND1(void, m->view, "addAnnotations:", id, added);
    // A changed caption or pin should not snap a user's pan back.
    if (!m->ready || memcmp(&m->initial, &region, sizeof region))
        SEND2(void, m->view, "setRegion:animated:", Region, region, BOOL, 0);
    m->initial = region;
    m->style = style;
    m->ready = 1;
    m->changing = 0;
    return 1;
}

static void invoke(void *user, uint64_t ticket, uint32_t method, const uint8_t *data, uint64_t len) {
    Map *m = user;
    uint32_t status = 1;
    if (method == 1 || method == 4) status = update_map(m, data, len, method == 4) ? 0 : 1;
    else if (method == 2 && len == 4) {
        uint32_t id_number;
        memcpy(&id_number, data, 4);
        for (uint32_t i = 0; i < m->count; ++i) {
            if (m->ids[i] == id_number) {
                SEND2(void, m->view, "selectAnnotation:animated:", id, array_at(m->pins, i), BOOL, 0);
                status = 0;
                break;
            }
        }
    } else if (method == 3 && !len && m->ready) {
        SEND2(void, m->view, "setRegion:animated:", Region, m->initial, BOOL, 0);
        status = 0;
    } else if (method == 5 && !len && m->count) {
        SEND2(void, m->view, "showAnnotations:animated:", id, m->pins, BOOL, 0);
        status = 0;
    } else if (method < 1 || method > 5) status = HIRSEL_PLUGIN_UNSUPPORTED;
    hdarw_plugin_reply(ticket, status, NULL, 0);
}

static void dispose(void *user) {
    Map *m = user;
    Map **p = &maps;
    while (*p && *p != m) p = &(*p)->next;
    if (*p) *p = m->next;
    SEND1(void, m->view, "setDelegate:", id, NULL);
    SEND0(void, m->view, "release");
    SEND0(void, m->pins, "release");
    SEND0(void, m->lines.overlays, "release");
    SEND0(void, m->lines.bytes, "release");
    free(m);
}

static uint32_t install(uint32_t win, uint32_t ch, const uint8_t *options, uint64_t len) {
    (void)options;
    Class cls = objc_getClass("MKMapView");
    if (len || !cls || !map_delegate()) return 0;
    Map *m = calloc(1, sizeof(*m));
    if (!m) return 0;
    CGRect frame = {{0, 0}, {400, 300}};
    m->view = SEND1(id, SEND0(id, cls, "alloc"), "initWithFrame:", CGRect, frame);
    if (m->view) {
        HirselPluginV1 plugin = {m, m->view, invoke, NULL, dispose};
        m->token = hdarw_register_plugin_v1(win, ch, &plugin);
    }
    if (!m->token) { dispose(m); return 0; }
    m->next = maps;
    maps = m;
    SEND1(void, m->view, "setDelegate:", id, delegate);
    return 1;
}

uint32_t hdarm_register(void) {
    return hdarw_register_factory_v1(install);
}
