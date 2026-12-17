// User-mediated AppKit printing. Only one print operation can be current
// on the AppKit thread. Keep its document alive until AppKit completes,
// including after the owning window closes. The delegate sees an id only.
#pragma once
#include "darwin_bitmap.h"

static id printing, print_content;
static const char *did_print = "hdarwPrintFinished:success:contextInfo:";

static void print_finished(id self, SEL cmd, id operation, BOOL success, void *owner) {
    (void)self; (void)cmd;
    if (!printing || operation != printing) return;
    DarwinWinState *st = for_id((uint32_t)(uintptr_t)owner);
    if (st && st->sheet == operation) {
        st->sheet = NULL;
        push_event(st, EV_DIALOG, st->sheet_id, DIALOG_PRINT, success != 0, 0);
        SEND0(void, operation, "release");
        if (g_waiting) notify_wake();
    }
    id content = print_content;
    print_content = NULL;
    printing = NULL;
    SEND0(void, content, "release");
}

static id print_delegate(void) {
    static id delegate;
    if (delegate) return delegate;
    Class cls = objc_allocateClassPair(objc_getClass("NSObject"), "hdarw_HirselPrintDelegate", 0);
    if (!cls) return NULL;
    class_addMethod(cls, sel_registerName(did_print), (IMP)print_finished, "v@:@B^v");
    objc_registerClassPair(cls);
    delegate = SEND0(id, cls, "new");
    return delegate;
}

static BOOL print_sheet(DarwinWinState *st, uint32_t request, const uint8_t *title,
                        uint64_t len, id content, BOOL pdf) {
    if (!content || printing || !sheet_available(st, request) || len > 1024 ||
        (len && (!title || memchr(title, 0, len)))) return 0;
    id name = len ? SEND0(id, make_nsstring(title, len), "autorelease") : ns("");
    id delegate = print_delegate();
    Class cls = objc_getClass("NSPrintOperation");
    if (!name || !delegate || SEND0(id, cls, "currentOperation")) return 0;
    id info = SEND0(id, objc_getClass("NSPrintInfo"), "sharedPrintInfo");
    if (!info) return 0;
    id operation;
    if (pdf) {
        if (SEND0(BOOL, content, "isLocked") || !SEND0(BOOL, content, "allowsPrinting") ||
            !SEND0(uint64_t, content, "pageCount")) return 0;
        operation = SEND3(id, content, "printOperationForPrintInfo:scalingMode:autoRotate:",
                          id, info, int64_t, 2 /* scale down to fit */, BOOL, 1);
    } else {
        CGRect area = SEND0(CGRect, info, "imageablePageBounds");
        CGFloat width = area.size.width;
        if (!(width > 0 && width <= 65536)) width = 540;
        CGRect rect = {{0, 0}, {width, 10}};
        id view = SEND1(id, SEND0(id, objc_getClass("NSTextView"), "alloc"), "initWithFrame:", CGRect, rect);
        if (!view) return 0;
        SEND1(void, view, "setEditable:", BOOL, 0);
        SEND1(void, view, "setVerticallyResizable:", BOOL, 1);
        SEND1(void, view, "setString:", id, content);
        SEND0(void, view, "sizeToFit");
        content = SEND0(id, view, "autorelease");
        operation = SEND2(id, cls, "printOperationWithView:printInfo:", id, view, id, info);
    }
    if (!operation) return 0;
    if (len) SEND1(void, operation, "setJobTitle:", id, name);
    SEND1(void, operation, "setShowsPrintPanel:", BOOL, 1);
    SEND1(void, operation, "setShowsProgressPanel:", BOOL, 1);
    print_content = SEND0(id, content, "retain");
    printing = operation;
    st->sheet = SEND0(id, operation, "retain");
    st->sheet_id = request;
    ++st->sheet_generation;
    MSG4(void, operation, sel_registerName("runOperationModalForWindow:delegate:didRunSelector:contextInfo:"),
         id, st->window, id, delegate, SEL, sel_registerName(did_print), void *, (void *)(uintptr_t)st->window_id);
    return 1;
}

uint32_t hdarw_print_document(void *win, uint32_t request, uint32_t kind, const uint8_t *title,
                              uint64_t title_len, const uint8_t *data, uint64_t len) {
    if (!data || !len || len > PAYLOAD_LIMIT || (kind != 1 && kind != 2)) return 0;
    if (kind == 1 && (len > HIRSEL_PLUGIN_MAX_BYTES || memchr(data, 0, len))) return 0;
    if (kind == 2 && (len < 5 || memcmp(data, "%PDF-", 5))) return 0;
    void *pool = objc_autoreleasePoolPush();
    id content = kind == 1 ? make_nsstring(data, len)
        : SEND1(id, SEND0(id, objc_getClass("PDFDocument"), "alloc"), "initWithData:", id, data_of(data, len));
    BOOL ok = print_sheet(win, request, title, title_len, content, kind == 2);
    SEND0(void, content, "release");
    objc_autoreleasePoolPop(pool);
    return ok;
}

uint32_t hdarw_print_image(void *win, uint32_t request, const uint8_t *title, uint64_t title_len,
                           const uint32_t *pixels, uint64_t count, uint32_t base, uint32_t w, uint32_t h) {
    if (!pixels || !w || !h || w > 4096 || h > 4096 || (uint64_t)base + w * h > count) return 0;
    void *pool = objc_autoreleasePoolPush();
    id bitmap = new_bitmap(w, h);
    uint8_t *data = SEND0(uint8_t *, bitmap, "bitmapData");
    BOOL ok = 0;
    if (data && SEND0(long, bitmap, "bytesPerRow") == w * 4) {
        memcpy(data, pixels + base, w * h * 4);
        CGSize size = {w, h};
        id image = SEND1(id, SEND0(id, objc_getClass("NSImage"), "alloc"), "initWithSize:", CGSize, size);
        SEND1(void, image, "addRepresentation:", id, bitmap);
        id page = SEND1(id, SEND0(id, objc_getClass("PDFPage"), "alloc"), "initWithImage:", id, image);
        id pdf = SEND0(id, objc_getClass("PDFDocument"), "new");
        if (page && pdf) {
            SEND2(void, pdf, "insertPage:atIndex:", id, page, uint64_t, 0);
            ok = print_sheet(win, request, title, title_len, pdf, 1);
        }
        SEND0(void, pdf, "release");
        SEND0(void, page, "release");
        SEND0(void, image, "release");
    }
    SEND0(void, bitmap, "release");
    objc_autoreleasePoolPop(pool);
    return ok;
}
