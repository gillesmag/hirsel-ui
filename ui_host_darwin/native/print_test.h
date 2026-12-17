// Test actual AppKit operations without presenting the print panel or
// contacting a printer. Verify the intercepted method on each real class
// before returning an operation to the code under test.
#import <PDFKit/PDFKit.h>

static NSWindow *printOwner;
static NSPrintOperation *capturedPrint;
static void (^printDone)(BOOL);
static IMP createPdfOp, createViewOp;
static Method runPrint;
static IMP originalRun;

static void capturePrint(NSPrintOperation *op, SEL cmd, NSWindow *window, id target, SEL finish, void *ownerId) {
    assert(op.showsPrintPanel && op.showsProgressPanel && !printDone && finish);
    printOwner = window;
    capturedPrint = op;
    printDone = ^(BOOL completed) {
        NSPrintOperation.currentOperation = nil;
        IMP callback = [target methodForSelector:finish];
        ((void (*)(id, SEL, id, BOOL, void *))callback)(target, finish, op, completed, ownerId);
    };
}

static NSPrintOperation *interceptPrint(NSPrintOperation *op) {
    SEL sel = @selector(runOperationModalForWindow:delegate:didRunSelector:contextInfo:);
    assert(op && !runPrint);
    runPrint = class_getInstanceMethod(op.class, sel);
    originalRun = method_setImplementation(runPrint, (IMP)capturePrint);
    assert([op methodForSelector:sel] == (IMP)capturePrint);
    return op;
}

static id makePdfPrint(PDFDocument *doc, SEL sel, NSPrintInfo *info, NSInteger mode, BOOL rotate) {
    assert(doc.pageCount == 1 && doc.allowsPrinting && mode == kPDFPrintPageScaleDownToFit && rotate);
    return interceptPrint(((id (*)(id, SEL, id, NSInteger, BOOL))createPdfOp)(doc, sel, info, mode, rotate));
}

static id makeTextPrint(id cls, SEL sel, NSTextView *view, NSPrintInfo *info) {
    assert([view.string isEqual:@"Hello ☁"] && !view.editable);
    return interceptPrint(((id (*)(id, SEL, id, id))createViewOp)(cls, sel, view, info));
}

static void finishPrint(BOOL completed) {
    assert(printDone && printOwner && runPrint);
    printDone(completed);
    printDone = nil;
    printOwner = nil;
    capturedPrint = nil;
    method_setImplementation(runPrint, originalRun);
    runPrint = NULL;
}

static void printingTests(void) {
    Fixture f = {0}, b = {0};
    NSWindow *window = create(&f, @"Print", 0);
    create(&b, @"Second print", 0);
    NSView *page = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 120, 80)];
    NSData *pdf = [page dataWithPDFInsideRect:page.bounds];
    assert(pdf.length);
    Method pdfFactory = class_getInstanceMethod(PDFDocument.class, @selector(printOperationForPrintInfo:scalingMode:autoRotate:));
    Method viewFactory = class_getClassMethod(NSPrintOperation.class, @selector(printOperationWithView:printInfo:));
    createPdfOp = method_setImplementation(pdfFactory, (IMP)makePdfPrint);
    createViewOp = method_setImplementation(viewFactory, (IMP)makeTextPrint);
    NSData *title = utf8(@"Document"), *body = utf8(@"Hello ☁");
    drain(&f); drain(&b);
    assert(!hdarw_print_document(f.host, 1, 2, NULL, 0, body.bytes, body.length));
    assert(!hdarw_print_document(f.host, 1, 1, NULL, 0, NULL, 0));
    assert(hdarw_print_document(f.host, 1, 1, title.bytes, title.length, body.bytes, body.length));
    assert(printOwner == window && [capturedPrint.jobTitle isEqual:@"Document"]);
    assert(!begin(&f, 20, panelWire(1, @"", @"", @[])));
    assert(!hdarw_print_document(b.host, 8, 1, NULL, 0, body.bytes, body.length));
    finishPrint(NO);
    assert(!hdarw_print_document(f.host, 1, 1, NULL, 0, body.bytes, body.length));
    drain(&f);
    uint32_t *r = record(&f, Dialog);
    assert(r && r[1] == 1 && r[2] == 4 && r[3] == 0);
    // PDFKit may itself create a print operation with an AppKit view.
    method_setImplementation(viewFactory, createViewOp);
    assert(hdarw_print_document(f.host, 2, 2, title.bytes, title.length, pdf.bytes, pdf.length));
    assert(printOwner == window);
    finishPrint(YES);
    drain(&f);
    r = record(&f, Dialog);
    assert(r && r[1] == 2 && r[2] == 4 && r[3] == 1);
    uint32_t rgba[] = {7, 0xff0000ff, 0xff00ff00, 0xffff0000, 0xffffffff};
    assert(!hdarw_print_image(f.host, 3, NULL, 0, rgba, 5, 2, 2, 2));
    assert(hdarw_print_image(f.host, 3, NULL, 0, rgba, 5, 1, 2, 2));
    hdarw_close(f.host);
    finishPrint(NO);
    drain(&b);
    assert(!record(&b, Dialog));
    method_setImplementation(pdfFactory, createPdfOp);
    hdarw_close(b.host);
}
