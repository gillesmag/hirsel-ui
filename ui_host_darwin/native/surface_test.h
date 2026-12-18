// Tests for the specialized child views, using generated, disposable documents.
#import <MapKit/MapKit.h>
#import <QuickLookUI/QuickLookUI.h>
#undef HIRSEL_ABI_TEXT
#import "hdarm_abi.h"
#undef HIRSEL_ABI_TEXT
#import "hdarvi_abi.h"

static id childView(Fixture *f, NSWindow *window, uint32_t factory, uint32_t channel) {
    assert(hdarw_install_plugin(f->host, factory, channel, NULL, 0));
    float rect[] = {4, 4, 320, 220, 4, 4, 320, 220, 1};
    uint32_t words[9];
    memcpy(words, rect, sizeof words);
    assert(hdarw_plugin_view(f->host, channel, words, 9));
    NSView *child = window.contentView.subviews.lastObject.subviews.firstObject;
    assert(child.window == window);
    assert(hdarw_plugin_focus(f->host, channel) && hdarw_focused_plugin(f->host) == channel);
    assert(hdarw_plugin_focus(f->host, 0) && !hdarw_focused_plugin(f->host));
    return child;
}

static NSData *surfaceCommand(Fixture *f, uint32_t channel, uint32_t method, NSData *data, uint32_t status) {
    assert(hdarw_plugin_call(f->host, channel, 0, method, data.bytes, data.length));
    for (unsigned i = 0; i < 80; ++i) {
        f->count = hdarw_poll_events(f->host, 30, f->events, Capacity * Words);
        uint32_t *r = record(f, Reply);
        if (!r) continue;
        assert(r[1] == channel && r[2] == 0 && r[3] == status);
        return payload(f, r);
    }
    assert(!"Missing surface reply");
    return nil;
}

@interface SurfaceTestPage : PDFPage
@property (nonatomic) NSUInteger draws;
@end
@implementation SurfaceTestPage
- (void)drawWithBox:(PDFDisplayBox)box toContext:(CGContextRef)context {
    (void)box; (void)context;
    self.draws++;
}
@end

