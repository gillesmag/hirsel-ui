// Feed an event-shaped fixture through the real pump. No interaction with
// the system event stream, keyboard, active trackpad or current cursor.
@interface InputFixture : NSObject
@property NSEventType type;
@property NSEventPhase phase, momentumPhase;
@property CGFloat deltaX, deltaY, scrollingDeltaX, scrollingDeltaY, magnification;
@property float rotation;
@property NSEventModifierFlags modifierFlags;
@property NSTimeInterval timestamp;
@property NSInteger clickCount;
@property unsigned short keyCode;
@property BOOL isARepeat, hasPreciseScrollingDeltas;
@property NSPoint locationInWindow;
@property(strong) NSWindow *window;
@property(copy) NSString *characters, *charactersIgnoringModifiers;
@property(copy) NSString *layoutBase, *layoutShift, *layoutCommand;
@end
@implementation InputFixture
- (NSString *)charactersByApplyingModifiers:(NSEventModifierFlags)flags {
    if (flags == NSEventModifierFlagShift) return self.layoutShift;
    if (flags == NSEventModifierFlagCommand) return self.layoutCommand;
    return self.layoutBase;
}
@end

static InputFixture *queuedInput;
static unsigned sends;
static NSEvent *nextInput(id self, SEL cmd, NSEventMask mask, NSDate *end, NSRunLoopMode mode, BOOL dequeue) {
    InputFixture *result = queuedInput;
    if (dequeue) queuedInput = nil;
    return (NSEvent *)result;
}

static void sendInput(id self, SEL cmd, NSEvent *event) { ++sends; }

typedef struct {
    Method next, send;
    IMP oldNext, oldSend;
} InputHooks;

static InputHooks interceptInput(void) {
    Method next = class_getInstanceMethod(NSApp.class, @selector(nextEventMatchingMask:untilDate:inMode:dequeue:));
    Method send = class_getInstanceMethod(NSApp.class, @selector(sendEvent:));
    return (InputHooks){next, send, method_setImplementation(next, (IMP)nextInput),
                       method_setImplementation(send, (IMP)sendInput)};
}

static void restoreInput(InputHooks hooks) {
    method_setImplementation(hooks.send, hooks.oldSend);
    method_setImplementation(hooks.next, hooks.oldNext);
}

static void feed(Fixture *f, InputFixture *input) {
    sends = 0;
    queuedInput = input;
    poll(f);
    assert(!queuedInput);
}

