// PDFKit and QuickLookUI for Hirsel surface nodes. A selected URL can
// only originate in the owning window's current Open panel event batch.
#include <stdlib.h>
#include "hdarvi_abi.h"
#include "darwin_assets.h"
#include "darwin_scope.h"

HIRSEL_ABI_TEXT

#define PDF_LIMIT (64u * 1024u * 1024u)
extern id hdarw_copy_selected_url(uint32_t, uint32_t, uint32_t, uint32_t *);

typedef struct Viewer {
    struct Viewer *next;
    uint64_t token, pending;
    uint32_t window;
    id view;
    ScopedItem *item;
    BOOL quick;
} Viewer;

static Viewer *viewers;
static id delegate;
static IMP pdf_draw;

// PDFKit can draw tiles on a worker after the view has changed documents.
// PDFPage.document is weak. Only draw an attached page, and keep its document
// alive for the duration of the draw. Never touch the UI-thread viewer list here.
static void draw_page(id view, SEL op, id page, void *context) {
    id document = SEND0(id, page, "document");
    if (!document) return;
    SEND0(void, document, "retain");
    ((void (*)(id, SEL, id, void *))pdf_draw)(view, op, page, context);
    SEND0(void, document, "release");
}

static Class pdf_view_class(void) {
    static Class view;
    if (view) return view;
    Class base = objc_getClass("PDFView");
    SEL draw = sel_registerName("drawPage:toContext:");
    if (!base) return NULL;
    pdf_draw = SEND1(IMP, base, "instanceMethodForSelector:", SEL, draw);
    if (!pdf_draw) return NULL;
    Class cls = objc_allocateClassPair(base, "hdarvi_PDFView", 0);
    if (!cls || !class_addMethod(cls, draw, (IMP)draw_page, "v@:@^{CGContext=}")) return NULL;
    objc_registerClassPair(cls);
    view = cls;
    return cls;
}

static Viewer *viewer_for(id view) {
    for (Viewer *v = viewers; v; v = v->next) if (v->view == view) return v;
    return NULL;
}

static BOOL position(id view, uint32_t pair[2]) {
    id document = SEND0(id, view, "document");
    id page = SEND0(id, view, "currentPage");
    uint64_t n = SEND0(uint64_t, document, "pageCount");
    if (!n || n > UINT32_MAX) return 0;
    uint64_t index = page ? SEND1(uint64_t, document, "indexForPage:", id, page) : 0;
    if (index >= n) return 0;
    pair[0] = (uint32_t)index;
    pair[1] = (uint32_t)n;
    return 1;
}

static void page_changed(id self, SEL op, id note) {
    (void)self; (void)op;
    Viewer *v = viewer_for(SEND0(id, note, "object"));
    uint32_t pair[2];
    if (v && position(v->view, pair)) hdarw_plugin_event(v->token, 1, (const uint8_t *)pair, sizeof pair);
}

// Intercept the default NSWorkspace handoff. Expose eligible links as
// requests only. Remote GoTo and file links never grant access to a path.
static void link_clicked(id self, SEL op, id view, id url) {
    (void)self; (void)op;
    Viewer *v = viewer_for(view);
    if (!v || !web_url(url, 1)) return;
    const char *text = SEND0(const char *, SEND0(id, url, "absoluteString"), "UTF8String");
    if (text && strlen(text) <= 16384) hdarw_plugin_event(v->token, 2, (const uint8_t *)text, strlen(text));
}

static void print_requested(id self, SEL op, id view) {
    (void)self; (void)op;
    Viewer *v = viewer_for(view);
    if (v) hdarw_plugin_event(v->token, 3, NULL, 0);
}

static void no_remote(id self, SEL op, id view, id action) {
    (void)self; (void)op; (void)view; (void)action;
}

static id pdf_delegate(void) {
    if (delegate) return delegate;
    Class cls = objc_allocateClassPair(objc_getClass("NSObject"), "hdarvi_PDFDelegate", 0);
    if (!cls) return NULL;
    class_addMethod(cls, sel_registerName("hdarviPageChanged:"), (IMP)page_changed, "v@:@");
    class_addMethod(cls, sel_registerName("PDFViewWillClickOnLink:withURL:"), (IMP)link_clicked, "v@:@@");
    class_addMethod(cls, sel_registerName("PDFViewPerformPrint:"), (IMP)print_requested, "v@:@");
    class_addMethod(cls, sel_registerName("PDFViewOpenPDF:forRemoteGoToAction:"), (IMP)no_remote, "v@:@@");
    objc_registerClassPair(cls);
    delegate = SEND0(id, cls, "new");
    return delegate;
}