static void checkRetiredTile(PDFView *pdf) {
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(NULL, 16, 16, 8, 64, space, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    assert(ctx);
    SurfaceTestPage *page = [SurfaceTestPage new];
    @autoreleasepool {
        PDFDocument *doc = [PDFDocument new];
        [doc insertPage:page atIndex:0];
        [pdf drawPage:page toContext:ctx];
        assert(page.draws == 1 && page.document == doc);
    }
    // Simulate a queued tile whose document has just been replaced.
    assert(!page.document);
    [pdf drawPage:page toContext:ctx];
    assert(page.draws == 1);
    CGContextRelease(ctx);
}

static void viewerTests(NSString *scratch) {
    Fixture f = {0};
    NSWindow *w = create(&f, @"PDF and Quick Look", 0);
    PDFView *pdf = childView(&f, w, hdarvi_pdf(), 12);
    assert([pdf isKindOfClass:PDFView.class] && pdf.delegate);
    checkRetiredTile(pdf);
    NSTextField *page = [NSTextField labelWithString:@"An offline fixture"];
    [page sizeToFit];
    NSData *sample = [page dataWithPDFInsideRect:page.bounds];
    assert(sample.length);
    surfaceCommand(&f, 12, 1, sample, 0);
    assert(pdf.document.pageCount == 1 && pdf.autoScales);
    surfaceCommand(&f, 12, 1, [NSData data], 1);
    assert(pdf.document.pageCount == 1);
    uint32_t pageInfo[] = {0, 1};
    NSData *location = surfaceCommand(&f, 12, 11, nil, 0);
    assert([location isEqual:[NSData dataWithBytes:pageInfo length:8]]);
    surfaceCommand(&f, 12, 7, [NSData dataWithBytes:&pageInfo[1] length:4], 1);
    surfaceCommand(&f, 12, 7, [NSData dataWithBytes:&pageInfo[0] length:4], 0);
    surfaceCommand(&f, 12, 8, nil, 0);
    surfaceCommand(&f, 12, 10, nil, 0);

    // Keep the entire tiny test page visible, but only one page at a time.
    // Exercise both programmatic commands and a PDFKit-initiated page change.
    PDFDocument *book = [[PDFDocument alloc] initWithData:sample];
    PDFDocument *other = [[PDFDocument alloc] initWithData:sample];
    [book insertPage:[other pageAtIndex:0] atIndex:1];
    pdf.displayMode = kPDFDisplaySinglePage;
    surfaceCommand(&f, 12, 1, book.dataRepresentation, 0);
    [pdf layoutDocumentView];
    assert(pdf.document.pageCount == 2);
    uint32_t first[] = {0, 2}, last[] = {1, 2};
    NSData *start = [NSData dataWithBytes:first length:sizeof first];
    NSData *end = [NSData dataWithBytes:last length:sizeof last];
    surfaceCommand(&f, 12, 5, nil, 0);
    assert([surfaceCommand(&f, 12, 11, nil, 0) isEqual:end]);
    surfaceCommand(&f, 12, 6, nil, 0);
    assert([surfaceCommand(&f, 12, 11, nil, 0) isEqual:start]);
    drain(&f);
    [pdf goToNextPage:nil];
    drain(&f);
    uint32_t *change = record(&f, PlatformEvent);
    assert(change && change[1] == 12 && change[2] == 1);
    assert([payload(&f, change) isEqual:end]);
    surfaceCommand(&f, 12, 7, [NSData dataWithBytes:first length:4], 0);
    assert([surfaceCommand(&f, 12, 11, nil, 0) isEqual:start]);
    surfaceCommand(&f, 12, 3, [@"../dummy.pdf" dataUsingEncoding:NSUTF8StringEncoding], 2);
    drain(&f);
    [pdf.delegate PDFViewWillClickOnLink:pdf withURL:[NSURL fileURLWithPath:@"/"]];
    drain(&f);
    assert(!record(&f, PlatformEvent));
    NSURL *link = [NSURL URLWithString:@"https://example.org/doc"];
    [pdf.delegate PDFViewWillClickOnLink:pdf withURL:link];
    drain(&f);
    uint32_t *r = record(&f, PlatformEvent);
    assert(r && r[1] == 12 && r[2] == 2);
    assert([payload(&f, r) isEqual:[link.absoluteString dataUsingEncoding:NSUTF8StringEncoding]]);
    [pdf.delegate PDFViewPerformPrint:pdf];
    drain(&f);
    r = record(&f, PlatformEvent);
    assert(r && r[2] == 3);
    surfaceCommand(&f, 12, 4, nil, 0);
    assert(!pdf.document);
    temporaryURL = [NSURL fileURLWithPath:[scratch stringByAppendingPathComponent:@"preview.pdf"]];
    assert([sample writeToURL:temporaryURL atomically:YES]);
    uint32_t ids[] = {871, 0};
    NSData *choice = [NSData dataWithBytes:ids length:8];
    selectFile(&f, w, 871, 1);
    surfaceCommand(&f, 12, 2, choice, 0);
    assert(pdf.document.pageCount == 1);
    surfaceCommand(&f, 12, 2, choice, 2);
    assert(pdf.document.pageCount == 1);
    selectFile(&f, w, 871, 1);
    assert(hdarw_plugin_call(f.host, 12, 0, 2, choice.bytes, choice.length));
    hdarw_surface_retire(f.host, 12);
    assert(!pdf.window && !pdf.delegate);
    drain(&f); // Retire the panel batch before the request id is reused.
    assert(!record(&f, Reply));

    QLPreviewView *quick = childView(&f, w, hdarvi_quick_look(), 12);
    assert([quick isKindOfClass:QLPreviewView.class] && !quick.autostarts && !quick.shouldCloseWithWindow);
    selectFile(&f, w, 871, 3);
    surfaceCommand(&f, 12, 2, choice, 2);
    assert(!quick.previewItem);
    selectFile(&f, w, 871, 1);
    surfaceCommand(&f, 12, 2, choice, 0);
    assert([quick.previewItem.previewItemURL.filePathURL.path isEqual:temporaryURL.path]);
    surfaceCommand(&f, 12, 4, nil, 0);
    assert(!quick.previewItem);
    hdarw_surface_retire(f.host, 12);
    hdarw_close(f.host);
}

// The map uses only fixed public test coordinates. No location manager,
// tile data or connection is needed for these assertions.
static void mapTests(void) {
    Fixture f = {0};
    NSWindow *w = create(&f, @"Cartography", 0);
    MKMapView *map = childView(&f, w, hdarm_register(), 5);
    assert([map isKindOfClass:MKMapView.class] && map.delegate && !map.showsUserLocation);
    double area[] = {52.373, 4.893, 0.1, 0.1};
    NSMutableData *model = [NSMutableData dataWithBytes:area length:sizeof area];
    put32(model, 0); put32(model, 1); put32(model, 1);
    put32(model, 17); [model appendBytes:area length:16];
    putString(model, @"Dam"); putString(model, @"Amsterdam");
    surfaceCommand(&f, 5, 1, model, 0);
    assert(map.annotations.count == 1 && map.isScrollEnabled && !map.showsUserLocation);
    id<MKAnnotation> pin = map.annotations.firstObject;
    assert([pin.title isEqual:@"Dam"] && [pin.subtitle isEqual:@"Amsterdam"]);
    assert(fabs(pin.coordinate.latitude - area[0]) < 0.000001);
    NSMutableData *bad = [model mutableCopy];
    [bad setLength:bad.length - 1];
    surfaceCommand(&f, 5, 1, bad, 1);
    bad = [model mutableCopy];
    double nan = NAN;
    [bad replaceBytesInRange:NSMakeRange(0, 8) withBytes:&nan];
    surfaceCommand(&f, 5, 1, bad, 1);
    assert(map.annotations.firstObject == pin);
    uint32_t ident = 17;
    surfaceCommand(&f, 5, 2, [NSData dataWithBytes:&ident length:4], 0);
    MKAnnotationView *item = [[MKAnnotationView alloc] initWithAnnotation:pin reuseIdentifier:@"test"];
    [map.delegate mapView:map didSelectAnnotationView:item];
    drain(&f);
    BOOL saw = NO;
    for (unsigned i = 0; i < f.count; ++i) {
        uint32_t *r = f.events + i * Words;
        if (r[0] == PlatformEvent && r[1] == 5 && r[2] == 2)
            saw = [payload(&f, r) isEqual:[NSData dataWithBytes:&ident length:4]];
    }
    assert(saw);
    uint32_t mode[] = {1, 0};
    [model replaceBytesInRange:NSMakeRange(32, 8) withBytes:mode];
    surfaceCommand(&f, 5, 1, model, 0);
    assert(!map.isScrollEnabled && [map.preferredConfiguration isKindOfClass:MKImageryMapConfiguration.class]);
    assert(map.annotations.firstObject == pin);
    // Keep id 17, update only its label and coordinate.
    double moved = 52.38;
    [model replaceBytesInRange:NSMakeRange(48, 8) withBytes:&moved];
    [model replaceBytesInRange:NSMakeRange(68, 3) withBytes:"Way"];
    surfaceCommand(&f, 5, 1, model, 0);
    assert(map.annotations.firstObject == pin && [pin.title isEqual:@"Way"]);
    assert(fabs(pin.coordinate.latitude - moved) < 0.000001);
    // A pin caption leaves the shape coordinates unaligned on the wire.
    // A partially decoded shape must not change the current model.
    NSMutableData *lines = [model mutableCopy];
    put32(lines, 1); put32(lines, 3);
    float stroke[] = {0.25f, 0.125f, 0.5f, 0.5f, 4.0f};
    [lines appendBytes:stroke length:sizeof stroke];
    double path[] = {52.373, 4.893, 52.38, 4.896, 52.378, 4.91};
    [lines appendBytes:path length:sizeof path];
    surfaceCommand(&f, 5, 4, lines, 0);
    assert(map.overlays.count == 1 && map.annotations.firstObject == pin);
    MKPolyline *route = (MKPolyline *)map.overlays.firstObject;
    assert([route isKindOfClass:MKPolyline.class] && route.pointCount == 3);
    MKPolylineRenderer *renderer = (MKPolylineRenderer *)[map.delegate mapView:map rendererForOverlay:route];
    assert(renderer.polyline == route && renderer.lineWidth == 4);
    NSColor *color = [renderer.strokeColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    assert(fabs(color.redComponent - 0.5) < 1e-5 && fabs(color.greenComponent - 0.25) < 1e-5 &&
           fabs(color.blueComponent - 1.0) < 1e-5 && fabs(color.alphaComponent - 0.5) < 1e-5);
    bad = [lines mutableCopy];
    [bad setLength:lines.length - 1];
    surfaceCommand(&f, 5, 4, bad, 1);
    bad = [lines mutableCopy];
    float component = 1.0;
    [bad replaceBytesInRange:NSMakeRange(model.length + 8, 4) withBytes:&component];
    surfaceCommand(&f, 5, 4, bad, 1);
    bad = [lines mutableCopy];
    [bad replaceBytesInRange:NSMakeRange(lines.length - 16, 8) withBytes:&nan];
    surfaceCommand(&f, 5, 4, bad, 1);
    assert(map.overlays.firstObject == route);
    [lines replaceBytesInRange:NSMakeRange(68, 3) withBytes:"Via"];
    surfaceCommand(&f, 5, 4, lines, 0);
    assert(map.overlays.firstObject == route && [pin.title isEqual:@"Via"]);
    surfaceCommand(&f, 5, 5, nil, 0);
    double latitude = 52.375;
    [lines replaceBytesInRange:NSMakeRange(lines.length - 16, 8) withBytes:&latitude];
    surfaceCommand(&f, 5, 4, lines, 0);
    assert(map.overlays.count == 1 && map.overlays.firstObject != route);
    // A changed identity retires the old annotation and selection.
    ident = 21;
    [model replaceBytesInRange:NSMakeRange(44, 4) withBytes:&ident];
    surfaceCommand(&f, 5, 1, model, 0);
    assert(map.annotations.count == 1 && map.annotations.firstObject != pin && !map.overlays.count);
    ident = 17;
    surfaceCommand(&f, 5, 2, [NSData dataWithBytes:&ident length:4], 1);
    surfaceCommand(&f, 5, 3, nil, 0);
    hdarw_surface_retire(f.host, 5);
    assert(!map.delegate && !map.window);
    hdarw_close(f.host);
}