static void accessibleEditing(void) {
    Fixture f = {0};
    NSWindow *window = create(&f, @"Accessible editor", 0);
    uint32_t nodes[40] = {[0] = 1, [11] = 1, [20] = 2, [21] = 4, [22] = 1, [38] = 1, [39] = 5};
    float frame[] = {7, 9, 180, 28};
    memcpy(nodes + 23, frame, sizeof frame);
    NSString *value = @"a😀café";
    NSData *encoded = utf8(value);
    nodes[30] = (uint32_t)encoded.length;
    assert(hdarw_sync_a11y(f.host, 1, 2, 0x30000000aull, nodes, 40, encoded.bytes, encoded.length) == 1);
    id<NSAccessibility> field = window.contentView.accessibilityChildren.firstObject;
    SEL change = @selector(setAccessibilityValue:);
    SEL select = @selector(setAccessibilitySelectedTextRange:);
    assert([field isAccessibilitySelectorAllowed:change] && [field isAccessibilitySelectorAllowed:select]);
    assert([field.accessibilityValue isEqual:value]);
    assert([field.accessibilitySelectedText isEqual:@"😀"]);
    assert([[field accessibilityStringForRange:NSMakeRange(3, 4)] isEqual:@"café"]);
    assert(![field accessibilityStringForRange:NSMakeRange(2, 1)]);
    [field setAccessibilitySelectedTextRange:NSMakeRange(2, 1)]; // split surrogate
    [field setAccessibilitySelectedTextRange:NSMakeRange(NSNotFound, 2)];
    drain(&f);
    assert(!record(&f, 35));
    [field setAccessibilitySelectedTextRange:NSMakeRange(3, 4)];
    drain(&f);
    uint32_t *r = record(&f, 35);
    assert(r && r[1] == 2 && r[2] == 1 && r[3] == 10 && r[4] == 3);
    uint32_t offsets[] = {5, 10};
    assert([payload(&f, r) isEqual:[NSData dataWithBytes:offsets length:sizeof(offsets)]]);
    [field setAccessibilitySelectedText:@"replacement"];
    drain(&f);
    r = record(&f, 35);
    assert(r && r[2] == 2 && [payload(&f, r) isEqual:utf8(@"replacement")]);
    [field setAccessibilityValue:@"new text"];
    assert([field.accessibilityValue isEqual:value]); // no premature mirror write
    drain(&f);
    r = record(&f, 35);
    assert(r && r[2] == 3 && [payload(&f, r) isEqual:utf8(@"new text")]);
    nodes[22] |= 1u << 13;
    assert(hdarw_sync_a11y(f.host, 1, 2, 11, nodes, 40, encoded.bytes, encoded.length) == 1);
    assert(![field isAccessibilitySelectorAllowed:change] && [field isAccessibilitySelectorAllowed:select]);
    [field setAccessibilityValue:@"read only"];
    nodes[22] = 0;
    assert(hdarw_sync_a11y(f.host, 1, 0, 12, nodes, 40, encoded.bytes, encoded.length) == 1);
    assert(![field isAccessibilitySelectorAllowed:select]);
    [field setAccessibilitySelectedText:@"unfocused"];
    drain(&f);
    assert(!record(&f, 35) && [field.accessibilityValue isEqual:value]);
    hdarw_close(f.host);
    assert(![field isAccessibilitySelectorAllowed:change] && ![field isAccessibilitySelectorAllowed:select]);
}