static uint32_t set_pdf(Viewer *v, id data) {
    if (!data || !SEND0(uint64_t, data, "length")) return 1;
    id doc = SEND1(id, SEND0(id, objc_getClass("PDFDocument"), "alloc"), "initWithData:", id, data);
    uint32_t status = 1;
    if (doc && !SEND0(BOOL, doc, "isLocked") && SEND0(uint64_t, doc, "pageCount")) {
        SEND1(void, v->view, "setDocument:", id, doc);
        SEND1(void, v->view, "setAutoScales:", BOOL, 1);
        status = 0;
    }
    SEND0(void, doc, "release");
    return status;
}

static void clear(Viewer *v) {
    if (v->quick) {
        SEND1(void, v->view, "setPreviewItem:", id, NULL);
        if (v->item) finish_item(v->item);
        v->item = NULL;
    } else SEND1(void, v->view, "setDocument:", id, NULL);
}

// Work on an already-open descriptor. The main thread alone dereferences
// the viewer and balances the file scope, even after cancellation/close.
static void load_fd(Viewer *v, uint64_t ticket, int fd, ScopedItem *item) {
    v->pending = ticket;
    uint64_t token = v->token;
    void (^read_data)(void) = ^{
        void *pool = objc_autoreleasePoolPush();
        struct stat st;
        id buffer = NULL;
        uint32_t status = 2;
        if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0) {
            if (st.st_size > PDF_LIMIT) status = HIRSEL_PLUGIN_OVERFLOW;
            else {
                uint64_t n = (uint64_t)st.st_size;
                buffer = SEND1(id, SEND0(id, objc_getClass("NSMutableData"), "alloc"), "initWithLength:", uint64_t, n);
                if (buffer && read_item(fd, SEND0(uint8_t *, buffer, "mutableBytes"), n) == (int64_t)n) status = 0;
            }
        }
        void (^deliver)(void) = ^{
            if (item) finish_item(item); else close(fd);
            for (Viewer *live = viewers; live; live = live->next) {
                if (live->token != token || live->pending != ticket) continue;
                live->pending = 0;
                hdarw_plugin_reply(ticket, status ? status : set_pdf(live, buffer), NULL, 0);
                break;
            }
            SEND0(void, buffer, "release");
        };
        SEND1(void, SEND0(id, objc_getClass("NSOperationQueue"), "mainQueue"), "addOperationWithBlock:", id, (id)deliver);
        objc_autoreleasePoolPop(pool);
    };
    static id queue;
    if (!queue) {
        queue = SEND0(id, objc_getClass("NSOperationQueue"), "new");
        SEND1(void, queue, "setMaxConcurrentOperationCount:", int64_t, 2);
    }
    SEND1(void, queue, "addOperationWithBlock:", id, (id)read_data);
}

static uint32_t preview_selection(Viewer *v, ScopedItem *file) {
    if (!file) return 2;
    id ref = SEND0(id, file->url, "fileReferenceURL");
    if (!ref || !same_item(file)) { finish_item(file); return 2; }
    SEND1(void, v->view, "setPreviewItem:", id, ref);
    if (v->item) finish_item(v->item);
    v->item = file;
    return 0;
}

