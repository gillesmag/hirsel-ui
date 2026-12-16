// Verify AppKit timestamps, a burst, the local shortcut and Metal's asynchronous
// presentation callback using only synthetic input and the shipped host archives.
#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>
#include "win.h"
#undef HIRSEL_ABI_TEXT
#include "gpu.h"

static void sendKey(NSString *key, unsigned short code, NSEventModifierFlags mods) {
    NSEvent *event = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
        modifierFlags:mods timestamp:NSProcessInfo.processInfo.systemUptime
        windowNumber:NSApp.keyWindow.windowNumber context:nil characters:key
        charactersIgnoringModifiers:key isARepeat:NO keyCode:code];
    [NSApp postEvent:event atStart:NO];
}

int main(void) {
    @autoreleasepool {
        uint64_t meta[4] = {0};
        const uint8_t name[] = "Hirsel presentation test";
        void *window = hdarw_open(name, sizeof(name)-1, 420, 220, meta, 4);
        assert(window && meta[0]);
        void *gpu = hdarg_create(meta[0], 420, 220, NULL, 0);
        assert(gpu);
        CAMetalLayer *layer = (__bridge CAMetalLayer *)(void *)(uintptr_t)meta[0];
        assert(layer.displaySyncEnabled && !layer.presentsWithTransaction);
        assert(!hdarw_set_low_latency(NULL, 1));
        uint32_t events[128*8];
        for (int i=0; i<10; i++) hdarw_poll_events(window, 8, events, 128*8);
        // An entire IME burst can arrive before the first drain. Check order,
        // including separate multi-byte commits after the old eight-slot limit.
        id<NSTextInputClient> client = (id)NSApp.keyWindow.contentView;
        assert(client);
        for (int i = 0; i < 32; ++i) {
            [client insertText:[NSString stringWithFormat:@"é%d", i] replacementRange:NSMakeRange(NSNotFound,0)];
        }
        uint32_t burst = hdarw_poll_events(window, 0, events, 128*8);
        int commits = 0;
        for (uint32_t i = 0; i < burst; ++i) {
            if (events[i*8] != 14) continue;
            uint8_t input[32];
            uint32_t size = hdarw_ime_take_text(window, input, sizeof(input));
            NSString *expected = [NSString stringWithFormat:@"é%d", commits++];
            assert([[[NSString alloc] initWithBytes:input length:size encoding:NSUTF8StringEncoding] isEqualToString:expected]);
        }
        assert(commits == 32);
        sendKey(@"k", 40, NSEventModifierFlagCommand);
        sendKey(@"t", 17, 0);
        uint32_t n = hdarw_poll_events(window, 15, events, 128*8);
        int keys = 0;
        for (int i=0; i<n; i++) if (events[8*i] == 6) keys++;
        assert(keys == 2);
        hdarw_set_frame_ticks(window, 0);
        for (int frame=0; frame<25; frame++) {
            if (frame) {
                sendKey(@"x", 7, 0);
                n = hdarw_poll_events(window, 12, events, 128*8);
            }
            if (frame == 8 || frame == 16) {
                assert(hdarw_set_low_latency(window, frame == 8));
                assert(layer.displaySyncEnabled == (frame == 16));
                assert(!layer.presentsWithTransaction);
            }
            hdarg_trace_begin(gpu, events, 128*8, n, hdarw_trace_refresh(window, n));
            hdarg_trace_detail(gpu, 1);
            for (int phase=5; phase<=8; phase++) hdarg_trace_mark(gpu, phase, 10, 4, 6);
            assert(hdarg_submit_frame(gpu, NULL, 0, 420, 220, meta[2]/120.0, 0x171820ff) == 0);
            hdarw_poll_events(window, 10, events, 128*8);
        }
        for (int i=0; i<8; i++) hdarw_poll_events(window, 10, events, 128*8);
        sendKey(@"T", 17, NSEventModifierFlagCommand | NSEventModifierFlagShift | NSEventModifierFlagOption);
        n = hdarw_poll_events(window, 15, events, 128*8);
        BOOL shortcut = NO;
        for (int i=0; i<n; i++) {
            const uint32_t *ev = &events[8*i];
            if (ev[0] == 6 && ev[2] == 84 && ev[3] == (8|4|1)) shortcut = YES;
        }
        assert(shortcut);
        sendKey(@"T", 17, NSEventModifierFlagCommand | NSEventModifierFlagShift | NSEventModifierFlagControl);
        n = hdarw_poll_events(window, 15, events, 128*8);
        BOOL hitch = NO;
        for (int i=0; i<n; i++) {
            const uint32_t *ev = &events[8*i];
            if (ev[0] == 6 && ev[2] == 84 && ev[3] == (8|2|1)) hitch = YES;
        }
        assert(hitch);
        uint8_t buf[262144];
        assert(!hdarg_trace_read(gpu, buf, 3, 0));
        uint32_t bytes = hdarg_trace_read(gpu, buf, sizeof(buf), 0);
        NSArray *rows = [NSJSONSerialization JSONObjectWithData:[NSData dataWithBytes:buf length:bytes]
                                                        options:0 error:nil];
        assert(rows.count == 25);
        NSUInteger displayed = 0, measured = 0, sampled = 0;
        for (NSArray<NSNumber *> *row in rows) {
            assert(row.count == 33 && row[14].intValue == 6 && row[31].intValue == 0);
            assert(row[21].intValue >= row[8].intValue && row[21].intValue <= row[9].intValue);
            assert(row[20].intValue >= 1);
            int seq = row[0].intValue;
            assert(row[32].intValue == (seq >= 9 && seq <= 16 ? 2 : 1));
            if (row[22].intValue) sampled++;
            if (row[15].intValue && row[16].intValue && row[17].intValue >= row[16].intValue) measured++;
            assert(row[3].longLongValue && row[3].longLongValue <= row[4].longLongValue);
            for (int j=5; j<=10; ++j) assert(row[j].longLongValue >= row[j-1].longLongValue);
            if (row[11].longLongValue) {
                assert(row[11].longLongValue >= row[10].longLongValue);
                displayed++;
            }
        }
        assert(displayed > 0 && measured > 0 && sampled > 0);
        fprintf(stderr, "Observed %lu Metal presentations, %lu submits\n", displayed, rows.count);
        printf("{\"format\":\"hirsel.frame-trace.v3\",\"frames\":%.*s}\n", bytes, buf);
        hdarg_destroy(gpu);
        hdarw_close(window);
    }
    return 0;
}