static void gesturesAndKeys(void) {
    Fixture f = {0};
    NSWindow *w = create(&f, @"Input fixtures", 0);
    uint8_t mapping[1024] = {0};
    assert(!hdarw_keyboard_mapping(f.host, 0, mapping, 3));
    assert(!hdarw_keyboard_mapping(f.host, 128, mapping, sizeof(mapping)));
    assert(hdarw_keyboard_mapping(f.host, 123, mapping, sizeof(mapping)) >= 24);
    assert(mapping[0] == 0x25 && mapping[1] == 1); // KEY_LEFT
    drain(&f);
    [NSNotificationCenter.defaultCenter postNotificationName:NSTextInputContextKeyboardSelectionDidChangeNotification object:nil];
    drain(&f);
    assert(record(&f, Settings));
    uint32_t edges[4];
    NSEdgeInsets area = w.contentView.safeAreaInsets;
    assert(!hdarw_safe_area(f.host, edges, 3));
    assert(hdarw_safe_area(f.host, edges, 4));
    assert(scalar(edges[0]) == area.top && scalar(edges[1]) == area.right &&
           scalar(edges[2]) == area.bottom && scalar(edges[3]) == area.left);
    assert(!hdarw_feedback(f.host, 1, NULL, 0) && !hdarw_feedback(f.host, 99, NULL, 0));
    assert(!hdarw_feedback(f.host, 1, (const uint8_t *)"\xff", 1));
    NSView *child = [NSView new];
    HirselPluginV1 plugin = {.view=(__bridge void *)child};
    assert(hdarw_register_plugin_v1(f.meta[3], 40, &plugin));
    float rect[] = {200, 20, 120, 80, 200, 20, 120, 80, 1};
    uint32_t words[9];
    memcpy(words, rect, sizeof words);
    assert(hdarw_plugin_view(f.host, 40, words, 9));
    drain(&f);
    NSPoint surface = [w.contentView convertPoint:NSMakePoint(51, 42) toView:nil];
    NSPoint native = [w.contentView convertPoint:NSMakePoint(250, 42) toView:nil];
    InputFixture *event = [InputFixture new];
    event.window = w;
    event.locationInWindow = surface;
    event.timestamp = 1.25;
    event.modifierFlags = NSEventModifierFlagOption;
    InputHooks hooks = interceptInput();
    event.type = NSEventTypeMagnify;
    event.magnification = 0.125;
    event.phase = NSEventPhaseChanged;
    feed(&f, event);
    uint32_t *r = record(&f, 4);
    assert(r && r[5] == 2 && scalar(r[4]) == 12.5 && !record(&f, Gesture));
    assert(hdarw_configure(f.host, 12, 1, 0));
    feed(&f, event);
    r = record(&f, Gesture);
    assert(r && r[5] == 0x20404 && scalar(r[1]) == 51 && scalar(r[2]) == 42);
    assert(scalar(r[3]) == 0.125 && !record(&f, 4) && r[6] == 1250000);
    event.type = NSEventTypeRotate;
    event.rotation = 90;
    feed(&f, event);
    r = record(&f, Gesture);
    assert(r[5] == 0x30404 && fabs(scalar(r[3]) + M_PI_2) < 0.0001);
    event.type = NSEventTypeSmartMagnify;
    feed(&f, event);
    assert(record(&f, Gesture)[5] == 0x40004);
    event.type = NSEventTypeSwipe;
    event.deltaX = -1;
    feed(&f, event);
    r = record(&f, Gesture);
    assert(r[5] == 0x50004 && scalar(r[3]) == -1);
    event.type = NSEventTypeScrollWheel;
    event.scrollingDeltaX = -0.5;
    event.scrollingDeltaY = 2;
    event.phase = 0;
    feed(&f, event);
    r = record(&f, 4);
    assert(r && r[5] == 4 && scalar(r[3]) == -5 && scalar(r[4]) == 20 && !record(&f, Gesture));
    event.hasPreciseScrollingDeltas = YES;
    event.phase = NSEventPhaseBegan;
    feed(&f, event);
    r = record(&f, Gesture);
    assert(r[5] == 0x10104 && scalar(r[3]) == -0.5 && scalar(r[4]) == 2);
    // Crossing into an NSView must not cut off this sequence or deliver
    // the same movement to both the child and the Hirsel surface.
    event.locationInWindow = native;
    event.phase = NSEventPhaseEnded;
    feed(&f, event);
    assert(record(&f, Gesture)[5] == 0x10804 && !sends);
    event.phase = 0;
    event.momentumPhase = NSEventPhaseChanged;
    feed(&f, event);
    assert(record(&f, Gesture)[5] == 0x10414 && !sends);
    event.momentumPhase = NSEventPhaseEnded;
    feed(&f, event);
    assert(record(&f, Gesture)[5] == 0x10814);
    event.momentumPhase = 0;
    event.phase = NSEventPhaseBegan;
    feed(&f, event);
    assert(sends == 1 && !record(&f, Gesture));
    event.locationInWindow = surface;
    event.phase = NSEventPhaseEnded;
    feed(&f, event);
    assert(sends == 1 && !record(&f, Gesture));

    event.type = NSEventTypeFlagsChanged;
    event.modifierFlags = NSEventModifierFlagShift | NSEventModifierFlagCapsLock | NSEventModifierFlagFunction;
    event.keyCode = 56;
    feed(&f, event);
    assert(record(&f, Modifiers)[1] == 1 && !record(&f, PhysicalKey));
    assert(hdarw_configure(f.host, 13, 1, 0));
    feed(&f, event);
    r = record(&f, PhysicalKey);
    assert(r && r[1] == 4 && r[2] == 56 && r[3] == 49);
    event.type = NSEventTypeKeyDown;
    event.keyCode = 12;
    event.characters = @"Q";
    event.charactersIgnoringModifiers = @"q";
    feed(&f, event);
    assert(record(&f, PhysicalKey)[1] == 1 && record(&f, Key)[1] == 'Q');
    event.isARepeat = YES;
    feed(&f, event);
    assert(record(&f, PhysicalKey)[1] == 2 && record(&f, Key)[4] == 1);
    event.type = NSEventTypeKeyUp;
    feed(&f, event);
    assert(record(&f, PhysicalKey)[1] == 3 && record(&f, PhysicalKey)[2] == 12);
    // AZERTY places digits behind Shift. A layout change during the press
    // must not change the logical release or swallow the actual text.
    event.type = NSEventTypeKeyDown;
    event.isARepeat = NO;
    event.modifierFlags = 0;
    event.keyCode = 18;
    event.characters = event.charactersIgnoringModifiers = event.layoutBase = @"&";
    event.layoutShift = @"1";
    feed(&f, event);
    assert(record(&f, PhysicalKey)[4] == '1');
    assert(record(&f, Key)[1] == '&' && record(&f, Key)[2] == '1');
    event.layoutBase = @"h";
    event.isARepeat = YES;
    feed(&f, event);
    assert(record(&f, PhysicalKey)[4] == '1' && record(&f, Key)[2] == '1');
    event.type = NSEventTypeKeyUp;
    feed(&f, event);
    assert(record(&f, PhysicalKey)[4] == '1' && record(&f, 7)[2] == '1');
    event.type = NSEventTypeKeyDown;
    event.keyCode = 0;
    event.isARepeat = NO;
    event.characters = event.charactersIgnoringModifiers = event.layoutBase = @"ф";
    event.layoutShift = @"Ф";
    event.layoutCommand = @"s";
    feed(&f, event);
    assert(record(&f, Key)[1] == 0x444 && record(&f, Key)[2] == 'S');
    event.layoutCommand = nil;
    feed(&f, event);
    assert(record(&f, Key)[1] == 0x444 && record(&f, Key)[2] == 'A');

    // A native field participates in the root's Tab order only when the
    // app marks the slot focusable. Real typed content stays in AppKit.
    NSSecureTextField *secure = [NSSecureTextField new];
    HirselPluginV1 fieldPlugin = {.view=(__bridge void *)secure};
    assert(hdarw_register_plugin_v1(f.meta[3], 41, &fieldPlugin));
    uint32_t slot[11] = {0};
    memcpy(slot, rect, sizeof rect);
    slot[9] = 0x76543210; slot[10] = 0xfedcba98;
    assert(hdarw_plugin_view(f.host, 41, slot, 9));
    secure.enabled = NO;
    assert(!hdarw_plugin_focus(f.host, 41));
    secure.enabled = YES;
    assert(hdarw_plugin_focus(f.host, 41));
    assert(hdarw_focused_plugin(f.host) == 41);
    event.keyCode = 48;
    event.characters = event.charactersIgnoringModifiers = @"\t";
    event.modifierFlags = 0;
    feed(&f, event);
    assert(sends == 1 && !record(&f, 36) && !record(&f, Key) && !record(&f, PhysicalKey));
    assert(hdarw_plugin_view(f.host, 41, slot, 11)); // same frame, new tab key
    event.modifierFlags = NSEventModifierFlagOption;
    feed(&f, event);
    assert(sends == 1 && !record(&f, 36));
    for (int reverse = 0; reverse < 2; ++reverse) {
        assert(hdarw_plugin_focus(f.host, 41));
        event.modifierFlags = reverse ? NSEventModifierFlagShift : 0;
        feed(&f, event);
        r = record(&f, 36);
        assert(!sends && r && r[1] == 41 && r[2] == reverse && r[3] == slot[9] && r[4] == slot[10]);
        assert(!record(&f, Key) && !record(&f, PhysicalKey) && w.firstResponder == w.contentView);
        assert(hdarw_focused_plugin(f.host) == 0);
    }
    restoreInput(hooks);
    hdarw_close(f.host);
}