static void invoke(void *user, uint64_t ticket, uint32_t method, const uint8_t *data, uint64_t len) {
    Viewer *v = user;
    uint32_t status = 1;
    if (v->pending) status = 3;
    else if (method == 4 && !len) { clear(v); status = 0; }
    else if (method == 2 && len == 8) {
        uint32_t request[2], writable = 0;
        memcpy(request, data, 8);
        id url = hdarw_copy_selected_url(v->window, request[0], request[1], &writable);
        if (writable) { SEND0(void, url, "release"); url = NULL; }
        ScopedItem *file = open_item(url, 0, 0, 0);
        if (v->quick) status = preview_selection(v, file);
        else if (file) { load_fd(v, ticket, file->fd, file); return; }
        else status = 2;
    } else if (v->quick) status = HIRSEL_PLUGIN_UNSUPPORTED;
    else if (method == 1) status = set_pdf(v, data_of(data, len));
    else if (method == 3) {
        int fd = open_asset(data, len);
        if (fd >= 0) { load_fd(v, ticket, fd, NULL); return; }
        status = 2;
    } else if (method == 7 && len == 4) {
        uint32_t index;
        memcpy(&index, data, 4);
        id doc = SEND0(id, v->view, "document");
        if (index < SEND0(uint64_t, doc, "pageCount")) {
            id page = SEND1(id, doc, "pageAtIndex:", uint64_t, index);
            if (page) { SEND1(void, v->view, "goToPage:", id, page); status = 0; }
        }
    } else if (!len && SEND0(id, v->view, "document")) {
        status = 0;
        switch (method) {
            case 5: SEND1(void, v->view, "goToNextPage:", id, NULL); break;
            case 6: SEND1(void, v->view, "goToPreviousPage:", id, NULL); break;
            case 8: SEND1(void, v->view, "zoomIn:", id, NULL); break;
            case 9: SEND1(void, v->view, "zoomOut:", id, NULL); break;
            case 10: SEND1(void, v->view, "setAutoScales:", BOOL, 1); break;
            case 11: {
                uint32_t pair[2];
                if (position(v->view, pair)) {
                    hdarw_plugin_reply(ticket, 0, (const uint8_t *)pair, sizeof pair);
                    return;
                }
                status = 2;
                break;
            }
            default: status = HIRSEL_PLUGIN_UNSUPPORTED;
        }
    }
    hdarw_plugin_reply(ticket, status, NULL, 0);
}

static void cancel(void *user, uint64_t ticket) {
    Viewer *v = user;
    if (v->pending == ticket) v->pending = 0;
}

static void dispose(void *user) {
    Viewer *v = user;
    Viewer **link = &viewers;
    while (*link && *link != v) link = &(*link)->next;
    if (*link) *link = v->next;
    if (v->quick) {
        SEND0(void, v->view, "close");
        if (v->item) finish_item(v->item);
    } else if (v->view) {
        id center = SEND0(id, objc_getClass("NSNotificationCenter"), "defaultCenter");
        SEND3(void, center, "removeObserver:name:object:", id, delegate, id, ns("PDFViewChangedPage"), id, v->view);
        SEND1(void, v->view, "setDelegate:", id, NULL);
    }
    SEND0(void, v->view, "release");
    free(v);
}

static uint32_t install(uint32_t win, uint32_t channel, BOOL quick) {
    Class cls = quick ? objc_getClass("QLPreviewView") : pdf_view_class();
    if (!cls || (!quick && !pdf_delegate())) return 0;
    Viewer *v = calloc(1, sizeof(*v));
    if (!v) return 0;
    v->window = win;
    v->quick = quick;
    CGRect frame = {{0, 0}, {400, 300}};
    v->view = SEND1(id, SEND0(id, cls, "alloc"), "initWithFrame:", CGRect, frame);
    if (v->view) {
        if (quick) {
            SEND1(void, v->view, "setShouldCloseWithWindow:", BOOL, 0);
            SEND1(void, v->view, "setAutostarts:", BOOL, 0);
        } else {
            SEND1(void, v->view, "setDelegate:", id, delegate);
            id center = SEND0(id, objc_getClass("NSNotificationCenter"), "defaultCenter");
            MSG4(void, center, sel_registerName("addObserver:selector:name:object:"), id, delegate,
                 SEL, sel_registerName("hdarviPageChanged:"), id, ns("PDFViewChangedPage"), id, v->view);
        }
        HirselPluginV1 plugin = {v, v->view, invoke, cancel, dispose};
        v->token = hdarw_register_plugin_v1(win, channel, &plugin);
    }
    if (!v->token) { dispose(v); return 0; }
    v->next = viewers;
    viewers = v;
    return 1;
}

static uint32_t pdf(uint32_t win, uint32_t channel, const uint8_t *options, uint64_t len) {
    (void)options;
    return !len && install(win, channel, 0);
}
static uint32_t quick_look(uint32_t win, uint32_t channel, const uint8_t *options, uint64_t len) {
    (void)options;
    return !len && install(win, channel, 1);
}

uint32_t hdarvi_pdf(void) { return hdarw_register_factory_v1(pdf); }
uint32_t hdarvi_quick_look(void) { return hdarw_register_factory_v1(quick_look); }
